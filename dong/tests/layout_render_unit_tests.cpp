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
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#include "dom/dom_manager.hpp"
#include "layout/layout_engine.hpp"
#include "render/display_list.hpp"
#include "render/font_resolver.hpp"
#include "render/frame_arena.hpp"
#include "render/gpu_ir.hpp"
#include "render/painter.hpp"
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

    std::printf("=== Summary: %d passed, %d failed ===\n", g_passed, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
