#ifndef DONG_VIDEO_PROVIDER_H
#define DONG_VIDEO_PROVIDER_H

/*
 * Dong Video Provider ABI (M7-1)
 *
 * Pure C11 / C++20 interface for external texture injection, NV12/I420 YUV plane
 * transfer, and optional platform-native hardware decode plugins
 * (MediaFoundation, VideoToolbox, MediaCodec, pl_mpeg, or host game engine).
 *
 * Strictly zero FFmpeg and zero SDL3 dependencies.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__cplusplus)
#define DONG_VIDEO_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define DONG_VIDEO_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

#define DONG_VIDEO_PROVIDER_API_VERSION 1u
#define DONG_VIDEO_MAX_PLANES 3u

/* Opaque per-stream decoder instance returned by open/open_memory. */
typedef struct DongVideoDecoder DongVideoDecoder;

/* Fixed-width enum aliases for strict C/C++ ABI stability. */
typedef uint32_t DongVideoPlaneFormat;
enum {
    DONG_VIDEO_FORMAT_UNKNOWN          = 0u,
    DONG_VIDEO_FORMAT_RGBA8            = 1u, /* 1 packed RGBA8 plane */
    DONG_VIDEO_FORMAT_BGRA8            = 2u, /* 1 packed BGRA8 plane */
    DONG_VIDEO_FORMAT_NV12             = 3u, /* 2 planes: Y (R8), interleaved UV (RG8) */
    DONG_VIDEO_FORMAT_NV21             = 4u, /* 2 planes: Y (R8), interleaved VU (RG8) */
    DONG_VIDEO_FORMAT_I420             = 5u, /* 3 planes: Y (R8), U (R8), V (R8) */
    DONG_VIDEO_FORMAT_EXTERNAL_TEXTURE = 6u  /* Opaque host GPU texture handle */
};

typedef uint32_t DongVideoColorSpace;
enum {
    DONG_VIDEO_COLOR_SPACE_UNSPECIFIED = 0u,
    DONG_VIDEO_COLOR_SPACE_BT601       = 1u,
    DONG_VIDEO_COLOR_SPACE_BT709       = 2u,
    DONG_VIDEO_COLOR_SPACE_BT2020      = 3u,
    DONG_VIDEO_COLOR_SPACE_SRGB        = 4u
};

typedef uint32_t DongVideoColorRange;
enum {
    DONG_VIDEO_COLOR_RANGE_UNKNOWN = 0u,
    DONG_VIDEO_COLOR_RANGE_LIMITED = 1u, /* Studio swing (16..235 luma) */
    DONG_VIDEO_COLOR_RANGE_FULL    = 2u  /* Full swing (0..255) */
};

typedef uint32_t DongVideoFrameFlags;
enum {
    DONG_VIDEO_FRAME_FLAG_NONE          = 0u,
    DONG_VIDEO_FRAME_FLAG_KEYFRAME      = 1u << 0,
    DONG_VIDEO_FRAME_FLAG_HDR           = 1u << 1,
    DONG_VIDEO_FRAME_FLAG_PREMULTIPLIED = 1u << 2,
    DONG_VIDEO_FRAME_FLAG_FLIP_Y        = 1u << 3,
    DONG_VIDEO_FRAME_FLAG_END_OF_STREAM = 1u << 4
};

typedef uint32_t DongVideoCaps;
enum {
    DONG_VIDEO_CAP_NONE             = 0u,
    DONG_VIDEO_CAP_HARDWARE         = 1u << 0,
    DONG_VIDEO_CAP_EXTERNAL_TEXTURE = 1u << 1,
    DONG_VIDEO_CAP_YUV_PLANES       = 1u << 2,
    DONG_VIDEO_CAP_SEEK             = 1u << 3,
    DONG_VIDEO_CAP_LOOP             = 1u << 4
};

