#include "../include/dong_drawlist_v2.h"
#include "../include/dong_platform.h"
#include "../include/dong_tsfg_abi.h"
#include "../include/dong_view_v2.h"
#include "../src/core/dong_runtime_v2.hpp"
#include "../src/render/host_drawlist_v2.hpp"
#include "../src/render/shared_paint_frontend_v2.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace dong::render::v2;

int g_checks = 0;
int g_failures = 0;

void check(bool cond, const char* expr, int line, const std::string& detail = {}) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::fprintf(stderr, "FAIL line %d: %s", line, expr);
        if (!detail.empty()) std::fprintf(stderr, " | %s", detail.c_str());
        std::fprintf(stderr, "\n");
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)
#define CHECK_NEAR(a, b, eps)                                                               \
    do {                                                                                    \
        float _a = (a);                                                                     \
        float _b = (b);                                                                     \
        check(std::fabs(_a - _b) <= (eps), #a " ~= " #b, __LINE__,                          \
              "actual=" + std::to_string(_a) + " expected=" + std::to_string(_b));          \
    } while (0)

std::vector<uint8_t> makeSolidBmp24(uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b) {
    const uint32_t row_stride = ((w * 3u + 3u) / 4u) * 4u;
    const uint32_t pixel_bytes = row_stride * h;
    const uint32_t file_size = 54u + pixel_bytes;
    std::vector<uint8_t> out(file_size, 0u);
    auto writeU16 = [&](size_t off, uint16_t v) {
        out[off + 0] = static_cast<uint8_t>(v & 0xFFu);
        out[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
    };
    auto writeU32 = [&](size_t off, uint32_t v) {
        out[off + 0] = static_cast<uint8_t>(v & 0xFFu);
        out[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
        out[off + 2] = static_cast<uint8_t>((v >> 16u) & 0xFFu);
        out[off + 3] = static_cast<uint8_t>((v >> 24u) & 0xFFu);
    };
    out[0] = 'B';
    out[1] = 'M';
    writeU32(2, file_size);
    writeU32(10, 54u);
    writeU32(14, 40u);
    writeU32(18, w);
    writeU32(22, h);
    writeU16(26, 1u);
    writeU16(28, 24u);
    writeU32(34, pixel_bytes);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const size_t p = 54u + y * row_stride + x * 3u;
            out[p + 0] = b;
            out[p + 1] = g;
            out[p + 2] = r;
        }
    }
    return out;
}

struct MemFs {
    std::unordered_map<std::string, std::vector<uint8_t>> files;
    DongFileSystem fs{};
    DongFileSystemVTable vt{};

    MemFs() {
        vt.read_all = &MemFs::readAll;
        vt.free_data = &MemFs::freeData;
        vt.exists = &MemFs::exists;
        fs.vtable = &vt;
        fs.user_data = this;
    }

    static DongFileSystemResult readAll(DongFileSystem* self_fs, const char* path, DongFileData* out_data) {
        auto* self = static_cast<MemFs*>(self_fs->user_data);
        if (!self || !path || !out_data) return DONG_FS_ERR_INVALID_ARG;
        auto it = self->files.find(path);
        if (it == self->files.end()) return DONG_FS_ERR_NOT_FOUND;
        void* buf = std::malloc(it->second.size());
        if (!buf) return DONG_FS_ERR_IO;
        std::memcpy(buf, it->second.data(), it->second.size());
        out_data->data = static_cast<uint8_t*>(buf);
        out_data->size = it->second.size();
        return DONG_FS_OK;
    }

    static void freeData(DongFileSystem*, DongFileData* data) {
        if (!data) return;
        std::free(data->data);
        data->data = nullptr;
        data->size = 0u;
    }

    static int exists(DongFileSystem* self_fs, const char* path) {
        auto* self = static_cast<MemFs*>(self_fs->user_data);
        return (self && path && self->files.count(path) > 0u) ? 1 : 0;
    }
};

struct RecordingTextProvider {
    std::vector<std::string> measured_texts;
    DongHostTextProviderV2 provider{};

    RecordingTextProvider() {
        provider.user_data = this;
        provider.can_handle_codepoint = &RecordingTextProvider::canHandle;
        provider.measure_text = &RecordingTextProvider::measure;
    }

    static int canHandle(void*, uint32_t cp, const char*, size_t) {
        return cp >= 0x1F000u || cp == 0x200Du || cp == 0xFE0Fu || cp >= 0x4E00u ? 1 : 0;
    }

    static int measure(void* ud, const char* text, size_t len, const char*, size_t,
                       int32_t, int32_t, float size_px, float out_metrics[4]) {
        auto* self = static_cast<RecordingTextProvider*>(ud);
        self->measured_texts.emplace_back(text, len);
        out_metrics[0] = size_px;
        out_metrics[1] = size_px * 0.8f;
        out_metrics[2] = size_px * 0.2f;
        out_metrics[3] = size_px * 1.2f;
        return 1;
    }
};

struct ScopedViewAndCtx {
    DongHostContextV2* ctx = nullptr;
    DongView* view = nullptr;

    ScopedViewAndCtx(uint32_t w = 800u, uint32_t h = 600u)
        : ctx(dong_host_ctx_v2_create()), view(dong_view_v2_create(w, h)) {
        if (ctx && view) {
            (void)dong_host_ctx_v2_attach_view(ctx, view);
        }
    }
    ~ScopedViewAndCtx() {
        if (ctx && view) (void)dong_host_ctx_v2_detach_view(ctx, view);
        if (view) dong_view_v2_destroy(view);
        if (ctx) dong_host_ctx_v2_destroy(ctx);
    }

