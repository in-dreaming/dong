#include "../src/render/painter_v2.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <unordered_map>
#include <vector>

namespace {

using namespace dong::dom;
using namespace dong::render;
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

struct BoxMap {
    std::unordered_map<uint32_t, LayoutBoxV2> map;
    void set(DongNodeHandle h, const LayoutBoxV2& b) { map[h.index] = b; }
    static bool lookup(void* ctx, DongNodeHandle h, LayoutBoxV2& out) {
        auto* self = static_cast<BoxMap*>(ctx);
        auto it = self->map.find(h.index);
        if (it == self->map.end()) return false;
        out = it->second;
        return true;
    }
};

struct GradMap {
    std::unordered_map<uint32_t, GradientMetaV2> map;
    static bool resolve(void* ctx, DongNodeHandle h, const ComputedStyleCore&, GradientMetaV2& out) {
        auto* self = static_cast<GradMap*>(ctx);
        auto it = self->map.find(h.index);
        if (it == self->map.end()) return false;
        out = it->second;
        return true;
    }
};

struct ImgMap {
    std::unordered_map<uint32_t, ImageMetaV2> map;
    static bool resolve(void* ctx, DongNodeHandle h, const ComputedStyleCore&, ImageMetaV2& out) {
        auto* self = static_cast<ImgMap*>(ctx);
        auto it = self->map.find(h.index);
        if (it == self->map.end()) return false;
        out = it->second;
        return true;
    }
};

struct TextHashMap {
    std::unordered_map<uint32_t, std::pair<uint64_t, float>> map;
    static bool lookup(void* ctx, DongNodeHandle h, uint64_t& out_hash, float& out_avail_w) {
        auto* self = static_cast<TextHashMap*>(ctx);
        auto it = self->map.find(h.index);
        if (it == self->map.end()) return false;
        out_hash = it->second.first;
        out_avail_w = it->second.second;
        return true;
    }
};

struct MockShaper {
    size_t calls = 0;
    static bool shape(void* ctx,
                      std::string_view utf8,
                      const FontRequestParams& params,
                      std::vector<ShapedGlyphV2>& out) {
        auto* self = static_cast<MockShaper*>(ctx);
        ++self->calls;
        for (size_t i = 0; i < utf8.size(); ++i) {
            ShapedGlyphV2 g;
            g.glyph_id = static_cast<uint32_t>(static_cast<uint8_t>(utf8[i]));
            g.cluster = static_cast<uint32_t>(i);
            g.x_advance = params.font_size * 0.5f;
            g.font_handle = params.font_handle;
            g.units_per_em = 0;
            g.ascender = params.font_size * 0.8f;
            g.descender = -params.font_size * 0.2f;
            out.push_back(g);
        }
        return true;
    }
};

bool resolveMockGlyphs(void*,
                       const ParagraphLayout& layout,
                       const PositionedGlyphRun& run,
                       float origin_x,
                       float origin_y,
                       uint32_t& out_atlas_id,
                       std::vector<DongSlugGlyphInstanceV2>& out) {
    out_atlas_id = 1u;
    for (uint32_t i = 0; i < run.glyph_count; ++i) {
        const auto& pg = layout.positioned_glyphs[run.glyph_offset + i];
        DongSlugGlyphInstanceV2 inst{};
        inst.rect[0] = origin_x + pg.x;
        inst.rect[1] = origin_y + pg.y - run.font_size * 0.8f;
        inst.rect[2] = std::max(1.0f, pg.x_advance);
        inst.rect[3] = run.font_size;
        inst.color_rgba8 = packRgba8Premul(
            static_cast<uint8_t>((run.color_rgba8 >> 24) & 0xFF),
            static_cast<uint8_t>((run.color_rgba8 >> 16) & 0xFF),
            static_cast<uint8_t>((run.color_rgba8 >> 8) & 0xFF),
            static_cast<uint8_t>(run.color_rgba8 & 0xFF));
        inst.clip_index = DONG_NO_CLIP_INDEX;
        out.push_back(inst);
    }
    return true;
}

ComputedStyleCore makeDefaultStyle() {
    ComputedStyleCore s;
    return s;
}

uint32_t pushStyle(std::vector<ComputedStyleCore>& styles, ComputedStyleCore s) {
    uint32_t idx = static_cast<uint32_t>(styles.size());
    styles.push_back(std::move(s));
    return idx;
}

void testAllPrimitivesAndOrder() {
    DOMArena arena;
    std::vector<ComputedStyleCore> styles;
    styles.push_back(makeDefaultStyle()); // index 0
    BoxMap boxes;
    GradMap grads;
    ImgMap imgs;

    DongNodeHandle doc = arena.createDocument();

    // 1. Solid rect
    DongNodeHandle solid = arena.createElement("div");
    {
        auto s = makeDefaultStyle();
        s.background_color = StyleColor::fromRgba(200, 100, 50, 128);
        arena.setStyleIndex(solid, pushStyle(styles, s));
        boxes.set(solid, LayoutBoxV2{{0, 0, 100, 40}, {}, {}, 0, 0, 100, 40});
    }
    arena.appendChild(doc, solid);

    // 2. Rounded rect (4 independent corners) + outer & inset box shadow + uniform border
    DongNodeHandle card = arena.createElement("div");
    {
        auto s = makeDefaultStyle();
        s.background_color = StyleColor::fromRgba(255, 255, 255, 255);
        s.setBorderRadiusPx(0, 4.0f);
        s.setBorderRadiusPx(1, 12.0f);
        s.setBorderRadiusPx(2, 20.0f);
        s.setBorderRadiusPx(3, 8.0f);
        for (int i = 0; i < 4; ++i) {
            s.setBorderWidthPx(i, 2.0f);
            s.setBorderStyle(i, DONG_BORDER_STYLE_SOLID);
        }
        s.border_color = StyleColor::fromRgba(20, 40, 60, 255);
        auto& rare = s.rareMut();
        rare.box_shadows.push_back(ShadowRecord{2, 4, 8, 1, StyleColor::fromRgba(0, 0, 0, 128), 0, {}});
        rare.box_shadows.push_back(ShadowRecord{0, 2, 4, 0, StyleColor::fromRgba(255, 0, 0, 128), 1, {}});
        arena.setStyleIndex(card, pushStyle(styles, s));
        boxes.set(card, LayoutBoxV2{{120, 0, 100, 60}, {4, 4, 4, 4}, {2, 2, 2, 2}, 0, 0, 100, 60});
    }
    arena.appendChild(doc, card);

    // 3. Linear gradient via RareData fallback
    DongNodeHandle lin = arena.createElement("div");
    {
        auto s = makeDefaultStyle();
        auto& rare = s.rareMut();
        rare.gradient_angle_deg = 90.0f;
        rare.gradient_stops.push_back(GradientStopRecord{0.0f, StyleColor::fromRgba(255, 0, 0, 255)});
        rare.gradient_stops.push_back(GradientStopRecord{1.0f, StyleColor::fromRgba(0, 0, 255, 255)});
        arena.setStyleIndex(lin, pushStyle(styles, s));
        boxes.set(lin, LayoutBoxV2{{240, 0, 80, 40}, {}, {}, 0, 0, 80, 40});
    }
    arena.appendChild(doc, lin);

    // 4. Radial + Conic gradients via callback
    DongGradientStopV2 stops[2]{};
    stops[0] = {{1, 0, 0, 1}, 0.0f, {}};
    stops[1] = {{0, 1, 0, 1}, 1.0f, {}};

    DongNodeHandle rad = arena.createElement("div");
    arena.setStyleIndex(rad, pushStyle(styles, makeDefaultStyle()));
    boxes.set(rad, LayoutBoxV2{{340, 0, 60, 60}, {}, {}, 0, 0, 60, 60});
    grads.map[rad.index] = GradientMetaV2{
        GradientMetaV2::Kind::Radial, false, true, 0.0f, 0.5f, 0.5f, 0.5f, 0.5f, 0.0f, stops, 2
    };
    arena.appendChild(doc, rad);

    DongNodeHandle con = arena.createElement("div");
    arena.setStyleIndex(con, pushStyle(styles, makeDefaultStyle()));
    boxes.set(con, LayoutBoxV2{{420, 0, 60, 60}, {}, {}, 0, 0, 60, 60});
    grads.map[con.index] = GradientMetaV2{
        GradientMetaV2::Kind::Conic, true, false, 0.0f, 0.5f, 0.5f, 0.5f, 0.5f, 1.57f, stops, 2
    };
    arena.appendChild(doc, con);

    // 5. Image + NineSlice
    DongNodeHandle img = arena.createElement("img");
    arena.setStyleIndex(img, pushStyle(styles, makeDefaultStyle()));
    boxes.set(img, LayoutBoxV2{{500, 0, 48, 48}, {}, {}, 0, 0, 48, 48});
    imgs.map[img.index] = ImageMetaV2{5u, {0.0f, 0.0f, 0.5f, 0.5f}, true, false, {}, 0xFFFFFFFFu};
    arena.appendChild(doc, img);

    DongNodeHandle ns = arena.createElement("div");
    arena.setStyleIndex(ns, pushStyle(styles, makeDefaultStyle()));
    boxes.set(ns, LayoutBoxV2{{560, 0, 120, 48}, {}, {}, 0, 0, 120, 48});
    DongNineSliceParamsV2 nsp{{0.1f, 0.1f, 0.9f, 0.9f}, {8, 8, 8, 8}};
    imgs.map[ns.index] = ImageMetaV2{5u, {0, 0, 1, 1}, true, true, nsp, 0xFFFFFFFFu};
    arena.appendChild(doc, ns);

    // 6. Per-side asymmetric borders + CSS §5.5 radius scaling
    DongNodeHandle asym = arena.createElement("div");
    {
        auto s = makeDefaultStyle();
        s.setBorderWidthPx(0, 3.0f);
        s.setBorderWidthPx(2, 5.0f);
        s.setBorderStyle(0, DONG_BORDER_STYLE_SOLID);
        s.setBorderStyle(2, DONG_BORDER_STYLE_SOLID);
        auto& rare = s.rareMut();
        rare.has_border_side_color = (1u << 0) | (1u << 2);
        rare.border_side_color[0] = StyleColor::fromRgba(255, 0, 0, 255);
        rare.border_side_color[2] = StyleColor::fromRgba(0, 0, 255, 255);
        s.setBorderRadiusPx(0, 50.0f);
        s.setBorderRadiusPx(1, 50.0f);
        s.background_color = StyleColor::fromRgba(220, 220, 220, 255);
        arena.setStyleIndex(asym, pushStyle(styles, s));
        boxes.set(asym, LayoutBoxV2{{0, 80, 40, 20}, {}, {}, 0, 0, 40, 20}); // 50+50=100 > 40 -> scaled to 20,20!
    }
    arena.appendChild(doc, asym);

    PainterV2Input in;
    in.arena = &arena;
    in.styles = styles.data();
    in.style_count = styles.size();
    in.root = doc;
    in.layout_lookup = BoxMap::lookup;
    in.layout_ctx = &boxes;
    in.resolve_gradient = GradMap::resolve;
    in.gradient_ctx = &grads;
    in.resolve_image = ImgMap::resolve;
    in.image_ctx = &imgs;

    PainterV2 painter;
    DisplayListV2 list;
    PainterV2Output info;
    painter.paint(in, list, &info);

    // Check premultiplied solid rect color: (200,100,50,128) -> (~100, ~50, ~25, 128).
    CHECK(list.items[0].kind == DisplayItemKindV2::Rect);
    CHECK(list.items[0].color_rgba8 == packRgba8Premul(200, 100, 50, 128));

    // Check card order: outer shadow -> rounded fill -> inset shadow -> rounded stroke.
    CHECK(list.items[1].kind == DisplayItemKindV2::Shadow);
    CHECK((list.items[1].flags & kItemFlagShadowInset) == 0);
    CHECK(list.items[2].kind == DisplayItemKindV2::RoundedRect);
    CHECK((list.items[2].flags & kItemFlagStroke) == 0);
    const auto& r4 = list.radii[list.items[2].data.rounded.radii_index];
    CHECK_NEAR(r4.tl, 4.0f, 0.01f);
    CHECK_NEAR(r4.tr, 12.0f, 0.01f);
    CHECK_NEAR(r4.br, 20.0f, 0.01f);
    CHECK_NEAR(r4.bl, 8.0f, 0.01f);
    CHECK(list.items[3].kind == DisplayItemKindV2::Shadow);
    CHECK((list.items[3].flags & kItemFlagShadowInset) != 0);
    CHECK(list.items[4].kind == DisplayItemKindV2::RoundedRect);
    CHECK((list.items[4].flags & kItemFlagStroke) != 0);
    CHECK_NEAR(list.items[4].data.rounded.stroke_width, 2.0f, 0.01f);

    // Check linear, radial, conic gradients, image, nine-slice.
    CHECK(list.items[5].kind == DisplayItemKindV2::LinearGradient);
    CHECK(list.items[6].kind == DisplayItemKindV2::RadialGradient);
    CHECK((list.items[6].flags & kItemFlagGradStopStraight) != 0);
    CHECK(list.items[7].kind == DisplayItemKindV2::ConicGradient);
    CHECK((list.items[7].flags & kItemFlagRepeating) != 0);
    CHECK(list.items[8].kind == DisplayItemKindV2::Image);
    CHECK(list.items[9].kind == DisplayItemKindV2::NineSlice);

    // Check asymmetric borders (2 rects) + scaled radii (50,50 on w=40 -> 20,20).
    CHECK(list.items[10].kind == DisplayItemKindV2::RoundedRect);
    const auto& scaled_r = list.radii[list.items[10].data.rounded.radii_index];
    CHECK_NEAR(scaled_r.tl, 20.0f, 0.01f);
    CHECK_NEAR(scaled_r.tr, 20.0f, 0.01f);
    CHECK(list.items[11].kind == DisplayItemKindV2::Rect);
    CHECK(list.items[12].kind == DisplayItemKindV2::Rect);

    // Compile through RenderBatchCompilerV2 -> all non-overlapping items collapse cleanly!
    RenderBatchCompilerV2 compiler;
    GPUCommandStreamV2 stream;
    compiler.compile(list, stream);
    CHECK(stream.draw_call_count == 1);
    CHECK(stream.uber_instances.size() == 13);
}

void testScrollSlotStickyAndRoundedClip() {
    DOMArena arena;
    std::vector<ComputedStyleCore> styles;
    styles.push_back(makeDefaultStyle());
    BoxMap boxes;

    DongNodeHandle doc = arena.createDocument();
    DongNodeHandle scroller = arena.createElement("div");
    {
        auto s = makeDefaultStyle();
        s.overflow_x = DONG_OVERFLOW_AUTO;
        s.overflow_y = DONG_OVERFLOW_AUTO;
        s.setBorderRadiusPx(0, 10.0f);
        s.setBorderRadiusPx(1, 10.0f);
        s.setBorderRadiusPx(2, 10.0f);
        s.setBorderRadiusPx(3, 10.0f);
        for (int i = 0; i < 4; ++i) s.setBorderWidthPx(i, 4.0f);
        arena.setStyleIndex(scroller, pushStyle(styles, s));
        // Scroll container: viewport padding box = {4, 4, 392, 192}.
        boxes.set(scroller, LayoutBoxV2{{0, 0, 400, 200}, {10, 10, 10, 10}, {4, 4, 4, 4}, 0, 120, 380, 700});
    }
    arena.appendChild(doc, scroller);

    DongNodeHandle cb_el = arena.createElement("div");
    {
        auto s = makeDefaultStyle();
        s.opacity = 128; // group opacity layer
        arena.setStyleIndex(cb_el, pushStyle(styles, s));
        // Containing block padding box = {14, 14, 372, 600}.
        boxes.set(cb_el, LayoutBoxV2{{14, 14, 372, 600}, {}, {}, 0, 0, 372, 600});
    }
    arena.appendChild(scroller, cb_el);

    DongNodeHandle sticky = arena.createElement("div");
    {
        auto s = makeDefaultStyle();
        s.position = DONG_POSITION_STICKY;
        s.background_color = StyleColor::fromRgba(0, 128, 255, 255);
        s.rareMut().inset[0] = CompactLength::px(8.0f); // top: 8px
        arena.setStyleIndex(sticky, pushStyle(styles, s));
        boxes.set(sticky, LayoutBoxV2{{14, 50, 372, 40}, {}, {}, 0, 0, 372, 40});
    }
    arena.appendChild(cb_el, sticky);

    PainterV2Input in;
    in.arena = &arena;
    in.styles = styles.data();
    in.style_count = styles.size();
    in.root = doc;
    in.layout_lookup = BoxMap::lookup;
    in.layout_ctx = &boxes;

    PainterV2 painter;
    DisplayListV2 list;
    PainterV2Output info;
    painter.paint(in, list, &info);

    CHECK(info.stats.clips_pushed == 1);
    CHECK(info.stats.scroll_slots_created == 1);
    CHECK(info.stats.layers_pushed == 1);
    CHECK(info.stats.sticky_elements_adjusted == 1);
    CHECK(info.scroll_slots.size() == 1);
    const uint16_t slot = info.scroll_slots[0].scroll_slot;
    CHECK(slot != kIdentityScrollSlot);

    // Clip is rounded & inset by border width (10 - 4 = 6).
    CHECK(list.items[0].kind == DisplayItemKindV2::PushClipRoundedRect);
    CHECK(list.items[0].scroll_slot == kIdentityScrollSlot);
    CHECK_NEAR(list.radii[list.items[0].data.clip.radii_index].tl, 6.0f, 0.01f);

    // Find sticky rect item: vp_top=4+120=124, desired_y=132, un-scrolled y=132 (dy=+82).
    const DisplayItemV2* sticky_item = nullptr;
    for (const auto& it : list.items) {
        if (it.kind == DisplayItemKindV2::Rect) sticky_item = &it;
    }
    CHECK(sticky_item != nullptr);
    CHECK(sticky_item->scroll_slot == slot);
    CHECK_NEAR(sticky_item->bounds.y, 132.0f, 0.01f);

    // Scroll slot re-translation shifts compiled GPU rect with ZERO re-paint!
    RenderBatchCompilerV2 compiler;
    GPUCommandStreamV2 stream;
    compiler.compile(list, stream);
    CHECK(stream.uber_instances.size() == 1);
    // Screen y = 132 - 120 = 12 (4px border + 8px top!).
    CHECK_NEAR(stream.uber_instances[0].rect[1], 12.0f, 0.01f);

    CHECK(list.setScrollOffset(slot, 0.0f, -150.0f));
    compiler.compile(list, stream);
    CHECK(stream.uber_instances.size() == 1);
    CHECK_NEAR(stream.uber_instances[0].rect[1], -18.0f, 0.01f);

    CHECK(list.setScrollOffset(slot, 0.0f, -200.0f));
    compiler.compile(list, stream);
    CHECK(stream.uber_instances.empty());
    CHECK(stream.culled_item_count == 1);

    // Over-scroll past CB bottom (scroll_y = 600): bottom clamped to 14+600=614 -> y = 574.
    boxes.map[scroller.index].scroll_y = 600.0f;
    list.reset();
    painter.paint(in, list, &info);
    sticky_item = nullptr;
    for (const auto& it : list.items) {
        if (it.kind == DisplayItemKindV2::Rect) sticky_item = &it;
    }
    CHECK(sticky_item != nullptr);
    CHECK_NEAR(sticky_item->bounds.y, 574.0f, 0.01f);
}

void testCachedTextZeroShapingAndOrderedNodes() {
    DOMArena arena;
    std::vector<ComputedStyleCore> styles;
    styles.push_back(makeDefaultStyle());
    BoxMap boxes;
    TextHashMap text_hashes;
    MockShaper shaper;
    ParagraphLayoutCache text_cache;

    ParagraphStyle pstyle;
    pstyle.base_font_size_px = 16.0f;
    InlineSpanInput sp;
    sp.font_handle = 1;
    sp.font_size = 16.0f;
    sp.color_rgba8 = 0x224466FFu;
    sp.utf8_text = "Cached text";
    const uint64_t hash = hashParagraphInput(pstyle, &sp, 1);
    // Warm cache ONCE before paint.
    CHECK(text_cache.getOrLayout(hash, 200.0f, pstyle, &sp, 1, MockShaper::shape, &shaper) != nullptr);
    CHECK(text_cache.stats().shaping_passes == 1);
    CHECK(shaper.calls == 1);

    DongNodeHandle doc = arena.createDocument();
    DongNodeHandle a = arena.createElement("div");
    DongNodeHandle b = arena.createElement("div");
    DongNodeHandle txt_cached = arena.createText("Cached text");
    DongNodeHandle txt_miss = arena.createText("Uncached");
    {
        auto sa = makeDefaultStyle();
        sa.background_color = StyleColor::fromRgba(255, 0, 0, 255);
        arena.setStyleIndex(a, pushStyle(styles, sa));
        boxes.set(a, LayoutBoxV2{{0, 0, 100, 30}, {}, {}, 0, 0, 100, 30});

        auto sb = makeDefaultStyle();
        sb.background_color = StyleColor::fromRgba(0, 255, 0, 255);
        arena.setStyleIndex(b, pushStyle(styles, sb));
        boxes.set(b, LayoutBoxV2{{20, 0, 100, 30}, {}, {}, 0, 0, 100, 30});

        boxes.set(txt_cached, LayoutBoxV2{{10, 40, 200, 20}, {}, {}, 0, 0, 200, 20});
        text_hashes.map[txt_cached.index] = {hash, 200.0f};

        boxes.set(txt_miss, LayoutBoxV2{{10, 70, 200, 20}, {}, {}, 0, 0, 200, 20});
        text_hashes.map[txt_miss.index] = {0xDEADBEEFull, 200.0f};
    }
    arena.appendChild(doc, a);
    arena.appendChild(doc, b);
    arena.appendChild(doc, txt_cached);
    arena.appendChild(doc, txt_miss);

    // Pre-sorted stacking order puts `b` BEFORE `a`, followed by texts.
    DongNodeHandle order[4] = {b, a, txt_cached, txt_miss};

    PainterV2Input in;
    in.arena = &arena;
    in.styles = styles.data();
    in.style_count = styles.size();
    in.root = doc;
    in.ordered_nodes = order;
    in.ordered_node_count = 4;
    in.text_cache = &text_cache;
    in.layout_lookup = BoxMap::lookup;
    in.layout_ctx = &boxes;
    in.text_hash_lookup = TextHashMap::lookup;
    in.text_hash_ctx = &text_hashes;
    in.resolve_glyphs = resolveMockGlyphs;

    PainterV2 painter;
    DisplayListV2 list;
    PainterV2Output info;
    painter.paint(in, list, &info);
    // Repeat frame to verify zero shaping on steady state too.
    list.reset();
    painter.paint(in, list, &info);

    CHECK(text_cache.stats().shaping_passes == 1);
    CHECK(shaper.calls == 1);
    CHECK(info.stats.text_cache_hits == 1);
    CHECK(info.stats.text_cache_misses == 1);
    CHECK(list.items.size() == 3);
    // Green `b` emitted before red `a`.
    CHECK(list.items[0].color_rgba8 == packRgba8Premul(0, 255, 0, 255));
    CHECK(list.items[1].color_rgba8 == packRgba8Premul(255, 0, 0, 255));
    CHECK(list.items[2].kind == DisplayItemKindV2::GlyphRun);
    CHECK(list.items[2].data.glyph_run.glyph_count == 11); // "Cached text"

    RenderBatchCompilerV2 compiler;
    GPUCommandStreamV2 stream;
    compiler.compile(list, stream);
    CHECK(stream.slug_instances.size() == 11);
    CHECK(stream.uber_instances.size() == 2);
}

void testPositionFixedExemptFromScrollAndClip() {
    DOMArena arena;
    std::vector<ComputedStyleCore> styles;
    styles.push_back(makeDefaultStyle());
    BoxMap boxes;

    DongNodeHandle doc = arena.createDocument();
    DongNodeHandle scroller = arena.createElement("div");
    {
        auto s = makeDefaultStyle();
        s.overflow_x = DONG_OVERFLOW_AUTO;
        s.overflow_y = DONG_OVERFLOW_AUTO;
        s.position = DONG_POSITION_RELATIVE;
        s.z_index = 1; // Exercise stacking-context path too.
        arena.setStyleIndex(scroller, pushStyle(styles, s));
        boxes.set(scroller, LayoutBoxV2{{0, 0, 300, 150}, {}, {}, 0, 80, 300, 500});
    }
    arena.appendChild(doc, scroller);

    DongNodeHandle flow_child = arena.createElement("div");
    {
        auto s = makeDefaultStyle();
        s.background_color = StyleColor::fromRgba(0, 255, 0, 255);
        arena.setStyleIndex(flow_child, pushStyle(styles, s));
        boxes.set(flow_child, LayoutBoxV2{{10, 20, 80, 30}, {}, {}, 0, 0, 80, 30});
    }
    arena.appendChild(scroller, flow_child);

    DongNodeHandle rel_wrap = arena.createElement("div");
    {
        auto s = makeDefaultStyle();
        s.position = DONG_POSITION_RELATIVE; // pseudo-SC (z-index: auto)
        arena.setStyleIndex(rel_wrap, pushStyle(styles, s));
        boxes.set(rel_wrap, LayoutBoxV2{{10, 60, 280, 50}, {}, {}, 0, 0, 280, 50});
    }
    arena.appendChild(scroller, rel_wrap);

    DongNodeHandle fixed_child = arena.createElement("div");
    {
        auto s = makeDefaultStyle();
        s.position = DONG_POSITION_FIXED;
        s.background_color = StyleColor::fromRgba(255, 0, 0, 255);
        arena.setStyleIndex(fixed_child, pushStyle(styles, s));
        boxes.set(fixed_child, LayoutBoxV2{{220, 10, 60, 24}, {}, {}, 0, 0, 60, 24});
    }
    arena.appendChild(rel_wrap, fixed_child);

    PainterV2Input in;
    in.arena = &arena;
    in.styles = styles.data();
    in.style_count = styles.size();
    in.root = doc;
    in.layout_lookup = BoxMap::lookup;
    in.layout_ctx = &boxes;
    in.root_scroll_y = 60.0f;

    PainterV2 painter;
    DisplayListV2 list;
    PainterV2Output info;
    painter.paint(in, list, &info);

    int clip_depth = 0;
    int flow_clip_depth = -1;
    int fixed_clip_depth = -1;
    int fixed_emit_count = 0;
    uint16_t flow_slot = 0xFFFFu;
    uint16_t fixed_slot = 0xFFFFu;
    for (const auto& it : list.items) {
        if (it.kind == DisplayItemKindV2::PushClipRect ||
            it.kind == DisplayItemKindV2::PushClipRoundedRect) {
            ++clip_depth;
        } else if (it.kind == DisplayItemKindV2::PopClip) {
            --clip_depth;
        } else if (it.kind == DisplayItemKindV2::Rect) {
            if (it.color_rgba8 == packRgba8Premul(0, 255, 0, 255)) {
                flow_clip_depth = clip_depth;
                flow_slot = it.scroll_slot;
            } else if (it.color_rgba8 == packRgba8Premul(255, 0, 0, 255)) {
                fixed_clip_depth = clip_depth;
                fixed_slot = it.scroll_slot;
                ++fixed_emit_count;
            }
        }
    }
    CHECK(flow_clip_depth == 1);
    CHECK(flow_slot != kIdentityScrollSlot);
    CHECK(fixed_clip_depth == 0);
    CHECK(fixed_slot == kIdentityScrollSlot);
    CHECK(fixed_emit_count == 1);

    // Also verify stacking-context path (use_stacking_order = true) paints fixed once and unclipped.
    in.use_stacking_order = true;
    list.reset();
    painter.paint(in, list, &info);
    clip_depth = 0;
    fixed_clip_depth = -1;
    fixed_slot = 0xFFFFu;
    fixed_emit_count = 0;
    for (const auto& it : list.items) {
        if (it.kind == DisplayItemKindV2::PushClipRect ||
            it.kind == DisplayItemKindV2::PushClipRoundedRect) {
            ++clip_depth;
        } else if (it.kind == DisplayItemKindV2::PopClip) {
            --clip_depth;
        } else if (it.kind == DisplayItemKindV2::Rect &&
                   it.color_rgba8 == packRgba8Premul(255, 0, 0, 255)) {
            fixed_clip_depth = clip_depth;
            fixed_slot = it.scroll_slot;
            ++fixed_emit_count;
        }
    }
    CHECK(fixed_clip_depth == 0);
    CHECK(fixed_slot == kIdentityScrollSlot);
    CHECK(fixed_emit_count == 1);

    // Also verify ordered-node path keeps fixed exempt from ancestor clip/scroll.
    in.use_stacking_order = false;
    DongNodeHandle order[4] = {scroller, flow_child, rel_wrap, fixed_child};
    in.ordered_nodes = order;
    in.ordered_node_count = 4;
    list.reset();
    painter.paint(in, list, &info);
    clip_depth = 0;
    fixed_clip_depth = -1;
    fixed_slot = 0xFFFFu;
    for (const auto& it : list.items) {
        if (it.kind == DisplayItemKindV2::PushClipRect ||
            it.kind == DisplayItemKindV2::PushClipRoundedRect) {
            ++clip_depth;
        } else if (it.kind == DisplayItemKindV2::PopClip) {
            --clip_depth;
        } else if (it.kind == DisplayItemKindV2::Rect &&
                   it.color_rgba8 == packRgba8Premul(255, 0, 0, 255)) {
            fixed_clip_depth = clip_depth;
            fixed_slot = it.scroll_slot;
        }
    }
    CHECK(fixed_clip_depth == 0);
    CHECK(fixed_slot == kIdentityScrollSlot);
}

} // namespace

int main() {
    testAllPrimitivesAndOrder();
    testScrollSlotStickyAndRoundedClip();
    testCachedTextZeroShapingAndOrderedNodes();
    testPositionFixedExemptFromScrollAndClip();

    std::printf("painter_v2 tests: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
