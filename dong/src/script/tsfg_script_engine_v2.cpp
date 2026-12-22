#include "tsfg_script_engine_v2.hpp"

#include "../core/log.h"
#include "dong_platform.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

namespace dong::script {

namespace {

std::atomic<size_t> g_default_heap_bytes{16u * 1024u * 1024u};
std::atomic<size_t> g_default_arena_bytes{1024u * 1024u};

void tsfgLogBridge(TsfgEngineHandle /*eng*/,
                   int32_t level,
                   const uint8_t* msg_utf8,
                   uint32_t byte_len,
                   void* /*user_data*/) {
    if (!msg_utf8 || byte_len == 0u) return;
    std::string msg(reinterpret_cast<const char*>(msg_utf8), byte_len);
    if (level >= 3) {
        DONG_LOG_ERROR("[tsfg] %s", msg.c_str());
    } else if (level == 2) {
        DONG_LOG_WARN("[tsfg] %s", msg.c_str());
    } else {
        DONG_LOG_INFO("[tsfg] %s", msg.c_str());
    }
}

bool envFlagTrue(const char* name) noexcept {
    const char* v = std::getenv(name);
    if (!v || !v[0]) return false;
    return !(v[0] == '0' && v[1] == '\0');
}

struct WireReader {
    const uint8_t* ptr = nullptr;
    size_t len = 0;
    size_t pos = 0;

    bool has(size_t n) const noexcept { return n <= (len - pos); }

    bool readU8(uint8_t& out) noexcept {
        if (!has(1u)) return false;
        out = ptr[pos++];
        return true;
    }

    bool readU16(uint16_t& out) noexcept {
        if (!has(2u)) return false;
        out = static_cast<uint16_t>(ptr[pos]) |
              (static_cast<uint16_t>(ptr[pos + 1u]) << 8u);
        pos += 2u;
        return true;
    }

    bool readU32(uint32_t& out) noexcept {
        if (!has(4u)) return false;
        out = static_cast<uint32_t>(ptr[pos]) |
              (static_cast<uint32_t>(ptr[pos + 1u]) << 8u) |
              (static_cast<uint32_t>(ptr[pos + 2u]) << 16u) |
              (static_cast<uint32_t>(ptr[pos + 3u]) << 24u);
        pos += 4u;
        return true;
    }

    bool readU64(uint64_t& out) noexcept {
        uint32_t lo = 0, hi = 0;
        if (!readU32(lo) || !readU32(hi)) return false;
        out = (static_cast<uint64_t>(hi) << 32u) | static_cast<uint64_t>(lo);
        return true;
    }

    bool readF32(float& out) noexcept {
        uint32_t bits = 0;
        if (!readU32(bits)) return false;
        std::memcpy(&out, &bits, sizeof(float));
        return true;
    }

    bool readStr(size_t n, std::string_view& out) noexcept {
        if (!has(n)) return false;
        out = std::string_view(reinterpret_cast<const char*>(ptr + pos), n);
        pos += n;
        return true;
    }
};

std::string_view uiEventKindToName(DongUiEventKind kind) noexcept {
    switch (kind) {
        case DONG_EVT_CLICK:        return "click";
        case DONG_EVT_DOUBLE_CLICK: return "dblclick";
        case DONG_EVT_MOUSE_DOWN:   return "mousedown";
        case DONG_EVT_MOUSE_UP:     return "mouseup";
        case DONG_EVT_MOUSE_MOVE:   return "mousemove";
        case DONG_EVT_MOUSE_ENTER:  return "mouseenter";
        case DONG_EVT_MOUSE_LEAVE:  return "mouseleave";
        case DONG_EVT_POINTER_OVER: return "mouseover";
        case DONG_EVT_POINTER_OUT:  return "mouseout";
        case DONG_EVT_WHEEL:        return "wheel";
        case DONG_EVT_KEY_DOWN:     return "keydown";
        case DONG_EVT_KEY_UP:       return "keyup";
        case DONG_EVT_KEY_PRESS:    return "keypress";
        case DONG_EVT_TEXT_INPUT:
        case DONG_EVT_INPUT:        return "input";
        case DONG_EVT_CHANGE:       return "change";
        case DONG_EVT_FOCUS:        return "focus";
        case DONG_EVT_BLUR:         return "blur";
        case DONG_EVT_SUBMIT:       return "submit";
        case DONG_EVT_SCROLL:       return "scroll";
        default:                    return {};
    }
}

DongUiEventKind nameToUiEventKind(std::string_view name) noexcept {
    if (name == "click") return DONG_EVT_CLICK;
    if (name == "dblclick") return DONG_EVT_DOUBLE_CLICK;
    if (name == "mousedown") return DONG_EVT_MOUSE_DOWN;
    if (name == "mouseup") return DONG_EVT_MOUSE_UP;
    if (name == "mousemove") return DONG_EVT_MOUSE_MOVE;
    if (name == "mouseenter") return DONG_EVT_MOUSE_ENTER;
    if (name == "mouseleave") return DONG_EVT_MOUSE_LEAVE;
    if (name == "mouseover") return DONG_EVT_POINTER_OVER;
    if (name == "mouseout") return DONG_EVT_POINTER_OUT;
    if (name == "wheel") return DONG_EVT_WHEEL;
    if (name == "keydown") return DONG_EVT_KEY_DOWN;
    if (name == "keyup") return DONG_EVT_KEY_UP;
    if (name == "keypress") return DONG_EVT_KEY_PRESS;
    if (name == "input") return DONG_EVT_INPUT;
    if (name == "change") return DONG_EVT_CHANGE;
    if (name == "focus") return DONG_EVT_FOCUS;
    if (name == "blur") return DONG_EVT_BLUR;
    if (name == "submit") return DONG_EVT_SUBMIT;
    if (name == "scroll") return DONG_EVT_SCROLL;
    return DONG_EVT_NONE;
}

std::string keyCodeToKeyName(uint32_t kc) {
    if (kc >= DONG_KEY_A && kc <= DONG_KEY_Z) {
        return std::string(1, static_cast<char>('a' + (kc - DONG_KEY_A)));
    }
    if (kc >= DONG_KEY_1 && kc <= DONG_KEY_9) {
        return std::string(1, static_cast<char>('1' + (kc - DONG_KEY_1)));
    }
    switch (kc) {
        case DONG_KEY_0:         return "0";
        case DONG_KEY_ENTER:     return "Enter";
        case DONG_KEY_ESCAPE:    return "Escape";
        case DONG_KEY_BACKSPACE: return "Backspace";
        case DONG_KEY_TAB:       return "Tab";
        case DONG_KEY_SPACE:     return " ";
        case DONG_KEY_DELETE:    return "Delete";
        case DONG_KEY_LEFT:      return "ArrowLeft";
        case DONG_KEY_RIGHT:     return "ArrowRight";
        case DONG_KEY_UP:        return "ArrowUp";
        case DONG_KEY_DOWN:      return "ArrowDown";
        case DONG_KEY_HOME:      return "Home";
        case DONG_KEY_END:       return "End";
        default:                 return {};
    }
}

uint32_t premultiplyPackedRgba8(uint32_t rgba) noexcept {
    const uint32_t r = (rgba >> 24u) & 0xFFu;
    const uint32_t g = (rgba >> 16u) & 0xFFu;
    const uint32_t b = (rgba >> 8u) & 0xFFu;
    const uint32_t a = rgba & 0xFFu;
    const uint32_t pr = (r * a + 127u) / 255u;
    const uint32_t pg = (g * a + 127u) / 255u;
    const uint32_t pb = (b * a + 127u) / 255u;
    return (pr << 24u) | (pg << 16u) | (pb << 8u) | a;
}

bool endsWithIgnoreCase(std::string_view s, std::string_view suffix) noexcept {
    if (s.size() < suffix.size()) return false;
    const size_t off = s.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        char a = s[off + i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

std::string stripPathBase(std::string_view p) {
    const size_t slash = p.find_last_of("/\\");
    const std::string_view name = (slash == std::string_view::npos) ? p : p.substr(slash + 1u);
    const size_t dot = name.find_last_of('.');
    return std::string((dot == std::string_view::npos) ? name : name.substr(0u, dot));
}

bool eqCI(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

} // namespace

void TsfgScriptEngineV2::setDefaultHeapQuota(size_t heap_bytes, size_t arena_bytes) noexcept {
    if (heap_bytes > 0u) g_default_heap_bytes.store(heap_bytes, std::memory_order_relaxed);
    if (arena_bytes > 0u) g_default_arena_bytes.store(arena_bytes, std::memory_order_relaxed);
}

bool TsfgScriptEngineV2::initRawEngine() {
    if (engine_) {
        tsfg_engine_destroy(engine_);
        engine_ = nullptr;
    }
    const size_t heap_bytes = g_default_heap_bytes.load(std::memory_order_relaxed);
    const size_t arena_bytes = g_default_arena_bytes.load(std::memory_order_relaxed);
    if (has_allocator_) {
        TsfgAllocatorDesc desc{};
        desc.struct_size = static_cast<uint32_t>(sizeof(TsfgAllocatorDesc));
        desc.user_data = allocator_.user_data;
        desc.alloc = allocator_.alloc;
        desc.realloc = allocator_.realloc;
        desc.free = allocator_.free;
        engine_ = tsfg_engine_create_with_allocator(heap_bytes, arena_bytes, 1u, &desc);
    } else {
        engine_ = tsfg_engine_create(heap_bytes, arena_bytes, 1u);
    }
    if (!engine_) {
        last_error_ = "tsfg_engine_create failed";
        DONG_LOG_ERROR("[tsfg] tsfg_engine_create failed");
        return false;
    }
    tsfg_engine_set_user_data(engine_, this);
    tsfg_engine_set_call_budget(engine_, 500000u, 64u);
    tsfg_engine_set_log_callback(engine_, &tsfgLogBridge, nullptr);
    if (envFlagTrue("DONG_PROFILER")) {
        tsfg_engine_enable_profiling(engine_, 1u);
    }
    if (!gen::DongHostBindings<TsfgScriptEngineV2>::registerAll(engine_)) {
        last_error_ = "failed to register @dong/ui host functions";
        DONG_LOG_ERROR("[tsfg] DongHostBindings::registerAll failed");
    }
    if (has_tpak_pubkey_) {
        (void)tsfg_engine_set_tpak_public_key(engine_, tpak_pubkey_);
    }
    if (has_tpak_base_hash_) {
        (void)tsfg_engine_set_tpak_base_hash(engine_, tpak_base_hash_);
    }
    return true;
}

TsfgScriptEngineV2::TsfgScriptEngineV2(DongScriptEngineV2* public_handle,
                                       DongView* primary_view,
                                       std::string primary_view_name)
    : public_handle_(public_handle) {
    if (!initRawEngine()) {
        return;
    }
    if (primary_view) {
        const std::string name = primary_view_name.empty() ? "main" : primary_view_name;
        uint32_t vid = 0u;
        (void)attachView(primary_view, name, &vid);
    }
}

TsfgScriptEngineV2::~TsfgScriptEngineV2() {
    for (auto& ve : views_) {
        if (ve.view) {
            (void)dong_event_set_callback(ve.view, nullptr, nullptr);
        }
    }
    views_.clear();
    modules_.clear();
    if (engine_) {
        tsfg_engine_destroy(engine_);
        engine_ = nullptr;
    }
}

DongResult TsfgScriptEngineV2::attachView(DongView* view,
                                          std::string_view view_name,
                                          uint32_t* out_view_id) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    for (auto& ve : views_) {
        if (ve.view == view) {
            if (!view_name.empty()) ve.name.assign(view_name.data(), view_name.size());
            if (out_view_id) *out_view_id = ve.id;
            return DONG_RESULT_OK;
        }
    }
    ViewEntry entry{};
    entry.id = next_view_id_++;
    entry.name = view_name.empty() ? ("view" + std::to_string(entry.id)) : std::string(view_name);
    entry.view = view;
    views_.push_back(std::move(entry));
    (void)dong_event_set_callback(view, &TsfgScriptEngineV2::onDongViewUiEvent, this);
    if (out_view_id) *out_view_id = views_.back().id;
    return DONG_RESULT_OK;
}

DongResult TsfgScriptEngineV2::detachView(DongView* view) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    for (size_t i = 0; i < views_.size(); ++i) {
        if (views_[i].view == view) {
            const uint32_t vid = views_[i].id;
            (void)dong_event_set_callback(view, nullptr, nullptr);
            views_.erase(views_.begin() + static_cast<std::ptrdiff_t>(i));
            listeners_.erase(
                std::remove_if(listeners_.begin(), listeners_.end(),
                               [vid](const ListenerEntry& e) { return e.view_id == vid; }),
                listeners_.end());
            return DONG_RESULT_OK;
        }
    }
    return DONG_RESULT_ERR_NOT_FOUND;
}

uint32_t TsfgScriptEngineV2::findViewId(const DongView* view) const noexcept {
    for (const auto& ve : views_) {
        if (ve.view == view) return ve.id;
    }
    return 0u;
}

TsfgScriptEngineV2::ViewEntry* TsfgScriptEngineV2::resolveView(uint32_t view_id) noexcept {
    if (views_.empty()) return nullptr;
    if (view_id == 0u) return &views_[0];
    for (auto& ve : views_) {
        if (ve.id == view_id) return &ve;
    }
    return &views_[0];
}

const TsfgScriptEngineV2::ViewEntry* TsfgScriptEngineV2::resolveView(uint32_t view_id) const noexcept {
    if (views_.empty()) return nullptr;
    if (view_id == 0u) return &views_[0];
    for (const auto& ve : views_) {
        if (ve.id == view_id) return &ve;
    }
    return &views_[0];
}

DongView* TsfgScriptEngineV2::resolveDongView(uint32_t view_id) noexcept {
    ViewEntry* ve = resolveView(view_id);
    return ve ? ve->view : nullptr;
}

DongResult TsfgScriptEngineV2::setAllocator(const DongTsfgAllocatorV2* allocator) {
    if (!modules_.empty()) {
        last_error_ = "cannot change tsfg allocator after modules are loaded";
        return DONG_RESULT_ERR_READ_ONLY;
    }
    if (allocator != nullptr) {
        if (!allocator->alloc || !allocator->free) {
            return DONG_RESULT_ERR_INVALID_ARG;
        }
        allocator_ = *allocator;
        has_allocator_ = true;
    } else {
        allocator_ = {};
        has_allocator_ = false;
    }
    return initRawEngine() ? DONG_RESULT_OK : DONG_RESULT_ERR_INTERNAL;
}

void TsfgScriptEngineV2::setHostEventCallback(DongHostEventCallbackV2 cb, void* user_data) noexcept {
    host_event_cb_ = cb;
    host_event_ud_ = user_data;
}

void TsfgScriptEngineV2::setFetchCallback(DongFetchCallbackV2 cb, void* user_data) noexcept {
    fetch_cb_ = cb;
    fetch_ud_ = user_data;
}

DongResult TsfgScriptEngineV2::completeFetch(uint32_t req_id,
                                             int32_t status,
                                             const uint8_t* body_ptr,
                                             size_t body_len,
                                             std::string_view err_utf8) {
    PendingFetchResult res{};
    res.req_id = req_id;
    res.status = status;
    if (body_ptr && body_len > 0u) {
        res.body.assign(reinterpret_cast<const char*>(body_ptr), body_len);
    }
    res.err.assign(err_utf8.data(), err_utf8.size());
    completed_fetches_.push_back(std::move(res));
    return DONG_RESULT_OK;
}

void TsfgScriptEngineV2::recordModuleDiagnostics(const TsfgModuleSlot& slot) {
    if (slot.lastTrapCode() != TSFG_TRAP_NONE) {
        last_trap_code_ = slot.lastTrapCode();
        has_last_trap_info_ = slot.hasLastTrapInfo();
        last_trap_info_ = slot.lastTrapInfo();
        last_error_ = slot.lastError();
    } else if (!slot.lastError().empty()) {
        last_trap_code_ = TSFG_TRAP_NONE;
        has_last_trap_info_ = false;
        last_trap_info_ = {};
        last_error_ = slot.lastError();
    } else {
        last_trap_code_ = TSFG_TRAP_NONE;
        has_last_trap_info_ = false;
        last_trap_info_ = {};
        last_error_.clear();
    }
}

void TsfgScriptEngineV2::initializeLoadedModule(TsfgModuleSlot& slot) {
    const uint32_t def_vid = views_.empty() ? 1u : views_[0].id;
    if (slot.exports().has___dong_init()) {
        (void)slot.exports().__dong_init(def_vid);
        (void)slot.finishTypedCall("__dong_init", slot.exports().last_status);
        recordModuleDiagnostics(slot);
    }
    if (slot.hasExport("main")) {
        const bool prev_in_call = in_script_call_;
        in_script_call_ = true;
        (void)slot.callExport("main", nullptr, 0u, nullptr, false, !prev_in_call);
        in_script_call_ = prev_in_call;
        recordModuleDiagnostics(slot);
    }
    if (slot.exports().has___dong_flush_cmds()) {
        (void)slot.exports().__dong_flush_cmds();
        (void)slot.finishTypedCall("__dong_flush_cmds", slot.exports().last_status);
    }
}

void TsfgScriptEngineV2::flushAllModuleCmds() {
    for (auto& mod : modules_) {
        if (!mod || !mod->isLoaded()) continue;
        if (mod->exports().has___dong_flush_cmds()) {
            (void)mod->exports().__dong_flush_cmds();
            (void)mod->finishTypedCall("__dong_flush_cmds", mod->exports().last_status);
            recordModuleDiagnostics(*mod);
        }
    }
}

std::string TsfgScriptEngineV2::resolveScriptPath(const DongView* view, std::string_view rel) const {
    if (rel.empty()) return {};
    if (rel.front() == '/' || rel.front() == '\\' ||
        (rel.size() >= 2u && rel[1] == ':') ||
        rel.find("://") != std::string_view::npos) {
        return std::string(rel);
    }
    if (view) {
        const std::string_view root = view->impl.resourceRoot();
        if (!root.empty()) {
            std::string out(root);
            if (out.back() != '/' && out.back() != '\\') out.push_back('/');
            out.append(rel.data(), rel.size());
            return out;
        }
    }
    return std::string(rel);
}

void TsfgScriptEngineV2::collectScriptTagsRecursive(
    DongView* view,
    DongNodeHandle node,
    std::vector<std::pair<std::string, std::string>>& out_scripts) {
    if (!view) return;
    auto& arena = view->impl.arena();
    if (!arena.isAlive(node)) return;
    if (arena.nodeKind(node) == DONG_NODE_ELEMENT) {
        const dom::ElementData* e = arena.getElement(node);
        if (e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Script)) {
            const DongAtomId type_atom = arena.atoms().intern("type");
            const DongAtomId aot_atom = arena.atoms().intern("data-aot");
            std::string_view type_v, src_v, aot_v;
            (void)arena.getAttr(node, type_atom, &type_v);
            (void)arena.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Src), &src_v);
            (void)arena.getAttr(node, aot_atom, &aot_v);
            const bool is_tsfg = eqCI(type_v, "application/tsfg") ||
                                 eqCI(type_v, "text/tsfg") ||
                                 endsWithIgnoreCase(src_v, ".tbc") ||
                                 !aot_v.empty();
            if (is_tsfg && (!src_v.empty() || !aot_v.empty())) {
                out_scripts.emplace_back(std::string(src_v), std::string(aot_v));
            }
        }
    }
    DongNodeHandle c = arena.firstChild(node);
    while (c.generation != 0u) {
        collectScriptTagsRecursive(view, c, out_scripts);
        c = arena.nextSibling(c);
    }
}

