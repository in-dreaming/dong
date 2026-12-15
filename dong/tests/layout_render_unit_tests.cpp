/**
 * Standalone C++20 Unit Test Suite for Dong Layout Engine, Compact Render IR,
 * FrameArena, Shared Shaped Paragraph Cache, Slug Curves/32-bit Indices, and
 * TextShaper/FontResolver Thread Safety.
 *
 * Links `dong` directly (headless — no GPU driver or window required).
 * Exit code: 0 on full pass, non-zero on any failure.
 */

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

#include "dong_platform.h"
#include "dong_host_text.h"

#include "dom/dom_manager.hpp"
#include "layout/layout_engine.hpp"
#include "render/display_list.hpp"
#include "render/drawlist_emitter.hpp"
#include "render/embedded_fallback_font.hpp"
#include "render/font_metrics.hpp"
#include "render/font_resolver.hpp"
#include "render/frame_arena.hpp"
#include "render/glyph_atlas.hpp"
#include "render/gpu_ir.hpp"
#include "render/painter.hpp"
#include "render/render_surface.hpp"
#include "render/slug/slug_font_cache.hpp"
#include "render/slug/slug_outline_loader.hpp"
#include "render/slug/slug_vertex_builder.hpp"
#include "render/text_shaper.hpp"

// Compile-time Render IR invariants
static_assert(sizeof(dong::render::GPUCommand) <= 32,
              "GPUCommand header must be <= 32 bytes");
static_assert(std::is_trivially_copyable_v<dong::render::GPUCommand>,
              "GPUCommand must be trivially copyable");

namespace {

int g_passed = 0;
int g_failed = 0;

bool nearEq(float a, float b, float eps = 1.0f) {
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
}

void setEnvVar(const char* name, const char* value) {
#if defined(_WIN32)
    _putenv_s(name, value ? value : "");
#else
    if (value && value[0] != '\0') {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
#endif
}

struct ScopedEnv {
    std::string name;
    std::string prev;
    bool had_prev = false;

    ScopedEnv(const char* n, const char* val) : name(n) {
        if (const char* cur = std::getenv(n)) {
            had_prev = true;
            prev = cur;
        }
        setEnvVar(n, val);
    }

    ~ScopedEnv() {
        setEnvVar(name.c_str(), had_prev ? prev.c_str() : "");
    }
};

#define CHECK(cond, msg, ...)                                                    \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "  [ASSERT FAIL] %s:%d: " msg "\n",             \
                         __FILE__, __LINE__, ##__VA_ARGS__);                     \
            return false;                                                        \
        }                                                                        \
    } while (0)

void runTest(const char* name, bool (*fn)()) {
    const bool ok = fn();
    if (ok) {
        ++g_passed;
        std::printf("[PASS] %s\n", name);
    } else {
        ++g_failed;
        std::printf("[FAIL] %s\n", name);
    }
    std::fflush(stdout);
}

// ============================================================================
// 1. display: contents and display: none sibling offset integrity
// ============================================================================
bool test_display_contents_and_none_sibling_offsets() {
    const std::string html = R"HTML(
        <!doctype html>
        <html>
        <head>
            <style>
                html, body { margin: 0; padding: 0; }
                #root { width: 400px; }
                #first { height: 40px; }
                #hidden { display: none; height: 200px; }
                #wrapper { display: contents; }
                #inside1 { height: 30px; }
                #inside2 { height: 50px; }
                #after { height: 25px; }
            </style>
        </head>
        <body>
            <div id="root">
                <div id="first"></div>
                <div id="hidden"></div>
                <div id="wrapper">
                    <div id="inside1"></div>
                    <div id="inside2"></div>
                </div>
                <div id="after"></div>
            </div>
        </body>
        </html>
    )HTML";

    dong::dom::Manager dom;
    CHECK(dom.loadHTML(html), "loadHTML failed");

    dong::layout::Engine engine;
    engine.calculateLayout(dom.getRoot(), 800.0f, 600.0f);

    auto first = dom.getElementById("first");
    auto hidden = dom.getElementById("hidden");
    auto wrapper = dom.getElementById("wrapper");
    auto inside1 = dom.getElementById("inside1");
    auto inside2 = dom.getElementById("inside2");
    auto after = dom.getElementById("after");

    CHECK(first && hidden && wrapper && inside1 && inside2 && after, "missing DOM elements");

    const auto* l_first = engine.getLayout(first);
    const auto* l_hidden = engine.getLayout(hidden);
    const auto* l_wrapper = engine.getLayout(wrapper);
    const auto* l_inside1 = engine.getLayout(inside1);
    const auto* l_inside2 = engine.getLayout(inside2);
    const auto* l_after = engine.getLayout(after);

    CHECK(l_first != nullptr, "first layout missing");
    CHECK(l_hidden == nullptr, "display:none node should not have layout entry");
    CHECK(l_wrapper == nullptr, "display:contents node should not create Yoga layout entry");
    CHECK(l_inside1 && l_inside2 && l_after, "descendant/sibling layouts missing");

    CHECK(nearEq(l_first->y, 0.0f) && nearEq(l_first->height, 40.0f),
          "first expected y=0 h=40, got y=%.2f h=%.2f", l_first->y, l_first->height);
    CHECK(nearEq(l_inside1->y, 40.0f) && nearEq(l_inside1->height, 30.0f),
          "inside1 expected y=40 h=30, got y=%.2f h=%.2f", l_inside1->y, l_inside1->height);
    CHECK(nearEq(l_inside2->y, 70.0f) && nearEq(l_inside2->height, 50.0f),
          "inside2 expected y=70 h=50, got y=%.2f h=%.2f", l_inside2->y, l_inside2->height);
    CHECK(nearEq(l_after->y, 120.0f) && nearEq(l_after->height, 25.0f),
          "after expected y=120 h=25, got y=%.2f h=%.2f", l_after->y, l_after->height);
    return true;
}

// ============================================================================
// 2. Persistent incremental Yoga tree preservation & DirtyRect tracking
// ============================================================================
bool test_persistent_yoga_incremental_tree() {
    const std::string html = R"HTML(
        <!doctype html>
        <html>
        <head>
            <style>
                html, body { margin: 0; padding: 0; }
                #static-box { width: 100px; height: 50px; }
                #dynamic-box { width: 100px; height: 60px; }
                #tail-box { width: 100px; height: 30px; }
            </style>
        </head>
        <body>
            <div id="static-box"></div>
            <div id="dynamic-box"></div>
            <div id="tail-box"></div>
        </body>
        </html>
    )HTML";

    dong::dom::Manager dom;
    CHECK(dom.loadHTML(html), "loadHTML failed");

    dong::layout::Engine engine;
    engine.calculateLayout(dom.getRoot(), 800.0f, 600.0f);

    auto static_box = dom.getElementById("static-box");
    auto dynamic_box = dom.getElementById("dynamic-box");
    auto tail_box = dom.getElementById("tail-box");
    CHECK(static_box && dynamic_box && tail_box, "missing nodes");

    const auto* l_static_1 = engine.getLayout(static_box);
    const auto* l_dyn_1 = engine.getLayout(dynamic_box);
    const auto* l_tail_1 = engine.getLayout(tail_box);
    CHECK(l_static_1 && l_dyn_1 && l_tail_1, "initial layouts missing");

    YGNode* static_yg_1 = l_static_1->yoga_node;
    YGNode* dyn_yg_1 = l_dyn_1->yoga_node;
    CHECK(static_yg_1 != nullptr && dyn_yg_1 != nullptr, "YGNode pointers must be populated");
    CHECK(nearEq(l_tail_1->y, 110.0f), "initial tail y expected 110, got %.2f", l_tail_1->y);

    // Mutate only dynamic-box height and mark dirty.
    dynamic_box->getComputedStyle().height = dong::dom::CSSValue(120.0f, dong::dom::CSSValue::Unit::PIXEL);
    engine.markDirty(dynamic_box);
    engine.calculateLayout(dom.getRoot(), 800.0f, 600.0f);

    const auto* l_static_2 = engine.getLayout(static_box);
    const auto* l_dyn_2 = engine.getLayout(dynamic_box);
    const auto* l_tail_2 = engine.getLayout(tail_box);
    CHECK(l_static_2 && l_dyn_2 && l_tail_2, "post-update layouts missing");

    // Verify persistent YGNode identity (no unconditional tear-down/recreate).
    CHECK(l_static_2->yoga_node == static_yg_1,
          "clean sibling YGNode* was recreated instead of persisted");
    CHECK(l_dyn_2->yoga_node == dyn_yg_1,
          "dirty node YGNode* was recreated instead of persisted");
    CHECK(nearEq(l_dyn_2->height, 120.0f), "dynamic-box height expected 120, got %.2f", l_dyn_2->height);
    CHECK(nearEq(l_tail_2->y, 170.0f), "tail-box y expected 170, got %.2f", l_tail_2->y);
    CHECK(engine.hasDirtyRegion(), "DirtyRect should be non-empty after layout mutation");
    CHECK(engine.getDirtyRect().intersects(0.0f, 50.0f, 100.0f, 120.0f),
          "DirtyRect should intersect mutated region");

    // Clean pass with no dirty nodes should skip layout and leave DirtyRect empty.
    engine.calculateLayout(dom.getRoot(), 800.0f, 600.0f);
    CHECK(!engine.hasDirtyRegion(), "clean pass should produce empty DirtyRect");
    CHECK(engine.getLayout(static_box)->yoga_node == static_yg_1, "clean pass altered YGNode*");
    return true;
}

