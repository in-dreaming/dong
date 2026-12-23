#include "dong_gpu_mtl_ops_v2.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <unordered_map>

#if defined(__APPLE__) && !defined(__wasm__)

#import <Foundation/Foundation.h>
#import <IOSurface/IOSurfaceRef.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <TargetConditionals.h>
#include <dispatch/dispatch.h>

#if __has_feature(objc_arc)
    #define DONG_MTL_RELEASE(obj) do { (obj) = nil; } while (0)
    #define DONG_MTL_BRIDGE_VOID(obj) ((__bridge void*)(obj))
    #define DONG_MTL_BRIDGE_ID(type, ptr) ((__bridge type)(ptr))
    #define DONG_MTL_AUTORELEASEPOOL_BEGIN @autoreleasepool {
    #define DONG_MTL_AUTORELEASEPOOL_END }
#else
    #define DONG_MTL_RELEASE(obj) do { if (obj) { [(obj) release]; (obj) = nil; } } while (0)
    #define DONG_MTL_BRIDGE_VOID(obj) ((void*)(obj))
    #define DONG_MTL_BRIDGE_ID(type, ptr) ((type)(ptr))
    #define DONG_MTL_AUTORELEASEPOOL_BEGIN NSAutoreleasePool* dong_arp_ = [[NSAutoreleasePool alloc] init];
    #define DONG_MTL_AUTORELEASEPOOL_END [dong_arp_ drain];
#endif

namespace dong::gpu_backend::v2 {

namespace {

constexpr size_t kMaxMtlBindingsV2 = 16u;

MTLPixelFormat toMtlPixelFormat(DongGpuTextureFormatV2 fmt) noexcept {
    switch (fmt) {
        case DongGpuTextureFormatV2::RGBA8_UNORM:  return MTLPixelFormatRGBA8Unorm;
        case DongGpuTextureFormatV2::RGBA16_FLOAT: return MTLPixelFormatRGBA16Float;
        case DongGpuTextureFormatV2::RG16_UINT:    return MTLPixelFormatRG16Uint;
        case DongGpuTextureFormatV2::R8_UNORM:     return MTLPixelFormatR8Unorm;
        case DongGpuTextureFormatV2::RG8_UNORM:    return MTLPixelFormatRG8Unorm;
        case DongGpuTextureFormatV2::BGRA8_UNORM:  return MTLPixelFormatBGRA8Unorm;
    }
    return MTLPixelFormatRGBA8Unorm;
}

size_t mtlBytesPerPixel(DongGpuTextureFormatV2 fmt) noexcept {
    switch (fmt) {
        case DongGpuTextureFormatV2::RGBA8_UNORM:  return 4u;
        case DongGpuTextureFormatV2::RGBA16_FLOAT: return 8u;
        case DongGpuTextureFormatV2::RG16_UINT:    return 4u;
        case DongGpuTextureFormatV2::R8_UNORM:     return 1u;
        case DongGpuTextureFormatV2::RG8_UNORM:    return 2u;
        case DongGpuTextureFormatV2::BGRA8_UNORM:  return 4u;
    }
    return 4u;
}

uint32_t computeMtlMipLevels(uint32_t width, uint32_t height) noexcept {
    uint32_t dim = std::max(width, height);
    uint32_t levels = 1u;
    while (dim > 1u) {
        dim >>= 1u;
        ++levels;
    }
    return levels;
}

struct alignas(16) MtlScene3DUniformsV2 {
    float mvp[16];
    float model[16];
    float color[4];
    float highlight[4];
};
static_assert(sizeof(MtlScene3DUniformsV2) == 160u, "MtlScene3DUniformsV2 must be 160 bytes");

// OpenGL clip space (Y-up, Z in [-1, 1]) -> Metal clip space (Y-up, Z in [0, 1]):
//   (x, y, z, w) -> (x, y, 0.5*z + 0.5*w, w)
void applyMetalClipFix(const float in_mvp[16], float out_mvp[16]) noexcept {
    for (int col = 0; col < 4; ++col) {
        const float x = in_mvp[col * 4 + 0];
        const float y = in_mvp[col * 4 + 1];
        const float z = in_mvp[col * 4 + 2];
        const float w = in_mvp[col * 4 + 3];
        out_mvp[col * 4 + 0] = x;
        out_mvp[col * 4 + 1] = y;
        out_mvp[col * 4 + 2] = 0.5f * z + 0.5f * w;
        out_mvp[col * 4 + 3] = w;
    }
}

void setMtlIdentityMat4(float out_m[16]) noexcept {
    std::memset(out_m, 0, sizeof(float) * 16u);
    out_m[0] = out_m[5] = out_m[10] = out_m[15] = 1.0f;
}

} // namespace

struct MetalOpsV2::Impl {
    struct BufferObj {
        id<MTLBuffer> buffer = nil;
        size_t size = 0;
    };

    struct TextureObj {
        id<MTLTexture> texture = nil;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t mip_levels = 1u;
        DongGpuTextureFormatV2 format = DongGpuTextureFormatV2::RGBA8_UNORM;
        bool render_target = false;
        bool mipmaps_dirty = false;
        bool external_tex = false;
        uint64_t external_native_handle = 0;
        DongGpuExternalReleaseFnV2 release_cb = nullptr;
        void* release_user_data = nullptr;
    };

    struct PipelineObj {
        id<MTLRenderPipelineState> pso = nil;
        bool triangle_strip = true;
        // Maps Slang descriptor slot -> Metal per-resource-class [[buffer/texture/sampler(idx)]] index.
        uint32_t slot_to_mtl_index[kMaxMtlBindingsV2]{};
    };

    struct DeferredRelease {
        uint64_t fence_value = 0;
        id<MTLBuffer> buffer = nil;
        id<MTLTexture> texture = nil;
        id<MTLSamplerState> sampler = nil;
        id<MTLRenderPipelineState> pso = nil;
        DongGpuExternalReleaseFnV2 release_cb = nullptr;
        void* release_user_data = nullptr;
        uint64_t external_native_handle = 0;
    };

    MetalOpsV2Config cfg{};
    id<MTLDevice> device = nil;
    id<MTLCommandQueue> queue = nil;
    dispatch_semaphore_t frame_semaphore = nullptr;
    dispatch_semaphore_t fence_wait_event = nullptr;

    uint64_t next_handle = 1u;
    uint64_t next_fence = 1u;
    uint64_t last_submitted_fence = 0u;
    std::atomic<uint64_t> completed_fence{0u};
    uint64_t command_submit_count = 0u;

    std::unordered_map<DongGpuHandleV2, BufferObj> buffers;
    std::unordered_map<DongGpuHandleV2, TextureObj> textures;
    std::unordered_map<DongGpuHandleV2, id<MTLSamplerState>> samplers;
    std::unordered_map<DongGpuHandleV2, PipelineObj> pipelines;
    std::vector<DeferredRelease> deferred;

    id<MTLCommandBuffer> active_cmd = nil;
    id<MTLBlitCommandEncoder> active_blit = nil;
    id<MTLRenderCommandEncoder> active_render = nil;
    id<MTLRenderPipelineState> bound_pso = nil;
    bool active_cmd_holds_sem = false;
    bool in_copy_pass = false;
    bool in_render_pass = false;
    bool scissor_empty = false;
    DongGpuHandleV2 active_rt = kInvalidGpuHandleV2;
    uint32_t active_rt_w = 0u;
    uint32_t active_rt_h = 0u;

    // CAMetalLayer surface presentation state (zero MoltenVK).
    CAMetalLayer* metal_layer = nil;
    uint32_t surface_w = 0u;
    uint32_t surface_h = 0u;
    float surface_dpi_scale = 1.0f;
    bool vsync = true;
    id<MTLRenderPipelineState> present_blit_pso = nil;
    id<MTLSamplerState> present_sampler = nil;

    // Lazy Scene3D Metal pipelines + depth attachment.
    bool scene3d_initialized = false;
    id<MTLRenderPipelineState> scene3d_pso_depth = nil;
    id<MTLRenderPipelineState> scene3d_pso_nodepth = nil;
    id<MTLDepthStencilState> scene3d_dss_write = nil;
    id<MTLDepthStencilState> scene3d_dss_read = nil;
    id<MTLDepthStencilState> scene3d_dss_none = nil;
    id<MTLSamplerState> scene3d_sampler = nil;
    id<MTLTexture> scene3d_white_tex = nil;
    id<MTLTexture> scene3d_depth_tex = nil;
    uint32_t scene3d_depth_w = 0u;
    uint32_t scene3d_depth_h = 0u;

    uint64_t retireFenceTag() const noexcept {
        return active_cmd ? next_fence : last_submitted_fence;
    }

    void reapDeferred(bool force_all) {
        const uint64_t done = completed_fence.load(std::memory_order_acquire);
        size_t keep = 0u;
        for (size_t i = 0; i < deferred.size(); ++i) {
            auto& d = deferred[i];
            if (force_all || d.fence_value <= done) {
                DONG_MTL_RELEASE(d.buffer);
                DONG_MTL_RELEASE(d.texture);
                DONG_MTL_RELEASE(d.sampler);
                DONG_MTL_RELEASE(d.pso);
                if (d.release_cb) {
                    d.release_cb(d.release_user_data, d.external_native_handle);
                }
            } else {
                deferred[keep++] = d;
            }
        }
        deferred.resize(keep);
    }

    void closeActiveBlit() {
        if (active_blit) {
            [active_blit endEncoding];
            DONG_MTL_RELEASE(active_blit);
        }
    }

    void closeActiveRender() {
        if (active_render) {
            [active_render endEncoding];
            DONG_MTL_RELEASE(active_render);
        }
        bound_pso = nil;
        in_render_pass = false;
        scissor_empty = false;
        active_rt = kInvalidGpuHandleV2;
        active_rt_w = 0u;
        active_rt_h = 0u;
    }

