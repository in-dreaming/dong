/**
 * @file core_hit_test_unit_tests.cpp
 * @brief Standalone headless C++ unit tests for Core HitTester, dong_context_t,
 *        multi-view isolation, DongDrawList C ABI, and AnimationController wiring.
 *
 * Returns 0 if all tests pass, non-zero otherwise.
 */

#include "dong.h"
#include "dong_drawlist.h"
#include "dong_decal.h"
#include "dong_gpu_driver.h"
#include "dong_platform.h"
#include "dong_world_text.h"

#include "core/dong_context.hpp"
#include "core/dong_parse_utils.hpp"
#include "core/dong_path_utils.hpp"
#include "core/engine_view.hpp"
#include "core/global_shared.hpp"
#include "core/hit_tester.hpp"

#include "animation/animation_controller.hpp"
#include "dom/css/css_parser.hpp"
#include "dom/dialog_element.hpp"
#include "dom/dom_manager.hpp"
#include "dom/event_system.hpp"
#include "dom/focus_manager.hpp"
#include "dom/input_element.hpp"
#include "dom/select_element.hpp"
#include "dom/style_engine.hpp"
#include "layout/layout_engine.hpp"
#include "render/drawlist_emitter.hpp"
#include "render/embedded_fallback_font.hpp"
#include "render/font_metrics.hpp"
#include "render/font_resolver.hpp"
#include "render/gpu_ir.hpp"
#include "render/painter.hpp"
#include "render/render_surface.hpp"
#include "script/script_host_bridge.hpp"
#include "world/world_text.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

struct TestFailure {
    std::string msg;
};

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            char _buf[512];                                                              \
            std::snprintf(_buf, sizeof(_buf), "%s:%d: CHECK(%s) failed",                 \
                          __FILE__, __LINE__, #cond);                                    \
            throw TestFailure{_buf};                                                     \
        }                                                                                \
    } while (0)

#define CHECK_EQ_STR(a, b)                                                               \
    do {                                                                                 \
        const std::string _sa = (a);                                                     \
        const std::string _sb = (b);                                                     \
        if (_sa != _sb) {                                                                \
            char _buf[512];                                                              \
            std::snprintf(_buf, sizeof(_buf), "%s:%d: expected '%s', got '%s'",          \
                          __FILE__, __LINE__, _sb.c_str(), _sa.c_str());                 \
            throw TestFailure{_buf};                                                     \
        }                                                                                \
    } while (0)

#define CHECK_NEAR(a, b, eps)                                                            \
    do {                                                                                 \
        const float _va = static_cast<float>(a);                                         \
        const float _vb = static_cast<float>(b);                                         \
        if (std::fabs(_va - _vb) > static_cast<float>(eps)) {                            \
            char _buf[512];                                                              \
            std::snprintf(_buf, sizeof(_buf), "%s:%d: expected %.3f (+/- %.3f), got %.3f",\
                          __FILE__, __LINE__, _vb, static_cast<float>(eps), _va);        \
            throw TestFailure{_buf};                                                     \
        }                                                                                \
    } while (0)

template <typename Fn>
void runTest(const char* name, Fn&& fn) {
    try {
        fn();
        std::printf("[PASS] %s\n", name);
        ++g_passed;
    } catch (const TestFailure& f) {
        std::printf("[FAIL] %s: %s\n", name, f.msg.c_str());
        ++g_failed;
    } catch (const std::exception& e) {
        std::printf("[FAIL] %s: uncaught std::exception: %s\n", name, e.what());
        ++g_failed;
    } catch (...) {
        std::printf("[FAIL] %s: uncaught unknown exception\n", name);
        ++g_failed;
    }
}

struct HitTestFixture {
    dong::dom::Manager dom;
    dong::layout::Engine layout;
    std::unique_ptr<dong::render::CPUBufferSurface> surface;
    std::unique_ptr<dong::render::Painter> painter;

    void load(const char* html, uint32_t w = 400, uint32_t h = 400) {
        surface = std::make_unique<dong::render::CPUBufferSurface>(w, h);
        painter = std::make_unique<dong::render::Painter>(surface.get());
        if (auto* se = dom.getStyleEngine()) {
            se->setViewportSize(static_cast<float>(w), static_cast<float>(h));
        }
        CHECK(dom.loadHTML(html));
        auto root = dom.getRoot();
        CHECK(root != nullptr);
        if (auto* se = dom.getStyleEngine()) {
            se->computeStylesIncremental(root);
            root->clearStyleDirtyRecursive();
        }
        layout.calculateLayout(root, static_cast<float>(w), static_cast<float>(h));
        root->clearLayoutDirtyRecursive();
        // Prime scroll container client/content rects matching EngineView::loadHTML.
        painter->buildDisplayList(root, &layout);
    }

    std::string hitIdAt(int32_t x, int32_t y) {
        auto node = dong::HitTester::hitTestElementAt(&dom, &layout, x, y);
        return node ? node->getAttribute("id") : "";
    }
};

// ============================================================================
// 1. HitTester Unit Tests
// ============================================================================

void testHitTestScrollContainerOffset() {
    HitTestFixture fx;
    fx.load(R"HTML(
        <!doctype html>
        <html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            #scroller { position: absolute; left: 0; top: 0; width: 200px; height: 100px; overflow-y: scroll; }
            .row { width: 200px; height: 50px; }
        </style></head><body>
            <div id="scroller">
                <div id="item0" class="row"></div>
                <div id="item1" class="row"></div>
                <div id="item2" class="row"></div>
                <div id="item3" class="row"></div>
                <div id="item4" class="row"></div>
                <div id="item5" class="row"></div>
            </div>
        </body></html>
    )HTML");

    CHECK_EQ_STR(fx.hitIdAt(50, 25), "item0");
    CHECK_EQ_STR(fx.hitIdAt(50, 75), "item1");

    auto scroller = fx.dom.getElementById("scroller");
    CHECK(scroller != nullptr);
    auto found_scroller = dong::HitTester::findScrollContainerAt(&fx.dom, &fx.layout, 50, 25);
    CHECK(found_scroller == scroller);

    scroller->scrollBy(0.0f, 100.0f);
    CHECK_NEAR(scroller->getScrollY(), 100.0f, 0.5f);
    CHECK_EQ_STR(fx.hitIdAt(50, 25), "item2");
    CHECK_EQ_STR(fx.hitIdAt(50, 75), "item3");
    // Outside scroll container clip box should not hit scrolled children.
    CHECK(fx.hitIdAt(50, 150) != "item4");
}

void testHitTestOverflowHiddenPaddingBoxClip() {
    HitTestFixture fx;
    fx.load(R"HTML(
        <!doctype html>
        <html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            #clip {
                position: absolute;
                left: 20px; top: 20px;
                width: 100px; height: 100px;
                border: 10px solid #000;
                overflow: hidden;
            }
            #big { width: 200px; height: 200px; }
        </style></head><body id="body">
            <div id="clip"><div id="big"></div></div>
        </body></html>
    )HTML");

    // Inside padding box [30..110, 30..110] -> hits child #big.
    CHECK_EQ_STR(fx.hitIdAt(60, 60), "big");
    // On border ring [20..30] -> outside padding box, hits #clip itself.
    CHECK_EQ_STR(fx.hitIdAt(25, 60), "clip");
    // Outside #clip completely (even though #big extends to 230px) -> clipped!
    CHECK(fx.hitIdAt(150, 60) != "big");
}

void testHitTestPositionSticky() {
    HitTestFixture fx;
    fx.load(R"HTML(
        <!doctype html>
        <html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            #scroller { position: absolute; left: 0; top: 0; width: 200px; height: 120px; overflow-y: scroll; }
            #spacer { width: 200px; height: 40px; }
            #sticky { position: sticky; top: 0px; width: 200px; height: 30px; }
            #filler { width: 200px; height: 400px; }
        </style></head><body>
            <div id="scroller">
                <div id="spacer"></div>
                <div id="sticky"></div>
                <div id="filler"></div>
            </div>
        </body></html>
    )HTML");

    // Before scrolling: spacer is [0..40], sticky is [40..70], filler is [70..470].
    CHECK_EQ_STR(fx.hitIdAt(50, 15), "spacer");
    CHECK_EQ_STR(fx.hitIdAt(50, 50), "sticky");

    auto scroller = fx.dom.getElementById("scroller");
    CHECK(scroller != nullptr);
    scroller->scrollBy(0.0f, 100.0f);
    CHECK_NEAR(scroller->getScrollY(), 100.0f, 0.5f);

    // After scrolling 100px down, #sticky is stuck at top: 0px -> [0..30] in scrollport.
    CHECK_EQ_STR(fx.hitIdAt(50, 15), "sticky");
    CHECK_EQ_STR(fx.hitIdAt(50, 60), "filler");
}