DongResult TsfgScriptEngineV2::loadScriptsFromView(DongView* view) {
    if (!engine_ || !view) return DONG_RESULT_ERR_INVALID_ARG;
    if (findViewId(view) == 0u) {
        uint32_t vid = 0u;
        (void)attachView(view, "main", &vid);
    }
    std::vector<std::pair<std::string, std::string>> scripts;
    collectScriptTagsRecursive(view, view->impl.documentHandle(), scripts);
    if (scripts.empty()) return DONG_RESULT_OK;

    const bool prefer_aot = envFlagTrue("DONG_TSFG_PREFER_AOT");
    DongResult overall = DONG_RESULT_OK;
    for (const auto& [src, aot] : scripts) {
        bool loaded = false;
        if (prefer_aot && !aot.empty()) {
            const std::string aot_path = resolveScriptPath(view, aot);
            if (loadModule(aot_path) == DONG_RESULT_OK) {
                loaded = true;
            }
        }
        if (!loaded && !src.empty()) {
            const std::string src_path = resolveScriptPath(view, src);
            if (loadModule(src_path) == DONG_RESULT_OK) {
                loaded = true;
            }
        }
        if (!loaded && !prefer_aot && !aot.empty()) {
            const std::string aot_path = resolveScriptPath(view, aot);
            if (loadModule(aot_path) == DONG_RESULT_OK) {
                loaded = true;
            }
        }
        if (!loaded) {
            overall = DONG_RESULT_ERR_NOT_FOUND;
        }
    }
    return overall;
}

DongResult TsfgScriptEngineV2::loadModule(const std::string& module_path) {
    if (!engine_ || module_path.empty()) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string mod_name = stripPathBase(module_path);

    if (endsWithIgnoreCase(module_path, ".dll") ||
        endsWithIgnoreCase(module_path, ".so") ||
        endsWithIgnoreCase(module_path, ".dylib")) {
        auto slot = std::make_unique<TsfgModuleSlot>();
        const bool bind_rt = modules_.empty();
        if (!slot->loadAotLibrary(engine_, mod_name, module_path, bind_rt)) {
            recordModuleDiagnostics(*slot);
            return DONG_RESULT_ERR_INTERNAL;
        }
        TsfgModuleSlot* raw = slot.get();
        modules_.push_back(std::move(slot));
        initializeLoadedModule(*raw);
        return DONG_RESULT_OK;
    }

    std::vector<uint8_t> bytes;
    if (!readBinaryFile(module_path, bytes) || bytes.empty()) {
        last_error_ = "failed to read tsfg module: " + module_path;
        DONG_LOG_ERROR("[tsfg] %s", last_error_.c_str());
        return DONG_RESULT_ERR_NOT_FOUND;
    }
    return loadBytecode(mod_name, bytes.data(), bytes.size());
}