    id<MTLCommandBuffer> ensureCommandBuffer(bool throttle_in_flight = true) {
        if (!active_cmd) {
            reapDeferred(false);
            if (throttle_in_flight && frame_semaphore) {
                dispatch_semaphore_wait(frame_semaphore, DISPATCH_TIME_FOREVER);
                active_cmd_holds_sem = true;
            }
            id<MTLCommandBuffer> cb = [queue commandBuffer];
            if (!cb) {
                if (active_cmd_holds_sem && frame_semaphore) {
                    dispatch_semaphore_signal(frame_semaphore);
                    active_cmd_holds_sem = false;
                }
                return nil;
            }
#if !__has_feature(objc_arc)
            [cb retain];
#endif
            active_cmd = cb;
        }
        return active_cmd;
    }

    id<MTLBlitCommandEncoder> ensureBlitEncoder() {
        closeActiveRender();
        if (!active_blit) {
            id<MTLCommandBuffer> cb = ensureCommandBuffer(true);
            if (!cb) return nil;
            id<MTLBlitCommandEncoder> enc = [cb blitCommandEncoder];
            if (!enc) return nil;
#if !__has_feature(objc_arc)
            [enc retain];
#endif
            active_blit = enc;
        }
        return active_blit;
    }

    void generateMipmapsIfDirty(TextureObj& t) {
        if (t.mip_levels <= 1u || !t.mipmaps_dirty || !t.texture) return;
        id<MTLBlitCommandEncoder> blit = ensureBlitEncoder();
        if (!blit) return;
        [blit generateMipmapsForTexture:t.texture];
        t.mipmaps_dirty = false;
    }

    bool ensurePresentPipeline(MTLPixelFormat drawable_fmt) {
        if (present_blit_pso && present_sampler) return true;
        static const char* kBlitMsl =
            "#include <metal_stdlib>\n"
            "using namespace metal;\n"
            "struct VSOut { float4 pos [[position]]; float2 uv; };\n"
            "vertex VSOut dongPresentVS(uint vid [[vertex_id]]) {\n"
            "    float2 uv = float2((vid & 1u) ? 1.0 : 0.0, (vid & 2u) ? 1.0 : 0.0);\n"
            "    VSOut o;\n"
            "    o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);\n"
            "    o.uv = uv;\n"
            "    return o;\n"
            "}\n"
            "fragment float4 dongPresentFS(VSOut in [[stage_in]],\n"
            "                              texture2d<float> srcTex [[texture(0)]],\n"
            "                              sampler samp [[sampler(0)]]) {\n"
            "    return srcTex.sample(samp, in.uv);\n"
            "}\n";
        NSError* err = nil;
        NSString* src = [NSString stringWithUTF8String:kBlitMsl];
        id<MTLLibrary> lib = [device newLibraryWithSource:src options:nil error:&err];
        if (!lib) return false;
        id<MTLFunction> vs = [lib newFunctionWithName:@"dongPresentVS"];
        id<MTLFunction> fs = [lib newFunctionWithName:@"dongPresentFS"];
        DONG_MTL_RELEASE(lib);
        if (!vs || !fs) {
            DONG_MTL_RELEASE(vs);
            DONG_MTL_RELEASE(fs);
            return false;
        }
        MTLRenderPipelineDescriptor* pd = [[MTLRenderPipelineDescriptor alloc] init];
        pd.vertexFunction = vs;
        pd.fragmentFunction = fs;
        pd.colorAttachments[0].pixelFormat = drawable_fmt;
        pd.colorAttachments[0].blendingEnabled = NO;
        id<MTLRenderPipelineState> pso = [device newRenderPipelineStateWithDescriptor:pd error:&err];
        DONG_MTL_RELEASE(pd);
        DONG_MTL_RELEASE(vs);
        DONG_MTL_RELEASE(fs);
        if (!pso) return false;
        DONG_MTL_RELEASE(present_blit_pso);
        present_blit_pso = pso;

        if (!present_sampler) {
            MTLSamplerDescriptor* sd = [[MTLSamplerDescriptor alloc] init];
            sd.minFilter = MTLSamplerMinMagFilterLinear;
            sd.magFilter = MTLSamplerMinMagFilterLinear;
            sd.sAddressMode = MTLSamplerAddressModeClampToEdge;
            sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
            present_sampler = [device newSamplerStateWithDescriptor:sd];
            DONG_MTL_RELEASE(sd);
        }
        return present_blit_pso != nil && present_sampler != nil;
    }

    bool ensureScene3DResources() {
        if (scene3d_initialized) return true;
        if (!device) return false;

        const embedded_shaders::EmbeddedShader* shader =
            embedded_shaders::findShader("scene3d_textured_v2.slang");
        if (!shader) return false;
        const auto vs_blob = embedded_shaders::findBlob(
            shader, "vsMain", embedded_shaders::ShaderStage::Vertex, embedded_shaders::ShaderTarget::Msl);
        const auto fs_blob = embedded_shaders::findBlob(
            shader, "fsMain", embedded_shaders::ShaderStage::Fragment, embedded_shaders::ShaderTarget::Msl);
        if (!vs_blob.data || !fs_blob.data) return false;

        NSError* err = nil;
        NSString* vs_src = [[NSString alloc] initWithBytes:vs_blob.data
                                                    length:vs_blob.size
                                                  encoding:NSUTF8StringEncoding];
        NSString* fs_src = [[NSString alloc] initWithBytes:fs_blob.data
                                                    length:fs_blob.size
                                                  encoding:NSUTF8StringEncoding];
        id<MTLLibrary> vs_lib = [device newLibraryWithSource:vs_src options:nil error:&err];
        id<MTLLibrary> fs_lib = [device newLibraryWithSource:fs_src options:nil error:&err];
        DONG_MTL_RELEASE(vs_src);
        DONG_MTL_RELEASE(fs_src);
        if (!vs_lib || !fs_lib) {
            DONG_MTL_RELEASE(vs_lib);
            DONG_MTL_RELEASE(fs_lib);
            return false;
        }
        id<MTLFunction> vs_fn = [vs_lib newFunctionWithName:@"vsMain"];
        id<MTLFunction> fs_fn = [fs_lib newFunctionWithName:@"fsMain"];
        DONG_MTL_RELEASE(vs_lib);
        DONG_MTL_RELEASE(fs_lib);
        if (!vs_fn || !fs_fn) {
            DONG_MTL_RELEASE(vs_fn);
            DONG_MTL_RELEASE(fs_fn);
            return false;
        }

        auto makeScenePso = [&](MTLPixelFormat depth_fmt) -> id<MTLRenderPipelineState> {
            MTLRenderPipelineDescriptor* pd = [[MTLRenderPipelineDescriptor alloc] init];
            pd.vertexFunction = vs_fn;
            pd.fragmentFunction = fs_fn;
            pd.depthAttachmentPixelFormat = depth_fmt;
            MTLRenderPipelineColorAttachmentDescriptor* ca = pd.colorAttachments[0];
            ca.pixelFormat = MTLPixelFormatRGBA8Unorm;
            ca.blendingEnabled = YES;
            ca.sourceRGBBlendFactor = MTLBlendFactorOne;
            ca.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
            ca.rgbBlendOperation = MTLBlendOperationAdd;
            ca.sourceAlphaBlendFactor = MTLBlendFactorOne;
            ca.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
            ca.alphaBlendOperation = MTLBlendOperationAdd;
            NSError* p_err = nil;
            id<MTLRenderPipelineState> p = [device newRenderPipelineStateWithDescriptor:pd error:&p_err];
            DONG_MTL_RELEASE(pd);
            return p;
        };

        scene3d_pso_depth = makeScenePso(MTLPixelFormatDepth32Float);
        scene3d_pso_nodepth = makeScenePso(MTLPixelFormatDepth32Float);
        DONG_MTL_RELEASE(vs_fn);
        DONG_MTL_RELEASE(fs_fn);
        if (!scene3d_pso_depth || !scene3d_pso_nodepth) return false;

        auto makeDss = [&](BOOL test, BOOL write) -> id<MTLDepthStencilState> {
            MTLDepthStencilDescriptor* dd = [[MTLDepthStencilDescriptor alloc] init];
            dd.depthCompareFunction = test ? MTLCompareFunctionLessEqual : MTLCompareFunctionAlways;
            dd.depthWriteEnabled = write;
            id<MTLDepthStencilState> s = [device newDepthStencilStateWithDescriptor:dd];
            DONG_MTL_RELEASE(dd);
            return s;
        };
        scene3d_dss_write = makeDss(YES, YES);
        scene3d_dss_read = makeDss(YES, NO);
        scene3d_dss_none = makeDss(NO, NO);

        MTLSamplerDescriptor* sd = [[MTLSamplerDescriptor alloc] init];
        sd.minFilter = MTLSamplerMinMagFilterLinear;
        sd.magFilter = MTLSamplerMinMagFilterLinear;
        sd.mipFilter = MTLSamplerMipFilterLinear;
        sd.sAddressMode = MTLSamplerAddressModeClampToEdge;
        sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
        sd.maxAnisotropy = 8u;
        scene3d_sampler = [device newSamplerStateWithDescriptor:sd];
        DONG_MTL_RELEASE(sd);

        MTLTextureDescriptor* wtd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                       width:1u
                                                                                      height:1u
                                                                                   mipmapped:NO];
        wtd.usage = MTLTextureUsageShaderRead;
        scene3d_white_tex = [device newTextureWithDescriptor:wtd];
        if (scene3d_white_tex) {
            const uint32_t white_px = 0xFFFFFFFFu;
            [scene3d_white_tex replaceRegion:MTLRegionMake2D(0u, 0u, 1u, 1u)
                                 mipmapLevel:0u
                                   withBytes:&white_px
                                 bytesPerRow:4u];
        }

        scene3d_initialized = (scene3d_dss_write && scene3d_dss_read && scene3d_dss_none &&
                               scene3d_sampler && scene3d_white_tex);
        return scene3d_initialized;
    }

    bool ensureScene3DDepth(uint32_t w, uint32_t h) {
        if (scene3d_depth_tex && scene3d_depth_w == w && scene3d_depth_h == h) return true;
        DONG_MTL_RELEASE(scene3d_depth_tex);
        MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
                                                                                      width:w
                                                                                     height:h
                                                                                  mipmapped:NO];
        td.storageMode = MTLStorageModePrivate;
        td.usage = MTLTextureUsageRenderTarget;
        scene3d_depth_tex = [device newTextureWithDescriptor:td];
        if (!scene3d_depth_tex) return false;
        scene3d_depth_w = w;
        scene3d_depth_h = h;
        return true;
    }
};