typedef int32_t DongVideoResult;
enum {
    DONG_VIDEO_OK                 = 0,
    DONG_VIDEO_WOULD_BLOCK        = 1,
    DONG_VIDEO_EOF                = 2,
    DONG_VIDEO_ERR_INVALID_ARG    = -1,
    DONG_VIDEO_ERR_UNSUPPORTED    = -2,
    DONG_VIDEO_ERR_IO             = -3,
    DONG_VIDEO_ERR_DECODE         = -4,
    DONG_VIDEO_ERR_OUT_OF_MEMORY  = -5,
    DONG_VIDEO_ERR_INTERNAL       = -100
};

/*
 * Describes one CPU-accessible pixel plane (packed RGBA/BGRA, Y, U, V, or UV).
 * For DONG_VIDEO_FORMAT_EXTERNAL_TEXTURE, plane_count is 0 and external_texture
 * on DongVideoFrameDesc carries the opaque host GPU resource handle.
 */
typedef struct DongVideoPlane {
    const uint8_t* data;
    size_t         size;
    uint32_t       stride;
    uint32_t       width;
    uint32_t       height;
    uint32_t       reserved;
} DongVideoPlane;

/*
 * Describes one decoded video frame delivered by a host engine or decoder plugin.
 * Must be returned via vtable->release_frame() once consumed by the renderer.
 */
typedef struct DongVideoFrameDesc {
    uint32_t             width;
    uint32_t             height;
    DongVideoPlaneFormat format;
    DongVideoColorSpace  color_space;
    DongVideoColorRange  color_range;
    uint32_t             flags;
    uint32_t             plane_count;
    uint32_t             reserved0;
    uint64_t             pts_us;
    uint64_t             duration_us;
    uint64_t             external_texture;    /* Host GPU texture handle/ID when EXTERNAL_TEXTURE */
    uint64_t             external_sync_value; /* Optional timeline fence/semaphore value */
    DongVideoPlane       planes[DONG_VIDEO_MAX_PLANES];
    void*                frame_token;         /* Producer-private token passed back to release_frame */
    uint64_t             reserved1;
} DongVideoFrameDesc;

typedef struct DongVideoStreamInfo {
    uint32_t             width;
    uint32_t             height;
    uint32_t             fps_num;
    uint32_t             fps_den;
    uint64_t             duration_us; /* 0 if live or unknown */
    DongVideoPlaneFormat format;
    DongVideoColorSpace  color_space;
    DongVideoColorRange  color_range;
    uint32_t             flags;       /* Reserved stream flags (0) */
} DongVideoStreamInfo;

typedef struct DongVideoStats {
    uint64_t decoded_frames;
    uint64_t dropped_frames;
    uint64_t last_pts_us;
    uint32_t is_hardware_accelerated;
    uint32_t reserved;
} DongVideoStats;

/*
 * Decoder plugin / host provider vtable.
 * All optional callbacks may be NULL (check before calling).
 * open/open_memory/close/acquire_frame/release_frame are required for pull-based playback.
 */
typedef struct DongVideoDecoderVTable {
    uint32_t api_version;            /* Must be DONG_VIDEO_PROVIDER_API_VERSION */
    uint32_t struct_size;            /* Must be sizeof(DongVideoDecoderVTable) */
    uint32_t supported_formats_mask; /* Bitmask of (1u << DongVideoPlaneFormat) */
    uint32_t capabilities;           /* Bitmask of DongVideoCaps */
    const char* name;                /* Static UTF-8 backend name, e.g. "mediafoundation" */

    DongVideoResult (*open)(void* ctx, const char* uri, DongVideoDecoder** out_decoder);
    DongVideoResult (*open_memory)(void* ctx, const void* data, size_t size,
                                   const char* mime_hint, DongVideoDecoder** out_decoder);
    void            (*close)(DongVideoDecoder* decoder);

    DongVideoResult (*get_info)(const DongVideoDecoder* decoder, DongVideoStreamInfo* out_info);
    DongVideoResult (*acquire_frame)(DongVideoDecoder* decoder, uint64_t target_pts_us,
                                     DongVideoFrameDesc* out_frame);
    void            (*release_frame)(DongVideoDecoder* decoder, const DongVideoFrameDesc* frame);

    DongVideoResult (*seek)(DongVideoDecoder* decoder, uint64_t pts_us);
    DongVideoResult (*set_looping)(DongVideoDecoder* decoder, uint32_t loop);
    void            (*set_paused)(DongVideoDecoder* decoder, uint32_t paused);
    DongVideoResult (*get_stats)(const DongVideoDecoder* decoder, DongVideoStats* out_stats);

    void* reserved[4];
} DongVideoDecoderVTable;

