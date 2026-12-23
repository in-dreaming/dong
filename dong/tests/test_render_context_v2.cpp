#include "../include/dong_render_v2.h"
#include "../include/dong_tsfg_abi.h"
#include "../backends/gpu/dong_gpu_vk_ops_v2.hpp"
#include "../src/core/dong_render_context_v2.hpp"
#include "../src/core/dong_runtime_v2.hpp"
#include "../src/dom/css/style_v2.hpp"
#include "../src/render/color_emoji_atlas_v2.hpp"
#include "../src/render/font_face_registry.hpp"
#include "../src/render/image_atlas_v2.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool cond, const char* expr, int line, const char* msg = nullptr) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        if (msg) {
            std::fprintf(stderr, "[FAIL] line %d: %s (%s)\n", line, expr, msg);
        } else {
            std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
        }
    }
}

#define CHECK(cond) check((cond), #cond, __LINE__)
#define CHECK_MSG(cond, msg) check((cond), #cond, __LINE__, (msg))

inline DongStringView sv(const char* s) noexcept {
    return DongStringView{s, s ? std::strlen(s) : 0u};
}

inline DongStringView sv(const std::string& s) noexcept {
    return DongStringView{s.data(), s.size()};
}

bool readTextFile(const std::filesystem::path& p, std::string& out) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    const auto sz = ifs.tellg();
    if (sz <= 0) return false;
    out.resize(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    return static_cast<bool>(ifs.read(out.data(), sz));
}

bool readBinFile(const std::filesystem::path& p, std::vector<uint8_t>& out) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    const auto sz = ifs.tellg();
    if (sz <= 0) return false;
    out.resize(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    return static_cast<bool>(ifs.read(reinterpret_cast<char*>(out.data()), sz));
}

std::vector<uint8_t> makeBmp24(uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b) {
    const uint32_t row_stride = ((w * 3u + 3u) / 4u) * 4u;
    const uint32_t pixel_bytes = row_stride * h;
    const uint32_t file_size = 54u + pixel_bytes;
    std::vector<uint8_t> buf(file_size, 0u);
    auto put16 = [&](size_t off, uint16_t v) {
        buf[off] = static_cast<uint8_t>(v & 0xFFu);
        buf[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
    };
    auto put32 = [&](size_t off, uint32_t v) {
        buf[off] = static_cast<uint8_t>(v & 0xFFu);
        buf[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
        buf[off + 2] = static_cast<uint8_t>((v >> 16u) & 0xFFu);
        buf[off + 3] = static_cast<uint8_t>((v >> 24u) & 0xFFu);
    };
    buf[0] = 'B';
    buf[1] = 'M';
    put32(2, file_size);
    put32(10, 54u);
    put32(14, 40u);
    put32(18, w);
    put32(22, static_cast<uint32_t>(-static_cast<int32_t>(h)));
    put16(26, 1u);
    put16(28, 24u);
    put32(34, pixel_bytes);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const size_t off = 54u + static_cast<size_t>(y) * row_stride + static_cast<size_t>(x) * 3u;
            buf[off + 0] = b;
            buf[off + 1] = g;
            buf[off + 2] = r;
        }
    }
    return buf;
}

