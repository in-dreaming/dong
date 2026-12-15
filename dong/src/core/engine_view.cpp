#include "engine_view.hpp"
#include "engine_view_impl.hpp"
#include "hit_tester.hpp"
#include "log.h"
#include "profiler.h"

#include "dong_platform.h"
#include "dong_gpu_driver.h"

#include "../dom/contenteditable.hpp"
#include "../dom/dialog_element.hpp"
#include "../dom/scene_compiler.hpp"
#include "../render/font_metrics.hpp"
#include "../render/font_resolver.hpp"

#include <chrono>
#include <cstdlib>
#include <functional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace dong {

namespace {

using dom::DOMNodePtr;

bool force_full_repaint_enabled() {
    static int s_cached = -1;
    if (s_cached != -1) return s_cached != 0;
    const char* v = std::getenv("DONG_FORCE_FULL_REPAINT");
    s_cached = (v && v[0] && v[0] != '0') ? 1 : 0;
    if (s_cached) {
        DONG_LOG_INFO("[P0-6] DONG_FORCE_FULL_REPAINT=1: all invalidations treated as Full");
    }
    return s_cached != 0;
}

bool hasUriScheme(const std::string& p) {
    return hasUriSchemePrefix(p);
}

void resolveImagePathsInCommandList(render::GPUCommandList& cmd_list,
                                    const std::string& resource_root) {
    if (resource_root.empty()) return;
    for (auto& src : cmd_list.image_table) {
        if (src.empty() || isAbsolutePath(src) || hasUriScheme(src)) {
            continue;
        }
        src = joinResourcePath(resource_root, src);
    }
}

void updateSmoothScrollRecursive(const DOMNodePtr& node,
                                 double now_sec,
                                 bool& any_active,
                                 bool& any_changed) {
    if (!node) return;
    if (node->updateSmoothScroll(now_sec)) any_changed = true;
    if (node->hasActiveSmoothScroll()) any_active = true;
    for (const auto& ch : node->getChildren()) {
        if (ch) updateSmoothScrollRecursive(ch, now_sec, any_active, any_changed);
    }
}

} // namespace

EngineView::Impl::Impl(uint32_t w, uint32_t h,
                       std::shared_ptr<script::ScriptEngine> shared_se_owner,
                       script::ScriptEngine* shared_se_raw,
                       std::shared_ptr<DongContext> ctx_in)
    : shared_context(std::move(ctx_in)),
      width(w), height(h),
      dom_manager(std::make_unique<dom::Manager>()),
      layout_engine(std::make_unique<layout::Engine>()),
      render_surface(std::make_unique<render::CPUBufferSurface>(w, h)),
      painter(std::make_unique<render::Painter>(render_surface.get())),
      event_dispatcher(std::make_unique<dom::EventDispatcher>()),
      focus_manager(std::make_unique<dom::FocusManager>()),
      drag_manager(std::make_unique<drag::DragManager>()),
      owned_script_engine(shared_se_owner
                              ? std::move(shared_se_owner)
                              : (shared_se_raw ? nullptr : std::make_shared<script::ScriptEngine>())),
      script_engine(shared_se_raw ? shared_se_raw : owned_script_engine.get()),
      script_bridge(std::make_unique<script::ScriptHostBridge>(
          script_engine,
          dom_manager.get(),
          layout_engine.get(),
          event_dispatcher.get(),
          focus_manager.get(),
          &scene_graph_)) {
    initCommon();
}

void EngineView::Impl::initCommon() {
    if (!shared_context) {
        shared_context = DongContext::defaultContext();
    }
    shared_context->addViewRef();

    selection = std::make_unique<dom::Selection>();
    script_bridge->overlay_draw_ = &overlay_draw;
    focus_manager->setEventDispatcher(event_dispatcher.get());

    if (dom_manager) {
        if (auto* doc_ctx = dom_manager->getDocumentContext()) {
            doc_ctx->setFocusManager(focus_manager.get());
            doc_ctx->setEventDispatcher(event_dispatcher.get());
        }
        if (auto* se = dom_manager->getStyleEngine()) {
            se->setViewportSize(static_cast<float>(width), static_cast<float>(height));
        }
        dom_manager->setRestyleObserver(
            [this](const DOMNodePtr& node,
                   const dom::ComputedStyle& prev_style,
                   const dom::ComputedStyle& new_style,
                   bool had_prior_style) {
                if (!node || !dom_manager) return;
                const double now = (last_wall_time_sec > 0.0) ? last_wall_time_sec : tickUpdateWallTimeSec();
                animation_controller.syncNodeAnimations(
                    node, dom_manager->getStyleEngine(), prev_style, new_style, now, had_prior_style);
            });
    }
    animation_controller.setDomEventCallback(
        [this](const DOMNodePtr& node, const std::string& event_name) {
            dispatchAnimationDomEvent(node, event_name);
        });
    last_font_generation_ = render::getFontRegistryGeneration();
    ctx.initialize();
}

EngineView::Impl::~Impl() {
    clearVideoStates();
    animation_controller.clear();
    // Explicitly tear down script_bridge while DOM/SceneGraph are still alive; its destructor
    // unregisters this view from ScriptEngine and only unloads modules when no sharing views remain.
    script_bridge.reset();
    ctx.shutdown();
    if (shared_context) {
        shared_context->releaseViewRef();
        shared_context.reset();
    }
}

void EngineView::Impl::ensureScriptBridgeInitialized() {
    if (script_bridge_initialized || !script_bridge || !script_engine || !script_engine->isValid()) {
        return;
    }
    script_bridge->initialize();
    script_bridge_initialized = true;
}