MetalOpsV2::~MetalOpsV2() {
    shutdown();
}

bool MetalOpsV2::init(const MetalOpsV2Config& config) {
    shutdown();
    DONG_MTL_AUTORELEASEPOOL_BEGIN
    id<MTLDevice> dev = nil;
#if TARGET_OS_OSX
    if (config.prefer_low_power_device) {
        NSArray<id<MTLDevice>>* all = MTLCopyAllDevices();
        for (id<MTLDevice> candidate in all) {
            if (candidate.isLowPower) {
                dev = candidate;
#if !__has_feature(objc_arc)
                [dev retain];
#endif
                break;
            }
        }
        DONG_MTL_RELEASE(all);
    }
#endif
    if (!dev) {
        dev = MTLCreateSystemDefaultDevice();
    }
    if (!dev) {
        DONG_MTL_AUTORELEASEPOOL_END
        return false;
    }

    id<MTLCommandQueue> q = [dev newCommandQueue];
    if (!q) {
        DONG_MTL_RELEASE(dev);
        DONG_MTL_AUTORELEASEPOOL_END
        return false;
    }

    impl_ = new Impl();
    impl_->cfg = config;
    impl_->vsync = config.vsync;
    impl_->device = dev;
    impl_->queue = q;
    impl_->frame_semaphore = dispatch_semaphore_create(static_cast<long>(kMetalFramesInFlightV2));
    impl_->fence_wait_event = dispatch_semaphore_create(0);

    const char* name_cstr = [[dev name] UTF8String];
    if (name_cstr) {
        std::strncpy(device_name_, name_cstr, sizeof(device_name_) - 1u);
        device_name_[sizeof(device_name_) - 1u] = '\0';
    }
    initialized_ = true;
    DONG_MTL_AUTORELEASEPOOL_END
    return true;
}

void MetalOpsV2::shutdown() {
    if (!impl_) {
        initialized_ = false;
        return;
    }
    DONG_MTL_AUTORELEASEPOOL_BEGIN
    detachSurface();
    if (impl_->active_cmd) {
        (void)sSubmitAndSignal(this);
    }
    if (impl_->last_submitted_fence > 0u) {
        sWaitFence(this, impl_->last_submitted_fence);
    }
    impl_->reapDeferred(true);

    DONG_MTL_RELEASE(impl_->scene3d_depth_tex);
    DONG_MTL_RELEASE(impl_->scene3d_white_tex);
    DONG_MTL_RELEASE(impl_->scene3d_sampler);
    DONG_MTL_RELEASE(impl_->scene3d_dss_write);
    DONG_MTL_RELEASE(impl_->scene3d_dss_read);
    DONG_MTL_RELEASE(impl_->scene3d_dss_none);
    DONG_MTL_RELEASE(impl_->scene3d_pso_depth);
    DONG_MTL_RELEASE(impl_->scene3d_pso_nodepth);
    DONG_MTL_RELEASE(impl_->present_blit_pso);
    DONG_MTL_RELEASE(impl_->present_sampler);

    for (auto& [_, p] : impl_->pipelines) DONG_MTL_RELEASE(p.pso);
    impl_->pipelines.clear();
    for (auto& [_, s] : impl_->samplers) DONG_MTL_RELEASE(s);
    impl_->samplers.clear();
    for (auto& [_, t] : impl_->textures) {
        DONG_MTL_RELEASE(t.texture);
        if (t.release_cb) t.release_cb(t.release_user_data, t.external_native_handle);
    }
    impl_->textures.clear();
    for (auto& [_, b] : impl_->buffers) DONG_MTL_RELEASE(b.buffer);
    impl_->buffers.clear();

    DONG_MTL_RELEASE(impl_->queue);
    DONG_MTL_RELEASE(impl_->device);
#if !OS_OBJECT_USE_OBJC
    if (impl_->frame_semaphore) dispatch_release(impl_->frame_semaphore);
    if (impl_->fence_wait_event) dispatch_release(impl_->fence_wait_event);
#endif
    delete impl_;
    impl_ = nullptr;
    initialized_ = false;
    device_name_[0] = '\0';
    DONG_MTL_AUTORELEASEPOOL_END
}

DongGpuOpsV2 MetalOpsV2::ops() noexcept {
    DongGpuOpsV2 o{};
    o.user_data = this;
    o.create_buffer = sCreateBuffer;
    o.destroy_buffer = sDestroyBuffer;
    o.create_texture = sCreateTexture;
    o.destroy_texture = sDestroyTexture;
    o.create_sampler = sCreateSampler;
    o.destroy_sampler = sDestroySampler;
    o.create_pipeline = sCreatePipeline;
    o.destroy_pipeline = sDestroyPipeline;
    o.begin_copy_pass = sBeginCopyPass;
    o.upload_buffer_region = sUploadBufferRegion;
    o.upload_texture_subrect = sUploadTextureSubrect;
    o.copy_texture_subrect = sCopyTextureSubrect;
    o.end_copy_pass = sEndCopyPass;
    o.begin_render_pass = sBeginRenderPass;
    o.set_scissor = sSetScissor;
    o.draw_instanced = sDrawInstanced;
    o.end_render_pass = sEndRenderPass;
    o.submit_and_signal = sSubmitAndSignal;
    o.query_completed_fence = sQueryCompletedFence;
    o.wait_fence = sWaitFence;
    o.import_external_texture = sImportExternalTexture;
    o.release_external_texture = sReleaseExternalTexture;
    o.readback_texture_rgba8 = sReadbackTextureRGBA8;
    return o;
}

DongGpuSurfaceOpsV2 MetalOpsV2::surfaceOps() noexcept {
    DongGpuSurfaceOpsV2 s{};
    s.user_data = this;
    s.attach_surface = sAttachSurface;
    s.resize_surface = sResizeSurface;
    s.set_vsync = sSetSurfaceVsync;
    s.present_texture = sPresentSurfaceTexture;
    s.detach_surface = sDetachSurface;
    s.has_surface = sHasSurface;
    return s;
}

void* MetalOpsV2::nativeDevice() const noexcept {
    return (impl_ && impl_->device) ? DONG_MTL_BRIDGE_VOID(impl_->device) : nullptr;
}

void* MetalOpsV2::nativeCommandQueue() const noexcept {
    return (impl_ && impl_->queue) ? DONG_MTL_BRIDGE_VOID(impl_->queue) : nullptr;
}

void* MetalOpsV2::nativeTexture(DongGpuHandleV2 tex) const noexcept {
    if (!impl_) return nullptr;
    auto it = impl_->textures.find(tex);
    if (it == impl_->textures.end() || !it->second.texture) return nullptr;
    return DONG_MTL_BRIDGE_VOID(it->second.texture);
}

DongGpuHandleV2 MetalOpsV2::createOffscreenTarget(uint32_t width, uint32_t height,
                                                  DongGpuTextureFormatV2 format,
                                                  bool enable_mipmaps) {
    DongGpuTextureDescV2 desc{};
    desc.width = width;
    desc.height = height;
    desc.format = format;
    desc.render_target = DONG_TRUE;
    desc.enable_mipmaps = enable_mipmaps ? DONG_TRUE : DONG_FALSE;
    desc.debug_name = "dong_mtl_offscreen_rt";
    return sCreateTexture(this, &desc);
}

void MetalOpsV2::destroyOffscreenTarget(DongGpuHandleV2 handle) {
    sDestroyTexture(this, handle);
}

bool MetalOpsV2::readbackTextureRGBA8(DongGpuHandleV2 tex,
                                      std::vector<uint8_t>& out_rgba,
                                      uint32_t& out_w,
                                      uint32_t& out_h) {
    if (!impl_ || !initialized_ || impl_->in_render_pass || impl_->in_copy_pass) return false;
    auto it = impl_->textures.find(tex);
    if (it == impl_->textures.end() || !it->second.texture) return false;
    if (it->second.format != DongGpuTextureFormatV2::RGBA8_UNORM &&
        it->second.format != DongGpuTextureFormatV2::BGRA8_UNORM) {
        return false;
    }
    auto& t = it->second;
    const size_t row_bytes = static_cast<size_t>(t.width) * 4u;
    const size_t total_bytes = row_bytes * static_cast<size_t>(t.height);

    DONG_MTL_AUTORELEASEPOOL_BEGIN
    if (impl_->active_cmd) {
        (void)sSubmitAndSignal(this);
    }
    if (t.texture.storageMode == MTLStorageModePrivate) {
        id<MTLBuffer> stage = [impl_->device newBufferWithLength:total_bytes
                                                         options:MTLResourceStorageModeShared];
        if (!stage) {
            DONG_MTL_AUTORELEASEPOOL_END
            return false;
        }
        id<MTLBlitCommandEncoder> blit = impl_->ensureBlitEncoder();
        if (!blit) {
            DONG_MTL_RELEASE(stage);
            DONG_MTL_AUTORELEASEPOOL_END
            return false;
        }
        [blit copyFromTexture:t.texture
                  sourceSlice:0u
                  sourceLevel:0u
                 sourceOrigin:MTLOriginMake(0u, 0u, 0u)
                   sourceSize:MTLSizeMake(t.width, t.height, 1u)
                     toBuffer:stage
            destinationOffset:0u
       destinationBytesPerRow:row_bytes
     destinationBytesPerImage:total_bytes];
        impl_->closeActiveBlit();
        const uint64_t f = sSubmitAndSignal(this);
        sWaitFence(this, f);

        out_w = t.width;
        out_h = t.height;
        out_rgba.resize(total_bytes);
        std::memcpy(out_rgba.data(), [stage contents], total_bytes);
        DONG_MTL_RELEASE(stage);
    } else {
        if (impl_->last_submitted_fence > 0u) {
            sWaitFence(this, impl_->last_submitted_fence);
        }
        out_w = t.width;
        out_h = t.height;
        out_rgba.resize(total_bytes);
        [t.texture getBytes:out_rgba.data()
                bytesPerRow:row_bytes
                 fromRegion:MTLRegionMake2D(0u, 0u, t.width, t.height)
                mipmapLevel:0u];
    }
    if (t.format == DongGpuTextureFormatV2::BGRA8_UNORM) {
        for (size_t i = 0; i + 3u < total_bytes; i += 4u) {
            std::swap(out_rgba[i], out_rgba[i + 2u]);
        }
    }
    DONG_MTL_AUTORELEASEPOOL_END
    return true;
}