// ============================================================================
// 1. Rich CSS v2 parsing & shorthands test
// ============================================================================
void testRichCssV2() {
    std::printf("  [1] Testing rich CSS v2 parsing (colors, gradients, shorthands, vars)...\n");
    using namespace dong::dom;

    StyleColor c{};
    CHECK(parseColorRgba8("hsl(120, 100%, 50%)", &c));
    CHECK(c.r() == 0 && c.g() == 255 && c.b() == 0 && c.a() == 255);

    CHECK(parseColorRgba8("hsla(240deg, 100%, 50%, 0.5)", &c));
    CHECK(c.r() == 0 && c.g() == 0 && c.b() == 255 && c.a() >= 127 && c.a() <= 128);

    CHECK(parseColorRgba8("hsl(0 100% 50% / 50%)", &c));
    CHECK(c.r() == 255 && c.g() == 0 && c.b() == 0 && c.a() >= 127 && c.a() <= 128);

    CHECK(parseColorRgba8("navy", &c) && c.rgba8 == 0x000080FFu);
    CHECK(parseColorRgba8("teal", &c) && c.rgba8 == 0x008080FFu);
    CHECK(parseColorRgba8("coral", &c) && c.rgba8 == 0xFF7F50FFu);
    CHECK(parseColorRgba8("crimson", &c) && c.rgba8 == 0xDC143CFFu);
    CHECK(parseColorRgba8("dodgerblue", &c) && c.rgba8 == 0x1E90FFFFu);
    CHECK(parseColorRgba8("rebeccapurple", &c) && c.rgba8 == 0x663399FFu);
    CHECK(parseColorRgba8("whitesmoke", &c) && c.rgba8 == 0xF5F5F5FFu);

    {
        AtomTable atoms;
        std::string arena;
        std::vector<CSSDeclaration> decls;
        compileDeclarations("background: #1a1a2e;", atoms, arena, decls);
        ComputedStyleCore st{};
        for (const auto& d : decls) applyDeclaration(d, arena, atoms, st);
        CHECK(st.background_color.rgba8 == 0x1A1A2EFFu);
        CHECK(st.hasDefaultRare());
    }

    {
        AtomTable atoms;
        std::string arena;
        std::vector<CSSDeclaration> decls;
        compileDeclarations(
            "background: linear-gradient(135deg, #667eea 0%, #764ba2 100%);",
            atoms, arena, decls);
        ComputedStyleCore st{};
        for (const auto& d : decls) applyDeclaration(d, arena, atoms, st);
        CHECK(!st.hasDefaultRare());
        CHECK(st.rare().gradient_kind == GradientKind::Linear);
        CHECK(st.rare().gradient_repeating == 0);
        CHECK(std::fabs(st.rare().gradient_angle_deg - 135.0f) < 0.01f);
        CHECK(st.rare().gradient_stops.size() == 2);
        CHECK(st.rare().gradient_stops[0].color.rgba8 == 0x667EEAFFu);
        CHECK(st.rare().gradient_stops[1].color.rgba8 == 0x764BA2FFu);
    }
    {
        AtomTable atoms;
        std::string arena;
        std::vector<CSSDeclaration> decls;
        compileDeclarations(
            "background: radial-gradient(circle at 30% 20%, #1d2f3f, #0b0e17);",
            atoms, arena, decls);
        ComputedStyleCore st{};
        for (const auto& d : decls) applyDeclaration(d, arena, atoms, st);
        CHECK(st.rare().gradient_kind == GradientKind::Radial);
        CHECK(std::fabs(st.rare().gradient_cx - 0.30f) < 0.01f);
        CHECK(std::fabs(st.rare().gradient_cy - 0.20f) < 0.01f);
        CHECK(st.rare().gradient_stops.size() == 2);
    }
    {
        AtomTable atoms;
        std::string arena;
        std::vector<CSSDeclaration> decls;
        compileDeclarations(
            "background-image: repeating-conic-gradient(from 45deg at 50% 50%, red, yellow, lime, blue);",
            atoms, arena, decls);
        ComputedStyleCore st{};
        for (const auto& d : decls) applyDeclaration(d, arena, atoms, st);
        CHECK(st.rare().gradient_kind == GradientKind::Conic);
        CHECK(st.rare().gradient_repeating == 1);
        CHECK(std::fabs(st.rare().gradient_angle_deg - 45.0f) < 0.01f);
        CHECK(st.rare().gradient_stops.size() == 4);
        CHECK(std::fabs(st.rare().gradient_stops[1].position - (1.0f / 3.0f)) < 0.01f);
    }

    {
        AtomTable atoms;
        std::string arena;
        std::vector<CSSDeclaration> decls;
        compileDeclarations(
            "box-shadow: 0 8px 24px rgba(0, 0, 0, 0.5), inset 0 0 12px 2px cyan;"
            "border: 2px solid #00ffff;"
            "border-bottom: 4px dashed coral;"
            "border-radius: 50% 10px 30% 5px;"
            "inset: 10px 20px;"
            "gap: 8px 16px;"
            "flex: 1;"
            "font: italic bold 24px/1.5 monospace;"
            "transform: translate(-50%, -50%) scale(1.25);",
            atoms, arena, decls);
        ComputedStyleCore st{};
        for (const auto& d : decls) applyDeclaration(d, arena, atoms, st);
        CHECK(st.rare().box_shadows.size() == 2);
        CHECK(st.rare().box_shadows[0].inset == 0 && st.rare().box_shadows[0].offset_y == 8.0f &&
              st.rare().box_shadows[0].blur == 24.0f);
        CHECK(st.rare().box_shadows[1].inset == 1 && st.rare().box_shadows[1].spread == 2.0f &&
              st.rare().box_shadows[1].color.rgba8 == 0x00FFFFFFu);
        CHECK(st.borderWidthPx(0) == 2.0f && st.borderStyle(0) == DONG_BORDER_STYLE_SOLID);
        CHECK(st.borderWidthPx(2) == 4.0f && st.borderStyle(2) == DONG_BORDER_STYLE_DASHED);
        CHECK((st.rare().has_border_side_color & (1u << 2)) != 0);
        CHECK(st.rare().border_side_color[2].rgba8 == 0xFF7F50FFu);
        CHECK(st.isBorderRadiusPercent(0) && st.borderRadiusPercent(0) == 50.0f);
        CHECK(!st.isBorderRadiusPercent(1) && st.borderRadiusPx(1) == 10.0f);
        CHECK(st.isBorderRadiusPercent(2) && st.borderRadiusPercent(2) == 30.0f);
        CHECK(!st.isBorderRadiusPercent(3) && st.borderRadiusPx(3) == 5.0f);
        CHECK(st.rare().inset[0].value() == 10.0f && st.rare().inset[1].value() == 20.0f &&
              st.rare().inset[2].value() == 10.0f && st.rare().inset[3].value() == 20.0f);
        CHECK(st.row_gap.value() == 8.0f && st.column_gap.value() == 16.0f);
        CHECK(st.flex_grow == 1.0f && st.flex_shrink == 1.0f && st.flex_basis.isPx() &&
              st.flex_basis.value() == 0.0f);
        CHECK(st.font_style == DONG_FONT_STYLE_ITALIC && st.font_weight == DONG_FONT_WEIGHT_BOLD &&
              st.font_size == 24.0f);
        CHECK(st.rare().transform_tx_pct == 1 && st.rare().transform_tx == -50.0f);
        CHECK(st.rare().transform_ty_pct == 1 && st.rare().transform_ty == -50.0f);
        CHECK(std::fabs(st.rare().transform_sx - 1.25f) < 0.001f);
    }

    {
        DOMArena dom;
        StyleSheetV2 sheet;
        sheet.parse(
            ":root { --bg: #0a0a1a; --accent: #6366f1; }"
            "body { background: var(--bg); color: var(--missing, #e2e8f0); }",
            dom.atoms());
        CHECK(sheet.customProps().size() == 2);
        DongNodeHandle doc = dom.createDocument();
        DongNodeHandle html = dom.createElement(static_cast<DongAtomId>(BuiltinAtom::Html));
        DongNodeHandle body = dom.createElement(static_cast<DongAtomId>(BuiltinAtom::Body));
        dom.appendChild(doc, html);
        dom.appendChild(html, body);
        ComputedStyleCore st{};
        sheet.computeCascade(dom, body, {}, dom.atoms(), st);
        CHECK(st.background_color.rgba8 == 0x0A0A1AFFu);
        CHECK(st.color.rgba8 == 0xE2E8F0FFu);
    }
}

// ============================================================================
// 2. Atlas atomic dirty-range token & frame-pinning tests
// ============================================================================
void testAtlasDirtyTokenAndFramePinning() {
    std::printf("  [2] Testing ImageAtlasV2 & ColorEmojiAtlasV2 dirty token + frame pinning...\n");
    using namespace dong::render;

    {
        ImageAtlasConfig cfg;
        cfg.width = 64;
        cfg.height = 64;
        cfg.padding = 1;
        cfg.oversize_threshold = 48;
        ImageAtlasV2 atlas(cfg);

        const auto tile = makeBmp24(30, 30, 200, 80, 40);
        const uint64_t g0 = atlas.dirtyGeneration();
        atlas.beginFrame(1);

        ImageInfo t[4]{};
        for (int i = 0; i < 4; ++i) {
            CHECK(atlas.getOrInsertEncoded("t" + std::to_string(i), tile.data(), tile.size(), t[i]));
        }
        const uint64_t g1 = atlas.dirtyGeneration();
        CHECK(g1 > g0);
        CHECK(!atlas.getDirtyRange().empty());

        CHECK(!atlas.clearDirtyRangeIfGeneration(g0));
        CHECK(!atlas.getDirtyRange().empty());
        CHECK(atlas.clearDirtyRangeIfGeneration(g1));
        CHECK(atlas.getDirtyRange().empty());

        atlas.beginFrame(2);
        CHECK(atlas.pinEntry(t[0].handle));
        CHECK(atlas.pinEntry(t[1].handle));
        CHECK(atlas.pinEntry("t2"));

        ImageInfo t4{};
        CHECK(atlas.getOrInsertEncoded("t4", tile.data(), tile.size(), t4));
        CHECK(atlas.isValid(t[0].handle));
        CHECK(atlas.isValid(t[1].handle));
        CHECK(atlas.isValid(t[2].handle));
        CHECK(!atlas.isValid(t[3].handle));
        CHECK(atlas.isValid(t4.handle));
        CHECK(atlas.getStats().reset_count == 0u);

        ImageInfo t5{};
        CHECK(!atlas.getOrInsertEncoded("t5", tile.data(), tile.size(), t5));
        CHECK(atlas.isValid(t[0].handle) && atlas.isValid(t[1].handle) &&
              atlas.isValid(t[2].handle) && atlas.isValid(t4.handle));

        atlas.beginFrame(3);
        CHECK(atlas.getOrInsertEncoded("t5", tile.data(), tile.size(), t5));
        CHECK(atlas.isValid(t5.handle));
        CHECK(atlas.getStats().reset_count == 1u);
    }
}