typedef struct DongVideoProvider {
    const DongVideoDecoderVTable* vtable;
    void*                         ctx;
} DongVideoProvider;

/* ABI layout assertions */
DONG_VIDEO_STATIC_ASSERT(sizeof(DongVideoPlaneFormat) == 4, "DongVideoPlaneFormat must be 4 bytes");
DONG_VIDEO_STATIC_ASSERT(sizeof(DongVideoColorSpace) == 4, "DongVideoColorSpace must be 4 bytes");
DONG_VIDEO_STATIC_ASSERT(sizeof(DongVideoColorRange) == 4, "DongVideoColorRange must be 4 bytes");
DONG_VIDEO_STATIC_ASSERT(sizeof(DongVideoResult) == 4, "DongVideoResult must be 4 bytes");
DONG_VIDEO_STATIC_ASSERT(sizeof(DongVideoStreamInfo) == 40, "DongVideoStreamInfo must be 40 bytes");
DONG_VIDEO_STATIC_ASSERT(sizeof(DongVideoStats) == 32, "DongVideoStats must be 32 bytes");
DONG_VIDEO_STATIC_ASSERT(offsetof(DongVideoFrameDesc, width) == 0, "width offset");
DONG_VIDEO_STATIC_ASSERT(offsetof(DongVideoFrameDesc, height) == 4, "height offset");
DONG_VIDEO_STATIC_ASSERT(offsetof(DongVideoFrameDesc, format) == 8, "format offset");
DONG_VIDEO_STATIC_ASSERT(offsetof(DongVideoFrameDesc, color_space) == 12, "color_space offset");
DONG_VIDEO_STATIC_ASSERT(offsetof(DongVideoFrameDesc, color_range) == 16, "color_range offset");
DONG_VIDEO_STATIC_ASSERT(offsetof(DongVideoFrameDesc, flags) == 20, "flags offset");
DONG_VIDEO_STATIC_ASSERT(offsetof(DongVideoFrameDesc, plane_count) == 24, "plane_count offset");
DONG_VIDEO_STATIC_ASSERT(offsetof(DongVideoFrameDesc, pts_us) == 32, "pts_us offset");
DONG_VIDEO_STATIC_ASSERT(offsetof(DongVideoFrameDesc, duration_us) == 40, "duration_us offset");
DONG_VIDEO_STATIC_ASSERT(offsetof(DongVideoFrameDesc, external_texture) == 48, "external_texture offset");
DONG_VIDEO_STATIC_ASSERT(offsetof(DongVideoFrameDesc, external_sync_value) == 56, "external_sync_value offset");
DONG_VIDEO_STATIC_ASSERT(offsetof(DongVideoFrameDesc, planes) == 64, "planes offset");

#if defined(UINTPTR_MAX) && UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFULL
DONG_VIDEO_STATIC_ASSERT(sizeof(DongVideoPlane) == 32, "DongVideoPlane must be 32 bytes on 64-bit");
DONG_VIDEO_STATIC_ASSERT(sizeof(DongVideoFrameDesc) == 176, "DongVideoFrameDesc must be 176 bytes on 64-bit");
DONG_VIDEO_STATIC_ASSERT(offsetof(DongVideoFrameDesc, frame_token) == 160, "frame_token offset on 64-bit");
DONG_VIDEO_STATIC_ASSERT(sizeof(DongVideoProvider) == 16, "DongVideoProvider must be 16 bytes on 64-bit");
#endif

#ifdef __cplusplus
}
#endif

#endif /* DONG_VIDEO_PROVIDER_H */