void EngineView::Impl::syncFontRegistryGenerationIfChanged() {
    const uint64_t cur_gen = render::getFontRegistryGeneration();
    if (cur_gen == last_font_generation_) {
        return;
    }
    last_font_generation_ = cur_gen;
    if (layout_engine) {
        layout_engine->invalidateTextLayoutForFontChange();
    }
    if (dom_manager) {
        if (auto root = dom_manager->getRoot()) {
            std::function<void(const DOMNodePtr&)> markSubtreeDirty = [&](const DOMNodePtr& node) {
                if (!node) return;
                node->markLayoutDirty();
                for (const auto& ch : node->getChildren()) {
                    markSubtreeDirty(ch);
                }
            };
            markSubtreeDirty(root);
        }
    }
    cached_dom_display_items_.clear();
    dom_display_list_valid_ = false;
    invalidate(InvalidationKind::Layout, nullptr, "font_registry_changed");
}

void EngineView::Impl::invalidate(InvalidationKind kind, const DOMNodePtr& source, const char* reason) {
    pending_invalidations_.push_back({kind, source.get(), reason});
    commands_dirty_ = true;
    dom_display_list_valid_ = false;
    if (source && kind != InvalidationKind::Full && kind != InvalidationKind::Layout) {
        if (!dirty_nodes_full_ || pending_invalidations_.size() == 1) {
            dirty_nodes_full_ = false;
            dirty_nodes_.push_back(source);
        }
    } else {
        dirty_nodes_full_ = true;
        dirty_nodes_.clear();
    }
    if (render_surface) {
        render_surface->markDirty();
    }
}

void EngineView::Impl::markNeedsRepaint() {
    invalidate(InvalidationKind::Full, nullptr, "markNeedsRepaint");
}

bool EngineView::Impl::isPaintOnlyInvalidation() const {
    if (force_full_repaint_enabled() || pending_invalidations_.empty()) return false;
    for (const auto& inv : pending_invalidations_) {
        if (inv.kind == InvalidationKind::Layout || inv.kind == InvalidationKind::Full) {
            return false;
        }
    }
    return true;
}

bool EngineView::Impl::isNodeDirty(const void* node_ptr) const {
    if (dirty_nodes_full_ || dirty_nodes_.empty()) return true;
    for (const auto& weak : dirty_nodes_) {
        if (auto locked = weak.lock()) {
            if (locked.get() == node_ptr) return true;
        }
    }
    return false;
}

void EngineView::Impl::syncPainterEditingState(bool include_caret_visible) {
    auto fe = focus_manager ? focus_manager->getFocusedElement() : nullptr;
    if (fe && fe->isContentEditable() && !dom::isInputElement(fe)) {
        auto root_ce = dom::ContentEditableState::findEditableRoot(fe);
        if (include_caret_visible) {
            painter->setEditingState(root_ce, selection.get(), caret_visible_);
        } else {
            painter->setEditingState(root_ce, selection.get());
        }
    } else {
        painter->setEditingState(nullptr, nullptr);
    }
    if (fe && dom::isInputElement(fe)) {
        painter->setInputEditingState(fe, caret_visible_);
    } else {
        painter->setInputEditingState(nullptr, false);
    }
}

void EngineView::Impl::prewarmVisibleTextCache() {
    if (!commands_dirty_ || !dom_manager || !layout_engine) return;
    DONG_PROFILE_SCOPE_CAT("TextPrewarm", "tick");
    auto root_pw = dom_manager->getRoot();
    if (!root_pw) return;

    std::vector<render::TextShapeRequest> prewarm_requests;
    std::function<void(const DOMNodePtr&)> collect_text = [&](const DOMNodePtr& node) {
        if (!node) return;
        if (node->getComputedStyle().display == dom::CSSDisplay::None) return;
        if (node->getType() == dom::DOMNode::NodeType::TEXT) {
            if (auto parent = node->getParent()) {
                const auto& ps = parent->getComputedStyle();
                std::string text = node->getRawTextContent();
                if (!text.empty() && text.size() < 2000) {
                    render::TextShapeRequest req;
                    req.text = std::move(text);
                    req.font_family = ps.font_family;
                    req.font_weight = dom::toString(ps.font_weight);
                    req.font_style = dom::toString(ps.font_style);
                    req.font_size = ps.font_size > 0.0f ? ps.font_size : 16.0f;
                    prewarm_requests.push_back(std::move(req));
                }
            }
        }
        for (const auto& child : node->getChildren()) {
            collect_text(child);
        }
    };
    collect_text(root_pw);
    if (!prewarm_requests.empty()) {
        render::TextShaper prewarm_shaper;
        (void)prewarm_shaper.prewarmCache(prewarm_requests);
    }
}