    bool loadAndBuild(std::string_view html, DongDrawListV2& out_list) {
        if (dong_view_v2_load_html(view, DongStringView{html.data(), html.size()}) != DONG_RESULT_OK) {
            return false;
        }
        return dong_host_ctx_v2_build_drawlist(ctx, view, &out_list) == DONG_RESULT_OK;
    }

    bool rebuild(DongDrawListV2& out_list) {
        return dong_host_ctx_v2_build_drawlist(ctx, view, &out_list) == DONG_RESULT_OK;
    }
};

void testAbiV3LayoutInfo() {
    CHECK(DONG_DRAWLIST_V2_ABI_VERSION == 3u);
    CHECK(sizeof(DongDrawCmdV2) == 288u);
    uint32_t info[64]{};
    const uint32_t n = dong_drawlist_v2_layout_info(info, 64u);
    CHECK(n >= 42u);
    CHECK(info[0] == 3u);
    CHECK(info[2] == 288u);
    CHECK(info[36] == 168u);
    CHECK(info[37] == 184u);
    CHECK(info[38] == 200u);
    CHECK(info[39] == 204u);
    CHECK(info[40] == 208u);
    CHECK(info[41] == 272u);
}

void testTextAlignEndMapping() {
    CHECK(shared_paint::mapTextAlign(DONG_TEXT_ALIGN_END) == dong::render::TextAlignMode::End);
    CHECK(shared_paint::mapTextAlign(DONG_TEXT_ALIGN_START) == dong::render::TextAlignMode::Start);
    CHECK(shared_paint::mapTextAlign(DONG_TEXT_ALIGN_CENTER) == dong::render::TextAlignMode::Center);
    CHECK(shared_paint::mapTextAlign(DONG_TEXT_ALIGN_RIGHT) == dong::render::TextAlignMode::Right);
    CHECK(shared_paint::mapTextAlign(DONG_TEXT_ALIGN_JUSTIFY) == dong::render::TextAlignMode::Justify);
    CHECK(shared_paint::mapTextAlign(DONG_TEXT_ALIGN_LEFT) == dong::render::TextAlignMode::Left);
}

void testPasswordMasking() {
    ScopedViewAndCtx sc;
    DongDrawListV2 dl{};
    const char* html = R"(
        <body style="margin:0">
            <input id="pw" type="password" value="secret" style="width:200px;height:32px;font-size:16px">
            <input id="plain" type="text" value="secret" style="width:200px;height:32px;font-size:16px">
        </body>
    )";
    CHECK(sc.loadAndBuild(html, dl));

    std::vector<const DongDrawCmdV2*> text_cmds;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        if (dl.commands[i].type == DONG_DRAW_V2_TEXT && dl.commands[i].glyph_count == 6u) {
            text_cmds.push_back(&dl.commands[i]);
        }
    }
    CHECK(text_cmds.size() >= 2u);
    if (text_cmds.size() >= 2u) {
        const DongDrawGlyphV2* pw_g = dl.glyphs + text_cmds[0]->glyph_offset;
        const DongDrawGlyphV2* plain_g = dl.glyphs + text_cmds[1]->glyph_offset;
        bool all_same_bullet = true;
        for (uint32_t i = 1; i < 6u; ++i) {
            if (pw_g[i].glyph_id != pw_g[0].glyph_id) all_same_bullet = false;
        }
        bool plain_varies = false;
        for (uint32_t i = 1; i < 6u; ++i) {
            if (plain_g[i].glyph_id != plain_g[0].glyph_id) plain_varies = true;
        }
        CHECK(all_same_bullet);
        CHECK(plain_varies);
    }
}

void testMidTextCaretAndSelection() {
    ScopedViewAndCtx sc;
    DongDrawListV2 dl{};
    const char* html = R"(
        <body style="margin:0">
            <input id="inp" type="text" value="HelloWorld" style="display:block;width:240px;height:32px;font-size:16px;padding:4px 8px">
            <textarea id="ta" style="display:block;width:240px;height:80px;font-size:16px;padding:4px 8px">Line1
Line2</textarea>
        </body>
    )";
    CHECK(sc.loadAndBuild(html, dl));

    DongNodeHandle inp = sc.view->impl.querySelector(sc.view->impl.rootHandle(), "#inp");
    CHECK(inp.generation != 0u);
    CHECK(dong_view_v2_set_focus(sc.view, inp) == DONG_RESULT_OK);
    for (int i = 0; i < 5; ++i) {
        (void)dong_view_v2_send_key(sc.view, DONG_KEY_LEFT, 1);
        (void)dong_view_v2_send_key(sc.view, DONG_KEY_LEFT, 0);
    }
    (void)dong_view_v2_send_key(sc.view, DONG_KEY_LEFT_SHIFT, 1);
    for (int i = 0; i < 2; ++i) {
        (void)dong_view_v2_send_key(sc.view, DONG_KEY_LEFT, 1);
        (void)dong_view_v2_send_key(sc.view, DONG_KEY_LEFT, 0);
    }
    (void)dong_view_v2_send_key(sc.view, DONG_KEY_LEFT_SHIFT, 0);
    CHECK(sc.rebuild(dl));

    DongDrawRectV2 text_rect{};
    bool found_text = false;
    bool found_sel_rect = false;
    bool found_mid_caret = false;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        const auto& c = dl.commands[i];
        if (c.type == DONG_DRAW_V2_TEXT && c.glyph_count == 10u) {
            text_rect = c.rect;
            found_text = true;
        }
    }
    CHECK(found_text);
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        const auto& c = dl.commands[i];
        if ((c.type == DONG_DRAW_V2_RECT || c.type == DONG_DRAW_V2_ROUNDED_RECT) &&
            c.rect.y < 36.0f) {
            if (c.rect.width <= 3.0f && c.rect.height >= 12.0f &&
                c.rect.x > text_rect.x + 2.0f && c.rect.x < text_rect.x + text_rect.width - 2.0f) {
                found_mid_caret = true;
            }
            if (c.rect.width >= 6.0f && c.rect.width < 180.0f && c.rect.height >= 12.0f &&
                c.rect.x > text_rect.x + 1.0f && c.color.a > 0.1f && c.color.b > 0.3f) {
                found_sel_rect = true;
            }
        }
    }
    CHECK(found_sel_rect);
    CHECK(found_mid_caret);

    DongNodeHandle ta = sc.view->impl.querySelector(sc.view->impl.rootHandle(), "#ta");
    CHECK(ta.generation != 0u);
    CHECK(dong_view_v2_set_focus(sc.view, ta) == DONG_RESULT_OK);
    CHECK(sc.rebuild(dl));
    bool found_ta_caret = false;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        const auto& c = dl.commands[i];
        if ((c.type == DONG_DRAW_V2_RECT || c.type == DONG_DRAW_V2_ROUNDED_RECT) &&
            c.rect.y >= 32.0f && c.rect.width <= 3.0f && c.rect.height >= 12.0f) {
            found_ta_caret = true;
        }
    }
    CHECK(found_ta_caret);
}