// ============================================================================
// 3. View interaction (hit_test, hover/active/click, wheel scroll, text input)
// ============================================================================
void testViewInteractionAndHitTest() {
    std::printf("  [3] Testing DongViewV2 hit_test, hover/active/click, wheel scroll, text input...\n");

    DongView* view = dong_view_v2_create(400, 300);
    CHECK(view != nullptr);
    if (!view) return;

    const char* html = R"HTML(
        <html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            body { background: transparent; width: 400px; height: 300px; }
            #btn { position: absolute; left: 20px; top: 20px; width: 120px; height: 40px; background: #3366cc; }
            #btn:hover { background: #5588ee; }
            #btn:active { background: #113388; }
            #scroller { position: absolute; left: 20px; top: 80px; width: 200px; height: 100px; overflow-y: auto; }
            #tall { width: 180px; height: 320px; background: #222; }
            #inp { position: absolute; left: 20px; top: 200px; width: 180px; height: 32px; }
        </style></head>
        <body>
            <button id="btn">Click</button>
            <div id="scroller"><div id="tall"></div></div>
            <input id="inp" value="hi"/>
        </body></html>
    )HTML";

    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_is_dirty(view) == DONG_TRUE);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

    DongNodeHandle btn{}, scroller{}, inp{};
    CHECK(dong_dom_query_id_str(view, sv("btn"), &btn) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("scroller"), &scroller) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("inp"), &inp) == DONG_RESULT_OK);

    DongNodeHandle hit{};
    CHECK(dong_view_v2_hit_test(view, 350, 250, DONG_TRUE, &hit) == DONG_RESULT_OK);
    CHECK_MSG(hit.index == 0, "Transparent root should be ignored");

    CHECK(dong_view_v2_hit_test(view, 350, 250, DONG_FALSE, &hit) == DONG_RESULT_OK);
    CHECK_MSG(hit.index != 0, "Root should be hit when ignore_transparent_root=false");

    CHECK(dong_view_v2_hit_test(view, 50, 35, DONG_TRUE, &hit) == DONG_RESULT_OK);
    CHECK(hit.index == btn.index);

    struct EvtLog {
        int enter = 0, down = 0, up = 0, click = 0, wheel = 0, scroll = 0, text = 0;
    } log{};
    auto onEvt = [](void* ud, DongView* /*v*/, const DongUiEvent* e) -> uint8_t {
        auto* l = static_cast<EvtLog*>(ud);
        if (e->kind == DONG_EVT_MOUSE_ENTER) ++l->enter;
        else if (e->kind == DONG_EVT_MOUSE_DOWN) ++l->down;
        else if (e->kind == DONG_EVT_MOUSE_UP) ++l->up;
        else if (e->kind == DONG_EVT_CLICK) ++l->click;
        else if (e->kind == DONG_EVT_WHEEL) ++l->wheel;
        else if (e->kind == DONG_EVT_SCROLL) ++l->scroll;
        else if (e->kind == DONG_EVT_TEXT_INPUT) ++l->text;
        return DONG_EVT_ACTION_NONE;
    };
    CHECK(dong_event_set_callback(view, onEvt, &log) == DONG_RESULT_OK);
    uint64_t lid = 0;
    CHECK(dong_event_listen(view, btn, DONG_EVT_NONE, DONG_EVT_MASK_TARGET, &lid) == DONG_RESULT_OK);
    CHECK(dong_event_listen(view, scroller, DONG_EVT_NONE, DONG_EVT_MASK_ALL, &lid) == DONG_RESULT_OK);
    CHECK(dong_event_listen(view, inp, DONG_EVT_TEXT_INPUT, DONG_EVT_MASK_TARGET, &lid) == DONG_RESULT_OK);

    CHECK(dong_view_v2_send_mouse_move(view, 50, 35) == DONG_RESULT_OK);
    CHECK(log.enter == 1);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    const auto* bst = view->impl.styleFor(btn);
    CHECK(bst && bst->background_color.rgba8 == 0x5588EEFFu);

    CHECK(dong_view_v2_send_mouse_button(view, 0, 1, 50, 35) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    bst = view->impl.styleFor(btn);
    CHECK(bst && bst->background_color.rgba8 == 0x113388FFu);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 0, 50, 35) == DONG_RESULT_OK);
    CHECK(log.down == 1 && log.up == 1 && log.click == 1);

    CHECK(dong_view_v2_send_mouse_wheel(view, 80, 120, 0.0f, 60.0f) == DONG_RESULT_OK);
    CHECK(log.wheel >= 1 && log.scroll == 1);
    CHECK(std::fabs(view->impl.scrollOffset(scroller.index).second - 60.0f) < 0.5f);
    CHECK(dong_view_v2_send_mouse_wheel(view, 80, 120, 0.0f, 500.0f) == DONG_RESULT_OK);
    CHECK(std::fabs(view->impl.scrollOffset(scroller.index).second - 220.0f) < 0.5f);

    CHECK(dong_view_v2_send_mouse_button(view, 0, 1, 50, 210) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 0, 50, 210) == DONG_RESULT_OK);
    DongNodeHandle foc{};
    CHECK(dong_view_v2_get_focus(view, &foc) == DONG_RESULT_OK && foc.index == inp.index);
    CHECK(dong_view_v2_send_text(view, sv("!A")) == DONG_RESULT_OK);
    CHECK(log.text == 2);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_BACKSPACE, 1) == DONG_RESULT_OK);
    std::string_view val_sv;
    CHECK(view->impl.arena().getAttr(inp, static_cast<DongAtomId>(dong::dom::BuiltinAtom::Value), &val_sv) ==
          DONG_RESULT_OK);
    CHECK(val_sv == "hi!");

    dong_view_v2_destroy(view);
}