bool EngineView::Impl::loadHTML(const char* html_content) {
    DONG_PROFILE_SCOPE_CAT("EngineView::loadHTML", "init");
    if (!html_content || !dom_manager) return false;

    scene_mode_active_ = false;
    scene_graph_.clear();
    animation_controller.clear();
    drawlist_emitter_.clear();
    drawlist_emitter_.resetTextures();
    last_devtools_timing_ = {};
    top_layer.clear();
    has_dialog_elements_ = false;
    dialog_scan_needed_ = true;
    has_smooth_scroll_ = false;
    smooth_scroll_scan_needed_ = true;
    if (focus_manager) {
        focus_manager->setModalDialogRoot(nullptr);
    }
    if (auto* doc_ctx = dom_manager->getDocumentContext()) {
        doc_ctx->setModalDialogRoot(nullptr);
        doc_ctx->setPointerCapture(nullptr);
    }
    if (auto* se = dom_manager->getStyleEngine()) {
        se->setViewportSize(static_cast<float>(width), static_cast<float>(height));
    }

    dom_manager->setResourceRoot(resource_root);
    {
        DONG_PROFILE_SCOPE_CAT("HTML::parse", "init");
        if (!dom_manager->loadHTML(html_content)) return false;
    }

    // Reset pending remote @font-face deduplication so retries succeed across document reloads,
    // then wire parsed CSS @font-face rules into Dong's Three-Tier FontResolver / memory font store.
    render::resetPendingRemoteFontRequests();
    if (auto* se = dom_manager->getStyleEngine()) {
        const size_t sheet_count = se->stylesheetCount();
        for (size_t i = 0; i < sheet_count; ++i) {
            const auto* sheet = se->stylesheetAt(i);
            if (!sheet) continue;
            for (const auto& ff : sheet->getFontFaces()) {
                render::registerCssFontFaceRule(ff.family, ff.src, ff.weight, ff.style, resource_root);
            }
        }
    }
    last_font_generation_ = render::getFontRegistryGeneration();

    open_select_element.reset();
    hovered_element.reset();
    active_element.reset();
    native_tooltip_node.reset();
    native_tooltip_target.reset();
    textarea_resize = TextareaResizeState{};

    watched_tsfg_modules_.clear();
    if (script_bridge) {
        if (script_engine) {
            script_engine->unloadModulesForView(script_bridge->getViewId());
        }
        script_bridge->resetForNewDOM();
        script_bridge->resetFetches();
    }

    invalidate(InvalidationKind::Full, nullptr, "loadHTML");
    (void)animation_controller.update(tickUpdateWallTimeSec());

    if (auto root = dom_manager->getRoot()) {
        root->markLayoutDirty();
    }

    // Prime layout + scroll metrics once so early scripts observe valid layout boxes.
    if (layout_engine && painter) {
        if (auto root2 = dom_manager->getRoot()) {
            if (root2->isLayoutDirty()) {
                DONG_PROFILE_SCOPE_CAT("Layout::primeInitial", "init");
                layout_engine->calculateLayout(root2, static_cast<float>(width), static_cast<float>(height));
                root2->clearLayoutDirtyRecursive();
            }
            syncPainterEditingState(true);
            painter->setTextRendererMode(text_renderer_mode);
            painter->buildDisplayList(root2, layout_engine.get());
        }
    }

    if (auto root3 = dom_manager->getRoot()) {
        if (dom::SceneCompiler::canCompile(root3) && dom::SceneCompiler::compile(root3, scene_graph_)) {
            scene_mode_active_ = true;
            DONG_LOG_INFO("[EngineView] Scene mode activated (%zu nodes)", scene_graph_.nodeCount());
        }
    }

    if (!view_name.empty() && script_bridge) {
        ensureScriptBridgeInitialized();
        script_bridge->registerAsNamedView();
    }

    loadDocumentTsfgScripts();

    if (!view_name.empty() && script_bridge) {
        script_bridge->registerAsNamedView();
    }

    flushStyleLayoutAfterScripts();
    applyDocumentAutofocus();
    return true;
}

void EngineView::Impl::resize(uint32_t new_width, uint32_t new_height) {
    if (new_width == width && new_height == height) return;

    width = new_width;
    height = new_height;

    if (render_surface && render_surface->getType() == render::RenderSurface::Type::CPU_BUFFER) {
        static_cast<render::CPUBufferSurface*>(render_surface.get())->resize(width, height);
    }

    invalidate(InvalidationKind::Full, nullptr, "resize");

    if (dom_manager) {
        if (auto* se = dom_manager->getStyleEngine()) {
            se->setViewportSize(static_cast<float>(width), static_cast<float>(height));
        }
    }

    auto root = dom_manager ? dom_manager->getRoot() : nullptr;
    if (root) {
        root->markStyleDirty();
        root->markLayoutDirty();
    }

    if (script_bridge && script_engine && dom_manager) {
        auto bodies = dom_manager->getElementsByTagName("body");
        DOMNodePtr target = !bodies.empty() ? bodies[0] : root;
        if (target) {
            ensureScriptBridgeInitialized();
            uint64_t nid = script_bridge->getNodeIdFor(target);
            if (nid) {
                script_bridge->dispatchSimpleEvent(nid, "resize");
            }
        }
    }
}

bool EngineView::Impl::setGPU(void* device, void* window) {
    if (!device || !window) return false;
    external_gpu_device = device;
    external_window = window;
    use_gpu = true;
    markNeedsRepaint();
    return true;
}

void EngineView::Impl::setCurrentFragment(const std::string& fragment) {
    current_fragment = fragment;
    smooth_scroll_scan_needed_ = true;
    if (!dom_manager) return;
    if (auto* doc_ctx = dom_manager->getDocumentContext()) {
        doc_ctx->setCurrentFragment(fragment);
    }
    if (auto root = dom_manager->getRoot()) {
        root->markStyleDirty();
        if (auto* se = dom_manager->getStyleEngine()) {
            se->computeStylesIncremental(root);
            root->clearStyleDirtyRecursive();
        }
    }
    invalidate(InvalidationKind::Style, nullptr, "fragment");
}

double EngineView::Impl::tickUpdateWallTimeSec() {
    static auto start_time = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    const double current_time = std::chrono::duration<double>(now - start_time).count();
    last_wall_time_sec = current_time;
    return current_time;
}

void EngineView::Impl::tickAdvanceSmoothScroll(double current_time) {
    if ((!has_smooth_scroll_ && !smooth_scroll_scan_needed_) || !dom_manager) return;
    auto root_for_scroll = dom_manager->getRoot();
    if (!root_for_scroll) return;

    bool any_active = false;
    bool any_changed = false;
    updateSmoothScrollRecursive(root_for_scroll, current_time, any_active, any_changed);
    has_smooth_scroll_ = any_active;
    smooth_scroll_scan_needed_ = false;
    if (any_active || any_changed) {
        invalidate(InvalidationKind::Paint, nullptr, "smooth_scroll");
    }
}

void EngineView::Impl::tickComputeStylesIfNeeded() {
    if (scene_mode_active_ || !dom_manager) return;
    auto root = dom_manager->getRoot();
    if (!root || (!root->isStyleDirty() && !root->isStyleSubtreeDirty())) return;

    bool layout_also_dirty = root->isLayoutDirty();
    if (auto* se = dom_manager->getStyleEngine()) {
        DONG_PROFILE_SCOPE_CAT("Style::compute", "style");
        se->computeStylesIncremental(root);
    }
    root->clearStyleDirtyRecursive();

    if (!layout_also_dirty && !root->isLayoutDirty()) {
        std::vector<DOMNodePtr> paint_dirty_nodes;
        std::function<void(const DOMNodePtr&)> collect_paint = [&](const DOMNodePtr& n) {
            if (!n) return;
            if (n->isPaintDirty()) {
                paint_dirty_nodes.push_back(n);
                n->clearPaintDirty();
            }
            for (const auto& c : n->getChildren()) collect_paint(c);
        };
        collect_paint(root);

        if (!paint_dirty_nodes.empty()) {
            for (const auto& ptr : paint_dirty_nodes) {
                invalidate(InvalidationKind::Paint, ptr, "style_paint_only");
            }
        } else {
            invalidate(InvalidationKind::Paint, nullptr, "style_no_paint_nodes");
        }
    }
}

