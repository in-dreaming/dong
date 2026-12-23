#ifndef DONG_AUDIO_SINK_V2_H
#define DONG_AUDIO_SINK_V2_H

/*
 * Dong Audio Sink v2 (Pure C11 / C++20 ABI)
 *
 * Cross-platform low-latency interleaved f32 PCM output & played-sample master
 * clock with zero mandatory external link dependencies:
 *   - Windows: WASAPI shared-mode (loaded dynamically via ole32.dll + local GUIDs)
 *   - macOS / iOS: CoreAudio AudioQueue
 *   - Linux (non-Android): dlopen libpulse-simple.so.0 -> libasound.so.2 fallback
 *   - Android: dlopen libaaudio.so
 *   - WebAssembly: single-threaded host-callback / virtual clock (zero threads)
 *   - All platforms: monotonic virtual-clock fallback when no endpoint is present
 *     or host mixer callback hook for Godot / game engine master audio buses.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef DONG_API
#if defined(_WIN32) || defined(_WIN64)
    #ifdef DONG_BUILDING_DLL
        #define DONG_API __declspec(dllexport)
    #elif defined(DONG_STATIC)
        #define DONG_API
    #else
        #define DONG_API __declspec(dllimport)
    #endif
#else
    #define DONG_API __attribute__((visibility("default")))
#endif
#endif

#if defined(__cplusplus)
#define DONG_AUDIO_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define DONG_AUDIO_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

#define DONG_AUDIO_SINK_V2_API_VERSION 1u

typedef struct DongAudioSinkV2 DongAudioSinkV2;

typedef int32_t DongAudioResult;
enum {
    DONG_AUDIO_OK                = 0,
    DONG_AUDIO_ERR_INVALID_ARG   = -1,
    DONG_AUDIO_ERR_UNSUPPORTED   = -2,
    DONG_AUDIO_ERR_DEVICE        = -3,
    DONG_AUDIO_ERR_OUT_OF_MEMORY = -4
};

typedef uint32_t DongAudioBackendKind;
enum {
    DONG_AUDIO_BACKEND_NONE          = 0u,
    DONG_AUDIO_BACKEND_VIRTUAL       = 1u,
    DONG_AUDIO_BACKEND_HOST_CALLBACK = 2u,
    DONG_AUDIO_BACKEND_WASAPI        = 3u,
    DONG_AUDIO_BACKEND_COREAUDIO     = 4u,
    DONG_AUDIO_BACKEND_PULSE         = 5u,
    DONG_AUDIO_BACKEND_ALSA          = 6u,
    DONG_AUDIO_BACKEND_AAUDIO        = 7u
};

typedef struct DongAudioSinkConfigV2 {
    uint32_t sample_rate;            /* 0 defaults to 48000 Hz */
    uint32_t channels;               /* 0 defaults to 2 (stereo) */
    uint32_t ring_capacity_frames;   /* 0 defaults to sample_rate (1 second) */
    uint32_t allow_virtual_fallback; /* 1 = fall back to steady_clock virtual sink if no audio device */
} DongAudioSinkConfigV2;

/*
 * Host engine mixer callback registered via dong_audio_sink_v2_set_host_callback().
 * Invoked synchronously when interleaved f32 PCM is queued (volume/mute already applied).
 *
 * Return the number of frames immediately consumed/mixed by the host (0..frame_count):
 *   - Returning frame_count advances the master sample clock immediately and consumes
 *     those frames from the internal ring (push-mix mode).
 *   - Returning 0 leaves the frames buffered in the ring so the host's real-time audio
 *     thread can pull them via dong_audio_sink_v2_pull_pcm() (pull-mix mode).
 */
typedef uint32_t (*DongAudioHostMixCallbackV2)(void* user_data,
                                               const float* interleaved_pcm,
                                               uint32_t frame_count,
                                               uint32_t channels,
                                               uint32_t sample_rate);

DONG_AUDIO_STATIC_ASSERT(sizeof(DongAudioResult) == 4, "DongAudioResult must be 4 bytes");
DONG_AUDIO_STATIC_ASSERT(sizeof(DongAudioBackendKind) == 4, "DongAudioBackendKind must be 4 bytes");
DONG_AUDIO_STATIC_ASSERT(sizeof(DongAudioSinkConfigV2) == 16, "DongAudioSinkConfigV2 must be 16 bytes");

DONG_API DongAudioSinkV2* dong_audio_sink_v2_create(const DongAudioSinkConfigV2* config);
DONG_API void dong_audio_sink_v2_destroy(DongAudioSinkV2* sink);

DONG_API DongAudioBackendKind dong_audio_sink_v2_get_backend(const DongAudioSinkV2* sink);
DONG_API uint32_t dong_audio_sink_v2_get_sample_rate(const DongAudioSinkV2* sink);
DONG_API uint32_t dong_audio_sink_v2_get_channels(const DongAudioSinkV2* sink);

DONG_API DongAudioResult dong_audio_sink_v2_start(DongAudioSinkV2* sink);
DONG_API DongAudioResult dong_audio_sink_v2_pause(DongAudioSinkV2* sink);
DONG_API DongAudioResult dong_audio_sink_v2_flush(DongAudioSinkV2* sink, uint64_t new_base_pts_us);

DONG_API DongAudioResult dong_audio_sink_v2_set_volume(DongAudioSinkV2* sink, float volume);
DONG_API float dong_audio_sink_v2_get_volume(const DongAudioSinkV2* sink);
DONG_API DongAudioResult dong_audio_sink_v2_set_muted(DongAudioSinkV2* sink, uint32_t muted);
DONG_API uint32_t dong_audio_sink_v2_get_muted(const DongAudioSinkV2* sink);

/*
 * Queue interleaved f32 PCM into the sink. Performs linear sample-rate conversion
 * and mono/stereo/multi-channel adaptation automatically when src_channels or
 * src_sample_rate differ from the sink format.
 */
DONG_API DongAudioResult dong_audio_sink_v2_write_pcm(DongAudioSinkV2* sink,
                                                      const float* interleaved_pcm,
                                                      uint32_t frame_count,
                                                      uint32_t src_channels,
                                                      uint32_t src_sample_rate,
                                                      uint64_t pts_us,
                                                      uint32_t* out_frames_written);

DONG_API uint32_t dong_audio_sink_v2_available_frames(const DongAudioSinkV2* sink);
DONG_API uint32_t dong_audio_sink_v2_queued_frames(const DongAudioSinkV2* sink);

/*
 * Played-sample master clock in microseconds:
 *   base_pts_us + played_samples_on_device_or_bus * 1_000_000 / sample_rate
 */
DONG_API uint64_t dong_audio_sink_v2_get_clock_us(const DongAudioSinkV2* sink);

/*
 * Attach or clear (callback == NULL) a host engine mixer hook.
 * When attached, OS audio output is suspended so PCM routes exclusively to the host bus.
 */
DONG_API DongAudioResult dong_audio_sink_v2_set_host_callback(DongAudioSinkV2* sink,
                                                              DongAudioHostMixCallbackV2 callback,
                                                              void* user_data);

/*
 * Pull buffered interleaved f32 PCM (volume/mute already applied) into a host audio bus
 * buffer and advance the played-sample master clock by *out_frames_read.
 */
DONG_API DongAudioResult dong_audio_sink_v2_pull_pcm(DongAudioSinkV2* sink,
                                                     float* out_interleaved_pcm,
                                                     uint32_t max_frames,
                                                     uint32_t* out_frames_read,
                                                     uint64_t* out_pts_us);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* DONG_AUDIO_SINK_V2_H */