// ============================================================================
// 4. Multi-view Vulkan DongRenderContextV2 E2E rendering + BMP/PNG export
// ============================================================================
void testVulkanRenderContextMultiView() {
    std::printf("  [4] Testing DongRenderContextV2 multi-view Vulkan rendering + BMP/PNG export...\n");

    DongRenderCtxVulkanConfigV2 cfg{};
    cfg.prefer_software_device = 1;
    cfg.enable_surface = 0;

    DongRenderContextV2* ctx = dong_render_ctx_v2_create_vulkan(&cfg);
    CHECK_MSG(ctx != nullptr, "dong_render_ctx_v2_create_vulkan failed");
    if (!ctx) return;

    const char* dev = dong_render_ctx_v2_device_name(ctx);
    CHECK(dev != nullptr && dev[0] != '\0');
    CHECK(dong_render_ctx_v2_get_vulkan_ops(ctx) != nullptr);
    std::printf("      Vulkan device: %s\n", dev);

    DongView* v1 = dong_view_v2_create(640, 420);
    CHECK(v1 != nullptr);
    CHECK(dong_render_ctx_v2_attach_view(ctx, v1) == DONG_RESULT_OK);

    const char* rich_html = R"HTML(
        <!DOCTYPE html><html><head><style>
            * { margin: 0; padding: 0; box-sizing: border-box; }
            body {
                width: 640px; height: 420px;
                background: linear-gradient(135deg, #667eea 0%, #764ba2 100%);
                display: flex; flex-direction: column; align-items: center; justify-content: center;
                gap: 16px;
                font-family: sans-serif;
            }
            .card {
                width: 520px; padding: 24px 32px;
                background: rgba(255, 255, 255, 0.94);
                border-radius: 20px;
                border: 2px solid #00ffff;
                box-shadow: 0 12px 32px rgba(0, 0, 0, 0.35), inset 0 0 12px rgba(102, 126, 234, 0.25);
                text-align: center;
            }
            h1 { color: #222244; font-size: 28px; margin-bottom: 10px; }
            p { color: #445566; font-size: 16px; margin-bottom: 14px; }
            .row { display: flex; justify-content: center; gap: 16px; align-items: center; }
            .circle {
                width: 64px; height: 64px; border-radius: 50%;
                background: radial-gradient(circle at 35% 35%, #ff9966, #ff5e62);
            }
            .pill {
                width: 140px; height: 50px; border-radius: 50%;
                background: conic-gradient(from 0deg, #ff4d4d, #ffd24d, #4dff88, #4da6ff, #ff4d4d);
            }
        </style></head>
        <body>
            <div class="card">
                <h1>Hello Dong v2 🚀 中文</h1>
                <p>Zero SDL · Pure Vulkan + Slug + Taffy 🔥</p>
                <div class="row">
                    <div class="circle"></div>
                    <div class="pill"></div>
                </div>
            </div>
        </body></html>
    )HTML";

    CHECK(dong_view_v2_load_html(v1, sv(rich_html)) == DONG_RESULT_OK);
    DongRenderTargetV2 rt1 = dong_render_ctx_v2_create_target(ctx, 640, 420);
    CHECK(rt1 != DONG_INVALID_RENDER_TARGET_V2);

    const float clear_bg[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    DongRenderFrameStatsV2 st1{};
    CHECK(dong_render_ctx_v2_render_view(ctx, v1, rt1, clear_bg, DONG_TRUE, &st1) == DONG_RESULT_OK);
    CHECK(st1.render_passes >= 1);
    CHECK(st1.uber_draws >= 1);
    CHECK(st1.slug_draws >= 1);
    CHECK(dong_view_v2_is_dirty(v1) == DONG_FALSE);

    DongRenderFrameStatsV2 st1_f2{};
    CHECK(dong_render_ctx_v2_render_view(ctx, v1, rt1, clear_bg, DONG_TRUE, &st1_f2) == DONG_RESULT_OK);
    CHECK(st1_f2.slug_bytes_uploaded == 0);
    CHECK(st1_f2.shaping_passes == st1.shaping_passes);

    uint32_t rw = 0, rh = 0;
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt1, nullptr, 0, &rw, &rh) == DONG_RESULT_ERR_BUFFER_TOO_SMALL);
    CHECK(rw == 640 && rh == 420);
    std::vector<uint8_t> pixels(static_cast<size_t>(rw) * rh * 4u);
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt1, pixels.data(), pixels.size(), &rw, &rh) == DONG_RESULT_OK);

    CHECK(pixels[0] > 70 && pixels[2] > 180 && pixels[3] == 255);
    const size_t card_px = (static_cast<size_t>(130) * 640u + 320u) * 4u;
    CHECK(pixels[card_px] > 150 && pixels[card_px + 1] > 150 && pixels[card_px + 2] > 150);

    const std::string bmp_path = (std::filesystem::temp_directory_path() / "dong_v2_render_ctx_test.bmp").string();
    const std::string png_path = (std::filesystem::temp_directory_path() / "dong_v2_render_ctx_test.png").string();
    const std::string img_png_path = (std::filesystem::temp_directory_path() / "dong_v2_image_test.png").string();
    const std::string dui_png_path = (std::filesystem::temp_directory_path() / "dong_v2_dong_ui.png").string();
    const std::string hud_png_path = (std::filesystem::temp_directory_path() / "dong_v2_hud.png").string();
    CHECK(dong_render_ctx_v2_save_bmp(ctx, rt1, bmp_path.c_str()) == DONG_RESULT_OK);
    CHECK(dong_render_ctx_v2_save_png(ctx, rt1, png_path.c_str()) == DONG_RESULT_OK);

    std::vector<uint8_t> bmp_bytes, png_bytes;
    CHECK(readBinFile(bmp_path, bmp_bytes));
    CHECK(bmp_bytes.size() == 54u + 640u * 420u * 4u);
    CHECK(bmp_bytes[0] == 'B' && bmp_bytes[1] == 'M');

    CHECK(readBinFile(png_path, png_bytes));
    CHECK(png_bytes.size() > 1000u);
    CHECK(png_bytes[0] == 0x89 && png_bytes[1] == 'P' && png_bytes[2] == 'N' && png_bytes[3] == 'G');

    std::printf("      View1: passes=%u uber=%u slug=%u emoji=%u slug_up_f2=%llu bmp=%zuB png=%zuB\n",
                st1.render_passes, st1.uber_draws, st1.slug_draws, st1.emoji_draws,
                static_cast<unsigned long long>(st1_f2.slug_bytes_uploaded),
                bmp_bytes.size(), png_bytes.size());

    std::filesystem::path img_test = "examples/data/tests/image_test.html";
    if (!std::filesystem::exists(img_test)) img_test = "dong/examples/data/tests/image_test.html";
    std::string img_html;
    if (readTextFile(img_test, img_html)) {
        DongView* v2 = dong_view_v2_create(800, 600);
        const std::string root_dir = img_test.parent_path().string();
        CHECK(dong_view_v2_set_resource_root(v2, sv(root_dir)) == DONG_RESULT_OK);
        CHECK(dong_render_ctx_v2_attach_view(ctx, v2) == DONG_RESULT_OK);
        CHECK(dong_view_v2_load_html(v2, sv(img_html)) == DONG_RESULT_OK);

        DongRenderTargetV2 rt2 = dong_render_ctx_v2_create_target(ctx, 800, 600);
        CHECK(rt2 != DONG_INVALID_RENDER_TARGET_V2);
        DongRenderFrameStatsV2 st2{};
        const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        CHECK(dong_render_ctx_v2_render_view(ctx, v2, rt2, white, DONG_TRUE, &st2) == DONG_RESULT_OK);
        CHECK(st2.image_draws >= 2);
        CHECK(dong_render_ctx_v2_save_png(ctx, rt2, img_png_path.c_str()) == DONG_RESULT_OK);
        std::printf("      View2 (image_test.html): uber=%u slug=%u image_draws=%u\n",
                    st2.uber_draws, st2.slug_draws, st2.image_draws);
        dong_render_ctx_v2_destroy_target(ctx, rt2);
        dong_render_ctx_v2_detach_view(ctx, v2);
        dong_view_v2_destroy(v2);
    }

    std::filesystem::path dui_test = "examples/data/dong-ui/demo.html";
    if (!std::filesystem::exists(dui_test)) dui_test = "dong/examples/data/dong-ui/demo.html";
    std::string dui_html;
    if (readTextFile(dui_test, dui_html)) {
        DongView* v3 = dong_view_v2_create(900, 720);
        const std::string root_dir = dui_test.parent_path().string();
        CHECK(dong_view_v2_set_resource_root(v3, sv(root_dir)) == DONG_RESULT_OK);
        CHECK(dong_render_ctx_v2_attach_view(ctx, v3) == DONG_RESULT_OK);
        CHECK(dong_view_v2_load_html(v3, sv(dui_html)) == DONG_RESULT_OK);

        DongRenderTargetV2 rt3 = dong_render_ctx_v2_create_target(ctx, 900, 720);
        CHECK(rt3 != DONG_INVALID_RENDER_TARGET_V2);
        DongRenderFrameStatsV2 st3{};
        CHECK(dong_render_ctx_v2_render_view(ctx, v3, rt3, nullptr, DONG_TRUE, &st3) == DONG_RESULT_OK);
        CHECK(st3.uber_draws >= 1 && st3.slug_draws >= 1);
        std::vector<uint8_t> dui_px(900u * 720u * 4u);
        uint32_t dw = 0, dh = 0;
        CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt3, dui_px.data(), dui_px.size(), &dw, &dh) ==
              DONG_RESULT_OK);
        CHECK(dui_px[0] == 0x0A && dui_px[1] == 0x0A && dui_px[2] == 0x1A && dui_px[3] == 0xFF);
        CHECK(dong_render_ctx_v2_save_png(ctx, rt3, dui_png_path.c_str()) == DONG_RESULT_OK);
        std::printf("      View3 (dong-ui/demo.html): uber=%u slug=%u bg=#%02x%02x%02x\n",
                    st3.uber_draws, st3.slug_draws, dui_px[0], dui_px[1], dui_px[2]);
        dong_render_ctx_v2_destroy_target(ctx, rt3);
        dong_render_ctx_v2_detach_view(ctx, v3);
        dong_view_v2_destroy(v3);
    }

    std::filesystem::path hud_test = "examples/data/hud.html";
    if (!std::filesystem::exists(hud_test)) hud_test = "dong/examples/data/hud.html";
    std::string hud_html;
    if (readTextFile(hud_test, hud_html)) {
        DongView* v4 = dong_view_v2_create(800, 600);
        CHECK(dong_render_ctx_v2_attach_view(ctx, v4) == DONG_RESULT_OK);
        CHECK(dong_view_v2_load_html(v4, sv(hud_html)) == DONG_RESULT_OK);
        DongRenderTargetV2 rt4 = dong_render_ctx_v2_create_target(ctx, 800, 600);
        CHECK(rt4 != DONG_INVALID_RENDER_TARGET_V2);
        const float transparent[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        DongRenderFrameStatsV2 st4{};
        CHECK(dong_render_ctx_v2_render_view(ctx, v4, rt4, transparent, DONG_TRUE, &st4) == DONG_RESULT_OK);
        CHECK(st4.slug_draws >= 1);
        std::vector<uint8_t> hud_px(800u * 600u * 4u);
        uint32_t hw = 0, hh = 0;
        CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt4, hud_px.data(), hud_px.size(), &hw, &hh) ==
              DONG_RESULT_OK);
        const size_t mid = (300u * 800u + 400u) * 4u;
        CHECK(hud_px[mid + 3] == 0);
        CHECK(dong_render_ctx_v2_save_png(ctx, rt4, hud_png_path.c_str()) == DONG_RESULT_OK);
        std::printf("      View4 (hud.html): uber=%u slug=%u center_alpha=%u\n",
                    st4.uber_draws, st4.slug_draws, hud_px[mid + 3]);
        dong_render_ctx_v2_destroy_target(ctx, rt4);
        dong_render_ctx_v2_detach_view(ctx, v4);
        dong_view_v2_destroy(v4);
    }

    dong_render_ctx_v2_destroy_target(ctx, rt1);
    dong_render_ctx_v2_detach_view(ctx, v1);
    dong_view_v2_destroy(v1);
    dong_render_ctx_v2_destroy(ctx);
    std::error_code rm_ec;
    std::filesystem::remove(bmp_path, rm_ec);
    std::filesystem::remove(png_path, rm_ec);
    std::filesystem::remove(img_png_path, rm_ec);
    std::filesystem::remove(dui_png_path, rm_ec);
    std::filesystem::remove(hud_png_path, rm_ec);
}