void MetalOpsV2::setVsync(bool enabled) noexcept {
    if (!impl_) return;
    impl_->vsync = enabled;
#if TARGET_OS_OSX
    if (impl_->metal_layer) {
        impl_->metal_layer.displaySyncEnabled = enabled ? YES : NO;
    }
#endif
}

bool MetalOpsV2::attachMetalLayer(void* ca_metal_layer, uint32_t width, uint32_t height, float dpi_scale) {
    if (!impl_ || !initialized_ || !ca_metal_layer) return false;
    DONG_MTL_AUTORELEASEPOOL_BEGIN
    detachSurface();
    CAMetalLayer* layer = DONG_MTL_BRIDGE_ID(CAMetalLayer*, ca_metal_layer);
#if !__has_feature(objc_arc)
    [layer retain];
#endif
    layer.device = impl_->device;
    layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    layer.framebufferOnly = YES;
#if TARGET_OS_OSX
    layer.displaySyncEnabled = impl_->vsync ? YES : NO;
#endif
    impl_->metal_layer = layer;
    (void)resizeSurface(width > 0u ? width : 1u, height > 0u ? height : 1u, dpi_scale);
    DONG_MTL_AUTORELEASEPOOL_END
    return true;
}

bool MetalOpsV2::resizeSurface(uint32_t width, uint32_t height, float dpi_scale) {
    if (!impl_ || !impl_->metal_layer || width == 0u || height == 0u) return false;
    impl_->surface_w = width;
    impl_->surface_h = height;
    impl_->surface_dpi_scale = (dpi_scale > 0.0f) ? dpi_scale : 1.0f;
    impl_->metal_layer.contentsScale = static_cast<CGFloat>(impl_->surface_dpi_scale);
    impl_->metal_layer.drawableSize = CGSizeMake(static_cast<CGFloat>(width), static_cast<CGFloat>(height));
    return true;
}

bool MetalOpsV2::presentTexture(DongGpuHandleV2 src_rgba_tex) {
    if (!impl_ || !initialized_ || !impl_->metal_layer ||
        impl_->in_render_pass || impl_->in_copy_pass) {
        return false;
    }
    auto it = impl_->textures.find(src_rgba_tex);
    if (it == impl_->textures.end() || !it->second.texture) return false;

    DONG_MTL_AUTORELEASEPOOL_BEGIN
    id<CAMetalDrawable> drawable = [impl_->metal_layer nextDrawable];
    if (!drawable || !drawable.texture) {
        DONG_MTL_AUTORELEASEPOOL_END
        return false;
    }
    if (!impl_->ensurePresentPipeline(impl_->metal_layer.pixelFormat)) {
        DONG_MTL_AUTORELEASEPOOL_END
        return false;
    }

    // Encode present blit onto the active frame command buffer so render + present execute in 1 commit
    // with 2-frames-in-flight semaphore pipelining and ZERO post-present CPU wait!
    impl_->closeActiveBlit();
    id<MTLCommandBuffer> cb = impl_->ensureCommandBuffer(true);
    if (!cb) {
        DONG_MTL_AUTORELEASEPOOL_END
        return false;
    }

    MTLRenderPassDescriptor* rpd = [MTLRenderPassDescriptor renderPassDescriptor];
    rpd.colorAttachments[0].texture = drawable.texture;
    rpd.colorAttachments[0].loadAction = MTLLoadActionDontCare;
    rpd.colorAttachments[0].storeAction = MTLStoreActionStore;

    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rpd];
    if (!enc) {
        DONG_MTL_AUTORELEASEPOOL_END
        return false;
    }
    [enc setRenderPipelineState:impl_->present_blit_pso];
    [enc setFragmentTexture:it->second.texture atIndex:0u];
    [enc setFragmentSamplerState:impl_->present_sampler atIndex:0u];
    [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0u vertexCount:4u];
    [enc endEncoding];

    [cb presentDrawable:drawable];
    (void)sSubmitAndSignal(this);
    DONG_MTL_AUTORELEASEPOOL_END
    return true;
}

void MetalOpsV2::detachSurface() {
    if (!impl_) return;
    DONG_MTL_RELEASE(impl_->metal_layer);
    impl_->surface_w = 0u;
    impl_->surface_h = 0u;
}

bool MetalOpsV2::hasSurface() const noexcept {
    return impl_ && impl_->metal_layer != nil;
}

bool MetalOpsV2::renderScene3DFrame(DongGpuHandleV2 target_rt, const Scene3DPassDescV2& desc) {
    if (!impl_ || !initialized_ || impl_->in_render_pass || impl_->in_copy_pass) return false;
    auto rt_it = impl_->textures.find(target_rt);
    if (rt_it == impl_->textures.end() || !rt_it->second.render_target || !rt_it->second.texture) {
        return false;
    }
    auto& rt = rt_it->second;
    const uint32_t rw = (desc.width > 0u) ? std::min(desc.width, rt.width) : rt.width;
    const uint32_t rh = (desc.height > 0u) ? std::min(desc.height, rt.height) : rt.height;
    if (rw == 0u || rh == 0u) return false;

    DONG_MTL_AUTORELEASEPOOL_BEGIN
    if (!impl_->ensureScene3DResources() || !impl_->ensureScene3DDepth(rw, rh)) {
        DONG_MTL_AUTORELEASEPOOL_END
        return false;
    }

    struct PreparedMtlDraw {
        id<MTLDepthStencilState> dss = nil;
        id<MTLTexture> tex = nil;
        MtlScene3DUniformsV2 ubo{};
    };
    std::vector<PreparedMtlDraw> draws;
    draws.reserve(desc.quad_count + desc.overlay_count);

    auto appendQuad = [&](const Scene3DQuadDrawV2& q) {
        id<MTLTexture> tex = nil;
        if (q.is_floor_grid) {
            tex = impl_->scene3d_white_tex;
        } else {
            if (q.texture == kInvalidGpuHandleV2 || q.texture == target_rt) return;
            auto tit = impl_->textures.find(q.texture);
            if (tit == impl_->textures.end() || !tit->second.texture) return;
            if (tit->second.mip_levels > 1u && tit->second.mipmaps_dirty && q.mipmaps_dirty) {
                impl_->generateMipmapsIfDirty(tit->second);
            }
            tex = tit->second.texture;
        }
        PreparedMtlDraw pd{};
        if (desc.depth_test) {
            pd.dss = (q.is_floor_grid || q.translucent) ? impl_->scene3d_dss_read : impl_->scene3d_dss_write;
        } else {
            pd.dss = impl_->scene3d_dss_none;
        }
        pd.tex = tex;
        applyMetalClipFix(q.mvp, pd.ubo.mvp);
        std::memcpy(pd.ubo.model, q.model, sizeof(pd.ubo.model));
        std::memcpy(pd.ubo.color, q.color, sizeof(pd.ubo.color));
        pd.ubo.highlight[0] = q.highlighted ? 1.0f : 0.0f;
        pd.ubo.highlight[1] = 0.0f;
        pd.ubo.highlight[2] = q.is_floor_grid ? 1.0f : 0.0f;
        pd.ubo.highlight[3] = 0.0f;
        draws.push_back(pd);
    };

    if (desc.quads && desc.quad_count > 0u) {
        for (size_t i = 0; i < desc.quad_count; ++i) {
            if (desc.quads[i].is_floor_grid) appendQuad(desc.quads[i]);
        }
        struct DepthEntry { size_t idx; float depth; };
        std::vector<DepthEntry> opaque_order;
        std::vector<DepthEntry> translucent_order;
        for (size_t i = 0; i < desc.quad_count; ++i) {
            if (desc.quads[i].is_floor_grid) continue;
            const float cz = desc.quads[i].mvp[14];
            const float cw = desc.quads[i].mvp[15];
            const float ndc_z = (cw > 1e-5f || cw < -1e-5f) ? (cz / cw) : 1.0f;
            if (desc.quads[i].translucent) translucent_order.push_back({i, ndc_z});
            else opaque_order.push_back({i, ndc_z});
        }
        std::stable_sort(opaque_order.begin(), opaque_order.end(),
                         [](const DepthEntry& a, const DepthEntry& b) { return a.depth > b.depth; });
        std::stable_sort(translucent_order.begin(), translucent_order.end(),
                         [](const DepthEntry& a, const DepthEntry& b) { return a.depth > b.depth; });
        for (const auto& e : opaque_order) appendQuad(desc.quads[e.idx]);
        for (const auto& e : translucent_order) appendQuad(desc.quads[e.idx]);
    }

    if (desc.overlays && desc.overlay_count > 0u) {
        const float fw = static_cast<float>(rw);
        const float fh = static_cast<float>(rh);
        for (size_t i = 0; i < desc.overlay_count; ++i) {
            const auto& ov = desc.overlays[i];
            if (ov.texture == kInvalidGpuHandleV2 || ov.texture == target_rt) continue;
            if (ov.w <= 0.0f || ov.h <= 0.0f || ov.opacity <= 0.0f) continue;
            auto tit = impl_->textures.find(ov.texture);
            if (tit == impl_->textures.end() || !tit->second.texture) continue;

            // Metal NDC +Y is UP, whereas scene3d_textured_v2 overlay UV maps local (-0.5..+0.5) -> uv (0..1);
            // negating sy maps top-left pixel (ov.x, ov.y) to top-left Metal NDC (-1, +1) with upright UVs!
            const float x0 = (ov.x / fw) * 2.0f - 1.0f;
            const float x1 = ((ov.x + ov.w) / fw) * 2.0f - 1.0f;
            const float y_top = 1.0f - (ov.y / fh) * 2.0f;
            const float y_bot = 1.0f - ((ov.y + ov.h) / fh) * 2.0f;
            PreparedMtlDraw pd{};
            pd.dss = impl_->scene3d_dss_none;
            pd.tex = tit->second.texture;
            std::memset(pd.ubo.mvp, 0, sizeof(pd.ubo.mvp));
            pd.ubo.mvp[0] = x1 - x0;
            pd.ubo.mvp[5] = y_bot - y_top;
            pd.ubo.mvp[10] = 1.0f;
            pd.ubo.mvp[12] = 0.5f * (x0 + x1);
            pd.ubo.mvp[13] = 0.5f * (y_top + y_bot);
            pd.ubo.mvp[15] = 1.0f;
            setMtlIdentityMat4(pd.ubo.model);
            pd.ubo.color[0] = ov.opacity;
            pd.ubo.color[1] = ov.opacity;
            pd.ubo.color[2] = ov.opacity;
            pd.ubo.color[3] = ov.opacity;
            pd.ubo.highlight[1] = 1.0f;
            draws.push_back(pd);
        }
    }

    impl_->closeActiveBlit();
    id<MTLCommandBuffer> cb = impl_->ensureCommandBuffer(true);
    if (!cb) {
        DONG_MTL_AUTORELEASEPOOL_END
        return false;
    }

    MTLRenderPassDescriptor* rpd = [MTLRenderPassDescriptor renderPassDescriptor];
    rpd.colorAttachments[0].texture = rt.texture;
    rpd.colorAttachments[0].loadAction = MTLLoadActionClear;
    rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
    rpd.colorAttachments[0].clearColor = MTLClearColorMake(
        desc.bg_color[0], desc.bg_color[1], desc.bg_color[2], desc.bg_color[3]);
    rpd.depthAttachment.texture = impl_->scene3d_depth_tex;
    rpd.depthAttachment.loadAction = MTLLoadActionClear;
    rpd.depthAttachment.storeAction = MTLStoreActionDontCare;
    rpd.depthAttachment.clearDepth = 1.0;

    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rpd];
    if (!enc) {
        DONG_MTL_AUTORELEASEPOOL_END
        return false;
    }
    [enc setViewport:MTLViewport{0.0, 0.0, static_cast<double>(rw), static_cast<double>(rh), 0.0, 1.0}];
    [enc setScissorRect:MTLScissorRect{0u, 0u, rw, rh}];
    [enc setFrontFacingWinding:MTLWindingCounterClockwise];
    [enc setRenderPipelineState:impl_->scene3d_pso_depth];
    [enc setFragmentSamplerState:impl_->scene3d_sampler atIndex:1u];

    for (const auto& d : draws) {
        [enc setDepthStencilState:d.dss];
        [enc setFragmentTexture:d.tex atIndex:0u];
        [enc setVertexBytes:&d.ubo length:sizeof(d.ubo) atIndex:2u];
        [enc setFragmentBytes:&d.ubo length:sizeof(d.ubo) atIndex:2u];
        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0u vertexCount:6u];
    }
    [enc endEncoding];
    if (rt.mip_levels > 1u) rt.mipmaps_dirty = true;

    const uint64_t prev = impl_->last_submitted_fence;
    const uint64_t f = sSubmitAndSignal(this);
    DONG_MTL_AUTORELEASEPOOL_END
    return f > prev;
}

