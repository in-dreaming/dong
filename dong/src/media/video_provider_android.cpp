#include "video_provider_platform.hpp"

#if defined(__ANDROID__) && !defined(__wasm__)

#include <dlfcn.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dong::media {
namespace {

// Zero-link-dep Android NDK Media ABI (loaded via dlopen("libmediandk.so")).
struct AMediaExtractor;
struct AMediaCodec;
struct AMediaFormat;

struct AMediaCodecBufferInfo {
    int32_t offset;
    int32_t size;
    int64_t presentationTimeUs;
    uint32_t flags;
};

static constexpr uint32_t kBufferFlagEndOfStream = 4u;
static constexpr int32_t kSeekModeClosestSync = 2;
static constexpr ssize_t kInfoTryAgainLater = -1;
static constexpr ssize_t kInfoOutputFormatChanged = -2;
static constexpr ssize_t kInfoOutputBuffersChanged = -3;
static constexpr int32_t kColorFormatYuv420Planar = 19;      // I420
static constexpr int32_t kColorFormatYuv420SemiPlanar = 21;  // NV12
static constexpr int32_t kPcmEncodingFloat = 4;

using PFN_AMediaExtractor_new = AMediaExtractor* (*)();
using PFN_AMediaExtractor_delete = int32_t (*)(AMediaExtractor*);
using PFN_AMediaExtractor_setDataSource = int32_t (*)(AMediaExtractor*, const char*);
using PFN_AMediaExtractor_setDataSourceFd = int32_t (*)(AMediaExtractor*, int, off64_t, off64_t);
using PFN_AMediaExtractor_getTrackCount = size_t (*)(AMediaExtractor*);
using PFN_AMediaExtractor_getTrackFormat = AMediaFormat* (*)(AMediaExtractor*, size_t);
using PFN_AMediaExtractor_selectTrack = int32_t (*)(AMediaExtractor*, size_t);
using PFN_AMediaExtractor_readSampleData = ssize_t (*)(AMediaExtractor*, uint8_t*, size_t);
using PFN_AMediaExtractor_getSampleTrackIndex = int (*)(AMediaExtractor*);
using PFN_AMediaExtractor_getSampleTime = int64_t (*)(AMediaExtractor*);
using PFN_AMediaExtractor_advance = bool (*)(AMediaExtractor*);
using PFN_AMediaExtractor_seekTo = int32_t (*)(AMediaExtractor*, int64_t, int);

using PFN_AMediaCodec_createDecoderByType = AMediaCodec* (*)(const char*);
using PFN_AMediaCodec_delete = int32_t (*)(AMediaCodec*);
using PFN_AMediaCodec_configure = int32_t (*)(AMediaCodec*, const AMediaFormat*, void*, void*, uint32_t);
using PFN_AMediaCodec_start = int32_t (*)(AMediaCodec*);
using PFN_AMediaCodec_flush = int32_t (*)(AMediaCodec*);
using PFN_AMediaCodec_stop = int32_t (*)(AMediaCodec*);
using PFN_AMediaCodec_dequeueInputBuffer = ssize_t (*)(AMediaCodec*, int64_t);
using PFN_AMediaCodec_getInputBuffer = uint8_t* (*)(AMediaCodec*, size_t, size_t*);
using PFN_AMediaCodec_queueInputBuffer = int32_t (*)(AMediaCodec*, size_t, off_t, size_t, uint64_t, uint32_t);
using PFN_AMediaCodec_dequeueOutputBuffer = ssize_t (*)(AMediaCodec*, AMediaCodecBufferInfo*, int64_t);
using PFN_AMediaCodec_getOutputBuffer = uint8_t* (*)(AMediaCodec*, size_t, size_t*);
using PFN_AMediaCodec_releaseOutputBuffer = int32_t (*)(AMediaCodec*, size_t, bool);
using PFN_AMediaCodec_getOutputFormat = AMediaFormat* (*)(AMediaCodec*);

using PFN_AMediaFormat_delete = int32_t (*)(AMediaFormat*);
using PFN_AMediaFormat_getString = bool (*)(AMediaFormat*, const char*, const char**);
using PFN_AMediaFormat_getInt32 = bool (*)(AMediaFormat*, const char*, int32_t*);
using PFN_AMediaFormat_getInt64 = bool (*)(AMediaFormat*, const char*, int64_t*);

struct MediaNdkRuntime {
    void* lib = nullptr;
    PFN_AMediaExtractor_new ex_new = nullptr;
    PFN_AMediaExtractor_delete ex_del = nullptr;
    PFN_AMediaExtractor_setDataSource ex_set_ds = nullptr;
    PFN_AMediaExtractor_setDataSourceFd ex_set_ds_fd = nullptr;
    PFN_AMediaExtractor_getTrackCount ex_track_count = nullptr;
    PFN_AMediaExtractor_getTrackFormat ex_track_fmt = nullptr;
    PFN_AMediaExtractor_selectTrack ex_select = nullptr;
    PFN_AMediaExtractor_readSampleData ex_read = nullptr;
    PFN_AMediaExtractor_getSampleTrackIndex ex_track_idx = nullptr;
    PFN_AMediaExtractor_getSampleTime ex_sample_time = nullptr;
    PFN_AMediaExtractor_advance ex_advance = nullptr;
    PFN_AMediaExtractor_seekTo ex_seek = nullptr;

    PFN_AMediaCodec_createDecoderByType c_create = nullptr;
    PFN_AMediaCodec_delete c_del = nullptr;
    PFN_AMediaCodec_configure c_cfg = nullptr;
    PFN_AMediaCodec_start c_start = nullptr;
    PFN_AMediaCodec_flush c_flush = nullptr;
    PFN_AMediaCodec_stop c_stop = nullptr;
    PFN_AMediaCodec_dequeueInputBuffer c_deq_in = nullptr;
    PFN_AMediaCodec_getInputBuffer c_get_in = nullptr;
    PFN_AMediaCodec_queueInputBuffer c_q_in = nullptr;
    PFN_AMediaCodec_dequeueOutputBuffer c_deq_out = nullptr;
    PFN_AMediaCodec_getOutputBuffer c_get_out = nullptr;
    PFN_AMediaCodec_releaseOutputBuffer c_rel_out = nullptr;
    PFN_AMediaCodec_getOutputFormat c_out_fmt = nullptr;

