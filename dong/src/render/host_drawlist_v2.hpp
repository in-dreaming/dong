#pragma once

#include "../../include/dong_drawlist_v2.h"
#include "bezier_glyph_rasterizer.hpp"
#include "font_face_registry.hpp"
#include "font_resolver_v2.hpp"
#include "painter_v2.hpp"
#include "render_ir_v2.hpp"
#include "shared_paint_frontend_v2.hpp"
#include "text_layout_core_v2.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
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
    static constexpr size_t kDefaultMaxTextureBytes = 64u * 1024u * 1024u;
    static constexpr size_t kDefaultMaxTextureSlots = 256u;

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
    void clearMemoryFonts();

    DongResult attachView(DongView* view);
    DongResult detachView(DongView* view);
    DongResult buildDrawList(DongView* view, DongDrawListV2* out_list);
    DongResult getDrawList(const DongView* view, DongDrawListV2* out_list) const;
    void invalidateView(DongView* view);

    bool getTextureInfo(uint32_t image_id, DongDrawTextureInfoV2* out_info) const;
    void setExternalImageDimensions(uint32_t image_id, uint32_t width, uint32_t height);
    const char* getFontPath(uint32_t font_id) const;

    // Configure bounded LRU texture cache limits (CPU RGBA8 bytes & slot count).
    void setTextureCacheLimits(size_t max_bytes, size_t max_slots) noexcept;
    size_t textureBytesUsed() const noexcept { return texture_bytes_used_; }
    size_t liveTextureCount() const noexcept { return live_texture_count_; }

    bool rasterizeGlyph(uint32_t font_id,
                        uint32_t glyph_id,
                        float px_size,
                        uint8_t* out_pixels,
                        uint32_t out_capacity,
                        DongGlyphBitmapInfoV2* out_info);

    DongResult getStats(DongHostContextStatsV2* out_stats) const;

    FontFaceRegistry& fontRegistry() noexcept { return font_registry_; }
    FontResolverV2& fontResolver() noexcept { return *font_resolver_; }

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
        bool alive = false;
        std::string source_path;
        uint32_t width = 0u;
        uint32_t height = 0u;
        std::vector<uint8_t> rgba_pixels; // Straight RGBA8 for host upload when decoded locally
        uint64_t last_used_tick = 0u;
        uint64_t last_frame_id = 0u;
    };

    struct PendingTextRun {
        float font_size = 16.0f;
        float baseline_x = 0.0f;
        float baseline_y = 0.0f;
        uint32_t color_rgba8 = 0x000000FFu;
        uint32_t glyph_offset = 0u;
        uint32_t glyph_count = 0u;
        uint32_t shadow_offset = 0u;
        uint32_t shadow_count = 0u;
    };

    struct ViewDrawState {
        SharedViewTextState text_state;
        DisplayListV2 display_list;
        std::vector<PendingTextRun> pending_text_runs;
        std::vector<uint32_t> shadow_run_refs;
        std::vector<uint32_t> staged_shadow_queue;
        std::vector<DongDrawGlyphV2> staged_glyphs;
        std::unordered_map<size_t, DirectDrawItemMeta> direct_draw_meta;
        std::vector<DongDrawCmdV2> commands;
        std::vector<DongDrawGlyphV2> glyphs;
        std::vector<DongDrawGradientStopV2> stops;
        uint32_t viewport_w = 0u;
        uint32_t viewport_h = 0u;
        uint64_t synced_font_faces_epoch = UINT64_MAX;
    };

    SharedPaintBackend makeBackend(DongView* view, ViewDrawState* vstate);

    void syncViewFontFaces(DongView* view, ViewDrawState& vstate);

    uint32_t internFontFace(const std::string& path, uint32_t face_index);
    uint32_t internHostFont(std::string_view family, int32_t weight, int32_t italic);
    uint32_t resolveFontId(const dom::ComputedStyleCore& st, const dom::AtomTable& atoms);
    uint32_t resolveFontIdByFamily(std::string_view family, uint16_t weight, bool italic);
    uint32_t ensureDefaultFontId();

    uint32_t loadOrInternImage(DongView* view, std::string_view raw_url,
                               uint32_t& out_w, uint32_t& out_h);
    void evictTexturesIfNeeded(size_t incoming_bytes);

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

    void stageParagraphTextRun(ViewDrawState& vstate,
                               const ParagraphLayout& layout,
                               const PositionedGlyphRun& run,
                               float origin_x,
                               float origin_y,
                               uint32_t& out_run_id,
                               RectF& out_bounds);

    FontFaceRegistry font_registry_;
    std::optional<FontResolverV2> font_resolver_;
    DongHostTextProviderV2 text_provider_{};
    bool has_text_provider_ = false;

    std::vector<FontSlot> font_slots_; // 1-based (index 0 unused)
    std::unordered_map<std::string, uint32_t> font_key_to_id_;
    uint32_t default_font_id_ = 0u;

    std::vector<TextureSlot> texture_slots_; // 1-based (index 0 unused)
    std::vector<uint32_t> free_texture_slots_;
    std::unordered_map<std::string, uint32_t> image_key_to_id_;
    size_t max_texture_bytes_ = kDefaultMaxTextureBytes;
    size_t max_texture_slots_ = kDefaultMaxTextureSlots;
    size_t texture_bytes_used_ = 0u;
    size_t live_texture_count_ = 0u;
    uint64_t texture_use_tick_ = 0u;
    uint64_t current_frame_id_ = 0u;

    std::unordered_set<std::string> loaded_font_faces_;

    std::unordered_map<const DongView*, std::unique_ptr<ViewDrawState>> view_states_;
    PainterV2 painter_;
    uint32_t last_cmd_count_ = 0u;
    uint32_t last_glyph_count_ = 0u;
};

void clearHostContextMemoryFonts(DongHostContextV2* ctx);

} // namespace dong::render::v2