void EngineView::Impl::dispatchAnimationDomEvent(const DOMNodePtr& node,
                                                 const std::string& event_name) {
    if (!node || event_name.empty()) return;

    if (event_dispatcher) {
        const dom::EventType ev_type = dom::EventDispatcher::stringToEventType(event_name);
        dom::Event ev = event_dispatcher->createEvent(ev_type);
        ev.type_name = event_name;
        ev.target = node;
        ev.current_target = node;
        ev.bubbles = true;
        ev.is_trusted = true;
        event_dispatcher->dispatch(ev);
    } else if (script_bridge && script_engine) {
        dispatchSimpleEventForNode(node, event_name.c_str());
    }
}

void EngineView::Impl::tickAdvanceAnimations(double current_time) {
    if (scene_mode_active_) return;
    auto res = animation_controller.update(current_time);
    if (res.any_layout_dirty) {
        if (auto root = dom_manager ? dom_manager->getRoot() : nullptr) {
            root->markLayoutDirty();
        }
        invalidate(InvalidationKind::Layout, nullptr, "css_animation_layout");
    } else if (res.any_paint_dirty) {
        invalidate(InvalidationKind::Paint, nullptr, "css_animation_paint");
    }
}

void EngineView::Impl::tickComputeLayoutIfNeeded() {
    if (scene_mode_active_ || !layout_engine || !dom_manager) return;
    auto root = dom_manager->getRoot();
    if (!root || !root->isLayoutDirty()) return;

    DONG_PROFILE_SCOPE_CAT("Layout::calculate", "layout");
    layout_engine->calculateLayout(root, static_cast<float>(width), static_cast<float>(height));
    root->clearLayoutDirtyRecursive();
    dialog_scan_needed_ = true;
    invalidate(InvalidationKind::Layout, nullptr, "dom_mutation");
}

void EngineView::Impl::tickSyncDialogTopLayer() {
    if (script_bridge && script_bridge->consumePendingDialogScan()) {
        dialog_scan_needed_ = true;
    }
    if ((!dialog_scan_needed_ && !has_dialog_elements_ && top_layer.empty()) || !dom_manager) return;
    auto root = dom_manager->getRoot();
    if (!root) return;

    top_layer.clear();
    bool found_any_dialog = false;
    std::function<void(const DOMNodePtr&)> scan = [&](const DOMNodePtr& node) {
        if (!node) return;
        if (node->getTagName() == "dialog") {
            found_any_dialog = true;
            auto* state = dom::getDialogState(node);
            if (state && state->isOpen() && state->isModal()) {
                top_layer.push_back(node);
            }
        }
        for (const auto& child : node->getChildren()) scan(child);
    };
    scan(root);
    has_dialog_elements_ = found_any_dialog;
    dialog_scan_needed_ = false;

    DOMNodePtr top_modal = top_layer.empty() ? nullptr : top_layer.back();
    if (focus_manager) focus_manager->setModalDialogRoot(top_modal);
    if (auto* doc_ctx = dom_manager->getDocumentContext()) {
        doc_ctx->setModalDialogRoot(top_modal);
    }
}

void EngineView::Impl::appendSceneAndOverlay(render::OverlayDraw& overlay) {
    if (!scene_graph_.empty()) {
        const auto& scene_items = scene_graph_.buildDisplayItems();
        if (!scene_items.empty()) painter->appendOverlayItems(scene_items);
    }
    if (world_text_mgr && world_text_mgr->count() > 0) {
        world_text_mgr->setViewport(static_cast<float>(width), static_cast<float>(height));
        render::DisplayListBuilder wt_builder;
        world_text_mgr->buildDisplayItems(wt_builder, text_shaper_hit_);
        if (!wt_builder.get().items.empty()) painter->appendOverlayItems(wt_builder.get().items);
    }
    if (!overlay.empty()) {
        painter->appendOverlayItems(overlay.items());
        overlay.clearDirty();
    }
}