// ============================================================================
// 5. Wave 3 GPU HAL, VFS Sandbox, Non-Blacklisting, Standalone LRU,
//    object-position, Single-Submit, and External Texture Video Verification
// ============================================================================

struct MemoryVfsState {
    std::unordered_map<std::string, std::vector<uint8_t>> files;
    std::unordered_map<std::string, uint32_t> read_counts;
};

std::string normVfsKey(const char* path) {
    if (!path) return {};
    std::string s(path);
    for (char& c : s) {
        if (c == '\\') c = '/';
    }
    return s;
}

int memVfsExists(DongFileSystem* fs, const char* path) {
    if (!fs || !fs->user_data || !path) return 0;
    auto* st = static_cast<MemoryVfsState*>(fs->user_data);
    return st->files.count(normVfsKey(path)) > 0 ? 1 : 0;
}

DongFileSystemResult memVfsReadAll(DongFileSystem* fs, const char* path, DongFileData* out_data) {
    if (!fs || !fs->user_data || !path || !out_data) return DONG_FS_ERR_INVALID_ARG;
    auto* st = static_cast<MemoryVfsState*>(fs->user_data);
    const std::string key = normVfsKey(path);
    ++st->read_counts[key];
    auto it = st->files.find(key);
    if (it == st->files.end()) return DONG_FS_ERR_NOT_FOUND;
    const auto& src = it->second;
    void* copy = std::malloc(src.empty() ? 1u : src.size());
    if (!copy) return DONG_FS_ERR_IO;
    if (!src.empty()) std::memcpy(copy, src.data(), src.size());
    out_data->data = copy;
    out_data->size = src.size();
    return DONG_FS_OK;
}

void memVfsFreeData(DongFileSystem* /*fs*/, DongFileData* data) {
    if (data && data->data) {
        std::free(data->data);
        data->data = nullptr;
        data->size = 0;
    }
}

struct MockExtTexDecoder {
    uint64_t ext_handle = 0;
    uint32_t width = 64;
    uint32_t height = 64;
    uint64_t next_pts = 0;
};

DongVideoResult extVideoOpen(void* ctx, const char* /*uri*/, DongVideoDecoder** out_dec) {
    if (!ctx || !out_dec) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* proto = static_cast<MockExtTexDecoder*>(ctx);
    auto* inst = new MockExtTexDecoder(*proto);
    *out_dec = reinterpret_cast<DongVideoDecoder*>(inst);
    return DONG_VIDEO_OK;
}

void extVideoClose(DongVideoDecoder* dec) {
    delete reinterpret_cast<MockExtTexDecoder*>(dec);
}