// ============================================================================
// 3. Multiline flex text wrapping via YGMeasureFunc + Shared Paragraph Cache
// ============================================================================
bool test_flex_multiline_text_wrapping_and_shared_cache() {
    const std::string html = R"HTML(
        <!doctype html>
        <html>
        <head>
            <style>
                html, body { margin: 0; padding: 0; }
                #col {
                    display: flex;
                    flex-direction: column;
                    width: 120px;
                }
                #para {
                    margin: 0;
                    padding: 0;
                    font-size: 16px;
                    line-height: 20px;
                }
                #below {
                    height: 24px;
                }
            </style>
        </head>
        <body>
            <div id="col">
                <p id="para">The quick brown fox jumps over the lazy dog repeatedly to force multiline wrapping.</p>
                <div id="below"></div>
            </div>
        </body>
        </html>
    )HTML";

    dong::dom::Manager dom;
    CHECK(dom.loadHTML(html), "loadHTML failed");

    dong::layout::Engine engine;
    engine.calculateLayout(dom.getRoot(), 800.0f, 600.0f);

    auto para = dom.getElementById("para");
    auto below = dom.getElementById("below");
    CHECK(para && below, "missing nodes");

    const auto* l_para = engine.getLayout(para);
    const auto* l_below = engine.getLayout(below);
    CHECK(l_para && l_below, "layouts missing");

    // 16px text in a 120px flex column must wrap to multiple 20px lines.
    CHECK(l_para->width <= 121.0f, "para width expected <= 120px, got %.2f", l_para->width);
    CHECK(l_para->height >= 60.0f,
          "para height expected >= 60px (>=3 lines), got %.2f", l_para->height);
    CHECK(l_below->y >= l_para->y + l_para->height - 0.5f,
          "sibling below overlapped wrapped text: para bottom=%.2f below y=%.2f",
          l_para->y + l_para->height, l_below->y);

    // Verify LayoutEngine populated the shared shaped paragraph cache.
    CHECK(engine.getCachedShapedParagraphCount() >= 1,
          "expected >= 1 cached shaped paragraph after layout");
    const std::string expected_text =
        "The quick brown fox jumps over the lazy dog repeatedly to force multiline wrapping.";
    const auto* cached = engine.getCachedShapedParagraph(
        para.get(), expected_text, para->getComputedStyle(), 16.0f, para->getEffectiveLang());
    CHECK(cached != nullptr && cached->valid, "cached shaped paragraph lookup missed");
    CHECK(!cached->segments.empty() && cached->segments[0].lines.size() >= 3,
          "expected >= 3 pre-broken line slices in cached paragraph, got %zu",
          cached->segments.empty() ? 0u : cached->segments[0].lines.size());

    // Paint with Painter (reusing LayoutEngine's cached paragraph) and check emitted glyph runs.
    dong::render::Painter painter(nullptr);
    const auto& dl = painter.buildDisplayList(dom.getRoot(), &engine);
    size_t glyph_runs = 0;
    for (const auto& item : dl.items) {
        if (item.type == dong::render::DisplayItemType::DrawGlyphRun &&
            !item.glyph_run.glyphs.empty()) {
            ++glyph_runs;
        }
    }
    CHECK(glyph_runs >= 3, "expected >= 3 DrawGlyphRun items from wrapped paragraph, got %zu", glyph_runs);
    return true;
}

// ============================================================================
// 4. aspect-ratio unit handling (px, %, auto width + explicit height, min/max)
// ============================================================================
bool test_aspect_ratio_units() {
    const std::string html = R"HTML(
        <!doctype html>
        <html>
        <head>
            <style>
                html, body { margin: 0; padding: 0; }
                #container {
                    display: flex;
                    flex-direction: column;
                    align-items: flex-start;
                    width: 400px;
                }
                #ar-px {
                    width: 200px;
                    aspect-ratio: 2 / 1;
                }
                #ar-pct {
                    width: 50%;
                    aspect-ratio: 2 / 1;
                }
                #ar-auto-w {
                    height: 100px;
                    aspect-ratio: 16 / 10;
                }
                #ar-min-h {
                    width: 200px;
                    aspect-ratio: 2 / 1;
                    min-height: 140px;
                }
                #ar-max-h {
                    width: 200px;
                    aspect-ratio: 1 / 2;
                    max-height: 150px;
                }
            </style>
        </head>
        <body>
            <div id="container">
                <div id="ar-px"></div>
                <div id="ar-pct"></div>
                <div id="ar-auto-w"></div>
                <div id="ar-min-h"></div>
                <div id="ar-max-h"></div>
            </div>
        </body>
        </html>
    )HTML";

    dong::dom::Manager dom;
    CHECK(dom.loadHTML(html), "loadHTML failed");

    dong::layout::Engine engine;
    engine.calculateLayout(dom.getRoot(), 800.0f, 800.0f);

    const auto* l_px = engine.getLayout(dom.getElementById("ar-px"));
    const auto* l_pct = engine.getLayout(dom.getElementById("ar-pct"));
    const auto* l_auto_w = engine.getLayout(dom.getElementById("ar-auto-w"));
    const auto* l_min_h = engine.getLayout(dom.getElementById("ar-min-h"));
    const auto* l_max_h = engine.getLayout(dom.getElementById("ar-max-h"));
    CHECK(l_px && l_pct && l_auto_w && l_min_h && l_max_h, "missing aspect-ratio layouts");

    CHECK(nearEq(l_px->width, 200.0f) && nearEq(l_px->height, 100.0f),
          "ar-px expected 200x100, got %.2fx%.2f", l_px->width, l_px->height);
    CHECK(nearEq(l_pct->width, 200.0f) && nearEq(l_pct->height, 100.0f),
          "ar-pct expected 200x100 (50%% of 400px), got %.2fx%.2f", l_pct->width, l_pct->height);
    CHECK(nearEq(l_auto_w->width, 160.0f) && nearEq(l_auto_w->height, 100.0f),
          "ar-auto-w expected 160x100, got %.2fx%.2f", l_auto_w->width, l_auto_w->height);
    CHECK(nearEq(l_min_h->height, 140.0f),
          "ar-min-h expected height=140, got %.2f", l_min_h->height);
    CHECK(nearEq(l_max_h->height, 150.0f),
          "ar-max-h expected height=150, got %.2f", l_max_h->height);
    return true;
}

