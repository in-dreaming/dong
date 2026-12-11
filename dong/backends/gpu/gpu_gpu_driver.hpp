#pragma once

#include "dong_gpu_driver.h"
#include "dong_image_atlas.h"
#include "dong_ui_graph.h"
#include "gpu_gpu_driver_execute_dispatch.hpp"
#include "gpu_image_atlas.hpp"
#include "gpu_pipeline_registry.hpp"
#include "gpu_resource_manager.hpp"
#include "gpu_upload_queue.hpp"

#include "../../src/render/glyph_atlas.hpp"
#include "../../src/render/resource_manager.hpp"
#include "../../src/render/text_renderer_selector.hpp"
#include "../../src/render/slug/slug_font_cache.hpp"

#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct DongImageAtlas;

namespace dong::gpu_backend {

class ExecuteDispatcher;

#ifdef DONG_HAS_IN_DREAMING_GPU
// Dong's UI pipeline stores/produces already display-ready (gamma-encoded) colors, not linear
// light values. Configuring the swapchain with an _SRGB surface format would make the GPU's
// render-output stage re-apply a linear->sRGB encode on every write, double-gamma-correcting the
// already-encoded UI colors into a washed-out/hazy image. Surfaces are queried for their
// "preferred" format, which on many platforms defaults to an _SRGB variant, so callers must
// strip it back to the plain UNORM equivalent before using it to configure the surface/swapchain.
inline GpuFormat stripSrgbFormat(GpuFormat fmt) {
    switch (fmt) {
        case GPU_FORMAT_RGBA8_UNORM_SRGB: return GPU_FORMAT_RGBA8_UNORM;
        case GPU_FORMAT_BGRA8_UNORM_SRGB: return GPU_FORMAT_BGRA8_UNORM;
        default: return fmt;
    }
}

struct ExternalImageGpu {
    bool is_yuv = false;
    DongGPUTexture texture = nullptr;
    DongGPUTexture tex_y = nullptr;
    DongGPUTexture tex_u = nullptr;
    DongGPUTexture tex_v = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct ImageAtlasEntryGpu {
    DongAtlasEntry entry{};
    uint32_t width = 0;
    uint32_t height = 0;
};

struct ResolvedFrameImage {
    bool resolved = false;
    bool ready = false;
    bool is_external = false;
    const ExternalImageGpu* external = nullptr;
    ImageAtlasEntryGpu atlas_entry{};
    DongGPUTexture atlas_texture = nullptr;
};

struct PooledLayerTexture {
    DongGPUTexture texture = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t cached_content_w = 0;
    uint32_t cached_content_h = 0;
    uint64_t cached_layer_id = 0;
    bool cache_valid = false;
    bool in_use_this_frame = false;
    uint64_t last_used_frame = 0;
    GpuResourceState resource_state = GPU_RESOURCE_STATE_COMMON;
};

struct IsolatedLayerPassPayload {
    GpuGPUDriverImpl* impl = nullptr;
    const dong::render::GPUCommandList* list = nullptr;
    size_t plan_index = 0;
};

struct UiMainPassPayload {
    GpuGPUDriverImpl* impl = nullptr;
    const DongUiPassBundle* bundle = nullptr;
    bool consumed = false;
};

struct BlitPassPayload {
    GpuGPUDriverImpl* impl = nullptr;
    DongGPUTexture intermediate = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
};
#endif

class GpuGPUDriverImpl {
public:
    GpuGPUDriverImpl();
    ~GpuGPUDriverImpl();

    bool initialize();
    void shutdown();

    int beginFrame();
    int endFrame();
    int execute(const void* command_list);
    void prepareResources(const void* command_list);

    int beginFrameOffscreen(DongGPUTexture target, uint32_t width, uint32_t height);
    int endFrameOffscreen();

    DongGPUDriver* apiDriver() { return &api_driver_; }
    DongUiGraphContext* uiGraph() { return &ui_graph_; }
    void* nativeDevice() const { return gpu_device_; }