DongResult TsfgScriptEngineV2::loadBytecode(const std::string& module_name,
                                            const uint8_t* ptr,
                                            size_t len) {
    if (!engine_ || !ptr || len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string name = module_name.empty() ? "module" : module_name;
    auto slot = std::make_unique<TsfgModuleSlot>();
    const bool bind_rt = modules_.empty();
    if (!slot->loadBytecode(engine_, name, ptr, len, /*auto_init=*/true, bind_rt)) {
        recordModuleDiagnostics(*slot);
        return DONG_RESULT_ERR_INTERNAL;
    }
    TsfgModuleSlot* raw = slot.get();
    modules_.push_back(std::move(slot));
    initializeLoadedModule(*raw);
    return DONG_RESULT_OK;
}

DongResult TsfgScriptEngineV2::loadStaticModule(const std::string& module_slug) {
    if (!engine_ || module_slug.empty()) return DONG_RESULT_ERR_INVALID_ARG;
    size_t count = 0u;
    const DongStaticTsfgModuleEntry* entries = dong_tsfg_get_static_modules(&count);
    if (!entries || count == 0u) {
        last_error_ = "no static tsfg modules linked";
        return DONG_RESULT_ERR_NOT_FOUND;
    }
    for (size_t i = 0; i < count; ++i) {
        if ((entries[i].slug && module_slug == entries[i].slug) ||
            (entries[i].module_name && module_slug == entries[i].module_name)) {
            auto slot = std::make_unique<TsfgModuleSlot>();
            if (!slot->loadStaticModule(engine_, entries[i])) {
                recordModuleDiagnostics(*slot);
                return DONG_RESULT_ERR_INTERNAL;
            }
            TsfgModuleSlot* raw = slot.get();
            modules_.push_back(std::move(slot));
            initializeLoadedModule(*raw);
            return DONG_RESULT_OK;
        }
    }
    last_error_ = "static tsfg module not found: " + module_slug;
    return DONG_RESULT_ERR_NOT_FOUND;
}

DongResult TsfgScriptEngineV2::hotReloadBytecode(const std::string& module_name,
                                                 const uint8_t* ptr,
                                                 size_t len) {
    if (!engine_ || !ptr || len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    PendingHotReload req{};
    req.module_name = module_name.empty() ? "module" : module_name;
    req.bytes.assign(ptr, ptr + len);
    for (auto& existing : pending_hot_reloads_) {
        if (existing.module_name == req.module_name) {
            existing.bytes = std::move(req.bytes);
            return DONG_RESULT_OK;
        }
    }
    pending_hot_reloads_.push_back(std::move(req));
    return DONG_RESULT_OK;
}

DongResult TsfgScriptEngineV2::commitPendingHotReload(DongTsfgHotReloadStatsV2* out_stats) {
    DongTsfgHotReloadStatsV2 stats{};
    if (!engine_) return DONG_RESULT_ERR_INTERNAL;

    if (tsfg_engine_has_pending_hot_reload(engine_) != 0) {
        TsfgHotReloadCommitStats rt_stats{};
        rt_stats.struct_size = static_cast<uint32_t>(sizeof(TsfgHotReloadCommitStats));
        if (tsfg_engine_commit_pending_hot_reload(engine_, &rt_stats) == TSFG_HOT_RELOAD_OK &&
            rt_stats.committed != 0u) {
            stats.batch_id = rt_stats.batch_id;
            stats.functions_committed += rt_stats.functions_committed;
            stats.committed_modules += rt_stats.modules_committed;
            hot_reload_epoch_ = rt_stats.epoch_after;
        }
    }

    auto pending = std::move(pending_hot_reloads_);
    pending_hot_reloads_.clear();
    const uint32_t def_vid = views_.empty() ? 1u : views_[0].id;

    for (auto& req : pending) {
        size_t replace_idx = modules_.size();
        for (size_t i = 0; i < modules_.size(); ++i) {
            if (modules_[i] && modules_[i]->name() == req.module_name) {
                replace_idx = i;
                break;
            }
        }
        auto next_slot = std::make_unique<TsfgModuleSlot>();
        const bool was_bound = (replace_idx < modules_.size() && modules_[replace_idx]->hasBoundRedirectTable());
        if (!next_slot->loadBytecode(engine_, req.module_name, req.bytes.data(), req.bytes.size(),
                                     /*auto_init=*/true, /*bind_redirect_table=*/false)) {
            recordModuleDiagnostics(*next_slot);
            stats.failed_modules++;
            continue;
        }
        if (replace_idx < modules_.size()) {
            if (was_bound) {
                modules_[replace_idx]->clearRedirectOwnership();
                next_slot->bindVmRedirectTable(req.bytes.data(), req.bytes.size());
            }
            modules_[replace_idx] = std::move(next_slot);
        } else {
            if (modules_.empty()) {
                next_slot->bindVmRedirectTable(req.bytes.data(), req.bytes.size());
            }
            modules_.push_back(std::move(next_slot));
        }
        auto& active = (replace_idx < modules_.size()) ? *modules_[replace_idx] : *modules_.back();
        if (active.exports().has___dong_init()) {
            (void)active.exports().__dong_init(def_vid);
            (void)active.finishTypedCall("__dong_init", active.exports().last_status);
        }
        if (active.exports().has___dong_flush_cmds()) {
            (void)active.exports().__dong_flush_cmds();
            (void)active.finishTypedCall("__dong_flush_cmds", active.exports().last_status);
        }
        stats.committed_modules++;
        hot_reload_epoch_++;
    }

    stats.pending_remaining = static_cast<uint32_t>(pending_hot_reloads_.size());
    stats.reload_epoch = hot_reload_epoch_;
    if (out_stats) *out_stats = stats;
    return (stats.failed_modules == 0u) ? DONG_RESULT_OK : DONG_RESULT_ERR_INTERNAL;
}

DongResult TsfgScriptEngineV2::discardPendingHotReload() {
    pending_hot_reloads_.clear();
    if (engine_) {
        (void)tsfg_engine_discard_pending_hot_reload(engine_);
    }
    return DONG_RESULT_OK;
}

DongResult TsfgScriptEngineV2::callExport(const char* export_name,
                                          const DongScriptArgV2* args,
                                          uint32_t argc,
                                          int64_t* out_i64_result) {
    if (!engine_ || !export_name || !export_name[0]) return DONG_RESULT_ERR_INVALID_ARG;
    if (argc > 0u && !args) return DONG_RESULT_ERR_INVALID_ARG;
    TsfgModuleSlot* target = nullptr;
    for (auto it = modules_.rbegin(); it != modules_.rend(); ++it) {
        if (*it && (*it)->isLoaded() && (*it)->hasExport(export_name)) {
            target = it->get();
            break;
        }
    }
    if (!target) {
        last_error_ = std::string("export not found: ") + export_name;
        return DONG_RESULT_ERR_NOT_FOUND;
    }

    std::vector<TsfgVal> vargs(argc);
    tsfg_rt_clear_trap_if_idle(engine_);
    ::tsfg::ScopedShadowFrame sf(engine_, vargs.empty() ? nullptr : vargs.data(), argc);
    for (uint32_t i = 0; i < argc; ++i) {
        const auto& a = args[i];
        switch (a.type) {
            case DONG_SCRIPT_ARG_I32: vargs[i] = tsfg_val_i32(a.value.i32); break;
            case DONG_SCRIPT_ARG_I64: vargs[i] = tsfg_val_i64(a.value.i64); break;
            case DONG_SCRIPT_ARG_U32: vargs[i] = tsfg_val_u32(a.value.u32); break;
            case DONG_SCRIPT_ARG_U64: vargs[i] = tsfg_val_u64(a.value.u64); break;
            case DONG_SCRIPT_ARG_F32: vargs[i] = tsfg_val_f32(a.value.f32); break;
            case DONG_SCRIPT_ARG_F64: vargs[i] = tsfg_val_f64(a.value.f64); break;
            case DONG_SCRIPT_ARG_BOOL: vargs[i] = tsfg_val_bool(a.value.boolean != 0); break;
            case DONG_SCRIPT_ARG_STRING: {
                const char* s = a.value.str ? a.value.str : "";
                void* sobj = tsfg_rt_alloc_string_utf8(
                    engine_, reinterpret_cast<const uint8_t*>(s), static_cast<uint32_t>(std::strlen(s)));
                vargs[i] = tsfg_val_string(sobj);
                break;
            }
            default:
                vargs[i] = tsfg_val_undef();
                break;
        }
    }

    TsfgVal ret = tsfg_val_undef();
    const bool prev_in_call = in_script_call_;
    in_script_call_ = true;
    const bool ok = target->callExport(export_name, vargs.empty() ? nullptr : vargs.data(), argc,
                                       &ret, true, !prev_in_call);
    recordModuleDiagnostics(*target);
    if (ok) {
        flushAllModuleCmds();
        if (out_i64_result) {
            switch (ret.tag) {
                case TSFG_TAG_I32: *out_i64_result = tsfg_val_as_i32(ret); break;
                case TSFG_TAG_U32: *out_i64_result = static_cast<int64_t>(tsfg_val_as_u32(ret)); break;
                case TSFG_TAG_I64: *out_i64_result = tsfg_val_as_i64(ret); break;
                case TSFG_TAG_U64: *out_i64_result = static_cast<int64_t>(tsfg_val_as_u64(ret)); break;
                case TSFG_TAG_BOOL: *out_i64_result = tsfg_val_as_bool(ret) ? 1 : 0; break;
                case TSFG_TAG_F32: *out_i64_result = static_cast<int64_t>(tsfg_val_as_f32(ret)); break;
                case TSFG_TAG_F64: *out_i64_result = static_cast<int64_t>(tsfg_val_as_f64(ret)); break;
                default: *out_i64_result = 0; break;
            }
        }
    }
    in_script_call_ = prev_in_call;
    return ok ? DONG_RESULT_OK : DONG_RESULT_ERR_INTERNAL;
}

DongResult TsfgScriptEngineV2::tick(float dt_ms) {
    return tickView(nullptr, dt_ms);
}

DongResult TsfgScriptEngineV2::tickView(DongView* view, float dt_ms) {
    if (!engine_) return DONG_RESULT_ERR_INTERNAL;
    if (dt_ms < 0.0f) dt_ms = 0.0f;
    clock_ms_ += static_cast<double>(dt_ms);
    const uint32_t filter_vid = view ? findViewId(view) : 0u;
    if (view && filter_vid == 0u) return DONG_RESULT_ERR_NOT_FOUND;

    // 1. Drain completed async fetches
    if (!completed_fetches_.empty()) {
        auto fetches = std::move(completed_fetches_);
        completed_fetches_.clear();
        for (const auto& f : fetches) {
            for (auto& mod : modules_) {
                if (mod && mod->isLoaded() && mod->exports().has___dong_on_fetch()) {
                    const bool ok = (f.status >= 200 && f.status < 300) && f.err.empty();
                    (void)mod->exports().__dong_on_fetch(f.req_id, f.status, ok, f.body, f.err);
                    (void)mod->finishTypedCall("__dong_on_fetch", mod->exports().last_status);
                    recordModuleDiagnostics(*mod);
                }
            }
        }
    }

    // 2. Drain due timers
    if (!timers_.empty()) {
        std::vector<std::pair<uint32_t, uint32_t>> fired;
        for (auto& t : timers_) {
            if (t.canceled) continue;
            if (filter_vid != 0u && t.view_id != filter_vid) continue;
            if (clock_ms_ >= t.fire_at_ms) {
                fired.emplace_back(t.view_id, t.timer_id);
                if (t.repeat && t.interval_ms > 0.0) {
                    t.fire_at_ms = clock_ms_ + t.interval_ms;
                } else {
                    t.canceled = true;
                }
            }
        }
        timers_.erase(
            std::remove_if(timers_.begin(), timers_.end(),
                           [](const TimerEntry& t) { return t.canceled; }),
            timers_.end());
        for (const auto& [vid, tid] : fired) {
            for (auto& mod : modules_) {
                if (mod && mod->isLoaded() && mod->exports().has___dong_on_timer()) {
                    (void)mod->exports().__dong_on_timer(static_cast<int32_t>(vid),
                                                         static_cast<int32_t>(tid));
                    (void)mod->finishTypedCall("__dong_on_timer", mod->exports().last_status);
                    recordModuleDiagnostics(*mod);
                }
            }
        }
    }

    // 3. Drain requestAnimationFrame queue
    if (!rafs_.empty()) {
        std::vector<RafEntry> due_rafs;
        std::vector<RafEntry> kept_rafs;
        for (const auto& r : rafs_) {
            if (r.canceled) continue;
            if (filter_vid == 0u || r.view_id == filter_vid) {
                due_rafs.push_back(r);
            } else {
                kept_rafs.push_back(r);
            }
        }
        rafs_ = std::move(kept_rafs);
        for (const auto& r : due_rafs) {
            for (auto& mod : modules_) {
                if (mod && mod->isLoaded() && mod->exports().has___dong_on_raf()) {
                    (void)mod->exports().__dong_on_raf(static_cast<int32_t>(r.raf_id), clock_ms_);
                    (void)mod->finishTypedCall("__dong_on_raf", mod->exports().last_status);
                    recordModuleDiagnostics(*mod);
                }
            }
        }
    }

    // 4. Invoke per-view __dong_on_frame
    for (const auto& ve : views_) {
        if (filter_vid != 0u && ve.id != filter_vid) continue;
        for (auto& mod : modules_) {
            if (mod && mod->isLoaded() && mod->exports().has___dong_on_frame()) {
                (void)mod->exports().__dong_on_frame(static_cast<int32_t>(ve.id), dt_ms);
                (void)mod->finishTypedCall("__dong_on_frame", mod->exports().last_status);
                recordModuleDiagnostics(*mod);
            }
        }
    }

    // 5. Flush batched commands & commit quiescent frame-end hot-reloads
    flushAllModuleCmds();
    if (!pending_hot_reloads_.empty() || tsfg_engine_has_pending_hot_reload(engine_) != 0) {
        (void)commitPendingHotReload(nullptr);
    }
    return DONG_RESULT_OK;
}

// ============================================================================
// Signed .tpak live-patching
// ============================================================================

DongResult TsfgScriptEngineV2::setTpakPublicKey(const uint8_t pubkey32[32]) {
    if (!engine_) return DONG_RESULT_ERR_INTERNAL;
    if (!pubkey32) {
        has_tpak_pubkey_ = false;
        std::memset(tpak_pubkey_, 0, sizeof(tpak_pubkey_));
        return tsfg_engine_set_tpak_public_key(engine_, nullptr) == TSFG_TPAK_OK
                   ? DONG_RESULT_OK
                   : DONG_RESULT_ERR_INTERNAL;
    }
    std::memcpy(tpak_pubkey_, pubkey32, 32u);
    has_tpak_pubkey_ = true;
    return tsfg_engine_set_tpak_public_key(engine_, tpak_pubkey_) == TSFG_TPAK_OK
               ? DONG_RESULT_OK
               : DONG_RESULT_ERR_INTERNAL;
}

DongResult TsfgScriptEngineV2::setTpakBaseHash(const uint8_t base_hash32[32]) {
    if (!engine_) return DONG_RESULT_ERR_INTERNAL;
    if (!base_hash32) {
        has_tpak_base_hash_ = false;
        std::memset(tpak_base_hash_, 0, sizeof(tpak_base_hash_));
        return tsfg_engine_set_tpak_base_hash(engine_, nullptr) == TSFG_TPAK_OK
                   ? DONG_RESULT_OK
                   : DONG_RESULT_ERR_INTERNAL;
    }
    std::memcpy(tpak_base_hash_, base_hash32, 32u);
    has_tpak_base_hash_ = true;
    return tsfg_engine_set_tpak_base_hash(engine_, tpak_base_hash_) == TSFG_TPAK_OK
               ? DONG_RESULT_OK
               : DONG_RESULT_ERR_INTERNAL;
}

DongResult TsfgScriptEngineV2::mountTpak(const uint8_t* tpak_ptr,
                                         size_t tpak_len,
                                         uint64_t* out_epoch) {
    if (!engine_ || !tpak_ptr || tpak_len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    TsfgTpakStatus st{};
    st.struct_size = static_cast<uint32_t>(sizeof(TsfgTpakStatus));
    const int32_t rc = tsfg_engine_mount_tpak(engine_, tpak_ptr, tpak_len, &st);
    if (rc != TSFG_TPAK_OK) {
        last_error_ = "tsfg_engine_mount_tpak failed (rc=" + std::to_string(rc) + ")";
        return DONG_RESULT_ERR_INTERNAL;
    }
    tpak_mounted_ = (st.has_active_tpak != 0u);
    tpak_epoch_ = st.active_epoch;
    tpak_patched_count_ = st.active_redirect_slots;
    tpak_vm_fallback_count_ = st.active_entry_count;
    if (out_epoch) *out_epoch = tpak_epoch_;
    return DONG_RESULT_OK;
}

DongResult TsfgScriptEngineV2::mountTpakFile(const char* tpak_path, uint64_t* out_epoch) {
    if (!tpak_path || !tpak_path[0]) return DONG_RESULT_ERR_INVALID_ARG;
    const DongView* primary = views_.empty() ? nullptr : views_[0].view;
    const std::string resolved = resolveScriptPath(primary, tpak_path);
    std::vector<uint8_t> bytes;
    if (!readBinaryFile(resolved, bytes) || bytes.empty()) {
        if (resolved == tpak_path || !readBinaryFile(tpak_path, bytes) || bytes.empty()) {
            last_error_ = std::string("failed to read tpak file: ") + tpak_path;
            return DONG_RESULT_ERR_NOT_FOUND;
        }
    }
    return mountTpak(bytes.data(), bytes.size(), out_epoch);
}

DongResult TsfgScriptEngineV2::rollbackTpak(uint64_t* out_epoch) {
    if (!engine_) return DONG_RESULT_ERR_INTERNAL;
    TsfgTpakStatus st{};
    st.struct_size = static_cast<uint32_t>(sizeof(TsfgTpakStatus));
    const int32_t rc = tsfg_engine_rollback_tpak(engine_, &st);
    if (rc != TSFG_TPAK_OK) {
        last_error_ = "tsfg_engine_rollback_tpak failed (rc=" + std::to_string(rc) + ")";
        return DONG_RESULT_ERR_INTERNAL;
    }
    tpak_mounted_ = (st.has_active_tpak != 0u);
    tpak_epoch_ = st.active_epoch;
    tpak_patched_count_ = st.active_redirect_slots;
    tpak_vm_fallback_count_ = st.active_entry_count;
    if (out_epoch) *out_epoch = tpak_epoch_;
    return DONG_RESULT_OK;
}

DongResult TsfgScriptEngineV2::getTpakStatus(DongTsfgTpakStatusV2* out_status) const {
    if (!out_status) return DONG_RESULT_ERR_INVALID_ARG;
    *out_status = {};
    if (engine_) {
        TsfgTpakStatus st{};
        st.struct_size = static_cast<uint32_t>(sizeof(TsfgTpakStatus));
        if (tsfg_engine_get_tpak_status(engine_, &st) == TSFG_TPAK_OK) {
            out_status->mounted = st.has_active_tpak ? 1u : 0u;
            out_status->has_pubkey = st.has_public_key ? 1u : 0u;
            out_status->has_base_hash = has_tpak_base_hash_ ? 1u : 0u;
            out_status->current_epoch = st.active_epoch;
            out_status->patched_fn_count = st.active_redirect_slots;
            out_status->vm_fallback_fn_count = st.active_entry_count;
            out_status->active_module_count = static_cast<uint32_t>(modules_.size());
            out_status->rollback_count = st.rollback_count;
            out_status->consecutive_traps = st.crash_sentinel_traps;
            return DONG_RESULT_OK;
        }
    }
    out_status->mounted = tpak_mounted_ ? 1u : 0u;
    out_status->has_pubkey = has_tpak_pubkey_ ? 1u : 0u;
    out_status->has_base_hash = has_tpak_base_hash_ ? 1u : 0u;
    out_status->current_epoch = tpak_epoch_;
    out_status->patched_fn_count = tpak_patched_count_;
    out_status->vm_fallback_fn_count = tpak_vm_fallback_count_;
    out_status->active_module_count = static_cast<uint32_t>(modules_.size());
    return DONG_RESULT_OK;
}

uint64_t TsfgScriptEngineV2::getGcAllocCount() const noexcept {
    if (!engine_) return 0u;
    TsfgEngineStats st{};
    if (tsfg_engine_get_stats(engine_, &st)) {
        return st.gc_alloc_count;
    }
    return 0u;
}

bool TsfgScriptEngineV2::getLastTrapInfo(DongTsfgTrapInfoV2* out_info) const noexcept {
    if (!out_info || !has_last_trap_info_) return false;
    *out_info = last_trap_info_;
    return true;
}

DongResult TsfgScriptEngineV2::exportProfileJson(char* out_buf,
                                                 size_t out_cap,
                                                 size_t* out_len) const {
    if (!engine_) return DONG_RESULT_ERR_INTERNAL;
    char* json_ptr = nullptr;
    size_t json_len = 0u;
    if (tsfg_engine_export_profile_json(engine_, &json_ptr, &json_len) != 0 || !json_ptr) {
        if (out_len) *out_len = 0u;
        return DONG_RESULT_ERR_INTERNAL;
    }
    if (out_len) *out_len = json_len;
    if (out_buf && out_cap > 0u) {
        const size_t n = std::min(json_len, out_cap - 1u);
        if (n > 0u) std::memcpy(out_buf, json_ptr, n);
        out_buf[n] = '\0';
    }
    tsfg_engine_free_buffer(engine_, json_ptr, json_len);
    return (out_buf && out_cap <= json_len) ? DONG_RESULT_ERR_BUFFER_TOO_SMALL : DONG_RESULT_OK;
}

// ============================================================================
// UI Event Dispatch from DongViewV2 -> @dong/ui
// ============================================================================

uint8_t TsfgScriptEngineV2::onDongViewUiEvent(void* user_data,
                                              DongView* view,
                                              const DongUiEvent* event) {
    auto* self = static_cast<TsfgScriptEngineV2*>(user_data);
    if (!self || !view || !event) return DONG_EVT_ACTION_NONE;
    const uint32_t vid = self->findViewId(view);
    if (vid != 0u) {
        return self->dispatchViewUiEvent(vid, *event);
    }
    return DONG_EVT_ACTION_NONE;
}

uint8_t TsfgScriptEngineV2::dispatchViewUiEvent(uint32_t view_id, const DongUiEvent& ev) {
    if (!engine_ || modules_.empty() || listeners_.empty()) return DONG_EVT_ACTION_NONE;
    const std::string_view ev_name = uiEventKindToName(ev.kind);
    if (ev_name.empty()) return DONG_EVT_ACTION_NONE;

    const uint64_t target_id = packNodeHandle(ev.target);
    const uint64_t current_id = packNodeHandle(ev.current_target);
    const uint64_t related_id = packNodeHandle(ev.related_target);

    // Collect matching listeners on current_target or document (node_id == 0).
    std::vector<uint32_t> matched;
    for (const auto& l : listeners_) {
        if (l.view_id != view_id) continue;
        if (l.event_type != ev_name) continue;
        if (l.node_id == current_id || (l.node_id == 0u && ev.phase == DONG_EVT_PHASE_AT_TARGET)) {
            matched.push_back(l.listener_id);
        }
    }
    if (matched.empty()) return DONG_EVT_ACTION_NONE;

    uint32_t mods = 0u;
    if (ev.modifiers & DONG_MOD_SHIFT) mods |= gen::DONG_EV_MOD_SHIFT;
    if (ev.modifiers & DONG_MOD_CTRL) mods |= gen::DONG_EV_MOD_CTRL;
    if (ev.modifiers & DONG_MOD_ALT) mods |= gen::DONG_EV_MOD_ALT;
    if (ev.modifiers & DONG_MOD_META) mods |= gen::DONG_EV_MOD_META;
    if (ev.flags & DONG_EVT_FLAG_REPEAT) mods |= gen::DONG_EV_MOD_REPEAT;
    if (ev.flags & DONG_EVT_FLAG_TRUSTED) mods |= gen::DONG_EV_MOD_TRUSTED;

    uint8_t agg_actions = DONG_EVT_ACTION_NONE;
    const std::string key_str = keyCodeToKeyName(ev.key_code);
    const bool prev_in_call = in_script_call_;
    in_script_call_ = true;
    for (uint32_t lid : matched) {
        bool stop_immediate = false;
        for (auto& mod : modules_) {
            if (!mod || !mod->isLoaded()) continue;
            if (mod->exports().has___dong_set_event_info()) {
                (void)mod->exports().__dong_set_event_info(
                    target_id, current_id, related_id, ev_name,
                    static_cast<int32_t>(ev.x), static_cast<int32_t>(ev.y),
                    static_cast<int32_t>(ev.offset_x), static_cast<int32_t>(ev.offset_y),
                    static_cast<int32_t>(ev.button), ev.delta_x, ev.delta_y,
                    ev.key_code, key_str, key_str, mods, {}, {});
                (void)mod->finishTypedCall("__dong_set_event_info", mod->exports().last_status);
                recordModuleDiagnostics(*mod);
            }
            if (mod->exports().has___dong_on_event()) {
                const int32_t mask = mod->exports().__dong_on_event(
                    static_cast<int32_t>(view_id), static_cast<int32_t>(lid));
                const bool ok = mod->finishTypedCall("__dong_on_event", mod->exports().last_status);
                recordModuleDiagnostics(*mod);
                if (ok && mask > 0) {
                    if (mask & 1) agg_actions |= DONG_EVT_ACTION_PREVENT_DEFAULT;
                    if (mask & 2) agg_actions |= DONG_EVT_ACTION_STOP_PROPAGATION;
                    if (mask & 4) {
                        agg_actions |= DONG_EVT_ACTION_STOP_IMMEDIATE | DONG_EVT_ACTION_STOP_PROPAGATION;
                        stop_immediate = true;
                    }
                }
            }
        }
        if (stop_immediate) break;
    }
    in_script_call_ = prev_in_call;
    flushAllModuleCmds();
    return agg_actions;
}

// ============================================================================
// CRTP Host Callbacks (`dong_host_*`)
// ============================================================================

uint32_t TsfgScriptEngineV2::dong_host_get_view(std::string_view name) {
    if (name.empty()) return views_.empty() ? 0u : views_[0].id;
    for (const auto& ve : views_) {
        if (ve.name == name) return ve.id;
    }
    return 0u;
}

uint64_t TsfgScriptEngineV2::dong_host_get_by_id(uint32_t view_id, std::string_view id) {
    DongView* v = resolveDongView(view_id);
    if (!v || id.empty()) return 0u;
    return packNodeHandle(v->impl.arena().queryId(id));
}

uint64_t TsfgScriptEngineV2::dong_host_query_selector(uint32_t view_id,
                                                      uint64_t root_id,
                                                      std::string_view sel) {
    DongView* v = resolveDongView(view_id);
    if (!v || sel.empty()) return 0u;
    return packNodeHandle(v->impl.querySelector(unpackNodeHandle(root_id), sel));
}

uint32_t TsfgScriptEngineV2::dong_host_query_selector_all(uint32_t view_id,
                                                          uint64_t root_id,
                                                          std::string_view sel,
                                                          void* out_array_obj) {
    DongView* v = resolveDongView(view_id);
    if (!v || sel.empty()) return 0u;
    std::vector<DongNodeHandle> matches;
    v->impl.querySelectorAll(unpackNodeHandle(root_id), sel, matches);
    uint32_t pushed = 0u;
    for (const auto& h : matches) {
        const uint64_t packed = packNodeHandle(h);
        if (packed != 0u) {
            if (out_array_obj && engine_) {
                tsfg_rt_array_push(engine_, out_array_obj, tsfg_val_u64(packed));
            }
            ++pushed;
        }
    }
    return pushed;
}

uint64_t TsfgScriptEngineV2::dong_host_create_element(uint32_t view_id, std::string_view tag) {
    DongView* v = resolveDongView(view_id);
    if (!v || tag.empty()) return 0u;
    std::string lower(tag);
    for (char& ch : lower) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return packNodeHandle(v->impl.arena().createElement(lower));
}

uint64_t TsfgScriptEngineV2::dong_host_create_text(uint32_t view_id, std::string_view text) {
    DongView* v = resolveDongView(view_id);
    if (!v) return 0u;
    return packNodeHandle(v->impl.arena().createText(text));
}

uint64_t TsfgScriptEngineV2::dong_host_clone_node(uint32_t view_id, uint64_t node_id, bool deep) {
    DongView* v = resolveDongView(view_id);
    if (!v) return 0u;
    DongNodeHandle copy = DONG_NODE_HANDLE_INVALID;
    if (v->impl.cloneNode(unpackNodeHandle(node_id), deep, &copy) != DONG_RESULT_OK) {
        return 0u;
    }
    return packNodeHandle(copy);
}

std::string TsfgScriptEngineV2::dong_host_get_str_prop(uint32_t view_id,
                                                       uint64_t node_id,
                                                       uint32_t prop_kind,
                                                       std::string_view key) {
    DongView* v = resolveDongView(view_id);
    if (!v) return {};
    const DongNodeHandle h = unpackNodeHandle(node_id);
    auto& arena = v->impl.arena();
    if (!arena.isAlive(h)) return {};

    switch (prop_kind) {
        case gen::DONG_STR_PROP_TEXT_CONTENT:
            return v->impl.collectTextContent(h);
        case gen::DONG_STR_PROP_VALUE: {
            std::string_view val;
            if (arena.getAttr(h, static_cast<DongAtomId>(dom::BuiltinAtom::Value), &val) == DONG_RESULT_OK) {
                return std::string(val);
            }
            return v->impl.collectTextContent(h);
        }
        case gen::DONG_STR_PROP_ATTR: {
            if (key.empty()) return {};
            const DongAtomId a = arena.atoms().intern(key);
            std::string_view val;
            if (arena.getAttr(h, a, &val) == DONG_RESULT_OK) return std::string(val);
            return {};
        }
        case gen::DONG_STR_PROP_TAG_NAME: {
            if (const dom::ElementData* e = arena.getElement(h)) {
                return std::string(arena.atoms().resolve(e->tag));
            }
            return {};
        }
        case gen::DONG_STR_PROP_ID: {
            if (const dom::ElementData* e = arena.getElement(h)) {
                return std::string(arena.atoms().resolve(e->id_atom));
            }
            return {};
        }
        case gen::DONG_STR_PROP_CLASS_NAME: {
            std::string out;
            const auto cls = arena.classes(h);
            for (size_t i = 0; i < cls.size(); ++i) {
                if (i > 0u) out.push_back(' ');
                out.append(arena.atoms().resolve(cls[i]));
            }
            return out;
        }
        case gen::DONG_STR_PROP_STYLE:
        case gen::DONG_STR_PROP_COMPUTED_STYLE: {
            if (v->impl.isStylesDirty()) (void)v->impl.recomputeStyles();
            const dom::ComputedStyleCore* st = v->impl.styleFor(h);
            if (!st) return {};
            auto formatColor = [](dom::StyleColor c) -> std::string {
                char buf[64];
                if (c.a() == 255u) {
                    std::snprintf(buf, sizeof(buf), "rgb(%u, %u, %u)", c.r(), c.g(), c.b());
                } else {
                    std::snprintf(buf, sizeof(buf), "rgba(%u, %u, %u, %.3g)",
                                  c.r(), c.g(), c.b(), static_cast<double>(c.a()) / 255.0);
                }
                return buf;
            };
            if (eqCI(key, "display")) {
                if (st->display == DONG_DISPLAY_NONE) return "none";
                if (st->display == DONG_DISPLAY_FLEX) return "flex";
                if (st->display == DONG_DISPLAY_GRID) return "grid";
                if (st->display == DONG_DISPLAY_INLINE) return "inline";
                if (st->display == DONG_DISPLAY_INLINE_BLOCK) return "inline-block";
                return "block";
            }
            if (eqCI(key, "background-color") || eqCI(key, "backgroundColor")) {
                return formatColor(st->background_color);
            }
            if (eqCI(key, "color")) {
                return formatColor(st->color);
            }
            if (eqCI(key, "border-color") || eqCI(key, "borderColor")) {
                return formatColor(st->border_color);
            }
            if (eqCI(key, "border-radius") || eqCI(key, "borderRadius")) {
                char buf[32];
                std::snprintf(buf, sizeof(buf), "%.3gpx", static_cast<double>(st->border_radius_16[0]) / 16.0);
                return buf;
            }
            if (eqCI(key, "font-size") || eqCI(key, "fontSize")) {
                char buf[32];
                std::snprintf(buf, sizeof(buf), "%.3gpx", static_cast<double>(st->font_size));
                return buf;
            }
            if (eqCI(key, "position")) {
                if (st->position == DONG_POSITION_RELATIVE) return "relative";
                if (st->position == DONG_POSITION_ABSOLUTE) return "absolute";
                if (st->position == DONG_POSITION_FIXED) return "fixed";
                if (st->position == DONG_POSITION_STICKY) return "sticky";
                return "static";
            }
            if (eqCI(key, "visibility")) {
                return st->visibility == DONG_VISIBILITY_HIDDEN ? "hidden" : "visible";
            }
            if (eqCI(key, "opacity")) {
                char buf[32];
                std::snprintf(buf, sizeof(buf), "%.3g", static_cast<double>(st->opacity) / 255.0);
                return buf;
            }
            if (eqCI(key, "width") || eqCI(key, "height")) {
                if (v->impl.isLayoutDirty()) (void)v->impl.computeLayout();
                if (const auto* box = v->impl.absBoxFor(h)) {
                    char buf[32];
                    std::snprintf(buf, sizeof(buf), "%.3gpx",
                                  eqCI(key, "width") ? static_cast<double>(box->w) : static_cast<double>(box->h));
                    return buf;
                }
            }
            return {};
        }
        case gen::DONG_STR_PROP_DIALOG_RETURN_VALUE: {
            const DongAtomId a = arena.atoms().intern("data-return-value");
            std::string_view val;
            if (arena.getAttr(h, a, &val) == DONG_RESULT_OK) return std::string(val);
            return {};
        }
        default:
            return {};
    }
}

bool TsfgScriptEngineV2::dong_host_get_bool_prop(uint32_t view_id,
                                                 uint64_t node_id,
                                                 uint32_t prop_kind,
                                                 std::string_view key) {
    DongView* v = resolveDongView(view_id);
    if (!v) return false;
    const DongNodeHandle h = unpackNodeHandle(node_id);
    auto& arena = v->impl.arena();
    if (!arena.isAlive(h)) return false;

    switch (prop_kind) {
        case gen::DONG_BOOL_PROP_CHECKED:
            return arena.hasStateFlag(h, dom::kElemStateChecked);
        case gen::DONG_BOOL_PROP_DISABLED:
            return arena.hasStateFlag(h, dom::kElemStateDisabled);
        case gen::DONG_BOOL_PROP_CLASS_CONTAINS:
            if (key.empty()) return false;
            return arena.hasClass(h, arena.atoms().intern(key));
        case gen::DONG_BOOL_PROP_MATCHES:
            return v->impl.matchesSelectorCss(h, key);
        case gen::DONG_BOOL_PROP_DIALOG_OPEN:
            return arena.hasStateFlag(h, dom::kElemStateOpen);
        case gen::DONG_BOOL_PROP_HAS_ATTR: {
            if (key.empty()) return false;
            std::string_view dummy;
            return arena.getAttr(h, arena.atoms().intern(key), &dummy) == DONG_RESULT_OK;
        }
        default:
            return false;
    }
}

double TsfgScriptEngineV2::dong_host_get_metric(uint32_t view_id,
                                                uint64_t node_id,
                                                uint32_t metric_id) {
    DongView* v = resolveDongView(view_id);
    if (!v) return 0.0;
    if (v->impl.isStylesDirty() || v->impl.isLayoutDirty()) {
        (void)v->impl.computeLayout();
    }
    const DongNodeHandle h = unpackNodeHandle(node_id);
    const auto* box = v->impl.absBoxFor(h);
    if (!box) return 0.0;

    switch (metric_id) {
        case gen::DONG_METRIC_OFFSET_WIDTH:
        case gen::DONG_METRIC_RECT_W:        return static_cast<double>(box->w);
        case gen::DONG_METRIC_OFFSET_HEIGHT:
        case gen::DONG_METRIC_RECT_H:        return static_cast<double>(box->h);
        case gen::DONG_METRIC_OFFSET_LEFT:
        case gen::DONG_METRIC_RECT_X:        return static_cast<double>(box->x);
        case gen::DONG_METRIC_OFFSET_TOP:
        case gen::DONG_METRIC_RECT_Y:        return static_cast<double>(box->y);
        case gen::DONG_METRIC_CLIENT_WIDTH:  return static_cast<double>(std::max(0.0f, box->w - box->border[1] - box->border[3]));
        case gen::DONG_METRIC_CLIENT_HEIGHT: return static_cast<double>(std::max(0.0f, box->h - box->border[0] - box->border[2]));
        case gen::DONG_METRIC_SCROLL_WIDTH:  return static_cast<double>(std::max(box->w, box->content_w));
        case gen::DONG_METRIC_SCROLL_HEIGHT: return static_cast<double>(std::max(box->h, box->content_h));
        case gen::DONG_METRIC_SCROLL_TOP:    return static_cast<double>(box->scroll_y);
        case gen::DONG_METRIC_SCROLL_LEFT:   return static_cast<double>(box->scroll_x);
        default: return 0.0;
    }
}

TsfgVec2f TsfgScriptEngineV2::dong_host_measure_text(uint32_t /*view_id*/,
                                                     std::string_view text,
                                                     float font_size,
                                                     float max_width) {
    const float fs = font_size > 0.0f ? font_size : 16.0f;
    // Fast UTF-8 grapheme estimate when measured synchronously from script outside render context.
    float cur_w = 0.0f;
    float max_line_w = 0.0f;
    uint32_t lines = 1u;
    const float line_h = fs * 1.25f;
    for (size_t i = 0; i < text.size(); ) {
        const uint8_t b = static_cast<uint8_t>(text[i]);
        if (b == '\n') {
            max_line_w = std::max(max_line_w, cur_w);
            cur_w = 0.0f;
            ++lines;
            ++i;
            continue;
        }
        size_t adv_bytes = 1u;
        float glyph_w = fs * 0.56f;
        if (b >= 0xE0u) {
            adv_bytes = (b >= 0xF0u) ? 4u : 3u;
            glyph_w = fs * 1.0f; // CJK / Emoji full-width
        } else if (b >= 0xC0u) {
            adv_bytes = 2u;
            glyph_w = fs * 0.6f;
        }
        if (max_width > 0.0f && cur_w > 0.0f && cur_w + glyph_w > max_width) {
            max_line_w = std::max(max_line_w, cur_w);
            cur_w = glyph_w;
            ++lines;
        } else {
            cur_w += glyph_w;
        }
        i += std::min(adv_bytes, text.size() - i);
    }
    max_line_w = std::max(max_line_w, cur_w);
    return TsfgVec2f{max_line_w, static_cast<float>(lines) * line_h};
}

uint32_t TsfgScriptEngineV2::dong_host_scene_add(uint32_t view_id,
                                                 uint32_t /*kind*/,
                                                 uint32_t parent_id,
                                                 std::string_view name) {
    ViewEntry* ve = resolveView(view_id);
    if (!ve || !ve->view) return 0u;
    DongSceneNodeHandle parent_h = DONG_SCENE_NODE_HANDLE_INVALID;
    if (parent_id != 0u) {
        auto it = ve->scene_id_to_handle.find(parent_id);
        if (it != ve->scene_id_to_handle.end()) parent_h = it->second;
    }
    DongSceneNodeHandle created = DONG_SCENE_NODE_HANDLE_INVALID;
    if (ve->view->impl.sceneCreateNode(parent_h, &created) != DONG_RESULT_OK) return 0u;
    if (!name.empty()) {
        (void)ve->view->impl.sceneSetText(created, DONG_SCENE_PROP_NAME, name);
    }
    const uint32_t sid = ve->next_scene_id++;
    ve->scene_id_to_handle[sid] = created;
    return sid;
}

void TsfgScriptEngineV2::dong_host_fetch_start(uint32_t view_id,
                                               uint32_t req_id,
                                               std::string_view url) {
    if (fetch_cb_) {
        std::string url_str(url);
        fetch_cb_(public_handle_, view_id, req_id, url_str.c_str(), fetch_ud_);
        return;
    }
    DongView* v = resolveDongView(view_id);
    const std::string path = resolveScriptPath(v, url);
    std::vector<uint8_t> bytes;
    if (readBinaryFile(path, bytes)) {
        (void)completeFetch(req_id, 200, bytes.data(), bytes.size(), {});
    } else {
        (void)completeFetch(req_id, 404, nullptr, 0u, "file not found");
    }
}

void TsfgScriptEngineV2::dong_host_listen(uint32_t view_id,
                                          uint64_t node_id,
                                          std::string_view event_type,
                                          uint32_t listener_id) {
    ViewEntry* ve = resolveView(view_id);
    if (!ve || !ve->view || event_type.empty()) return;

    uint64_t existing_core_lid = 0u;
    for (const auto& e : listeners_) {
        if (e.view_id == ve->id && e.node_id == node_id && e.event_type == event_type &&
            e.core_listener_id != 0u) {
            existing_core_lid = e.core_listener_id;
            break;
        }
    }

    uint64_t core_lid = existing_core_lid;
    if (core_lid == 0u) {
        const DongUiEventKind kind = nameToUiEventKind(event_type);
        if (kind != DONG_EVT_NONE) {
            const DongNodeHandle h = (node_id != 0u) ? unpackNodeHandle(node_id)
                                                     : ve->view->impl.documentHandle();
            if (ve->view->impl.arena().isAlive(h)) {
                (void)ve->view->impl.addEventListener(
                    h, kind,
                    static_cast<uint8_t>(DONG_EVT_MASK_TARGET | DONG_EVT_MASK_BUBBLE),
                    &core_lid);
            }
        }
    }

    ListenerEntry le{};
    le.view_id = ve->id;
    le.node_id = node_id;
    le.event_type.assign(event_type.data(), event_type.size());
    le.listener_id = listener_id;
    le.core_listener_id = core_lid;
    listeners_.push_back(std::move(le));
}

void TsfgScriptEngineV2::dong_host_unlisten(uint32_t view_id,
                                            uint64_t node_id,
                                            std::string_view event_type,
                                            uint32_t listener_id) {
    ViewEntry* ve = resolveView(view_id);
    const uint32_t vid = ve ? ve->id : view_id;
    uint64_t removed_core_lid = 0u;
    std::string removed_ev_type;
    listeners_.erase(
        std::remove_if(listeners_.begin(), listeners_.end(),
                       [&](const ListenerEntry& e) {
                           const bool match =
                               e.view_id == vid && e.node_id == node_id &&
                               e.listener_id == listener_id &&
                               (event_type.empty() || e.event_type == event_type);
                           if (match && e.core_listener_id != 0u) {
                               removed_core_lid = e.core_listener_id;
                               removed_ev_type = e.event_type;
                           }
                           return match;
                       }),
        listeners_.end());
    if (removed_core_lid != 0u && ve && ve->view) {
        bool still_used = false;
        for (const auto& e : listeners_) {
            if (e.view_id == vid && e.node_id == node_id && e.event_type == removed_ev_type) {
                still_used = true;
                break;
            }
        }
        if (!still_used) {
            const DongNodeHandle h = (node_id != 0u) ? unpackNodeHandle(node_id)
                                                     : ve->view->impl.documentHandle();
            (void)ve->view->impl.removeEventListener(h, removed_core_lid);
        }
    }
}

void TsfgScriptEngineV2::dong_host_timer_set(uint32_t view_id,
                                             uint32_t timer_id,
                                             double delay_ms,
                                             bool repeat) {
    ViewEntry* ve = resolveView(view_id);
    TimerEntry te{};
    te.view_id = ve ? ve->id : view_id;
    te.timer_id = timer_id;
    te.interval_ms = std::max(0.0, delay_ms);
    te.fire_at_ms = clock_ms_ + te.interval_ms;
    te.repeat = repeat;
    timers_.push_back(te);
}

void TsfgScriptEngineV2::dong_host_timer_clear(uint32_t /*view_id*/, uint32_t timer_id) {
    for (auto& t : timers_) {
        if (t.timer_id == timer_id) t.canceled = true;
    }
}

void TsfgScriptEngineV2::dong_host_raf_request(uint32_t view_id, uint32_t raf_id) {
    ViewEntry* ve = resolveView(view_id);
    rafs_.push_back(RafEntry{ve ? ve->id : view_id, raf_id, false});
}

uint32_t TsfgScriptEngineV2::dong_host_flush_cmds(uint32_t view_id,
                                                  gen::ByteSlice slice,
                                                  uint32_t byte_len) {
    const size_t n = std::min<size_t>(slice.len, byte_len);
    if (!slice.data || n == 0u) return 0u;
    return executeCmdStream(view_id, slice.data, n);
}

uint32_t TsfgScriptEngineV2::dong_host_flush_scratch(uint32_t view_id,
                                                     gen::ByteSlice slice,
                                                     uint32_t byte_len) {
    const size_t n = std::min<size_t>(slice.len, byte_len);
    if (!slice.data || n == 0u) return 0u;
    return executeCmdStream(view_id, slice.data, n);
}

void TsfgScriptEngineV2::dong_host_emit_event(uint32_t /*view_id*/,
                                              std::string_view event_name,
                                              std::string_view payload) {
    if (!host_event_cb_) return;
    std::string ev_str(event_name);
    std::string pay_str(payload);
    host_event_cb_(ev_str.c_str(), pay_str.c_str(), host_event_ud_);
}

// ============================================================================
// Binary Batch Command Decoder (DOM / SceneGraph / DirectDraw)
// ============================================================================

uint32_t TsfgScriptEngineV2::executeCmdStream(uint32_t default_view_id,
                                              const uint8_t* data,
                                              size_t len) {
    WireReader r{data, len, 0u};
    uint32_t active_vid = default_view_id;
    uint32_t applied = 0u;

    while (r.pos < r.len) {
        uint8_t op = 0u;
        if (!r.readU8(op)) break;

        if (op == gen::CMD_HOST_VIEW_SELECT) {
            uint32_t vid = 0u;
            if (!r.readU32(vid)) break;
            active_vid = vid;
            ++applied;
            continue;
        }
        if (op == gen::CMD_HOST_RAF_CANCEL) {
            uint32_t raf_id = 0u;
            if (!r.readU32(raf_id)) break;
            for (auto& rf : rafs_) {
                if (rf.raf_id == raf_id) rf.canceled = true;
            }
            ++applied;
            continue;
        }

        ViewEntry* ve = resolveView(active_vid);
        DongView* v = ve ? ve->view : nullptr;

        switch (op) {
            case gen::CMD_DOM_SET_TEXT: {
                uint64_t nid = 0;
                uint32_t slen = 0;
                std::string_view text;
                if (!r.readU64(nid) || !r.readU32(slen) || !r.readStr(slen, text)) return applied;
                if (v) (void)v->impl.setElementTextContent(unpackNodeHandle(nid), text);
                ++applied;
                break;
            }
            case gen::CMD_DOM_SET_VALUE: {
                uint64_t nid = 0;
                uint32_t slen = 0;
                std::string_view val;
                if (!r.readU64(nid) || !r.readU32(slen) || !r.readStr(slen, val)) return applied;
                if (v) {
                    const DongNodeHandle h = unpackNodeHandle(nid);
                    (void)v->impl.arena().setAttr(h, static_cast<DongAtomId>(dom::BuiltinAtom::Value), val);
                    v->impl.markLayoutDirty();
                }
                ++applied;
                break;
            }
            case gen::CMD_DOM_SET_STYLE: {
                uint64_t nid = 0;
                uint16_t plen = 0, vlen = 0;
                std::string_view prop, val;
                if (!r.readU64(nid) || !r.readU16(plen) || !r.readU16(vlen) ||
                    !r.readStr(plen, prop) || !r.readStr(vlen, val)) {
                    return applied;
                }
                if (v) (void)v->impl.setInlineStylePropertyByName(unpackNodeHandle(nid), prop, val);
                ++applied;
                break;
            }
            case gen::CMD_DOM_SET_ATTR: {
                uint64_t nid = 0;
                uint16_t nlen = 0, vlen = 0;
                std::string_view name, val;
                if (!r.readU64(nid) || !r.readU16(nlen) || !r.readU16(vlen) ||
                    !r.readStr(nlen, name) || !r.readStr(vlen, val)) {
                    return applied;
                }
                if (v) {
                    const DongNodeHandle h = unpackNodeHandle(nid);
                    const DongAtomId a = v->impl.atoms().intern(name);
                    if (v->impl.arena().setAttr(h, a, val) == DONG_RESULT_OK) {
                        v->impl.syncElementAttrSideEffects(h, a, val, false);
                        v->impl.markStylesDirty();
                    }
                }
                ++applied;
                break;
            }
            case gen::CMD_DOM_REMOVE_ATTR: {
                uint64_t nid = 0;
                uint16_t nlen = 0;
                std::string_view name;
                if (!r.readU64(nid) || !r.readU16(nlen) || !r.readStr(nlen, name)) return applied;
                if (v) {
                    const DongNodeHandle h = unpackNodeHandle(nid);
                    const DongAtomId a = v->impl.atoms().intern(name);
                    if (v->impl.arena().removeAttr(h, a) == DONG_RESULT_OK) {
                        v->impl.syncElementAttrSideEffects(h, a, {}, true);
                        v->impl.markStylesDirty();
                    }
                }
                ++applied;
                break;
            }
            case gen::CMD_DOM_CLASS_OP: {
                uint64_t nid = 0;
                uint8_t cop = 0;
                uint16_t clen = 0;
                std::string_view cls;
                if (!r.readU64(nid) || !r.readU8(cop) || !r.readU16(clen) || !r.readStr(clen, cls)) {
                    return applied;
                }
                if (v && !cls.empty()) {
                    const DongNodeHandle h = unpackNodeHandle(nid);
                    const DongAtomId ca = v->impl.atoms().intern(cls);
                    if (cop == gen::DONG_CLASS_OP_ADD) {
                        (void)v->impl.arena().addClass(h, ca);
                    } else if (cop == gen::DONG_CLASS_OP_REMOVE) {
                        (void)v->impl.arena().removeClass(h, ca);
                    } else if (cop == gen::DONG_CLASS_OP_TOGGLE) {
                        if (v->impl.arena().hasClass(h, ca)) {
                            (void)v->impl.arena().removeClass(h, ca);
                        } else {
                            (void)v->impl.arena().addClass(h, ca);
                        }
                    }
                    v->impl.markStylesDirty();
                }
                ++applied;
                break;
            }
            case gen::CMD_DOM_SET_BOOL: {
                uint64_t nid = 0;
                uint8_t prop = 0, bval = 0;
                if (!r.readU64(nid) || !r.readU8(prop) || !r.readU8(bval)) return applied;
                if (v) {
                    const DongNodeHandle h = unpackNodeHandle(nid);
                    const bool enabled = (bval != 0u);
                    if (prop == gen::DONG_BOOL_SET_CHECKED) {
                        (void)v->impl.arena().setStateFlag(h, dom::kElemStateChecked, enabled);
                    } else if (prop == gen::DONG_BOOL_SET_DISABLED) {
                        (void)v->impl.arena().setStateFlag(h, dom::kElemStateDisabled, enabled);
                    }
                    v->impl.markStylesDirty();
                }
                ++applied;
                break;
            }
            case gen::CMD_DOM_APPEND: {
                uint64_t pid = 0, cid = 0;
                if (!r.readU64(pid) || !r.readU64(cid)) return applied;
                if (v) {
                    if (v->impl.arena().appendChild(unpackNodeHandle(pid), unpackNodeHandle(cid)) == DONG_RESULT_OK) {
                        v->impl.markStylesDirty();
                    }
                }
                ++applied;
                break;
            }
            case gen::CMD_DOM_INSERT_BEFORE: {
                uint64_t pid = 0, cid = 0, rid = 0;
                if (!r.readU64(pid) || !r.readU64(cid) || !r.readU64(rid)) return applied;
                if (v) {
                    const DongNodeHandle ph = unpackNodeHandle(pid);
                    const DongNodeHandle ch = unpackNodeHandle(cid);
                    const DongNodeHandle rh = unpackNodeHandle(rid);
                    const DongResult res = (rid == 0u)
                                               ? v->impl.arena().appendChild(ph, ch)
                                               : v->impl.arena().insertBefore(ph, ch, rh);
                    if (res == DONG_RESULT_OK) v->impl.markStylesDirty();
                }
                ++applied;
                break;
            }
            case gen::CMD_DOM_REMOVE: {
                uint64_t nid = 0;
                if (!r.readU64(nid)) return applied;
                if (v) {
                    if (v->impl.arena().remove(unpackNodeHandle(nid)) == DONG_RESULT_OK) {
                        v->impl.markStylesDirty();
                    }
                }
                ++applied;
                break;
            }
            case gen::CMD_DOM_SCROLL: {
                uint64_t nid = 0;
                float stop = 0.0f, sleft = 0.0f;
                if (!r.readU64(nid) || !r.readF32(stop) || !r.readF32(sleft)) return applied;
                if (v) {
                    const DongNodeHandle h = unpackNodeHandle(nid);
                    if (v->impl.arena().isAlive(h)) {
                        v->impl.setScrollOffset(h.index, sleft, stop);
                    }
                }
                ++applied;
                break;
            }
            case gen::CMD_DOM_SET_INNER_HTML: {
                uint64_t nid = 0;
                uint32_t hlen = 0;
                std::string_view html;
                if (!r.readU64(nid) || !r.readU32(hlen) || !r.readStr(hlen, html)) return applied;
                if (v) (void)v->impl.setInnerHtml(unpackNodeHandle(nid), html);
                ++applied;
                break;
            }
            case gen::CMD_DOM_ACTION: {
                uint64_t nid = 0;
                uint8_t act = 0;
                if (!r.readU64(nid) || !r.readU8(act)) return applied;
                if (v) {
                    const DongNodeHandle h = unpackNodeHandle(nid);
                    switch (act) {
                        case gen::DONG_DOM_ACTION_FOCUS:
                            (void)v->impl.setFocus(h);
                            break;
                        case gen::DONG_DOM_ACTION_BLUR:
                            if (v->impl.focusedNode().index == h.index &&
                                v->impl.focusedNode().generation == h.generation) {
                                (void)v->impl.setFocus(DONG_NODE_HANDLE_INVALID);
                            }
                            break;
                        case gen::DONG_DOM_ACTION_CLICK: {
                            DongUiEvent ev{};
                            ev.kind = DONG_EVT_CLICK;
                            ev.target = h;
                            ev.flags = DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
                            (void)v->impl.dispatchEvent(ev, nullptr);
                            break;
                        }
                        case gen::DONG_DOM_ACTION_DIALOG_SHOW:
                            (void)v->impl.arena().setStateFlag(h, dom::kElemStateOpen, true);
                            v->impl.markStylesDirty();
                            break;
                        case gen::DONG_DOM_ACTION_DIALOG_SHOW_MODAL:
                            (void)v->impl.arena().setStateFlag(h, dom::kElemStateOpen, true);
                            (void)v->impl.setModalDialog(h);
                            v->impl.markStylesDirty();
                            break;
                        case gen::DONG_DOM_ACTION_DIALOG_CLOSE:
                            (void)v->impl.arena().setStateFlag(h, dom::kElemStateOpen, false);
                            if (v->impl.modalDialog().index == h.index &&
                                v->impl.modalDialog().generation == h.generation) {
                                (void)v->impl.setModalDialog(DONG_NODE_HANDLE_INVALID);
                            }
                            v->impl.markStylesDirty();
                            break;
                        default:
                            break;
                    }
                }
                ++applied;
                break;
            }
            case gen::CMD_SCENE_SET_TRANSFORM: {
                uint32_t sid = 0;
                float x = 0, y = 0, w = 0, h = 0, rot = 0, op_a = 1;
                if (!r.readU32(sid) || !r.readF32(x) || !r.readF32(y) ||
                    !r.readF32(w) || !r.readF32(h) || !r.readF32(rot) || !r.readF32(op_a)) {
                    return applied;
                }
                if (ve && v) {
                    auto it = ve->scene_id_to_handle.find(sid);
                    if (it != ve->scene_id_to_handle.end()) {
                        (void)v->impl.sceneSetF32(it->second, DONG_SCENE_PROP_X, x);
                        (void)v->impl.sceneSetF32(it->second, DONG_SCENE_PROP_Y, y);
                        (void)v->impl.sceneSetF32(it->second, DONG_SCENE_PROP_WIDTH, w);
                        (void)v->impl.sceneSetF32(it->second, DONG_SCENE_PROP_HEIGHT, h);
                        (void)v->impl.sceneSetF32(it->second, DONG_SCENE_PROP_OPACITY, op_a);
                        v->impl.markDirty();
                    }
                }
                ++applied;
                break;
            }
            case gen::CMD_SCENE_SET_COLOR: {
                uint32_t sid = 0, rgba = 0;
                if (!r.readU32(sid) || !r.readU32(rgba)) return applied;
                if (ve && v) {
                    auto it = ve->scene_id_to_handle.find(sid);
                    if (it != ve->scene_id_to_handle.end()) {
                        (void)v->impl.sceneSetColor(it->second, DONG_SCENE_PROP_BACKGROUND_COLOR, rgba);
                    }
                }
                ++applied;
                break;
            }
            case gen::CMD_SCENE_REMOVE: {
                uint32_t sid = 0;
                if (!r.readU32(sid)) return applied;
                if (ve && v) {
                    auto it = ve->scene_id_to_handle.find(sid);
                    if (it != ve->scene_id_to_handle.end()) {
                        (void)v->impl.sceneDestroyNode(it->second);
                        ve->scene_id_to_handle.erase(it);
                        v->impl.markDirty();
                    }
                }
                ++applied;
                break;
            }
            case gen::CMD_SCENE_CLEAR: {
                if (ve && v) {
                    v->impl.sceneClear();
                    ve->scene_id_to_handle.clear();
                    v->impl.markDirty();
                }
                ++applied;
                break;
            }
            case gen::CMD_SCENE_SET_VISIBLE: {
                uint32_t sid = 0;
                uint8_t vis = 1;
                if (!r.readU32(sid) || !r.readU8(vis)) return applied;
                if (ve && v) {
                    auto it = ve->scene_id_to_handle.find(sid);
                    if (it != ve->scene_id_to_handle.end()) {
                        (void)v->impl.sceneSetBool(it->second, DONG_SCENE_PROP_VISIBLE, vis ? DONG_TRUE : DONG_FALSE);
                    }
                }
                ++applied;
                break;
            }
            case gen::CMD_OVERLAY_CLEAR: {
                if (v) v->impl.directDrawClear();
                ++applied;
                break;
            }
            case gen::CMD_OVERLAY_RECT: {
                float x = 0, y = 0, w = 0, h = 0, rad = 0;
                uint32_t rgba = 0;
                if (!r.readF32(x) || !r.readF32(y) || !r.readF32(w) ||
                    !r.readF32(h) || !r.readF32(rad) || !r.readU32(rgba)) {
                    return applied;
                }
                if (v) {
                    DongQuadInstance q{};
                    q.rect[0] = x; q.rect[1] = y; q.rect[2] = w; q.rect[3] = h;
                    q.color = premultiplyPackedRgba8(rgba);
                    q.material = (rad > 0.0f) ? static_cast<uint16_t>(DONG_QUAD_MAT_ROUNDED)
                                              : static_cast<uint16_t>(DONG_QUAD_MAT_SOLID);
                    q.params[0] = rad;
                    (void)v->impl.directDrawQuads(0, 0, DongReadSpan_QuadInstance{&q, 1u});
                }
                ++applied;
                break;
            }
            case gen::CMD_OVERLAY_CIRCLE: {
                float cx = 0, cy = 0, rad = 0;
                uint32_t rgba = 0;
                if (!r.readF32(cx) || !r.readF32(cy) || !r.readF32(rad) || !r.readU32(rgba)) {
                    return applied;
                }
                if (v && rad > 0.0f) {
                    DongQuadInstance q{};
                    q.rect[0] = cx - rad; q.rect[1] = cy - rad;
                    q.rect[2] = rad * 2.0f; q.rect[3] = rad * 2.0f;
                    q.color = premultiplyPackedRgba8(rgba);
                    q.material = static_cast<uint16_t>(DONG_QUAD_MAT_ROUNDED);
                    q.params[0] = rad;
                    (void)v->impl.directDrawQuads(0, 0, DongReadSpan_QuadInstance{&q, 1u});
                }
                ++applied;
                break;
            }
            case gen::CMD_OVERLAY_TEXT: {
                float x = 0, y = 0, sz = 16.0f;
                uint32_t rgba = 0;
                uint16_t tlen = 0;
                std::string_view text;
                if (!r.readF32(x) || !r.readF32(y) || !r.readF32(sz) ||
                    !r.readU32(rgba) || !r.readU16(tlen) || !r.readStr(tlen, text)) {
                    return applied;
                }
                if (v) {
                    v->impl.directDrawText(x, y, sz, rgba, text);
                }
                ++applied;
                break;
            }
            default:
                DONG_LOG_WARN("[tsfg] Unknown batch command opcode 0x%02X at offset %zu", op, r.pos - 1u);
                return applied;
        }
    }
    return applied;
}

} // namespace dong::script

// ============================================================================
// Public C11 API (`include/dong_script_v2.h`)
// ============================================================================

extern "C" {

DONG_API void dong_script_v2_set_default_heap_quota(size_t heap_bytes, size_t arena_bytes) {
    dong::script::TsfgScriptEngineV2::setDefaultHeapQuota(heap_bytes, arena_bytes);
}

DONG_API DongScriptEngineV2* dong_script_v2_create(DongView* primary_view,
                                                   const char* primary_view_name) {
    auto* eng = new (std::nothrow) DongScriptEngineV2(
        primary_view, primary_view_name ? std::string(primary_view_name) : std::string("main"));
    if (!eng || !eng->impl.isValid()) {
        delete eng;
        return nullptr;
    }
    return eng;
}

DONG_API void dong_script_v2_destroy(DongScriptEngineV2* engine) {
    delete engine;
}

DONG_API DongResult dong_script_v2_attach_view(DongScriptEngineV2* engine,
                                               DongView* view,
                                               const char* view_name,
                                               uint32_t* out_view_id) {
    if (!engine || !view) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.attachView(view, view_name ? std::string_view(view_name) : std::string_view{}, out_view_id);
}

DONG_API DongResult dong_script_v2_detach_view(DongScriptEngineV2* engine,
                                               DongView* view) {
    if (!engine || !view) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.detachView(view);
}

DONG_API DongResult dong_script_v2_set_allocator(DongScriptEngineV2* engine,
                                                 const DongTsfgAllocatorV2* allocator) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.setAllocator(allocator);
}

DONG_API DongResult dong_script_v2_set_host_event_callback(DongScriptEngineV2* engine,
                                                           DongHostEventCallbackV2 cb,
                                                           void* user_data) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    engine->impl.setHostEventCallback(cb, user_data);
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_script_v2_set_fetch_callback(DongScriptEngineV2* engine,
                                                      DongFetchCallbackV2 cb,
                                                      void* user_data) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    engine->impl.setFetchCallback(cb, user_data);
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_script_v2_complete_fetch(DongScriptEngineV2* engine,
                                                  uint32_t req_id,
                                                  int32_t status,
                                                  const uint8_t* body_ptr,
                                                  size_t body_len,
                                                  const char* err_utf8) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.completeFetch(
        req_id, status, body_ptr, body_len,
        err_utf8 ? std::string_view(err_utf8) : std::string_view{});
}

DONG_API DongResult dong_script_v2_load_scripts_from_view(DongScriptEngineV2* engine,
                                                          DongView* view) {
    if (!engine || !view) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.loadScriptsFromView(view);
}

DONG_API DongResult dong_script_v2_load_module(DongScriptEngineV2* engine,
                                               const char* module_path) {
    if (!engine || !module_path || !module_path[0]) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.loadModule(module_path);
}

DONG_API DongResult dong_script_v2_load_bytecode(DongScriptEngineV2* engine,
                                                 const char* module_name,
                                                 const uint8_t* ptr,
                                                 size_t len) {
    if (!engine || !ptr || len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.loadBytecode(module_name ? module_name : "module", ptr, len);
}

DONG_API DongResult dong_script_v2_load_static_module(DongScriptEngineV2* engine,
                                                      const char* module_slug) {
    if (!engine || !module_slug || !module_slug[0]) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.loadStaticModule(module_slug);
}

DONG_API DongResult dong_script_v2_hot_reload_bytecode(DongScriptEngineV2* engine,
                                                       const char* module_name,
                                                       const uint8_t* ptr,
                                                       size_t len) {
    if (!engine || !ptr || len == 0u) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.hotReloadBytecode(module_name ? module_name : "module", ptr, len);
}

DONG_API DongResult dong_script_v2_call(DongScriptEngineV2* engine,
                                        const char* export_name,
                                        const DongScriptArgV2* args,
                                        uint32_t argc,
                                        int64_t* out_i64_result) {
    if (!engine || !export_name) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.callExport(export_name, args, argc, out_i64_result);
}

DONG_API DongResult dong_script_v2_tick(DongScriptEngineV2* engine, float dt_ms) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.tick(dt_ms);
}

DONG_API DongResult dong_script_v2_tick_view(DongScriptEngineV2* engine, DongView* view, float dt_ms) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.tickView(view, dt_ms);
}