DongVideoResult extVideoGetInfo(const DongVideoDecoder* dec, DongVideoStreamInfo* out_info) {
    if (!dec || !out_info) return DONG_VIDEO_ERR_INVALID_ARG;
    const auto* d = reinterpret_cast<const MockExtTexDecoder*>(dec);
    *out_info = {};
    out_info->width = d->width;
    out_info->height = d->height;
    out_info->fps_num = 60u;
    out_info->fps_den = 1u;
    out_info->duration_us = 10000000u;
    out_info->format = DONG_VIDEO_FORMAT_EXTERNAL_TEXTURE;
    out_info->color_space = DONG_VIDEO_COLOR_SPACE_SRGB;
    out_info->color_range = DONG_VIDEO_COLOR_RANGE_FULL;
    return DONG_VIDEO_OK;
}

DongVideoResult extVideoAcquireFrame(DongVideoDecoder* dec, uint64_t target_pts_us, DongVideoFrameDesc* out_frame) {
    if (!dec || !out_frame) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* d = reinterpret_cast<MockExtTexDecoder*>(dec);
    *out_frame = {};
    out_frame->width = d->width;
    out_frame->height = d->height;
    out_frame->format = DONG_VIDEO_FORMAT_EXTERNAL_TEXTURE;
    out_frame->color_space = DONG_VIDEO_COLOR_SPACE_SRGB;
    out_frame->color_range = DONG_VIDEO_COLOR_RANGE_FULL;
    out_frame->pts_us = target_pts_us;
    out_frame->duration_us = 16666u;
    out_frame->external_texture = d->ext_handle;
    d->next_pts += 16666u;
    return DONG_VIDEO_OK;
}

void extVideoReleaseFrame(DongVideoDecoder* /*dec*/, const DongVideoFrameDesc* /*frame*/) {}