// ============================================================================
// 5. FrameArena + Compact <= 32B GPUCommand + FontId/ImageId Interning
// ============================================================================
bool test_frame_arena_and_compact_render_ir() {
    using namespace dong::render;

    // 5a. FrameArena pointer stability across chunk growth, string interning, O(1) reset.
    {
        FrameArena arena;
        QuadPayload* first_quad = arena.alloc<QuadPayload>();
        CHECK(first_quad != nullptr, "alloc<QuadPayload> failed");
        first_quad->rect = Rect{10.0f, 20.0f, 30.0f, 40.0f};
        first_quad->radius = 7.5f;

        // Allocate > 64 KiB to force chunk 1 allocation.
        uint32_t* big_span = arena.allocSpan<uint32_t>(20000); // 80,000 bytes
        CHECK(big_span != nullptr, "allocSpan<uint32_t>(20000) failed");
        CHECK(arena.chunkCount() >= 2, "expected >= 2 chunks after 80KB span");
        for (uint32_t i = 0; i < 20000; ++i) {
            big_span[i] = i ^ 0x5A5Au;
        }

        // First pointer must remain valid and intact after growth.
        CHECK(nearEq(first_quad->rect.x, 10.0f) && nearEq(first_quad->radius, 7.5f),
              "FrameArena pointer was corrupted across chunk growth");
        CHECK(big_span[19999] == (19999u ^ 0x5A5Au), "big_span tail corrupted");

        // String interning
        const uint32_t s1 = arena.internString("assets/hero.png");
        const uint32_t s2 = arena.internString("assets/hero.png");
        const uint32_t s3 = arena.internString("assets/icon.png");
        const uint32_t s_empty = arena.internString("");
        CHECK(s1 != FrameArena::kInvalidStringId, "internString returned invalid");
        CHECK(s1 == s2, "internString failed to deduplicate identical string");
        CHECK(s1 != s3, "internString collided on distinct strings");
        CHECK(s_empty == FrameArena::kInvalidStringId, "empty string should map to kInvalidStringId");
        CHECK(arena.getString(s1) == "assets/hero.png", "getString mismatch");
        CHECK(arena.getString(s3) == "assets/icon.png", "getString mismatch");
        CHECK(arena.getString(s_empty).empty(), "empty string view should be empty");

        // O(1) reset retains chunks and reuses capacity without new allocations.
        const size_t chunks_before = arena.chunkCount();
        arena.reset();
        CHECK(arena.bytesUsed() == 0, "bytesUsed must be 0 after reset");
        CHECK(arena.chunkCount() == chunks_before, "reset must retain allocated chunks");

        QuadPayload* reused = arena.alloc<QuadPayload>();
        CHECK(reused != nullptr, "post-reset alloc failed");
        CHECK(arena.chunkCount() == chunks_before, "post-reset alloc should reuse chunk 0");
    }

    // 5b. GPUCompiler compact 24-byte GPUCommand + FontId/ImageId deduplication.
    {
        DisplayListBuilder b;
        b.addRect({0, 0, 100, 50}, {1, 0, 0, 1});
        b.addRoundedRect({10, 10, 80, 30}, {0, 1, 0, 1}, 6.0f, 2.0f);
        b.addShadow({5, 5, 90, 40}, {0, 0, 0, 0.5f}, 6.0f, 12.0f);

        b.addImage({0, 0, 64, 64}, "img/avatar.png", 1.0f);
        b.addImage({70, 0, 64, 64}, "img/avatar.png", 0.5f);
        b.addImage({140, 0, 64, 64}, "img/bg.png", 1.0f);

        DrawGlyphRunData gr1{};
        gr1.rect = {0, 100, 80, 20};
        gr1.color = {1, 1, 1, 1};
        gr1.font_size = 16.0f;
        gr1.font_paths = {"/fonts/primary.ttf", "/fonts/fallback.ttf"};
        gr1.font_path = "/fonts/primary.ttf";
        gr1.units_per_em = 1000;
        gr1.scale_to_pixels = 0.016f;
        gr1.glyphs.push_back(GlyphInstance{42u, 0.0f, 0.0f, 0u, 1000u});
        gr1.glyphs.push_back(GlyphInstance{99u, 500.0f, 0.0f, 1u, 1000u});
        b.addGlyphRun(gr1);

        DrawGlyphRunData gr2 = gr1;
        gr2.rect = {0, 125, 80, 20};
        b.addGlyphRun(gr2);

        {
            auto layer = b.pushLayer(0.8f, true, {0, 0, 200, 200}, 12345ull, false);
            auto clip = b.pushRoundedClip({10, 10, 180, 180}, 8.0f);
            DrawLinearGradientData lg{};
            lg.rect = {10, 10, 100, 40};
            lg.angle_deg = 90.0f;
            lg.stop_count = 2;
            lg.stops[0] = {{1, 0, 0, 1}, 0.0f};
            lg.stops[1] = {{0, 0, 1, 1}, 1.0f};
            b.addLinearGradient(lg);
            b.addHostView(77u, {20, 20, 50, 50}, 1.0f);
        }

        GPUCompiler compiler;
        GPUCommandList list;

        // First compile with UberQuad enabled (default / DONG_DONT_USE_UBER_QUAD=0)
        {
            ScopedEnv env("DONG_DONT_USE_UBER_QUAD", "0");
            compiler.compile(b.get(), list, nullptr);
        }

        CHECK(list.image_table.size() == 2,
              "expected 2 deduplicated images in image_table, got %zu", list.image_table.size());
        CHECK(list.font_table.size() == 2,
              "expected 2 deduplicated fonts in font_table, got %zu", list.font_table.size());
        CHECK(list.uber_instance_pool.size() == 3,
              "expected 3 batched uber quad instances, got %zu", list.uber_instance_pool.size());

        bool saw_uber = false;
        bool saw_text = false;
        bool saw_grad = false;
        bool saw_layer = false;
        ImageId img1_id = kInvalidImageId;
        ImageId img2_id = kInvalidImageId;
        int img_seen = 0;

        for (const auto& cmd : list.commands) {
            if (cmd.type == GPUCommandType::UberQuadBatch) {
                saw_uber = true;
                CHECK(cmd.uberOffset() == 0 && cmd.uberCount() == 3, "uber batch range mismatch");
            } else if (cmd.type == GPUCommandType::DrawImageQuad) {
                const auto& ip = list.payload<ImagePayload>(cmd);
                if (img_seen == 0) img1_id = ip.image_id;
                else if (img_seen == 1) img2_id = ip.image_id;
                ++img_seen;
            } else if (cmd.type == GPUCommandType::DrawText) {
                saw_text = true;
                const auto& tp = list.payload<TextPayload>(cmd);
                CHECK(tp.glyph_count == 2, "expected 2 glyphs in TextPayload");
                const GlyphInstance* gs = list.glyphs(tp);
                CHECK(gs != nullptr && gs[0].glyph_id == 42u && gs[1].glyph_id == 99u,
                      "glyph span payload mismatch");
                CHECK(list.resolveGlyphFont(tp, 0) == "/fonts/primary.ttf", "primary font resolve failed");
                CHECK(list.resolveGlyphFont(tp, 1) == "/fonts/fallback.ttf", "fallback font resolve failed");
            } else if (cmd.type == GPUCommandType::DrawGradientQuad) {
                saw_grad = true;
                const auto& gp = list.payload<GradientPayload>(cmd);
                const auto* stops = list.gradientStops(gp);
                CHECK(gp.stop_count == 2 && stops != nullptr, "gradient stops span missing");
                CHECK(nearEq(stops[1].color.b, 1.0f, 1e-4f), "gradient stop color mismatch");
            } else if (cmd.type == GPUCommandType::BeginIsolatedLayer) {
                saw_layer = true;
                const auto& lp = list.payload<LayerPayload>(cmd);
                CHECK(lp.layer_id == 12345ull && lp.layer_dirty == 0, "initial layer payload mismatch");
            }
        }
        CHECK(saw_uber && saw_text && saw_grad && saw_layer, "missing expected GPUCommands");
        CHECK(img1_id != kInvalidImageId && img1_id == img2_id,
              "identical image src must share identical interned ImageId");

        // Verify markIsolatedLayerDirty mutates LayerPayload in-place cleanly.
        list.markIsolatedLayerDirty(12345ull);
        for (const auto& cmd : list.commands) {
            if (cmd.type == GPUCommandType::BeginIsolatedLayer) {
                CHECK(list.payload<LayerPayload>(cmd).layer_dirty == 1,
                      "markIsolatedLayerDirty failed to set layer_dirty");
            }
        }

        // Verify DONG_DONT_USE_UBER_QUAD=1 disables uber batching and emits individual quad cmds.
        {
            ScopedEnv env("DONG_DONT_USE_UBER_QUAD", "1");
            compiler.compile(b.get(), list, nullptr);
        }
        CHECK(list.uber_instance_pool.empty(),
              "DONG_DONT_USE_UBER_QUAD=1 should bypass uber_instance_pool");
        int individual_quads = 0;
        for (const auto& cmd : list.commands) {
            if (cmd.type == GPUCommandType::DrawInstancedQuads ||
                cmd.type == GPUCommandType::DrawRoundedRectQuad ||
                cmd.type == GPUCommandType::DrawShadowQuad) {
                ++individual_quads;
            }
        }
        CHECK(individual_quads == 3, "expected 3 individual quad commands, got %d", individual_quads);
    }
    return true;
}

// ============================================================================
// 6. Slug C1 cubic->quadratic approximation + >16,384 glyphs with 32-bit indices
// ============================================================================
bool test_slug_c1_cubics_and_32bit_indices() {
    using namespace dong::render::slug;

    // 6a. Cubic-to-quadratic C1 tangent continuity & curve accuracy
    {
        const Point2D p0{0.0f, 0.0f};
        const Point2D c0{120.0f, 450.0f};
        const Point2D c1{320.0f, -250.0f};
        const Point2D p1{500.0f, 300.0f};
        const float scale = 1.0f / 1000.0f;

        std::vector<QuadraticBezier> quads;
        cubicToQuadratics(p0, c0, c1, p1, scale, quads);
        CHECK(quads.size() >= 2 && (quads.size() % 2) == 0,
              "expected even >= 2 quadratics, got %zu", quads.size());

        // Endpoint positions match scaled p0 and p1
        CHECK(nearEq(quads.front().p0.x, p0.x * scale, 1e-5f) &&
              nearEq(quads.front().p0.y, p0.y * scale, 1e-5f),
              "start endpoint mismatch");
        CHECK(nearEq(quads.back().p2.x, p1.x * scale, 1e-5f) &&
              nearEq(quads.back().p2.y, p1.y * scale, 1e-5f),
              "end endpoint mismatch");

        // C0 position continuity + C1 tangent continuity across every interior join
        for (size_t i = 0; i + 1 < quads.size(); ++i) {
            const auto& a = quads[i];
            const auto& b = quads[i + 1];
            CHECK(nearEq(a.p2.x, b.p0.x, 1e-5f) && nearEq(a.p2.y, b.p0.y, 1e-5f),
                  "C0 break between quadratic %zu and %zu", i, i + 1);

            const float t1x = a.p2.x - a.p1.x;
            const float t1y = a.p2.y - a.p1.y;
            const float t2x = b.p1.x - b.p0.x;
            const float t2y = b.p1.y - b.p0.y;
            const float len1 = std::hypot(t1x, t1y);
            const float len2 = std::hypot(t2x, t2y);
            CHECK(len1 > 1e-6f && len2 > 1e-6f, "degenerate tangent at join %zu", i);

            const float cross = std::fabs((t1x * t2y - t1y * t2x) / (len1 * len2));
            const float dot = (t1x * t2x + t1y * t2y) / (len1 * len2);
            CHECK(cross < 1e-4f && dot > 0.9999f,
                  "C1 tangent discontinuity at join %zu: cross=%.6f dot=%.6f", i, cross, dot);
        }

        // Check curve midpoint lies accurately on the true cubic B(0.5)
        const Point2D true_mid{
            (0.125f * p0.x + 0.375f * c0.x + 0.375f * c1.x + 0.125f * p1.x) * scale,
            (0.125f * p0.y + 0.375f * c0.y + 0.375f * c1.y + 0.125f * p1.y) * scale
        };
        const Point2D approx_mid = quads[quads.size() / 2].p0;
        const float mid_err = std::hypot(approx_mid.x - true_mid.x, approx_mid.y - true_mid.y);
        CHECK(mid_err < 1e-4f, "midpoint error too large: %.6f em", mid_err);
    }

    // 6b. 32-bit index buffer supports > 16,384 glyphs (20,000 glyphs = 80,000 vertices)
    {
        static_assert(std::is_same_v<decltype(SlugMeshData::indices)::value_type, uint32_t>,
                      "SlugMeshData::indices must use 32-bit uint32_t indices");

        PreparedGlyph mock_glyph{};
        mock_glyph.glyph_data.bbox = {0.0f, 0.0f, 0.5f, 0.7f};
        mock_glyph.glyph_data.hband_count = 4;
        mock_glyph.glyph_data.vband_count = 4;
        mock_glyph.glyph_data.band_scale_x = 8.0f;
        mock_glyph.glyph_data.band_scale_y = 5.7f;
        mock_glyph.glyph_data.valid = true;

        constexpr uint32_t kGlyphCount = 20000u;
        std::vector<SlugGlyphParams> params(kGlyphCount);
        for (uint32_t i = 0; i < kGlyphCount; ++i) {
            params[i].prepared = &mock_glyph;
            params[i].pos_x = static_cast<float>(i % 200) * 10.0f;
            params[i].pos_y = static_cast<float>(i / 200) * 16.0f;
            params[i].scale = 16.0f;
            params[i].color_a = 1.0f;
        }

        SlugMeshData mesh = buildSlugMesh(params.data(), kGlyphCount);
        CHECK(mesh.glyph_count == kGlyphCount, "glyph_count mismatch: %u", mesh.glyph_count);
        CHECK(mesh.vertices.size() == kGlyphCount * 4u,
              "vertices count mismatch: %zu", mesh.vertices.size());
        CHECK(mesh.indices.size() == kGlyphCount * 6u,
              "indices count mismatch: %zu", mesh.indices.size());

        // Last glyph quad starts at vertex index 19999 * 4 = 79996 (> 65535!).
        // buildGlyphQuad emits two triangles: [0,1,2], [1,3,2].
        const uint32_t expected_base = (kGlyphCount - 1u) * 4u;
        const size_t tail = mesh.indices.size() - 6u;
        CHECK(mesh.indices[tail + 0] == expected_base + 0 &&
              mesh.indices[tail + 1] == expected_base + 1 &&
              mesh.indices[tail + 2] == expected_base + 2 &&
              mesh.indices[tail + 3] == expected_base + 1 &&
              mesh.indices[tail + 4] == expected_base + 3 &&
              mesh.indices[tail + 5] == expected_base + 2,
              "32-bit index overflow at tail: got [%u,%u,%u,%u,%u,%u] expected [%u,%u,%u,%u,%u,%u]",
              mesh.indices[tail + 0], mesh.indices[tail + 1], mesh.indices[tail + 2],
              mesh.indices[tail + 3], mesh.indices[tail + 4], mesh.indices[tail + 5],
              expected_base + 0, expected_base + 1, expected_base + 2,
              expected_base + 1, expected_base + 3, expected_base + 2);
    }
    return true;
}