DONG_API DongResult dong_script_v2_set_tpak_public_key(DongScriptEngineV2* engine,
                                                       const uint8_t pubkey32[32]) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.setTpakPublicKey(pubkey32);
}

DONG_API DongResult dong_script_v2_set_tpak_base_hash(DongScriptEngineV2* engine,
                                                      const uint8_t base_hash32[32]) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.setTpakBaseHash(base_hash32);
}

DONG_API DongResult dong_script_v2_mount_tpak(DongScriptEngineV2* engine,
                                              const uint8_t* tpak_ptr,
                                              size_t tpak_len,
                                              uint64_t* out_epoch) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.mountTpak(tpak_ptr, tpak_len, out_epoch);
}

DONG_API DongResult dong_script_v2_mount_tpak_file(DongScriptEngineV2* engine,
                                                   const char* tpak_path,
                                                   uint64_t* out_epoch) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.mountTpakFile(tpak_path, out_epoch);
}

DONG_API DongResult dong_script_v2_rollback_tpak(DongScriptEngineV2* engine,
                                                 uint64_t* out_epoch) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.rollbackTpak(out_epoch);
}

DONG_API DongResult dong_script_v2_get_tpak_status(const DongScriptEngineV2* engine,
                                                   DongTsfgTpakStatusV2* out_status) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.getTpakStatus(out_status);
}