MetalOpsV2LiveCounts MetalOpsV2::liveCounts() const noexcept {
    MetalOpsV2LiveCounts c{};
    if (!impl_) return c;
    c.buffers = impl_->buffers.size();
    c.textures = impl_->textures.size();
    c.samplers = impl_->samplers.size();
    c.pipelines = impl_->pipelines.size();
    c.command_submits = impl_->command_submit_count;
    c.frames_in_flight_limit = kMetalFramesInFlightV2;
    return c;
}

uint64_t MetalOpsV2::commandSubmitCount() const noexcept {
    return impl_ ? impl_->command_submit_count : 0u;
}

DongGpuHandleV2 MetalOpsV2::sCreateBuffer(void* ctx, const DongGpuBufferDescV2* desc) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_ || !desc || desc->size_bytes == 0u) return kInvalidGpuHandleV2;
    DONG_MTL_AUTORELEASEPOOL_BEGIN
    id<MTLBuffer> buf = [self->impl_->device newBufferWithLength:desc->size_bytes
                                                         options:MTLResourceStorageModeShared];
    if (!buf) {
        DONG_MTL_AUTORELEASEPOOL_END
        return kInvalidGpuHandleV2;
    }
    if (desc->debug_name) {
        buf.label = [NSString stringWithUTF8String:desc->debug_name];
    }
    const DongGpuHandleV2 h = self->impl_->next_handle++;
    self->impl_->buffers.emplace(h, Impl::BufferObj{buf, desc->size_bytes});
    DONG_MTL_AUTORELEASEPOOL_END
    return h;
}

void MetalOpsV2::sDestroyBuffer(void* ctx, DongGpuHandleV2 buf) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_) return;
    auto it = self->impl_->buffers.find(buf);
    if (it == self->impl_->buffers.end()) return;
    const uint64_t done = self->impl_->completed_fence.load(std::memory_order_acquire);
    const uint64_t tag = self->impl_->retireFenceTag();
    if (tag > done) {
        Impl::DeferredRelease dr{};
        dr.fence_value = tag;
        dr.buffer = it->second.buffer;
        self->impl_->deferred.push_back(dr);
    } else {
        DONG_MTL_RELEASE(it->second.buffer);
    }
    self->impl_->buffers.erase(it);
}

DongGpuHandleV2 MetalOpsV2::sCreateTexture(void* ctx, const DongGpuTextureDescV2* desc) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_ || !desc || desc->width == 0u || desc->height == 0u) {
        return kInvalidGpuHandleV2;
    }
    DONG_MTL_AUTORELEASEPOOL_BEGIN
    const uint32_t mip_levels = desc->enable_mipmaps ? computeMtlMipLevels(desc->width, desc->height) : 1u;
    MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:toMtlPixelFormat(desc->format)
                                                                                  width:desc->width
                                                                                 height:desc->height
                                                                              mipmapped:(mip_levels > 1u ? YES : NO)];
    td.mipmapLevelCount = mip_levels;
    td.storageMode = MTLStorageModeShared;
    td.usage = MTLTextureUsageShaderRead |
               (desc->render_target ? MTLTextureUsageRenderTarget : 0u);
    id<MTLTexture> tex = [self->impl_->device newTextureWithDescriptor:td];
    if (!tex) {
        DONG_MTL_AUTORELEASEPOOL_END
        return kInvalidGpuHandleV2;
    }
    if (desc->debug_name) {
        tex.label = [NSString stringWithUTF8String:desc->debug_name];
    }
    Impl::TextureObj t{};
    t.texture = tex;
    t.width = desc->width;
    t.height = desc->height;
    t.mip_levels = mip_levels;
    t.format = desc->format;
    t.render_target = (desc->render_target != DONG_FALSE);
    const DongGpuHandleV2 h = self->impl_->next_handle++;
    self->impl_->textures.emplace(h, t);
    DONG_MTL_AUTORELEASEPOOL_END
    return h;
}

void MetalOpsV2::sDestroyTexture(void* ctx, DongGpuHandleV2 tex) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_) return;
    auto it = self->impl_->textures.find(tex);
    if (it == self->impl_->textures.end()) return;
    const uint64_t done = self->impl_->completed_fence.load(std::memory_order_acquire);
    const uint64_t tag = self->impl_->retireFenceTag();
    if (tag > done) {
        Impl::DeferredRelease dr{};
        dr.fence_value = tag;
        dr.texture = it->second.texture;
        dr.release_cb = it->second.release_cb;
        dr.release_user_data = it->second.release_user_data;
        dr.external_native_handle = it->second.external_native_handle;
        self->impl_->deferred.push_back(dr);
    } else {
        DONG_MTL_RELEASE(it->second.texture);
        if (it->second.release_cb) {
            it->second.release_cb(it->second.release_user_data, it->second.external_native_handle);
        }
    }
    self->impl_->textures.erase(it);
}

DongGpuHandleV2 MetalOpsV2::sImportExternalTexture(void* ctx, const DongGpuExternalTextureDescV2* desc) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_ || !desc || desc->width == 0u || desc->height == 0u || desc->native_handle == 0u) {
        return kInvalidGpuHandleV2;
    }
    DONG_MTL_AUTORELEASEPOOL_BEGIN
    if (desc->kind == DONG_GPU_EXT_TEX_OPAQUE_HOST) {
        auto src = self->impl_->textures.find(static_cast<DongGpuHandleV2>(desc->native_handle));
        if (src == self->impl_->textures.end() || !src->second.texture) {
            DONG_MTL_AUTORELEASEPOOL_END
            return kInvalidGpuHandleV2;
        }
        Impl::TextureObj t = src->second;
#if !__has_feature(objc_arc)
        [t.texture retain];
#endif
        t.external_tex = true;
        t.external_native_handle = desc->native_handle;
        t.release_cb = desc->release_callback;
        t.release_user_data = desc->release_user_data;
        const DongGpuHandleV2 h = self->impl_->next_handle++;
        self->impl_->textures.emplace(h, t);
        DONG_MTL_AUTORELEASEPOOL_END
        return h;
    }

    id<MTLTexture> mtl_tex = nil;
    if (desc->kind == DONG_GPU_EXT_TEX_METAL_TEX) {
        void* raw = reinterpret_cast<void*>(static_cast<uintptr_t>(desc->native_handle));
        mtl_tex = DONG_MTL_BRIDGE_ID(id<MTLTexture>, raw);
#if !__has_feature(objc_arc)
        if (mtl_tex) [mtl_tex retain];
#endif
    } else if (desc->kind == DONG_GPU_EXT_TEX_IOSURFACE) {
        IOSurfaceRef surf = reinterpret_cast<IOSurfaceRef>(static_cast<uintptr_t>(desc->native_handle));
        if (surf) {
            MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:toMtlPixelFormat(desc->format)
                                                                                          width:desc->width
                                                                                         height:desc->height
                                                                                      mipmapped:NO];
            td.usage = MTLTextureUsageShaderRead;
            mtl_tex = [self->impl_->device newTextureWithDescriptor:td
                                                          iosurface:surf
                                                              plane:desc->plane_index];
        }
    }
    if (!mtl_tex) {
        DONG_MTL_AUTORELEASEPOOL_END
        return kInvalidGpuHandleV2;
    }

    Impl::TextureObj t{};
    t.texture = mtl_tex;
    t.width = desc->width;
    t.height = desc->height;
    t.mip_levels = 1u;
    t.format = desc->format;
    t.render_target = false;
    t.external_tex = true;
    t.external_native_handle = desc->native_handle;
    t.release_cb = desc->release_callback;
    t.release_user_data = desc->release_user_data;
    const DongGpuHandleV2 h = self->impl_->next_handle++;
    self->impl_->textures.emplace(h, t);
    DONG_MTL_AUTORELEASEPOOL_END
    return h;
}

