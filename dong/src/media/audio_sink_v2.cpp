// Match platform.c: allow standalone static compilation without -DDONG_STATIC=1 on Win32.
#if defined(_WIN32) || defined(_WIN64)
    #ifdef DONG_BUILDING_DLL
        #define DONG_API __declspec(dllexport)
    #else
        #define DONG_API
    #endif
#else
    #define DONG_API __attribute__((visibility("default")))
#endif

#include "audio_sink_v2.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#if !defined(__wasm__)
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

#if defined(_WIN32) && !defined(__wasm__)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <ksmedia.h>
#elif defined(__APPLE__) && !defined(__wasm__)
#include <AudioToolbox/AudioQueue.h>
#elif defined(__linux__) && !defined(__wasm__)
#include <dlfcn.h>
#endif

namespace {

uint64_t mulDivU64(uint64_t value, uint64_t num, uint64_t den) noexcept {
    if (den == 0ULL) return 0ULL;
#if defined(__SIZEOF_INT128__)
    return static_cast<uint64_t>((static_cast<unsigned __int128>(value) * num) / den);
#else
    const uint64_t q = value / den;
    const uint64_t r = value % den;
    return q * num + (r * num) / den;
#endif
}

uint32_t nextPowerOfTwo(uint32_t v) noexcept {
    if (v <= 1u) return 1u;
    --v;
    v |= v >> 1u;
    v |= v >> 2u;
    v |= v >> 4u;
    v |= v >> 8u;
    v |= v >> 16u;
    return v + 1u;
}

uint64_t steadyNowUs() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(now).count());
}

#if defined(__wasm__)
struct SinkMutex {
    void lock() noexcept {}
    void unlock() noexcept {}
};
struct SinkLockGuard {
    explicit SinkLockGuard(SinkMutex&) noexcept {}
};
#else
using SinkMutex = std::mutex;
using SinkLockGuard = std::lock_guard<std::mutex>;
#endif

#if defined(_WIN32) && !defined(__wasm__)
int16_t floatToS16(float s) noexcept {
    const float clamped = std::clamp(s, -1.0f, 1.0f);
    return static_cast<int16_t>(std::lrintf(clamped * 32767.0f));
}
#endif

struct FloatRingBuffer {
    std::vector<float> buf;
    uint32_t channels = 2;
    uint32_t capacity_frames = 0; // power of two
    uint32_t mask = 0;
    uint64_t read_frame = 0;
    uint64_t write_frame = 0;
    uint64_t base_pts_us = 0;
    uint32_t sample_rate = 48000;

    void init(uint32_t cap_frames, uint32_t ch, uint32_t sr) {
        channels = std::max<uint32_t>(1u, ch);
        sample_rate = std::max<uint32_t>(8000u, sr);
        capacity_frames = nextPowerOfTwo(std::max<uint32_t>(1024u, cap_frames));
        mask = capacity_frames - 1u;
        buf.assign(static_cast<size_t>(capacity_frames) * channels, 0.0f);
        read_frame = 0;
        write_frame = 0;
        base_pts_us = 0;
    }

    uint32_t queuedFrames() const noexcept {
        return static_cast<uint32_t>(write_frame - read_frame);
    }

    uint32_t availableFrames() const noexcept {
        const uint32_t q = queuedFrames();
        return (q >= capacity_frames) ? 0u : (capacity_frames - q);
    }

    void reset(uint64_t new_base_pts_us) noexcept {
        read_frame = 0;
        write_frame = 0;
        base_pts_us = new_base_pts_us;
    }

    uint32_t write(const float* src, uint32_t frames) noexcept {
        const uint32_t avail = availableFrames();
        const uint32_t n = std::min(frames, avail);
        if (n == 0u || !src) return 0u;

        const uint32_t widx = static_cast<uint32_t>(write_frame & mask);
        const uint32_t first = std::min(n, capacity_frames - widx);
        const uint32_t second = n - first;

        std::memcpy(buf.data() + static_cast<size_t>(widx) * channels,
                    src,
                    static_cast<size_t>(first) * channels * sizeof(float));
        if (second > 0u) {
            std::memcpy(buf.data(),
                        src + static_cast<size_t>(first) * channels,
                        static_cast<size_t>(second) * channels * sizeof(float));
        }
        write_frame += n;
        return n;
    }

    uint32_t read(float* dst, uint32_t max_frames, uint64_t* out_pts_us = nullptr) noexcept {
        const uint32_t q = queuedFrames();
        const uint32_t n = std::min(max_frames, q);
        if (out_pts_us) {
            *out_pts_us = base_pts_us + mulDivU64(read_frame, 1000000ULL, sample_rate);
        }
        if (n == 0u) return 0u;

        if (dst) {
            const uint32_t ridx = static_cast<uint32_t>(read_frame & mask);
            const uint32_t first = std::min(n, capacity_frames - ridx);
            const uint32_t second = n - first;
            std::memcpy(dst,
                        buf.data() + static_cast<size_t>(ridx) * channels,
                        static_cast<size_t>(first) * channels * sizeof(float));
            if (second > 0u) {
                std::memcpy(dst + static_cast<size_t>(first) * channels,
                            buf.data(),
                            static_cast<size_t>(second) * channels * sizeof(float));
            }
        }
        read_frame += n;
        return n;
    }

    void discard(uint32_t frames) noexcept {
        const uint32_t q = queuedFrames();
        read_frame += std::min(frames, q);
    }
};

#if defined(_WIN32) && !defined(__wasm__)

