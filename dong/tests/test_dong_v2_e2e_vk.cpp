#include "../backends/gpu/dong_gpu_vk_ops_v2.hpp"
#include "../backends/gpu/gpu_driver_v2.hpp"
#include "../deps/taffy_ffi/include/dong_taffy.h"
#include "../include/dong_dom_abi.h"
#include "../include/dong_platform.h"
#include "../include/dong_render_v2.h"
#include "../include/dong_tsfg_abi.h"
#include "../src/core/dong_runtime_v2.hpp"
#include "../src/render/color_emoji_atlas_v2.hpp"
#include "../src/render/font_face_registry.hpp"
#include "../src/render/font_resolver_v2.hpp"
#include "../src/render/image_atlas_v2.hpp"
#include "../src/render/painter_v2.hpp"
#include "../src/render/render_ir_v2.hpp"
#include "../src/render/slug/slug_text_system_v2.hpp"
#include "../src/render/stacking_context_v2.hpp"
#include "../src/render/text_layout_core_v2.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace dong;
using namespace dong::render;
using namespace dong::render::slug;
using namespace dong::render::v2;
using namespace dong::gpu_backend::v2;

#define CHECK(cond, ...)                                                           \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "FAIL [%s:%d]: ", __FILE__, __LINE__);            \
            std::fprintf(stderr, __VA_ARGS__);                                     \
            std::fprintf(stderr, "\n");                                            \
            return 1;                                                              \
        }                                                                          \
    } while (0)

static DongStringView sv(const char* s) noexcept {
    return DongStringView{s, std::strlen(s)};
}

struct RgbaPx {
    uint8_t r = 0, g = 0, b = 0, a = 0;
};

static RgbaPx samplePx(const std::vector<uint8_t>& rgba, uint32_t w, uint32_t h, int x, int y) {
    if (x < 0 || y < 0 || static_cast<uint32_t>(x) >= w || static_cast<uint32_t>(y) >= h) {
        return {};
    }
    const size_t i = (static_cast<size_t>(y) * w + static_cast<size_t>(x)) * 4u;
    return RgbaPx{rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3]};
}

static bool nearU8(uint8_t a, uint8_t b, int tol = 18) noexcept {
    return std::abs(static_cast<int>(a) - static_cast<int>(b)) <= tol;
}

static uint64_t packHandle(DongNodeHandle h) noexcept {
    return (static_cast<uint64_t>(h.generation) << 32u) | static_cast<uint64_t>(h.index);
}

// Builds a 30x30 9-slice test BMP:
//   - 10x10 corners: pure RED   (255, 0, 0)
//   - 10px edges:    pure BLUE  (0, 80, 255)
//   - 10x10 center:  pure GREEN (0, 220, 40)
static std::vector<uint8_t> makeNineSliceBmp30() {
    constexpr uint32_t w = 30u;
    constexpr uint32_t h = 30u;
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
    put32(22, static_cast<uint32_t>(-static_cast<int32_t>(h))); // top-down DIB
    put16(26, 1u);
    put16(28, 24u);
    put32(34, pixel_bytes);
    for (uint32_t y = 0; y < h; ++y) {
        const bool y_edge = (y < 10u || y >= 20u);
        for (uint32_t x = 0; x < w; ++x) {
            const bool x_edge = (x < 10u || x >= 20u);
            uint8_t r = 0, g = 220, b = 40; // center = green
            if (x_edge && y_edge) {
                r = 255; g = 0; b = 0;      // corner = red
            } else if (x_edge || y_edge) {
                r = 0; g = 80; b = 255;     // edge = blue
            }
            const size_t off = 54u + static_cast<size_t>(y) * row_stride + static_cast<size_t>(x) * 3u;
            buf[off + 0] = b;
            buf[off + 1] = g;
            buf[off + 2] = r;
        }
    }
    return buf;
}

struct E2EVfsData {
    std::vector<uint8_t> nine_slice_bmp;
};

static int e2eVfsExists(DongFileSystem* fs, const char* path) {
    if (!fs || !fs->user_data || !path) return 0;
    return std::strcmp(path, "vfs://ui/nine_slice_30.bmp") == 0 ? 1 : 0;
}

static DongFileSystemResult e2eVfsReadAll(DongFileSystem* fs, const char* path, DongFileData* out_data) {
    if (!fs || !fs->user_data || !path || !out_data) return DONG_FS_ERR_INVALID_ARG;
    if (std::strcmp(path, "vfs://ui/nine_slice_30.bmp") != 0) return DONG_FS_ERR_NOT_FOUND;
    const auto* d = static_cast<const E2EVfsData*>(fs->user_data);
    void* copy = std::malloc(d->nine_slice_bmp.size());
    if (!copy) return DONG_FS_ERR_IO;
    std::memcpy(copy, d->nine_slice_bmp.data(), d->nine_slice_bmp.size());
    out_data->data = copy;
    out_data->size = d->nine_slice_bmp.size();
    return DONG_FS_OK;
}

static void e2eVfsFree(DongFileSystem* /*fs*/, DongFileData* data) {
    if (data && data->data) {
        std::free(data->data);
        data->data = nullptr;
        data->size = 0;
    }
}

// ============================================================================
// Context bridging DongViewV2 + TextLayoutCoreV2 + SlugTextSystemV2 + Atlases
// ============================================================================

struct E2ETextBinding {
    DongNodeHandle text_node{};
    uint64_t content_hash = 0;
    float last_avail_w = 0.0f;
    ParagraphStyle style{};
    std::string utf8;
    InlineSpanInput span{};
};

struct E2EContext {
    DongView* view = nullptr;
    SlugTextSystemV2 text_sys;
    FontResolverV2 resolver;
    ParagraphLayoutCache layout_cache;
    ColorEmojiAtlasV2 emoji_atlas;
    ImageAtlasV2 image_atlas;

    FontHandle latin_h = kInvalidFontHandle;
    FontHandle cjk_h = kInvalidFontHandle;
    FontHandle emoji_h = kInvalidFontHandle;

    std::unordered_map<uint32_t, E2ETextBinding> text_bindings;
    std::unordered_map<uint32_t, LayoutBoxV2> abs_boxes;
    std::unordered_map<uint32_t, GradientMetaV2> gradients;
    std::vector<DongGradientStopV2> linear_stops;
    std::vector<DongGradientStopV2> radial_stops;

    std::vector<ColorEmojiDrawV2> pending_emoji_draws;
    std::unordered_set<const ParagraphLayout*> emitted_layouts;
    std::vector<SlugEmitStats> emit_stats;

    E2EContext()
        : text_sys(SlugCacheConfig{}),
          resolver(text_sys.registry()),
          emoji_atlas(EmojiAtlasConfig{}),
          image_atlas(ImageAtlasConfig{1024, 1024, 1, 512}) {}
};