void testSelectPopupOptgroupScrollbar() {
    ScopedViewAndCtx sc(800u, 600u);
    DongDrawListV2 dl{};
    const char* html = R"(
        <body style="margin:0">
            <select id="sel" style="width:180px;height:30px;font-size:14px">
                <optgroup label="Fruits">
                    <option value="a">Apple</option>
                    <option value="b">Banana</option>
                    <option value="c">Cherry</option>
                    <option value="d">Date</option>
                    <option value="e">Elderberry</option>
                </optgroup>
                <optgroup label="Veggies">
                    <option value="f">Fennel</option>
                    <option value="g">Garlic</option>
                    <option value="h">Horseradish</option>
                    <option value="i">Kale</option>
                    <option value="j">Leek</option>
                </optgroup>
            </select>
        </body>
    )";
    CHECK(sc.loadAndBuild(html, dl));
    const uint32_t closed_cmds = dl.command_count;
    // Closed select emits active option text and vector chevron rects.
    uint32_t closed_text_cmds = 0u;
    uint32_t closed_chevron_rects = 0u;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        if (dl.commands[i].type == DONG_DRAW_V2_TEXT) ++closed_text_cmds;
        if (dl.commands[i].type == DONG_DRAW_V2_RECT &&
            dl.commands[i].rect.x >= 150.0f && dl.commands[i].rect.height <= 2.0f &&
            dl.commands[i].rect.width <= 10.0f) {
            ++closed_chevron_rects;
        }
    }
    CHECK(closed_text_cmds >= 1u);
    CHECK(closed_chevron_rects >= 3u);

    // Click inside <select> to open popup.
    (void)dong_view_v2_send_mouse_button(sc.view, 0, 1, 50, 15);
    (void)dong_view_v2_send_mouse_button(sc.view, 0, 0, 50, 15);
    CHECK(sc.rebuild(dl));
    CHECK(dl.command_count > closed_cmds + 8u);

    uint32_t popup_text_cmds = 0u;
    bool found_scrollbar_thumb = false;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        const auto& c = dl.commands[i];
        if (c.type == DONG_DRAW_V2_TEXT && c.rect.y >= 30.0f) {
            ++popup_text_cmds;
        }
        if ((c.type == DONG_DRAW_V2_RECT || c.type == DONG_DRAW_V2_ROUNDED_RECT) &&
            c.rect.x >= 160.0f && c.rect.y >= 30.0f &&
            c.rect.width >= 3.0f && c.rect.width <= 6.0f && c.rect.height >= 16.0f) {
            found_scrollbar_thumb = true;
        }
    }
    CHECK(popup_text_cmds >= 10u);
    CHECK(found_scrollbar_thumb);
}

void testOrderedListAndDetailsMarkers() {
    ScopedViewAndCtx sc;
    DongDrawListV2 dl{};
    const char* html = R"(
        <style>
            li::marker { color: #ff0000; }
        </style>
        <body style="margin:0;font-size:16px">
            <ol start="3" reversed style="margin:0;padding-left:32px">
                <li style="list-style-type:decimal">First</li>
                <li style="list-style-type:decimal">Second</li>
            </ol>
            <ol style="margin:0;padding-left:32px">
                <li style="list-style-type:lower-alpha">Alpha</li>
            </ol>
            <ol style="margin:0;padding-left:32px">
                <li style="list-style-type:lower-roman">Roman</li>
            </ol>
            <details><summary>Closed</summary></details>
            <details open><summary>Open</summary></details>
        </body>
    )";
    CHECK(sc.loadAndBuild(html, dl));

    uint32_t red_marker_texts = 0u;
    uint32_t disclosure_rects = 0u;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        const auto& c = dl.commands[i];
        if (c.type == DONG_DRAW_V2_TEXT) {
            if (c.color.r > 0.9f && c.color.g < 0.1f && c.color.b < 0.1f) {
                ++red_marker_texts;
            }
        }
        if (c.type == DONG_DRAW_V2_RECT &&
            c.rect.width >= 0.9f && c.rect.width <= 9.5f &&
            c.rect.height >= 0.9f && c.rect.height <= 9.5f) {
            ++disclosure_rects;
        }
    }
    // 4 <li> markers ("3.", "2.", "a.", "i.") should carry ::marker red color.
    CHECK(red_marker_texts >= 4u);
    // 2 <summary> disclosure triangles (closed & open) emit 4 vector rects each.
    CHECK(disclosure_rects >= 8u);

    CHECK(shared_paint::formatListMarkerText(DONG_LIST_STYLE_DECIMAL, 3) == "3.");
    CHECK(shared_paint::formatListMarkerText(DONG_LIST_STYLE_LOWER_ALPHA, 1) == "a.");
    CHECK(shared_paint::formatListMarkerText(DONG_LIST_STYLE_UPPER_ALPHA, 27) == "AA.");
    CHECK(shared_paint::formatListMarkerText(DONG_LIST_STYLE_LOWER_ROMAN, 4) == "iv.");
    CHECK(shared_paint::formatListMarkerText(DONG_LIST_STYLE_UPPER_ROMAN, 9) == "IX.");
}