void testWave3RenderContextFeatures() {
    std::printf("  [5] Testing Wave 3 GPU HAL, VFS sandbox, non-blacklisting, standalone LRU, object-position & EXTERNAL_TEXTURE...\n");

    // (a) dong_render_ctx_v2_create auto-selects Vulkan + exposes DongGpuOpsV2 & DongGpuSurfaceOpsV2
    DongRenderCtxConfigV2 acfg{};
    acfg.backend = DONG_GPU_BACKEND_AUTO;
    acfg.prefer_software_device = 1;
    acfg.enable_surface = 0;
    DongRenderContextV2* ctx = dong_render_ctx_v2_create(&acfg);
    CHECK_MSG(ctx != nullptr, "dong_render_ctx_v2_create(AUTO) failed");
    if (!ctx) return;

    CHECK(dong_render_ctx_v2_backend_kind(ctx) == DONG_GPU_BACKEND_VULKAN);
    CHECK(dong_render_ctx_v2_get_gpu_ops(ctx) != nullptr);
    CHECK(dong_render_ctx_v2_get_surface_ops(ctx) != nullptr);
    auto* vk = static_cast<dong::gpu_backend::v2::VulkanOpsV2*>(dong_render_ctx_v2_get_vulkan_ops(ctx));
    CHECK(vk != nullptr);

    // Also verify dong_render_ctx_v2_create_with_ops using a dedicated VulkanOpsV2 instance
    {
        dong::gpu_backend::v2::VulkanOpsV2 custom_vk;
        CHECK(custom_vk.init({true, 128u}));
        const DongGpuOpsV2 custom_ops = custom_vk.ops();
        const DongGpuSurfaceOpsV2 custom_sops = custom_vk.surfaceOps();
        DongRenderContextV2* custom_ctx = dong_render_ctx_v2_create_with_ops(
            &custom_ops, DONG_SHADER_TARGET_V2_SPIRV, &custom_sops, "CustomHalVk");
        CHECK(custom_ctx != nullptr);
        if (custom_ctx) {
            CHECK(dong_render_ctx_v2_backend_kind(custom_ctx) == DONG_GPU_BACKEND_CUSTOM);
            CHECK(std::strcmp(dong_render_ctx_v2_device_name(custom_ctx), "CustomHalVk") == 0);
            dong_render_ctx_v2_destroy(custom_ctx);
        }
        custom_vk.shutdown();
    }

    // Prepare custom in-memory VFS sandbox + a real disk BMP that is NOT in VFS (must be blocked!)
    const std::filesystem::path real_disk_bmp =
        std::filesystem::temp_directory_path() / "dong_v2_forbidden_disk_bypass.bmp";
    {
        const auto disk_bytes = makeBmp24(24, 24, 255, 0, 0);
        std::ofstream ofs(real_disk_bmp, std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(disk_bytes.data()),
                  static_cast<std::streamsize>(disk_bytes.size()));
    }

    MemoryVfsState vfs_state;
    vfs_state.files["vfs://art/green.bmp"] = makeBmp24(24, 24, 0, 220, 40);
    vfs_state.files["vfs://art/magenta.bmp"] = makeBmp24(20, 20, 240, 0, 240);
    vfs_state.files["vfs://art/poster_gold.bmp"] = makeBmp24(32, 32, 240, 200, 20);
    vfs_state.files["vfs://art/corrupt.bmp"] = {0x42, 0x4D, 0x00, 0x01, 0x02}; // corrupt header
    // Populate 5 distinct 30x30 tiles for transient atlas-full test
    vfs_state.files["vfs://tiles/t0.bmp"] = makeBmp24(30, 30, 200, 20, 20);
    vfs_state.files["vfs://tiles/t1.bmp"] = makeBmp24(30, 30, 20, 200, 20);
    vfs_state.files["vfs://tiles/t2.bmp"] = makeBmp24(30, 30, 20, 20, 200);
    vfs_state.files["vfs://tiles/t3.bmp"] = makeBmp24(30, 30, 200, 200, 20);
    vfs_state.files["vfs://tiles/t4.bmp"] = makeBmp24(30, 30, 20, 220, 220); // cyan-ish 5th tile
    // Populate 4 distinct 80x80 oversized standalone textures
    for (int i = 0; i < 4; ++i) {
        vfs_state.files["vfs://big/b" + std::to_string(i) + ".bmp"] =
            makeBmp24(80, 80, static_cast<uint8_t>(40 + i * 50), 100, 180);
    }
    // Load a real system TTF into VFS for @font-face VFS verification (fallback to dummy bytes if none)
    {
        dong::render::FontFaceRegistry tmp_reg;
        dong::render::FontResolverV2 tmp_res(tmp_reg);
        tmp_res.ensureSystemFontsScanned();
        const auto rf = tmp_res.resolve("sans-serif", 400, false);
        std::vector<uint8_t> ttf_bytes;
        if (rf.valid() && readBinFile(rf.path, ttf_bytes)) {
            vfs_state.files["fonts/vfs_sans.ttf"] = std::move(ttf_bytes);
        } else {
            vfs_state.files["fonts/vfs_sans.ttf"] = {0, 1, 0, 0};
        }
    }

    static const DongFileSystemVTable kMemVfsVTable = {
        &memVfsExists,
        &memVfsReadAll,
        &memVfsFreeData,
    };
    DongFileSystem mem_vfs{&kMemVfsVTable, &vfs_state};
    dong_platform_set_file_system(dong_platform_get(), &mem_vfs);

    // (b) & (c) Strict VFS sandbox + single vkQueueSubmit per render_view!
    {
        DongView* v = dong_view_v2_create(240, 120);
        CHECK(dong_render_ctx_v2_attach_view(ctx, v) == DONG_RESULT_OK);
        DongRenderTargetV2 rt = dong_render_ctx_v2_create_target(ctx, 240, 120);
        CHECK(rt != DONG_INVALID_RENDER_TARGET_V2);

        std::string disk_url = real_disk_bmp.generic_string();
        std::string html =
            "<html><head><style>"
            "@font-face { font-family: 'VfsOnlyFont'; src: url('fonts/vfs_sans.ttf'); }"
            "* { margin: 0; padding: 0; }"
            "body { width: 240px; height: 120px; background: #101018; font-family: 'VfsOnlyFont'; }"
            "#ok_img { position: absolute; left: 10px; top: 10px; width: 40px; height: 40px; }"
            "#blocked_img { position: absolute; left: 70px; top: 10px; width: 40px; height: 40px; }"
            "#lbl { position: absolute; left: 10px; top: 64px; color: #ffffff; font-size: 20px; }"
            "</style></head><body>"
            "<img id='ok_img' src='vfs://art/green.bmp'/>"
            "<img id='blocked_img' src='" + disk_url + "'/>"
            "<div id='lbl'>VFS Sandbox</div>"
            "</body></html>";

        CHECK(dong_view_v2_load_html(v, sv(html)) == DONG_RESULT_OK);
        const uint64_t sub_before = vk->queueSubmitCount();
        DongRenderFrameStatsV2 st{};
        const float bg[4] = {0.06f, 0.06f, 0.09f, 1.0f};
        CHECK(dong_render_ctx_v2_render_view(ctx, v, rt, bg, DONG_TRUE, &st) == DONG_RESULT_OK);
        const uint64_t sub_after = vk->queueSubmitCount();

        // Single vkQueueSubmit per frame even when uploading newly decoded image + Slug glyphs!
        CHECK_MSG(sub_after - sub_before == 1u, "Expected exactly 1 vkQueueSubmit per renderView");
        // Only vfs://art/green.bmp drew; real_disk_bmp was strictly blocked by VFS!
        CHECK(st.image_draws == 1u);
        CHECK(vfs_state.read_counts["vfs://art/green.bmp"] >= 1u);
        CHECK(vfs_state.read_counts["fonts/vfs_sans.ttf"] >= 1u);

        std::vector<uint8_t> px(240u * 120u * 4u);
        uint32_t rw = 0, rh = 0;
        CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px.data(), px.size(), &rw, &rh) == DONG_RESULT_OK);
        const size_t ok_off = (30u * 240u + 30u) * 4u;
        const size_t blk_off = (30u * 240u + 90u) * 4u;
        CHECK(px[ok_off + 1] > 190 && px[ok_off + 0] < 30);   // green VFS image rendered!
        CHECK(px[blk_off + 0] < 40 && px[blk_off + 1] < 40);  // disk red BMP blocked -> background!

        dong_render_ctx_v2_destroy_target(ctx, rt);
        dong_render_ctx_v2_detach_view(ctx, v);
        dong_view_v2_destroy(v);
    }

    // (d) missing_image_cache_ non-blacklisting under transient 64x64 atlas pressure!
    {
        dong::render::ImageAtlasConfig small_cfg{};
        small_cfg.width = 64;
        small_cfg.height = 64;
        small_cfg.padding = 1;
        small_cfg.oversize_threshold = 48; // 30x30 fits 4 tiles (2x2 of 32x32), 5th tile fails transiently!
        ctx->impl.reconfigureImageAtlas(small_cfg);

        DongView* v = dong_view_v2_create(220, 60);
        CHECK(dong_render_ctx_v2_attach_view(ctx, v) == DONG_RESULT_OK);
        DongRenderTargetV2 rt = dong_render_ctx_v2_create_target(ctx, 220, 60);

        const char* html_5tiles =
            "<html><body style='margin:0;display:flex;gap:4px;background:#000;'>"
            "<img src='vfs://tiles/t0.bmp' style='width:30px;height:30px'/>"
            "<img src='vfs://tiles/t1.bmp' style='width:30px;height:30px'/>"
            "<img src='vfs://tiles/t2.bmp' style='width:30px;height:30px'/>"
            "<img src='vfs://tiles/t3.bmp' style='width:30px;height:30px'/>"
            "<img src='vfs://tiles/t4.bmp' style='width:30px;height:30px'/>"
            "</body></html>";
        CHECK(dong_view_v2_load_html(v, sv(html_5tiles)) == DONG_RESULT_OK);
        DongRenderFrameStatsV2 st_f1{};
        CHECK(dong_render_ctx_v2_render_view(ctx, v, rt, nullptr, DONG_TRUE, &st_f1) == DONG_RESULT_OK);
        CHECK(st_f1.image_draws == 4u);
        // Transient atlas-full failure MUST NOT blacklist t4.bmp in missing_image_cache_!
        CHECK_MSG(ctx->impl.missingImageCacheCount() == 0u,
                  "Transient atlas-full miss must NOT blacklist valid image");

        // Frame 2: render t4.bmp + corrupt.bmp -> t4.bmp succeeds via unpinned eviction/reset, corrupt.bmp IS cached!
        const char* html_retry =
            "<html><body style='margin:0;background:#000;'>"
            "<img src='vfs://tiles/t4.bmp' style='position:absolute;left:10px;top:10px;width:30px;height:30px'/>"
            "<img src='vfs://art/corrupt.bmp' style='position:absolute;left:60px;top:10px;width:30px;height:30px'/>"
            "</body></html>";
        CHECK(dong_view_v2_load_html(v, sv(html_retry)) == DONG_RESULT_OK);
        DongRenderFrameStatsV2 st_f2{};
        CHECK(dong_render_ctx_v2_render_view(ctx, v, rt, nullptr, DONG_TRUE, &st_f2) == DONG_RESULT_OK);
        CHECK(st_f2.image_draws == 1u);
        CHECK(ctx->impl.missingImageCacheCount() == 1u); // corrupt.bmp blacklisted, t4.bmp rendered!

        std::vector<uint8_t> px(220u * 60u * 4u);
        uint32_t rw = 0, rh = 0;
        CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px.data(), px.size(), &rw, &rh) == DONG_RESULT_OK);
        const size_t t4_off = (25u * 220u + 25u) * 4u;
        CHECK(px[t4_off + 1] > 190 && px[t4_off + 2] > 190 && px[t4_off + 0] < 40);

        // (e) Bounded standalone_by_img_ LRU eviction (80x80 > oversize_threshold=48 -> standalone GPU textures!)
        ctx->impl.setStandaloneTextureLimits(2u, 1024u * 1024u);
        for (int i = 0; i < 4; ++i) {
            std::string h_big =
                "<html><body style='margin:0'><img src='vfs://big/b" + std::to_string(i) +
                ".bmp' style='width:50px;height:50px'/></body></html>";
            CHECK(dong_view_v2_load_html(v, sv(h_big)) == DONG_RESULT_OK);
            DongRenderFrameStatsV2 st_b{};
            CHECK(dong_render_ctx_v2_render_view(ctx, v, rt, nullptr, DONG_TRUE, &st_b) == DONG_RESULT_OK);
            CHECK(st_b.image_draws == 1u);
            CHECK(ctx->impl.standaloneTextureCount() <= 2u);
        }

        // Restore full 2048x2048 atlas for subsequent tests
        ctx->impl.reconfigureImageAtlas({2048, 2048, 1, 512});
        ctx->impl.setStandaloneTextureLimits(64u, 128u * 1024u * 1024u);
        dong_render_ctx_v2_destroy_target(ctx, rt);
        dong_render_ctx_v2_detach_view(ctx, v);
        dong_view_v2_destroy(v);
    }

    // (f) object-position: 100% 50% + object-fit: contain AND (g) DONG_VIDEO_FORMAT_EXTERNAL_TEXTURE!
    {
        // Create a 64x64 offscreen target on ctx and clear it to pure cyan (#00FFFF) to act as our external GPU texture!
        DongRenderTargetV2 ext_cyan_rt = dong_render_ctx_v2_create_target(ctx, 64, 64);
        CHECK(ext_cyan_rt != DONG_INVALID_RENDER_TARGET_V2);
        {
            DongView* clear_v = dong_view_v2_create(64, 64);
            CHECK(dong_render_ctx_v2_attach_view(ctx, clear_v) == DONG_RESULT_OK);
            CHECK(dong_view_v2_load_html(clear_v, sv("<html><body style='margin:0;width:64px;height:64px;background:#00ffff;'></body></html>")) == DONG_RESULT_OK);
            CHECK(dong_render_ctx_v2_render_view(ctx, clear_v, ext_cyan_rt, nullptr, DONG_TRUE, nullptr) == DONG_RESULT_OK);
            dong_render_ctx_v2_detach_view(ctx, clear_v);
            dong_view_v2_destroy(clear_v);
        }

        static const DongVideoDecoderVTable kExtVTable = {
            DONG_VIDEO_PROVIDER_API_VERSION,
            sizeof(DongVideoDecoderVTable),
            (1u << DONG_VIDEO_FORMAT_EXTERNAL_TEXTURE),
            DONG_VIDEO_CAP_HARDWARE | DONG_VIDEO_CAP_EXTERNAL_TEXTURE,
            "mock_ext_tex_vk",
            &extVideoOpen,
            nullptr,
            &extVideoClose,
            &extVideoGetInfo,
            &extVideoAcquireFrame,
            &extVideoReleaseFrame,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            {nullptr, nullptr, nullptr, nullptr},
        };

        DongView* v = dong_view_v2_create(240, 140);
        CHECK(dong_render_ctx_v2_attach_view(ctx, v) == DONG_RESULT_OK);
        DongRenderTargetV2 rt = dong_render_ctx_v2_create_target(ctx, 240, 140);

        MockExtTexDecoder proto_ok{ext_cyan_rt, 64, 64, 0};
        DongVideoProvider prov_ok{&kExtVTable, &proto_ok};
        CHECK(dong_view_v2_set_video_provider(v, &prov_ok) == DONG_RESULT_OK);

        const char* media_html =
            "<html><body style='margin:0;width:240px;height:140px;background:#101018;'>"
            "<img id='obj_img' src='vfs://art/magenta.bmp' "
            "     style='position:absolute;left:10px;top:10px;width:100px;height:40px;object-fit:contain;object-position:100% 50%;'/>"
            "<video id='vid' src='ext://live_stream' autoplay muted "
            "       poster='vfs://art/poster_gold.bmp' "
            "       style='position:absolute;left:10px;top:64px;width:64px;height:64px;object-fit:fill;'></video>"
            "</body></html>";
        CHECK(dong_view_v2_load_html(v, sv(media_html)) == DONG_RESULT_OK);
        (void)dong_view_v2_tick(v, 0.016);

        const uint64_t sub0 = vk->queueSubmitCount();
        DongRenderFrameStatsV2 st{};
        CHECK(dong_render_ctx_v2_render_view(ctx, v, rt, nullptr, DONG_TRUE, &st) == DONG_RESULT_OK);
        CHECK(vk->queueSubmitCount() - sub0 == 1u);

        std::vector<uint8_t> px(240u * 140u * 4u);
        uint32_t rw = 0, rh = 0;
        CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px.data(), px.size(), &rw, &rh) == DONG_RESULT_OK);

        // Verify object-position: 100% 50% on 100x40 box with 20x20 square magenta image:
        // Scaled size = 40x40 placed at right [70..110, 10..50]! Left (30, 30) is dark bg, right (90, 30) is magenta!
        const size_t left_off = (30u * 240u + 30u) * 4u;
        const size_t right_off = (30u * 240u + 90u) * 4u;
        CHECK(px[left_off + 0] < 40 && px[left_off + 2] < 40);
        CHECK(px[right_off + 0] > 200 && px[right_off + 2] > 200 && px[right_off + 1] < 30);

        // Verify EXTERNAL_TEXTURE <video> rendered pure cyan at (42, 96)!
        const size_t vid_off = (96u * 240u + 42u) * 4u;
        CHECK(px[vid_off + 0] < 30 && px[vid_off + 1] > 220 && px[vid_off + 2] > 220);

        // Now test unsupported/unrecognized external handle (0xDEADu) -> clean fallback to gold poster!
        MockExtTexDecoder proto_bad{0xDEADu, 64, 64, 0};
        DongVideoProvider prov_bad{&kExtVTable, &proto_bad};
        CHECK(dong_view_v2_set_video_provider(v, &prov_bad) == DONG_RESULT_OK);
        CHECK(dong_view_v2_load_html(v, sv(media_html)) == DONG_RESULT_OK);
        (void)dong_view_v2_tick(v, 0.016);
        CHECK(dong_render_ctx_v2_render_view(ctx, v, rt, nullptr, DONG_TRUE, &st) == DONG_RESULT_OK);
        CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px.data(), px.size(), &rw, &rh) == DONG_RESULT_OK);
        CHECK(px[vid_off + 0] > 200 && px[vid_off + 1] > 160 && px[vid_off + 2] < 60); // poster_gold!

        dong_render_ctx_v2_destroy_target(ctx, rt);
        dong_render_ctx_v2_destroy_target(ctx, ext_cyan_rt);
        dong_render_ctx_v2_detach_view(ctx, v);
        dong_view_v2_destroy(v);
    }

    dong_platform_reset();
    std::error_code rm_ec;
    std::filesystem::remove(real_disk_bmp, rm_ec);
    dong_render_ctx_v2_destroy(ctx);
}

} // namespace

int main() {
    std::printf("Running test_render_context_v2...\n");
    testRichCssV2();
    testAtlasDirtyTokenAndFramePinning();
    testViewInteractionAndHitTest();
    testVulkanRenderContextMultiView();
    testWave3RenderContextFeatures();

    if (g_failures == 0) {
        std::printf("PASS: test_render_context_v2 (%d checks, 0 failures)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_render_context_v2 (%d/%d failures)\n", g_failures, g_checks);
    return 1;
}