    PFN_AMediaFormat_delete f_del = nullptr;
    PFN_AMediaFormat_getString f_get_str = nullptr;
    PFN_AMediaFormat_getInt32 f_get_i32 = nullptr;
    PFN_AMediaFormat_getInt64 f_get_i64 = nullptr;

    bool available = false;

    MediaNdkRuntime() {
        lib = dlopen("libmediandk.so", RTLD_LAZY);
        if (!lib) return;
        ex_new = reinterpret_cast<PFN_AMediaExtractor_new>(dlsym(lib, "AMediaExtractor_new"));
        ex_del = reinterpret_cast<PFN_AMediaExtractor_delete>(dlsym(lib, "AMediaExtractor_delete"));
        ex_set_ds = reinterpret_cast<PFN_AMediaExtractor_setDataSource>(dlsym(lib, "AMediaExtractor_setDataSource"));
        ex_set_ds_fd = reinterpret_cast<PFN_AMediaExtractor_setDataSourceFd>(dlsym(lib, "AMediaExtractor_setDataSourceFd"));
        ex_track_count = reinterpret_cast<PFN_AMediaExtractor_getTrackCount>(dlsym(lib, "AMediaExtractor_getTrackCount"));
        ex_track_fmt = reinterpret_cast<PFN_AMediaExtractor_getTrackFormat>(dlsym(lib, "AMediaExtractor_getTrackFormat"));
        ex_select = reinterpret_cast<PFN_AMediaExtractor_selectTrack>(dlsym(lib, "AMediaExtractor_selectTrack"));
        ex_read = reinterpret_cast<PFN_AMediaExtractor_readSampleData>(dlsym(lib, "AMediaExtractor_readSampleData"));
        ex_track_idx = reinterpret_cast<PFN_AMediaExtractor_getSampleTrackIndex>(dlsym(lib, "AMediaExtractor_getSampleTrackIndex"));
        ex_sample_time = reinterpret_cast<PFN_AMediaExtractor_getSampleTime>(dlsym(lib, "AMediaExtractor_getSampleTime"));
        ex_advance = reinterpret_cast<PFN_AMediaExtractor_advance>(dlsym(lib, "AMediaExtractor_advance"));
        ex_seek = reinterpret_cast<PFN_AMediaExtractor_seekTo>(dlsym(lib, "AMediaExtractor_seekTo"));

        c_create = reinterpret_cast<PFN_AMediaCodec_createDecoderByType>(dlsym(lib, "AMediaCodec_createDecoderByType"));
        c_del = reinterpret_cast<PFN_AMediaCodec_delete>(dlsym(lib, "AMediaCodec_delete"));
        c_cfg = reinterpret_cast<PFN_AMediaCodec_configure>(dlsym(lib, "AMediaCodec_configure"));
        c_start = reinterpret_cast<PFN_AMediaCodec_start>(dlsym(lib, "AMediaCodec_start"));
        c_flush = reinterpret_cast<PFN_AMediaCodec_flush>(dlsym(lib, "AMediaCodec_flush"));
        c_stop = reinterpret_cast<PFN_AMediaCodec_stop>(dlsym(lib, "AMediaCodec_stop"));
        c_deq_in = reinterpret_cast<PFN_AMediaCodec_dequeueInputBuffer>(dlsym(lib, "AMediaCodec_dequeueInputBuffer"));
        c_get_in = reinterpret_cast<PFN_AMediaCodec_getInputBuffer>(dlsym(lib, "AMediaCodec_getInputBuffer"));
        c_q_in = reinterpret_cast<PFN_AMediaCodec_queueInputBuffer>(dlsym(lib, "AMediaCodec_queueInputBuffer"));
        c_deq_out = reinterpret_cast<PFN_AMediaCodec_dequeueOutputBuffer>(dlsym(lib, "AMediaCodec_dequeueOutputBuffer"));
        c_get_out = reinterpret_cast<PFN_AMediaCodec_getOutputBuffer>(dlsym(lib, "AMediaCodec_getOutputBuffer"));
        c_rel_out = reinterpret_cast<PFN_AMediaCodec_releaseOutputBuffer>(dlsym(lib, "AMediaCodec_releaseOutputBuffer"));
        c_out_fmt = reinterpret_cast<PFN_AMediaCodec_getOutputFormat>(dlsym(lib, "AMediaCodec_getOutputFormat"));

        f_del = reinterpret_cast<PFN_AMediaFormat_delete>(dlsym(lib, "AMediaFormat_delete"));
        f_get_str = reinterpret_cast<PFN_AMediaFormat_getString>(dlsym(lib, "AMediaFormat_getString"));
        f_get_i32 = reinterpret_cast<PFN_AMediaFormat_getInt32>(dlsym(lib, "AMediaFormat_getInt32"));
        f_get_i64 = reinterpret_cast<PFN_AMediaFormat_getInt64>(dlsym(lib, "AMediaFormat_getInt64"));

        available = ex_new && ex_del && ex_set_ds && ex_track_count && ex_track_fmt &&
                    ex_select && ex_read && ex_track_idx && ex_sample_time &&
                    ex_advance && ex_seek && c_create && c_del && c_cfg && c_start &&
                    c_flush && c_stop && c_deq_in && c_get_in && c_q_in &&
                    c_deq_out && c_get_out && c_rel_out && c_out_fmt &&
                    f_del && f_get_str && f_get_i32 && f_get_i64;
    }
};

MediaNdkRuntime& ndkMedia() {
    static MediaNdkRuntime rt;
    return rt;
}

struct AndroidFrameSlot {
    uint32_t width = 0;
    uint32_t height = 0;
    DongVideoPlaneFormat format = DONG_VIDEO_FORMAT_NV12;
    DongVideoColorSpace color_space = DONG_VIDEO_COLOR_SPACE_BT709;
    DongVideoColorRange color_range = DONG_VIDEO_COLOR_RANGE_LIMITED;
    uint64_t pts_us = 0;
    uint64_t duration_us = 33333ULL;
    uint64_t epoch = 0;
    uint32_t plane_count = 0;
    uint32_t plane_stride[DONG_VIDEO_MAX_PLANES]{};
    uint32_t plane_w[DONG_VIDEO_MAX_PLANES]{};
    uint32_t plane_h[DONG_VIDEO_MAX_PLANES]{};
    std::vector<uint8_t> plane_buf[DONG_VIDEO_MAX_PLANES];
};

struct AndroidAudioRing {
    std::vector<float> buf;
    uint32_t channels = 0;
    uint32_t sample_rate = 0;
    uint32_t capacity = 0;
    uint32_t read_idx = 0;
    uint32_t write_idx = 0;
    uint32_t count = 0;
    uint64_t head_pts_us = 0;
    bool head_pts_valid = false;