void testPlaceholderAndSelectionColors() {
    ScopedViewAndCtx sc;
    DongDrawListV2 dl{};
    const char* html = R"(
        <style>
            input::placeholder { color: #ff0000; }
            input::selection { background-color: #00ff00; }
        </style>
        <body style="margin:0">
            <input id="p" placeholder="Name" style="width:160px;height:30px;font-size:14px">
            <input id="s" value="Selected" style="width:160px;height:30px;font-size:14px">
        </body>
    )";
    CHECK(sc.loadAndBuild(html, dl));

    bool found_red_placeholder = false;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        const auto& c = dl.commands[i];
        if (c.type == DONG_DRAW_V2_TEXT && c.glyph_count == 4u &&
            c.color.r > 0.9f && c.color.g < 0.1f && c.color.b < 0.1f) {
            found_red_placeholder = true;
        }
    }
    CHECK(found_red_placeholder);

    DongNodeHandle sel_inp = sc.view->impl.querySelector(sc.view->impl.rootHandle(), "#s");
    CHECK(dong_view_v2_set_focus(sc.view, sel_inp) == DONG_RESULT_OK);
    (void)dong_view_v2_send_key(sc.view, DONG_KEY_LEFT_SHIFT, 1);
    (void)dong_view_v2_send_key(sc.view, DONG_KEY_LEFT, 1);
    (void)dong_view_v2_send_key(sc.view, DONG_KEY_LEFT, 0);
    (void)dong_view_v2_send_key(sc.view, DONG_KEY_LEFT, 1);
    (void)dong_view_v2_send_key(sc.view, DONG_KEY_LEFT, 0);
    (void)dong_view_v2_send_key(sc.view, DONG_KEY_LEFT_SHIFT, 0);
    CHECK(sc.rebuild(dl));

    bool found_green_selection = false;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        const auto& c = dl.commands[i];
        if ((c.type == DONG_DRAW_V2_RECT || c.type == DONG_DRAW_V2_ROUNDED_RECT) &&
            c.color.g > 0.9f && c.color.r < 0.1f && c.color.b < 0.1f && c.rect.width >= 4.0f) {
            found_green_selection = true;
        }
    }
    CHECK(found_green_selection);
}

void testTextShadowAndBackgroundClipText() {
    ScopedViewAndCtx sc;
    DongDrawListV2 dl{};
    const char* html = R"HTML(
        <body style="margin:0;font-size:20px">
            <div style="color:#ffffff;text-shadow:2px 3px 4px rgba(255,0,0,0.8)">Glow</div>
            <div style="color:transparent;background-image:linear-gradient(90deg,#ff0000,#0000ff);background-clip:text">Grad</div>
        </body>
    )HTML";
    CHECK(sc.loadAndBuild(html, dl));

    uint32_t red_shadow_texts = 0u;
    bool found_synthesized_purple = false;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        const auto& c = dl.commands[i];
        if (c.type != DONG_DRAW_V2_TEXT) continue;
        if (c.color.r > 0.8f && c.color.g < 0.1f && c.color.b < 0.1f) {
            ++red_shadow_texts;
        }
        if (c.color.a > 0.9f && c.color.r > 0.25f && c.color.b > 0.25f && c.color.g < 0.15f) {
            found_synthesized_purple = true;
        }
    }
    CHECK(red_shadow_texts >= 2u);
    CHECK(found_synthesized_purple);
}

void testBorderDashedDottedEllipticalAndNineSlice() {
    MemFs memfs;
    memfs.files["mem://frame.bmp"] = makeSolidBmp24(16u, 16u, 200u, 100u, 50u);
    DongPlatform* plat = dong_platform_get();
    DongFileSystem* prev_fs = dong_platform_get_file_system(plat);
    dong_platform_set_file_system(plat, &memfs.fs);

    ScopedViewAndCtx sc;
    DongDrawListV2 dl{};
    const char* html = R"(
        <body style="margin:0">
            <div style="width:100px;height:40px;border:2px dashed #ff0000"></div>
            <div style="width:100px;height:40px;border:2px dotted #00ff00"></div>
            <div style="width:120px;height:60px;background:#336699;border-radius:50%"></div>
            <div id="ns" style="width:100px;height:80px;border-width:8px;border-style:solid"></div>
        </body>
    )";
    CHECK(dong_view_v2_load_html(sc.view, DongStringView{html, std::strlen(html)}) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(sc.view) == DONG_RESULT_OK);
    // Populate StyleRareData border-image fields directly (CSS parser gap tracked outside w2-shared-paint).
    DongNodeHandle ns_node = sc.view->impl.querySelector(sc.view->impl.rootHandle(), "#ns");
    CHECK(ns_node.generation != 0u);
    if (dong::dom::ComputedStyleCore* st = sc.view->impl.ensureStyleFor(ns_node)) {
        auto& rare = st->rareMut();
        rare.border_image_source = sc.view->impl.atoms().intern("mem://frame.bmp");
        for (int i = 0; i < 4; ++i) {
            rare.border_image_slice[i] = 4.0f;
            rare.border_image_slice_pct[i] = 0u;
            rare.border_image_width[i] = 8.0f;
            rare.border_image_width_unit[i] = 1u;
        }
    }
    CHECK(sc.rebuild(dl));

    bool found_dashed = false;
    bool found_dotted = false;
    bool found_elliptical = false;
    bool found_nine_slice = false;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        const auto& c = dl.commands[i];
        if ((c.flags & DONG_DRAW_V2_FLAG_BORDER_DASHED) != 0u) found_dashed = true;
        if ((c.flags & DONG_DRAW_V2_FLAG_BORDER_DOTTED) != 0u) found_dotted = true;
        if ((c.flags & DONG_DRAW_V2_FLAG_ELLIPTICAL_RADII) != 0u) found_elliptical = true;
        if (c.type == DONG_DRAW_V2_NINE_SLICE) {
            found_nine_slice = true;
            CHECK_NEAR(c.nine_slice_uv[0], 0.25f, 0.01f);
            CHECK_NEAR(c.nine_slice_border[0], 8.0f, 0.01f);
        }
    }
    CHECK(found_dashed);
    CHECK(found_dotted);
    CHECK(found_elliptical);
    CHECK(found_nine_slice);

    dong_platform_set_file_system(plat, prev_fs);
}