DONG_API DongBool dong_script_v2_has_pending_hot_reload(const DongScriptEngineV2* engine) {
    if (!engine) return DONG_FALSE;
    return engine->impl.hasPendingHotReload() ? DONG_TRUE : DONG_FALSE;
}

DONG_API DongResult dong_script_v2_commit_pending_hot_reload(DongScriptEngineV2* engine,
                                                             DongTsfgHotReloadStatsV2* out_stats) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.commitPendingHotReload(out_stats);
}

DONG_API DongResult dong_script_v2_discard_pending_hot_reload(DongScriptEngineV2* engine) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.discardPendingHotReload();
}

DONG_API uint64_t dong_script_v2_get_gc_alloc_count(const DongScriptEngineV2* engine) {
    return engine ? engine->impl.getGcAllocCount() : 0u;
}

DONG_API int32_t dong_script_v2_get_last_trap(const DongScriptEngineV2* engine) {
    return engine ? engine->impl.getLastTrap() : TSFG_TRAP_NONE;
}

DONG_API DongBool dong_script_v2_get_last_trap_info(const DongScriptEngineV2* engine,
                                                    DongTsfgTrapInfoV2* out_info) {
    if (!engine || !out_info) return DONG_FALSE;
    return engine->impl.getLastTrapInfo(out_info) ? DONG_TRUE : DONG_FALSE;
}

DONG_API DongResult dong_script_v2_get_last_error(const DongScriptEngineV2* engine,
                                                  char* out_buf,
                                                  size_t out_cap,
                                                  size_t* out_len) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string& err = engine->impl.getLastError();
    if (out_len) *out_len = err.size();
    if (out_buf && out_cap > 0u) {
        const size_t n = std::min(err.size(), out_cap - 1u);
        if (n > 0u) std::memcpy(out_buf, err.data(), n);
        out_buf[n] = '\0';
    }
    return (out_buf && out_cap <= err.size()) ? DONG_RESULT_ERR_BUFFER_TOO_SMALL : DONG_RESULT_OK;
}

DONG_API DongResult dong_script_v2_export_profile_json(const DongScriptEngineV2* engine,
                                                       char* out_buf,
                                                       size_t out_cap,
                                                       size_t* out_len) {
    if (!engine) return DONG_RESULT_ERR_INVALID_ARG;
    return engine->impl.exportProfileJson(out_buf, out_cap, out_len);
}

} // extern "C"