// ============================================================================
// 7. TextShaper, TextMeasureCache & FontResolver multi-threaded safety
// ============================================================================
bool test_text_shaper_measure_cache_font_resolver_thread_safety() {
    using namespace dong::render;

    constexpr int kNumThreads = 4;
    constexpr int kItersPerThread = 48;
    std::atomic<int> failures{0};

    // Baseline single-threaded font resolution for consistency verification
    const std::string baseline_sans = resolveFontPath("sans-serif", "normal", "normal");
    const std::string baseline_arial = resolveFontPath("Arial", "bold", "italic");
    CHECK(!baseline_sans.empty(), "resolveFontPath('sans-serif') returned empty");

    std::vector<std::thread> threads;
    threads.reserve(kNumThreads);
    for (int tid = 0; tid < kNumThreads; ++tid) {
        threads.emplace_back([tid, &failures, &baseline_sans, &baseline_arial]() {
            for (int i = 0; i < kItersPerThread; ++i) {
                // Lightweight stack-local TextShaper (must not spawn per-instance threads)
                TextShaper shaper;
                TextShapeRequest req{};
                req.text = (i % 2 == 0)
                    ? "Shared concurrent text sample 12345"
                    : ("Thread_" + std::to_string(tid) + "_iter_" + std::to_string(i));
                req.font_family = "sans-serif";
                req.font_weight = (i % 3 == 0) ? "bold" : "normal";
                req.font_style = (i % 4 == 0) ? "italic" : "normal";
                req.font_size = 14.0f + static_cast<float>(i % 5) * 2.0f;

                ShapedText shaped{};
                if (!shaper.shape(req, shaped) || shaped.glyphs.empty() || shaped.width_units <= 0.0f) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                    return;
                }

                // Concurrent FontResolver memoization cache access
                if (resolveFontPath("sans-serif", "normal", "normal") != baseline_sans ||
                    resolveFontPath("Arial", "bold", "italic") != baseline_arial) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                    return;
                }

                // Concurrent TextMeasureCache insert + lookup
                TextMeasureCacheKey key{req.text, req.font_family, req.font_weight, req.font_style,
                                        req.font_size, 0.0f, 0.0f};
                TextMeasureResult val{};
                val.content_width_px = shaped.width_units * shaped.scale_to_pixels;
                val.line_height_px = shaped.line_height_units * shaped.scale_to_pixels;
                val.scale_to_pixels = shaped.scale_to_pixels;
                val.valid = true;
                TextMeasureCache::instance().insert(key, val);

                TextMeasureResult looked_up{};
                if (TextMeasureCache::instance().lookup(key, looked_up)) {
                    if (!looked_up.valid || looked_up.content_width_px <= 0.0f) {
                        failures.fetch_add(1, std::memory_order_relaxed);
                        return;
                    }
                }
            }
        });
    }

    for (auto& t : threads) {
        t.join();
    }

    CHECK(failures.load() == 0, "concurrent TextShaper/FontResolver/TextMeasureCache had %d failures",
          failures.load());
    return true;
}

// ============================================================================
// 8. position: relative shifts descendants while leaving position: fixed unshifted
// ============================================================================
bool test_position_relative_shifts_descendants_not_fixed() {
    const std::string html = R"HTML(
        <!doctype html>
        <html>
        <head>
            <style>
                html, body { margin: 0; padding: 0; }
                #rel {
                    position: relative;
                    left: 40px;
                    top: 30px;
                    width: 200px;
                    height: 100px;
                }
                #rel-child {
                    width: 80px;
                    height: 24px;
                }
                #rel-grandchild {
                    width: 40px;
                    height: 12px;
                }
                #abs-child {
                    position: absolute;
                    left: 10px;
                    top: 15px;
                    width: 50px;
                    height: 20px;
                }
                #fixed-child {
                    position: fixed;
                    left: 5px;
                    top: 8px;
                    width: 60px;
                    height: 25px;
                }
                #fixed-inner {
                    width: 20px;
                    height: 10px;
                }
                #after-rel {
                    width: 200px;
                    height: 20px;
                }
            </style>
        </head>
        <body>
            <div id="rel">
                <div id="rel-child">
                    <div id="rel-grandchild"></div>
                </div>
                <div id="abs-child"></div>
                <div id="fixed-child">
                    <div id="fixed-inner"></div>
                </div>
            </div>
            <div id="after-rel"></div>
        </body>
        </html>
    )HTML";

    dong::dom::Manager dom;
    CHECK(dom.loadHTML(html), "loadHTML failed");

    dong::layout::Engine engine;
    engine.calculateLayout(dom.getRoot(), 800.0f, 600.0f);

    const auto* l_rel = engine.getLayout(dom.getElementById("rel"));
    const auto* l_child = engine.getLayout(dom.getElementById("rel-child"));
    const auto* l_grand = engine.getLayout(dom.getElementById("rel-grandchild"));
    const auto* l_abs = engine.getLayout(dom.getElementById("abs-child"));
    const auto* l_fixed = engine.getLayout(dom.getElementById("fixed-child"));
    const auto* l_fixed_inner = engine.getLayout(dom.getElementById("fixed-inner"));
    const auto* l_after = engine.getLayout(dom.getElementById("after-rel"));

    CHECK(l_rel && l_child && l_grand && l_abs && l_fixed && l_fixed_inner && l_after,
          "missing layouts for position:relative test");

    CHECK(nearEq(l_rel->x, 40.0f) && nearEq(l_rel->y, 30.0f),
          "rel expected (40,30), got (%.2f,%.2f)", l_rel->x, l_rel->y);
    CHECK(nearEq(l_child->x, 40.0f) && nearEq(l_child->y, 30.0f),
          "rel-child expected (40,30), got (%.2f,%.2f)", l_child->x, l_child->y);
    CHECK(nearEq(l_grand->x, 40.0f) && nearEq(l_grand->y, 30.0f),
          "rel-grandchild expected (40,30), got (%.2f,%.2f)", l_grand->x, l_grand->y);
    CHECK(nearEq(l_abs->x, 50.0f) && nearEq(l_abs->y, 45.0f),
          "abs-child expected (50,45) relative to shifted rel, got (%.2f,%.2f)", l_abs->x, l_abs->y);
    CHECK(nearEq(l_fixed->x, 5.0f) && nearEq(l_fixed->y, 8.0f),
          "fixed-child must stay at viewport (5,8), got (%.2f,%.2f)", l_fixed->x, l_fixed->y);
    CHECK(nearEq(l_fixed_inner->x, 5.0f) && nearEq(l_fixed_inner->y, 8.0f),
          "fixed-inner must stay at (5,8), got (%.2f,%.2f)", l_fixed_inner->x, l_fixed_inner->y);
    CHECK(nearEq(l_after->x, 0.0f) && nearEq(l_after->y, 100.0f),
          "after-rel sibling must stay in normal flow at (0,100), got (%.2f,%.2f)", l_after->x, l_after->y);
    return true;
}

// ============================================================================
// 9. layout_cache ABA address-reuse eviction & stale-geometry safety
// ============================================================================
bool test_layout_cache_aba_replacement_safety() {
    const std::string html = R"HTML(
        <!doctype html>
        <html>
        <head>
            <style>
                html, body { margin: 0; padding: 0; }
                #host { width: 300px; }
            </style>
        </head>
        <body>
            <div id="host"></div>
        </body>
        </html>
    )HTML";

    alignas(dong::dom::DOMNode) std::byte slot_storage[sizeof(dong::dom::DOMNode)];
    auto makeInPlaceNode = [&](dong::dom::DOMNode::NodeType type, const std::string& name) {
        auto* raw = new (slot_storage) dong::dom::DOMNode(type, name);
        return dong::dom::DOMNodePtr(raw, [](dong::dom::DOMNode* p) { p->~DOMNode(); });
    };

    dong::dom::Manager dom;
    CHECK(dom.loadHTML(html), "loadHTML failed");
    auto host = dom.getElementById("host");
    CHECK(host != nullptr, "missing #host");

    dong::layout::Engine engine;

    // Step 1: Lay out an ELEMENT allocated at slot_storage (120x80).
    auto old_el = makeInPlaceNode(dong::dom::DOMNode::NodeType::ELEMENT, "div");
    old_el->getComputedStyle().display = dong::dom::CSSDisplay::Block;
    old_el->getComputedStyle().width = dong::dom::CSSValue(120.0f, dong::dom::CSSValue::Unit::PIXEL);
    old_el->getComputedStyle().height = dong::dom::CSSValue(80.0f, dong::dom::CSSValue::Unit::PIXEL);
    host->appendChild(old_el);
    engine.markDirty(host);
    engine.calculateLayout(dom.getRoot(), 800.0f, 600.0f);

    const auto* l_old = engine.getLayout(old_el);
    CHECK(l_old != nullptr && l_old->yoga_node != nullptr, "old_el should have valid Yoga layout");
    CHECK(nearEq(l_old->width, 120.0f) && nearEq(l_old->height, 80.0f),
          "old_el expected 120x80, got %.2fx%.2f", l_old->width, l_old->height);

    // Step 2: Destroy old_el and immediately allocate a TEXT node at the exact same address.
    host->removeChild(old_el);
    CHECK(old_el.use_count() == 1, "expected sole ref to old_el before ABA reuse");
    old_el.reset();

    auto new_text = makeInPlaceNode(dong::dom::DOMNode::NodeType::TEXT, "");
    new_text->setTextContent("ABA replacement text");
    CHECK(static_cast<const void*>(new_text.get()) == static_cast<const void*>(slot_storage),
          "expected exact address reuse for ABA test");

    // Owner mismatch must reject old_el's cached LayoutNode even before relayout.
    CHECK(engine.getLayout(new_text) == nullptr,
          "getLayout(new_text) returned stale ELEMENT layout on ABA address collision");

    host->appendChild(new_text);
    engine.markDirty(host);
    engine.calculateLayout(dom.getRoot(), 800.0f, 600.0f);

    const auto* l_text = engine.getLayout(new_text);
    CHECK(l_text == nullptr || (l_text->yoga_node == nullptr && !nearEq(l_text->height, 80.0f)),
          "ABA TEXT node must not retain evicted ELEMENT's YGNode or 80px height");

    // Step 3: Destroy TEXT node and allocate a fresh ELEMENT (50x30) at the exact same address.
    host->removeChild(new_text);
    CHECK(new_text.use_count() == 1, "expected sole ref to new_text before ABA reuse");
    new_text.reset();

    auto new_el = makeInPlaceNode(dong::dom::DOMNode::NodeType::ELEMENT, "div");
    new_el->getComputedStyle().display = dong::dom::CSSDisplay::Block;
    new_el->getComputedStyle().width = dong::dom::CSSValue(50.0f, dong::dom::CSSValue::Unit::PIXEL);
    new_el->getComputedStyle().height = dong::dom::CSSValue(30.0f, dong::dom::CSSValue::Unit::PIXEL);
    CHECK(engine.getLayout(new_el) == nullptr, "fresh ELEMENT at reused address must not see stale cache");

    host->appendChild(new_el);
    engine.markDirty(host);
    engine.calculateLayout(dom.getRoot(), 800.0f, 600.0f);

    const auto* l_new = engine.getLayout(new_el);
    CHECK(l_new != nullptr && l_new->yoga_node != nullptr, "new_el missing fresh Yoga layout");
    CHECK(nearEq(l_new->width, 50.0f) && nearEq(l_new->height, 30.0f),
          "new_el expected 50x30, got %.2fx%.2f", l_new->width, l_new->height);

    // Cleanly detach placement-new node before stack storage unwinds.
    host->removeChild(new_el);
    CHECK(new_el.use_count() == 1, "expected sole ref to new_el before cleanup");
    new_el.reset();
    engine.markDirty(host);
    engine.calculateLayout(dom.getRoot(), 800.0f, 600.0f);
    return true;
}