    void init(uint32_t sr, uint32_t ch) {
        sample_rate = sr;
        channels = ch;
        capacity = std::max<uint32_t>(48000u, sr * 2u);
        buf.assign(static_cast<size_t>(capacity) * ch, 0.0f);
        read_idx = write_idx = count = 0;
        head_pts_us = 0;
        head_pts_valid = false;
    }

    void clear(uint64_t pts_us) noexcept {
        read_idx = write_idx = count = 0;
        head_pts_us = pts_us;
        head_pts_valid = false;
    }

    uint32_t queued() const noexcept { return count; }
    uint32_t freeFrames() const noexcept { return capacity - count; }

    void push(const float* src, uint32_t frames, uint64_t pts_us) noexcept {
        const uint32_t n = std::min(frames, freeFrames());
        if (n == 0u || !src || channels == 0u) return;
        if (!head_pts_valid) {
            head_pts_us = pts_us;
            head_pts_valid = true;
        }
        const uint32_t first = std::min(n, capacity - write_idx);
        const uint32_t second = n - first;
        std::memcpy(buf.data() + static_cast<size_t>(write_idx) * channels,
                    src, static_cast<size_t>(first) * channels * sizeof(float));
        if (second > 0u) {
            std::memcpy(buf.data(), src + static_cast<size_t>(first) * channels,
                        static_cast<size_t>(second) * channels * sizeof(float));
        }
        write_idx = (write_idx + n) % capacity;
        count += n;
    }

    uint32_t pop(float* dst, uint32_t max_frames, uint64_t* out_pts_us) noexcept {
        if (out_pts_us) *out_pts_us = head_pts_us;
        const uint32_t n = std::min(max_frames, count);
        if (n == 0u || !dst || channels == 0u) return 0u;
        const uint32_t first = std::min(n, capacity - read_idx);
        const uint32_t second = n - first;
        std::memcpy(dst, buf.data() + static_cast<size_t>(read_idx) * channels,
                    static_cast<size_t>(first) * channels * sizeof(float));
        if (second > 0u) {
            std::memcpy(dst + static_cast<size_t>(first) * channels, buf.data(),
                        static_cast<size_t>(second) * channels * sizeof(float));
        }
        read_idx = (read_idx + n) % capacity;
        count -= n;
        if (sample_rate > 0u) {
            head_pts_us += (static_cast<uint64_t>(n) * 1000000ULL) / sample_rate;
        }
        return n;
    }
};

struct AndroidDecoder {
    std::string uri;
    std::vector<uint8_t> mem_bytes;
    int mem_fd = -1;
    FILE* mem_file = nullptr;

    std::mutex mutex;
    std::condition_variable cv_worker;
    std::condition_variable cv_init;

    bool init_done = false;
    bool init_ok = false;
    bool stop = false;
    bool paused = false;
    bool looping = false;
    bool video_eof = false;
    bool audio_eof = false;
    bool has_pending_seek = false;
    uint64_t pending_seek_us = 0;

    DongVideoStreamInfo info{};
    DongVideoAudioInfo audio_info{};
    DongVideoStats stats{};

    static constexpr size_t kMaxQueuedFrames = 10u;
    std::deque<std::unique_ptr<AndroidFrameSlot>> queue;
    std::vector<std::unique_ptr<AndroidFrameSlot>> free_slots;
    std::vector<std::unique_ptr<AndroidFrameSlot>> checked_out;
    AndroidAudioRing audio_ring;
    std::vector<float> audio_scratch;

    uint64_t worker_epoch = 0;
    uint64_t consumer_epoch = 0;
    uint64_t last_delivered_pts_us = 0;
    std::thread worker;

    ~AndroidDecoder() {
        if (mem_fd >= 0) {
            close(mem_fd);
            mem_fd = -1;
        }
        if (mem_file) {
            std::fclose(mem_file);
            mem_file = nullptr;
        }
    }

    std::unique_ptr<AndroidFrameSlot> borrowSlotLocked() {
        if (!free_slots.empty()) {
            auto s = std::move(free_slots.back());
            free_slots.pop_back();
            return s;
        }
        return std::make_unique<AndroidFrameSlot>();
    }