void MetalOpsV2::sReleaseExternalTexture(void* ctx, DongGpuHandleV2 tex) {
    sDestroyTexture(ctx, tex);
}

DongBool MetalOpsV2::sReadbackTextureRGBA8(void* ctx, DongGpuHandleV2 tex,
                                           uint8_t* out_rgba, size_t capacity_bytes,
                                           uint32_t* out_width, uint32_t* out_height) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_) return DONG_FALSE;
    auto it = self->impl_->textures.find(tex);
    if (it == self->impl_->textures.end()) return DONG_FALSE;
    if (out_width) *out_width = it->second.width;
    if (out_height) *out_height = it->second.height;
    const size_t needed = static_cast<size_t>(it->second.width) * static_cast<size_t>(it->second.height) * 4u;
    if (!out_rgba) return DONG_TRUE;
    if (capacity_bytes < needed) return DONG_FALSE;

    std::vector<uint8_t> tmp;
    uint32_t w = 0u, h = 0u;
    if (!self->readbackTextureRGBA8(tex, tmp, w, h) || tmp.size() < needed) return DONG_FALSE;
    std::memcpy(out_rgba, tmp.data(), needed);
    return DONG_TRUE;
}

DongGpuHandleV2 MetalOpsV2::sCreateSampler(void* ctx, DongGpuSamplerFilterV2 filter) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_) return kInvalidGpuHandleV2;
    DONG_MTL_AUTORELEASEPOOL_BEGIN
    const MTLSamplerMinMagFilter f = (filter == DongGpuSamplerFilterV2::Linear)
                                         ? MTLSamplerMinMagFilterLinear
                                         : MTLSamplerMinMagFilterNearest;
    MTLSamplerDescriptor* sd = [[MTLSamplerDescriptor alloc] init];
    sd.minFilter = f;
    sd.magFilter = f;
    sd.mipFilter = MTLSamplerMipFilterNotMipmapped;
    sd.sAddressMode = MTLSamplerAddressModeClampToEdge;
    sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
    id<MTLSamplerState> samp = [self->impl_->device newSamplerStateWithDescriptor:sd];
    DONG_MTL_RELEASE(sd);
    if (!samp) {
        DONG_MTL_AUTORELEASEPOOL_END
        return kInvalidGpuHandleV2;
    }
    const DongGpuHandleV2 h = self->impl_->next_handle++;
    self->impl_->samplers.emplace(h, samp);
    DONG_MTL_AUTORELEASEPOOL_END
    return h;
}

void MetalOpsV2::sDestroySampler(void* ctx, DongGpuHandleV2 sampler) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_) return;
    auto it = self->impl_->samplers.find(sampler);
    if (it == self->impl_->samplers.end()) return;
    const uint64_t done = self->impl_->completed_fence.load(std::memory_order_acquire);
    const uint64_t tag = self->impl_->retireFenceTag();
    if (tag > done) {
        Impl::DeferredRelease dr{};
        dr.fence_value = tag;
        dr.sampler = it->second;
        self->impl_->deferred.push_back(dr);
    } else {
        DONG_MTL_RELEASE(it->second);
    }
    self->impl_->samplers.erase(it);
}

DongGpuHandleV2 MetalOpsV2::sCreatePipeline(void* ctx, const DongGpuPipelineDescV2* desc) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_ || !desc || !desc->vs_code.data || !desc->fs_code.data ||
        desc->vs_code.size == 0u || desc->fs_code.size == 0u ||
        desc->binding_count > kMaxMtlBindingsV2) {
        return kInvalidGpuHandleV2;
    }
    DONG_MTL_AUTORELEASEPOOL_BEGIN
    NSError* err = nil;
    NSString* vs_src = [[NSString alloc] initWithBytes:desc->vs_code.data
                                                length:desc->vs_code.size
                                              encoding:NSUTF8StringEncoding];
    NSString* fs_src = [[NSString alloc] initWithBytes:desc->fs_code.data
                                                length:desc->fs_code.size
                                              encoding:NSUTF8StringEncoding];
    id<MTLLibrary> vs_lib = [self->impl_->device newLibraryWithSource:vs_src options:nil error:&err];
    id<MTLLibrary> fs_lib = [self->impl_->device newLibraryWithSource:fs_src options:nil error:&err];
    DONG_MTL_RELEASE(vs_src);
    DONG_MTL_RELEASE(fs_src);
    if (!vs_lib || !fs_lib) {
        DONG_MTL_RELEASE(vs_lib);
        DONG_MTL_RELEASE(fs_lib);
        DONG_MTL_AUTORELEASEPOOL_END
        return kInvalidGpuHandleV2;
    }

    NSString* vs_entry = [NSString stringWithUTF8String:(desc->vs_entry ? desc->vs_entry : "vsMain")];
    NSString* fs_entry = [NSString stringWithUTF8String:(desc->fs_entry ? desc->fs_entry : "fsMain")];
    id<MTLFunction> vs_fn = [vs_lib newFunctionWithName:vs_entry];
    id<MTLFunction> fs_fn = [fs_lib newFunctionWithName:fs_entry];
    DONG_MTL_RELEASE(vs_lib);
    DONG_MTL_RELEASE(fs_lib);
    if (!vs_fn || !fs_fn) {
        DONG_MTL_RELEASE(vs_fn);
        DONG_MTL_RELEASE(fs_fn);
        DONG_MTL_AUTORELEASEPOOL_END
        return kInvalidGpuHandleV2;
    }

    MTLRenderPipelineDescriptor* pd = [[MTLRenderPipelineDescriptor alloc] init];
    if (desc->name) pd.label = [NSString stringWithUTF8String:desc->name];
    pd.vertexFunction = vs_fn;
    pd.fragmentFunction = fs_fn;
    MTLRenderPipelineColorAttachmentDescriptor* ca = pd.colorAttachments[0];
    ca.pixelFormat = toMtlPixelFormat(desc->color_format);
    ca.blendingEnabled = YES;
    ca.sourceRGBBlendFactor = MTLBlendFactorOne;
    ca.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    ca.rgbBlendOperation = MTLBlendOperationAdd;
    ca.sourceAlphaBlendFactor = MTLBlendFactorOne;
    ca.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    ca.alphaBlendOperation = MTLBlendOperationAdd;

    id<MTLRenderPipelineState> pso = [self->impl_->device newRenderPipelineStateWithDescriptor:pd error:&err];
    DONG_MTL_RELEASE(pd);
    DONG_MTL_RELEASE(vs_fn);
    DONG_MTL_RELEASE(fs_fn);
    if (!pso) {
        DONG_MTL_AUTORELEASEPOOL_END
        return kInvalidGpuHandleV2;
    }

    // Build deterministic Slang slot -> Metal [[buffer/texture/sampler(idx)]] lookup table.
    Impl::PipelineObj p{};
    p.pso = pso;
    p.triangle_strip = (desc->triangle_strip != DONG_FALSE);
    if (desc->bindings && desc->binding_count > 0u) {
        DongGpuShaderBindingDescV2 sorted[kMaxMtlBindingsV2]{};
        for (size_t i = 0; i < desc->binding_count; ++i) sorted[i] = desc->bindings[i];
        std::sort(sorted, sorted + desc->binding_count,
                  [](const DongGpuShaderBindingDescV2& a, const DongGpuShaderBindingDescV2& b) {
                      return a.slot < b.slot;
                  });
        uint32_t buf_idx = 0u, tex_idx = 0u, samp_idx = 0u;
        for (size_t i = 0; i < desc->binding_count; ++i) {
            const uint32_t s = sorted[i].slot;
            if (s >= kMaxMtlBindingsV2) continue;
            if (sorted[i].kind == DONG_GPU_BINDING_KIND_CONSTANT_BUFFER ||
                sorted[i].kind == DONG_GPU_BINDING_KIND_BUFFER) {
                p.slot_to_mtl_index[s] = buf_idx++;
            } else if (sorted[i].kind == DONG_GPU_BINDING_KIND_TEXTURE) {
                p.slot_to_mtl_index[s] = tex_idx++;
            } else if (sorted[i].kind == DONG_GPU_BINDING_KIND_SAMPLER) {
                p.slot_to_mtl_index[s] = samp_idx++;
            }
        }
    }

    const DongGpuHandleV2 h = self->impl_->next_handle++;
    self->impl_->pipelines.emplace(h, p);
    DONG_MTL_AUTORELEASEPOOL_END
    return h;
}

void MetalOpsV2::sDestroyPipeline(void* ctx, DongGpuHandleV2 pipe) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_) return;
    auto it = self->impl_->pipelines.find(pipe);
    if (it == self->impl_->pipelines.end()) return;
    const uint64_t done = self->impl_->completed_fence.load(std::memory_order_acquire);
    const uint64_t tag = self->impl_->retireFenceTag();
    if (tag > done) {
        Impl::DeferredRelease dr{};
        dr.fence_value = tag;
        dr.pso = it->second.pso;
        self->impl_->deferred.push_back(dr);
    } else {
        DONG_MTL_RELEASE(it->second.pso);
    }
    self->impl_->pipelines.erase(it);
}

void MetalOpsV2::sBeginCopyPass(void* ctx) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_) return;
    self->impl_->closeActiveRender();
    self->impl_->in_copy_pass = true;
}

