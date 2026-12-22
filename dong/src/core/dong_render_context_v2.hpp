#pragma once

#include "../../backends/gpu/gpu_driver_v2.hpp"
#include "../../include/dong_render_v2.h"
#include "../render/color_emoji_atlas_v2.hpp"
#include "../render/font_resolver_v2.hpp"
#include "../render/image_atlas_v2.hpp"
#include "../render/painter_v2.hpp"
#include "../render/render_ir_v2.hpp"
#include "../render/slug/slug_text_system_v2.hpp"
#include "../render/text_layout_core_v2.hpp"
#include "dong_runtime_v2.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#if defined(DONG_ENABLE_VULKAN)
#include "../../backends/gpu/dong_gpu_vk_ops_v2.hpp"
#endif

namespace dong::core {

// Process-safe, multi-view-shared v2 rendering context.
// One DongRenderContextV2 owns a single GPU driver/device, FontResolverV2,
// SlugTextSystemV2 (FontFaceRegistry + SlugCacheV2), ColorEmojiAtlasV2,
// ImageAtlasV2, PainterV2, BatchCompilerV2, and DisplayListV2/GPUCommandStreamV2
// scratch buffers — shared across arbitrarily many DongView instances.
class DongRenderContextV2Impl {
public:
    DongRenderContextV2Impl();
    ~DongRenderContextV2Impl();

    DongRenderContextV2Impl(const DongRenderContextV2Impl&) = delete;
    DongRenderContextV2Impl& operator=(const DongRenderContextV2Impl&) = delete;

    bool initVulkan(const DongRenderCtxVulkanConfigV2* config);
    void shutdown();

    bool isInitialized() const noexcept { return initialized_; }
    const char* deviceName() const noexcept;
    void* vulkanOpsRaw() noexcept;

    DongResult attachView(DongView* view);
    DongResult detachView(DongView* view);

    DongRenderTargetV2 createTarget(uint32_t width, uint32_t height, bool enable_mipmaps = false);
    void destroyTarget(DongRenderTargetV2 target);

    DongResult renderView(DongView* view,
                          DongRenderTargetV2 target,
                          const float clear_rgba[4],
                          bool clear,
                          DongRenderFrameStatsV2* out_stats);

    DongResult readbackRgba(DongRenderTargetV2 target,
                            uint8_t* out_rgba,
                            size_t capacity_bytes,
                            uint32_t* out_width,
                            uint32_t* out_height);

    DongResult saveBmp(DongRenderTargetV2 target, const char* path);
    DongResult savePng(DongRenderTargetV2 target, const char* path);

private:
    struct VideoGpuEntry {
        uint32_t video_id = 0;
        gpu_backend::v2::DongGpuHandleV2 planes[3] = {
            gpu_backend::v2::kInvalidGpuHandleV2,
            gpu_backend::v2::kInvalidGpuHandleV2,
            gpu_backend::v2::kInvalidGpuHandleV2,
        };
        uint32_t width = 0;
        uint32_t height = 0;
        DongVideoPlaneFormat format = DONG_VIDEO_FORMAT_UNKNOWN;
        uint64_t uploaded_serial = 0;
    };

    struct ViewRenderState {
        render::ParagraphLayoutCache text_cache;
        std::unordered_map<uint32_t, uint64_t> text_hash_by_slot;
        std::unordered_map<uint32_t, float> text_avail_by_slot;
        std::unordered_map<uint32_t, float> text_baseline_by_slot;
        std::unordered_map<uint32_t, VideoGpuEntry> video_gpu_by_slot;
        uint64_t synced_font_faces_epoch = UINT64_MAX;
    };

    struct TargetEntry {
        uint32_t width = 0;
        uint32_t height = 0;
    };

    struct StandaloneTexEntry {
        gpu_backend::v2::DongGpuHandleV2 gpu_handle = gpu_backend::v2::kInvalidGpuHandleV2;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t resource_id = 0;
    };

    struct PendingStandaloneUpload {
        uint32_t resource_id = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<uint8_t> premul_rgba;
    };

    struct FontKey {
        std::string family;
        uint16_t weight = 400;
        bool italic = false;
        bool operator==(const FontKey& o) const noexcept {
            return weight == o.weight && italic == o.italic && family == o.family;
        }
    };

    struct FontKeyHash {
        size_t operator()(const FontKey& k) const noexcept;
    };

    struct PaintFrameCtx {
        DongRenderContextV2Impl* self = nullptr;
        DongView* view = nullptr;
        ViewRenderState* view_state = nullptr;
        uint32_t emoji_draws = 0;
        uint32_t image_draws = 0;
        std::vector<render::slug::ColorEmojiDrawV2> node_emojis;
    };

    static constexpr uint32_t kEmojiAtlasResourceId = 1u;
    static constexpr uint32_t kImageAtlasResourceId = 2u;
    static constexpr uint32_t kFirstStandaloneResourceId = 3u;

    void initFonts();
    void syncViewFontFaces(DongView* view, ViewRenderState& vstate);
    render::FontHandle resolveFontHandle(const dom::ComputedStyleCore& style,
                                         const dom::AtomTable& atoms);
    bool loadOrLookupImage(DongView* view,
                           std::string_view raw_url,
                           render::ImageInfo& out_info,
                           uint32_t& out_resource_id);
    void flushPendingAtlasAndImageUploads();
    void uploadViewVideoFrames(DongView* view, ViewRenderState& vstate);
    void destroyVideoGpuEntry(VideoGpuEntry& entry);
    void emitCanvasBackground(const DongViewV2& view_impl,
                              uint32_t vp_w,
                              uint32_t vp_h,
                              render::v2::DrawListEmitterV2& emitter);
    void emitSceneNodes(const DongViewV2& view_impl,
                        render::v2::DrawListEmitterV2& emitter);
    void emitDirectDrawQuads(const DongViewV2& view_impl,
                             render::v2::DrawListEmitterV2& emitter);
    void emitDirectDrawTexts(const DongViewV2& view_impl,
                             render::v2::DrawListEmitterV2& emitter);