void EngineView::Impl::tickGenerateCommandsIfNeeded(bool force_headless_emit) {
    commands_regenerated_this_tick_ = false;
    auto& overlay = overlay_draw;

    bool overlay_dirty = overlay.isDirty();
    bool scene_dirty = scene_graph_.isDirty();
    bool world_text_active = world_text_mgr && world_text_mgr->count() > 0;
    bool dom_dirty = commands_dirty_;

    // Fast path: only overlay/scene/world-text changed, DOM display list still valid
    if ((overlay_dirty || scene_dirty || world_text_active) && !dom_dirty && dom_display_list_valid_) {
        DONG_PROFILE_SCOPE_CAT("Render::overlayOnly", "render");
        painter->restoreDisplayList(cached_dom_display_items_);
        appendSceneAndOverlay(overlay);
        if (!cached_cmd_list) cached_cmd_list = std::make_unique<render::GPUCommandList>();
        render::GPUCompiler compiler;
        compiler.compile(painter->getDisplayList(), *cached_cmd_list, &painter->getLayerTree());
        resolveImagePathsInCommandList(*cached_cmd_list, resource_root);
        commands_regenerated_this_tick_ = true;
        return;
    }

    if (overlay_dirty || scene_dirty || world_text_active || (force_headless_emit && !cached_cmd_list)) {
        dom_dirty = true;
    }
    if (!((use_gpu || force_headless_emit) && dom_dirty && dom_manager && layout_engine && painter)) return;

    DONG_PROFILE_SCOPE_CAT("Render::generateCommands", "render");
    auto root = dom_manager->getRoot();
    if (!root) return;

    syncPainterEditingState(false);
    painter->setTextRendererMode(text_renderer_mode);

    bool using_partial_repaint = false;
    std::unordered_set<const void*> live_dirty_ptrs;
    std::unordered_set<const void*> dirty_ancestors;
    if (isPaintOnlyInvalidation() && !dirty_nodes_full_ && !dirty_nodes_.empty()) {
        bool any_expired = false;
        for (const auto& weak : dirty_nodes_) {
            auto dirty_node = weak.lock();
            if (!dirty_node) {
                any_expired = true;
                continue;
            }
            live_dirty_ptrs.insert(dirty_node.get());
            for (auto p = dirty_node->getParent(); p; p = p->getParent()) {
                dirty_ancestors.insert(p.get());
            }
        }
        if (!any_expired && !live_dirty_ptrs.empty()) {
            painter->setDirtyNodes(live_dirty_ptrs, dirty_ancestors);
            using_partial_repaint = true;
        }
    }

    if (scene_mode_active_) {
        painter->clearDisplayList();
    } else {
        painter->buildDisplayList(root, layout_engine.get());
    }

    if (using_partial_repaint) {
        DONG_LOG_DEBUG("[P0-6 partial] skipped=%u repainted=%u",
                      painter->getLastPartialSkipCount(),
                      painter->getLastPartialRepaintCount());
    }

    cached_dom_display_items_ = painter->getDisplayList().items;
    dom_display_list_valid_ = true;
    appendSceneAndOverlay(overlay);

    if (devtools_overlay.isVisible()) {
        devtools_overlay.setRoot(dom_manager->getRoot());
        devtools_overlay.setViewport(static_cast<float>(width), static_cast<float>(height));
        devtools_overlay.setMetrics(0, static_cast<uint32_t>(painter->getDisplayList().items.size()), 0.0f);
        render::DisplayListBuilder devtools_builder;
        devtools_overlay.buildOverlay(devtools_builder);
        painter->appendOverlayItems(devtools_builder.get().items);
    }

    if (!cached_cmd_list) cached_cmd_list = std::make_unique<render::GPUCommandList>();
    render::GPUCompiler compiler;
    compiler.compile(painter->getDisplayList(), *cached_cmd_list, &painter->getLayerTree());
    resolveImagePathsInCommandList(*cached_cmd_list, resource_root);
    commands_dirty_ = false;

    if (!pending_invalidations_.empty()) {
        invalidation_count_this_tick_ = static_cast<uint32_t>(pending_invalidations_.size());
        if (isPaintOnlyInvalidation()) {
            paint_only_tick_count_++;
            layout_skip_count_++;
        } else {
            full_repaint_count_++;
        }
        pending_invalidations_.clear();
        dirty_nodes_.clear();
        dirty_nodes_full_ = true;
    }

    commands_regenerated_this_tick_ = true;
}

void EngineView::Impl::tickExecuteGPUCommandsIfReady() {
    if (!(use_gpu && cached_cmd_list && !commands_dirty_)) return;
    DongGPUDriver* driver = dong_platform_get_gpu_driver(dong_platform_get());
    if (!driver) {
        DONG_LOG_WARN("[tick] GPU driver not available");
        return;
    }
    if (commands_regenerated_this_tick_ || video_uploaded_this_tick_) {
        DONG_PROFILE_SCOPE_CAT("GPU::execute", "render");
        (void)dong_gpu_execute(driver, cached_cmd_list.get());
        idle_frame_count_ = 0;
    } else if (idle_frame_count_ < 2) {
        DONG_PROFILE_SCOPE_CAT("GPU::presentOnly", "render");
        static render::GPUCommandList empty_list;
        empty_list.reset();
        (void)dong_gpu_execute(driver, &empty_list);
        ++idle_frame_count_;
    }
}