// ============================================================================
// 10. Slug TrueType all-off-curve & off-curve-start contours
// ============================================================================
bool test_slug_truetype_all_off_curve_contours() {
    using namespace dong::render::slug;

    // 10a. All-off-curve 4-point conic diamond (zero on-curve points)
    {
        FT_Vector pts[4] = {
            {0, 1000},
            {1000, 0},
            {0, -1000},
            {-1000, 0},
        };
        using TagT = std::remove_pointer_t<decltype(FT_Outline::tags)>;
        using ContourT = std::remove_pointer_t<decltype(FT_Outline::contours)>;
        TagT tags[4] = {
            FT_CURVE_TAG_CONIC,
            FT_CURVE_TAG_CONIC,
            FT_CURVE_TAG_CONIC,
            FT_CURVE_TAG_CONIC,
        };
        ContourT contours[1] = {3};

        FT_Outline outline{};
        outline.n_contours = 1;
        outline.n_points = 4;
        outline.points = pts;
        outline.tags = tags;
        outline.contours = contours;

        const auto curves = extractOutlineCurves(outline, 1.0f / 1000.0f);
        CHECK(curves.size() == 4, "all-off-curve 4-pt contour expected 4 quadratics, got %zu", curves.size());

        // Start point is midpoint(last, first) = midpoint((-1,0), (0,1)) = (-0.5, 0.5).
        CHECK(nearEq(curves[0].p0.x, -0.5f, 1e-5f) && nearEq(curves[0].p0.y, 0.5f, 1e-5f),
              "first curve start mismatch: (%.4f,%.4f)", curves[0].p0.x, curves[0].p0.y);
        CHECK(nearEq(curves[0].p1.x, 0.0f, 1e-5f) && nearEq(curves[0].p1.y, 1.0f, 1e-5f),
              "first curve control mismatch");
        CHECK(nearEq(curves[0].p2.x, 0.5f, 1e-5f) && nearEq(curves[0].p2.y, 0.5f, 1e-5f),
              "first curve end mismatch");

        // Closed C0 & C1 loop around all 4 segments.
        for (size_t i = 0; i < curves.size(); ++i) {
            const auto& a = curves[i];
            const auto& b = curves[(i + 1) % curves.size()];
            CHECK(nearEq(a.p2.x, b.p0.x, 1e-5f) && nearEq(a.p2.y, b.p0.y, 1e-5f),
                  "C0 discontinuity at segment %zu", i);
            const float t1x = a.p2.x - a.p1.x;
            const float t1y = a.p2.y - a.p1.y;
            const float t2x = b.p1.x - b.p0.x;
            const float t2y = b.p1.y - b.p0.y;
            CHECK(nearEq(t1x, t2x, 1e-5f) && nearEq(t1y, t2y, 1e-5f),
                  "C1 tangent discontinuity at segment %zu", i);
        }
    }

    // 10b. Mixed contour starting with an off-curve point: [off, on, off]
    {
        FT_Vector pts[3] = {
            {0, 1000},
            {1000, 0},
            {0, -1000},
        };
        using TagT = std::remove_pointer_t<decltype(FT_Outline::tags)>;
        using ContourT = std::remove_pointer_t<decltype(FT_Outline::contours)>;
        TagT tags[3] = {
            FT_CURVE_TAG_CONIC,
            FT_CURVE_TAG_ON,
            FT_CURVE_TAG_CONIC,
        };
        ContourT contours[1] = {2};

        FT_Outline outline{};
        outline.n_contours = 1;
        outline.n_points = 3;
        outline.points = pts;
        outline.tags = tags;
        outline.contours = contours;

        const auto curves = extractOutlineCurves(outline, 1.0f / 1000.0f);
        CHECK(curves.size() == 2, "off-start mixed contour expected 2 quadratics, got %zu", curves.size());
        CHECK(nearEq(curves.front().p0.x, curves.back().p2.x, 1e-5f) &&
              nearEq(curves.front().p0.y, curves.back().p2.y, 1e-5f),
              "mixed off-start contour did not close");
    }

    return true;
}

// ============================================================================
// 11. TextShaper units_per_em == 0 guard & ScopedFTFace LRU eviction safety
// ============================================================================
bool test_text_shaper_units_per_em_zero_guard() {
    using namespace dong::render;

    const float s_zero_upem = TextShaper::computeScaleToPixels(16.0f, 0u);
    CHECK(std::isfinite(s_zero_upem) && s_zero_upem > 0.0f,
          "units_per_em==0 must yield finite positive fallback scale, got %.6f", s_zero_upem);

    const float s_zero_both = TextShaper::computeScaleToPixels(0.0f, 0u);
    CHECK(std::isfinite(s_zero_both) && s_zero_both == 0.0f,
          "font_size==0 && units_per_em==0 must yield 0.0f (not NaN), got %.6f", s_zero_both);

    const float s_neg = TextShaper::computeScaleToPixels(-12.0f, 0u);
    CHECK(std::isfinite(s_neg) && s_neg == 0.0f, "negative font_size must yield 0.0f");

    const float s_nan = TextShaper::computeScaleToPixels(std::numeric_limits<float>::quiet_NaN(), 1000u);
    CHECK(std::isfinite(s_nan) && s_nan == 0.0f, "NaN font_size must yield 0.0f");

    const float s_normal = TextShaper::computeScaleToPixels(20.0f, 1000u);
    CHECK(nearEq(s_normal, 0.02f, 1e-6f), "normal scale mismatch: %.6f", s_normal);

    // Concurrent ScopedFTFace acquisition across > kMaxPixelFaces (64) pixel sizes
    // forces continuous LRU evictions while other threads actively hold and use FT_Face handles.
    const std::string font_path = resolveFontPath("sans-serif", "normal", "normal");
    CHECK(!font_path.empty(), "resolveFontPath('sans-serif') failed");

    constexpr int kThreads = 4;
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([t, &font_path, &failures]() {
            for (int i = 0; i < 40; ++i) {
                const uint32_t px = 12u + static_cast<uint32_t>((t * 40 + i) % 96);
                ScopedFTFace face = getOrCreateFontFace(font_path, px);
                if (!face) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                {
                    std::lock_guard<std::mutex> ft_lock(getSharedFreeTypeMutex());
                    const FT_UInt gid = FT_Get_Char_Index(face.get(), 'A');
                    if (gid == 0 || FT_Load_Glyph(face.get(), gid, FT_LOAD_DEFAULT) != 0) {
                        failures.fetch_add(1, std::memory_order_relaxed);
                        return;
                    }
                }
            }
        });
    }
    for (auto& th : threads) th.join();
    CHECK(failures.load() == 0, "ScopedFTFace LRU stress had %d failures", failures.load());
    return true;
}

