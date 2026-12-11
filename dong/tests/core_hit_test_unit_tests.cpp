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
#include "dong_world_text.h"

#include "core/dong_context.hpp"
#include "core/engine_view.hpp"
#include "core/hit_tester.hpp"

#include "animation/animation_controller.hpp"
#include "dom/dialog_element.hpp"
#include "dom/dom_manager.hpp"
#include "dom/focus_manager.hpp"
#include "dom/select_element.hpp"
#include "dom/style_engine.hpp"
#include "layout/layout_engine.hpp"
#include "render/painter.hpp"
#include "render/render_surface.hpp"
#include "world/world_text.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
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

    std::printf("=== Summary: %d passed, %d failed ===\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