bool EngineView::Impl::tick() {
    DONG_PROFILE_SCOPE_CAT("EngineView::tick", "frame");
    const auto frame_t0 = std::chrono::steady_clock::now();
    const uint64_t gc_before = getGcAllocCount();
    uint64_t fuel_before = 0u;
    bool has_fuel_before = false;
    if (script_engine && script_engine->isValid()) {
        TsfgEngineStats st_before{};
        if (script_engine->getRuntimeStats(st_before)) {
            fuel_before = st_before.total_fuel_consumed;
            has_fuel_before = true;
        }
    }
    uint32_t dirty_before_layout = 0u;

    const double current_time = tickUpdateWallTimeSec();
    tickUpdateCaretBlink(current_time);
    { DONG_PROFILE_SCOPE_CAT("SmoothScroll", "tick"); tickAdvanceSmoothScroll(current_time); }
    { DONG_PROFILE_SCOPE_CAT("SyncVideos", "tick"); tickSyncVideos(current_time); }
    { DONG_PROFILE_SCOPE_CAT("UploadVideoFrames", "tick"); tickUploadVideoFramesIfNeeded(); }
    double script_ms = 0.0;
    {
        DONG_PROFILE_SCOPE_CAT("ScriptTasks", "tick");
        auto t0 = std::chrono::steady_clock::now();
        tickProcessScriptTasks();
        script_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    double style_ms = 0.0;
    {
        DONG_PROFILE_SCOPE_CAT("ComputeStyles", "tick");
        auto t0 = std::chrono::steady_clock::now();
        tickComputeStylesIfNeeded();
        style_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    { DONG_PROFILE_SCOPE_CAT("AdvanceAnimations", "tick"); tickAdvanceAnimations(current_time); }
    syncFontRegistryGenerationIfChanged();
    double layout_ms = 0.0;
    {
        DONG_PROFILE_SCOPE_CAT("ComputeLayout", "tick");
        if (dom_manager) {
            if (auto root = dom_manager->getRoot(); root && root->isLayoutDirty()) {
                dirty_before_layout = devtools::countLayoutDirtyNodes(root);
            }
        }
        auto t0 = std::chrono::steady_clock::now();
        tickComputeLayoutIfNeeded();
        layout_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    { DONG_PROFILE_SCOPE_CAT("SyncDialogTopLayer", "tick"); tickSyncDialogTopLayer(); }
    prewarmVisibleTextCache();
    double paint_ms = 0.0;
    {
        DONG_PROFILE_SCOPE_CAT("GenerateCommands", "tick");
        auto t0 = std::chrono::steady_clock::now();
        tickGenerateCommandsIfNeeded(false);
        paint_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    if (commands_regenerated_this_tick_ && (style_ms > 0.01 || layout_ms > 0.01 || paint_ms > 0.01)) {
        DONG_LOG_DEBUG("[P0-6 metrics] style=%.2fms layout=%.2fms paint+compile=%.2fms total=%.2fms",
                      style_ms, layout_ms, paint_ms, style_ms + layout_ms + paint_ms);
    }
    { DONG_PROFILE_SCOPE_CAT("ExecuteGPU", "tick"); tickExecuteGPUCommandsIfReady(); }

    const double frame_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - frame_t0).count();
    const uint64_t gc_after = getGcAllocCount();
    const uint64_t gc_delta_u64 = (gc_after >= gc_before) ? (gc_after - gc_before) : 0u;
    uint64_t fuel_used = 0u;
    if (script_engine && script_engine->isValid() && script_engine->loadedModuleCount() > 0) {
        TsfgEngineStats st_after{};
        if (has_fuel_before && script_engine->getRuntimeStats(st_after) &&
            st_after.total_fuel_consumed >= fuel_before) {
            fuel_used = st_after.total_fuel_consumed - fuel_before;
        } else {
            const uint64_t budget = script_engine->fuelBudget();
            const uint64_t rem = tsfg_rt_get_fuel(script_engine->rawEngine());
            if (rem <= budget) {
                fuel_used = budget - rem;
            }
        }
    }

    last_devtools_timing_.frame_ms = static_cast<float>(frame_ms);
    last_devtools_timing_.layout_ms = static_cast<float>(layout_ms);
    last_devtools_timing_.paint_ms = static_cast<float>(paint_ms);
    last_devtools_timing_.script_ms = static_cast<float>(script_ms);
    last_devtools_timing_.layout_dirty_nodes = dirty_before_layout;
    last_devtools_timing_.gc_alloc_frame_delta =
        static_cast<uint32_t>(std::min<uint64_t>(gc_delta_u64, UINT32_MAX));
    last_devtools_timing_.fuel_used_frame = fuel_used;
    return true;
}

void EngineView::Impl::ensureDomReadyForInspection() {
    if (!dom_manager) return;
    if (script_bridge) {
        script_bridge->flushPendingStyles();
    }
    auto root = dom_manager->getRoot();
    if (!root) return;
    if (root->isStyleDirty() || root->isStyleSubtreeDirty()) {
        if (auto* se = dom_manager->getStyleEngine()) {
            se->computeStylesIncremental(root);
        }
        root->clearStyleDirtyRecursive();
    }
    if (layout_engine && root->isLayoutDirty()) {
        layout_engine->calculateLayout(root, static_cast<float>(width), static_cast<float>(height));
        root->clearLayoutDirtyRecursive();
    }
}

void EngineView::Impl::getDevtoolsStats(dong_devtools_frame_stats_t& out_stats) const {
    devtools::collectFrameStats(
        last_devtools_timing_,
        dom_manager.get(),
        cached_cmd_list.get(),
        shared_context,
        script_engine,
        out_stats);
}

uint64_t EngineView::Impl::hitTestNodeId(int32_t x, int32_t y) {
    if (!dom_manager || !layout_engine || !script_bridge) {
        return 0u;
    }
    ensureDomReadyForInspection();
    auto hit = hitTestElementAt(dom_manager.get(), layout_engine.get(), x, y);
    if (!hit) {
        return 0u;
    }
    ensureScriptBridgeInitialized();
    return script_bridge->getNodeIdFor(hit);
}

bool EngineView::Impl::inspectNodeJson(uint64_t node_id, std::string& out_json) {
    out_json.clear();
    if (!dom_manager || !script_bridge) {
        return false;
    }
    ensureDomReadyForInspection();
    ensureScriptBridgeInitialized();

    DOMNodePtr target;
    if (node_id == 0u) {
        auto bodies = dom_manager->getElementsByTagName("body");
        target = !bodies.empty() ? bodies[0] : dom_manager->getRoot();
    } else {
        target = script_bridge->findNodeById(node_id);
    }
    if (!target) {
        return false;
    }
    return devtools::serializeNodeInspectJson(
        target,
        dom_manager.get(),
        layout_engine.get(),
        script_bridge.get(),
        static_cast<float>(width),
        static_cast<float>(height),
        out_json);
}

bool EngineView::Impl::devtoolsSetInlineStyle(uint64_t node_id, const char* prop, const char* value) {
    if (!dom_manager || !script_bridge || node_id == 0u || !prop || !prop[0]) {
        return false;
    }
    ensureScriptBridgeInitialized();
    const auto node = script_bridge->findNodeById(node_id);
    if (!node) {
        return false;
    }
    const std::string val_str = value ? std::string(value) : std::string();
    script_bridge->styleSet(node_id, prop, val_str);
    flushStyleLayoutAfterScripts();
    ensureDomReadyForInspection();
    return true;
}

// ============================================================================
// EngineView Public Facade
// ============================================================================

EngineView::EngineView(uint32_t width, uint32_t height,
                       std::shared_ptr<DongContext> shared_context)
    : impl_(std::make_unique<Impl>(width, height, nullptr, nullptr, std::move(shared_context))) {}

EngineView::EngineView(uint32_t width, uint32_t height,
                       script::ScriptEngine* shared_script_engine,
                       std::shared_ptr<DongContext> shared_context)
    : impl_(std::make_unique<Impl>(width, height, nullptr, shared_script_engine, std::move(shared_context))) {}

EngineView::EngineView(uint32_t width, uint32_t height,
                       std::shared_ptr<script::ScriptEngine> shared_script_engine,
                       std::shared_ptr<DongContext> shared_context)
    : impl_(std::make_unique<Impl>(width, height, std::move(shared_script_engine), nullptr, std::move(shared_context))) {}

EngineView::~EngineView() = default;

bool EngineView::isInitialized() const { return impl_ ? impl_->ctx.isInitialized() : false; }

void EngineView::setResourceRoot(const char* root) {
    if (!impl_) return;
    impl_->resource_root = root ? root : "";
    if (impl_->dom_manager) impl_->dom_manager->setResourceRoot(impl_->resource_root);
    if (impl_->painter) impl_->painter->setResourceRoot(impl_->resource_root);
}

void EngineView::setPlugin(const dong_plugin_vtable_t* plugin, void* plugin_user) {
    if (impl_) impl_->setPlugin(plugin, plugin_user);
}

const char* EngineView::getCursorAt(int32_t x, int32_t y) {
    return impl_ ? impl_->getCursorAt(x, y) : "auto";
}

bool EngineView::loadHTML(const char* html) { return impl_ ? impl_->loadHTML(html) : false; }
void EngineView::resize(uint32_t width, uint32_t height) { if (impl_) impl_->resize(width, height); }
bool EngineView::setGPU(void* gpu_device, void* window) { return impl_ ? impl_->setGPU(gpu_device, window) : false; }
bool EngineView::tick() { return impl_ ? impl_->tick() : false; }
void EngineView::sendMouseMove(int32_t x, int32_t y) { if (impl_) impl_->sendMouseMove(x, y); }
void EngineView::sendMouseButton(int32_t button, bool pressed) { if (impl_) impl_->sendMouseButton(button, pressed); }
void EngineView::sendMouseWheel(float delta_x, float delta_y) { if (impl_) impl_->sendMouseWheel(delta_x, delta_y); }
void EngineView::sendKey(uint32_t key_code, bool pressed) { if (impl_) impl_->sendKey(key_code, pressed); }
void EngineView::sendText(const char* text) { if (impl_) impl_->sendText(text); }
void EngineView::setCurrentFragment(const std::string& fragment) { if (impl_) impl_->setCurrentFragment(fragment); }
void EngineView::sendTextEditing(const char* text, int32_t cursor, int32_t selection_length) { if (impl_) impl_->sendTextEditing(text, cursor, selection_length); }
bool EngineView::focusNav(int dir) { return impl_ ? impl_->focusNav(dir) : false; }
bool EngineView::sendGamepadButton(int32_t gamepad_id, int button, bool pressed) { return impl_ ? impl_->sendGamepadButton(gamepad_id, button, pressed) : false; }
bool EngineView::loadTsfgModule(const char* module_path, const char* aot_path) { return impl_ ? impl_->loadTsfgModule(module_path, aot_path) : false; }
bool EngineView::loadTsfgBytecode(const char* module_name, const uint8_t* bytecode_ptr, size_t bytecode_len) { return impl_ ? impl_->loadTsfgBytecode(module_name, bytecode_ptr, bytecode_len) : false; }
bool EngineView::loadTsfgStaticModule(const char* module_slug) { return impl_ ? impl_->loadTsfgStaticModule(module_slug) : false; }
bool EngineView::hotReloadTsfgBytecode(const char* module_name, const uint8_t* bytecode_ptr, size_t bytecode_len) { return impl_ ? impl_->hotReloadTsfgBytecode(module_name, bytecode_ptr, bytecode_len) : false; }
bool EngineView::completeAsyncFetch(uint32_t req_id, int32_t status_code, const char* body, size_t body_len, const char* error_msg) {
    return (impl_ && impl_->script_bridge)
        ? impl_->script_bridge->completeAsyncFetch(req_id, status_code, body, body_len, error_msg)
        : false;
}
bool EngineView::callTsfg(const char* export_name, const dong_script_arg_t* args, uint32_t argc, int64_t* out_i64_result) { return impl_ ? impl_->callTsfg(export_name, args, argc, out_i64_result) : false; }
uint64_t EngineView::getGcAllocCount() const { return impl_ ? impl_->getGcAllocCount() : 0; }
int32_t EngineView::getLastTsfgTrap() const { return impl_ ? impl_->getLastTsfgTrap() : 0; }
bool EngineView::getLastTsfgTrapInfo(dong_tsfg_trap_info_t& out_info) const {
    if (!impl_) {
        out_info = {};
        return false;
    }
    return impl_->getLastTsfgTrapInfo(out_info);
}
std::string EngineView::getLastTsfgError() const { return impl_ ? impl_->getLastTsfgError() : std::string{}; }
std::string EngineView::exportTsfgProfileJson() const { return impl_ ? impl_->exportTsfgProfileJson() : std::string{}; }
void EngineView::setHostEventCallback(dong_host_event_callback_t callback, void* user_data) {
    if (impl_ && impl_->script_bridge) {
        impl_->script_bridge->setHostEventCallback(callback, user_data);
    }
}
bool EngineView::setTsfgTpakPublicKey(const uint8_t* pubkey32) {
    return impl_ ? impl_->setTsfgTpakPublicKey(pubkey32) : false;
}
bool EngineView::setTsfgTpakBaseHash(const uint8_t* base_hash32) {
    return impl_ ? impl_->setTsfgTpakBaseHash(base_hash32) : false;
}
bool EngineView::mountTsfgTpak(const uint8_t* tpak_ptr, size_t tpak_len, uint64_t* out_epoch) {
    return impl_ ? impl_->mountTsfgTpak(tpak_ptr, tpak_len, out_epoch) : false;
}
bool EngineView::mountTsfgTpakFile(const char* tpak_path, uint64_t* out_epoch) {
    return impl_ ? impl_->mountTsfgTpakFile(tpak_path, out_epoch) : false;
}
bool EngineView::rollbackTsfgTpak(uint64_t* out_epoch) {
    return impl_ ? impl_->rollbackTsfgTpak(out_epoch) : false;
}
bool EngineView::getTsfgTpakStatus(dong_tsfg_tpak_status_t& out_status) const {
    if (!impl_) {
        out_status = {};
        return false;
    }
    return impl_->getTsfgTpakStatus(out_status);
}
bool EngineView::hasPendingTsfgHotReload() const {
    return impl_ ? impl_->hasPendingTsfgHotReload() : false;
}
bool EngineView::commitPendingTsfgHotReload(dong_tsfg_hot_reload_stats_t* out_stats) {
    return impl_ ? impl_->commitPendingTsfgHotReload(out_stats) : false;
}
bool EngineView::discardPendingTsfgHotReload() {
    return impl_ ? impl_->discardPendingTsfgHotReload() : false;
}
bool EngineView::setTsfgAllocator(const dong_tsfg_allocator_t* allocator) {
    return impl_ ? impl_->setTsfgAllocator(allocator) : false;
}

const void* EngineView::getCommandList() const {
    return (impl_ && impl_->cached_cmd_list) ? impl_->cached_cmd_list.get() : nullptr;
}

const dong_draw_cmd_t* EngineView::getDrawListCommands(uint32_t* out_count) {
    if (!impl_ || !out_count) {
        if (out_count) *out_count = 0;
        return nullptr;
    }
    // Re-sync layout & display list if memory fonts or host text provider changed since last frame.
    if (render::getFontRegistryGeneration() != impl_->last_font_generation_) {
        impl_->syncFontRegistryGenerationIfChanged();
        impl_->tickComputeLayoutIfNeeded();
    }
    // Allow headless C ABI consumers (without setGPU) to emit draw lists on demand.
    if (!impl_->cached_cmd_list || impl_->commands_dirty_) {
        impl_->tickGenerateCommandsIfNeeded(true);
    }
    if (!impl_->cached_cmd_list) {
        *out_count = 0;
        return nullptr;
    }
    impl_->drawlist_emitter_.emit(
        *impl_->cached_cmd_list,
        impl_->decal_mgr.get(),
        impl_->world_overlay_mgr.get());
    return impl_->drawlist_emitter_.getCommands(out_count);
}

bool EngineView::getDrawListTextureInfo(uint32_t image_id, dong_drawlist_texture_info_t* out_info) const {
    return impl_ ? impl_->drawlist_emitter_.getTextureInfo(image_id, out_info) : false;
}

bool EngineView::setDrawListImageDimensions(uint32_t image_id, uint32_t width, uint32_t height) {
    return impl_ ? impl_->drawlist_emitter_.setTextureDimensionsById(image_id, width, height) : false;
}

const char* EngineView::getDrawListFontPath(uint32_t font_id) const {
    return impl_ ? impl_->drawlist_emitter_.getFontPath(font_id) : nullptr;
}

bool EngineView::rasterizeGlyphBitmap(uint32_t font_id,
                                      uint32_t glyph_id,
                                      float font_size_px,
                                      uint8_t* out_buf,
                                      uint32_t out_cap,
                                      dong_glyph_bitmap_info_t* out_info) const {
    if (!impl_ || !out_info || font_id == 0u) {
        return false;
    }
    const char* font_path = impl_->drawlist_emitter_.getFontPath(font_id);
    if (!font_path || !font_path[0]) {
        return false;
    }
    return render::rasterizeGlyphBitmapFromFontPath(
        font_path, glyph_id, font_size_px, out_buf, out_cap, out_info);
}

std::shared_ptr<DongContext> EngineView::getContext() const { return impl_ ? impl_->shared_context : nullptr; }
std::shared_ptr<world::WorldTextManager> EngineView::getWorldTextManager() const { return impl_ ? impl_->world_text_mgr : nullptr; }
std::shared_ptr<world::DecalManager> EngineView::getDecalManager() const { return impl_ ? impl_->decal_mgr : nullptr; }
std::shared_ptr<world::WorldOverlayManager> EngineView::getWorldOverlayManager() const { return impl_ ? impl_->world_overlay_mgr : nullptr; }
void EngineView::invalidateCommands() {
    if (!impl_) return;
    impl_->syncFontRegistryGenerationIfChanged();
    impl_->markNeedsRepaint();
}

void EngineView::setViewName(const char* name) {
    if (impl_ && name) {
        impl_->view_name = name;
        if (impl_->script_bridge) impl_->script_bridge->setViewName(name);
    }
}

script::ScriptEngine* EngineView::getScriptEngine() const { return impl_ ? impl_->script_engine : nullptr; }
std::shared_ptr<script::ScriptEngine> EngineView::getSharedScriptEngine() const {
    return impl_ ? impl_->owned_script_engine : nullptr;
}
dom::Manager* EngineView::getDOMManager() const { return impl_ ? impl_->dom_manager.get() : nullptr; }
dom::EventDispatcher* EngineView::getEventDispatcher() const { return impl_ ? impl_->event_dispatcher.get() : nullptr; }
dom::FocusManager* EngineView::getFocusManager() const { return impl_ ? impl_->focus_manager.get() : nullptr; }
script::ScriptHostBridge* EngineView::getScriptHostBridge() const { return impl_ ? impl_->script_bridge.get() : nullptr; }
void EngineView::setTextRendererMode(render::TextRendererMode mode) { if (impl_) impl_->text_renderer_mode = mode; }
render::TextRendererMode EngineView::getTextRendererMode() const { return impl_ ? impl_->text_renderer_mode : render::TextRendererMode::Auto; }

void EngineView::getDevtoolsStats(dong_devtools_frame_stats_t& out_stats) const {
    if (!impl_) {
        out_stats = {};
        return;
    }
    impl_->getDevtoolsStats(out_stats);
}

uint64_t EngineView::hitTestNodeId(int32_t x, int32_t y) {
    return impl_ ? impl_->hitTestNodeId(x, y) : 0u;
}

bool EngineView::inspectNodeJson(uint64_t node_id, std::string& out_json) {
    if (!impl_) {
        out_json.clear();
        return false;
    }
    return impl_->inspectNodeJson(node_id, out_json);
}

bool EngineView::devtoolsSetInlineStyle(uint64_t node_id, const char* prop, const char* value) {
    return impl_ ? impl_->devtoolsSetInlineStyle(node_id, prop, value) : false;
}

} // namespace dong