void testHitTestZIndexStackingOrder() {
    HitTestFixture fx;
    fx.load(R"HTML(
        <!doctype html>
        <html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            .box { position: absolute; left: 10px; top: 10px; width: 100px; height: 100px; }
            #neg  { z-index: -1; }
            #auto { }
            #high { z-index: 10; }
            #mid  { z-index: 5; }
        </style></head><body>
            <div id="high" class="box"></div>
            <div id="mid" class="box"></div>
            <div id="auto" class="box"></div>
            <div id="neg" class="box"></div>
        </body></html>
    )HTML");

    // Despite DOM order having #high first and #neg last, z-index 10 wins.
    CHECK_EQ_STR(fx.hitIdAt(50, 50), "high");

    // Hide #high -> #mid (z-index 5) should win.
    auto high = fx.dom.getElementById("high");
    CHECK(high != nullptr);
    high->setInlineStyleProperty("display", "none");
    fx.dom.getStyleEngine()->computeStylesIncremental(fx.dom.getRoot());
    fx.dom.getRoot()->clearStyleDirtyRecursive();
    CHECK_EQ_STR(fx.hitIdAt(50, 50), "mid");

    // Hide #mid -> #auto (z-index 0) beats #neg (z-index -1).
    auto mid = fx.dom.getElementById("mid");
    CHECK(mid != nullptr);
    mid->setInlineStyleProperty("display", "none");
    fx.dom.getStyleEngine()->computeStylesIncremental(fx.dom.getRoot());
    fx.dom.getRoot()->clearStyleDirtyRecursive();
    CHECK_EQ_STR(fx.hitIdAt(50, 50), "auto");
}

void testHitTestDisplayContents() {
    HitTestFixture fx;
    fx.load(R"HTML(
        <!doctype html>
        <html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            #wrapper { display: contents; }
            #inner { width: 80px; height: 40px; }
        </style></head><body>
            <div id="wrapper"><div id="inner"></div></div>
        </body></html>
    )HTML");

    auto wrapper = fx.dom.getElementById("wrapper");
    CHECK(wrapper != nullptr);
    CHECK(fx.layout.getLayout(wrapper) == nullptr);
    CHECK_EQ_STR(fx.hitIdAt(40, 20), "inner");
}

void testHitTestVisibilityHiddenWithVisibleDescendant() {
    HitTestFixture fx;
    fx.load(R"HTML(
        <!doctype html>
        <html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            #bg { position: absolute; left: 0; top: 0; width: 250px; height: 150px; }
            #hidden-parent {
                position: absolute; left: 0; top: 0; width: 200px; height: 100px;
                visibility: hidden;
            }
            #vis-child { width: 60px; height: 40px; visibility: visible; }
        </style></head><body>
            <div id="bg"></div>
            <div id="hidden-parent"><div id="vis-child"></div></div>
        </body></html>
    )HTML");

    // Visible descendant inside visibility:hidden parent is still hit-testable.
    CHECK_EQ_STR(fx.hitIdAt(25, 20), "vis-child");
    // Hidden parent itself is skipped, falling through to #bg.
    CHECK_EQ_STR(fx.hitIdAt(150, 50), "bg");
}

void testHitTestPointerEventsNoneWithAutoDescendant() {
    HitTestFixture fx;
    fx.load(R"HTML(
        <!doctype html>
        <html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            #under { position: absolute; left: 0; top: 0; width: 250px; height: 150px; }
            #pe-none {
                position: absolute; left: 0; top: 0; width: 200px; height: 100px;
                pointer-events: none;
            }
            #pe-auto { width: 60px; height: 40px; pointer-events: auto; }
        </style></head><body>
            <div id="under"></div>
            <div id="pe-none"><div id="pe-auto"></div></div>
        </body></html>
    )HTML");

    CHECK_EQ_STR(fx.hitIdAt(25, 20), "pe-auto");
    CHECK_EQ_STR(fx.hitIdAt(150, 50), "under");
}

void testHitTestTransformOutsideParentBounds() {
    HitTestFixture fx;
    fx.load(R"HTML(
        <!doctype html>
        <html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            #parent { position: absolute; left: 0; top: 0; width: 60px; height: 60px; }
            #moved { width: 50px; height: 50px; transform: translate(120px, 0px); }
        </style></head><body>
            <div id="parent"><div id="moved"></div></div>
        </body></html>
    )HTML");

    // #moved visually sits at [120..170, 0..50], outside unclipped #parent [0..60].
    CHECK_EQ_STR(fx.hitIdAt(145, 25), "moved");
    // Original untransformed area [0..50] hits #parent, NOT #moved.
    CHECK_EQ_STR(fx.hitIdAt(25, 25), "parent");
}

void testHitTestSelectOptgroupGeometry() {
    HitTestFixture fx;
    fx.load(R"HTML(
        <!doctype html>
        <html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            #sel { position: absolute; left: 10px; top: 20px; width: 180px; height: 30px; }
        </style></head><body>
            <select id="sel">
                <optgroup label="Group 1">
                    <option value="a">Alpha</option>
                    <option value="b" disabled>Beta</option>
                </optgroup>
                <optgroup label="Group 2">
                    <option value="c">Gamma</option>
                </optgroup>
            </select>
        </body></html>
    )HTML");

    auto sel = fx.dom.getElementById("sel");
    CHECK(sel != nullptr);
    auto* state = dong::dom::getSelectState(sel);
    CHECK(state != nullptr);
    state->syncFromDOM(sel);

    // 2 optgroup headers (35px each) + 3 options (30px each) = 160px total.
    float sx = 0, sy = 0, sw = 0, sh = 0;
    float dx = 0, dy = 0, dw = 0, dh = 0;
    CHECK(dong::HitTester::computeSelectGeometry(&fx.layout, sel, sx, sy, sw, sh, dx, dy, dw, dh));
    CHECK_NEAR(sx, 10.0f, 1.0f);
    CHECK_NEAR(sy, 20.0f, 1.0f);
    CHECK_NEAR(dy, 50.0f, 1.0f);
    CHECK_NEAR(dh, 160.0f, 1.0f);

    // Row 0: Group 1 header [0..35) -> non-selectable.
    auto r0 = state->hitTestContentY(15.0f);
    CHECK(r0.has_value());
    CHECK(!state->isOptionSelectable(*r0));

    // Row 1: Alpha [35..65) -> selectable.
    auto r1 = state->hitTestContentY(45.0f);
    CHECK(r1.has_value());
    CHECK(state->isOptionSelectable(*r1));

    // Row 2: Beta (disabled) [65..95) -> non-selectable.
    auto r2 = state->hitTestContentY(75.0f);
    CHECK(r2.has_value());
    CHECK(!state->isOptionSelectable(*r2));

    // Row 3: Group 2 header [95..130) -> non-selectable.
    auto r3 = state->hitTestContentY(110.0f);
    CHECK(r3.has_value());
    CHECK(!state->isOptionSelectable(*r3));

    // Row 4: Gamma [130..160) -> selectable.
    auto r4 = state->hitTestContentY(145.0f);
    CHECK(r4.has_value());
    CHECK(state->isOptionSelectable(*r4));
}

// ============================================================================
// 2. dong_context_t + Multi-View Isolation + DrawList C ABI Tests
// ============================================================================

void testDongContextLifecycleAndStats() {
    // Version mismatch must be rejected.
    dong_context_desc_t bad_desc{};
    bad_desc.api_version = DONG_API_VERSION + 99u;
    dong_context_t* bad_ctx = nullptr;
    CHECK(dong_context_create(&bad_desc, &bad_ctx) == DONG_ERR_VERSION_MISMATCH);
    CHECK(bad_ctx == nullptr);

    // Create two independent explicit contexts.
    dong_context_desc_t cdesc{};
    cdesc.api_version = DONG_API_VERSION;
    dong_context_t* ctx_a = nullptr;
    dong_context_t* ctx_b = nullptr;
    CHECK(dong_context_create(&cdesc, &ctx_a) == DONG_OK);
    CHECK(dong_context_create(&cdesc, &ctx_b) == DONG_OK);
    CHECK(ctx_a != nullptr && ctx_b != nullptr);

    dong_context_stats_t stats{};
    CHECK(dong_context_get_stats(ctx_a, &stats) == DONG_OK);
    CHECK(stats.view_count == 0u);

    dong_engine_desc_t edesc{};
    edesc.api_version = DONG_API_VERSION;
    edesc.width = 320;
    edesc.height = 240;
    edesc.context = ctx_a;

    dong_engine_t* e1 = nullptr;
    dong_engine_t* e2 = nullptr;
    CHECK(dong_engine_create(&edesc, &e1) == DONG_OK);
    CHECK(dong_context_get_stats(ctx_a, &stats) == DONG_OK);
    CHECK(stats.view_count == 1u);

    CHECK(dong_engine_create(&edesc, &e2) == DONG_OK);
    CHECK(dong_context_get_stats(ctx_a, &stats) == DONG_OK);
    CHECK(stats.view_count == 2u);

    // ctx_b stays completely isolated with 0 views.
    CHECK(dong_context_get_stats(ctx_b, &stats) == DONG_OK);
    CHECK(stats.view_count == 0u);

    // Bind e3 to ctx_b.
    edesc.context = ctx_b;
    dong_engine_t* e3 = nullptr;
    CHECK(dong_engine_create(&edesc, &e3) == DONG_OK);
    CHECK(dong_context_get_stats(ctx_b, &stats) == DONG_OK);
    CHECK(stats.view_count == 1u);
    CHECK(dong_context_get_stats(ctx_a, &stats) == DONG_OK);
    CHECK(stats.view_count == 2u);

    // Destroying e1 decrements ctx_a view_count to 1.
    dong_engine_destroy(e1);
    CHECK(dong_context_get_stats(ctx_a, &stats) == DONG_OK);
    CHECK(stats.view_count == 1u);

    // Destroying ctx_a handle BEFORE e2 must remain safe (shared_ptr lifetime).
    dong_context_destroy(ctx_a);
    CHECK(dong_engine_load_html(e2, "<html><body><div>alive</div></body></html>") == DONG_OK);
    CHECK(dong_engine_tick(e2) == DONG_OK);
    dong_engine_destroy(e2);

    // Cleanup ctx_b after e3.
    dong_engine_destroy(e3);
    CHECK(dong_context_get_stats(ctx_b, &stats) == DONG_OK);
    CHECK(stats.view_count == 0u);
    dong_context_destroy(ctx_b);
}