// Verified local GUID constants (zero uuid.lib / mmdevapi.lib link dependency).
static constexpr GUID kClsidMMDeviceEnumerator =
    {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static constexpr GUID kIidIMMDeviceEnumerator =
    {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static constexpr GUID kIidIAudioClient =
    {0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
static constexpr GUID kIidIAudioRenderClient =
    {0xf294acfc, 0x3146, 0x4483, {0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2}};
static constexpr GUID kIidIAudioClock =
    {0xcd63314f, 0x3fba, 0x4a1b, {0x81, 0x2c, 0xef, 0x96, 0x35, 0x87, 0x28, 0xe7}};
static constexpr GUID kKsSubTypeIeeeFloat =
    {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr GUID kKsSubTypePcm =
    {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

using PFN_CoInitializeEx = HRESULT(WINAPI*)(LPVOID, DWORD);
using PFN_CoUninitialize = void(WINAPI*)(void);
using PFN_CoCreateInstance = HRESULT(WINAPI*)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID*);
using PFN_CoTaskMemFree = void(WINAPI*)(LPVOID);

struct Ole32Runtime {
    HMODULE mod = nullptr;
    PFN_CoInitializeEx fn_CoInitializeEx = nullptr;
    PFN_CoUninitialize fn_CoUninitialize = nullptr;
    PFN_CoCreateInstance fn_CoCreateInstance = nullptr;
    PFN_CoTaskMemFree fn_CoTaskMemFree = nullptr;
    bool available = false;

    Ole32Runtime() {
        mod = LoadLibraryW(L"ole32.dll");
        if (!mod) return;
        fn_CoInitializeEx = reinterpret_cast<PFN_CoInitializeEx>(
            GetProcAddress(mod, "CoInitializeEx"));
        fn_CoUninitialize = reinterpret_cast<PFN_CoUninitialize>(
            GetProcAddress(mod, "CoUninitialize"));
        fn_CoCreateInstance = reinterpret_cast<PFN_CoCreateInstance>(
            GetProcAddress(mod, "CoCreateInstance"));
        fn_CoTaskMemFree = reinterpret_cast<PFN_CoTaskMemFree>(
            GetProcAddress(mod, "CoTaskMemFree"));
        available = fn_CoInitializeEx && fn_CoUninitialize &&
                    fn_CoCreateInstance && fn_CoTaskMemFree;
    }
};

Ole32Runtime& ole32Runtime() {
    static Ole32Runtime rt;
    return rt;
}

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000u
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000u
#endif

#elif defined(__linux__) && !defined(__ANDROID__) && !defined(__wasm__)

// Minimal PulseAudio simple ABI (zero link dependency).
struct pa_simple;
struct pa_sample_spec {
    int format;
    uint32_t rate;
    uint8_t channels;
};
static constexpr int kPaSampleFloat32LE = 5;
static constexpr int kPaStreamPlayback = 1;

using PFN_pa_simple_new = pa_simple* (*)(const char*, const char*, int, const char*,
                                         const char*, const pa_sample_spec*, const void*,
                                         const void*, int*);
using PFN_pa_simple_free = void (*)(pa_simple*);
using PFN_pa_simple_write = int (*)(pa_simple*, const void*, size_t, int*);
using PFN_pa_simple_get_latency = uint64_t (*)(pa_simple*, int*);
using PFN_pa_simple_flush = int (*)(pa_simple*, int*);

struct PulseRuntime {
    void* lib = nullptr;
    PFN_pa_simple_new fn_new = nullptr;
    PFN_pa_simple_free fn_free = nullptr;
    PFN_pa_simple_write fn_write = nullptr;
    PFN_pa_simple_get_latency fn_latency = nullptr;
    PFN_pa_simple_flush fn_flush = nullptr;
    bool available = false;

    PulseRuntime() {
        lib = dlopen("libpulse-simple.so.0", RTLD_LAZY);
        if (!lib) return;
        fn_new = reinterpret_cast<PFN_pa_simple_new>(dlsym(lib, "pa_simple_new"));
        fn_free = reinterpret_cast<PFN_pa_simple_free>(dlsym(lib, "pa_simple_free"));
        fn_write = reinterpret_cast<PFN_pa_simple_write>(dlsym(lib, "pa_simple_write"));
        fn_latency = reinterpret_cast<PFN_pa_simple_get_latency>(dlsym(lib, "pa_simple_get_latency"));
        fn_flush = reinterpret_cast<PFN_pa_simple_flush>(dlsym(lib, "pa_simple_flush"));
        available = fn_new && fn_free && fn_write && fn_latency && fn_flush;
    }
};

PulseRuntime& pulseRuntime() {
    static PulseRuntime rt;
    return rt;
}

// Minimal ALSA PCM ABI (zero link dependency).
struct snd_pcm_t;
static constexpr int kSndPcmStreamPlayback = 0;
static constexpr int kSndPcmFormatFloatLE = 14;
static constexpr int kSndPcmAccessRwInterleaved = 3;

using PFN_snd_pcm_open = int (*)(snd_pcm_t**, const char*, int, int);
using PFN_snd_pcm_close = int (*)(snd_pcm_t*);
using PFN_snd_pcm_set_params = int (*)(snd_pcm_t*, int, int, unsigned int, unsigned int, int, unsigned int);
using PFN_snd_pcm_writei = long (*)(snd_pcm_t*, const void*, unsigned long);
using PFN_snd_pcm_recover = int (*)(snd_pcm_t*, int, int);
using PFN_snd_pcm_delay = int (*)(snd_pcm_t*, long*);
using PFN_snd_pcm_drop = int (*)(snd_pcm_t*);
using PFN_snd_pcm_prepare = int (*)(snd_pcm_t*);

struct AlsaRuntime {
    void* lib = nullptr;
    PFN_snd_pcm_open fn_open = nullptr;
    PFN_snd_pcm_close fn_close = nullptr;
    PFN_snd_pcm_set_params fn_set_params = nullptr;
    PFN_snd_pcm_writei fn_writei = nullptr;
    PFN_snd_pcm_recover fn_recover = nullptr;
    PFN_snd_pcm_delay fn_delay = nullptr;
    PFN_snd_pcm_drop fn_drop = nullptr;
    PFN_snd_pcm_prepare fn_prepare = nullptr;
    bool available = false;

    AlsaRuntime() {
        lib = dlopen("libasound.so.2", RTLD_LAZY);
        if (!lib) return;
        fn_open = reinterpret_cast<PFN_snd_pcm_open>(dlsym(lib, "snd_pcm_open"));
        fn_close = reinterpret_cast<PFN_snd_pcm_close>(dlsym(lib, "snd_pcm_close"));
        fn_set_params = reinterpret_cast<PFN_snd_pcm_set_params>(dlsym(lib, "snd_pcm_set_params"));
        fn_writei = reinterpret_cast<PFN_snd_pcm_writei>(dlsym(lib, "snd_pcm_writei"));
        fn_recover = reinterpret_cast<PFN_snd_pcm_recover>(dlsym(lib, "snd_pcm_recover"));
        fn_delay = reinterpret_cast<PFN_snd_pcm_delay>(dlsym(lib, "snd_pcm_delay"));
        fn_drop = reinterpret_cast<PFN_snd_pcm_drop>(dlsym(lib, "snd_pcm_drop"));
        fn_prepare = reinterpret_cast<PFN_snd_pcm_prepare>(dlsym(lib, "snd_pcm_prepare"));
        available = fn_open && fn_close && fn_set_params && fn_writei &&
                    fn_recover && fn_delay && fn_drop && fn_prepare;
    }
};

AlsaRuntime& alsaRuntime() {
    static AlsaRuntime rt;
    return rt;
}

#elif defined(__ANDROID__) && !defined(__wasm__)

// Minimal AAudio C ABI (zero link dependency).
struct AAudioStreamBuilder;
struct AAudioStream;
using aaudio_result_t = int32_t;
using aaudio_data_callback_result_t = int32_t;
using AAudioStream_dataCallback = aaudio_data_callback_result_t (*)(AAudioStream*, void*, void*, int32_t);

static constexpr int32_t kAAudioDirectionOutput = 0;
static constexpr int32_t kAAudioFormatPcmFloat = 2;
static constexpr int32_t kAAudioPerfModeLowLatency = 12;
static constexpr int32_t kAAudioCallbackContinue = 0;

using PFN_AAudio_createStreamBuilder = aaudio_result_t (*)(AAudioStreamBuilder**);
using PFN_AAudioStreamBuilder_setDirection = void (*)(AAudioStreamBuilder*, int32_t);
using PFN_AAudioStreamBuilder_setSampleRate = void (*)(AAudioStreamBuilder*, int32_t);
using PFN_AAudioStreamBuilder_setChannelCount = void (*)(AAudioStreamBuilder*, int32_t);
using PFN_AAudioStreamBuilder_setFormat = void (*)(AAudioStreamBuilder*, int32_t);
using PFN_AAudioStreamBuilder_setPerformanceMode = void (*)(AAudioStreamBuilder*, int32_t);
using PFN_AAudioStreamBuilder_setDataCallback = void (*)(AAudioStreamBuilder*, AAudioStream_dataCallback, void*);
using PFN_AAudioStreamBuilder_openStream = aaudio_result_t (*)(AAudioStreamBuilder*, AAudioStream**);
using PFN_AAudioStreamBuilder_delete = aaudio_result_t (*)(AAudioStreamBuilder*);
using PFN_AAudioStream_requestStart = aaudio_result_t (*)(AAudioStream*);
using PFN_AAudioStream_requestPause = aaudio_result_t (*)(AAudioStream*);
using PFN_AAudioStream_requestFlush = aaudio_result_t (*)(AAudioStream*);
using PFN_AAudioStream_close = aaudio_result_t (*)(AAudioStream*);
using PFN_AAudioStream_getFramesRead = int64_t (*)(AAudioStream*);
using PFN_AAudioStream_getSampleRate = int32_t (*)(AAudioStream*);
using PFN_AAudioStream_getChannelCount = int32_t (*)(AAudioStream*);

struct AAudioRuntime {
    void* lib = nullptr;
    PFN_AAudio_createStreamBuilder fn_create_builder = nullptr;
    PFN_AAudioStreamBuilder_setDirection fn_set_dir = nullptr;
    PFN_AAudioStreamBuilder_setSampleRate fn_set_rate = nullptr;
    PFN_AAudioStreamBuilder_setChannelCount fn_set_ch = nullptr;
    PFN_AAudioStreamBuilder_setFormat fn_set_fmt = nullptr;
    PFN_AAudioStreamBuilder_setPerformanceMode fn_set_perf = nullptr;
    PFN_AAudioStreamBuilder_setDataCallback fn_set_cb = nullptr;
    PFN_AAudioStreamBuilder_openStream fn_open = nullptr;
    PFN_AAudioStreamBuilder_delete fn_delete_builder = nullptr;
    PFN_AAudioStream_requestStart fn_start = nullptr;
    PFN_AAudioStream_requestPause fn_pause = nullptr;
    PFN_AAudioStream_requestFlush fn_flush = nullptr;
    PFN_AAudioStream_close fn_close = nullptr;
    PFN_AAudioStream_getFramesRead fn_frames_read = nullptr;
    PFN_AAudioStream_getSampleRate fn_get_rate = nullptr;
    PFN_AAudioStream_getChannelCount fn_get_ch = nullptr;
    bool available = false;

    AAudioRuntime() {
        lib = dlopen("libaaudio.so", RTLD_LAZY);
        if (!lib) return;
        fn_create_builder = reinterpret_cast<PFN_AAudio_createStreamBuilder>(dlsym(lib, "AAudio_createStreamBuilder"));
        fn_set_dir = reinterpret_cast<PFN_AAudioStreamBuilder_setDirection>(dlsym(lib, "AAudioStreamBuilder_setDirection"));
        fn_set_rate = reinterpret_cast<PFN_AAudioStreamBuilder_setSampleRate>(dlsym(lib, "AAudioStreamBuilder_setSampleRate"));
        fn_set_ch = reinterpret_cast<PFN_AAudioStreamBuilder_setChannelCount>(dlsym(lib, "AAudioStreamBuilder_setChannelCount"));
        fn_set_fmt = reinterpret_cast<PFN_AAudioStreamBuilder_setFormat>(dlsym(lib, "AAudioStreamBuilder_setFormat"));
        fn_set_perf = reinterpret_cast<PFN_AAudioStreamBuilder_setPerformanceMode>(dlsym(lib, "AAudioStreamBuilder_setPerformanceMode"));
        fn_set_cb = reinterpret_cast<PFN_AAudioStreamBuilder_setDataCallback>(dlsym(lib, "AAudioStreamBuilder_setDataCallback"));
        fn_open = reinterpret_cast<PFN_AAudioStreamBuilder_openStream>(dlsym(lib, "AAudioStreamBuilder_openStream"));
        fn_delete_builder = reinterpret_cast<PFN_AAudioStreamBuilder_delete>(dlsym(lib, "AAudioStreamBuilder_delete"));
        fn_start = reinterpret_cast<PFN_AAudioStream_requestStart>(dlsym(lib, "AAudioStream_requestStart"));
        fn_pause = reinterpret_cast<PFN_AAudioStream_requestPause>(dlsym(lib, "AAudioStream_requestPause"));
        fn_flush = reinterpret_cast<PFN_AAudioStream_requestFlush>(dlsym(lib, "AAudioStream_requestFlush"));
        fn_close = reinterpret_cast<PFN_AAudioStream_close>(dlsym(lib, "AAudioStream_close"));
        fn_frames_read = reinterpret_cast<PFN_AAudioStream_getFramesRead>(dlsym(lib, "AAudioStream_getFramesRead"));
        fn_get_rate = reinterpret_cast<PFN_AAudioStream_getSampleRate>(dlsym(lib, "AAudioStream_getSampleRate"));
        fn_get_ch = reinterpret_cast<PFN_AAudioStream_getChannelCount>(dlsym(lib, "AAudioStream_getChannelCount"));
        available = fn_create_builder && fn_set_dir && fn_set_rate && fn_set_ch &&
                    fn_set_fmt && fn_set_perf && fn_set_cb && fn_open &&
                    fn_delete_builder && fn_start && fn_pause && fn_flush &&
                    fn_close && fn_frames_read && fn_get_rate && fn_get_ch;
    }
};

AAudioRuntime& aaudioRuntime() {
    static AAudioRuntime rt;
    return rt;
}

#endif

} // namespace

struct DongAudioSinkV2 {
    DongAudioBackendKind backend = DONG_AUDIO_BACKEND_NONE;
    DongAudioBackendKind os_backend = DONG_AUDIO_BACKEND_NONE;
    uint32_t sample_rate = 48000;
    uint32_t channels = 2;
    uint32_t allow_virtual_fallback = 1;

    std::atomic<float> volume{1.0f};
    std::atomic<uint32_t> muted{0u};
    std::atomic<bool> playing{false};
    std::atomic<bool> host_pull_active{false};
    std::atomic<uint64_t> base_pts_us{0};
    std::atomic<uint64_t> played_frames{0};
    std::atomic<uint64_t> hw_clock_us{0};
    std::atomic<bool> hw_clock_valid{false};
    std::atomic<uint64_t> virtual_anchor_now_us{0};
    std::atomic<uint64_t> virtual_accum_us{0};

    SinkMutex ring_mutex;
    FloatRingBuffer ring;
    std::vector<float> convert_scratch;
    std::vector<float> host_scratch;
    uint32_t resample_src_rate = 0;
    double resample_pos = 0.0;

    SinkMutex host_cb_mutex;
    DongAudioHostMixCallbackV2 host_cb = nullptr;
    void* host_cb_user = nullptr;

    std::atomic<bool> stop_thread{false};
    std::atomic<uint32_t> flush_gen{0};
#if !defined(__wasm__)
    std::mutex ctrl_mutex;
    std::condition_variable ctrl_cv;
    std::thread audio_thread;
#endif

#if defined(__APPLE__) && !defined(__wasm__)
    AudioQueueRef aq_queue = nullptr;
    static constexpr int kAqBufferCount = 3;
    static constexpr uint32_t kAqBufferFrames = 1024;
    AudioQueueBufferRef aq_buffers[kAqBufferCount]{};
    double aq_start_sample_time = 0.0;
    std::atomic<bool> aq_start_latched{false};
#elif defined(__ANDROID__) && !defined(__wasm__)
    AAudioStream* aa_stream = nullptr;
    int64_t aa_start_frames = 0;
    std::atomic<bool> aa_start_latched{false};
#endif

    void renderToFloatInterleaved(float* out, uint32_t frames, uint32_t out_channels) noexcept {
        if (!out || frames == 0u || out_channels == 0u) return;
        const float vol = muted.load(std::memory_order_relaxed)
                              ? 0.0f
                              : volume.load(std::memory_order_relaxed);
        uint32_t read_n = 0;
        {
            SinkLockGuard lock(ring_mutex);
            if (out_channels == channels) {
                read_n = ring.read(out, frames, nullptr);
            } else {
                convert_scratch.resize(static_cast<size_t>(frames) * channels);
                read_n = ring.read(convert_scratch.data(), frames, nullptr);
                for (uint32_t f = 0; f < read_n; ++f) {
                    const float* src_f = convert_scratch.data() + static_cast<size_t>(f) * channels;
                    float* dst_f = out + static_cast<size_t>(f) * out_channels;
                    if (channels == 1u) {
                        for (uint32_t c = 0; c < out_channels; ++c) dst_f[c] = src_f[0];
                    } else if (out_channels == 1u) {
                        float sum = 0.0f;
                        for (uint32_t c = 0; c < channels; ++c) sum += src_f[c];
                        dst_f[0] = sum / static_cast<float>(channels);
                    } else {
                        for (uint32_t c = 0; c < out_channels; ++c) {
                            dst_f[c] = (c < channels) ? src_f[c] : 0.0f;
                        }
                    }
                }
            }
        }
        const size_t valid_samples = static_cast<size_t>(read_n) * out_channels;
        if (vol == 0.0f) {
            std::memset(out, 0, static_cast<size_t>(frames) * out_channels * sizeof(float));
        } else {
            if (std::fabs(vol - 1.0f) > 1e-4f) {
                for (size_t i = 0; i < valid_samples; ++i) {
                    out[i] *= vol;
                }
            }
            if (read_n < frames) {
                std::memset(out + valid_samples,
                            0,
                            static_cast<size_t>(frames - read_n) * out_channels * sizeof(float));
            }
        }
        played_frames.fetch_add(read_n, std::memory_order_relaxed);
    }

    void updateVirtualClockPauseLocked() noexcept {
        if (virtual_anchor_now_us.load(std::memory_order_relaxed) != 0ULL) {
            const uint64_t now = steadyNowUs();
            const uint64_t anchor = virtual_anchor_now_us.exchange(0ULL, std::memory_order_relaxed);
            if (now > anchor) {
                virtual_accum_us.fetch_add(now - anchor, std::memory_order_relaxed);
            }
        }
    }

    void startVirtualClock() noexcept {
        if (virtual_anchor_now_us.load(std::memory_order_relaxed) == 0ULL) {
            virtual_anchor_now_us.store(steadyNowUs(), std::memory_order_relaxed);
        }
    }

    uint64_t currentVirtualClockUs() const noexcept {
        uint64_t total = base_pts_us.load(std::memory_order_relaxed) +
                         virtual_accum_us.load(std::memory_order_relaxed);
        const uint64_t anchor = virtual_anchor_now_us.load(std::memory_order_relaxed);
        if (anchor != 0ULL && playing.load(std::memory_order_relaxed)) {
            const uint64_t now = steadyNowUs();
            if (now > anchor) total += (now - anchor);
        }
        return total;
    }

#if defined(_WIN32) && !defined(__wasm__)
    bool tryStartWasapiThread() {
        if (!ole32Runtime().available) return false;
        stop_thread.store(false, std::memory_order_relaxed);

        std::atomic<int> init_state{0}; // 0=pending, 1=ok, -1=failed
        audio_thread = std::thread([this, &init_state]() {
            auto& ole = ole32Runtime();
            const HRESULT hr_co = ole.fn_CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const bool co_inited = SUCCEEDED(hr_co);

            IMMDeviceEnumerator* enumerator = nullptr;
            IMMDevice* device = nullptr;
            IAudioClient* client = nullptr;
            IAudioRenderClient* render_client = nullptr;
            IAudioClock* audio_clock = nullptr;
            WAVEFORMATEX* mix_fmt = nullptr;
            HANDLE wake_event = nullptr;

            auto cleanup = [&]() {
                if (client) { (void)client->Stop(); }
                if (wake_event) { CloseHandle(wake_event); wake_event = nullptr; }
                if (mix_fmt) { ole.fn_CoTaskMemFree(mix_fmt); mix_fmt = nullptr; }
                if (audio_clock) { audio_clock->Release(); audio_clock = nullptr; }
                if (render_client) { render_client->Release(); render_client = nullptr; }
                if (client) { client->Release(); client = nullptr; }
                if (device) { device->Release(); device = nullptr; }
                if (enumerator) { enumerator->Release(); enumerator = nullptr; }
                if (co_inited) { ole.fn_CoUninitialize(); }
            };

            HRESULT hr = ole.fn_CoCreateInstance(
                kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                kIidIMMDeviceEnumerator, reinterpret_cast<void**>(&enumerator));
            if (FAILED(hr) || !enumerator) {
                init_state.store(-1, std::memory_order_release);
                cleanup();
                return;
            }
            hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
            if (FAILED(hr) || !device) {
                init_state.store(-1, std::memory_order_release);
                cleanup();
                return;
            }
            hr = device->Activate(
                kIidIAudioClient, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
            if (FAILED(hr) || !client) {
                init_state.store(-1, std::memory_order_release);
                cleanup();
                return;
            }
            hr = client->GetMixFormat(&mix_fmt);
            if (FAILED(hr) || !mix_fmt) {
                init_state.store(-1, std::memory_order_release);
                cleanup();
                return;
            }

            bool is_float = false;
            bool is_s16 = false;
            if (mix_fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && mix_fmt->wBitsPerSample == 32) {
                is_float = true;
            } else if (mix_fmt->wFormatTag == WAVE_FORMAT_PCM && mix_fmt->wBitsPerSample == 16) {
                is_s16 = true;
            } else if (mix_fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
                       mix_fmt->cbSize >= (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))) {
                const auto* wfex = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(mix_fmt);
                if (std::memcmp(&wfex->SubFormat, &kKsSubTypeIeeeFloat, sizeof(GUID)) == 0 &&
                    mix_fmt->wBitsPerSample == 32) {
                    is_float = true;
                } else if (std::memcmp(&wfex->SubFormat, &kKsSubTypePcm, sizeof(GUID)) == 0 &&
                           mix_fmt->wBitsPerSample == 16) {
                    is_s16 = true;
                }
            }
            if (!is_float && !is_s16) {
                init_state.store(-1, std::memory_order_release);
                cleanup();
                return;
            }

            // 60ms shared-mode buffer for glitch-free UI video playback at low latency.
            const REFERENCE_TIME req_dur = 600000; // 60ms in 100ns units
            DWORD stream_flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
            wake_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            bool use_event = (wake_event != nullptr);
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                    use_event ? stream_flags : 0u,
                                    req_dur, 0, mix_fmt, nullptr);
            if (FAILED(hr) && use_event) {
                use_event = false;
                hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0u,
                                        req_dur, 0, mix_fmt, nullptr);
            }
            if (FAILED(hr)) {
                init_state.store(-1, std::memory_order_release);
                cleanup();
                return;
            }
            if (use_event) {
                if (FAILED(client->SetEventHandle(wake_event))) {
                    use_event = false;
                }
            }

            UINT32 buffer_frames = 0;
            if (FAILED(client->GetBufferSize(&buffer_frames)) || buffer_frames == 0u) {
                init_state.store(-1, std::memory_order_release);
                cleanup();
                return;
            }
            hr = client->GetService(kIidIAudioRenderClient, reinterpret_cast<void**>(&render_client));
            if (FAILED(hr) || !render_client) {
                init_state.store(-1, std::memory_order_release);
                cleanup();
                return;
            }
            (void)client->GetService(kIidIAudioClock, reinterpret_cast<void**>(&audio_clock));

            const uint32_t dev_ch = std::max<uint32_t>(1u, mix_fmt->nChannels);
            const uint32_t dev_rate = std::max<uint32_t>(8000u, mix_fmt->nSamplesPerSec);
            {
                SinkLockGuard lock(ring_mutex);
                sample_rate = dev_rate;
                channels = std::max<uint32_t>(1u, std::min<uint32_t>(dev_ch, 2u));
                ring.init(std::max<uint32_t>(ring.capacity_frames, dev_rate), channels, dev_rate);
            }

            UINT64 clock_freq = 0;
            if (audio_clock) {
                (void)audio_clock->GetFrequency(&clock_freq);
            }

            std::vector<float> tmp_f32;
            tmp_f32.reserve(static_cast<size_t>(buffer_frames) * dev_ch);

            bool client_started = false;
            uint32_t local_flush_gen = flush_gen.load(std::memory_order_acquire);
            bool need_clock_anchor = true;
            uint64_t clock_anchor_pos = 0;
            uint64_t submitted_since_flush = 0;
            uint64_t hw_base_offset_us = 0;
            uint64_t submitted_at_anchor = 0;
            uint64_t last_hw_us = base_pts_us.load(std::memory_order_relaxed);

            hw_clock_us.store(last_hw_us, std::memory_order_release);
            hw_clock_valid.store(true, std::memory_order_release);
            init_state.store(1, std::memory_order_release);

            while (!stop_thread.load(std::memory_order_acquire)) {
                const uint32_t cur_gen = flush_gen.load(std::memory_order_acquire);
                if (cur_gen != local_flush_gen) {
                    local_flush_gen = cur_gen;
                    if (client_started) {
                        (void)client->Stop();
                        client_started = false;
                    }
                    (void)client->Reset();
                    need_clock_anchor = true;
                    submitted_since_flush = 0;
                    hw_base_offset_us = 0;
                    submitted_at_anchor = 0;
                    last_hw_us = base_pts_us.load(std::memory_order_acquire);
                    hw_clock_us.store(last_hw_us, std::memory_order_release);
                }

                if (!playing.load(std::memory_order_acquire)) {
                    if (client_started) {
                        (void)client->Stop();
                        client_started = false;
                    }
                    std::unique_lock<std::mutex> lk(ctrl_mutex);
                    ctrl_cv.wait_for(lk, std::chrono::milliseconds(15), [this, local_flush_gen]() {
                        return stop_thread.load(std::memory_order_acquire) ||
                               playing.load(std::memory_order_acquire) ||
                               flush_gen.load(std::memory_order_acquire) != local_flush_gen;
                    });
                    continue;
                }

                UINT32 padding = 0;
                if (FAILED(client->GetCurrentPadding(&padding))) {
                    break;
                }
                const UINT32 avail = (padding < buffer_frames) ? (buffer_frames - padding) : 0u;
                if (avail > 0u) {
                    BYTE* data_ptr = nullptr;
                    if (SUCCEEDED(render_client->GetBuffer(avail, &data_ptr)) && data_ptr) {
                        tmp_f32.resize(static_cast<size_t>(avail) * dev_ch);
                        const uint64_t before_played = played_frames.load(std::memory_order_relaxed);
                        renderToFloatInterleaved(tmp_f32.data(), avail, dev_ch);
                        const uint64_t after_played = played_frames.load(std::memory_order_relaxed);
                        submitted_since_flush += (after_played - before_played);

                        if (is_float) {
                            std::memcpy(data_ptr, tmp_f32.data(),
                                        static_cast<size_t>(avail) * dev_ch * sizeof(float));
                        } else {
                            auto* dst = reinterpret_cast<int16_t*>(data_ptr);
                            const size_t total = static_cast<size_t>(avail) * dev_ch;
                            for (size_t i = 0; i < total; ++i) {
                                dst[i] = floatToS16(tmp_f32[i]);
                            }
                        }
                        (void)render_client->ReleaseBuffer(avail, 0u);
                    }
                }

                if (!client_started) {
                    if (SUCCEEDED(client->Start())) {
                        client_started = true;
                        need_clock_anchor = true;
                        const uint64_t cur_base_start = base_pts_us.load(std::memory_order_acquire);
                        hw_base_offset_us = (last_hw_us > cur_base_start) ? (last_hw_us - cur_base_start) : 0ULL;
                        submitted_at_anchor = submitted_since_flush;
                    }
                }

                // Update played-sample hardware clock from IAudioClock::GetPosition.
                const uint64_t cur_base = base_pts_us.load(std::memory_order_acquire);
                UINT64 dev_pos = 0;
                if (audio_clock && clock_freq > 0ULL &&
                    SUCCEEDED(audio_clock->GetPosition(&dev_pos, nullptr))) {
                    if (need_clock_anchor) {
                        clock_anchor_pos = dev_pos;
                        need_clock_anchor = false;
                    }
                    if (dev_pos >= clock_anchor_pos) {
                        const uint64_t hw_delta_us =
                            mulDivU64(dev_pos - clock_anchor_pos, 1000000ULL, clock_freq);
                        const uint64_t submitted_delta_us =
                            mulDivU64(submitted_since_flush - submitted_at_anchor, 1000000ULL, dev_rate);
                        const uint64_t candidate = cur_base + hw_base_offset_us +
                            std::min(hw_delta_us,
                                     submitted_delta_us > 0 ? submitted_delta_us + 20000ULL : hw_delta_us);
                        if (candidate >= last_hw_us) {
                            last_hw_us = candidate;
                        }
                    }
                    hw_clock_us.store(last_hw_us, std::memory_order_release);
                } else {
                    const uint64_t fallback = cur_base + mulDivU64(submitted_since_flush, 1000000ULL, dev_rate);
                    if (fallback >= last_hw_us) last_hw_us = fallback;
                    hw_clock_us.store(last_hw_us, std::memory_order_release);
                }

                if (use_event) {
                    (void)WaitForSingleObject(wake_event, 10u);
                } else {
                    Sleep(5u);
                }
            }

            hw_clock_valid.store(false, std::memory_order_release);
            cleanup();
        });

        while (init_state.load(std::memory_order_acquire) == 0) {
            Sleep(1u);
        }
        if (init_state.load(std::memory_order_acquire) != 1) {
            if (audio_thread.joinable()) audio_thread.join();
            return false;
        }
        return true;
    }
#endif

#if defined(__APPLE__) && !defined(__wasm__)
    static void aqOutputCallback(void* user_data, AudioQueueRef aq, AudioQueueBufferRef buf) {
        auto* self = static_cast<DongAudioSinkV2*>(user_data);
        if (!self || !buf || self->stop_thread.load(std::memory_order_acquire)) return;

        const uint32_t frames = kAqBufferFrames;
        auto* out = static_cast<float*>(buf->mAudioData);
        self->renderToFloatInterleaved(out, frames, self->channels);
        buf->mAudioDataByteSize = frames * self->channels * static_cast<uint32_t>(sizeof(float));
        (void)AudioQueueEnqueueBuffer(aq, buf, 0, nullptr);

        AudioTimeStamp ts{};
        if (AudioQueueGetCurrentTime(aq, nullptr, &ts, nullptr) == 0 &&
            (ts.mFlags & kAudioTimeStampSampleTimeValid)) {
            if (!self->aq_start_latched.load(std::memory_order_acquire)) {
                self->aq_start_sample_time = ts.mSampleTime;
                self->aq_start_latched.store(true, std::memory_order_release);
            }
            const double delta = ts.mSampleTime - self->aq_start_sample_time;
            if (delta >= 0.0) {
                const uint64_t base = self->base_pts_us.load(std::memory_order_acquire);
                const uint64_t us = base + static_cast<uint64_t>((delta * 1e6) / self->sample_rate);
                self->hw_clock_us.store(us, std::memory_order_release);
                self->hw_clock_valid.store(true, std::memory_order_release);
            }
        }
    }

    bool tryStartCoreAudio() {
        stop_thread.store(false, std::memory_order_relaxed);
        AudioStreamBasicDescription fmt{};
        fmt.mSampleRate = static_cast<Float64>(sample_rate);
        fmt.mFormatID = kAudioFormatLinearPCM;
        fmt.mFormatFlags = kLinearPCMFormatFlagIsFloat | kLinearPCMFormatFlagIsPacked;
        fmt.mFramesPerPacket = 1;
        fmt.mChannelsPerFrame = channels;
        fmt.mBitsPerChannel = 32;
        fmt.mBytesPerFrame = channels * sizeof(float);
        fmt.mBytesPerPacket = fmt.mBytesPerFrame;

        if (AudioQueueNewOutput(&fmt, &DongAudioSinkV2::aqOutputCallback, this,
                                nullptr, nullptr, 0, &aq_queue) != 0 || !aq_queue) {
            aq_queue = nullptr;
            return false;
        }
        const UInt32 byte_sz = kAqBufferFrames * channels * static_cast<UInt32>(sizeof(float));
        for (int i = 0; i < kAqBufferCount; ++i) {
            if (AudioQueueAllocateBuffer(aq_queue, byte_sz, &aq_buffers[i]) != 0 || !aq_buffers[i]) {
                AudioQueueDispose(aq_queue, true);
                aq_queue = nullptr;
                return false;
            }
            std::memset(aq_buffers[i]->mAudioData, 0, byte_sz);
            aq_buffers[i]->mAudioDataByteSize = byte_sz;
            (void)AudioQueueEnqueueBuffer(aq_queue, aq_buffers[i], 0, nullptr);
        }
        aq_start_latched.store(false, std::memory_order_release);
        hw_clock_us.store(base_pts_us.load(std::memory_order_relaxed), std::memory_order_release);
        hw_clock_valid.store(true, std::memory_order_release);
        return true;
    }

    void stopCoreAudio() {
        if (aq_queue) {
            stop_thread.store(true, std::memory_order_release);
            (void)AudioQueueStop(aq_queue, true);
            (void)AudioQueueDispose(aq_queue, true);
            aq_queue = nullptr;
            hw_clock_valid.store(false, std::memory_order_release);
        }
    }
#endif

#if defined(__linux__) && !defined(__ANDROID__) && !defined(__wasm__)
    bool tryStartPulseThread() {
        auto& pa = pulseRuntime();
        if (!pa.available) return false;
        stop_thread.store(false, std::memory_order_relaxed);

        std::atomic<int> init_state{0};
        audio_thread = std::thread([this, &init_state]() {
            auto& rt = pulseRuntime();
            pa_sample_spec spec{};
            spec.format = kPaSampleFloat32LE;
            spec.rate = sample_rate;
            spec.channels = static_cast<uint8_t>(std::min<uint32_t>(channels, 8u));
            int err = 0;
            pa_simple* s = rt.fn_new(nullptr, "Dong", kPaStreamPlayback, nullptr,
                                     "video", &spec, nullptr, nullptr, &err);
            if (!s) {
                init_state.store(-1, std::memory_order_release);
                return;
            }

            constexpr uint32_t kChunk = 512;
            std::vector<float> tmp(static_cast<size_t>(kChunk) * channels, 0.0f);
            uint32_t local_flush_gen = flush_gen.load(std::memory_order_acquire);
            uint64_t written_since_flush = 0;
            hw_clock_us.store(base_pts_us.load(std::memory_order_relaxed), std::memory_order_release);
            hw_clock_valid.store(true, std::memory_order_release);
            init_state.store(1, std::memory_order_release);

            while (!stop_thread.load(std::memory_order_acquire)) {
                const uint32_t cur_gen = flush_gen.load(std::memory_order_acquire);
                if (cur_gen != local_flush_gen) {
                    local_flush_gen = cur_gen;
                    (void)rt.fn_flush(s, &err);
                    written_since_flush = 0;
                    hw_clock_us.store(base_pts_us.load(std::memory_order_acquire), std::memory_order_release);
                }
                if (!playing.load(std::memory_order_acquire)) {
                    std::unique_lock<std::mutex> lk(ctrl_mutex);
                    ctrl_cv.wait_for(lk, std::chrono::milliseconds(15), [this, local_flush_gen]() {
                        return stop_thread.load(std::memory_order_acquire) ||
                               playing.load(std::memory_order_acquire) ||
                               flush_gen.load(std::memory_order_acquire) != local_flush_gen;
                    });
                    continue;
                }
                renderToFloatInterleaved(tmp.data(), kChunk, channels);
                written_since_flush += kChunk;
                if (rt.fn_write(s, tmp.data(), tmp.size() * sizeof(float), &err) < 0) {
                    break;
                }
                const uint64_t lat_us = rt.fn_latency(s, &err);
                const uint64_t written_us = mulDivU64(written_since_flush, 1000000ULL, sample_rate);
                const uint64_t played_us = (written_us > lat_us) ? (written_us - lat_us) : 0ULL;
                hw_clock_us.store(base_pts_us.load(std::memory_order_acquire) + played_us,
                                  std::memory_order_release);
            }
            hw_clock_valid.store(false, std::memory_order_release);
            rt.fn_free(s);
        });

        while (init_state.load(std::memory_order_acquire) == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (init_state.load(std::memory_order_acquire) != 1) {
            if (audio_thread.joinable()) audio_thread.join();
            return false;
        }
        return true;
    }

    bool tryStartAlsaThread() {
        auto& alsa = alsaRuntime();
        if (!alsa.available) return false;
        stop_thread.store(false, std::memory_order_relaxed);

        std::atomic<int> init_state{0};
        audio_thread = std::thread([this, &init_state]() {
            auto& rt = alsaRuntime();
            snd_pcm_t* pcm = nullptr;
            if (rt.fn_open(&pcm, "default", kSndPcmStreamPlayback, 0) < 0 || !pcm) {
                init_state.store(-1, std::memory_order_release);
                return;
            }
            if (rt.fn_set_params(pcm, kSndPcmFormatFloatLE, kSndPcmAccessRwInterleaved,
                                 channels, sample_rate, 1, 60000u) < 0) {
                rt.fn_close(pcm);
                init_state.store(-1, std::memory_order_release);
                return;
            }

            constexpr uint32_t kChunk = 512;
            std::vector<float> tmp(static_cast<size_t>(kChunk) * channels, 0.0f);
            uint32_t local_flush_gen = flush_gen.load(std::memory_order_acquire);
            uint64_t written_since_flush = 0;
            hw_clock_us.store(base_pts_us.load(std::memory_order_relaxed), std::memory_order_release);
            hw_clock_valid.store(true, std::memory_order_release);
            init_state.store(1, std::memory_order_release);

            while (!stop_thread.load(std::memory_order_acquire)) {
                const uint32_t cur_gen = flush_gen.load(std::memory_order_acquire);
                if (cur_gen != local_flush_gen) {
                    local_flush_gen = cur_gen;
                    (void)rt.fn_drop(pcm);
                    (void)rt.fn_prepare(pcm);
                    written_since_flush = 0;
                    hw_clock_us.store(base_pts_us.load(std::memory_order_acquire), std::memory_order_release);
                }
                if (!playing.load(std::memory_order_acquire)) {
                    std::unique_lock<std::mutex> lk(ctrl_mutex);
                    ctrl_cv.wait_for(lk, std::chrono::milliseconds(15), [this, local_flush_gen]() {
                        return stop_thread.load(std::memory_order_acquire) ||
                               playing.load(std::memory_order_acquire) ||
                               flush_gen.load(std::memory_order_acquire) != local_flush_gen;
                    });
                    continue;
                }
                renderToFloatInterleaved(tmp.data(), kChunk, channels);
                long w = rt.fn_writei(pcm, tmp.data(), kChunk);
                if (w < 0) {
                    w = rt.fn_recover(pcm, static_cast<int>(w), 1);
                    if (w < 0) break;
                } else {
                    written_since_flush += static_cast<uint64_t>(w);
                }
                long delay_frames = 0;
                uint64_t played_frames_hw = written_since_flush;
                if (rt.fn_delay(pcm, &delay_frames) == 0 && delay_frames >= 0) {
                    const uint64_t d = static_cast<uint64_t>(delay_frames);
                    played_frames_hw = (written_since_flush > d) ? (written_since_flush - d) : 0ULL;
                }
                hw_clock_us.store(base_pts_us.load(std::memory_order_acquire) +
                                      mulDivU64(played_frames_hw, 1000000ULL, sample_rate),
                                  std::memory_order_release);
            }
            hw_clock_valid.store(false, std::memory_order_release);
            rt.fn_close(pcm);
        });

        while (init_state.load(std::memory_order_acquire) == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (init_state.load(std::memory_order_acquire) != 1) {
            if (audio_thread.joinable()) audio_thread.join();
            return false;
        }
        return true;
    }
#endif

#if defined(__ANDROID__) && !defined(__wasm__)
    static aaudio_data_callback_result_t aaDataCb(AAudioStream* stream,
                                                  void* user_data,
                                                  void* audio_data,
                                                  int32_t num_frames) {
        auto* self = static_cast<DongAudioSinkV2*>(user_data);
        if (!self || !audio_data || num_frames <= 0) return kAAudioCallbackContinue;
        self->renderToFloatInterleaved(static_cast<float*>(audio_data),
                                       static_cast<uint32_t>(num_frames),
                                       self->channels);
        auto& rt = aaudioRuntime();
        if (rt.available && stream) {
            const int64_t f = rt.fn_frames_read(stream);
            if (f >= 0) {
                if (!self->aa_start_latched.load(std::memory_order_acquire)) {
                    self->aa_start_frames = f;
                    self->aa_start_latched.store(true, std::memory_order_release);
                }
                if (f >= self->aa_start_frames) {
                    const uint64_t delta = static_cast<uint64_t>(f - self->aa_start_frames);
                    const uint64_t us = self->base_pts_us.load(std::memory_order_acquire) +
                                        mulDivU64(delta, 1000000ULL, self->sample_rate);
                    self->hw_clock_us.store(us, std::memory_order_release);
                    self->hw_clock_valid.store(true, std::memory_order_release);
                }
            }
        }
        return kAAudioCallbackContinue;
    }

    bool tryStartAAudio() {
        auto& rt = aaudioRuntime();
        if (!rt.available) return false;
        AAudioStreamBuilder* builder = nullptr;
        if (rt.fn_create_builder(&builder) != 0 || !builder) return false;
        rt.fn_set_dir(builder, kAAudioDirectionOutput);
        rt.fn_set_rate(builder, static_cast<int32_t>(sample_rate));
        rt.fn_set_ch(builder, static_cast<int32_t>(channels));
        rt.fn_set_fmt(builder, kAAudioFormatPcmFloat);
        rt.fn_set_perf(builder, kAAudioPerfModeLowLatency);
        rt.fn_set_cb(builder, &DongAudioSinkV2::aaDataCb, this);
        AAudioStream* stream = nullptr;
        const aaudio_result_t r = rt.fn_open(builder, &stream);
        rt.fn_delete_builder(builder);
        if (r != 0 || !stream) return false;

        aa_stream = stream;
        {
            SinkLockGuard lock(ring_mutex);
            sample_rate = static_cast<uint32_t>(std::max<int32_t>(8000, rt.fn_get_rate(stream)));
            channels = static_cast<uint32_t>(std::max<int32_t>(1, rt.fn_get_ch(stream)));
            ring.init(std::max<uint32_t>(ring.capacity_frames, sample_rate), channels, sample_rate);
        }
        aa_start_latched.store(false, std::memory_order_release);
        hw_clock_us.store(base_pts_us.load(std::memory_order_relaxed), std::memory_order_release);
        hw_clock_valid.store(true, std::memory_order_release);
        return true;
    }

    void stopAAudio() {
        if (aa_stream && aaudioRuntime().available) {
            (void)aaudioRuntime().fn_close(aa_stream);
            aa_stream = nullptr;
            hw_clock_valid.store(false, std::memory_order_release);
        }
    }
#endif

    void stopOsBackend() {
        stop_thread.store(true, std::memory_order_release);
#if !defined(__wasm__)
        ctrl_cv.notify_all();
        if (audio_thread.joinable()) {
            audio_thread.join();
        }
#endif
#if defined(__APPLE__) && !defined(__wasm__)
        stopCoreAudio();
#elif defined(__ANDROID__) && !defined(__wasm__)
        stopAAudio();
#endif
        os_backend = DONG_AUDIO_BACKEND_NONE;
        hw_clock_valid.store(false, std::memory_order_release);
    }

    DongAudioBackendKind startOsBackend() {
#if defined(_WIN32) && !defined(__wasm__)
        if (tryStartWasapiThread()) {
            os_backend = DONG_AUDIO_BACKEND_WASAPI;
            return os_backend;
        }
#elif defined(__APPLE__) && !defined(__wasm__)
        if (tryStartCoreAudio()) {
            os_backend = DONG_AUDIO_BACKEND_COREAUDIO;
            return os_backend;
        }
#elif defined(__linux__) && !defined(__ANDROID__) && !defined(__wasm__)
        if (tryStartPulseThread()) {
            os_backend = DONG_AUDIO_BACKEND_PULSE;
            return os_backend;
        }
        if (tryStartAlsaThread()) {
            os_backend = DONG_AUDIO_BACKEND_ALSA;
            return os_backend;
        }
#elif defined(__ANDROID__) && !defined(__wasm__)
        if (tryStartAAudio()) {
            os_backend = DONG_AUDIO_BACKEND_AAUDIO;
            return os_backend;
        }
#endif
        os_backend = DONG_AUDIO_BACKEND_NONE;
        return allow_virtual_fallback ? DONG_AUDIO_BACKEND_VIRTUAL : DONG_AUDIO_BACKEND_NONE;
    }
};

extern "C" {

DONG_API DongAudioSinkV2* dong_audio_sink_v2_create(const DongAudioSinkConfigV2* config) {
    auto* sink = new (std::nothrow) DongAudioSinkV2();
    if (!sink) return nullptr;

    const uint32_t req_sr = (config && config->sample_rate > 0u) ? config->sample_rate : 48000u;
    const uint32_t req_ch = (config && config->channels > 0u) ? config->channels : 2u;
    const uint32_t req_cap = (config && config->ring_capacity_frames > 0u)
                                 ? config->ring_capacity_frames
                                 : req_sr;
    sink->sample_rate = req_sr;
    sink->channels = std::clamp<uint32_t>(req_ch, 1u, 8u);
    sink->allow_virtual_fallback = config ? (config->allow_virtual_fallback != 0u ? 1u : 0u) : 1u;
    sink->ring.init(req_cap, sink->channels, sink->sample_rate);

    sink->backend = sink->startOsBackend();
    if (sink->backend == DONG_AUDIO_BACKEND_NONE) {
        delete sink;
        return nullptr;
    }
    return sink;
}

DONG_API void dong_audio_sink_v2_destroy(DongAudioSinkV2* sink) {
    if (!sink) return;
    sink->playing.store(false, std::memory_order_release);
    sink->stopOsBackend();
    delete sink;
}

DONG_API DongAudioBackendKind dong_audio_sink_v2_get_backend(const DongAudioSinkV2* sink) {
    return sink ? sink->backend : DONG_AUDIO_BACKEND_NONE;
}

DONG_API uint32_t dong_audio_sink_v2_get_sample_rate(const DongAudioSinkV2* sink) {
    return sink ? sink->sample_rate : 0u;
}

DONG_API uint32_t dong_audio_sink_v2_get_channels(const DongAudioSinkV2* sink) {
    return sink ? sink->channels : 0u;
}

DONG_API DongAudioResult dong_audio_sink_v2_start(DongAudioSinkV2* sink) {
    if (!sink) return DONG_AUDIO_ERR_INVALID_ARG;
    sink->playing.store(true, std::memory_order_release);
    if (sink->backend == DONG_AUDIO_BACKEND_VIRTUAL &&
        !sink->host_pull_active.load(std::memory_order_acquire)) {
        sink->startVirtualClock();
    }
#if defined(__APPLE__) && !defined(__wasm__)
    if (sink->aq_queue) (void)AudioQueueStart(sink->aq_queue, nullptr);
#elif defined(__ANDROID__) && !defined(__wasm__)
    if (sink->aa_stream && aaudioRuntime().available) {
        (void)aaudioRuntime().fn_start(sink->aa_stream);
    }
#elif !defined(__wasm__)
    sink->ctrl_cv.notify_all();
#endif
    return DONG_AUDIO_OK;
}

DONG_API DongAudioResult dong_audio_sink_v2_pause(DongAudioSinkV2* sink) {
    if (!sink) return DONG_AUDIO_ERR_INVALID_ARG;
    if (sink->backend == DONG_AUDIO_BACKEND_VIRTUAL) {
        sink->updateVirtualClockPauseLocked();
    }
    sink->playing.store(false, std::memory_order_release);
#if defined(__APPLE__) && !defined(__wasm__)
    if (sink->aq_queue) (void)AudioQueuePause(sink->aq_queue);
#elif defined(__ANDROID__) && !defined(__wasm__)
    if (sink->aa_stream && aaudioRuntime().available) {
        (void)aaudioRuntime().fn_pause(sink->aa_stream);
    }
#elif !defined(__wasm__)
    sink->ctrl_cv.notify_all();
#endif
    return DONG_AUDIO_OK;
}

DONG_API DongAudioResult dong_audio_sink_v2_flush(DongAudioSinkV2* sink, uint64_t new_base_pts_us) {
    if (!sink) return DONG_AUDIO_ERR_INVALID_ARG;
    {
        SinkLockGuard lock(sink->ring_mutex);
        sink->ring.reset(new_base_pts_us);
        sink->resample_pos = 0.0;
    }
    sink->base_pts_us.store(new_base_pts_us, std::memory_order_release);
    sink->played_frames.store(0ULL, std::memory_order_release);
    sink->virtual_accum_us.store(0ULL, std::memory_order_release);
    sink->virtual_anchor_now_us.store(
        (sink->backend == DONG_AUDIO_BACKEND_VIRTUAL &&
         sink->playing.load(std::memory_order_acquire) &&
         !sink->host_pull_active.load(std::memory_order_acquire))
            ? steadyNowUs()
            : 0ULL,
        std::memory_order_release);
    sink->hw_clock_us.store(new_base_pts_us, std::memory_order_release);
    sink->flush_gen.fetch_add(1u, std::memory_order_release);
#if defined(__APPLE__) && !defined(__wasm__)
    if (sink->aq_queue) {
        (void)AudioQueueReset(sink->aq_queue);
        sink->aq_start_latched.store(false, std::memory_order_release);
    }
#elif defined(__ANDROID__) && !defined(__wasm__)
    if (sink->aa_stream && aaudioRuntime().available) {
        (void)aaudioRuntime().fn_flush(sink->aa_stream);
        sink->aa_start_latched.store(false, std::memory_order_release);
    }
#elif !defined(__wasm__)
    sink->ctrl_cv.notify_all();
#endif
    return DONG_AUDIO_OK;
}

DONG_API DongAudioResult dong_audio_sink_v2_set_volume(DongAudioSinkV2* sink, float volume) {
    if (!sink) return DONG_AUDIO_ERR_INVALID_ARG;
    const float clamped = std::clamp(std::isfinite(volume) ? volume : 0.0f, 0.0f, 1.0f);
    sink->volume.store(clamped, std::memory_order_release);
    return DONG_AUDIO_OK;
}

DONG_API float dong_audio_sink_v2_get_volume(const DongAudioSinkV2* sink) {
    return sink ? sink->volume.load(std::memory_order_acquire) : 0.0f;
}

DONG_API DongAudioResult dong_audio_sink_v2_set_muted(DongAudioSinkV2* sink, uint32_t muted) {
    if (!sink) return DONG_AUDIO_ERR_INVALID_ARG;
    sink->muted.store(muted != 0u ? 1u : 0u, std::memory_order_release);
    return DONG_AUDIO_OK;
}

DONG_API uint32_t dong_audio_sink_v2_get_muted(const DongAudioSinkV2* sink) {
    return sink ? sink->muted.load(std::memory_order_acquire) : 0u;
}

DONG_API DongAudioResult dong_audio_sink_v2_write_pcm(DongAudioSinkV2* sink,
                                                      const float* interleaved_pcm,
                                                      uint32_t frame_count,
                                                      uint32_t src_channels,
                                                      uint32_t src_sample_rate,
                                                      uint64_t pts_us,
                                                      uint32_t* out_frames_written) {
    if (!sink || (frame_count > 0u && !interleaved_pcm)) return DONG_AUDIO_ERR_INVALID_ARG;
    if (out_frames_written) *out_frames_written = 0u;
    if (frame_count == 0u) return DONG_AUDIO_OK;

    const uint32_t sch = (src_channels > 0u) ? src_channels : sink->channels;
    const uint32_t srate = (src_sample_rate > 0u) ? src_sample_rate : sink->sample_rate;

    uint32_t written = 0u;
    {
        SinkLockGuard lock(sink->ring_mutex);
        if (sink->ring.write_frame == 0ULL && sink->ring.read_frame == 0ULL && pts_us > 0ULL &&
            sink->base_pts_us.load(std::memory_order_relaxed) == 0ULL) {
            sink->ring.base_pts_us = pts_us;
            sink->base_pts_us.store(pts_us, std::memory_order_release);
            sink->hw_clock_us.store(pts_us, std::memory_order_release);
        }

        if (sch == sink->channels && srate == sink->sample_rate) {
            written = sink->ring.write(interleaved_pcm, frame_count);
        } else {
            if (sink->resample_src_rate != srate) {
                sink->resample_src_rate = srate;
                sink->resample_pos = 0.0;
            }
            const double step = static_cast<double>(srate) / static_cast<double>(sink->sample_rate);
            const uint32_t avail = sink->ring.availableFrames();
            const uint32_t est_out = static_cast<uint32_t>(
                std::ceil(static_cast<double>(frame_count) / std::max(step, 1e-6)));
            const uint32_t target_out = std::min(avail, est_out);
            sink->convert_scratch.resize(static_cast<size_t>(target_out) * sink->channels);

            uint32_t produced = 0u;
            double pos = sink->resample_pos;
            while (produced < target_out && pos < static_cast<double>(frame_count)) {
                const uint32_t i0 = static_cast<uint32_t>(pos);
                const uint32_t i1 = std::min(i0 + 1u, frame_count - 1u);
                const float frac = static_cast<float>(pos - static_cast<double>(i0));
                float* dst_f = sink->convert_scratch.data() + static_cast<size_t>(produced) * sink->channels;
                for (uint32_t c = 0; c < sink->channels; ++c) {
                    const float s0 = (sch == 1u)
                                         ? interleaved_pcm[i0]
                                         : (c < sch ? interleaved_pcm[static_cast<size_t>(i0) * sch + c] : 0.0f);
                    const float s1 = (sch == 1u)
                                         ? interleaved_pcm[i1]
                                         : (c < sch ? interleaved_pcm[static_cast<size_t>(i1) * sch + c] : 0.0f);
                    dst_f[c] = s0 + (s1 - s0) * frac;
                }
                ++produced;
                pos += step;
            }
            sink->resample_pos = (pos >= static_cast<double>(frame_count))
                                     ? (pos - static_cast<double>(frame_count))
                                     : pos;
            written = sink->ring.write(sink->convert_scratch.data(), produced);
        }
    }

    // If a host engine mixer callback is installed, offer newly queued frames directly.
    DongAudioHostMixCallbackV2 cb = nullptr;
    void* cb_user = nullptr;
    {
        SinkLockGuard lock(sink->host_cb_mutex);
        cb = sink->host_cb;
        cb_user = sink->host_cb_user;
    }
    if (cb && written > 0u) {
        const float gain = sink->muted.load(std::memory_order_relaxed)
                               ? 0.0f
                               : sink->volume.load(std::memory_order_relaxed);
        SinkLockGuard cb_lock(sink->host_cb_mutex);
        if (sink->host_cb == cb) {
            sink->host_scratch.resize(static_cast<size_t>(written) * sink->channels);
            {
                SinkLockGuard lock(sink->ring_mutex);
                const uint64_t end_pos = sink->ring.write_frame;
                const uint64_t start_pos = end_pos - written;
                const uint32_t ridx = static_cast<uint32_t>(start_pos & sink->ring.mask);
                const uint32_t first = std::min(written, sink->ring.capacity_frames - ridx);
                const uint32_t second = written - first;
                std::memcpy(sink->host_scratch.data(),
                            sink->ring.buf.data() + static_cast<size_t>(ridx) * sink->channels,
                            static_cast<size_t>(first) * sink->channels * sizeof(float));
                if (second > 0u) {
                    std::memcpy(sink->host_scratch.data() + static_cast<size_t>(first) * sink->channels,
                                sink->ring.buf.data(),
                                static_cast<size_t>(second) * sink->channels * sizeof(float));
                }
            }
            if (gain == 0.0f) {
                std::memset(sink->host_scratch.data(), 0, sink->host_scratch.size() * sizeof(float));
            } else if (std::fabs(gain - 1.0f) > 1e-4f) {
                for (float& s : sink->host_scratch) s *= gain;
            }
            const uint32_t consumed = cb(cb_user, sink->host_scratch.data(), written,
                                         sink->channels, sink->sample_rate);
            if (consumed > 0u) {
                const uint32_t clamped = std::min(consumed, written);
                {
                    SinkLockGuard lock(sink->ring_mutex);
                    sink->ring.discard(clamped);
                }
                sink->played_frames.fetch_add(clamped, std::memory_order_relaxed);
            }
        }
    }

    if (out_frames_written) *out_frames_written = written;
    return DONG_AUDIO_OK;
}

DONG_API uint32_t dong_audio_sink_v2_available_frames(const DongAudioSinkV2* sink) {
    if (!sink) return 0u;
    SinkLockGuard lock(const_cast<DongAudioSinkV2*>(sink)->ring_mutex);
    return sink->ring.availableFrames();
}

DONG_API uint32_t dong_audio_sink_v2_queued_frames(const DongAudioSinkV2* sink) {
    if (!sink) return 0u;
    SinkLockGuard lock(const_cast<DongAudioSinkV2*>(sink)->ring_mutex);
    return sink->ring.queuedFrames();
}

DONG_API uint64_t dong_audio_sink_v2_get_clock_us(const DongAudioSinkV2* sink) {
    if (!sink) return 0ULL;
    if (sink->backend == DONG_AUDIO_BACKEND_HOST_CALLBACK ||
        sink->host_pull_active.load(std::memory_order_acquire)) {
        const uint64_t base = sink->base_pts_us.load(std::memory_order_acquire);
        const uint64_t played = sink->played_frames.load(std::memory_order_acquire);
        return base + mulDivU64(played, 1000000ULL, sink->sample_rate);
    }
    if (sink->hw_clock_valid.load(std::memory_order_acquire)) {
        return sink->hw_clock_us.load(std::memory_order_acquire);
    }
    return sink->currentVirtualClockUs();
}

DONG_API DongAudioResult dong_audio_sink_v2_set_host_callback(DongAudioSinkV2* sink,
                                                              DongAudioHostMixCallbackV2 callback,
                                                              void* user_data) {
    if (!sink) return DONG_AUDIO_ERR_INVALID_ARG;
    {
        SinkLockGuard lock(sink->host_cb_mutex);
        sink->host_cb = callback;
        sink->host_cb_user = callback ? user_data : nullptr;
    }
    if (callback) {
        if (sink->os_backend != DONG_AUDIO_BACKEND_NONE) {
            sink->stopOsBackend();
        }
        sink->updateVirtualClockPauseLocked();
        sink->backend = DONG_AUDIO_BACKEND_HOST_CALLBACK;
        sink->host_pull_active.store(true, std::memory_order_release);
    } else {
        sink->host_pull_active.store(false, std::memory_order_release);
        sink->backend = sink->startOsBackend();
        if (sink->backend == DONG_AUDIO_BACKEND_VIRTUAL &&
            sink->playing.load(std::memory_order_acquire)) {
            sink->startVirtualClock();
        }
    }
    return DONG_AUDIO_OK;
}

DONG_API DongAudioResult dong_audio_sink_v2_pull_pcm(DongAudioSinkV2* sink,
                                                     float* out_interleaved_pcm,
                                                     uint32_t max_frames,
                                                     uint32_t* out_frames_read,
                                                     uint64_t* out_pts_us) {
    if (!sink || (max_frames > 0u && !out_interleaved_pcm)) return DONG_AUDIO_ERR_INVALID_ARG;
    if (out_frames_read) *out_frames_read = 0u;
    if (out_pts_us) *out_pts_us = 0ULL;
    if (max_frames == 0u) return DONG_AUDIO_OK;

    if (sink->backend == DONG_AUDIO_BACKEND_VIRTUAL &&
        !sink->host_pull_active.exchange(true, std::memory_order_acq_rel)) {
        sink->updateVirtualClockPauseLocked();
    }

    uint32_t read_n = 0u;
    uint64_t pts = 0ULL;
    {
        SinkLockGuard lock(sink->ring_mutex);
        read_n = sink->ring.read(out_interleaved_pcm, max_frames, &pts);
    }
    if (read_n > 0u) {
        const float gain = sink->muted.load(std::memory_order_relaxed)
                               ? 0.0f
                               : sink->volume.load(std::memory_order_relaxed);
        const size_t n_samples = static_cast<size_t>(read_n) * sink->channels;
        if (gain == 0.0f) {
            std::memset(out_interleaved_pcm, 0, n_samples * sizeof(float));
        } else if (std::fabs(gain - 1.0f) > 1e-4f) {
            for (size_t i = 0; i < n_samples; ++i) {
                out_interleaved_pcm[i] *= gain;
            }
        }
        sink->played_frames.fetch_add(read_n, std::memory_order_relaxed);
    }
    if (out_frames_read) *out_frames_read = read_n;
    if (out_pts_us) *out_pts_us = pts;
    return DONG_AUDIO_OK;
}

} // extern "C"