    static void measureTrampoline(void* user_data,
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
    static float baselineTrampoline(void* user_data,
                                    DongView* view,
                                    DongNodeHandle node,
                                    float measured_w,
                                    float measured_h);

    static bool layoutLookupCb(void* ctx,
                               DongNodeHandle node,
                               render::v2::LayoutBoxV2& out_box);
    static bool resolveImageCb(void* ctx,
                               DongNodeHandle node,
                               const dom::ComputedStyleCore& style,
                               render::v2::ImageMetaV2& out_image);
    static bool resolveVideoCb(void* ctx,
                               DongNodeHandle node,
                               const dom::ComputedStyleCore& style,
                               const render::v2::LayoutBoxV2& box,
                               render::v2::VideoMetaV2& out_video);
    static void emitTopLayerCb(void* ctx, render::v2::DrawListEmitterV2& emitter);
    static bool resolveVideoPlanesCb(void* user_data,
                                     uint32_t video_id,
                                     gpu_backend::v2::DongGpuHandleV2 out_planes[3]);
    static bool textHashLookupCb(void* ctx,
                                 DongNodeHandle node,
                                 uint64_t& out_hash,
                                 float& out_avail_w);
    static bool resolveGlyphsCb(void* ctx,
                                const render::ParagraphLayout& layout,
                                const render::PositionedGlyphRun& run,
                                float origin_x,
                                float origin_y,
                                uint32_t& out_font_atlas_id,
                                std::vector<DongSlugGlyphInstanceV2>& out_instances);
    static void emitTextExtrasCb(void* ctx,
                                 DongNodeHandle text_node,
                                 const render::ParagraphLayout& layout,
                                 float origin_x,
                                 float origin_y,
                                 render::v2::DrawListEmitterV2& emitter);
    static void emitElementExtrasCb(void* ctx,
                                    DongNodeHandle elem_node,
                                    const dom::ElementData& elem,
                                    const dom::ComputedStyleCore& style,
                                    const render::v2::LayoutBoxV2& box,
                                    render::v2::RectF shifted_bounds,
                                    render::v2::DrawListEmitterV2& emitter);
    static gpu_backend::v2::DongGpuHandleV2 resolveTextureCb(void* user_data,
                                                             uint32_t resource_id);

#if defined(DONG_ENABLE_VULKAN)
    std::unique_ptr<gpu_backend::v2::VulkanOpsV2> vk_ops_;
#endif
    gpu_backend::v2::DongGpuOpsV2 ops_{};
    gpu_backend::v2::GpuDriverV2 driver_;
    bool initialized_ = false;
    uint64_t frame_counter_ = 0;

    // Shared font / text / emoji / image caches
    render::slug::SlugTextSystemV2 slug_text_;
    render::FontResolverV2 font_resolver_;
    render::FontHandle default_font_handle_ = render::kInvalidFontHandle;
    std::unordered_map<FontKey, render::FontHandle, FontKeyHash> font_handle_cache_;
    std::unordered_map<std::string, uint8_t> loaded_font_faces_;

    render::ColorEmojiAtlasV2 emoji_atlas_;
    render::ImageAtlasV2 image_atlas_;
    gpu_backend::v2::DongGpuHandleV2 emoji_atlas_tex_ = gpu_backend::v2::kInvalidGpuHandleV2;
    uint64_t emoji_atlas_uploaded_epoch_ = 0;
    gpu_backend::v2::DongGpuHandleV2 image_atlas_tex_ = gpu_backend::v2::kInvalidGpuHandleV2;
    uint64_t image_atlas_uploaded_epoch_ = 0;

    std::unordered_map<uint64_t, StandaloneTexEntry> standalone_by_img_;
    std::unordered_map<uint32_t, gpu_backend::v2::DongGpuHandleV2> res_id_to_gpu_tex_;
    struct VideoPlanesRecord {
        gpu_backend::v2::DongGpuHandleV2 planes[3] = {
            gpu_backend::v2::kInvalidGpuHandleV2,
            gpu_backend::v2::kInvalidGpuHandleV2,
            gpu_backend::v2::kInvalidGpuHandleV2,
        };
    };
    std::unordered_map<uint32_t, VideoPlanesRecord> video_id_to_planes_;
    uint32_t next_video_id_ = 1u;
    std::unordered_map<std::string, uint8_t> missing_image_cache_;
    std::vector<PendingStandaloneUpload> pending_standalone_uploads_;
    uint32_t next_standalone_res_id_ = kFirstStandaloneResourceId;

    static constexpr uint32_t kEmojiAtlasWidth = 1024u;
    static constexpr uint32_t kEmojiAtlasHeight = 1024u;
    static constexpr uint32_t kImageAtlasWidth = 2048u;
    static constexpr uint32_t kImageAtlasHeight = 2048u;

    // Shared paint / batch scratch buffers
    render::v2::PainterV2 painter_;
    render::v2::RenderBatchCompilerV2 batch_compiler_;
    render::v2::DisplayListV2 display_list_;
    render::v2::GPUCommandStreamV2 gpu_stream_;
    std::vector<uint8_t> upload_row_scratch_;
    std::vector<uint8_t> readback_scratch_;

    // Targets and per-view caches
    std::unordered_map<DongRenderTargetV2, TargetEntry> targets_;
    std::unordered_map<DongView*, ViewRenderState> view_states_;
};

} // namespace dong::core

struct DongRenderContextV2 {
    dong::core::DongRenderContextV2Impl impl;
};