void testMultiViewIsolationAndDrawListCAbi() {
    dong_context_desc_t cdesc{};
    cdesc.api_version = DONG_API_VERSION;
    dong_context_t* ctx = nullptr;
    CHECK(dong_context_create(&cdesc, &ctx) == DONG_OK);

    dong_engine_desc_t edesc{};
    edesc.api_version = DONG_API_VERSION;
    edesc.width = 400;
    edesc.height = 300;
    edesc.context = ctx;

    dong_engine_t* e1 = nullptr;
    dong_engine_t* e2 = nullptr;
    CHECK(dong_engine_create(&edesc, &e1) == DONG_OK);
    CHECK(dong_engine_create(&edesc, &e2) == DONG_OK);

    const char* html_rich = R"HTML(
        <!doctype html>
        <html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            #sec1 { width: 100px; height: 40px; background: #224466; cursor: default; }
            #sec1:target { cursor: pointer; }
            #grad {
                width: 120px; height: 40px;
                background: linear-gradient(90deg, #ff0000 0%, #0000ff 100%);
            }
            #pic { display: block; width: 64px; height: 64px; }
        </style></head><body>
            <div id="sec1">Hello</div>
            <div id="grad"></div>
            <img id="pic" src="data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+ip1sAAAAASUVORK5CYII=" />
        </body></html>
    )HTML";

    const char* html_plain = R"HTML(
        <!doctype html>
        <html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            #sec1 { width: 100px; height: 40px; background: #118833; cursor: default; }
            #sec1:target { cursor: pointer; }
        </style></head><body>
            <div id="sec1"></div>
        </body></html>
    )HTML";

    CHECK(dong_engine_load_html(e1, html_rich) == DONG_OK);
    CHECK(dong_engine_load_html(e2, html_plain) == DONG_OK);

    // 1. Per-view :target fragment isolation.
    dong::EngineView* v1 = dong::getEngineView(e1);
    dong::EngineView* v2 = dong::getEngineView(e2);
    CHECK(v1 != nullptr && v2 != nullptr);
    v1->setCurrentFragment("sec1");
    CHECK(dong_engine_tick(e1) == DONG_OK);
    CHECK(dong_engine_tick(e2) == DONG_OK);

    CHECK_EQ_STR(dong_engine_get_cursor_at(e1, 20, 20), "pointer");
    CHECK_EQ_STR(dong_engine_get_cursor_at(e2, 20, 20), "default");

    // 2. Per-view world decal & world text isolation.
    dong_decal_t* decal1 = dong_decal_create(e1);
    CHECK(decal1 != nullptr);
    dong_decal_set_position(decal1, 1.0f, 2.0f, -3.0f);
    dong_decal_set_texture(decal1, "decals/ring.png");

    dong_world_text_t* wt1 = dong_world_text_create(e1);
    CHECK(wt1 != nullptr);
    dong_world_text_set_text(wt1, "CRIT 999");
    dong_world_text_set_position(wt1, 0.0f, 1.0f, -2.0f);
    CHECK(v1->getWorldTextManager()->count() == 1u);
    CHECK(v2->getWorldTextManager()->count() == 0u);

    // 3. Independent DrawList buffers + texture/gradient/glyph C ABI inspection.
    CHECK(dong_drawlist_get_abi_version() == DONG_DRAWLIST_ABI_VERSION);

    uint32_t count1 = 0;
    const dong_draw_cmd_t* cmds1 = dong_drawlist_get_commands(e1, &count1);
    CHECK(cmds1 != nullptr && count1 > 0u);

    uint32_t count2 = 0;
    const dong_draw_cmd_t* cmds2 = dong_drawlist_get_commands(e2, &count2);
    CHECK(cmds2 != nullptr && count2 > 0u);
    CHECK(cmds1 != cmds2);

    bool found_image = false;
    bool found_gradient = false;
    bool found_decal_e1 = false;
    bool found_rect = false;
    uint32_t e1_image_id = 0;

    for (uint32_t i = 0; i < count1; ++i) {
        const dong_draw_cmd_t& c = cmds1[i];
        if (c.type == DONG_DRAW_CMD_RECT) {
            found_rect = true;
            // Typed helpers must reject non-matching command types safely.
            uint32_t gc = 99, sc = 99;
            CHECK(dong_draw_cmd_get_glyphs(&c, &gc) == nullptr && gc == 0u);
            CHECK(dong_draw_cmd_get_gradient_stops(&c, &sc) == nullptr && sc == 0u);
        } else if (c.type == DONG_DRAW_CMD_IMAGE) {
            found_image = true;
            CHECK(c.image_id > 0u);
            e1_image_id = c.image_id;
            dong_drawlist_texture_info_t info{};
            CHECK(dong_engine_get_drawlist_texture_info(e1, c.image_id, &info) == 1);
            CHECK(info.image_id == c.image_id);
            CHECK(info.width == 1u);
            CHECK(info.height == 1u);
            CHECK(info.source_path != nullptr);
            CHECK(std::strstr(info.source_path, "data:image/png;base64,") != nullptr);
        } else if (c.type == DONG_DRAW_CMD_GRADIENT) {
            found_gradient = true;
            uint32_t stop_count = 0;
            const dong_draw_gradient_stop_t* stops = dong_draw_cmd_get_gradient_stops(&c, &stop_count);
            CHECK(stops != nullptr && stop_count >= 2u);
            CHECK_NEAR(stops[0].position, 0.0f, 0.01f);
            CHECK_NEAR(stops[stop_count - 1].position, 1.0f, 0.01f);
        } else if (c.type == DONG_DRAW_CMD_TEXT) {
            uint32_t glyph_count = 0;
            const dong_draw_glyph_t* glyphs = dong_draw_cmd_get_glyphs(&c, &glyph_count);
            if (c.glyph_count > 0) {
                CHECK(glyphs != nullptr && glyph_count == c.glyph_count);
            }
        } else if (c.type == DONG_DRAW_CMD_DECAL) {
            found_decal_e1 = true;
            CHECK(c.decal.texture_path != nullptr);
            CHECK_EQ_STR(c.decal.texture_path, "decals/ring.png");
        }
    }

    CHECK(found_rect);
    CHECK(found_image);
    CHECK(found_gradient);
    CHECK(found_decal_e1);

    // View 2 must NOT see view 1's decal or texture IDs.
    bool found_decal_e2 = false;
    for (uint32_t i = 0; i < count2; ++i) {
        if (cmds2[i].type == DONG_DRAW_CMD_DECAL) {
            found_decal_e2 = true;
        }
    }
    CHECK(!found_decal_e2);

    dong_drawlist_texture_info_t info_e2{};
    CHECK(dong_engine_get_drawlist_texture_info(e2, e1_image_id, &info_e2) == 0);
    CHECK(dong_engine_get_drawlist_texture_info(e1, 0u, &info_e2) == 0);

    // 4. Per-view DocumentContext isolation (modal dialog / focus / pointer capture).
    dong::dom::Manager dm1, dm2;
    dong::dom::FocusManager fm1, fm2;
    dm1.getDocumentContext()->setFocusManager(&fm1);
    dm2.getDocumentContext()->setFocusManager(&fm2);

    CHECK(dm1.loadHTML("<html><body><button id=\"b1_out\">Out</button><dialog id=\"d1\" open><button id=\"b1_in\">In</button></dialog></body></html>"));
    CHECK(dm2.loadHTML("<html><body><button id=\"b2\">Two</button></body></html>"));

    auto b1_out = dm1.getElementById("b1_out");
    auto b1_in = dm1.getElementById("b1_in");
    auto d1 = dm1.getElementById("d1");
    auto b2 = dm2.getElementById("b2");
    CHECK(b1_out != nullptr && b1_in != nullptr && d1 != nullptr && b2 != nullptr);

    dm1.getDocumentContext()->setModalDialogRoot(d1);
    fm1.setModalDialogRoot(d1);
    dm1.getDocumentContext()->setPointerCapture(b1_in);

    // Modal dialog in dm1 makes sibling b1_out inert, allows focusing b1_in inside d1,
    // and leaves dm2 completely unaffected (b2 is NOT inert and focusable independently).
    CHECK(b1_out->isInert());
    CHECK(!b1_in->isInert());
    CHECK(!b2->isInert());

    fm1.setFocus(b1_out);
    CHECK(fm1.getFocusedElement() != b1_out);
    fm1.setFocus(b1_in);

    CHECK(dm1.getDocumentContext()->getModalDialogRoot() == d1);
    CHECK(dm2.getDocumentContext()->getModalDialogRoot() == nullptr);
    CHECK(dm1.getDocumentContext()->getPointerCapture() == b1_in);
    CHECK(dm2.getDocumentContext()->getPointerCapture() == nullptr);
    CHECK(fm1.getFocusedElement() == b1_in);
    CHECK(fm2.getFocusedElement() == nullptr);

    fm2.setFocus(b2);
    CHECK(fm2.getFocusedElement() == b2);
    CHECK(fm1.getFocusedElement() == b1_in);

    // 5. Scene-mode reset on reload (no stuck scene_mode_active_ across loadHTML).
    CHECK(dong_engine_load_html(e1,
        "<!doctype html><html><body style=\"margin:0\"><div style=\"position:absolute;left:0;top:0;width:50px;height:50px;background:#f00\"></div></body></html>") == DONG_OK);
    CHECK(dong_engine_tick(e1) == DONG_OK);
    CHECK(dong_engine_load_html(e1,
        "<!doctype html><html><body style=\"margin:0\"><div style=\"display:flex;width:120px;height:60px;background:#0f0\"></div></body></html>") == DONG_OK);
    CHECK(dong_engine_tick(e1) == DONG_OK);
    uint32_t after_reload_count = 0;
    const dong_draw_cmd_t* after_reload_cmds = dong_drawlist_get_commands(e1, &after_reload_count);
    CHECK(after_reload_cmds != nullptr && after_reload_count > 0u);

    dong_decal_destroy(decal1);
    dong_world_text_destroy(wt1);
    dong_engine_destroy(e1);
    dong_engine_destroy(e2);
    dong_context_destroy(ctx);
}