static void e2eMeasureText(void* user_data,
                           DongView* /*view*/,
                           DongNodeHandle node,
                           float known_w,
                           float /*known_h*/,
                           float avail_w,
                           float /*avail_h*/,
                           uint32_t w_kind,
                           uint32_t /*h_kind*/,
                           float* out_w,
                           float* out_h) {
    auto* ctx = static_cast<E2EContext*>(user_data);
    *out_w = 0.0f;
    *out_h = 0.0f;
    if (!ctx) return;

    auto it = ctx->text_bindings.find(node.index);
    if (it == ctx->text_bindings.end()) return;
    E2ETextBinding& b = it->second;

    const IntrinsicWidths iw = ctx->layout_cache.measureIntrinsic(
        b.content_hash, b.style, &b.span, 1,
        SlugTextSystemV2::textShaperCallback, &ctx->text_sys);

    float target_w = iw.max_content_width;
    if (!std::isnan(known_w)) {
        target_w = known_w;
    } else if (w_kind == DONG_TAFFY_AVAILABLE_DEFINITE) {
        target_w = std::min(iw.max_content_width, std::max(1.0f, avail_w));
    } else if (w_kind == DONG_TAFFY_AVAILABLE_MIN_CONTENT) {
        target_w = iw.min_content_width;
    }
    if (target_w < 1.0f) target_w = 1.0f;

    const ParagraphLayout* lay = ctx->layout_cache.getOrLayout(
        b.content_hash, target_w, b.style, &b.span, 1,
        SlugTextSystemV2::textShaperCallback, &ctx->text_sys);
    if (!lay) return;
    b.last_avail_w = target_w;
    *out_w = std::ceil(lay->content_width);
    *out_h = std::ceil(lay->content_height);
}

static bool e2eLayoutLookup(void* ctx_ptr, DongNodeHandle node, LayoutBoxV2& out_box) {
    auto* ctx = static_cast<E2EContext*>(ctx_ptr);
    auto it = ctx->abs_boxes.find(node.index);
    if (it == ctx->abs_boxes.end()) return false;
    out_box = it->second;
    return true;
}

static bool e2eResolveGradient(void* ctx_ptr,
                               DongNodeHandle node,
                               const dom::ComputedStyleCore& /*style*/,
                               GradientMetaV2& out_grad) {
    auto* ctx = static_cast<E2EContext*>(ctx_ptr);
    auto it = ctx->gradients.find(node.index);
    if (it == ctx->gradients.end()) return false;
    out_grad = it->second;
    return true;
}

static bool e2eTextHashLookup(void* ctx_ptr,
                              DongNodeHandle node,
                              uint64_t& out_hash,
                              float& out_avail_w) {
    auto* ctx = static_cast<E2EContext*>(ctx_ptr);
    auto it = ctx->text_bindings.find(node.index);
    if (it == ctx->text_bindings.end()) return false;
    out_hash = it->second.content_hash;
    out_avail_w = it->second.last_avail_w;
    return true;
}

static bool e2eResolveGlyphs(void* ctx_ptr,
                             const ParagraphLayout& layout,
                             const PositionedGlyphRun& /*run*/,
                             float origin_x,
                             float origin_y,
                             uint32_t& out_font_atlas_id,
                             std::vector<DongSlugGlyphInstanceV2>& out_instances) {
    auto* ctx = static_cast<E2EContext*>(ctx_ptr);
    if (!ctx->emitted_layouts.insert(&layout).second) {
        return false; // Already emitted full paragraph on first run.
    }
    const SlugEmitStats st = ctx->text_sys.emitGlyphInstances(
        layout, origin_x, origin_y, DONG_NO_CLIP_INDEX,
        out_instances, &ctx->pending_emoji_draws, false);
    ctx->emit_stats.push_back(st);
    out_font_atlas_id = 1u;
    return !out_instances.empty();
}

static void buildAbsoluteBoxes(const DongView* view,
                               DongNodeHandle node,
                               float parent_x,
                               float parent_y,
                               std::unordered_map<uint32_t, LayoutBoxV2>& out_boxes) {
    DongTaffyLayout tl{};
    float abs_x = parent_x;
    float abs_y = parent_y;
    if (dong_view_v2_get_layout(view, node, &tl) == DONG_RESULT_OK) {
        abs_x = parent_x + tl.location.x;
        abs_y = parent_y + tl.location.y;
        LayoutBoxV2 box{};
        box.border_box = RectF{abs_x, abs_y, tl.size.width, tl.size.height};
        box.padding[0] = tl.padding.top;
        box.padding[1] = tl.padding.right;
        box.padding[2] = tl.padding.bottom;
        box.padding[3] = tl.padding.left;
        box.border[0] = tl.border.top;
        box.border[1] = tl.border.right;
        box.border[2] = tl.border.bottom;
        box.border[3] = tl.border.left;
        box.content_w = tl.content_size.width;
        box.content_h = tl.content_size.height;
        out_boxes[node.index] = box;
    }
    DongNodeHandle child{};
    if (dong_dom_get_first_child(view, node, &child) == DONG_RESULT_OK) {
        while (dong_dom_is_alive(view, child) == DONG_TRUE) {
            buildAbsoluteBoxes(view, child, abs_x, abs_y, out_boxes);
            DongNodeHandle next{};
            if (dong_dom_get_next_sibling(view, child, &next) != DONG_RESULT_OK) break;
            child = next;
        }
    }
}

struct EventRecorder {
    struct Entry { uint32_t node_idx; DongEventPhase phase; };
    std::vector<Entry> log;
};

static uint8_t recordEvent(void* ud, DongView* /*view*/, const DongUiEvent* evt) {
    auto* rec = static_cast<EventRecorder*>(ud);
    rec->log.push_back(EventRecorder::Entry{evt->current_target.index, evt->phase});
    return DONG_EVT_ACTION_NONE;
}

static void syncAtlasTexture(const DongGpuOpsV2& ops,
                             ImageAtlasV2& image_atlas,
                             DongGpuHandleV2 atlas_tex,
                             std::vector<uint8_t>& staging) {
    const ImageDirtyRange dr = image_atlas.getDirtyRange();
    if (dr.empty()) return;
    if (image_atlas.copyRows(dr.y_begin, dr.y_end, staging)) {
        const ImageAtlasStats st = image_atlas.getStats();
        ops.begin_copy_pass(ops.user_data);
        ops.upload_texture_subrect(ops.user_data, atlas_tex,
                                   0, dr.y_begin, st.width, dr.rowCount(),
                                   staging.data(), static_cast<size_t>(st.width) * 4u);
        ops.end_copy_pass(ops.user_data);
        image_atlas.clearDirtyRange();
    }
}

// ============================================================================
// Main End-to-End Vulkan llvmpipe Verification
// ============================================================================