    void setExternalSwapchain(void* surface, void* queue, int owns_surface);
    void setExternalWindow(void* window);
    void setResourceRoot(const char* root);

#ifdef DONG_HAS_IN_DREAMING_GPU
    GpuResourceManager& resources() { return resources_; }
    PipelineRegistry& pipelines() { return *pipeline_registry_; }
    GpuUploadQueue& uploadQueue() { return upload_queue_; }
    ExecuteDispatcher& dispatcher() { return *execute_dispatcher_; }
    GpuOffscreenState& offscreen() { return offscreen_; }
    DongImageAtlas* imageAtlas() { return image_atlas_; }
    render::ResourceManager& imageResourceManager() { return image_resource_manager_; }

    bool ensureImageInAtlas(const std::string& src, ImageAtlasEntryGpu& out_entry);
    const ResolvedFrameImage* resolveFrameImage(const render::GPUCommandList& list, render::ImageId image_id);
    render::GlyphAtlas* glyphAtlasForFontSize(float font_size);
    render::slug::SlugFontCache* activeSlugFontCache();
    void reapRetiredGpuResources();
    void prepareResourcesImpl(const void* command_list);
    void prepareSlugResources(const render::GPUCommandList& commands);
    void uploadSlugTextures();
    void drawTextSlug(GpuExecuteContext& ctx, const render::GPUCommandList& list, const render::TextPayload& text);
    render::TextRendererSelector& textRendererSelector() { return text_renderer_selector_; }
    void flushUploadPass(GpuGraphPassContext* ctx);
    void executeUiMainPass(GpuGraphPassContext* ctx, const DongUiPassBundle* bundle);
    void executeIsolatedLayerPass(GpuGraphPassContext* ctx, const render::GPUCommandList* list, size_t plan_index);
    UiMainPassPayload* allocUiMainPassPayload(const DongUiPassBundle* bundle);
    void clearFrameGraphPayloads();

    void registerIsolatedLayerPasses(GpuGraph graph, const render::GPUCommandList& list,
                                     std::vector<GpuGraphResource>& out_top_level_reads);

    DongGPUBuffer uberInstanceBuffer() const { return uber_instance_buffer_; }
    bool uploadUberInstancePool(const render::GPUCommandList& list);

    bool blitTextureRect(GpuRenderPassEncoder pass, DongGPUTexture texture,
                         float dst_x, float dst_y, float dst_w, float dst_h,
                         float viewport_w, float viewport_h, float opacity,
                         bool use_present_pipeline);

    bool updateExternalImageRGBA(const std::string& key, const uint8_t* rgba, uint32_t width, uint32_t height,
                                 uint32_t stride_bytes);
    bool updateExternalImageYUV420P(const std::string& key, const uint8_t* plane_y, uint32_t stride_y,
                                    const uint8_t* plane_u, uint32_t stride_u, const uint8_t* plane_v,
                                    uint32_t stride_v, uint32_t width, uint32_t height);
    const ExternalImageGpu* findExternalImage(const std::string& key) const;
    void syncSurfaceToWindow();
    void queryFramebufferSize(uint32_t& out_w, uint32_t& out_h) const;
    bool ensureIntermediateTexture(uint32_t width, uint32_t height);
    void executeSwapchainBlitPass(GpuGraphPassContext* ctx, DongGPUTexture intermediate, uint32_t width,
                                  uint32_t height);
    bool shouldDumpThisFrame(uint64_t* out_frame_index);
    void maybeDumpWindowFrame(uint32_t width, uint32_t height, uint64_t frame_index);
    void maybeDumpBackbuffer(GpuSurfaceTexture backbuffer, uint32_t width, uint32_t height, uint64_t frame_index);
#endif

private:
#ifdef DONG_HAS_IN_DREAMING_GPU
    size_t acquireLayerPoolSlot(uint64_t layer_id, uint32_t width, uint32_t height,
                                uint32_t max_tex_size, bool want_cache_reuse, bool& out_reused_cache);
    void pruneLayerTexturePool();
    void destroyExternalImageSlot(ExternalImageGpu& slot);
#endif