// ============================================================================
// 3. AnimationController Integration Tests (Paint-Only vs Layout Dirtying)
// ============================================================================

void testAnimationPaintOnlyVsLayoutDirtying() {
    // 3a. Deterministic paint-only vs layout-affecting classification via restyle observer.
    {
        dong::dom::Manager dom;
        dong::animation::AnimationController anim;
        double fake_time = 10.0;

        dom.setRestyleObserver(
            [&](const dong::dom::DOMNodePtr& node,
                const dong::dom::ComputedStyle& prev_style,
                const dong::dom::ComputedStyle& new_style,
                bool had_prior_style) {
                anim.syncNodeAnimations(
                    node, dom.getStyleEngine(), prev_style, new_style, fake_time, had_prior_style);
            });

        CHECK(dom.loadHTML(R"HTML(
            <!doctype html>
            <html><head><style>
                @keyframes fade {
                    from { opacity: 0.2; }
                    to   { opacity: 1.0; }
                }
                #paintbox {
                    width: 100px; height: 100px;
                    animation: fade 1s linear;
                }
            </style></head><body>
                <div id="paintbox"></div>
            </body></html>
        )HTML"));

        auto box = dom.getElementById("paintbox");
        CHECK(box != nullptr);
        CHECK(anim.getAnimationCount() == 1u);

        auto r0 = anim.update(fake_time);
        CHECK(r0.any_paint_dirty);
        CHECK(!r0.any_layout_dirty);
        CHECK_NEAR(box->getComputedStyle().opacity, 0.2f, 0.02f);

        auto r_mid = anim.update(fake_time + 0.5);
        CHECK(r_mid.any_paint_dirty);
        CHECK(!r_mid.any_layout_dirty);
        CHECK_NEAR(box->getComputedStyle().opacity, 0.6f, 0.05f);
    }

    // 3b. Layout-affecting @keyframes (width) marks any_layout_dirty == true.
    {
        dong::dom::Manager dom;
        dong::animation::AnimationController anim;
        double fake_time = 20.0;

        dom.setRestyleObserver(
            [&](const dong::dom::DOMNodePtr& node,
                const dong::dom::ComputedStyle& prev_style,
                const dong::dom::ComputedStyle& new_style,
                bool had_prior_style) {
                anim.syncNodeAnimations(
                    node, dom.getStyleEngine(), prev_style, new_style, fake_time, had_prior_style);
            });

        CHECK(dom.loadHTML(R"HTML(
            <!doctype html>
            <html><head><style>
                @keyframes grow {
                    from { width: 50px; }
                    to   { width: 250px; }
                }
                #layoutbox {
                    width: 50px; height: 40px;
                    animation: grow 1s linear;
                }
            </style></head><body>
                <div id="layoutbox"></div>
            </body></html>
        )HTML"));

        auto box = dom.getElementById("layoutbox");
        CHECK(box != nullptr);
        CHECK(anim.getAnimationCount() == 1u);

        auto r0 = anim.update(fake_time);
        CHECK(r0.any_layout_dirty);
        CHECK_NEAR(box->getComputedStyle().width.value, 50.0f, 1.0f);

        auto r_mid = anim.update(fake_time + 0.5);
        CHECK(r_mid.any_layout_dirty);
        CHECK_NEAR(box->getComputedStyle().width.value, 150.0f, 5.0f);
    }

    // 3c. End-to-end EngineView::loadHTML + EngineView::tick() drives AnimationController
    //     and reflects animated width & opacity into emitted DrawList commands.
    {
        dong::EngineView view(400, 300);
        CHECK(view.loadHTML(R"HTML(
            <!doctype html>
            <html><head><style>
                * { margin: 0; padding: 0; box-sizing: border-box; }
                @keyframes anim_box {
                    from { width: 140px; opacity: 0.5; }
                    to   { width: 140px; opacity: 0.5; }
                }
                #target {
                    width: 40px; height: 50px;
                    background: rgb(255, 0, 0);
                    animation: anim_box 10s linear;
                }
            </style></head><body>
                <div id="target"></div>
            </body></html>
        )HTML"));
        CHECK(view.tick());

        uint32_t count = 0;
        const dong_draw_cmd_t* cmds = view.getDrawListCommands(&count);
        CHECK(cmds != nullptr && count > 0u);

        bool matched_animated_rect = false;
        std::vector<float> layer_opacity_stack = {1.0f};
        for (uint32_t i = 0; i < count; ++i) {
            if (cmds[i].type == DONG_DRAW_CMD_LAYER_PUSH) {
                layer_opacity_stack.push_back(layer_opacity_stack.back() * cmds[i].opacity);
            } else if (cmds[i].type == DONG_DRAW_CMD_LAYER_POP) {
                if (layer_opacity_stack.size() > 1) layer_opacity_stack.pop_back();
            } else if (cmds[i].type == DONG_DRAW_CMD_RECT &&
                       cmds[i].color.r > 0.9f && cmds[i].color.g < 0.1f && cmds[i].color.b < 0.1f) {
                const float effective_alpha = cmds[i].color.a * layer_opacity_stack.back();
                CHECK_NEAR(cmds[i].rect.width, 140.0f, 2.0f);
                CHECK_NEAR(effective_alpha, 0.5f, 0.05f);
                matched_animated_rect = true;
                break;
            }
        }
        CHECK(matched_animated_rect);
    }
}

// ============================================================================
// 4. Regression Tests: detachDriver, Animation DOM Events, Dynamic Dialog,
//    Shift+Tab, ContextMenu, and DrawListEmitter Completeness
// ============================================================================

struct MockGPUDriverState {
    DongGPUDriver driver{};
    DongGPUDriverVTable vtable{};
    bool alive = true;
    uintptr_t next_tex_id = 0x1000u;
    uint32_t create_count = 0;
    uint32_t destroy_count = 0;
    uint32_t destroy_after_teardown = 0;
    std::unordered_set<void*> live_textures;

    MockGPUDriverState() {
        vtable.create_texture = [](DongGPUDriver* d, const DongGPUTextureDesc*) -> DongGPUTexture {
            auto* self = static_cast<MockGPUDriverState*>(d->user_data);
            if (!self || !self->alive) return nullptr;
            void* handle = reinterpret_cast<void*>(self->next_tex_id++);
            self->live_textures.insert(handle);
            ++self->create_count;
            return handle;
        };
        vtable.destroy_texture = [](DongGPUDriver* d, DongGPUTexture tex) {
            auto* self = static_cast<MockGPUDriverState*>(d->user_data);
            if (!self || !tex) return;
            if (!self->alive) {
                ++self->destroy_after_teardown;
                return;
            }
            if (self->live_textures.erase(tex) > 0) {
                ++self->destroy_count;
            }
        };
        vtable.upload_texture = [](DongGPUDriver*, DongGPUTexture, const void*, uint32_t, uint32_t, uint32_t, uint32_t) -> int {
            return 1;
        };
        vtable.upload_texture_subrect = [](DongGPUDriver*, DongGPUTexture, const void*, uint32_t, uint32_t,
                                           uint32_t, uint32_t, uint32_t, void** out_fence) -> int {
            if (out_fence) *out_fence = nullptr;
            return 0;
        };
        vtable.query_fence = [](DongGPUDriver*, void*) -> int { return 1; };
        vtable.release_fence = [](DongGPUDriver*, void*) {};
        vtable.wait_for_gpu = [](DongGPUDriver*) {};
        driver.vtable = &vtable;
        driver.user_data = this;
    }
};