int main() {
    constexpr uint32_t kWidth = 512;
    constexpr uint32_t kHeight = 384;

    // 1. Check exact tsfg ABI hash.
    CHECK(dong_tsfg_verify_abi(DONG_TSFG_ABI_VERSION, DONG_TSFG_ABI_SCHEMA_HASH) == DONG_RESULT_OK,
          "ABI hash mismatch");

    // 2. Initialize headless Vulkan 1.1+ llvmpipe ops + GpuDriverV2 (zero slang-compiler / DXC / SDL3).
    VulkanOpsV2 vk_ops;
    CHECK(vk_ops.init(VulkanOpsV2Config{}), "VulkanOpsV2::init failed");
    std::printf("[Vulkan] device=%s api=0x%x\n", vk_ops.deviceName(), vk_ops.apiVersion());

    GpuDriverV2 driver;
    GpuDriverV2Config drv_cfg{};
    drv_cfg.shader_target = dong::gpu_backend::embedded_shaders::ShaderTarget::Spirv;
    drv_cfg.color_format = DongGpuTextureFormatV2::RGBA8_UNORM;
    CHECK(driver.init(vk_ops.ops(), drv_cfg), "GpuDriverV2::init failed");

    const DongGpuHandleV2 offscreen_rt =
        vk_ops.createOffscreenTarget(kWidth, kHeight, DongGpuTextureFormatV2::RGBA8_UNORM);
    CHECK(offscreen_rt != kInvalidGpuHandleV2, "Failed to create offscreen RT");

    DongGpuTextureDescV2 atlas_desc{};
    atlas_desc.width = 1024;
    atlas_desc.height = 1024;
    atlas_desc.format = DongGpuTextureFormatV2::RGBA8_UNORM;
    atlas_desc.render_target = DONG_FALSE;
    atlas_desc.debug_name = "ImageAtlasV2";
    const DongGpuHandleV2 atlas_tex = vk_ops.ops().create_texture(vk_ops.ops().user_data, &atlas_desc);
    CHECK(atlas_tex != kInvalidGpuHandleV2, "Failed to create ImageAtlasV2 texture");
    driver.setImageAtlasTexture(atlas_tex);

    // 3. Initialize DongViewV2 + real system fonts (zero FreeType, zero msdfgen).
    E2EContext ctx;
    CHECK(!ctx.emoji_atlas.isAllocated() && !ctx.image_atlas.isAllocated(),
          "Atlases must start lazily unallocated (0 B)");

    CHECK(ctx.resolver.ensureSystemFontsScanned() > 0, "No system fonts indexed");
    const ResolvedFont latin_rf = ctx.resolver.resolve("sans-serif", 400, false);
    const ResolvedFont cjk_rf = ctx.resolver.findFallbackForCodepoint(0x6E38u, "sans-serif", 400, false);
    const ResolvedFont emoji_rf = ctx.resolver.findFallbackForCodepoint(0x1F600u, "emoji", 400, false);
    CHECK(latin_rf.valid() && cjk_rf.valid() && emoji_rf.valid(),
          "Failed to resolve Latin/CJK/Emoji system fonts");

    ctx.latin_h = ctx.text_sys.registerFontFile(latin_rf.path, latin_rf.face_index);
    ctx.cjk_h = ctx.text_sys.registerFontFile(cjk_rf.path, cjk_rf.face_index);
    ctx.emoji_h = ctx.text_sys.registerFontFile(emoji_rf.path, emoji_rf.face_index);
    CHECK(ctx.latin_h != kInvalidFontHandle && ctx.cjk_h != kInvalidFontHandle &&
          ctx.emoji_h != kInvalidFontHandle, "Font registration failed");
    ctx.text_sys.addFallbackFont(ctx.cjk_h);
    ctx.text_sys.addFallbackFont(ctx.emoji_h);

    ctx.view = dong_view_v2_create(kWidth, kHeight);
    CHECK(ctx.view != nullptr, "dong_view_v2_create failed");
    CHECK(dong_view_v2_set_measure_callback(ctx.view, &e2eMeasureText, &ctx) == DONG_RESULT_OK,
          "set_measure_callback failed");

    // 4. Load real HTML5 + <style> with CSS Grid, Flex, sticky, asymmetric 4-corner radii,
    //    overflow:hidden rounded clip, opacity<1 group, and English + CJK + Emoji text!
    const char* html =
        "<!DOCTYPE html><html><head><style>"
        "* { box-sizing: border-box; }"
        "body { margin: 0; padding: 12px; width: 512px; height: 384px; "
        "       background-color: #10141C; display: flex; flex-direction: column; gap: 10px; }"
        "#grid { display: grid; grid-template-columns: 110px 1fr 1fr; gap: 8px; width: 488px; }"
        "#cell_a { height: 64px; background-color: #1E88E5; }"
        "#cell_span { grid-column: 2 / span 2; height: 64px; background-color: #26A69A; "
        "             border-top-left-radius: 20px; border-top-right-radius: 0px; "
        "             border-bottom-right-radius: 20px; border-bottom-left-radius: 0px; }"
        "#cell_wrap { grid-column: 1 / span 2; background-color: #1C2331; }"
        "#cell_grad_lin { height: 64px; }"
        "#flex_row { display: flex; flex-direction: row; gap: 10px; width: 488px; height: 96px; }"
        "#rad_card { width: 120px; height: 96px; }"
        "#clip_box { width: 140px; height: 96px; overflow: hidden; "
        "            border-top-left-radius: 24px; border-top-right-radius: 24px; "
        "            border-bottom-right-radius: 24px; border-bottom-left-radius: 24px; }"
        "#clip_child { width: 140px; height: 96px; background-color: #FFD600; }"
        "#group_op { width: 208px; height: 96px; display: flex; flex-direction: row; }"
        "#op_a { width: 104px; height: 96px; background-color: #E53935; }"
        "#op_b { width: 104px; height: 96px; background-color: #43A047; }"
        "#sticky_wrap { width: 488px; height: 80px; overflow: auto; background-color: #181E29; }"
        "#sticky_hdr { position: sticky; top: 0px; height: 28px; background-color: #7E57C2; }"
        "</style></head><body>"
        "<div id=\"grid\">"
        "  <div id=\"cell_a\"></div>"
        "  <div id=\"cell_span\"></div>"
        "  <div id=\"cell_wrap\">Dong \xE6\xB8\xB8\xE6\x88\x8F\xE5\xBC\x95\xE6\x93\x8E \xF0\x9F\x98\x80</div>"
        "  <div id=\"cell_grad_lin\"></div>"
        "</div>"
        "<div id=\"flex_row\">"
        "  <div id=\"rad_card\"></div>"
        "  <div id=\"clip_box\"><div id=\"clip_child\"></div></div>"
        "  <div id=\"group_op\"><div id=\"op_a\"></div><div id=\"op_b\"></div></div>"
        "</div>"
        "<div id=\"sticky_wrap\"><div id=\"sticky_hdr\"></div></div>"
        "</body></html>";

    CHECK(dong_view_v2_load_html(ctx.view, sv(html)) == DONG_RESULT_OK, "load_html failed");

    // 5. Batch mutation via dong_dom_apply_mutations + typed dong_style_set_color_rgba8.
    DongNodeHandle sticky_wrap{};
    CHECK(dong_dom_query_id_str(ctx.view, sv("sticky_wrap"), &sticky_wrap) == DONG_RESULT_OK,
          "query sticky_wrap failed");
    DongAtomId tag_div = 0;
    CHECK(dong_atom_intern(ctx.view, sv("div"), &tag_div) == DONG_RESULT_OK, "intern div failed");

    DongNodeHandle mut_out[1]{};
    DongDomMutation muts[4]{};
    muts[0].op = DONG_MUT_CREATE_ELEMENT;
    muts[0].atom = tag_div;
    muts[0].target = sticky_wrap;
    muts[0].node = DongNodeHandle{0, DONG_NODE_HANDLE_TEMP_GEN};
    muts[1].op = DONG_MUT_STYLE_SET_PX;
    muts[1].prop_id = DONG_PROP_WIDTH;
    muts[1].target = DongNodeHandle{0, DONG_NODE_HANDLE_TEMP_GEN};
    muts[1].payload.f32 = 100.0f;
    muts[2].op = DONG_MUT_STYLE_SET_PX;
    muts[2].prop_id = DONG_PROP_HEIGHT;
    muts[2].target = DongNodeHandle{0, DONG_NODE_HANDLE_TEMP_GEN};
    muts[2].payload.f32 = 24.0f;
    muts[3].op = DONG_MUT_STYLE_SET_ENUM;
    muts[3].prop_id = DONG_PROP_DISPLAY;
    muts[3].target = DongNodeHandle{0, DONG_NODE_HANDLE_TEMP_GEN};
    muts[3].payload.u32 = DONG_DISPLAY_BLOCK;

    DongDomMutationBatch batch{};
    batch.mutations = DongReadSpan_DomMutation{muts, 4};
    batch.out_handles = DongSpan_NodeHandle{mut_out, 1};
    CHECK(dong_dom_apply_mutations(ctx.view, &batch, nullptr) == DONG_RESULT_OK,
          "dong_dom_apply_mutations failed");
    CHECK(dong_style_set_color_rgba8(ctx.view, mut_out[0], DONG_PROP_BACKGROUND_COLOR,
                                     DONG_RGBA8(0xE9, 0x1E, 0x63, 0xFF)) == DONG_RESULT_OK,
          "dong_style_set_color_rgba8 failed");

    // 6. Bind #cell_wrap text node to real TextLayoutCoreV2 + SlugTextSystemV2.
    DongNodeHandle cell_wrap{}, text_node{};
    CHECK(dong_dom_query_id_str(ctx.view, sv("cell_wrap"), &cell_wrap) == DONG_RESULT_OK,
          "query cell_wrap failed");
    CHECK(dong_dom_get_first_child(ctx.view, cell_wrap, &text_node) == DONG_RESULT_OK,
          "get_first_child(cell_wrap) failed");
    DongStringView tv{};
    CHECK(dong_dom_get_text(ctx.view, text_node, &tv) == DONG_RESULT_OK, "get_text failed");

    E2ETextBinding tb{};
    tb.text_node = text_node;
    tb.utf8.assign(tv.ptr, tv.len);
    tb.style.base_font_size_px = 26.0f;
    tb.style.line_height = 1.25f;
    tb.style.fallback_font_handle = ctx.latin_h;
    tb.span.style_run_id = 1;
    tb.span.font_handle = ctx.latin_h;
    tb.span.color_rgba8 = 0xFFFFFFFFu;
    tb.span.font_size = 26.0f;
    tb.span.lang = "zh-Hans";
    auto [tb_it, tb_inserted] = ctx.text_bindings.emplace(text_node.index, std::move(tb));
    (void)tb_inserted;
    tb_it->second.span.utf8_text = tb_it->second.utf8;
    tb_it->second.content_hash = hashParagraphInput(tb_it->second.style, &tb_it->second.span, 1);

    // 7. Compute styles & real Taffy Grid/Flex/Block layout (measuring real shaped text!).
    CHECK(dong_view_v2_layout(ctx.view) == DONG_RESULT_OK, "dong_view_v2_layout failed");

    DongNodeHandle root{}, cell_a{}, cell_span{}, cell_grad_lin{}, rad_card{}, clip_box{},
        group_op{}, op_a{}, op_b{}, sticky_hdr{};
    CHECK(dong_dom_get_root(ctx.view, &root) == DONG_RESULT_OK, "get_root failed");
    CHECK(dong_dom_query_id_str(ctx.view, sv("cell_a"), &cell_a) == DONG_RESULT_OK, "cell_a");
    CHECK(dong_dom_query_id_str(ctx.view, sv("cell_span"), &cell_span) == DONG_RESULT_OK, "cell_span");
    CHECK(dong_dom_query_id_str(ctx.view, sv("cell_grad_lin"), &cell_grad_lin) == DONG_RESULT_OK, "cell_grad_lin");
    CHECK(dong_dom_query_id_str(ctx.view, sv("rad_card"), &rad_card) == DONG_RESULT_OK, "rad_card");
    CHECK(dong_dom_query_id_str(ctx.view, sv("clip_box"), &clip_box) == DONG_RESULT_OK, "clip_box");
    CHECK(dong_dom_query_id_str(ctx.view, sv("group_op"), &group_op) == DONG_RESULT_OK, "group_op");
    CHECK(dong_dom_query_id_str(ctx.view, sv("op_a"), &op_a) == DONG_RESULT_OK, "op_a");
    CHECK(dong_dom_query_id_str(ctx.view, sv("op_b"), &op_b) == DONG_RESULT_OK, "op_b");
    CHECK(dong_dom_query_id_str(ctx.view, sv("sticky_hdr"), &sticky_hdr) == DONG_RESULT_OK, "sticky_hdr");

    CHECK(ctx.layout_cache.stats().shaping_passes == 1,
          "Expected shaping_passes == 1, got %zu", ctx.layout_cache.stats().shaping_passes);

    DongNodeHandle doc{};
    CHECK(dong_dom_get_document(ctx.view, &doc) == DONG_RESULT_OK, "get_document failed");
    buildAbsoluteBoxes(ctx.view, root, 0.0f, 0.0f, ctx.abs_boxes);
    ctx.abs_boxes[text_node.index] = ctx.abs_boxes[cell_wrap.index];
    ctx.abs_boxes[text_node.index].border_box.x += 8.0f;
    ctx.abs_boxes[text_node.index].border_box.y += 14.0f;
    ctx.abs_boxes[sticky_wrap.index].scroll_y = 20.0f;

    // 8. Verify CSS StackingContextBuilderV2: group opacity promotion + nested transform math!
    {
        StackingNodeInput sn[4]{};
        sn[0].handle = packHandle(root);
        sn[0].parent = kInvalidNodeIndex;
        sn[0].first_child = 1;
        sn[0].w = kWidth; sn[0].h = kHeight;

        sn[1].handle = packHandle(group_op);
        sn[1].parent = 0;
        sn[1].first_child = 2;
        sn[1].x = 290.0f; sn[1].y = 180.0f; sn[1].w = 208.0f; sn[1].h = 96.0f;
        sn[1].opacity = 0.5f;
        sn[1].child_paint_count = 2;

        sn[2].handle = packHandle(op_a);
        sn[2].parent = 1;
        sn[2].next_sibling = 3;
        sn[2].x = 0.0f; sn[2].y = 0.0f; sn[2].w = 104.0f; sn[2].h = 96.0f;
        sn[2].has_transform = true;
        sn[2].local_affine[0] = 0.0f; sn[2].local_affine[1] = 1.0f;
        sn[2].local_affine[2] = -1.0f; sn[2].local_affine[3] = 0.0f;

        sn[3].handle = packHandle(op_b);
        sn[3].parent = 1;
        sn[3].x = 104.0f; sn[3].y = 0.0f; sn[3].w = 104.0f; sn[3].h = 96.0f;

        StackingContextBuilderV2 sc;
        CHECK(sc.build(sn, 4, 0), "StackingContextBuilderV2::build failed");
        CHECK(sc.nodeResults()[1].needs_isolated_layer,
              "Expected group_op (opacity=0.5, 2 children) promoted to isolated layer");
        CHECK(sc.nodeResults()[2].creates_stacking_context,
              "Expected transformed child to create stacking context");
    }

    // 9. Single-pass Capture -> Target -> Bubble event test (fires parent ONCE per phase).
    EventRecorder rec;
    dong_event_set_callback(ctx.view, &recordEvent, &rec);
    uint64_t lc = 0, lt = 0, lb = 0;
    CHECK(dong_event_listen(ctx.view, sticky_wrap, DONG_EVT_CLICK, DONG_EVT_MASK_CAPTURE, &lc) == DONG_RESULT_OK, "listen cap");
    CHECK(dong_event_listen(ctx.view, mut_out[0], DONG_EVT_CLICK, DONG_EVT_MASK_TARGET, &lt) == DONG_RESULT_OK, "listen tgt");
    CHECK(dong_event_listen(ctx.view, sticky_wrap, DONG_EVT_CLICK, DONG_EVT_MASK_BUBBLE, &lb) == DONG_RESULT_OK, "listen bub");
    DongUiEvent click{};
    click.kind = DONG_EVT_CLICK;
    click.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
    click.target = mut_out[0];
    click.key_code = DONG_KEY_ENTER;
    uint8_t act = 0;
    CHECK(dong_event_dispatch(ctx.view, &click, &act) == DONG_RESULT_OK, "event_dispatch failed");
    CHECK(rec.log.size() == 3 &&
          rec.log[0].node_idx == sticky_wrap.index && rec.log[0].phase == DONG_EVT_PHASE_CAPTURING &&
          rec.log[1].node_idx == mut_out[0].index && rec.log[1].phase == DONG_EVT_PHASE_AT_TARGET &&
          rec.log[2].node_idx == sticky_wrap.index && rec.log[2].phase == DONG_EVT_PHASE_BUBBLING,
          "Expected single-pass Capture->Target->Bubble (3 entries), got %zu", rec.log.size());

    // 10. Prepare dense read-only ComputedStyleCore array for PainterV2 (zero DOM mutation in Paint).
    std::vector<dom::ComputedStyleCore> painter_styles(ctx.view->impl.arena().memoryStats().header_bytes / sizeof(dom::NodeHeader) + 4);
    for (uint32_t slot = 1; slot < painter_styles.size(); ++slot) {
        const DongNodeHandle h = ctx.view->impl.arena().handleBySlot(slot);
        if (const dom::ComputedStyleCore* st = ctx.view->impl.styleFor(h)) {
            painter_styles[slot] = *st;
            ctx.view->impl.arena().setStyleIndex(h, slot);
        }
    }
    dong::dom::ShadowRecord inset_sh{};
    inset_sh.blur = 10.0f;
    inset_sh.spread = 4.0f;
    inset_sh.color = dom::StyleColor::fromRgba(0, 0, 0, 220);
    inset_sh.inset = 1;
    painter_styles[cell_span.index].rareMut().box_shadows.push_back(inset_sh);

    ctx.linear_stops = {
        DongGradientStopV2{{1.0f, 0.0f, 0.0f, 1.0f}, 0.0f, {0, 0, 0}},
        DongGradientStopV2{{0.0f, 1.0f, 0.0f, 1.0f}, 1.0f, {0, 0, 0}},
    };
    GradientMetaV2 lg{};
    lg.kind = GradientMetaV2::Kind::Linear;
    lg.angle_rad = 1.5707963f;
    lg.stops = ctx.linear_stops.data();
    lg.stop_count = 2;
    ctx.gradients[cell_grad_lin.index] = lg;

    ctx.radial_stops = {
        DongGradientStopV2{{1.0f, 1.0f, 1.0f, 1.0f}, 0.0f, {0, 0, 0}},
        DongGradientStopV2{{1.0f, 1.0f, 1.0f, 0.0f}, 1.0f, {0, 0, 0}},
    };
    GradientMetaV2 rg{};
    rg.kind = GradientMetaV2::Kind::Radial;
    rg.cx_norm = 0.5f; rg.cy_norm = 0.5f;
    rg.rx_norm = 0.5f; rg.ry_norm = 0.5f;
    rg.stops = ctx.radial_stops.data();
    rg.stop_count = 2;
    ctx.gradients[rad_card.index] = rg;

    // 11. Run read-only PainterV2 -> DisplayListV2 -> RenderBatchCompilerV2 -> GpuDriverV2 (Frame 1).
    DisplayListV2 dl;
    PainterV2 painter;
    PainterV2Output pout;
    PainterV2Input pin{};
    pin.arena = &ctx.view->impl.arena();
    pin.styles = painter_styles.data();
    pin.style_count = painter_styles.size();
    pin.root = root;
    pin.text_cache = &ctx.layout_cache;
    pin.viewport = RectF{0, 0, static_cast<float>(kWidth), static_cast<float>(kHeight)};
    pin.layout_lookup = &e2eLayoutLookup;
    pin.layout_ctx = &ctx;
    pin.resolve_gradient = &e2eResolveGradient;
    pin.gradient_ctx = &ctx;
    pin.text_hash_lookup = &e2eTextHashLookup;
    pin.text_hash_ctx = &ctx;
    pin.resolve_glyphs = &e2eResolveGlyphs;
    pin.glyph_ctx = &ctx;

    painter.paint(pin, dl, &pout);
    CHECK(pout.stats.text_cache_hits == 1 && pout.stats.text_cache_misses == 0,
          "Expected text_cache_hits==1, got hits=%zu misses=%zu",
          pout.stats.text_cache_hits, pout.stats.text_cache_misses);
    CHECK(pout.stats.sticky_elements_adjusted >= 1,
          "Expected sticky header adjustment on scrolled container");
    CHECK(ctx.layout_cache.stats().shaping_passes == 1,
          "PainterV2 must NOT trigger shaping (got %zu)", ctx.layout_cache.stats().shaping_passes);
    uint32_t total_colr_layers = 0u;
    for (const auto& st : ctx.emit_stats) total_colr_layers += st.colr_layers_emitted;
    const bool has_cbdt_emoji = !ctx.pending_emoji_draws.empty();
    const bool has_colr_emoji = (total_colr_layers > 0u);
    CHECK(has_cbdt_emoji || has_colr_emoji,
          "Expected U+1F600 routed to pending_emoji_draws or COLRv0 layers");

    std::vector<uint8_t> atlas_upload_staging;
    for (const ColorEmojiDrawV2& ed : ctx.pending_emoji_draws) {
        const auto face = ctx.text_sys.resolveFace(ed.font_handle);
        CHECK(face != nullptr, "Emoji face resolve failed");
        const OwnedHbBlob png = FontFaceRegistry::getColorGlyphPng(*face, ed.glyph_id, ed.ppem);
        CHECK(!png.empty(), "Expected CBDT PNG bytes for emoji gid=%u", ed.glyph_id);
        EmojiAtlasEntry ee{};
        const EmojiAtlasKey ek{reinterpret_cast<uintptr_t>(face.get()), ed.glyph_id, static_cast<uint16_t>(ed.ppem)};
        CHECK(ctx.emoji_atlas.getOrInsertPng(ek, png.data(), png.size(), ee), "EmojiAtlas decode failed");
        ImageInfo ii{};
        CHECK(ctx.image_atlas.getOrInsertEncoded("emoji_1f600", png.data(), png.size(), ii),
              "ImageAtlasV2 insert failed");
        DrawListEmitterV2 emitter(dl);
        emitter.emitImage(RectF{ed.x, ed.y, ed.width, ed.height},
                          ii.handle.id,
                          UvRectV2{ii.u0, ii.v0, ii.u1, ii.v1},
                          0xFFFFFFFFu, CornerRadiiV2{}, true);
    }
    syncAtlasTexture(vk_ops.ops(), ctx.image_atlas, atlas_tex, atlas_upload_staging);

    RenderBatchCompilerV2 compiler;
    GPUCommandStreamV2 stream;
    compiler.compile(dl, stream);

    const float clear_col[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(driver.renderFrameOffscreen(stream, &ctx.text_sys.slugCache(),
                                      offscreen_rt, kWidth, kHeight, clear_col, true),
          "Frame 1 renderFrameOffscreen failed");
    const GpuDriverV2FrameStats f1 = driver.lastFrameStats();
    const uint32_t f1_draws = f1.uber_draws + f1.slug_draws + f1.layer_composites;
    std::printf("[Frame1] passes=%u draws=%u (uber=%u slug=%u layers=%u) slug_bytes=%zu curve_rows=%zu band_rows=%zu shaping=%zu emoji=%zu\n",
                f1.render_passes, f1_draws, f1.uber_draws, f1.slug_draws, f1.layer_composites,
                f1.slug_bytes_uploaded, f1.curve_rows_uploaded, f1.band_rows_uploaded,
                ctx.layout_cache.stats().shaping_passes, ctx.pending_emoji_draws.size());
    CHECK(f1.render_passes == 1, "Expected 1 uninterrupted UIMain render pass, got %u", f1.render_passes);
    CHECK(f1_draws <= 6, "Expected <= 6 total instanced draws, got %u", f1_draws);

    // 12. Readback 512x384 pixels from real Vulkan llvmpipe and assert every feature!
    std::vector<uint8_t> rgba;
    uint32_t rw = 0, rh = 0;
    CHECK(vk_ops.readbackTextureRGBA8(offscreen_rt, rgba, rw, rh) && rw == kWidth && rh == kHeight,
          "readbackTextureRGBA8 failed");

    auto centerOf = [&](DongNodeHandle h) {
        const RectF r = ctx.abs_boxes[h.index].border_box;
        return std::pair<int, int>{static_cast<int>(r.x + r.w * 0.5f), static_cast<int>(r.y + r.h * 0.5f)};
    };

    const auto [ax, ay] = centerOf(cell_a);
    const RgbaPx pa = samplePx(rgba, rw, rh, ax, ay);
    CHECK(nearU8(pa.r, 0x1E) && nearU8(pa.g, 0x88) && nearU8(pa.b, 0xE5),
          "cell_a mismatch: (%u,%u,%u,%u)", pa.r, pa.g, pa.b, pa.a);

    const RectF sp = ctx.abs_boxes[cell_span.index].border_box;
    const RgbaPx sp_tl = samplePx(rgba, rw, rh, static_cast<int>(sp.x + 1), static_cast<int>(sp.y + 1));
    const RgbaPx sp_tr = samplePx(rgba, rw, rh, static_cast<int>(sp.x + sp.w - 2), static_cast<int>(sp.y + 1));
    const RgbaPx sp_br = samplePx(rgba, rw, rh, static_cast<int>(sp.x + sp.w - 2), static_cast<int>(sp.y + sp.h - 2));
    const RgbaPx sp_ctr = samplePx(rgba, rw, rh, static_cast<int>(sp.x + sp.w * 0.5f), static_cast<int>(sp.y + sp.h * 0.5f));
    const RgbaPx sp_edge = samplePx(rgba, rw, rh, static_cast<int>(sp.x + sp.w * 0.5f), static_cast<int>(sp.y + 2));
    CHECK(nearU8(sp_tl.r, 0x10) && nearU8(sp_tl.g, 0x14), "cell_span TL corner should be clipped to body bg, got (%u,%u,%u)", sp_tl.r, sp_tl.g, sp_tl.b);
    CHECK(nearU8(sp_br.r, 0x10) && nearU8(sp_br.g, 0x14), "cell_span BR corner should be clipped to body bg, got (%u,%u,%u)", sp_br.r, sp_br.g, sp_br.b);
    CHECK(sp_tr.g > sp_tl.g + 25 && sp_tr.b > sp_tl.b + 20, "cell_span TR sharp corner should show teal/shadow vs bg (%u,%u,%u), got (%u,%u,%u)", sp_tl.r, sp_tl.g, sp_tl.b, sp_tr.r, sp_tr.g, sp_tr.b);
    CHECK(nearU8(sp_ctr.r, 0x26, 25) && nearU8(sp_ctr.g, 0xA6, 25) && nearU8(sp_ctr.b, 0x9A, 25),
          "cell_span center mismatch: (%u,%u,%u)", sp_ctr.r, sp_ctr.g, sp_ctr.b);
    CHECK(sp_edge.g + 20 < sp_ctr.g,
          "cell_span top edge should be darkened by inset shadow: edge=%u ctr=%u", sp_edge.g, sp_ctr.g);

    const RectF cw = ctx.abs_boxes[cell_wrap.index].border_box;
    size_t text_lit_px = 0;
    for (int y = static_cast<int>(cw.y); y < static_cast<int>(cw.y + cw.h); ++y) {
        for (int x = static_cast<int>(cw.x); x < static_cast<int>(cw.x + cw.w - 40); ++x) {
            const RgbaPx p = samplePx(rgba, rw, rh, x, y);
            if (p.r > 180 && p.g > 180 && p.b > 180) ++text_lit_px;
        }
    }
    CHECK(text_lit_px >= 120, "Expected >=120 lit English+CJK Slug text px, got %zu", text_lit_px);

    size_t emoji_lit_px = 0;
    if (!ctx.pending_emoji_draws.empty()) {
        const ColorEmojiDrawV2& ed0 = ctx.pending_emoji_draws[0];
        for (int y = static_cast<int>(ed0.y); y < static_cast<int>(ed0.y + ed0.height); ++y) {
            for (int x = static_cast<int>(ed0.x); x < static_cast<int>(ed0.x + ed0.width); ++x) {
                const RgbaPx p = samplePx(rgba, rw, rh, x, y);
                if (p.r > 180 && p.g > 140 && p.b < 140) ++emoji_lit_px;
            }
        }
    } else {
        for (int y = static_cast<int>(cw.y); y < static_cast<int>(cw.y + cw.h); ++y) {
            for (int x = static_cast<int>(cw.x); x < static_cast<int>(cw.x + cw.w); ++x) {
                const RgbaPx p = samplePx(rgba, rw, rh, x, y);
                if (p.r > 180 && p.g > 140 && p.b < 140) ++emoji_lit_px;
            }
        }
    }
    CHECK(emoji_lit_px >= 40, "Expected >=40 warm yellow emoji pixels in cell_wrap, got %zu", emoji_lit_px);

    const RectF lg_r = ctx.abs_boxes[cell_grad_lin.index].border_box;
    const RgbaPx lg_l = samplePx(rgba, rw, rh, static_cast<int>(lg_r.x + 4), static_cast<int>(lg_r.y + lg_r.h * 0.5f));
    const RgbaPx lg_rt = samplePx(rgba, rw, rh, static_cast<int>(lg_r.x + lg_r.w - 5), static_cast<int>(lg_r.y + lg_r.h * 0.5f));
    CHECK(lg_l.r > 200 && lg_l.g < 60 && lg_rt.g > 200 && lg_rt.r < 60,
          "linear gradient mismatch: L=(%u,%u,%u) R=(%u,%u,%u)", lg_l.r, lg_l.g, lg_l.b, lg_rt.r, lg_rt.g, lg_rt.b);

    const auto [rx, ry] = centerOf(rad_card);
    const RgbaPx pr = samplePx(rgba, rw, rh, rx, ry);
    CHECK(pr.r > 200 && pr.g > 200 && pr.b > 200,
          "radial gradient center mismatch: (%u,%u,%u)", pr.r, pr.g, pr.b);

    const RectF cb = ctx.abs_boxes[clip_box.index].border_box;
    const RgbaPx cb_ctr = samplePx(rgba, rw, rh, static_cast<int>(cb.x + cb.w * 0.5f), static_cast<int>(cb.y + cb.h * 0.5f));
    const RgbaPx cb_corner = samplePx(rgba, rw, rh, static_cast<int>(cb.x + 1), static_cast<int>(cb.y + 1));
    CHECK(nearU8(cb_ctr.r, 0xFF) && nearU8(cb_ctr.g, 0xD6) && nearU8(cb_ctr.b, 0x00),
          "clip_box center mismatch: (%u,%u,%u)", cb_ctr.r, cb_ctr.g, cb_ctr.b);
    CHECK(nearU8(cb_corner.r, 0x10) && nearU8(cb_corner.g, 0x14),
          "clip_box corner should be clipped to body bg, got (%u,%u,%u)", cb_corner.r, cb_corner.g, cb_corner.b);
    size_t aa_edge_px = 0;
    for (int y = static_cast<int>(cb.y); y < static_cast<int>(cb.y + 24); ++y) {
        for (int x = static_cast<int>(cb.x); x < static_cast<int>(cb.x + 24); ++x) {
            const RgbaPx p = samplePx(rgba, rw, rh, x, y);
            if (p.r > 40 && p.r < 220) ++aa_edge_px;
        }
    }
    CHECK(aa_edge_px >= 8, "Expected >=8 AA rounded-clip edge pixels, got %zu", aa_edge_px);

    const auto [mx, my] = centerOf(mut_out[0]);
    const int scrolled_my = my - static_cast<int>(ctx.abs_boxes[sticky_wrap.index].scroll_y);
    const RgbaPx pm = samplePx(rgba, rw, rh, mx, scrolled_my);
    CHECK(pm.r > 180 && pm.g < 80 && pm.b > 60,
          "mut_badge mismatch at scrolled (%d,%d): (%u,%u,%u)", mx, scrolled_my, pm.r, pm.g, pm.b);

    // 13. Clean Frame 2: 0 shaping passes, 0 B Slug upload, 0 B Emoji/ImageAtlas upload!
    ctx.emitted_layouts.clear();
    ctx.pending_emoji_draws.clear();
    ctx.text_sys.clearDirtyRanges();
    ctx.emoji_atlas.clearDirtyRange();
    dl.reset();
    pout.clear();
    painter.paint(pin, dl, &pout);
    for (const ColorEmojiDrawV2& ed : ctx.pending_emoji_draws) {
        ImageInfo ii{};
        CHECK(ctx.image_atlas.findByKey("emoji_1f600", ii), "ImageAtlas cache hit expected");
        DrawListEmitterV2 emitter(dl);
        emitter.emitImage(RectF{ed.x, ed.y, ed.width, ed.height},
                          ii.handle.id, UvRectV2{ii.u0, ii.v0, ii.u1, ii.v1},
                          0xFFFFFFFFu, CornerRadiiV2{}, true);
    }
    CHECK(ctx.image_atlas.getDirtyRange().empty(), "Frame 2 ImageAtlas must be clean");
    CHECK(ctx.emoji_atlas.getDirtyRange().empty(), "Frame 2 EmojiAtlas must be clean");
    compiler.compile(dl, stream);
    CHECK(driver.renderFrameOffscreen(stream, &ctx.text_sys.slugCache(),
                                      offscreen_rt, kWidth, kHeight, clear_col, true),
          "Frame 2 renderFrameOffscreen failed");
    const GpuDriverV2FrameStats f2 = driver.lastFrameStats();
    std::printf("[Frame2] passes=%u draws=%u (uber=%u slug=%u) slug_bytes=%zu shaping=%zu emoji_dirty=%u\n",
                f2.render_passes, f2.uber_draws + f2.slug_draws + f2.layer_composites,
                f2.uber_draws, f2.slug_draws, f2.slug_bytes_uploaded,
                ctx.layout_cache.stats().shaping_passes, ctx.emoji_atlas.getDirtyRange().rowCount());
    CHECK(ctx.layout_cache.stats().shaping_passes == 1, "Frame 2 must perform 0 new shaping passes");
    CHECK(f2.slug_bytes_uploaded == 0, "Frame 2 must upload 0 B of Slug textures");
    CHECK(f2.render_passes == 1, "Frame 2 must stay 1 single render pass");

    std::printf("[Readback] cell_a=(%u,%u,%u) span_ctr=(%u,%u,%u) span_edge_g=%u<%u text_px=%zu emoji_px=%zu grad_L=(%u,%u) grad_R=(%u,%u) rad=(%u,%u,%u) aa_px=%zu mut=(%u,%u,%u)\n",
                pa.r, pa.g, pa.b, sp_ctr.r, sp_ctr.g, sp_ctr.b, sp_edge.g, sp_ctr.g,
                text_lit_px, emoji_lit_px, lg_l.r, lg_l.g, lg_rt.r, lg_rt.g,
                pr.r, pr.g, pr.b, aa_edge_px, pm.r, pm.g, pm.b);

    // 14. Clean teardown & zero leaked Vulkan handles for low-level test.
    driver.shutdown();
    vk_ops.ops().destroy_texture(vk_ops.ops().user_data, atlas_tex);
    vk_ops.destroyOffscreenTarget(offscreen_rt);
    const VulkanOpsV2LiveCounts live = vk_ops.liveCounts();
    CHECK(live.buffers == 0 && live.textures == 0 && live.samplers == 0 &&
          live.pipelines == 0 && live.framebuffers == 0 && live.staging_buffers == 0,
          "Leaked Vulkan resources: buf=%zu tex=%zu samp=%zu pipe=%zu fb=%zu stg=%zu",
          live.buffers, live.textures, live.samplers, live.pipelines, live.framebuffers, live.staging_buffers);
    vk_ops.shutdown();
    dong_view_v2_destroy(ctx.view);

    // 15. Wave 3 SharedPaintFrontendV2 E2E on Vulkan via DongRenderContextV2:
    //     - <input type="password" value="secret"> bullet masking
    //     - Open <select> top-layer dropdown popup rendering over sibling box
    //     - CSS border-image 9-slice (MAT_NINE_SLICE) unstretched red corners, blue edges, green center!
    {
        E2EVfsData vfs_data{makeNineSliceBmp30()};
        static const DongFileSystemVTable kE2EVfsVTable = {
            &e2eVfsExists,
            &e2eVfsReadAll,
            &e2eVfsFree,
        };
        DongFileSystem e2e_vfs{&kE2EVfsVTable, &vfs_data};
        dong_platform_set_file_system(dong_platform_get(), &e2e_vfs);

        DongRenderCtxConfigV2 rcfg{};
        rcfg.backend = DONG_GPU_BACKEND_VULKAN;
        rcfg.prefer_software_device = 1;
        rcfg.enable_surface = 0;
        DongRenderContextV2* rctx = dong_render_ctx_v2_create(&rcfg);
        CHECK(rctx != nullptr, "dong_render_ctx_v2_create failed in Section 15");

        DongView* sv_view = dong_view_v2_create(420, 260);
        CHECK(dong_render_ctx_v2_attach_view(rctx, sv_view) == DONG_RESULT_OK, "attach_view failed");
        DongRenderTargetV2 srt = dong_render_ctx_v2_create_target(rctx, 420, 260);
        CHECK(srt != DONG_INVALID_RENDER_TARGET_V2, "create_target failed");

        const char* frontend_html =
            "<!DOCTYPE html><html><head><style>"
            "* { margin: 0; padding: 0; box-sizing: border-box; }"
            "body { width: 420px; height: 260px; background: #10141c; font-family: sans-serif; }"
            "#pwd { position: absolute; left: 16px; top: 16px; width: 160px; height: 34px; "
            "       background: #1b2230; color: #ffffff; font-size: 20px; padding: 4px 8px; border: 1px solid #334; }"
            "#sel { position: absolute; left: 16px; top: 64px; width: 160px; height: 32px; "
            "       background: #222a3a; color: #ffffff; font-size: 15px; }"
            "#under_sel { position: absolute; left: 16px; top: 98px; width: 160px; height: 90px; background: #ff00ff; }"
            "#nine { position: absolute; left: 220px; top: 20px; width: 160px; height: 120px; "
            "        border-style: solid; border-width: 18px; border-color: transparent; "
            "        border-image: url('vfs://ui/nine_slice_30.bmp') 10 fill stretch; }"
            "</style></head><body>"
            "<input id='pwd' type='password' value='secret'/>"
            "<select id='sel'>"
            "  <option value='a'>Alpha Option</option>"
            "  <option value='b'>Beta Option</option>"
            "  <option value='c'>Gamma Option</option>"
            "</select>"
            "<div id='under_sel'></div>"
            "<div id='nine'></div>"
            "</body></html>";

        CHECK(dong_view_v2_load_html(sv_view, sv(frontend_html)) == DONG_RESULT_OK, "load frontend_html failed");
        CHECK(dong_view_v2_layout(sv_view) == DONG_RESULT_OK, "layout frontend_html failed");

        // Click <select> at (60, 78) to open top-layer dropdown popup over #under_sel (#ff00ff)!
        CHECK(dong_view_v2_send_mouse_button(sv_view, 0, 1, 60, 78) == DONG_RESULT_OK, "select mouse down");
        CHECK(dong_view_v2_send_mouse_button(sv_view, 0, 0, 60, 78) == DONG_RESULT_OK, "select mouse up");

        DongRenderFrameStatsV2 fst{};
        CHECK(dong_render_ctx_v2_render_view(rctx, sv_view, srt, nullptr, DONG_TRUE, &fst) == DONG_RESULT_OK,
              "render frontend_html failed");

        std::vector<uint8_t> fpx(420u * 260u * 4u);
        uint32_t fw = 0, fh = 0;
        CHECK(dong_render_ctx_v2_readback_rgba(rctx, srt, fpx.data(), fpx.size(), &fw, &fh) == DONG_RESULT_OK,
              "readback frontend_html failed");

        // (15a) Password bullet masking: white bullets rendered inside #pwd [20..150, 20..46]
        size_t pwd_lit = 0;
        for (int y = 20; y < 46; ++y) {
            for (int x = 20; x < 150; ++x) {
                const RgbaPx p = samplePx(fpx, fw, fh, x, y);
                if (p.r > 180 && p.g > 180 && p.b > 180) ++pwd_lit;
            }
        }
        CHECK(pwd_lit >= 24, "Expected password bullets rendered in #pwd, got %zu lit px", pwd_lit);

        // (15b) Open <select> top-layer dropdown popup overwrites magenta #under_sel at (60, 118)!
        const RgbaPx p_popup = samplePx(fpx, fw, fh, 60, 118);
        CHECK(!(p_popup.r > 220 && p_popup.g < 30 && p_popup.b > 220),
              "Open <select> popup must occlude #under_sel (#ff00ff), got (%u,%u,%u)",
              p_popup.r, p_popup.g, p_popup.b);

        // (15c) CSS border-image 9-slice on #nine [220, 20, 160, 120] with border-width: 18px:
        //       TL corner (228, 28) = RED, Top edge (300, 28) = BLUE, Center (300, 80) = GREEN!
        const RgbaPx ns_tl = samplePx(fpx, fw, fh, 228, 28);
        const RgbaPx ns_top = samplePx(fpx, fw, fh, 300, 28);
        const RgbaPx ns_ctr = samplePx(fpx, fw, fh, 300, 80);
        CHECK(ns_tl.r > 220 && ns_tl.g < 40 && ns_tl.b < 40,
              "9-slice TL corner expected red, got (%u,%u,%u)", ns_tl.r, ns_tl.g, ns_tl.b);
        CHECK(ns_top.b > 220 && ns_top.r < 40,
              "9-slice top edge expected blue, got (%u,%u,%u)", ns_top.r, ns_top.g, ns_top.b);
        CHECK(ns_ctr.g > 190 && ns_ctr.r < 40 && ns_ctr.b < 80,
              "9-slice center expected green, got (%u,%u,%u)", ns_ctr.r, ns_ctr.g, ns_ctr.b);
        std::printf("[SharedFrontend VK] pwd_bullets_px=%zu popup_px=(%u,%u,%u) 9slice_tl=(%u,%u,%u) top=(%u,%u,%u) ctr=(%u,%u,%u)\n",
                    pwd_lit, p_popup.r, p_popup.g, p_popup.b,
                    ns_tl.r, ns_tl.g, ns_tl.b, ns_top.r, ns_top.g, ns_top.b, ns_ctr.r, ns_ctr.g, ns_ctr.b);

        dong_render_ctx_v2_destroy_target(rctx, srt);
        dong_render_ctx_v2_detach_view(rctx, sv_view);
        dong_view_v2_destroy(sv_view);
        dong_render_ctx_v2_destroy(rctx);
        dong_platform_reset();
    }

    std::printf("PASS: test_dong_v2_e2e_vk (all DoD invariants + live Vulkan readback + SharedPaintFrontendV2 verified)\n");
    return 0;
}