void testDirectDrawFullParity() {
    ScopedViewAndCtx sc;
    DongDrawListV2 dl{};
    CHECK(sc.loadAndBuild("<body style='margin:0'></body>", dl));

    DongQuadInstance high_layer{};
    high_layer.rect[0] = 10.0f; high_layer.rect[1] = 10.0f;
    high_layer.rect[2] = 60.0f; high_layer.rect[3] = 40.0f;
    high_layer.color = DONG_RGBA8(255, 0, 0, 255);
    high_layer.material = DONG_QUAD_MAT_ROUNDED4;
    high_layer.params[0] = 4.0f; high_layer.params[1] = 8.0f;
    high_layer.params[2] = 12.0f; high_layer.params[3] = 16.0f;
    high_layer.rotation = 0.5f;
    high_layer.flags = DONG_QUAD_FLAG_ADDITIVE;

    DongQuadInstance low_shadow{};
    low_shadow.rect[0] = 100.0f; low_shadow.rect[1] = 20.0f;
    low_shadow.rect[2] = 80.0f; low_shadow.rect[3] = 50.0f;
    low_shadow.color = DONG_RGBA8(0, 0, 0, 128);
    low_shadow.material = DONG_QUAD_MAT_SHADOW;
    low_shadow.flags = DONG_QUAD_FLAG_INSET | DONG_QUAD_FLAG_PIXELATED;
    low_shadow.params[0] = 6.0f;
    low_shadow.params[1] = 0.0f;
    low_shadow.params[2] = 14.0f; // blur
    low_shadow.params[3] = 3.0f;  // spread

    DongQuadInstance low_tex{};
    low_tex.rect[0] = 200.0f; low_tex.rect[1] = 20.0f;
    low_tex.rect[2] = 32.0f; low_tex.rect[3] = 32.0f;
    low_tex.uv[0] = 0.0f; low_tex.uv[1] = 0.0f; low_tex.uv[2] = 0.5f; low_tex.uv[3] = 0.5f;
    low_tex.color = DONG_RGBA8(255, 255, 255, 255);
    low_tex.texture_id = 7u;
    low_tex.material = DONG_QUAD_MAT_TEXTURED;
    low_tex.flags = DONG_QUAD_FLAG_PIXELATED;

    CHECK(sc.view->impl.directDrawQuads(10, 0u, DongReadSpan_QuadInstance{&high_layer, 1u}) == DONG_RESULT_OK);
    CHECK(sc.view->impl.directDrawQuads(2, 0u, DongReadSpan_QuadInstance{&low_shadow, 1u}) == DONG_RESULT_OK);
    CHECK(sc.view->impl.directDrawQuads(2, 0u, DongReadSpan_QuadInstance{&low_tex, 1u}) == DONG_RESULT_OK);
    sc.view->impl.directDrawText(20.0f, 120.0f, 16.0f, DONG_RGBA8(255, 255, 0, 255), "DD");
    CHECK(sc.rebuild(dl));

    int shadow_idx = -1;
    int rounded4_idx = -1;
    bool found_tex = false;
    bool found_dd_text = false;
    bool found_rotation_layer = false;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        const auto& c = dl.commands[i];
        if (c.type == DONG_DRAW_V2_LAYER_PUSH && (c.flags & DONG_DRAW_V2_FLAG_HAS_TRANSFORM) != 0u) {
            found_rotation_layer = true;
        }
        if (c.type == DONG_DRAW_V2_SHADOW && (c.flags & DONG_DRAW_V2_FLAG_INSET_SHADOW) != 0u) {
            shadow_idx = static_cast<int>(i);
            CHECK_NEAR(c.blur, 14.0f, 0.01f);
            CHECK_NEAR(c.spread, 3.0f, 0.01f);
            CHECK((c.flags & DONG_DRAW_V2_FLAG_PIXELATED) != 0u);
        }
        if (c.type == DONG_DRAW_V2_ROUNDED_RECT && std::fabs(c.radii[3] - 16.0f) < 0.01f) {
            rounded4_idx = static_cast<int>(i);
            CHECK_NEAR(c.radii[0], 4.0f, 0.01f);
            CHECK_NEAR(c.radii[1], 8.0f, 0.01f);
            CHECK_NEAR(c.radii[2], 12.0f, 0.01f);
            CHECK((c.flags & DONG_DRAW_V2_FLAG_ADDITIVE) != 0u);
        }
        if (c.type == DONG_DRAW_V2_IMAGE && c.image_id == 7u) {
            found_tex = true;
            CHECK((c.flags & DONG_DRAW_V2_FLAG_PIXELATED) != 0u);
        }
        if (c.type == DONG_DRAW_V2_TEXT && c.glyph_count == 2u) {
            found_dd_text = true;
        }
    }
    CHECK(shadow_idx >= 0 && rounded4_idx >= 0 && shadow_idx < rounded4_idx);
    CHECK(found_tex);
    CHECK(found_rotation_layer);
    CHECK(found_dd_text);
}