void testDongContextDetachDriverAndMultiSessionReinit() {
    auto ctx = std::make_shared<dong::DongContext>();

    // Session 1: bind explicit DongContext and GlobalShared (defaultContext) to driver1.
    MockGPUDriverState driver1;
    CHECK(ctx->initializeGlyphAtlas(&driver1.driver));
    CHECK(dong::GlobalShared::initialize(&driver1.driver));
    CHECK(ctx->isGlyphAtlasInitialized());
    CHECK(ctx->gpuDriver() == &driver1.driver);
    CHECK(dong::GlobalShared::isInitialized());
    CHECK(dong::GlobalShared::instance() != nullptr);
    CHECK(dong::GlobalShared::instance()->gpuDriver() == &driver1.driver);
    CHECK(dong::GlobalShared::instance()->getGlyphAtlasTierForFontSize(16.0f) != nullptr);
    CHECK(ctx->getGlyphAtlasTierForFontSize(20.0f) != nullptr);
    CHECK(dong::DongContext::findForDriver(&driver1.driver) != nullptr);
    CHECK(driver1.create_count == 8u); // 4 tiers on ctx + 4 tiers on defaultContext
    CHECK(driver1.destroy_count == 0u);

    // Detach driver1 BEFORE driver1 teardown: all textures must be destroyed now.
    dong::DongContext::detachDriver(&driver1.driver);
    CHECK(driver1.destroy_count == driver1.create_count);
    CHECK(driver1.live_textures.empty());
    CHECK(!ctx->isGlyphAtlasInitialized());
    CHECK(ctx->gpuDriver() == nullptr);
    CHECK(ctx->getGlyphAtlasTierForFontSize(16.0f) == nullptr);
    CHECK(!dong::GlobalShared::isInitialized());
    CHECK(dong::DongContext::findForDriver(&driver1.driver) == nullptr);
    driver1.alive = false;

    // Session 2: re-initialize BOTH explicit ctx and GlobalShared with driver2 (no lock-in!).
    MockGPUDriverState driver2;
    CHECK(ctx->initializeGlyphAtlas(&driver2.driver));
    CHECK(dong::GlobalShared::initialize(&driver2.driver));
    CHECK(ctx->isGlyphAtlasInitialized());
    CHECK(ctx->gpuDriver() == &driver2.driver);
    CHECK(dong::GlobalShared::isInitialized());
    CHECK(dong::GlobalShared::instance()->gpuDriver() == &driver2.driver);
    CHECK(dong::GlobalShared::instance()->getGlyphAtlasTierForFontSize(32.0f) != nullptr);
    CHECK(driver2.create_count == 8u);
    CHECK(driver2.destroy_count == 0u);

    dong::DongContext::detachDriver(&driver2.driver);
    dong::GlobalShared::shutdown();
    CHECK(driver2.destroy_count == driver2.create_count);
    CHECK(driver2.live_textures.empty());
    driver2.alive = false;

    CHECK(driver1.destroy_after_teardown == 0u);
    CHECK(driver2.destroy_after_teardown == 0u);
}