void MetalOpsV2::sUploadBufferRegion(void* ctx, DongGpuHandleV2 buf, size_t dst_offset,
                                     const void* data, size_t size_bytes) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_ || !data || size_bytes == 0u) return;
    auto it = self->impl_->buffers.find(buf);
    if (it == self->impl_->buffers.end() || !it->second.buffer ||
        dst_offset > it->second.size || size_bytes > it->second.size - dst_offset) {
        return;
    }
    // GpuDriverV2 ring allocations guarantee disjoint non-overlapping slices across in-flight fences.
    std::memcpy(static_cast<uint8_t*>([it->second.buffer contents]) + dst_offset, data, size_bytes);
}

void MetalOpsV2::sUploadTextureSubrect(void* ctx, DongGpuHandleV2 tex,
                                       uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                       const void* data, size_t row_pitch_bytes) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_ || !data || w == 0u || h == 0u) return;
    auto it = self->impl_->textures.find(tex);
    if (it == self->impl_->textures.end() || !it->second.texture) return;
    auto& t = it->second;
    if (x >= t.width || y >= t.height || w > t.width - x || h > t.height - y) return;
    const size_t tight_pitch = static_cast<size_t>(w) * mtlBytesPerPixel(t.format);
    if (row_pitch_bytes < tight_pitch) return;

    // Stage through a command-buffer blit copy so GPU timeline ordering is preserved when uploading
    // into an atlas/video texture across consecutive pipelined frames.
    DONG_MTL_AUTORELEASEPOOL_BEGIN
    const size_t total_bytes = row_pitch_bytes * static_cast<size_t>(h);
    id<MTLBuffer> stage = [self->impl_->device newBufferWithBytes:data
                                                           length:total_bytes
                                                          options:MTLResourceStorageModeShared];
    if (!stage) {
        DONG_MTL_AUTORELEASEPOOL_END
        return;
    }
    id<MTLBlitCommandEncoder> blit = self->impl_->ensureBlitEncoder();
    if (blit) {
        [blit copyFromBuffer:stage
                sourceOffset:0u
           sourceBytesPerRow:row_pitch_bytes
         sourceBytesPerImage:total_bytes
                  sourceSize:MTLSizeMake(w, h, 1u)
                   toTexture:t.texture
            destinationSlice:0u
            destinationLevel:0u
           destinationOrigin:MTLOriginMake(x, y, 0u)];
    }
    DONG_MTL_RELEASE(stage);
    DONG_MTL_AUTORELEASEPOOL_END
}

void MetalOpsV2::sCopyTextureSubrect(void* ctx,
                                     DongGpuHandleV2 src_tex, uint32_t src_x, uint32_t src_y,
                                     DongGpuHandleV2 dst_tex, uint32_t dst_x, uint32_t dst_y,
                                     uint32_t w, uint32_t h) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_ || w == 0u || h == 0u || src_tex == dst_tex) return;
    if (self->impl_->in_render_pass) return;
    auto sit = self->impl_->textures.find(src_tex);
    auto dit = self->impl_->textures.find(dst_tex);
    if (sit == self->impl_->textures.end() || dit == self->impl_->textures.end() ||
        !sit->second.texture || !dit->second.texture) {
        return;
    }
    auto& st = sit->second;
    auto& dt = dit->second;
    if (src_x >= st.width || src_y >= st.height || dst_x >= dt.width || dst_y >= dt.height) return;
    const uint32_t cw = std::min({w, st.width - src_x, dt.width - dst_x});
    const uint32_t ch = std::min({h, st.height - src_y, dt.height - dst_y});
    if (cw == 0u || ch == 0u) return;

    DONG_MTL_AUTORELEASEPOOL_BEGIN
    id<MTLBlitCommandEncoder> blit = self->impl_->ensureBlitEncoder();
    if (blit) {
        [blit copyFromTexture:st.texture
                  sourceSlice:0u
                  sourceLevel:0u
                 sourceOrigin:MTLOriginMake(src_x, src_y, 0u)
                   sourceSize:MTLSizeMake(cw, ch, 1u)
                    toTexture:dt.texture
             destinationSlice:0u
             destinationLevel:0u
            destinationOrigin:MTLOriginMake(dst_x, dst_y, 0u)];
    }
    DONG_MTL_AUTORELEASEPOOL_END
}

void MetalOpsV2::sEndCopyPass(void* ctx) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_) return;
    self->impl_->closeActiveBlit();
    self->impl_->in_copy_pass = false;
}

void MetalOpsV2::sBeginRenderPass(void* ctx, DongGpuHandleV2 target_rt,
                                  const float clear_color[4], DongBool clear,
                                  uint32_t width, uint32_t height) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_ || width == 0u || height == 0u) return;
    auto* impl = self->impl_;
    auto it = impl->textures.find(target_rt);
    if (it == impl->textures.end() || !it->second.render_target || !it->second.texture) return;

    DONG_MTL_AUTORELEASEPOOL_BEGIN
    impl->closeActiveBlit();
    impl->closeActiveRender();
    id<MTLCommandBuffer> cb = impl->ensureCommandBuffer(true);
    if (!cb) {
        DONG_MTL_AUTORELEASEPOOL_END
        return;
    }

    auto& rt = it->second;
    const uint32_t clamped_w = std::min(width, rt.width);
    const uint32_t clamped_h = std::min(height, rt.height);

    MTLRenderPassDescriptor* rpd = [MTLRenderPassDescriptor renderPassDescriptor];
    rpd.colorAttachments[0].texture = rt.texture;
    rpd.colorAttachments[0].loadAction = (clear != DONG_FALSE) ? MTLLoadActionClear : MTLLoadActionLoad;
    rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
    if (clear != DONG_FALSE && clear_color) {
        rpd.colorAttachments[0].clearColor = MTLClearColorMake(
            clear_color[0], clear_color[1], clear_color[2], clear_color[3]);
    }

    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rpd];
    if (!enc) {
        DONG_MTL_AUTORELEASEPOOL_END
        return;
    }
#if !__has_feature(objc_arc)
    [enc retain];
#endif
    // Metal NDC +Y is UP and texture (0,0) is TOP-LEFT, matching all v2 shaders with standard positive viewport!
    [enc setViewport:MTLViewport{0.0, 0.0, static_cast<double>(clamped_w), static_cast<double>(clamped_h), 0.0, 1.0}];
    [enc setScissorRect:MTLScissorRect{0u, 0u, clamped_w, clamped_h}];

    impl->active_render = enc;
    impl->bound_pso = nil;
    impl->in_render_pass = true;
    impl->scissor_empty = false;
    impl->active_rt = target_rt;
    impl->active_rt_w = clamped_w;
    impl->active_rt_h = clamped_h;
    if (rt.mip_levels > 1u) rt.mipmaps_dirty = true;
    DONG_MTL_AUTORELEASEPOOL_END
}

void MetalOpsV2::sSetScissor(void* ctx, const DongGpuScissorV2* scissor) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_ || !self->impl_->in_render_pass || !self->impl_->active_render) return;
    MTLScissorRect sc{};
    if (scissor) {
        const int64_t rt_w = static_cast<int64_t>(self->impl_->active_rt_w);
        const int64_t rt_h = static_cast<int64_t>(self->impl_->active_rt_h);
        const int64_t x0 = std::clamp<int64_t>(scissor->x, 0, rt_w);
        const int64_t y0 = std::clamp<int64_t>(scissor->y, 0, rt_h);
        const int64_t x1 = std::clamp<int64_t>(static_cast<int64_t>(scissor->x) + scissor->w, x0, rt_w);
        const int64_t y1 = std::clamp<int64_t>(static_cast<int64_t>(scissor->y) + scissor->h, y0, rt_h);
        sc.x = static_cast<NSUInteger>(x0);
        sc.y = static_cast<NSUInteger>(y0);
        sc.width = static_cast<NSUInteger>(x1 - x0);
        sc.height = static_cast<NSUInteger>(y1 - y0);
        if (sc.width == 0u || sc.height == 0u) {
            self->impl_->scissor_empty = true;
            return;
        }
        self->impl_->scissor_empty = false;
    } else {
        self->impl_->scissor_empty = false;
        sc = MTLScissorRect{0u, 0u, self->impl_->active_rt_w, self->impl_->active_rt_h};
    }
    [self->impl_->active_render setScissorRect:sc];
}

void MetalOpsV2::sDrawInstanced(void* ctx, const DongGpuDrawDescV2* desc) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_ || !self->impl_->in_render_pass || !self->impl_->active_render ||
        self->impl_->scissor_empty || !desc) {
        return;
    }
    auto* impl = self->impl_;
    auto pit = impl->pipelines.find(desc->pipeline);
    if (pit == impl->pipelines.end() || !pit->second.pso) return;
    const auto& pipe = pit->second;

    if (impl->bound_pso != pipe.pso) {
        [impl->active_render setRenderPipelineState:pipe.pso];
        impl->bound_pso = pipe.pso;
    }

    for (size_t i = 0; i < desc->binding_count; ++i) {
        const auto& b = desc->bindings[i];
        if (b.slot >= kMaxMtlBindingsV2) continue;
        const NSUInteger idx = static_cast<NSUInteger>(pipe.slot_to_mtl_index[b.slot]);
        if (b.kind == DONG_GPU_BINDING_KIND_CONSTANT_BUFFER ||
            b.kind == DONG_GPU_BINDING_KIND_BUFFER) {
            auto bit = impl->buffers.find(b.handle);
            if (bit == impl->buffers.end() || !bit->second.buffer) return;
            [impl->active_render setVertexBuffer:bit->second.buffer offset:b.buffer_offset atIndex:idx];
            [impl->active_render setFragmentBuffer:bit->second.buffer offset:b.buffer_offset atIndex:idx];
        } else if (b.kind == DONG_GPU_BINDING_KIND_TEXTURE) {
            if (b.handle == impl->active_rt) return;
            auto tit = impl->textures.find(b.handle);
            if (tit == impl->textures.end() || !tit->second.texture) return;
            [impl->active_render setVertexTexture:tit->second.texture atIndex:idx];
            [impl->active_render setFragmentTexture:tit->second.texture atIndex:idx];
        } else if (b.kind == DONG_GPU_BINDING_KIND_SAMPLER) {
            auto sit = impl->samplers.find(b.handle);
            if (sit == impl->samplers.end() || !sit->second) return;
            [impl->active_render setVertexSamplerState:sit->second atIndex:idx];
            [impl->active_render setFragmentSamplerState:sit->second atIndex:idx];
        }
    }

    const MTLPrimitiveType prim = pipe.triangle_strip ? MTLPrimitiveTypeTriangleStrip : MTLPrimitiveTypeTriangle;
    [impl->active_render drawPrimitives:prim
                            vertexStart:0u
                            vertexCount:desc->vertex_count
                          instanceCount:desc->instance_count
                           baseInstance:desc->first_instance];
}