// ============================================================================
// 12. GlyphAtlas mid-batch eviction pinning & multi-threaded safety
// ============================================================================
bool test_glyph_atlas_mid_batch_eviction_and_thread_safety() {
    using namespace dong::render;

    struct MockTexture {
        uint32_t width = 0;
        uint32_t height = 0;
        struct Rect { uint32_t x, y, w, h; };
        std::vector<Rect> uploaded_rects;
    };

    struct MockDriverState {
        std::mutex mutex;
        std::unordered_map<DongGPUTexture, MockTexture> live_textures;
        uint64_t next_id = 1;
        uint32_t create_count = 0;
        uint32_t destroy_count = 0;
        uint32_t upload_count = 0;
        std::atomic<int> uaf_errors{0};
        std::atomic<int> overlap_errors{0};
    };

    static const DongGPUDriverVTable kMockVTable = []() {
        DongGPUDriverVTable vt{};
        vt.create_texture = [](DongGPUDriver* d, const DongGPUTextureDesc* desc) -> DongGPUTexture {
            auto* st = static_cast<MockDriverState*>(d->user_data);
            std::lock_guard<std::mutex> lk(st->mutex);
            DongGPUTexture handle = reinterpret_cast<DongGPUTexture>(static_cast<uintptr_t>(st->next_id++));
            st->live_textures[handle] = MockTexture{desc->width, desc->height, {}};
            st->create_count++;
            return handle;
        };
        vt.destroy_texture = [](DongGPUDriver* d, DongGPUTexture tex) {
            auto* st = static_cast<MockDriverState*>(d->user_data);
            std::lock_guard<std::mutex> lk(st->mutex);
            if (st->live_textures.erase(tex) == 0) {
                st->uaf_errors.fetch_add(1, std::memory_order_relaxed);
            }
            st->destroy_count++;
        };
        vt.upload_texture_subrect = [](DongGPUDriver* d, DongGPUTexture tex, const void* /*data*/,
                                       uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                       uint32_t /*stride*/, void** out_fence) -> int {
            if (out_fence) *out_fence = nullptr;
            auto* st = static_cast<MockDriverState*>(d->user_data);
            std::lock_guard<std::mutex> lk(st->mutex);
            auto it = st->live_textures.find(tex);
            if (it == st->live_textures.end()) {
                st->uaf_errors.fetch_add(1, std::memory_order_relaxed);
                return -1;
            }
            auto& mt = it->second;
            const bool is_full_clear = (x == 0 && y == 0 && w == mt.width && h == mt.height);
            if (!is_full_clear) {
                for (const auto& r : mt.uploaded_rects) {
                    const bool overlap_x = (x < r.x + r.w) && (r.x < x + w);
                    const bool overlap_y = (y < r.y + r.h) && (r.y < y + h);
                    if (overlap_x && overlap_y) {
                        st->overlap_errors.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                mt.uploaded_rects.push_back({x, y, w, h});
                st->upload_count++;
            }
            return 0;
        };
        vt.wait_for_gpu = [](DongGPUDriver*) {};
        return vt;
    }();

    const std::string font_path = resolveFontPath("sans-serif", "normal", "normal");
    CHECK(!font_path.empty(), "resolveFontPath('sans-serif') failed");

    // Obtain real glyph IDs via TextShaper.
    TextShaper shaper;
    TextShapeRequest shape_req{};
    shape_req.text = "ABCDEFGHIJKLMNOP";
    shape_req.font_family = "sans-serif";
    shape_req.font_size = 16.0f;
    ShapedText shaped{};
    CHECK(shaper.shape(shape_req, shaped) && shaped.glyphs.size() >= 12,
          "failed to shape test glyphs for GlyphAtlas");

    // 12a. Mid-batch eviction pinning: 64x64 pages with 32px glyphs hold 1 glyph/page,
    // so max_pages=4 holds 4 glyphs; batching 12+ glyphs forces mid-batch flush before recycle.
    {
        MockDriverState state;
        DongGPUDriver driver{};
        driver.vtable = &kMockVTable;
        driver.user_data = &state;

        GlyphAtlas atlas(&driver);
        CHECK(atlas.initialize(64, 64, 32, 4.0f), "GlyphAtlas::initialize(64x64) failed");

        std::vector<GlyphAtlas::GlyphRequest> reqs;
        reqs.reserve(shaped.glyphs.size());
        for (const auto& g : shaped.glyphs) {
            reqs.push_back({g.glyph_id, font_path});
        }

        atlas.addGlyphsBatched(reqs);

        CHECK(state.uaf_errors.load() == 0, "GlyphAtlas uploaded to destroyed texture (%d errors)",
              state.uaf_errors.load());
        CHECK(state.overlap_errors.load() == 0,
              "GlyphAtlas overwrote pinned page mid-batch (%d overlap errors)",
              state.overlap_errors.load());
        CHECK(atlas.getPageCount() == 4, "expected 4 pages allocated, got %u", atlas.getPageCount());
        CHECK(state.destroy_count >= 1, "expected >= 1 page recycle during oversized batch");
        CHECK(state.upload_count == shaped.glyphs.size(),
              "expected %zu glyph uploads, got %u", shaped.glyphs.size(), state.upload_count);
    }

    // 12b. Multi-threaded GlyphAtlas sharing safety (4 threads concurrently batching & reading)
    {
        MockDriverState state;
        DongGPUDriver driver{};
        driver.vtable = &kMockVTable;
        driver.user_data = &state;

        GlyphAtlas atlas(&driver);
        CHECK(atlas.initialize(512, 512, 32, 4.0f), "GlyphAtlas::initialize(512x512) failed");

        constexpr int kThreads = 4;
        std::atomic<int> failures{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([t, &atlas, &shaped, &font_path, &failures]() {
                for (int round = 0; round < 8; ++round) {
                    std::vector<GlyphAtlas::GlyphRequest> batch;
                    for (size_t i = static_cast<size_t>(t); i < shaped.glyphs.size(); i += 2) {
                        batch.push_back({shaped.glyphs[i].glyph_id, font_path});
                    }
                    atlas.addGlyphsBatched(batch);

                    const uint32_t g_id = shaped.glyphs[static_cast<size_t>((t + round) % shaped.glyphs.size())].glyph_id;
                    const AtlasEntry* entry = atlas.addGlyph(g_id, font_path);
                    if (!entry || entry->u1 <= entry->u0 || entry->v1 <= entry->v0) {
                        failures.fetch_add(1, std::memory_order_relaxed);
                        return;
                    }
                    if (!atlas.getGlyph(g_id, font_path) || atlas.getPageCount() == 0 ||
                        atlas.getAtlasTextureForPage(0) == nullptr) {
                        failures.fetch_add(1, std::memory_order_relaxed);
                        return;
                    }
                }
            });
        }
        for (auto& th : threads) th.join();

        CHECK(failures.load() == 0, "concurrent GlyphAtlas test had %d failures", failures.load());
        CHECK(state.uaf_errors.load() == 0 && state.overlap_errors.load() == 0,
              "concurrent GlyphAtlas mock errors: uaf=%d overlap=%d",
              state.uaf_errors.load(), state.overlap_errors.load());
    }
    return true;
}

// ============================================================================
// 13. SlugFontCache multi-row allocation (>4096 texels) & thread safety
// ============================================================================
bool test_slug_font_cache_multirow_and_thread_safety() {
    using namespace dong::render::slug;

    // 13a. Multi-row curve & band allocation (> kMaxCurveTextureWidth == 4096 texels)
    {
        SlugFontCache cache;

        // 2,500 disjoint curves -> 5,000 curve texels (> 4096 = 2 rows) and > 4096 band texels.
        constexpr uint32_t kNumCurves = 2500u;
        std::vector<QuadraticBezier> big_curves;
        big_curves.reserve(kNumCurves);
        for (uint32_t i = 0; i < kNumCurves; ++i) {
            const float f = static_cast<float>(i) / static_cast<float>(kNumCurves);
            QuadraticBezier q{};
            q.p0 = {0.0f, f * 0.01f};
            q.p1 = {0.5f, 0.5f};
            q.p2 = {1.0f, 1.0f - f * 0.01f};
            big_curves.push_back(q);
        }

        const PreparedGlyph* g1 = cache.prepareGlyphFromCurves("synthetic_big", 1u, big_curves);
        CHECK(g1 != nullptr && g1->glyph_data.valid, "prepareGlyphFromCurves(2500 curves) failed");

        const uint32_t curve_h = cache.getCurveTextureHeight();
        const uint32_t band_h = cache.getBandTextureHeight();
        const auto curve_data = cache.getCurveTextureData();
        const auto band_data = cache.getBandTextureData();

        CHECK(curve_h >= 2, "expected curve texture height >= 2 for 5000 texels, got %u", curve_h);
        CHECK(band_h >= 2, "expected band texture height >= 2 for multi-row bands, got %u", band_h);
        CHECK(curve_data.size() >= static_cast<size_t>(curve_h) * kMaxCurveTextureWidth,
              "curve_data truncated: size=%zu expected>=%zu",
              curve_data.size(), static_cast<size_t>(curve_h) * kMaxCurveTextureWidth);
        CHECK(band_data.size() >= static_cast<size_t>(band_h) * kMaxBandTextureWidth,
              "band_data truncated: size=%zu expected>=%zu",
              band_data.size(), static_cast<size_t>(band_h) * kMaxBandTextureWidth);

        // Verify last curve texel (index 4999, well inside row 1) was actually written.
        const uint32_t last_idx = kNumCurves * 2u - 1u; // 4999
        CHECK(nearEq(curve_data[last_idx].data[0], 1.0f, 1e-4f) &&
              curve_data[last_idx].data[1] > 0.9f,
              "row-1 curve texel at index %u was truncated/corrupted: (%.3f, %.3f)",
              last_idx, curve_data[last_idx].data[0], curve_data[last_idx].data[1]);

        // Prepare a second glyph and verify it does NOT overwrite row-1's tail.
        std::vector<QuadraticBezier> small_curves = {
            {{0.0f, 0.0f}, {0.25f, 0.5f}, {0.5f, 0.0f}},
            {{0.5f, 0.0f}, {0.25f, -0.5f}, {0.0f, 0.0f}},
        };
        const PreparedGlyph* g2 = cache.prepareGlyphFromCurves("synthetic_big", 2u, small_curves);
        CHECK(g2 != nullptr && g2->glyph_data.valid, "second glyph after multi-row failed");
        CHECK(cache.getTotalCurveTexels() >= 5003u,
              "total curve texels expected >= 5003, got %u", cache.getTotalCurveTexels());

        const auto curve_data_after = cache.getCurveTextureData();
        CHECK(nearEq(curve_data_after[last_idx].data[0], 1.0f, 1e-4f) &&
              curve_data_after[last_idx].data[1] > 0.9f,
              "second glyph overwrote multi-row tail at index %u", last_idx);
    }

    // 13b. Multi-threaded SlugFontCache read/write & accessor thread safety
    {
        SlugFontCache cache;
        const std::vector<QuadraticBezier> tri = {
            {{0.0f, 0.0f}, {0.25f, 0.5f}, {0.5f, 1.0f}},
            {{0.5f, 1.0f}, {0.75f, 0.5f}, {1.0f, 0.0f}},
            {{1.0f, 0.0f}, {0.5f, 0.0f}, {0.0f, 0.0f}},
        };

        constexpr int kThreads = 4;
        std::atomic<int> failures{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([t, &cache, &tri, &failures]() {
                for (uint32_t i = 0; i < 64; ++i) {
                    const uint32_t gid = static_cast<uint32_t>(t * 100 + i);
                    const PreparedGlyph* pg = cache.prepareGlyphFromCurves("mt_font", gid, tri);
                    if (!pg || !pg->glyph_data.valid || !cache.hasGlyph("mt_font", gid) ||
                        cache.getGlyph("mt_font", gid) == nullptr) {
                        failures.fetch_add(1, std::memory_order_relaxed);
                        return;
                    }
                    const uint32_t ch = cache.getCurveTextureHeight();
                    const uint32_t bh = cache.getBandTextureHeight();
                    const auto cdata = cache.getCurveTextureData();
                    const auto bdata = cache.getBandTextureData();
                    if (ch == 0 || bh == 0 ||
                        cdata.size() < static_cast<size_t>(ch) * kMaxCurveTextureWidth ||
                        bdata.size() < static_cast<size_t>(bh) * kMaxBandTextureWidth) {
                        failures.fetch_add(1, std::memory_order_relaxed);
                        return;
                    }
                    (void)cache.isCurveTextureDirty();
                    (void)cache.isBandTextureDirty();
                    (void)cache.getTotalCurveTexels();
                    (void)cache.getTotalBandTexels();
                    (void)cache.getCachedGlyphCount();
                    if ((i % 8u) == 0u) {
                        cache.clearDirtyFlags();
                    }
                }
            });
        }
        for (auto& th : threads) th.join();

        CHECK(failures.load() == 0, "concurrent SlugFontCache test had %d failures", failures.load());
        CHECK(cache.getCachedGlyphCount() == kThreads * 64u,
              "expected %u cached glyphs, got %u", kThreads * 64u, cache.getCachedGlyphCount());
    }

    return true;
}

// ============================================================================
// 14. Memory font replacement shared_ptr FT_OPEN_STREAM lifetime + SFNT/cmap validation
// ============================================================================
bool test_memory_font_replacement_stream_lifetime_and_cmap_validation() {
    using namespace dong::render;

    const uint8_t* base_data = getEmbeddedFallbackFontData();
    const size_t base_len = getEmbeddedFallbackFontSize();
    CHECK(base_data != nullptr && base_len > 64u, "embedded fallback font missing");
    CHECK(validateSfntCmapBytes(base_data, base_len), "embedded fallback TTF must pass SFNT/cmap validation");

    // 14a. Reject malformed SFNT/cmap buffers cleanly (preventing ft_longjmp traps on Wasm)
    {
        const uint8_t short_buf[4] = {0, 1, 0, 0};
        CHECK(!validateSfntCmapBytes(short_buf, sizeof(short_buf)), "short buffer must fail validation");
        CHECK(!registerMemoryFontBytes("mem://bad_short:400:0", short_buf, sizeof(short_buf)),
              "registerMemoryFontBytes must reject short buffer");

        const uint8_t woff2_buf[16] = {'w', 'O', 'F', '2', 0, 1, 0, 0, 0, 0, 0, 16, 0, 0, 0, 0};
        CHECK(!validateSfntCmapBytes(woff2_buf, sizeof(woff2_buf)), "WOFF2 header must fail SFNT validation");

        // Synthetic SFNT with valid header & cmap directory pointing to truncated Format 4 subtable
        std::vector<uint8_t> bad_cmap_ttf(48u, 0u);
        // sfntVersion = 0x00010000, numTables = 1
        bad_cmap_ttf[1] = 0x01u;
        bad_cmap_ttf[5] = 0x01u;
        // Table record 0: tag='cmap', offset=28, length=20
        bad_cmap_ttf[12] = 'c'; bad_cmap_ttf[13] = 'm'; bad_cmap_ttf[14] = 'a'; bad_cmap_ttf[15] = 'p';
        bad_cmap_ttf[23] = 28u;
        bad_cmap_ttf[27] = 20u;
        // cmap header at offset 28: version=0, numTables=1, encoding record offset=12
        bad_cmap_ttf[31] = 1u;
        bad_cmap_ttf[39] = 12u; // subtable starts at 28 + 12 = 40 (only 8 bytes left < 16 required for format 4!)
        // subtable at offset 40: format = 4
        bad_cmap_ttf[41] = 4u;
        CHECK(!validateSfntCmapBytes(bad_cmap_ttf.data(), bad_cmap_ttf.size()),
              "truncated cmap format 4 must fail pre-validation");
        CHECK(!registerMemoryFontBytes("mem://bad_cmap4:400:0", bad_cmap_ttf.data(), bad_cmap_ttf.size()),
              "registerMemoryFontBytes must reject truncated cmap format 4");
    }

    // 14b. Replace memory font 25 times (> old 16-slot retirement queue) while holding live FT_Faces
    {
        std::vector<uint8_t> v1(base_data, base_data + base_len);
        v1.push_back(0u);
        CHECK(registerMemoryFont("StreamLifetimeFont", 400, false, v1.data(), v1.size()),
              "initial registerMemoryFont failed");
        const std::string path1 = resolveFontPath("StreamLifetimeFont", "400", "normal");
        CHECK(path1.rfind("mem://streamlifetimefont:400:0@", 0) == 0,
              "expected versioned mem://...@<gen> path, got '%s'", path1.c_str());

        ScopedFTFace design_face = acquireDesignUnitsFace(path1);
        ScopedFTFace pixel_face = getOrCreateFontFace(path1, 24u);
        CHECK(design_face && pixel_face, "failed to acquire FT_Faces for initial memory font");

        std::string last_path = path1;
        for (size_t i = 2; i <= 26; ++i) {
            std::vector<uint8_t> vi(base_data, base_data + base_len);
            vi.resize(base_len + i, 0u);
            CHECK(registerMemoryFont("StreamLifetimeFont", 400, false, vi.data(), vi.size()),
                  "replacement #%zu failed", i);
            last_path = resolveFontPath("StreamLifetimeFont", "400", "normal");
        }
        CHECK(last_path != path1, "replacement must produce distinct versioned mem:// path");

        // Original FT_Faces must remain valid and readable via OwnedMemoryFTStream shared_ptr!
        {
            dong::LockGuard<dong::Mutex> ft_lock(getSharedFreeTypeMutex());
            const FT_UInt gid = FT_Get_Char_Index(design_face.get(), 'A');
            CHECK(gid != 0u, "FT_Get_Char_Index('A') failed on retired memory face");
            CHECK(FT_Load_Glyph(design_face.get(), gid, FT_LOAD_NO_SCALE) == 0,
                  "FT_Load_Glyph NO_SCALE failed on retired design face");
            CHECK(FT_Load_Glyph(pixel_face.get(), gid, FT_LOAD_RENDER) == 0,
                  "FT_Load_Glyph RENDER failed on retired pixel face");
        }
    }

    return true;
}

// ============================================================================
// 15. Mixed-UPEM DrawList glyphs & rasterizeGlyphBitmap actual_raster_px
// ============================================================================
bool test_mixed_upem_drawlist_and_raster_clamped_px() {
    using namespace dong::render;

    // 15a. Mixed-UPEM DrawListEmitter must emit run primary units_per_em on every glyph
    {
        GPUCommandList gpu_list;
        gpu_list.reset();

        const FontId primary_fid = gpu_list.internFont("mem://primary_2048:400:0@1");
        const FontId fallback_fid = gpu_list.internFont("host://sans-serif:400:0");
        const FontId font_ids[2] = {primary_fid, fallback_fid};

        GlyphInstance glyphs[2]{};
        glyphs[0].glyph_id = 36u;
        glyphs[0].pen_x_units = 0.0f;
        glyphs[0].units_per_em = 2048u;
        glyphs[0].font_path_index = 0u;

        glyphs[1].glyph_id = 0x4E2Du;
        glyphs[1].pen_x_units = 1024.0f; // In primary 2048-UPEM coordinate space!
        glyphs[1].units_per_em = 1000u;  // Fallback font's own UPEM differs
        glyphs[1].font_path_index = 1u;

        TextPayload tp{};
        tp.rect = {0.0f, 0.0f, 100.0f, 32.0f};
        tp.baseline_x = 0.0f;
        tp.baseline_y = 24.0f;
        tp.font_size = 24.0f;
        tp.units_per_em = 2048u;
        tp.scale_to_pixels = 24.0f / 2048.0f;
        tp.color = {1.0f, 1.0f, 1.0f, 1.0f};
        tp.primary_font_id = primary_fid;
        tp.font_ids_offset = gpu_list.arena.pushSpan(font_ids, 2u);
        tp.font_id_count = 2u;
        tp.glyphs_offset = gpu_list.arena.pushSpan(glyphs, 2u);
        tp.glyph_count = 2u;

        GPUCommand cmd{};
        cmd.type = GPUCommandType::DrawText;
        cmd.payload_offset = gpu_list.arena.emplace(tp);
        cmd.payload_count = 1u;
        cmd.resource_id = primary_fid;
        gpu_list.commands.push_back(cmd);

        DrawListEmitter emitter;
        emitter.emit(gpu_list);

        uint32_t cmd_count = 0u;
        const dong_draw_cmd_t* cmds = emitter.getCommands(&cmd_count);
        CHECK(cmds != nullptr && cmd_count == 1u, "expected 1 text draw cmd");

        uint32_t gc = 0u;
        const dong_draw_glyph_t* out_glyphs = dong_draw_cmd_get_glyphs(&cmds[0], &gc);
        CHECK(out_glyphs != nullptr && gc == 2u, "expected 2 emitted glyphs");
        CHECK(out_glyphs[0].units_per_em == 2048u, "glyph 0 UPEM expected 2048, got %u", out_glyphs[0].units_per_em);
        CHECK(out_glyphs[1].units_per_em == 2048u,
              "fallback glyph 1 UPEM must match run primary 2048, got %u", out_glyphs[1].units_per_em);
    }

    // 15b. rasterizeGlyphBitmapFromFontPath reports actual_raster_px in reserved when clamped
    {
        ScopedFTFace face = acquireDesignUnitsFace(kEmbeddedFallbackFontPath);
        CHECK(static_cast<bool>(face), "embedded fallback face failed to open");
        FT_UInt gid_a = 0u;
        {
            dong::LockGuard<dong::Mutex> ft_lock(getSharedFreeTypeMutex());
            gid_a = FT_Get_Char_Index(face.get(), 'A');
        }
        CHECK(gid_a != 0u, "missing 'A' in embedded fallback font");

        dong_glyph_bitmap_info_t info_exact{};
        CHECK(rasterizeGlyphBitmapFromFontPath(kEmbeddedFallbackFontPath, gid_a, 24.0f, nullptr, 0u, &info_exact),
              "size query at 24px failed");
        CHECK(info_exact.width > 0u && info_exact.height > 0u, "expected non-empty bitmap at 24px");
        CHECK(info_exact.reserved == 0u, "exact 24px raster must report reserved=0, got %u", info_exact.reserved);

        dong_glyph_bitmap_info_t info_clamped{};
        CHECK(rasterizeGlyphBitmapFromFontPath(kEmbeddedFallbackFontPath, gid_a, 400.0f, nullptr, 0u, &info_clamped),
              "size query at 400px failed");
        CHECK(info_clamped.reserved == 256u,
              "clamped 400px raster must report actual_raster_px=256 in reserved, got %u", info_clamped.reserved);
    }

    return true;
}

// ============================================================================
// 16. TextShaper malformed UTF-8 hardening & CJK host fallback weight/italic
// ============================================================================
bool test_text_shaper_invalid_utf8_and_host_fallback_style() {
    using namespace dong::render;

    struct MockHostProvider {
        DongHostTextProvider provider{};
        DongHostTextProviderVTable vtable{};
        int last_weight = 0;
        int last_italic = 0;
        bool saw_cjk_measure = false;

        MockHostProvider() {
            vtable.can_handle_codepoint = [](DongHostTextProvider*, uint32_t, const char*) -> int {
                return 1;
            };
            vtable.measure_text = [](DongHostTextProvider* p, const char* txt, size_t len,
                                     const char*, int weight, int italic, float sz,
                                     DongHostTextMetrics* out) -> int {
                auto* self = static_cast<MockHostProvider*>(p->user_data);
                if (self && txt && len >= 3 &&
                    static_cast<uint8_t>(txt[0]) == 0xEEu &&
                    static_cast<uint8_t>(txt[1]) == 0x84u &&
                    static_cast<uint8_t>(txt[2]) == 0xA3u) {
                    self->saw_cjk_measure = true;
                    self->last_weight = weight;
                    self->last_italic = italic;
                }
                out->width_px = sz * 0.6f;
                out->ascent_px = sz * 0.8f;
                out->descent_px = sz * 0.2f;
                out->line_height_px = sz * 1.2f;
                return 1;
            };
            vtable.request_font_load = nullptr;
            provider.vtable = &vtable;
            provider.user_data = this;
        }
    };

    DongPlatform* plat = dong_platform_get();
    DongHostTextProvider* prev = plat ? dong_platform_get_host_text_provider(plat) : nullptr;
    MockHostProvider mock;
    if (plat) dong_platform_set_host_text_provider(plat, &mock.provider);

    struct RestoreGuard {
        DongPlatform* p;
        DongHostTextProvider* prev_h;
        ~RestoreGuard() {
            if (p) dong_platform_set_host_text_provider(p, prev_h);
        }
    } guard{plat, prev};

    // 16a. Malformed UTF-8: overlong NUL, surrogate U+D800, >U+10FFFF, and stray 0xE4 before '中'
    {
        TextShaper shaper;
        TextShapeRequest req{};
        req.text = std::string("\xC0\x80\xED\xA0\x80\xF4\x90\x80\x80\xE4\xE4\xB8\xAD", 13);
        req.font_family = "sans-serif";
        req.font_weight = "normal";
        req.font_style = "normal";
        req.font_size = 16.0f;

        ShapedText shaped{};
        CHECK(shaper.shape(req, shaped), "TextShaper failed on malformed UTF-8 input");
        bool found_cjk = false;
        for (const auto& g : shaped.glyphs) {
            CHECK(!(g.glyph_id >= 0xD800u && g.glyph_id <= 0xDFFFu),
                  "surrogate codepoint U+%04X leaked into host glyph_id", g.glyph_id);
            CHECK(g.glyph_id <= 0x10FFFFu,
                  "out-of-range codepoint U+%X leaked into host glyph_id", g.glyph_id);
            if (g.glyph_id == 0x4E2Du) {
                found_cjk = true;
            }
        }
        CHECK(found_cjk, "failed to resync and decode valid U+4E2D ('中') after stray 0xE4 lead byte");
    }

    // 16b. Custom Latin-only Tier-1 memory font falling back to host:// preserves weight/italic
    //      (use PUA U+E123 so no installed system CJK font intercepts before host:// fallback).
    {
        CHECK(registerMemoryFont("LatinOnlyBrand", 700, true,
                                 getEmbeddedFallbackFontData(), getEmbeddedFallbackFontSize()),
              "registerMemoryFont(LatinOnlyBrand) failed");
        mock.saw_cjk_measure = false;
        mock.last_weight = 0;
        mock.last_italic = 0;

        TextShaper shaper;
        TextShapeRequest req{};
        req.text = "A\xEE\x84\xA3"; // "A" + U+E123
        req.font_family = "LatinOnlyBrand";
        req.font_weight = "bold";
        req.font_style = "italic";
        req.font_size = 20.0f;

        ShapedText shaped{};
        CHECK(shaper.shape(req, shaped), "TextShaper failed for mixed Latin+host bold italic");
        bool saw_bold_italic_host = false;
        for (const auto& fp : shaped.font_paths) {
            if (fp == "host://LatinOnlyBrand:700:1") {
                saw_bold_italic_host = true;
            }
        }
        CHECK(saw_bold_italic_host, "expected host://LatinOnlyBrand:700:1 fallback path");
        CHECK(mock.saw_cjk_measure && mock.last_weight == 700 && mock.last_italic == 1,
              "expected host measure_text weight=700 italic=1, got w=%d i=%d",
              mock.last_weight, mock.last_italic);
    }

    return true;
}

// ============================================================================
// 17. CPUBufferSurface lazy allocation & 64-bit overflow protection
// ============================================================================
bool test_cpu_buffer_surface_lazy_and_overflow_safe() {
    using namespace dong::render;

    // 65536x65536*4 overflows 32-bit; must NOT wrap or throw
    {
        CPUBufferSurface huge(65536u, 65536u);
        CHECK(huge.getCPUBuffer() == nullptr, "overflowing CPUBufferSurface must return nullptr");
        huge.clear(255, 0, 0, 255); // Must not crash on nullptr backing
    }

    // 0x0 surface returns nullptr safely
    {
        CPUBufferSurface zero(0u, 0u);
        CHECK(zero.getCPUBuffer() == nullptr, "0x0 CPUBufferSurface must return nullptr");
        zero.clear(0, 0, 0, 0);
    }

    // Normal surface allocates lazily and works across clear/resize
    {
        CPUBufferSurface surf(16u, 8u);
        CHECK(surf.getStride() == 64u, "expected stride 64, got %u", surf.getStride());
        uint8_t* ptr = static_cast<uint8_t*>(surf.getCPUBuffer());
        CHECK(ptr != nullptr, "lazy getCPUBuffer() failed for 16x8");
        CHECK(ptr[0] == 0u && ptr[16u * 8u * 4u - 1u] == 0u, "buffer must be zero-initialized");
        surf.clear(10u, 20u, 30u, 255u);
        CHECK(ptr[0] == 10u && ptr[1] == 20u && ptr[2] == 30u && ptr[3] == 255u,
              "clear pixel mismatch");
        surf.resize(32u, 16u);
        CHECK(surf.getWidth() == 32u && surf.getHeight() == 16u, "resize dimensions mismatch");
        uint8_t* ptr2 = static_cast<uint8_t*>(surf.getCPUBuffer());
        CHECK(ptr2 != nullptr && ptr2[0] == 0u, "re-allocated buffer after resize must be zeroed");
    }

    return true;
}

} // namespace

int main() {
    std::printf("=== Dong Layout & Render Unit Tests ===\n");
    runTest("display_contents_and_none_sibling_offsets", test_display_contents_and_none_sibling_offsets);
    runTest("persistent_yoga_incremental_tree", test_persistent_yoga_incremental_tree);
    runTest("flex_multiline_text_wrapping_and_shared_cache", test_flex_multiline_text_wrapping_and_shared_cache);
    runTest("aspect_ratio_units", test_aspect_ratio_units);
    runTest("frame_arena_and_compact_render_ir", test_frame_arena_and_compact_render_ir);
    runTest("slug_c1_cubics_and_32bit_indices", test_slug_c1_cubics_and_32bit_indices);
    runTest("text_shaper_measure_cache_font_resolver_thread_safety", test_text_shaper_measure_cache_font_resolver_thread_safety);
    runTest("position_relative_shifts_descendants_not_fixed", test_position_relative_shifts_descendants_not_fixed);
    runTest("layout_cache_aba_replacement_safety", test_layout_cache_aba_replacement_safety);
    runTest("slug_truetype_all_off_curve_contours", test_slug_truetype_all_off_curve_contours);
    runTest("text_shaper_units_per_em_zero_guard", test_text_shaper_units_per_em_zero_guard);
    runTest("glyph_atlas_mid_batch_eviction_and_thread_safety", test_glyph_atlas_mid_batch_eviction_and_thread_safety);
    runTest("slug_font_cache_multirow_and_thread_safety", test_slug_font_cache_multirow_and_thread_safety);
    runTest("memory_font_replacement_stream_lifetime_and_cmap_validation", test_memory_font_replacement_stream_lifetime_and_cmap_validation);
    runTest("mixed_upem_drawlist_and_raster_clamped_px", test_mixed_upem_drawlist_and_raster_clamped_px);
    runTest("text_shaper_invalid_utf8_and_host_fallback_style", test_text_shaper_invalid_utf8_and_host_fallback_style);
    runTest("cpu_buffer_surface_lazy_and_overflow_safe", test_cpu_buffer_surface_lazy_and_overflow_safe);

    std::printf("=== Summary: %d passed, %d failed ===\n", g_passed, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