void testAnimationAndTransitionDomEventDispatchViaTick() {
    dong::EngineView view(400, 300);
    CHECK(view.loadHTML(R"HTML(
        <!doctype html>
        <html><head><style>
            @keyframes quick_fade {
                from { opacity: 0.2; }
                to   { opacity: 1.0; }
            }
            #parent { width: 200px; height: 200px; }
            #anim_el { width: 50px; height: 50px; opacity: 0.2; }
            #trans_el { width: 50px; height: 50px; opacity: 0.2; transition: opacity 0.025s linear; }
        </style></head><body>
            <div id="parent">
                <div id="anim_el"></div>
                <div id="trans_el"></div>
            </div>
        </body></html>
    )HTML"));

    auto* dom_mgr = view.getDOMManager();
    auto* dispatcher = view.getEventDispatcher();
    CHECK(dom_mgr != nullptr && dispatcher != nullptr);

    auto parent = dom_mgr->getElementById("parent");
    auto anim_el = dom_mgr->getElementById("anim_el");
    auto trans_el = dom_mgr->getElementById("trans_el");
    CHECK(parent != nullptr && anim_el != nullptr && trans_el != nullptr);

    int anim_start_count = 0;
    int anim_end_count = 0;
    int trans_end_count = 0;
    int bubbled_anim_end = 0;
    int bubbled_trans_end = 0;

    dispatcher->addEventListener(anim_el, dong::dom::EventType::ANIMATION_START,
                                 [&](dong::dom::Event& ev) {
                                     CHECK(ev.target == anim_el);
                                     CHECK_EQ_STR(ev.type_name, "animationstart");
                                     ++anim_start_count;
                                 });
    dispatcher->addEventListener(anim_el, dong::dom::EventType::ANIMATION_END,
                                 [&](dong::dom::Event& ev) {
                                     CHECK(ev.target == anim_el);
                                     CHECK_EQ_STR(ev.type_name, "animationend");
                                     ++anim_end_count;
                                 });
    dispatcher->addEventListener(trans_el, "transitionend",
                                 [&](dong::dom::Event& ev) {
                                     CHECK(ev.target == trans_el);
                                     CHECK_EQ_STR(ev.type_name, "transitionend");
                                     ++trans_end_count;
                                 });
    dispatcher->addEventListener(parent, dong::dom::EventType::ANIMATION_END,
                                 [&](dong::dom::Event& ev) {
                                     if (ev.target == anim_el) ++bubbled_anim_end;
                                 });
    dispatcher->addEventListener(parent, dong::dom::EventType::TRANSITION_END,
                                 [&](dong::dom::Event& ev) {
                                     if (ev.target == trans_el) ++bubbled_trans_end;
                                 });

    // Trigger both animation and transition after listeners are registered.
    CHECK(view.tick());
    anim_el->setInlineStyleProperty("animation", "quick_fade 0.025s linear");
    anim_el->markStyleDirty();
    trans_el->setInlineStyleProperty("opacity", "1.0");
    trans_el->markStyleDirty();
    if (auto root = dom_mgr->getRoot()) {
        root->markStyleDirty();
    }
    CHECK(view.tick());

    for (int i = 0; i < 12 && (anim_end_count == 0 || trans_end_count == 0); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        CHECK(view.tick());
    }

    CHECK(anim_start_count >= 1);
    CHECK(anim_end_count >= 1);
    CHECK(trans_end_count >= 1);
    CHECK(bubbled_anim_end >= 1);
    CHECK(bubbled_trans_end >= 1);
}

void testDynamicScriptedDialogShowModalAndReentrantEscape() {
    dong::EngineView view(400, 300);
    // Initial document has NO <dialog> elements at all.
    CHECK(view.loadHTML(R"HTML(
        <!doctype html>
        <html><body>
            <button id="bg_btn">Background</button>
            <div id="host"></div>
        </body></html>
    )HTML"));
    CHECK(view.tick());

    auto* dom_mgr = view.getDOMManager();
    auto* dispatcher = view.getEventDispatcher();
    auto* focus_mgr = view.getFocusManager();
    auto* bridge = view.getScriptHostBridge();
    CHECK(dom_mgr != nullptr && dispatcher != nullptr && focus_mgr != nullptr && bridge != nullptr);

    auto bg_btn = dom_mgr->getElementById("bg_btn");
    CHECK(bg_btn != nullptr);
    CHECK(!bg_btn->isInert());

    // Dynamically create and insert a <dialog> via ScriptHostBridge, then call dialogShowModal.
    const uint64_t host_id = bridge->getElementById("host");
    CHECK(host_id != 0u);
    const uint64_t dialog_id = bridge->createElement("dialog");
    const uint64_t inner_btn_id = bridge->createElement("button");
    CHECK(dialog_id != 0u && inner_btn_id != 0u);
    bridge->appendChild(dialog_id, inner_btn_id);
    bridge->appendChild(host_id, dialog_id);
    bridge->dialogShowModal(dialog_id);

    CHECK(view.tick());

    auto dialog = bridge->findNodeById(dialog_id);
    auto inner_btn = bridge->findNodeById(inner_btn_id);
    CHECK(dialog != nullptr && inner_btn != nullptr);
    CHECK(bridge->dialogOpen(dialog_id));
    CHECK(focus_mgr->getModalDialogRoot() == dialog);
    CHECK(dom_mgr->getDocumentContext()->getModalDialogRoot() == dialog);
    CHECK(bg_btn->isInert());
    CHECK(!inner_btn->isInert());

    // Re-entrant "cancel" handler closes the dialog during Escape dispatch.
    int cancel_fired = 0;
    dispatcher->addEventListener(dialog, dong::dom::EventType::CANCEL,
                                 [&](dong::dom::Event&) {
                                     ++cancel_fired;
                                     bridge->dialogClose(dialog_id, "reentrant_close");
                                 });

    view.sendKey(DONG_KEY_ESCAPE, true);
    CHECK(cancel_fired == 1);
    CHECK(!bridge->dialogOpen(dialog_id));
    CHECK_EQ_STR(bridge->dialogReturnValue(dialog_id), "reentrant_close");
    CHECK(focus_mgr->getModalDialogRoot() == nullptr);
    CHECK(dom_mgr->getDocumentContext()->getModalDialogRoot() == nullptr);
    CHECK(!bg_btn->isInert());

    // Re-open dynamically and test normal Escape close firing both cancel + close.
    const uint64_t dialog2_id = bridge->createElement("dialog");
    bridge->appendChild(host_id, dialog2_id);
    bridge->dialogShowModal(dialog2_id);
    CHECK(view.tick());

    auto dialog2 = bridge->findNodeById(dialog2_id);
    CHECK(dialog2 != nullptr);
    CHECK(focus_mgr->getModalDialogRoot() == dialog2);
    int d2_cancel = 0;
    int d2_close = 0;
    dispatcher->addEventListener(dialog2, dong::dom::EventType::CANCEL,
                                 [&](dong::dom::Event&) { ++d2_cancel; });
    dispatcher->addEventListener(dialog2, dong::dom::EventType::CLOSE,
                                 [&](dong::dom::Event&) { ++d2_close; });

    view.sendKey(DONG_KEY_ESCAPE, true);
    CHECK(d2_cancel == 1);
    CHECK(d2_close == 1);
    CHECK(!bridge->dialogOpen(dialog2_id));
    CHECK(focus_mgr->getModalDialogRoot() == nullptr);
}

void testShiftTabReverseFocus() {
    dong::EngineView view(400, 300);
    CHECK(view.loadHTML(R"HTML(
        <!doctype html>
        <html><body>
            <button id="b1">One</button>
            <button id="b2">Two</button>
            <button id="b3">Three</button>
        </body></html>
    )HTML"));
    CHECK(view.tick());

    auto* dom_mgr = view.getDOMManager();
    auto* focus_mgr = view.getFocusManager();
    CHECK(dom_mgr != nullptr && focus_mgr != nullptr);

    auto b1 = dom_mgr->getElementById("b1");
    auto b2 = dom_mgr->getElementById("b2");
    auto b3 = dom_mgr->getElementById("b3");
    CHECK(b1 != nullptr && b2 != nullptr && b3 != nullptr);

    // Forward Tab: b1 -> b2 -> b3
    view.sendKey(DONG_KEY_TAB, true);
    view.sendKey(DONG_KEY_TAB, false);
    CHECK(focus_mgr->getFocusedElement() == b1);

    view.sendKey(DONG_KEY_TAB, true);
    view.sendKey(DONG_KEY_TAB, false);
    CHECK(focus_mgr->getFocusedElement() == b2);

    view.sendKey(DONG_KEY_TAB, true);
    view.sendKey(DONG_KEY_TAB, false);
    CHECK(focus_mgr->getFocusedElement() == b3);

    // Reverse Shift+Tab: b3 -> b2 -> b1
    view.sendKey(DONG_KEY_LEFT_SHIFT, true);
    view.sendKey(DONG_KEY_TAB, true);
    view.sendKey(DONG_KEY_TAB, false);
    CHECK(focus_mgr->getFocusedElement() == b2);

    view.sendKey(DONG_KEY_TAB, true);
    view.sendKey(DONG_KEY_TAB, false);
    CHECK(focus_mgr->getFocusedElement() == b1);
    view.sendKey(DONG_KEY_LEFT_SHIFT, false);
}

void testContextMenuMouseDispatch() {
    dong::EngineView view(400, 300);
    CHECK(view.loadHTML(R"HTML(
        <!doctype html>
        <html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            #parent { position: absolute; left: 0; top: 0; width: 200px; height: 200px; }
            #box { position: absolute; left: 10px; top: 10px; width: 120px; height: 80px; }
        </style></head><body>
            <div id="parent"><div id="box"></div></div>
        </body></html>
    )HTML"));
    CHECK(view.tick());

    auto* dom_mgr = view.getDOMManager();
    auto* dispatcher = view.getEventDispatcher();
    CHECK(dom_mgr != nullptr && dispatcher != nullptr);

    auto parent = dom_mgr->getElementById("parent");
    auto box = dom_mgr->getElementById("box");
    CHECK(parent != nullptr && box != nullptr);

    int box_hits = 0;
    int parent_hits = 0;
    dispatcher->addEventListener(box, dong::dom::EventType::CONTEXT_MENU,
                                 [&](dong::dom::Event& ev) {
                                     CHECK(ev.target == box);
                                     CHECK_EQ_STR(ev.type_name, "contextmenu");
                                     CHECK(ev.mouse_button == 2);
                                     CHECK(ev.is_trusted);
                                     ++box_hits;
                                 });
    dispatcher->addEventListener(parent, "contextmenu",
                                 [&](dong::dom::Event& ev) {
                                     if (ev.target == box) ++parent_hits;
                                 });

    view.sendMouseMove(50, 40);
    view.sendMouseButton(2, true);

    CHECK(box_hits == 1);
    CHECK(parent_hits == 1);
}

void testDrawListEmitterNineSliceMaskAndTextureDimensions() {
    dong::render::GPUCommandList gpu_list;
    gpu_list.reset();

    // Synthetic 24-byte 16x12 PNG header (PNG sig + IHDR width=16, height=12).
    const std::string png16x12_uri = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABAAAAAM";
    const dong::render::ImageId img_id = gpu_list.internImage(png16x12_uri);

    dong::render::NineSlicePayload ns{};
    ns.rect = {0.0f, 0.0f, 100.0f, 80.0f};
    ns.color = {1.0f, 1.0f, 1.0f, 1.0f};
    ns.image_id = img_id;
    ns.opacity = 0.8f;
    ns.slice_top = 4.0f;
    ns.slice_right = 4.0f;
    ns.slice_bottom = 4.0f;
    ns.slice_left = 4.0f;
    ns.width_top = 10.0f;
    ns.width_right = 10.0f;
    ns.width_bottom = 10.0f;
    ns.width_left = 10.0f;

    dong::render::GPUCommand ns_cmd{};
    ns_cmd.type = dong::render::GPUCommandType::DrawNineSliceQuad;
    ns_cmd.payload_offset = gpu_list.arena.emplace(ns);
    ns_cmd.payload_count = 1;
    ns_cmd.resource_id = img_id;
    gpu_list.commands.push_back(ns_cmd);

    dong::render::GradientColorStop stops[2];
    stops[0].position = 0.0f;
    stops[0].color = {1.0f, 0.0f, 0.0f, 1.0f};
    stops[1].position = 1.0f;
    stops[1].color = {0.0f, 0.0f, 1.0f, 0.0f};

    dong::render::GradientPayload gp{};
    gp.rect = {10.0f, 20.0f, 60.0f, 60.0f};
    gp.angle_deg = 45.0f;
    gp.stops_offset = gpu_list.arena.pushSpan(stops, 2);
    gp.stop_count = 2;

    dong::render::GPUCommand mask_cmd{};
    mask_cmd.type = dong::render::GPUCommandType::ApplyMaskConicGradient;
    mask_cmd.payload_offset = gpu_list.arena.emplace(gp);
    mask_cmd.payload_count = 1;
    gpu_list.commands.push_back(mask_cmd);

    dong::render::DrawListEmitter emitter;
    emitter.emit(gpu_list);

    uint32_t count = 0;
    const dong_draw_cmd_t* cmds = emitter.getCommands(&count);
    CHECK(cmds != nullptr);

    uint32_t image_cmds = 0;
    uint32_t conic_cmds = 0;
    uint32_t registered_img_id = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (cmds[i].type == DONG_DRAW_CMD_IMAGE) {
            ++image_cmds;
            CHECK(cmds[i].image_id > 0u);
            registered_img_id = cmds[i].image_id;
            CHECK_NEAR(cmds[i].opacity, 0.8f, 0.01f);
            CHECK(cmds[i].uv[2] > cmds[i].uv[0]);
            CHECK(cmds[i].uv[3] > cmds[i].uv[1]);
        } else if (cmds[i].type == DONG_DRAW_CMD_CONIC_GRADIENT) {
            ++conic_cmds;
            uint32_t sc = 0;
            const dong_draw_gradient_stop_t* out_stops = dong_draw_cmd_get_gradient_stops(&cmds[i], &sc);
            CHECK(out_stops != nullptr && sc == 2u);
            CHECK_NEAR(out_stops[0].position, 0.0f, 0.01f);
            CHECK_NEAR(out_stops[1].position, 1.0f, 0.01f);
        }
    }
    CHECK(image_cmds == 9u);
    CHECK(conic_cmds == 1u);

    // Top-left corner UV must reflect slice_left/16 = 0.25 and slice_top/12 = 0.3333.
    CHECK_NEAR(cmds[0].uv[0], 0.0f, 0.01f);
    CHECK_NEAR(cmds[0].uv[1], 0.0f, 0.01f);
    CHECK_NEAR(cmds[0].uv[2], 0.25f, 0.01f);
    CHECK_NEAR(cmds[0].uv[3], 4.0f / 12.0f, 0.01f);

    dong_drawlist_texture_info_t info{};
    CHECK(emitter.getTextureInfo(registered_img_id, &info));
    CHECK(info.width == 16u);
    CHECK(info.height == 12u);

    // Also verify GIF89a (24x18) header dimension decoding.
    const uint32_t gif_id = emitter.getOrRegisterImageId("data:image/gif;base64,R0lGODlhGAASAAAA");
    CHECK(gif_id > 0u);
    dong_drawlist_texture_info_t gif_info{};
    CHECK(emitter.getTextureInfo(gif_id, &gif_info));
    CHECK(gif_info.width == 24u);
    CHECK(gif_info.height == 18u);
}

void testDrawListTextMetricsFontPathAndUriJoin() {
    // 1. DrawListEmitter text metrics (font_size, baseline) & 1-based font path lookup table.
    {
        dong::render::GPUCommandList gpu_list;
        gpu_list.reset();

        const dong::render::FontId fid = gpu_list.internFont("/usr/share/fonts/test_ui.ttf");
        dong::render::GlyphInstance g{};
        g.glyph_id = 42u;
        g.pen_x_units = 120.0f;
        g.pen_y_units = 0.0f;
        g.units_per_em = 1000u;
        g.font_path_index = 0u;

        dong::render::TextPayload tp{};
        tp.rect = {10.0f, 10.0f, 120.0f, 28.0f};
        tp.baseline_x = 12.0f;
        tp.baseline_y = 34.0f;
        tp.font_size = 24.0f;
        tp.color = {1.0f, 1.0f, 1.0f, 1.0f};
        tp.primary_font_id = fid;
        tp.glyphs_offset = gpu_list.arena.pushSpan(&g, 1u);
        tp.glyph_count = 1u;

        dong::render::GPUCommand cmd{};
        cmd.type = dong::render::GPUCommandType::DrawText;
        cmd.payload_offset = gpu_list.arena.emplace(tp);
        cmd.payload_count = 1u;
        cmd.resource_id = fid;
        gpu_list.commands.push_back(cmd);

        dong::render::DrawListEmitter emitter;
        emitter.emit(gpu_list);

        uint32_t count = 0u;
        const dong_draw_cmd_t* cmds = emitter.getCommands(&count);
        CHECK(cmds != nullptr && count == 1u);
        CHECK(cmds[0].type == DONG_DRAW_CMD_TEXT);
        CHECK_NEAR(cmds[0].text_font_size, 24.0f, 0.01f);
        CHECK_NEAR(cmds[0].text_baseline_x, 12.0f, 0.01f);
        CHECK_NEAR(cmds[0].text_baseline_y, 34.0f, 0.01f);

        uint32_t glyph_count = 0u;
        const dong_draw_glyph_t* out_glyphs = dong_draw_cmd_get_glyphs(&cmds[0], &glyph_count);
        CHECK(out_glyphs != nullptr && glyph_count == 1u);
        CHECK(out_glyphs[0].glyph_id == 42u);
        CHECK(out_glyphs[0].font_path_index > 0u);
        const char* resolved_font = emitter.getFontPath(out_glyphs[0].font_path_index);
        CHECK(resolved_font != nullptr);
        CHECK_EQ_STR(resolved_font, "/usr/share/fonts/test_ui.ttf");
        CHECK(emitter.getFontPath(0u) == nullptr);
        CHECK(emitter.getFontPath(9999u) == nullptr);
    }

    // 2. Public C API dong_engine_get_drawlist_font_path + res:// URI scheme preservation.
    {
        struct MockResFs {
            DongFileSystem fs{};
            DongFileSystemVTable vtable{};
            std::vector<std::string> requested_paths;
            MockResFs() {
                vtable.exists = [](DongFileSystem* f, const char* p) -> int {
                    auto* self = static_cast<MockResFs*>(f->user_data);
                    if (self && p) self->requested_paths.emplace_back(p);
                    return (p && std::strcmp(p, "res://ui/theme.css") == 0) ? 1 : 0;
                };
                vtable.read_all = [](DongFileSystem* f, const char* p, DongFileData* out) -> DongFileSystemResult {
                    auto* self = static_cast<MockResFs*>(f->user_data);
                    if (self && p) self->requested_paths.emplace_back(p);
                    if (!p || std::strcmp(p, "res://ui/theme.css") != 0 || !out) {
                        return DONG_FS_ERR_NOT_FOUND;
                    }
                    static const char kCss[] = "#panel { width: 123px; height: 45px; }";
                    void* buf = std::malloc(sizeof(kCss) - 1u);
                    if (!buf) return DONG_FS_ERR_IO;
                    std::memcpy(buf, kCss, sizeof(kCss) - 1u);
                    out->data = buf;
                    out->size = sizeof(kCss) - 1u;
                    return DONG_FS_OK;
                };
                vtable.free_data = [](DongFileSystem*, DongFileData* d) {
                    if (d && d->data) {
                        std::free(d->data);
                        d->data = nullptr;
                        d->size = 0;
                    }
                };
                fs.vtable = &vtable;
                fs.user_data = this;
            }
        };

        MockResFs mock_fs;
        DongPlatform* plat = dong_platform_get();
        DongFileSystem* prev_fs = plat ? dong_platform_get_file_system(plat) : nullptr;
        if (plat) dong_platform_set_file_system(plat, &mock_fs.fs);

        dong_engine_desc_t desc{};
        desc.api_version = DONG_API_VERSION;
        desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
        desc.width = 400;
        desc.height = 300;
        dong_engine_t* e = nullptr;
        CHECK(dong_engine_create(&desc, &e) == DONG_OK && e != nullptr);
        CHECK(dong_engine_set_resource_root(e, "res://ui") == DONG_OK);
        CHECK(dong_engine_load_html(e,
            "<!doctype html><html><head><link rel=\"stylesheet\" href=\"theme.css\"></head>"
            "<body><div id=\"panel\">Hello</div></body></html>") == DONG_OK);
        CHECK(dong_engine_tick(e) == DONG_OK);

        // Verify double-slash res://ui/theme.css was preserved (never collapsed to res:/ui/theme.css).
        bool saw_preserved_uri = false;
        bool saw_collapsed_uri = false;
        for (const auto& rp : mock_fs.requested_paths) {
            if (rp == "res://ui/theme.css") saw_preserved_uri = true;
            if (rp.find("res:/ui/") != std::string::npos && rp.find("res://ui/") == std::string::npos) {
                saw_collapsed_uri = true;
            }
        }
        CHECK(saw_preserved_uri);
        CHECK(!saw_collapsed_uri);

        // Null/out-of-range font_id checks on C API.
        CHECK(dong_engine_get_drawlist_font_path(e, 0u) == nullptr);
        CHECK(dong_engine_get_drawlist_font_path(e, 99999u) == nullptr);
        CHECK(dong_engine_get_drawlist_font_path(nullptr, 1u) == nullptr);

        dong_engine_destroy(e);
        if (plat) dong_platform_set_file_system(plat, prev_fs);
    }
}

void testLateMemoryFontUpgradeTriggersRelayoutAndDrawListSwitch() {
    struct MockHostText {
        DongHostTextProvider provider{};
        DongHostTextProviderVTable vtable{};
        MockHostText() {
            vtable.can_handle_codepoint = [](DongHostTextProvider*, uint32_t, const char*) -> int { return 1; };
            vtable.measure_text = [](DongHostTextProvider*, const char*, size_t, const char*,
                                     int, int, float sz, DongHostTextMetrics* out) -> int {
                out->width_px = sz * 2.0f; // Exaggerated advance to make relayout delta obvious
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
    MockHostText mock;
    if (plat) dong_platform_set_host_text_provider(plat, &mock.provider);

    struct Guard {
        DongPlatform* p;
        DongHostTextProvider* prev_h;
        ~Guard() { if (p) dong_platform_set_host_text_provider(p, prev_h); }
    } guard{plat, prev};

    dong_engine_desc_t desc{};
    desc.api_version = DONG_API_VERSION;
    desc.plugin_api_version = DONG_PLUGIN_API_VERSION;
    desc.width = 400;
    desc.height = 200;
    dong_engine_t* e = nullptr;
    CHECK(dong_engine_create(&desc, &e) == DONG_OK && e != nullptr);

    CHECK(dong_engine_load_html(e,
        "<!doctype html><html><body style='margin:0'>"
        "<div id='lbl' style='display:inline-block;font-family:LateUpgradeFont;font-size:20px'>HELLO</div>"
        "</body></html>") == DONG_OK);
    CHECK(dong_engine_tick(e) == DONG_OK);

    auto collectFirstTextFontPath = [e]() -> std::string {
        uint32_t count = 0u;
        const dong_draw_cmd_t* cmds = dong_drawlist_get_commands(e, &count);
        for (uint32_t i = 0; i < count; ++i) {
            if (cmds[i].type == DONG_DRAW_CMD_TEXT) {
                uint32_t gc = 0u;
                const dong_draw_glyph_t* gs = dong_draw_cmd_get_glyphs(&cmds[i], &gc);
                if (gs && gc > 0u) {
                    const char* fp = dong_engine_get_drawlist_font_path(e, gs[0].font_path_index);
                    if (fp) return std::string(fp);
                }
            }
        }
        return {};
    };

    const std::string frame0_font = collectFirstTextFontPath();
    CHECK(frame0_font.rfind("host://", 0) == 0);

    // Register Tier-1 memory font late (with comma-separated alias list) and tick.
    CHECK(dong_font_register_memory(
        "LateUpgradeFont, 'LateUpgradeAlias'", 400, 0,
        dong::render::getEmbeddedFallbackFontData(),
        dong::render::getEmbeddedFallbackFontSize()) == DONG_OK);

    CHECK(dong_engine_tick(e) == DONG_OK);
    const std::string frame1_font = collectFirstTextFontPath();
    CHECK(frame1_font.rfind("mem://lateupgradefont:400:0@", 0) == 0);
    CHECK(dong::render::resolveFontPath("LateUpgradeAlias", "400", "normal") == frame1_font);

    dong_engine_destroy(e);
}

void testFontFaceRequestWeightItalicWoff2RetryAndUriParseUtils() {
    // 1. @font-face request_font_load weight/italic threading, WOFF2 skipping, single candidate, retry
    {
        struct ReqRecord {
            std::string family;
            int weight = 0;
            int italic = 0;
            std::string url;
        };
        struct MockHost {
            DongHostTextProvider provider{};
            DongHostTextProviderVTable vtable{};
            std::vector<ReqRecord> requests;
            MockHost() {
                vtable.can_handle_codepoint = [](DongHostTextProvider*, uint32_t, const char*) -> int { return 1; };
                vtable.measure_text = nullptr;
                vtable.request_font_load = [](DongHostTextProvider* p, const char* fam,
                                              int w, int it, const char* url) {
                    auto* self = static_cast<MockHost*>(p->user_data);
                    if (self) {
                        self->requests.push_back({fam ? fam : "", w, it, url ? url : ""});
                    }
                };
                provider.vtable = &vtable;
                provider.user_data = this;
            }
        };

        DongPlatform* plat = dong_platform_get();
        DongHostTextProvider* prev = plat ? dong_platform_get_host_text_provider(plat) : nullptr;
        MockHost mock;
        if (plat) dong_platform_set_host_text_provider(plat, &mock.provider);

        struct Guard {
            DongPlatform* p;
            DongHostTextProvider* prev_h;
            ~Guard() { if (p) dong_platform_set_host_text_provider(p, prev_h); }
        } guard{plat, prev};

        const std::string src =
            "url('https://cdn.example/brand.woff2?v=1') format('woff2'), "
            "url('https://cdn.example/brand-bold-italic.ttf') format('truetype'), "
            "url('https://cdn.example/brand-fallback.otf') format('opentype')";
        dong::render::registerCssFontFaceRule("RemoteBrand", src, "700", "italic", "");

        CHECK(mock.requests.size() == 1u);
        CHECK_EQ_STR(mock.requests[0].family, "RemoteBrand");
        CHECK(mock.requests[0].weight == 700);
        CHECK(mock.requests[0].italic == 1);
        CHECK_EQ_STR(mock.requests[0].url, "https://cdn.example/brand-bold-italic.ttf");

        // Deduplicated within same document load
        dong::render::registerCssFontFaceRule("RemoteBrand", src, "700", "italic", "");
        CHECK(mock.requests.size() == 1u);

        // Retry allowed after resetPendingRemoteFontRequests() (e.g. reload after transient failure)
        dong::render::resetPendingRemoteFontRequests();
        dong::render::registerCssFontFaceRule("RemoteBrand", src, "700", "italic", "");
        CHECK(mock.requests.size() == 2u);

        // Single-char quote font-family in @font-face must not crash (css_at_rule_parser UB guard)
        dong::dom::CSSParser css_parser;
        auto faces = css_parser.parseFontFaceRules("@font-face { font-family: \"'\"; src: url('a.ttf'); }");
        CHECK(faces.size() == 1u);
        auto faces_single = css_parser.parseFontFaceRules("@font-face { font-family: '; src: url('b.ttf'); }");
        CHECK(faces_single.size() == 1u);
    }

    // 2. dong_path_utils.hpp URI & lexical normalization edge cases
    {
        CHECK(dong::path::hasUriScheme("blob:https://example.com/uuid-123"));
        CHECK(dong::path::hasUriScheme("DATA:image/png;base64,AAAA"));
        CHECK_EQ_STR(dong::path::stripFileUrlPrefix("FILE:///tmp/test.ttf"), "/tmp/test.ttf");
        CHECK_EQ_STR(dong::path::normalizeLexical("file:///abs/a/../b.ttf"), "file:///abs/b.ttf");
        CHECK_EQ_STR(dong::path::normalizeLexical("https://example.com/a/../../secret"),
                     "https://example.com/secret");
        CHECK_EQ_STR(dong::path::joinAndNormalize("", "a/b/../c.ttf"), "a/c.ttf");
        CHECK_EQ_STR(dong::path::joinAndNormalize("/root", "blob:https://x/1"), "blob:https://x/1");
    }

    // 3. dong_parse_utils.hpp tryParseUInt32 rejects \v-1 and \f-1
    {
        uint32_t out = 0u;
        CHECK(!dong::parse::tryParseUInt32("\v-1", out));
        CHECK(!dong::parse::tryParseUInt32("\f-1", out));
        CHECK(!dong::parse::tryParseUInt32("  -5", out));
        CHECK(dong::parse::tryParseUInt32(" \t 42", out) && out == 42u);
    }
}

void testSimpleRegexPatternGroupsClassesAndQuantifiers() {
    using dong::dom::matchSimpleRegexPattern;

    // Groups & alternation
    CHECK(matchSimpleRegexPattern("(abc)+", "abcabc"));
    CHECK(!matchSimpleRegexPattern("(abc)+", "ab"));
    CHECK(!matchSimpleRegexPattern("(abc)+", ""));
    CHECK(!matchSimpleRegexPattern("a(bc)+", "a"));
    CHECK(!matchSimpleRegexPattern("(red|blue)+", ""));
    CHECK(!matchSimpleRegexPattern("[a-z]+(\\.[a-z]+)+", "foo"));
    CHECK(matchSimpleRegexPattern("[a-z]+(\\.[a-z]+)+", "foo.bar"));
    CHECK(matchSimpleRegexPattern("(a?)+", ""));
    CHECK(matchSimpleRegexPattern("(red|blue)-team", "blue-team"));
    CHECK(!matchSimpleRegexPattern("(red|blue)-team", "green-team"));
    CHECK(matchSimpleRegexPattern("https?://(www\\.)?example\\.com", "https://www.example.com"));
    CHECK(matchSimpleRegexPattern("https?://(www\\.)?example\\.com", "http://example.com"));
    CHECK(matchSimpleRegexPattern("(?:foo|bar)\\d+", "bar42"));
    CHECK(matchSimpleRegexPattern("(a|ab)c", "abc")); // Group alternation backtracking

    // Character classes: leading ']', negated '^]', escaped range endpoints, shorthands
    CHECK(matchSimpleRegexPattern("[]a|b]", "]"));
    CHECK(matchSimpleRegexPattern("[]a|b]", "|"));
    CHECK(matchSimpleRegexPattern("[^]a|b]", "x"));
    CHECK(!matchSimpleRegexPattern("[^]a|b]", "]"));
    CHECK(matchSimpleRegexPattern("[\\--9]+", "-059"));
    CHECK(matchSimpleRegexPattern("[0-\\]]+", "0AZ]"));
    CHECK(matchSimpleRegexPattern("[\\D]+", "abc"));
    CHECK(!matchSimpleRegexPattern("[\\D]+", "a5c"));
    CHECK(matchSimpleRegexPattern("[\\W]+", "!?"));
    CHECK(!matchSimpleRegexPattern("[\\W]+", "a!"));
    CHECK(matchSimpleRegexPattern("[\\S]+", "abc"));
    CHECK(!matchSimpleRegexPattern("[\\S]+", "a b"));
    CHECK(matchSimpleRegexPattern("[\\n\\t]+", "\t\n"));

    // Mid-pattern anchors must fail
    CHECK(matchSimpleRegexPattern("^abc$", "abc"));
    CHECK(!matchSimpleRegexPattern("a^b", "ab"));
    CHECK(!matchSimpleRegexPattern("a$b", "ab"));

    // Strict digits-only {m,n}
    CHECK(matchSimpleRegexPattern("a{2}", "aa"));
    CHECK(matchSimpleRegexPattern("a{2,4}", "aaa"));
    CHECK(!matchSimpleRegexPattern("a{2,4}", "a"));
    CHECK(!matchSimpleRegexPattern("a{2abc}", "aa"));
    CHECK(!matchSimpleRegexPattern("a{ 2 }", "aa"));
    CHECK(!matchSimpleRegexPattern("a{+2}", "aa"));

    // Lazy quantifiers
    CHECK(matchSimpleRegexPattern("a+?a", "aaa"));
    CHECK(matchSimpleRegexPattern("a*?b", "aaab"));
    CHECK(matchSimpleRegexPattern("(ab)+?ab", "ababab"));

    // Long pattern > 128 atoms (iterative fast loop must not hit recursion limit)
    std::string long_pat(200u, 'x');
    std::string long_val(200u, 'x');
    CHECK(matchSimpleRegexPattern(long_pat, long_val));
}

} // namespace

int main() {
    std::printf("=== Dong Core HitTester, Context & Animation Unit Tests ===\n");

    runTest("hit_test_scroll_container_offset", testHitTestScrollContainerOffset);
    runTest("hit_test_overflow_hidden_padding_box_clip", testHitTestOverflowHiddenPaddingBoxClip);
    runTest("hit_test_position_sticky", testHitTestPositionSticky);
    runTest("hit_test_z_index_stacking_order", testHitTestZIndexStackingOrder);
    runTest("hit_test_display_contents", testHitTestDisplayContents);
    runTest("hit_test_visibility_hidden_with_visible_descendant", testHitTestVisibilityHiddenWithVisibleDescendant);
    runTest("hit_test_pointer_events_none_with_auto_descendant", testHitTestPointerEventsNoneWithAutoDescendant);
    runTest("hit_test_transform_outside_parent_bounds", testHitTestTransformOutsideParentBounds);
    runTest("hit_test_select_optgroup_geometry", testHitTestSelectOptgroupGeometry);
    runTest("dong_context_lifecycle_and_stats", testDongContextLifecycleAndStats);
    runTest("multi_view_isolation_and_drawlist_c_abi", testMultiViewIsolationAndDrawListCAbi);
    runTest("animation_paint_only_vs_layout_dirtying", testAnimationPaintOnlyVsLayoutDirtying);
    runTest("dong_context_detach_driver_and_multi_session_reinit", testDongContextDetachDriverAndMultiSessionReinit);
    runTest("animation_and_transition_dom_event_dispatch_via_tick", testAnimationAndTransitionDomEventDispatchViaTick);
    runTest("dynamic_scripted_dialog_show_modal_and_reentrant_escape", testDynamicScriptedDialogShowModalAndReentrantEscape);
    runTest("shift_tab_reverse_focus", testShiftTabReverseFocus);
    runTest("context_menu_mouse_dispatch", testContextMenuMouseDispatch);
    runTest("drawlist_emitter_nineslice_mask_and_texture_dimensions", testDrawListEmitterNineSliceMaskAndTextureDimensions);
    runTest("drawlist_text_metrics_font_path_and_uri_join", testDrawListTextMetricsFontPathAndUriJoin);
    runTest("late_memory_font_upgrade_relayout_and_drawlist_switch", testLateMemoryFontUpgradeTriggersRelayoutAndDrawListSwitch);
    runTest("font_face_request_weight_italic_woff2_retry_and_uri_parse_utils", testFontFaceRequestWeightItalicWoff2RetryAndUriParseUtils);
    runTest("simple_regex_pattern_groups_classes_and_quantifiers", testSimpleRegexPatternGroupsClassesAndQuantifiers);

    std::printf("=== Summary: %d passed, %d failed ===\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
