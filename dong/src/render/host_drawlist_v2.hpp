#pragma once

#include "../../include/dong_drawlist_v2.h"
#include "bezier_glyph_rasterizer.hpp"
#include "font_face_registry.hpp"
#include "font_resolver_v2.hpp"
#include "painter_v2.hpp"
#include "render_ir_v2.hpp"
#include "stacking_context_v2.hpp"
#include "text_layout_core_v2.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct DongView;

namespace dong::core {
class DongViewV2;
}

namespace dong::render::v2 {

class HostDrawListContextV2 {
public:
    HostDrawListContextV2();
    ~HostDrawListContextV2();

    HostDrawListContextV2(const HostDrawListContextV2&) = delete;
    HostDrawListContextV2& operator=(const HostDrawListContextV2&) = delete;

    DongResult setTextProvider(const DongHostTextProviderV2* provider);
    DongResult registerMemoryFont(const char* family,
                                  int32_t weight,
                                  int32_t italic,
                                  const uint8_t* data,
                                  size_t len);

    DongResult attachView(DongView* view);
    DongResult detachView(DongView* view);
    DongResult buildDrawList(DongView* view, DongDrawListV2* out_list);
    DongResult getDrawList(const DongView* view, DongDrawListV2* out_list) const;
    void invalidateView(DongView* view);

    bool getTextureInfo(uint32_t image_id, DongDrawTextureInfoV2* out_info) const;
    void setExternalImageDimensions(uint32_t image_id, uint32_t width, uint32_t height);
    const char* getFontPath(uint32_t font_id) const;

    bool rasterizeGlyph(uint32_t font_id,
                        uint32_t glyph_id,
                        float px_size,
                        uint8_t* out_pixels,
                        uint32_t out_capacity,
                        DongGlyphBitmapInfoV2* out_info);

    DongResult getStats(DongHostContextStatsV2* out_stats) const;

    FontFaceRegistry& fontRegistry() noexcept { return font_registry_; }
    FontResolverV2& fontResolver() noexcept { return font_resolver_; }

private:
    struct FontSlot {
        std::string key;       // File path, "mem://...", or "host://<family>:<weight>:<italic>"
        uint32_t face_index = 0u;
        bool is_host_provider = false;
        std::string host_family;
        int32_t host_weight = 400;
        int32_t host_italic = 0;
        std::shared_ptr<const FontFaceEntry> face;
    };

    struct TextureSlot {
        uint32_t image_id = 0u;
        std::string source_path;
        uint32_t width = 0u;
        uint32_t height = 0u;
        std::vector<uint8_t> rgba_pixels; // Straight RGBA8 for host upload when decoded locally
    };

    struct PendingTextRun {
        float font_size = 16.0f;
        float baseline_x = 0.0f;
        float baseline_y = 0.0f;
        uint32_t color_rgba8 = 0x000000FFu;
        uint32_t glyph_offset = 0u;
        uint32_t glyph_count = 0u;
    };

    struct ViewDrawState {
        ParagraphLayoutCache text_cache{512u, 256u};
        std::unordered_map<uint32_t, std::pair<uint64_t, float>> text_node_keys;
        std::unordered_map<uint32_t, float> text_baseline_by_slot;
        DisplayListV2 display_list;
        std::vector<PendingTextRun> pending_text_runs;
        std::vector<DongDrawGlyphV2> staged_glyphs;
        std::vector<DongDrawCmdV2> commands;
        std::vector<DongDrawGlyphV2> glyphs;
        std::vector<DongDrawGradientStopV2> stops;
        uint32_t viewport_w = 0u;
        uint32_t viewport_h = 0u;
        uint64_t synced_font_faces_epoch = UINT64_MAX;
    };

    void syncViewFontFaces(DongView* view, ViewDrawState& vstate);

    uint32_t internFontFace(const std::string& path, uint32_t face_index);
    uint32_t internHostFont(std::string_view family, int32_t weight, int32_t italic);
    uint32_t resolveFontId(const dom::ComputedStyleCore& st, const dom::AtomTable& atoms);
    uint32_t ensureDefaultFontId();

    uint32_t loadOrInternImage(DongView* view, std::string_view raw_url,
                               uint32_t& out_w, uint32_t& out_h);

    static bool textShaperCallback(void* user_data,
                                   std::string_view utf8_slice,
                                   const FontRequestParams& params,
                                   std::vector<ShapedGlyphV2>& out_glyphs);

    static void measureCallback(void* user_data,
                                DongView* view,
                                DongNodeHandle node,
                                float known_w,
                                float known_h,
                                float avail_w,
                                float avail_h,
                                uint32_t w_kind,
                                uint32_t h_kind,
                                float* out_width,
                                float* out_height);
    static float baselineCallback(void* user_data,
                                  DongView* view,
                                  DongNodeHandle node,
                                  float measured_w,
                                  float measured_h);

    void lowerDisplayList(const DisplayListV2& dl,
                          const ViewDrawState& vstate,
                          std::vector<DongDrawCmdV2>& out_cmds,
                          std::vector<DongDrawGlyphV2>& out_glyphs,
                          std::vector<DongDrawGradientStopV2>& out_stops) const;

    void emitCanvasBackground(const dong::core::DongViewV2& view_impl,
                              uint32_t vp_w,
                              uint32_t vp_h,
                              DrawListEmitterV2& emitter) const;
    void emitSceneGraph(const dong::core::DongViewV2& view_impl,
                        ViewDrawState& vstate,
                        DrawListEmitterV2& emitter);
    void emitDirectDrawQuads(const dong::core::DongViewV2& view_impl,
                             DrawListEmitterV2& emitter) const;
    void emitDirectDrawTexts(const dong::core::DongViewV2& view_impl,
                             ViewDrawState& vstate,
                             DrawListEmitterV2& emitter);

    void stageParagraphTextRun(ViewDrawState& vstate,
                               const ParagraphLayout& layout,
                               const PositionedGlyphRun& run,
                               float origin_x,
                               float origin_y,
                               uint32_t& out_run_id,
                               RectF& out_bounds);

    FontFaceRegistry font_registry_;
    FontResolverV2 font_resolver_;
    DongHostTextProviderV2 text_provider_{};
    bool has_text_provider_ = false;

    std::vector<FontSlot> font_slots_; // 1-based (index 0 unused)
    std::unordered_map<std::string, uint32_t> font_key_to_id_;
    uint32_t default_font_id_ = 0u;

    std::vector<TextureSlot> texture_slots_; // 1-based (index 0 unused)
    std::unordered_map<std::string, uint32_t> image_key_to_id_;
    std::unordered_set<std::string> loaded_font_faces_;

    std::unordered_map<const DongView*, std::unique_ptr<ViewDrawState>> view_states_;
    PainterV2 painter_;
    StackingContextBuilderV2 stacking_builder_;
    uint32_t last_cmd_count_ = 0u;
    uint32_t last_glyph_count_ = 0u;
};

} // namespace dong::render::v2
