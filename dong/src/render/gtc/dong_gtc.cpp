#include "dong_gtc.h"

#include "dong_gtc_format_map.hpp"

#include <cstring>
#include <new>
#include <string>
#include "core/dong_threading.hpp"

namespace {

using CanEncodeFn = int (*)(void*, DongImageFormat, DongImageFormat);
using EncodeRgbaFn = DongImageDecoderResult (*)(void*, const DongDecodedImage*, DongImageFormat,
                                                const DongEncodeOptions*, DongDecodedImage*);
using CompressRegionFn = int (*)(void*, const uint8_t*, uint32_t, uint32_t, DongImageFormat, void*, uint32_t,
                                 uint32_t);

dong::Mutex g_default_mutex;
DongGtcContext* g_default_ctx = nullptr;
CanEncodeFn g_in_dreaming_can_encode = nullptr;
EncodeRgbaFn g_in_dreaming_encode_rgba = nullptr;
CompressRegionFn g_in_dreaming_compress_region = nullptr;

std::string default_shader_dir() {
#ifdef DONG_GTC_SHADER_DIR
    return DONG_GTC_SHADER_DIR;
#else
    return "third_party/gpu_texture_compress/sdk/shaders";
#endif
}

} // namespace

struct DongGtcContext {
    DongGtcBackendKind backend = DONG_GTC_BACKEND_IN_DREAMING_GPU;
    void* native_device = nullptr;
    std::string shader_dir;

    CanEncodeFn in_dreaming_can_encode = nullptr;
    EncodeRgbaFn in_dreaming_encode_rgba = nullptr;
    CompressRegionFn in_dreaming_compress_region = nullptr;
};

void dong_gtc_register_in_dreaming_callbacks(
    int (*can_encode)(void*, DongImageFormat, DongImageFormat),
    DongImageDecoderResult (*encode_rgba)(void*, const DongDecodedImage*, DongImageFormat,
                                          const DongEncodeOptions*, DongDecodedImage*),
    int (*compress_region)(void*, const uint8_t*, uint32_t, uint32_t, DongImageFormat, void*, uint32_t,
                           uint32_t)) {
    dong::LockGuard<dong::Mutex> lock(g_default_mutex);
    g_in_dreaming_can_encode = can_encode;
    g_in_dreaming_encode_rgba = encode_rgba;
    g_in_dreaming_compress_region = compress_region;
    if (g_default_ctx && g_default_ctx->backend == DONG_GTC_BACKEND_IN_DREAMING_GPU) {
        g_default_ctx->in_dreaming_can_encode = can_encode;
        g_default_ctx->in_dreaming_encode_rgba = encode_rgba;
        g_default_ctx->in_dreaming_compress_region = compress_region;
    }
}

DongGtcContext* dong_gtc_create(void* native_device, DongGtcBackendKind backend) {
    if (!native_device) {
        return nullptr;
    }
    auto* ctx = new (std::nothrow) DongGtcContext();
    if (!ctx) {
        return nullptr;
    }
    ctx->backend = backend;
    ctx->native_device = native_device;
    ctx->shader_dir = default_shader_dir();
    if (backend == DONG_GTC_BACKEND_IN_DREAMING_GPU) {
        dong::LockGuard<dong::Mutex> lock(g_default_mutex);
        ctx->in_dreaming_can_encode = g_in_dreaming_can_encode;
        ctx->in_dreaming_encode_rgba = g_in_dreaming_encode_rgba;
        ctx->in_dreaming_compress_region = g_in_dreaming_compress_region;
    }
    return ctx;
}

void dong_gtc_destroy(DongGtcContext* ctx) {
    if (!ctx) {
        return;
    }
    {
        dong::LockGuard<dong::Mutex> lock(g_default_mutex);
        if (g_default_ctx == ctx) {
            g_default_ctx = nullptr;
        }
    }
    delete ctx;
}

void dong_gtc_set_default(DongGtcContext* ctx) {
    dong::LockGuard<dong::Mutex> lock(g_default_mutex);
    g_default_ctx = ctx;
    if (g_default_ctx && g_default_ctx->backend == DONG_GTC_BACKEND_IN_DREAMING_GPU) {
        if (!g_default_ctx->in_dreaming_can_encode) {
            g_default_ctx->in_dreaming_can_encode = g_in_dreaming_can_encode;
        }
        if (!g_default_ctx->in_dreaming_encode_rgba) {
            g_default_ctx->in_dreaming_encode_rgba = g_in_dreaming_encode_rgba;
        }
        if (!g_default_ctx->in_dreaming_compress_region) {
            g_default_ctx->in_dreaming_compress_region = g_in_dreaming_compress_region;
        }
    }
}

DongGtcContext* dong_gtc_get_default(void) {
    dong::LockGuard<dong::Mutex> lock(g_default_mutex);
    return g_default_ctx;
}

int dong_gtc_can_encode(DongGtcContext* ctx, DongImageFormat src_format, DongImageFormat dst_format) {
    if (src_format != DONG_IMAGE_FORMAT_RGBA8) {
        return 0;
    }
    if (!dong_image_format_is_compressed(dst_format)) {
        return 0;
    }
    if (!ctx) {
        return 0;
    }
    if (ctx->backend == DONG_GTC_BACKEND_IN_DREAMING_GPU && ctx->in_dreaming_can_encode) {
        return ctx->in_dreaming_can_encode(ctx->native_device, src_format, dst_format);
    }
    return 0;
}

DongImageDecoderResult dong_gtc_encode_rgba(DongGtcContext* ctx, const DongDecodedImage* src,
                                            DongImageFormat dst_format, const DongEncodeOptions* options,
                                            DongDecodedImage* out_image) {
    if (!ctx || !src || !src->data || !out_image) {
        return DONG_IMAGE_ERR_INVALID_ARG;
    }
    if (src->format != DONG_IMAGE_FORMAT_RGBA8) {
        return DONG_IMAGE_ERR_UNSUPPORTED_FORMAT;
    }
    if (ctx->backend == DONG_GTC_BACKEND_IN_DREAMING_GPU && ctx->in_dreaming_encode_rgba) {
        return ctx->in_dreaming_encode_rgba(ctx->native_device, src, dst_format, options, out_image);
    }
    return DONG_IMAGE_ERR_UNSUPPORTED_FORMAT;
}

int dong_gtc_compress_to_texture_region_gpu(DongGtcContext* ctx, const uint8_t* rgba_pixels,
                                            uint32_t src_width, uint32_t src_height,
                                            DongImageFormat dst_format, void* dst_gpu_texture,
                                            uint32_t dst_x, uint32_t dst_y) {
    if (!ctx || ctx->backend != DONG_GTC_BACKEND_IN_DREAMING_GPU || !rgba_pixels || !dst_gpu_texture) {
        return 0;
    }
    if (ctx->in_dreaming_compress_region) {
        return ctx->in_dreaming_compress_region(ctx->native_device, rgba_pixels, src_width, src_height,
                                                dst_format, dst_gpu_texture, dst_x, dst_y);
    }
    return 0;
}

size_t dong_gtc_compressed_size(uint32_t width, uint32_t height, DongImageFormat format) {
    return dong::gtc_internal::compressed_size_for_format(width, height, format);
}