void MetalOpsV2::sEndRenderPass(void* ctx) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_) return;
    self->impl_->closeActiveRender();
}

uint64_t MetalOpsV2::sSubmitAndSignal(void* ctx) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_) return 0u;
    auto* impl = self->impl_;
    if (!impl->active_cmd) {
        return impl->last_submitted_fence;
    }

    DONG_MTL_AUTORELEASEPOOL_BEGIN
    impl->closeActiveRender();
    impl->closeActiveBlit();
    impl->in_copy_pass = false;

    const uint64_t fval = impl->next_fence++;
    const bool release_sem = impl->active_cmd_holds_sem;
    dispatch_semaphore_t sem = impl->frame_semaphore;
    dispatch_semaphore_t wait_ev = impl->fence_wait_event;
    std::atomic<uint64_t>* done_ptr = &impl->completed_fence;

    id<MTLCommandBuffer> cb = impl->active_cmd;
    impl->active_cmd = nil;
    impl->active_cmd_holds_sem = false;

    [cb addCompletedHandler:^(id<MTLCommandBuffer>) {
        uint64_t cur = done_ptr->load(std::memory_order_relaxed);
        while (fval > cur && !done_ptr->compare_exchange_weak(cur, fval, std::memory_order_release)) {}
        if (release_sem && sem) {
            dispatch_semaphore_signal(sem);
        }
        if (wait_ev) {
            dispatch_semaphore_signal(wait_ev);
        }
    }];
    [cb commit];
    DONG_MTL_RELEASE(cb);

    impl->last_submitted_fence = fval;
    ++impl->command_submit_count;
    impl->reapDeferred(false);
    DONG_MTL_AUTORELEASEPOOL_END
    return fval;
}

uint64_t MetalOpsV2::sQueryCompletedFence(void* ctx) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_) return 0u;
    self->impl_->reapDeferred(false);
    return self->impl_->completed_fence.load(std::memory_order_acquire);
}

void MetalOpsV2::sWaitFence(void* ctx, uint64_t fence_value) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !self->impl_ || fence_value == 0u) return;
    auto* impl = self->impl_;
    while (impl->completed_fence.load(std::memory_order_acquire) < fence_value) {
        if (fence_value > impl->last_submitted_fence) break;
        dispatch_semaphore_wait(impl->fence_wait_event,
                                dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_MSEC));
    }
    impl->reapDeferred(false);
}

DongBool MetalOpsV2::sAttachSurface(void* ctx, const DongGpuSurfaceDescV2* desc) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (!self || !desc || desc->struct_size < sizeof(DongGpuSurfaceDescV2) ||
        desc->kind != DONG_GPU_SURFACE_CAMETALLAYER) {
        return DONG_FALSE;
    }
    self->setVsync(desc->vsync != DONG_FALSE);
    return self->attachMetalLayer(desc->handle_a, desc->width, desc->height, desc->dpi_scale)
               ? DONG_TRUE : DONG_FALSE;
}

DongBool MetalOpsV2::sResizeSurface(void* ctx, uint32_t width, uint32_t height, float dpi_scale) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    return (self && self->resizeSurface(width, height, dpi_scale)) ? DONG_TRUE : DONG_FALSE;
}

void MetalOpsV2::sSetSurfaceVsync(void* ctx, DongBool enabled) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (self) self->setVsync(enabled != DONG_FALSE);
}

DongBool MetalOpsV2::sPresentSurfaceTexture(void* ctx, DongGpuHandleV2 src_rgba_tex) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    return (self && self->presentTexture(src_rgba_tex)) ? DONG_TRUE : DONG_FALSE;
}

void MetalOpsV2::sDetachSurface(void* ctx) {
    auto* self = static_cast<MetalOpsV2*>(ctx);
    if (self) self->detachSurface();
}

DongBool MetalOpsV2::sHasSurface(const void* ctx) {
    const auto* self = static_cast<const MetalOpsV2*>(ctx);
    return (self && self->hasSurface()) ? DONG_TRUE : DONG_FALSE;
}

} // namespace dong::gpu_backend::v2

#else // !defined(__APPLE__) || defined(__wasm__)

namespace dong::gpu_backend::v2 {

struct MetalOpsV2::Impl {};

MetalOpsV2::~MetalOpsV2() { shutdown(); }
bool MetalOpsV2::init(const MetalOpsV2Config&) { return false; }
void MetalOpsV2::shutdown() { impl_ = nullptr; initialized_ = false; device_name_[0] = '\0'; }
DongGpuOpsV2 MetalOpsV2::ops() noexcept { return {}; }
DongGpuSurfaceOpsV2 MetalOpsV2::surfaceOps() noexcept { return {}; }
void* MetalOpsV2::nativeDevice() const noexcept { return nullptr; }
void* MetalOpsV2::nativeCommandQueue() const noexcept { return nullptr; }
void* MetalOpsV2::nativeTexture(DongGpuHandleV2) const noexcept { return nullptr; }
DongGpuHandleV2 MetalOpsV2::createOffscreenTarget(uint32_t, uint32_t, DongGpuTextureFormatV2, bool) { return kInvalidGpuHandleV2; }
void MetalOpsV2::destroyOffscreenTarget(DongGpuHandleV2) {}
bool MetalOpsV2::readbackTextureRGBA8(DongGpuHandleV2, std::vector<uint8_t>&, uint32_t&, uint32_t&) { return false; }
void MetalOpsV2::setVsync(bool) noexcept {}
bool MetalOpsV2::attachMetalLayer(void*, uint32_t, uint32_t, float) { return false; }
bool MetalOpsV2::resizeSurface(uint32_t, uint32_t, float) { return false; }
bool MetalOpsV2::presentTexture(DongGpuHandleV2) { return false; }
void MetalOpsV2::detachSurface() {}
bool MetalOpsV2::hasSurface() const noexcept { return false; }
bool MetalOpsV2::renderScene3DFrame(DongGpuHandleV2, const Scene3DPassDescV2&) { return false; }
MetalOpsV2LiveCounts MetalOpsV2::liveCounts() const noexcept { return {}; }
uint64_t MetalOpsV2::commandSubmitCount() const noexcept { return 0u; }

DongGpuHandleV2 MetalOpsV2::sCreateBuffer(void*, const DongGpuBufferDescV2*) { return kInvalidGpuHandleV2; }
void MetalOpsV2::sDestroyBuffer(void*, DongGpuHandleV2) {}
DongGpuHandleV2 MetalOpsV2::sCreateTexture(void*, const DongGpuTextureDescV2*) { return kInvalidGpuHandleV2; }
void MetalOpsV2::sDestroyTexture(void*, DongGpuHandleV2) {}
DongGpuHandleV2 MetalOpsV2::sCreateSampler(void*, DongGpuSamplerFilterV2) { return kInvalidGpuHandleV2; }
void MetalOpsV2::sDestroySampler(void*, DongGpuHandleV2) {}
DongGpuHandleV2 MetalOpsV2::sCreatePipeline(void*, const DongGpuPipelineDescV2*) { return kInvalidGpuHandleV2; }
void MetalOpsV2::sDestroyPipeline(void*, DongGpuHandleV2) {}
void MetalOpsV2::sBeginCopyPass(void*) {}
void MetalOpsV2::sUploadBufferRegion(void*, DongGpuHandleV2, size_t, const void*, size_t) {}
void MetalOpsV2::sUploadTextureSubrect(void*, DongGpuHandleV2, uint32_t, uint32_t, uint32_t, uint32_t, const void*, size_t) {}
void MetalOpsV2::sCopyTextureSubrect(void*, DongGpuHandleV2, uint32_t, uint32_t, DongGpuHandleV2, uint32_t, uint32_t, uint32_t, uint32_t) {}
void MetalOpsV2::sEndCopyPass(void*) {}
void MetalOpsV2::sBeginRenderPass(void*, DongGpuHandleV2, const float[4], DongBool, uint32_t, uint32_t) {}
void MetalOpsV2::sSetScissor(void*, const DongGpuScissorV2*) {}
void MetalOpsV2::sDrawInstanced(void*, const DongGpuDrawDescV2*) {}
void MetalOpsV2::sEndRenderPass(void*) {}
uint64_t MetalOpsV2::sSubmitAndSignal(void*) { return 0u; }
uint64_t MetalOpsV2::sQueryCompletedFence(void*) { return 0u; }
void MetalOpsV2::sWaitFence(void*, uint64_t) {}
DongGpuHandleV2 MetalOpsV2::sImportExternalTexture(void*, const DongGpuExternalTextureDescV2*) { return kInvalidGpuHandleV2; }
void MetalOpsV2::sReleaseExternalTexture(void*, DongGpuHandleV2) {}
DongBool MetalOpsV2::sReadbackTextureRGBA8(void*, DongGpuHandleV2, uint8_t*, size_t, uint32_t*, uint32_t*) { return DONG_FALSE; }
DongBool MetalOpsV2::sAttachSurface(void*, const DongGpuSurfaceDescV2*) { return DONG_FALSE; }
DongBool MetalOpsV2::sResizeSurface(void*, uint32_t, uint32_t, float) { return DONG_FALSE; }
void MetalOpsV2::sSetSurfaceVsync(void*, DongBool) {}
DongBool MetalOpsV2::sPresentSurfaceTexture(void*, DongGpuHandleV2) { return DONG_FALSE; }
void MetalOpsV2::sDetachSurface(void*) {}
DongBool MetalOpsV2::sHasSurface(const void*) { return DONG_FALSE; }

} // namespace dong::gpu_backend::v2

#endif