    void workerMain() {
        auto& rt = ndkMedia();
        AMediaExtractor* ex = rt.ex_new();
        AMediaCodec* vcodec = nullptr;
        AMediaCodec* acodec = nullptr;
        int vtrack = -1;
        int atrack = -1;

        auto cleanup = [&]() {
            if (vcodec) { (void)rt.c_stop(vcodec); (void)rt.c_del(vcodec); vcodec = nullptr; }
            if (acodec) { (void)rt.c_stop(acodec); (void)rt.c_del(acodec); acodec = nullptr; }
            if (ex) { (void)rt.ex_del(ex); ex = nullptr; }
        };
        auto failInit = [&]() {
            {
                std::lock_guard<std::mutex> lock(mutex);
                init_ok = false;
                init_done = true;
            }
            cv_init.notify_all();
            cleanup();
        };

        if (!ex) {
            failInit();
            return;
        }

        int32_t ds_rc = -1;
        if (!mem_bytes.empty() && rt.ex_set_ds_fd) {
            int fd = -1;
#if defined(__NR_memfd_create)
            fd = static_cast<int>(syscall(__NR_memfd_create, "dong_vid", 0));
#endif
            if (fd >= 0) {
                size_t written = 0u;
                while (written < mem_bytes.size()) {
                    const ssize_t w = write(fd, mem_bytes.data() + written, mem_bytes.size() - written);
                    if (w <= 0) {
                        close(fd);
                        fd = -1;
                        break;
                    }
                    written += static_cast<size_t>(w);
                }
                if (fd >= 0) {
                    (void)lseek(fd, 0, SEEK_SET);
                    mem_fd = fd;
                    ds_rc = rt.ex_set_ds_fd(ex, mem_fd, 0, static_cast<off64_t>(mem_bytes.size()));
                }
            }
            if (ds_rc != 0 && mem_fd < 0) {
                mem_file = std::tmpfile();
                if (!mem_file) { failInit(); return; }
                if (std::fwrite(mem_bytes.data(), 1u, mem_bytes.size(), mem_file) != mem_bytes.size()) {
                    failInit();
                    return;
                }
                std::fflush(mem_file);
                ds_rc = rt.ex_set_ds_fd(ex, fileno(mem_file), 0, static_cast<off64_t>(mem_bytes.size()));
            }
            mem_bytes.clear();
        } else {
            ds_rc = rt.ex_set_ds(ex, uri.c_str());
        }
        if (ds_rc != 0) {
            failInit();
            return;
        }

        const size_t tcount = rt.ex_track_count(ex);
        int32_t width = 0, height = 0, color_fmt = kColorFormatYuv420SemiPlanar;
        int32_t stride = 0, slice_h = 0;
        int64_t dur_us = 0;
        int32_t audio_sr = 0, audio_ch = 0, pcm_enc = 2;

        for (size_t i = 0; i < tcount; ++i) {
            AMediaFormat* fmt = rt.ex_track_fmt(ex, i);
            if (!fmt) continue;
            const char* mime = nullptr;
            if (rt.f_get_str(fmt, "mime", &mime) && mime) {
                if (vtrack < 0 && std::strncmp(mime, "video/", 6) == 0) {
                    vtrack = static_cast<int>(i);
                    (void)rt.f_get_i32(fmt, "width", &width);
                    (void)rt.f_get_i32(fmt, "height", &height);
                    (void)rt.f_get_i64(fmt, "durationUs", &dur_us);
                    vcodec = rt.c_create(mime);
                    if (vcodec && rt.c_cfg(vcodec, fmt, nullptr, nullptr, 0u) == 0 &&
                        rt.c_start(vcodec) == 0) {
                        (void)rt.ex_select(ex, i);
                    } else if (vcodec) {
                        (void)rt.c_del(vcodec);
                        vcodec = nullptr;
                    }
                } else if (atrack < 0 && std::strncmp(mime, "audio/", 6) == 0) {
                    atrack = static_cast<int>(i);
                    (void)rt.f_get_i32(fmt, "sample-rate", &audio_sr);
                    (void)rt.f_get_i32(fmt, "channel-count", &audio_ch);
                    acodec = rt.c_create(mime);
                    if (acodec && rt.c_cfg(acodec, fmt, nullptr, nullptr, 0u) == 0 &&
                        rt.c_start(acodec) == 0) {
                        (void)rt.ex_select(ex, i);
                    } else if (acodec) {
                        (void)rt.c_del(acodec);
                        acodec = nullptr;
                        atrack = -1;
                    }
                }
            }
            (void)rt.f_del(fmt);
        }

        if (vtrack < 0 || !vcodec || width <= 0 || height <= 0) {
            failInit();
            return;
        }
        stride = width;
        slice_h = height;
        const bool has_audio = (atrack >= 0 && acodec != nullptr && audio_sr > 0 && audio_ch > 0);
        const uint32_t audio_high_water = has_audio ? std::max<uint32_t>(24000u, (static_cast<uint32_t>(audio_sr) * 3u) / 4u) : 0u;

        {
            std::lock_guard<std::mutex> lock(mutex);
            info.width = static_cast<uint32_t>(width);
            info.height = static_cast<uint32_t>(height);
            info.fps_num = 30u;
            info.fps_den = 1u;
            info.duration_us = (dur_us > 0) ? static_cast<uint64_t>(dur_us) : 0ULL;
            info.format = DONG_VIDEO_FORMAT_NV12;
            info.color_space = (height >= 720) ? DONG_VIDEO_COLOR_SPACE_BT709 : DONG_VIDEO_COLOR_SPACE_BT601;
            info.color_range = DONG_VIDEO_COLOR_RANGE_LIMITED;
            info.flags = has_audio ? DONG_VIDEO_STREAM_FLAG_HAS_AUDIO : DONG_VIDEO_STREAM_FLAG_NONE;
            audio_info.has_audio = has_audio ? 1u : 0u;
            audio_info.audio_sample_rate = static_cast<uint32_t>(audio_sr);
            audio_info.audio_channels = static_cast<uint32_t>(audio_ch);
            if (has_audio) audio_ring.init(static_cast<uint32_t>(audio_sr), static_cast<uint32_t>(audio_ch));
            stats.is_hardware_accelerated = 1u;
            init_ok = true;
            init_done = true;
        }
        cv_init.notify_all();

        bool extractor_eof = false;
        uint64_t cur_epoch = 0;

        while (true) {
            bool do_seek = false;
            uint64_t seek_us = 0;
            bool do_loop = false;
            {
                std::unique_lock<std::mutex> lock(mutex);
                cv_worker.wait(lock, [&]() {
                    const bool need_v = (!video_eof && queue.size() < kMaxQueuedFrames);
                    const bool need_a = (has_audio && !audio_eof && audio_ring.queued() < audio_high_water);
                    return stop || has_pending_seek || need_v || need_a;
                });
                if (stop) break;
                if (has_pending_seek) {
                    do_seek = true;
                    seek_us = pending_seek_us;
                    has_pending_seek = false;
                    video_eof = false;
                    audio_eof = false;
                    extractor_eof = false;
                    while (!queue.empty()) {
                        free_slots.push_back(std::move(queue.front()));
                        queue.pop_front();
                    }
                    if (has_audio) audio_ring.clear(seek_us);
                    cur_epoch = ++worker_epoch;
                }
                do_loop = looping;
            }

            if (do_seek) {
                (void)rt.ex_seek(ex, static_cast<int64_t>(seek_us), kSeekModeClosestSync);
                (void)rt.c_flush(vcodec);
                if (acodec) (void)rt.c_flush(acodec);
                continue;
            }

            // Feed one compressed packet into its matching codec.
            if (!extractor_eof) {
                const int tidx = rt.ex_track_idx(ex);
                AMediaCodec* target = (tidx == vtrack) ? vcodec : ((tidx == atrack) ? acodec : nullptr);
                if (!target) {
                    if (!rt.ex_advance(ex)) extractor_eof = true;
                } else {
                    const ssize_t in_idx = rt.c_deq_in(target, 5000);
                    if (in_idx >= 0) {
                        size_t in_sz = 0;
                        uint8_t* in_buf = rt.c_get_in(target, static_cast<size_t>(in_idx), &in_sz);
                        if (in_buf) {
                            const ssize_t n = rt.ex_read(ex, in_buf, in_sz);
                            if (n < 0) {
                                (void)rt.c_q_in(target, static_cast<size_t>(in_idx), 0, 0, 0, kBufferFlagEndOfStream);
                                extractor_eof = true;
                            } else {
                                const int64_t pts = rt.ex_sample_time(ex);
                                (void)rt.c_q_in(target, static_cast<size_t>(in_idx), 0, static_cast<size_t>(n),
                                                pts > 0 ? static_cast<uint64_t>(pts) : 0ULL, 0u);
                                if (!rt.ex_advance(ex)) {
                                    extractor_eof = true;
                                }
                            }
                        }
                    }
                }
                if (extractor_eof) {
                    const ssize_t vin = rt.c_deq_in(vcodec, 0);
                    if (vin >= 0) {
                        (void)rt.c_q_in(vcodec, static_cast<size_t>(vin), 0, 0, 0, kBufferFlagEndOfStream);
                    }
                    if (acodec) {
                        const ssize_t ain = rt.c_deq_in(acodec, 0);
                        if (ain >= 0) {
                            (void)rt.c_q_in(acodec, static_cast<size_t>(ain), 0, 0, 0, kBufferFlagEndOfStream);
                        }
                    }
                }
            }

            // Drain video output.
            if (!video_eof) {
                AMediaCodecBufferInfo bi{};
                const ssize_t out_idx = rt.c_deq_out(vcodec, &bi, 2000);
                if (out_idx == kInfoOutputFormatChanged) {
                    if (AMediaFormat* fmt = rt.c_out_fmt(vcodec)) {
                        (void)rt.f_get_i32(fmt, "width", &width);
                        (void)rt.f_get_i32(fmt, "height", &height);
                        (void)rt.f_get_i32(fmt, "color-format", &color_fmt);
                        (void)rt.f_get_i32(fmt, "stride", &stride);
                        (void)rt.f_get_i32(fmt, "slice-height", &slice_h);
                        if (stride <= 0) stride = width;
                        if (slice_h <= 0) slice_h = height;
                        (void)rt.f_del(fmt);
                    }
                } else if (out_idx >= 0) {
                    if (bi.flags & kBufferFlagEndOfStream) {
                        (void)rt.c_rel_out(vcodec, static_cast<size_t>(out_idx), false);
                        if (do_loop) {
                            (void)rt.ex_seek(ex, 0, kSeekModeClosestSync);
                            (void)rt.c_flush(vcodec);
                            if (acodec) (void)rt.c_flush(acodec);
                            extractor_eof = false;
                            std::lock_guard<std::mutex> lock(mutex);
                            video_eof = false;
                            audio_eof = false;
                            cur_epoch = ++worker_epoch;
                        } else {
                            std::lock_guard<std::mutex> lock(mutex);
                            video_eof = true;
                        }
                    } else {
                        size_t out_sz = 0;
                        const uint8_t* out_buf = rt.c_get_out(vcodec, static_cast<size_t>(out_idx), &out_sz);
                        if (out_buf && bi.size > 0 && width > 0 && height > 0) {
                            const uint8_t* base = out_buf + bi.offset;
                            std::unique_ptr<AndroidFrameSlot> slot;
                            {
                                std::lock_guard<std::mutex> lock(mutex);
                                slot = borrowSlotLocked();
                            }
                            const uint32_t w = static_cast<uint32_t>(width);
                            const uint32_t h = static_cast<uint32_t>(height);
                            const uint32_t st = static_cast<uint32_t>(stride > 0 ? stride : width);
                            const uint32_t sh = static_cast<uint32_t>(slice_h > 0 ? slice_h : height);
                            slot->width = w;
                            slot->height = h;
                            slot->pts_us = (bi.presentationTimeUs > 0) ? static_cast<uint64_t>(bi.presentationTimeUs) : 0ULL;
                            slot->color_space = (h >= 720u) ? DONG_VIDEO_COLOR_SPACE_BT709 : DONG_VIDEO_COLOR_SPACE_BT601;
                            slot->color_range = DONG_VIDEO_COLOR_RANGE_LIMITED;

                            const uint32_t uv_w = (w + 1u) / 2u;
                            const uint32_t uv_h = (h + 1u) / 2u;
                            if (color_fmt == kColorFormatYuv420Planar) {
                                slot->format = DONG_VIDEO_FORMAT_I420;
                                slot->plane_count = 3u;
                                slot->plane_w[0] = w; slot->plane_h[0] = h; slot->plane_stride[0] = w;
                                slot->plane_buf[0].resize(static_cast<size_t>(w) * h);
                                for (uint32_t r = 0; r < h; ++r) {
                                    std::memcpy(slot->plane_buf[0].data() + static_cast<size_t>(r) * w,
                                                base + static_cast<size_t>(r) * st, w);
                                }
                                const uint32_t c_st = (st + 1u) / 2u;
                                const uint8_t* u_src = base + static_cast<size_t>(st) * sh;
                                const uint8_t* v_src = u_src + static_cast<size_t>(c_st) * ((sh + 1u) / 2u);
                                slot->plane_w[1] = uv_w; slot->plane_h[1] = uv_h; slot->plane_stride[1] = uv_w;
                                slot->plane_w[2] = uv_w; slot->plane_h[2] = uv_h; slot->plane_stride[2] = uv_w;
                                slot->plane_buf[1].resize(static_cast<size_t>(uv_w) * uv_h);
                                slot->plane_buf[2].resize(static_cast<size_t>(uv_w) * uv_h);
                                for (uint32_t r = 0; r < uv_h; ++r) {
                                    std::memcpy(slot->plane_buf[1].data() + static_cast<size_t>(r) * uv_w,
                                                u_src + static_cast<size_t>(r) * c_st, uv_w);
                                    std::memcpy(slot->plane_buf[2].data() + static_cast<size_t>(r) * uv_w,
                                                v_src + static_cast<size_t>(r) * c_st, uv_w);
                                }
                            } else {
                                slot->format = DONG_VIDEO_FORMAT_NV12;
                                slot->plane_count = 2u;
                                slot->plane_w[0] = w; slot->plane_h[0] = h; slot->plane_stride[0] = w;
                                slot->plane_buf[0].resize(static_cast<size_t>(w) * h);
                                for (uint32_t r = 0; r < h; ++r) {
                                    std::memcpy(slot->plane_buf[0].data() + static_cast<size_t>(r) * w,
                                                base + static_cast<size_t>(r) * st, w);
                                }
                                const uint32_t uv_row = uv_w * 2u;
                                const uint8_t* uv_src = base + static_cast<size_t>(st) * sh;
                                slot->plane_w[1] = uv_w; slot->plane_h[1] = uv_h; slot->plane_stride[1] = uv_row;
                                slot->plane_buf[1].resize(static_cast<size_t>(uv_row) * uv_h);
                                for (uint32_t r = 0; r < uv_h; ++r) {
                                    std::memcpy(slot->plane_buf[1].data() + static_cast<size_t>(r) * uv_row,
                                                uv_src + static_cast<size_t>(r) * st, uv_row);
                                }
                            }
                            {
                                std::lock_guard<std::mutex> lock(mutex);
                                if (has_pending_seek) {
                                    free_slots.push_back(std::move(slot));
                                } else {
                                    slot->epoch = cur_epoch;
                                    stats.decoded_frames++;
                                    stats.last_pts_us = slot->pts_us;
                                    queue.push_back(std::move(slot));
                                }
                            }
                        }
                        (void)rt.c_rel_out(vcodec, static_cast<size_t>(out_idx), false);
                    }
                } else if (out_idx != kInfoTryAgainLater && out_idx != kInfoOutputBuffersChanged) {
                    std::lock_guard<std::mutex> lock(mutex);
                    video_eof = true;
                }
            }

            // Drain audio output.
            if (acodec && !audio_eof) {
                AMediaCodecBufferInfo bi{};
                const ssize_t out_idx = rt.c_deq_out(acodec, &bi, 0);
                if (out_idx == kInfoOutputFormatChanged) {
                    if (AMediaFormat* fmt = rt.c_out_fmt(acodec)) {
                        (void)rt.f_get_i32(fmt, "sample-rate", &audio_sr);
                        (void)rt.f_get_i32(fmt, "channel-count", &audio_ch);
                        (void)rt.f_get_i32(fmt, "pcm-encoding", &pcm_enc);
                        (void)rt.f_del(fmt);
                        if (audio_sr > 0 && audio_ch > 0) {
                            std::lock_guard<std::mutex> lock(mutex);
                            audio_info.audio_sample_rate = static_cast<uint32_t>(audio_sr);
                            audio_info.audio_channels = static_cast<uint32_t>(audio_ch);
                            audio_ring.init(static_cast<uint32_t>(audio_sr), static_cast<uint32_t>(audio_ch));
                        }
                    }
                } else if (out_idx >= 0) {
                    if (bi.flags & kBufferFlagEndOfStream) {
                        std::lock_guard<std::mutex> lock(mutex);
                        audio_eof = true;
                    } else {
                        size_t out_sz = 0;
                        const uint8_t* out_buf = rt.c_get_out(acodec, static_cast<size_t>(out_idx), &out_sz);
                        if (out_buf && bi.size > 0 && audio_ch > 0) {
                            const uint8_t* base = out_buf + bi.offset;
                            const uint64_t pts_us = (bi.presentationTimeUs > 0) ? static_cast<uint64_t>(bi.presentationTimeUs) : 0ULL;
                            std::lock_guard<std::mutex> lock(mutex);
                            if (!has_pending_seek) {
                                if (pcm_enc == kPcmEncodingFloat) {
                                    const uint32_t frames = static_cast<uint32_t>(bi.size / (sizeof(float) * static_cast<size_t>(audio_ch)));
                                    audio_ring.push(reinterpret_cast<const float*>(base), frames, pts_us);
                                } else {
                                    const uint32_t frames = static_cast<uint32_t>(bi.size / (sizeof(int16_t) * static_cast<size_t>(audio_ch)));
                                    const size_t samples = static_cast<size_t>(frames) * static_cast<size_t>(audio_ch);
                                    audio_scratch.resize(samples);
                                    const auto* s16 = reinterpret_cast<const int16_t*>(base);
                                    for (size_t i = 0; i < samples; ++i) {
                                        audio_scratch[i] = static_cast<float>(s16[i]) * (1.0f / 32768.0f);
                                    }
                                    audio_ring.push(audio_scratch.data(), frames, pts_us);
                                }
                            }
                        }
                    }
                    (void)rt.c_rel_out(acodec, static_cast<size_t>(out_idx), false);
                }
            }
        }

        cleanup();
    }
};

DongVideoResult startAndroidDecoder(std::unique_ptr<AndroidDecoder> dec, DongVideoDecoder** out_decoder) {
    dec->worker = std::thread(&AndroidDecoder::workerMain, dec.get());
    std::unique_lock<std::mutex> lock(dec->mutex);
    dec->cv_init.wait(lock, [&]() { return dec->init_done; });
    if (!dec->init_ok) {
        dec->stop = true;
        lock.unlock();
        dec->cv_worker.notify_all();
        if (dec->worker.joinable()) dec->worker.join();
        return DONG_VIDEO_ERR_IO;
    }
    *out_decoder = reinterpret_cast<DongVideoDecoder*>(dec.release());
    return DONG_VIDEO_OK;
}

DongVideoResult androidOpen(void* /*ctx*/, const char* uri, DongVideoDecoder** out_decoder) {
    if (!uri || !uri[0] || !out_decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    *out_decoder = nullptr;
    if (!ndkMedia().available) return DONG_VIDEO_ERR_UNSUPPORTED;
    auto dec = std::make_unique<AndroidDecoder>();
    dec->uri = uri;
    return startAndroidDecoder(std::move(dec), out_decoder);
}

DongVideoResult androidOpenMemory(void* /*ctx*/,
                                  const void* data,
                                  size_t size,
                                  const char* /*mime_hint*/,
                                  DongVideoDecoder** out_decoder) {
    if (!data || size == 0u || !out_decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    *out_decoder = nullptr;
    if (!ndkMedia().available || !ndkMedia().ex_set_ds_fd) return DONG_VIDEO_ERR_UNSUPPORTED;
    auto dec = std::make_unique<AndroidDecoder>();
    const auto* b = static_cast<const uint8_t*>(data);
    dec->mem_bytes.assign(b, b + size);
    return startAndroidDecoder(std::move(dec), out_decoder);
}

void androidClose(DongVideoDecoder* decoder) {
    if (!decoder) return;
    auto* dec = reinterpret_cast<AndroidDecoder*>(decoder);
    {
        std::lock_guard<std::mutex> lock(dec->mutex);
        dec->stop = true;
    }
    dec->cv_worker.notify_all();
    if (dec->worker.joinable()) dec->worker.join();
    delete dec;
}

DongVideoResult androidGetInfo(const DongVideoDecoder* decoder, DongVideoStreamInfo* out_info) {
    if (!decoder || !out_info) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<AndroidDecoder*>(reinterpret_cast<const AndroidDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_info = dec->info;
    return DONG_VIDEO_OK;
}

DongVideoResult androidAcquireFrame(DongVideoDecoder* decoder,
                                    uint64_t target_pts_us,
                                    DongVideoFrameDesc* out_frame) {
    if (!decoder || !out_frame) return DONG_VIDEO_ERR_INVALID_ARG;
    std::memset(out_frame, 0, sizeof(*out_frame));
    auto* dec = reinterpret_cast<AndroidDecoder*>(decoder);
    std::unique_lock<std::mutex> lock(dec->mutex);
    if (dec->has_pending_seek) return DONG_VIDEO_WOULD_BLOCK;
    if (dec->queue.empty()) {
        if (dec->video_eof && !dec->looping) return DONG_VIDEO_EOF;
        lock.unlock();
        dec->cv_worker.notify_one();
        return DONG_VIDEO_WOULD_BLOCK;
    }
    std::unique_ptr<AndroidFrameSlot> chosen;
    while (!dec->queue.empty()) {
        if (chosen && dec->queue.front()->epoch == dec->consumer_epoch &&
            dec->queue.front()->pts_us > target_pts_us) {
            break;
        }
        if (chosen) {
            dec->stats.dropped_frames++;
            dec->free_slots.push_back(std::move(chosen));
        }
        chosen = std::move(dec->queue.front());
        dec->queue.pop_front();
        dec->consumer_epoch = chosen->epoch;
    }
    if (!chosen) return DONG_VIDEO_WOULD_BLOCK;
    dec->last_delivered_pts_us = chosen->pts_us;

    out_frame->width = chosen->width;
    out_frame->height = chosen->height;
    out_frame->format = chosen->format;
    out_frame->color_space = chosen->color_space;
    out_frame->color_range = chosen->color_range;
    out_frame->plane_count = chosen->plane_count;
    out_frame->pts_us = chosen->pts_us;
    out_frame->duration_us = chosen->duration_us;
    for (uint32_t i = 0; i < chosen->plane_count && i < DONG_VIDEO_MAX_PLANES; ++i) {
        out_frame->planes[i].data = chosen->plane_buf[i].data();
        out_frame->planes[i].size = chosen->plane_buf[i].size();
        out_frame->planes[i].stride = chosen->plane_stride[i];
        out_frame->planes[i].width = chosen->plane_w[i];
        out_frame->planes[i].height = chosen->plane_h[i];
    }
    out_frame->frame_token = chosen.get();
    dec->checked_out.push_back(std::move(chosen));
    lock.unlock();
    dec->cv_worker.notify_one();
    return DONG_VIDEO_OK;
}

void androidReleaseFrame(DongVideoDecoder* decoder, const DongVideoFrameDesc* frame) {
    if (!decoder || !frame || !frame->frame_token) return;
    auto* dec = reinterpret_cast<AndroidDecoder*>(decoder);
    std::lock_guard<std::mutex> lock(dec->mutex);
    for (size_t i = 0; i < dec->checked_out.size(); ++i) {
        if (dec->checked_out[i].get() == frame->frame_token) {
            dec->free_slots.push_back(std::move(dec->checked_out[i]));
            dec->checked_out.erase(dec->checked_out.begin() + static_cast<ptrdiff_t>(i));
            return;
        }
    }
}

DongVideoResult androidSeek(DongVideoDecoder* decoder, uint64_t pts_us) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = reinterpret_cast<AndroidDecoder*>(decoder);
    {
        std::lock_guard<std::mutex> lock(dec->mutex);
        while (!dec->queue.empty()) {
            dec->free_slots.push_back(std::move(dec->queue.front()));
            dec->queue.pop_front();
        }
        if (dec->audio_info.has_audio) dec->audio_ring.clear(pts_us);
        dec->has_pending_seek = true;
        dec->pending_seek_us = pts_us;
        dec->video_eof = false;
        dec->audio_eof = false;
        dec->last_delivered_pts_us = pts_us;
    }
    dec->cv_worker.notify_one();
    return DONG_VIDEO_OK;
}

DongVideoResult androidSetLooping(DongVideoDecoder* decoder, uint32_t loop) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = reinterpret_cast<AndroidDecoder*>(decoder);
    {
        std::lock_guard<std::mutex> lock(dec->mutex);
        dec->looping = (loop != 0u);
    }
    dec->cv_worker.notify_one();
    return DONG_VIDEO_OK;
}

void androidSetPaused(DongVideoDecoder* decoder, uint32_t paused) {
    if (!decoder) return;
    auto* dec = reinterpret_cast<AndroidDecoder*>(decoder);
    std::lock_guard<std::mutex> lock(dec->mutex);
    dec->paused = (paused != 0u);
}

DongVideoResult androidGetStats(const DongVideoDecoder* decoder, DongVideoStats* out_stats) {
    if (!decoder || !out_stats) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<AndroidDecoder*>(reinterpret_cast<const AndroidDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_stats = dec->stats;
    return DONG_VIDEO_OK;
}

DongVideoResult androidGetAudioInfo(const DongVideoDecoder* decoder, DongVideoAudioInfo* out_audio) {
    if (!decoder || !out_audio) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<AndroidDecoder*>(reinterpret_cast<const AndroidDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_audio = dec->audio_info;
    return DONG_VIDEO_OK;
}

DongVideoResult androidAcquireAudioFrames(DongVideoDecoder* decoder,
                                          float* out_interleaved_pcm,
                                          uint32_t max_frames,
                                          uint32_t* out_frames_read,
                                          uint64_t* out_pts_us) {
    if (!decoder || (max_frames > 0u && !out_interleaved_pcm)) return DONG_VIDEO_ERR_INVALID_ARG;
    if (out_frames_read) *out_frames_read = 0u;
    if (out_pts_us) *out_pts_us = 0ULL;
    auto* dec = reinterpret_cast<AndroidDecoder*>(decoder);
    std::unique_lock<std::mutex> lock(dec->mutex);
    if (!dec->audio_info.has_audio) return DONG_VIDEO_EOF;
    if (dec->audio_ring.queued() == 0u) {
        if (dec->audio_eof && !dec->looping) return DONG_VIDEO_EOF;
        lock.unlock();
        dec->cv_worker.notify_one();
        return DONG_VIDEO_WOULD_BLOCK;
    }
    const uint32_t n = dec->audio_ring.pop(out_interleaved_pcm, max_frames, out_pts_us);
    if (out_frames_read) *out_frames_read = n;
    lock.unlock();
    dec->cv_worker.notify_one();
    return (n > 0u) ? DONG_VIDEO_OK : DONG_VIDEO_WOULD_BLOCK;
}

const DongVideoDecoderVTable kAndroidVTable = {
    DONG_VIDEO_PROVIDER_API_VERSION,
    static_cast<uint32_t>(sizeof(DongVideoDecoderVTable)),
    (1u << DONG_VIDEO_FORMAT_NV12) | (1u << DONG_VIDEO_FORMAT_I420),
    DONG_VIDEO_CAP_HARDWARE | DONG_VIDEO_CAP_YUV_PLANES |
        DONG_VIDEO_CAP_SEEK | DONG_VIDEO_CAP_LOOP | DONG_VIDEO_CAP_AUDIO,
    "mediacodec",
    &androidOpen,
    &androidOpenMemory,
    &androidClose,
    &androidGetInfo,
    &androidAcquireFrame,
    &androidReleaseFrame,
    &androidSeek,
    &androidSetLooping,
    &androidSetPaused,
    &androidGetStats,
    {nullptr, nullptr, nullptr, nullptr},
    &androidGetAudioInfo,
    &androidAcquireAudioFrames,
    {nullptr, nullptr},
};

} // namespace

DongVideoProvider defaultPlatformVideoProvider() noexcept {
    if (!ndkMedia().available) {
        return DongVideoProvider{nullptr, nullptr};
    }
    return DongVideoProvider{&kAndroidVTable, nullptr};
}

} // namespace dong::media

#endif