    DongGPUDriver api_driver_{};
    std::unique_ptr<PipelineRegistry> pipeline_registry_;
    std::unique_ptr<ExecuteDispatcher> execute_dispatcher_;
    DongUiGraphContext ui_graph_{};
    GpuResourceManager resources_;
    GpuUploadQueue upload_queue_;
    render::ResourceManager image_resource_manager_;
    int initialized_ = 0;

#ifdef DONG_HAS_IN_DREAMING_GPU
    void* gpu_device_ = nullptr;
    void* gpu_window_ = nullptr;
    void* gpu_surface_ = nullptr;
    void* gpu_queue_ = nullptr;
    int owns_external_surface_ = 0;
    int owns_platform_ = 0;
    // Whether *this driver* created gpu_device_/gpu_window_ itself (and must destroy them), as
    // opposed to receiving them from the host via setExternalDevice()/setExternalWindow() (where
    // the host retains ownership unless it explicitly opts in via owns_external_device).
    int owns_gpu_device_ = 0;
    int owns_gpu_window_ = 0;
    int owns_gpu_surface_ = 0;
    void* gtc_ctx_ = nullptr;
    GpuFormat swapchain_format_ = GPU_FORMAT_RGBA8_UNORM;
    GpuFormat render_format_ = GPU_FORMAT_RGBA8_UNORM;

    GpuOffscreenState offscreen_{};
    DongGPUTexture intermediate_texture_ = nullptr;
    uint32_t intermediate_width_ = 0;
    uint32_t intermediate_height_ = 0;
    DongImageAtlas* image_atlas_ = nullptr;
    bool use_global_shared_glyph_atlas_ = false;
    std::vector<std::unique_ptr<render::GlyphAtlas>> glyph_atlas_tiers_;
    std::unique_ptr<render::slug::SlugFontCache> slug_font_cache_;
    const render::slug::SlugFontCache* last_slug_cache_ptr_ = nullptr;
    render::TextRendererSelector text_renderer_selector_;
    DongGPUTexture slug_curve_texture_ = nullptr;
    DongGPUTexture slug_band_texture_ = nullptr;
    uint32_t slug_curve_texture_height_ = 0;
    uint32_t slug_band_texture_height_ = 0;
    uint32_t slug_curve_uploaded_rows_ = 0;
    uint32_t slug_band_uploaded_rows_ = 0;
    // Bump-allocated persistent per-frame vertex buffer for Slug text draws.
    DongGPUBuffer slug_vertex_buffer_ = nullptr;
    uint32_t slug_vertex_buffer_capacity_ = 0;
    uint32_t slug_vertex_write_offset_ = 0;

    struct RetiredBuffer {
        DongGPUBuffer buffer = nullptr;
        uint64_t retired_at_execute = 0;
    };
    struct RetiredTexture {
        DongGPUTexture texture = nullptr;
        uint64_t retired_at_execute = 0;
    };
    std::vector<RetiredBuffer> retired_slug_vertex_buffers_;
    std::vector<RetiredTexture> retired_slug_textures_;
    std::vector<float> slug_band_upload_scratch_;

    // Growable persistent per-frame GPU instance buffer for UberQuadBatch (48-byte UberQuadInstance stride).
    DongGPUBuffer uber_instance_buffer_ = nullptr;
    uint32_t uber_instance_buffer_capacity_ = 0;
    std::vector<RetiredBuffer> retired_uber_instance_buffers_;
    uint64_t execute_counter_ = 0;

    // Pooled offscreen render targets for BeginIsolatedLayer/EndIsolatedLayer (G2).
    std::vector<PooledLayerTexture> layer_texture_pool_;
    std::vector<IsolatedLayerPlan> active_frame_layers_;
    std::unordered_map<size_t, const IsolatedLayerPlan*> active_layer_by_begin_cmd_;
    std::deque<IsolatedLayerPassPayload> active_layer_payloads_;
    std::deque<UiMainPassPayload> active_ui_main_payloads_;
    std::deque<BlitPassPayload> active_blit_payloads_;

    std::unordered_map<std::string, ImageAtlasEntryGpu> image_atlas_entries_;
    std::unordered_map<std::string, ExternalImageGpu> external_images_;
    // Per-frame O(1) ImageId -> resolved texture lookup table populated in prepareResourcesImpl.
    std::vector<ResolvedFrameImage> frame_images_;
    const render::GPUCommandList* prepared_command_list_ = nullptr;
    std::string resource_root_;
    uint64_t frame_index_ = 0;
    bool frame_began_ = false;
    uint64_t dump_frame_counter_ = 0;
#endif
};

GpuGPUDriverImpl* gpu_driver_impl(DongGPUDriver* driver);

} // namespace dong::gpu_backend