void testSceneGraphFullParity() {
    ScopedViewAndCtx sc;
    DongDrawListV2 dl{};
    CHECK(sc.loadAndBuild("<body style='margin:0'></body>", dl));

    DongSceneNodeHandle back{};
    DongSceneNodeHandle front{};
    CHECK(sc.view->impl.sceneCreateNode(DONG_SCENE_NODE_HANDLE_INVALID, &back) == DONG_RESULT_OK);
    CHECK(sc.view->impl.sceneCreateNode(DONG_SCENE_NODE_HANDLE_INVALID, &front) == DONG_RESULT_OK);

    (void)sc.view->impl.sceneSetF32(front, DONG_SCENE_PROP_Z_ORDER, 10.0f);
    (void)sc.view->impl.sceneSetF32(front, DONG_SCENE_PROP_WIDTH, 100.0f);
    (void)sc.view->impl.sceneSetF32(front, DONG_SCENE_PROP_HEIGHT, 40.0f);
    (void)sc.view->impl.sceneSetF32(front, DONG_SCENE_PROP_BORDER_TOP_WIDTH, 3.0f);
    (void)sc.view->impl.sceneSetColor(front, DONG_SCENE_PROP_BORDER_TOP_COLOR, DONG_RGBA8(0, 255, 0, 255));
    (void)sc.view->impl.sceneSetColor(front, DONG_SCENE_PROP_BACKGROUND_COLOR, DONG_RGBA8(255, 0, 0, 255));
    (void)sc.view->impl.sceneSetText(front, DONG_SCENE_PROP_FONT_WEIGHT, "700");
    (void)sc.view->impl.sceneSetText(front, DONG_SCENE_PROP_TEXT_ALIGN, "center");
    (void)sc.view->impl.sceneSetText(front, DONG_SCENE_PROP_TEXT, "Hi");

    (void)sc.view->impl.sceneSetF32(back, DONG_SCENE_PROP_Z_ORDER, 1.0f);
    (void)sc.view->impl.sceneSetF32(back, DONG_SCENE_PROP_WIDTH, 100.0f);
    (void)sc.view->impl.sceneSetF32(back, DONG_SCENE_PROP_HEIGHT, 40.0f);
    (void)sc.view->impl.sceneSetColor(back, DONG_SCENE_PROP_BACKGROUND_COLOR, DONG_RGBA8(0, 0, 255, 255));
    CHECK(sc.rebuild(dl));

    int blue_idx = -1;
    int red_idx = -1;
    bool found_green_top_border = false;
    bool found_scene_text = false;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        const auto& c = dl.commands[i];
        if ((c.type == DONG_DRAW_V2_RECT || c.type == DONG_DRAW_V2_ROUNDED_RECT) && c.rect.width >= 90.0f) {
            if (c.color.b > 0.9f && c.color.r < 0.1f && blue_idx < 0) blue_idx = static_cast<int>(i);
            if (c.color.r > 0.9f && c.color.b < 0.1f && red_idx < 0) red_idx = static_cast<int>(i);
            if (c.color.g > 0.9f && c.rect.height <= 4.0f) found_green_top_border = true;
        }
        if (c.type == DONG_DRAW_V2_TEXT && c.glyph_count == 2u) {
            found_scene_text = true;
        }
    }
    CHECK(blue_idx >= 0 && red_idx >= 0 && blue_idx < red_idx);
    CHECK(found_green_top_border);
    CHECK(found_scene_text);
}

void testZwjEmojiClusterShaping() {
    RecordingTextProvider rec;
    ScopedViewAndCtx sc;
    CHECK(dong_host_ctx_v2_set_text_provider(sc.ctx, &rec.provider) == DONG_RESULT_OK);

    const char* zwj = "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7\xE2\x80\x8D\xF0\x9F\x91\xA6";
    std::string html = std::string("<body style='margin:0'><div>A") + zwj + "B</div></body>";
    DongDrawListV2 dl{};
    CHECK(sc.loadAndBuild(html, dl));

    bool saw_intact_zwj = false;
    for (const auto& s : rec.measured_texts) {
        if (s == zwj) saw_intact_zwj = true;
    }
    CHECK(saw_intact_zwj);

    // Regression: consecutive host-fallback CJK clusters ("A中文B") must NOT merge
    // into a single dropped glyph record when a primary HarfBuzz font is active.
    rec.measured_texts.clear();
    const char* cjk_html = "<body style='margin:0'><div>A\xE4\xB8\xAD\xE6\x96\x87" "B</div></body>";
    CHECK(sc.loadAndBuild(cjk_html, dl));
    bool found_zhong = false;
    bool found_wen = false;
    uint32_t cjk_glyph_total = 0u;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        if (dl.commands[i].type == DONG_DRAW_V2_TEXT) {
            cjk_glyph_total += dl.commands[i].glyph_count;
            for (uint32_t gi = 0; gi < dl.commands[i].glyph_count; ++gi) {
                const auto& g = dl.glyphs[dl.commands[i].glyph_offset + gi];
                if ((g.flags & DONG_GLYPH_V2_HOST_CODEPOINT) != 0u) {
                    if (g.glyph_id == 0x4E2Du) found_zhong = true;
                    if (g.glyph_id == 0x6587u) found_wen = true;
                }
            }
        }
    }
    CHECK(cjk_glyph_total >= 4u);
    CHECK(found_zhong);
    CHECK(found_wen);
}

void testLruTextureEviction() {
    MemFs memfs;
    for (int i = 0; i < 4; ++i) {
        memfs.files["mem://lru_" + std::to_string(i) + ".bmp"] =
            makeSolidBmp24(16u, 16u, static_cast<uint8_t>(40 * i), 120u, 200u);
    }
    DongPlatform* plat = dong_platform_get();
    DongFileSystem* prev_fs = dong_platform_get_file_system(plat);
    dong_platform_set_file_system(plat, &memfs.fs);

    HostDrawListContextV2 ctx;
    // Each 16x16 RGBA8 texture = 1024 bytes. Limit to 2 slots / 2500 bytes.
    ctx.setTextureCacheLimits(2500u, 2u);
    DongView* view = dong_view_v2_create(400u, 300u);
    CHECK(ctx.attachView(view) == DONG_RESULT_OK);

    std::vector<uint32_t> seen_ids;
    for (int i = 0; i < 4; ++i) {
        std::string html = "<body style='margin:0'><img src='mem://lru_" + std::to_string(i) +
                           ".bmp' style='width:16px;height:16px'></body>";
        CHECK(dong_view_v2_load_html(view, DongStringView{html.data(), html.size()}) == DONG_RESULT_OK);
        DongDrawListV2 dl{};
        CHECK(ctx.buildDrawList(view, &dl) == DONG_RESULT_OK);
        for (uint32_t c = 0; c < dl.command_count; ++c) {
            if (dl.commands[c].type == DONG_DRAW_V2_IMAGE && dl.commands[c].image_id != 0u) {
                seen_ids.push_back(dl.commands[c].image_id);
                break;
            }
        }
    }
    CHECK(seen_ids.size() == 4u);
    CHECK(ctx.liveTextureCount() <= 2u);
    CHECK(ctx.textureBytesUsed() <= 2500u);
    // Freed slot IDs are recycled for newer textures; confirm lru_0 and lru_1 are no longer live.
    bool found_evicted_0 = false;
    bool found_evicted_1 = false;
    bool found_live_3 = false;
    for (uint32_t id = 1u; id <= 8u; ++id) {
        DongDrawTextureInfoV2 info{};
        if (ctx.getTextureInfo(id, &info) && info.source_path) {
            const std::string sp(info.source_path);
            if (sp == "mem://lru_0.bmp") found_evicted_0 = true;
            if (sp == "mem://lru_1.bmp") found_evicted_1 = true;
            if (sp == "mem://lru_3.bmp") found_live_3 = true;
        }
    }
    CHECK(!found_evicted_0);
    CHECK(!found_evicted_1);
    CHECK(found_live_3);

    (void)ctx.detachView(view);
    dong_view_v2_destroy(view);
    dong_platform_set_file_system(plat, prev_fs);
}

void testBezierGlyphRasterizer() {
    ScopedViewAndCtx sc;
    DongDrawListV2 dl{};
    CHECK(sc.loadAndBuild("<body style='margin:0;font-size:24px'>A</body>", dl));
    bool found_glyph = false;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        if (dl.commands[i].type == DONG_DRAW_V2_TEXT && dl.commands[i].glyph_count > 0u) {
            const auto& g = dl.glyphs[dl.commands[i].glyph_offset];
            DongGlyphBitmapInfoV2 binfo{};
            std::vector<uint8_t> buf(65536u);
            if (dong_host_ctx_v2_rasterize_glyph(sc.ctx, g.font_id, g.glyph_id, 24.0f,
                                                 buf.data(), static_cast<uint32_t>(buf.size()), &binfo)) {
                CHECK(binfo.width > 0u && binfo.height > 0u);
                found_glyph = true;
            }
            break;
        }
    }
    CHECK(found_glyph);
}

void testVideoFramePosterAndControls() {
    MemFs memfs;
    memfs.files["mem://poster.bmp"] = makeSolidBmp24(16u, 16u, 40u, 180u, 220u);
    DongPlatform* plat = dong_platform_get();
    DongFileSystem* prev_fs = dong_platform_get_file_system(plat);
    dong_platform_set_file_system(plat, &memfs.fs);

    ScopedViewAndCtx sc;
    DongDrawListV2 dl{};
    const char* html = R"(
        <body style="margin:0">
            <video id="v1" src="clip.mp4" controls style="display:block;width:320px;height:180px"></video>
            <video id="v2" src="clip.mp4" poster="mem://poster.bmp" style="display:block;width:320px;height:180px"></video>
        </body>
    )";
    CHECK(sc.loadAndBuild(html, dl));

    bool found_video_frame = false;
    uint32_t first_video_id = 0u;
    bool found_poster_image = false;
    bool found_controls_bar = false;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        const auto& c = dl.commands[i];
        if (c.type == DONG_DRAW_V2_VIDEO_FRAME && c.video_id != 0u) {
            found_video_frame = true;
            first_video_id = c.video_id;
        }
        if (c.type == DONG_DRAW_V2_IMAGE && c.image_id != 0u && c.rect.y >= 179.0f) {
            found_poster_image = true;
        }
        if ((c.type == DONG_DRAW_V2_RECT || c.type == DONG_DRAW_V2_ROUNDED_RECT) &&
            c.rect.y >= 140.0f && c.rect.y < 180.0f && c.rect.width >= 300.0f && c.rect.height <= 32.0f) {
            found_controls_bar = true;
        }
    }
    CHECK(found_video_frame);
    CHECK(first_video_id != 0u);
    CHECK(found_poster_image);
    CHECK(found_controls_bar);

    // Confirm deterministic video_id across rebuild.
    CHECK(sc.rebuild(dl));
    uint32_t rebuilt_video_id = 0u;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        if (dl.commands[i].type == DONG_DRAW_V2_VIDEO_FRAME) {
            rebuilt_video_id = dl.commands[i].video_id;
            break;
        }
    }
    CHECK(rebuilt_video_id == first_video_id);

    dong_platform_set_file_system(plat, prev_fs);
}

void testImageAndNineSliceAlphaNotSquared() {
    MemFs memfs;
    memfs.files["mem://op.bmp"] = makeSolidBmp24(16u, 16u, 255u, 128u, 64u);
    DongPlatform* plat = dong_platform_get();
    DongFileSystem* prev_fs = dong_platform_get_file_system(plat);
    dong_platform_set_file_system(plat, &memfs.fs);

    ScopedViewAndCtx sc;
    DongDrawListV2 dl{};
    const char* html = R"(
        <body style="margin:0">
            <img src="mem://op.bmp" style="width:64px;height:64px;opacity:0.5">
            <div id="ns" style="width:80px;height:60px;border-width:8px;border-style:solid;opacity:0.5"></div>
        </body>
    )";
    CHECK(dong_view_v2_load_html(sc.view, DongStringView{html, std::strlen(html)}) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(sc.view) == DONG_RESULT_OK);
    DongNodeHandle ns_node = sc.view->impl.querySelector(sc.view->impl.rootHandle(), "#ns");
    CHECK(ns_node.generation != 0u);
    if (dong::dom::ComputedStyleCore* st = sc.view->impl.ensureStyleFor(ns_node)) {
        auto& rare = st->rareMut();
        rare.border_image_source = sc.view->impl.atoms().intern("mem://op.bmp");
        for (int i = 0; i < 4; ++i) {
            rare.border_image_slice[i] = 4.0f;
            rare.border_image_slice_pct[i] = 0u;
            rare.border_image_width[i] = 8.0f;
            rare.border_image_width_unit[i] = 1u;
        }
    }

    DongQuadInstance tinted_quad{};
    tinted_quad.rect[0] = 10.0f; tinted_quad.rect[1] = 160.0f;
    tinted_quad.rect[2] = 32.0f; tinted_quad.rect[3] = 32.0f;
    tinted_quad.uv[0] = 0.0f; tinted_quad.uv[1] = 0.0f;
    tinted_quad.uv[2] = 1.0f; tinted_quad.uv[3] = 1.0f;
    tinted_quad.color = DONG_RGBA8(255, 255, 255, 128);
    tinted_quad.texture_id = 1u;
    tinted_quad.material = DONG_QUAD_MAT_TEXTURED;
    CHECK(sc.view->impl.directDrawQuads(5, 0u, DongReadSpan_QuadInstance{&tinted_quad, 1u}) == DONG_RESULT_OK);
    CHECK(sc.rebuild(dl));

    bool found_img = false;
    bool found_ns = false;
    bool found_tinted_dd = false;
    bool found_half_layer = false;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        const auto& c = dl.commands[i];
        if (c.type == DONG_DRAW_V2_LAYER_PUSH && std::fabs(c.opacity - 0.5f) < 0.02f) {
            found_half_layer = true;
        }
        if (c.type == DONG_DRAW_V2_IMAGE) {
            CHECK_NEAR(c.opacity, 1.0f, 1e-5f);
            if (c.rect.y >= 159.0f) {
                found_tinted_dd = true;
                CHECK_NEAR(c.color.a, 128.0f / 255.0f, 0.01f);
            } else {
                found_img = true;
            }
        }
        if (c.type == DONG_DRAW_V2_NINE_SLICE) {
            found_ns = true;
            CHECK_NEAR(c.opacity, 1.0f, 1e-5f);
        }
    }
    CHECK(found_half_layer);
    CHECK(found_img);
    CHECK(found_ns);
    CHECK(found_tinted_dd);

    dong_platform_set_file_system(plat, prev_fs);
}

void testClearMemoryFontsResetsContext() {
    ScopedViewAndCtx sc;
    DongDrawListV2 dl{};
    CHECK(sc.loadAndBuild("<body style='margin:0'><div>Hello</div></body>", dl));
    clearHostContextMemoryFonts(sc.ctx);
    DongHostContextStatsV2 stats{};
    CHECK(dong_host_ctx_v2_get_stats(sc.ctx, &stats) == DONG_RESULT_OK);
    CHECK(stats.font_count == 0u);
    CHECK(sc.view->impl.isLayoutDirty());
    CHECK(sc.rebuild(dl));
    uint32_t glyphs_after_clear = 0u;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        if (dl.commands[i].type == DONG_DRAW_V2_TEXT) {
            glyphs_after_clear += dl.commands[i].glyph_count;
        }
    }
    CHECK(glyphs_after_clear >= 5u);

    // Regression: invalidateView() must force full Taffy leaf re-measurement without loadHtml().
    dong_host_ctx_v2_invalidate_view(sc.ctx, sc.view);
    CHECK(sc.rebuild(dl));
    uint32_t glyphs_after_invalidate = 0u;
    for (uint32_t i = 0; i < dl.command_count; ++i) {
        if (dl.commands[i].type == DONG_DRAW_V2_TEXT) {
            glyphs_after_invalidate += dl.commands[i].glyph_count;
        }
    }
    CHECK(glyphs_after_invalidate >= 5u);
}

} // namespace

int main() {
    testAbiV3LayoutInfo();
    testTextAlignEndMapping();
    testPasswordMasking();
    testMidTextCaretAndSelection();
    testSelectPopupOptgroupScrollbar();
    testOrderedListAndDetailsMarkers();
    testPlaceholderAndSelectionColors();
    testTextShadowAndBackgroundClipText();
    testBorderDashedDottedEllipticalAndNineSlice();
    testDirectDrawFullParity();
    testSceneGraphFullParity();
    testZwjEmojiClusterShaping();
    testLruTextureEviction();
    testBezierGlyphRasterizer();
    testVideoFramePosterAndControls();
    testImageAndNineSliceAlphaNotSquared();
    testClearMemoryFontsResetsContext();

    std::printf("host_drawlist_v2 tests: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
