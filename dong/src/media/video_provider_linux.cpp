#include "video_provider_platform.hpp"

#if defined(__linux__) && !defined(__ANDROID__) && !defined(__wasm__)

#include <dlfcn.h>
#include <cstdlib>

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

// Zero-link-dep GStreamer 1.0 C ABI (loaded via dlopen).
struct GstElement;
struct GstBin;
struct GstCaps;
struct GstStructure;
struct GstSample;
struct GstBuffer;
struct GstAppSink;

struct GstMapInfo {
    void* memory;
    int flags;
    uint8_t* data;
    size_t size;
    size_t maxsize;
    void* user_data[4];
    void* _gst_reserved[4];
};

static constexpr int kGstStateNull = 1;
static constexpr int kGstStatePlaying = 4;
static constexpr int kGstMapRead = 1;
static constexpr int kGstFormatTime = 3;
static constexpr int kGstSeekFlagFlush = 1;
static constexpr int kGstSeekFlagKeyUnit = 4;

using PFN_gst_init_check = int (*)(int*, char***, void**);
using PFN_gst_parse_launch = GstElement* (*)(const char*, void**);
using PFN_gst_bin_get_by_name = GstElement* (*)(GstBin*, const char*);
using PFN_gst_element_set_state = int (*)(GstElement*, int);
using PFN_gst_element_query_duration = int (*)(GstElement*, int, int64_t*);
using PFN_gst_element_seek_simple = int (*)(GstElement*, int, int, int64_t);
using PFN_gst_object_unref = void (*)(void*);
using PFN_gst_sample_get_buffer = GstBuffer* (*)(GstSample*);
using PFN_gst_sample_get_caps = GstCaps* (*)(GstSample*);
using PFN_gst_caps_get_structure = GstStructure* (*)(const GstCaps*, unsigned int);
using PFN_gst_structure_get_int = int (*)(const GstStructure*, const char*, int*);
using PFN_gst_structure_get_fraction = int (*)(const GstStructure*, const char*, int*, int*);
using PFN_gst_buffer_map = int (*)(GstBuffer*, GstMapInfo*, int);
using PFN_gst_buffer_unmap = void (*)(GstBuffer*, GstMapInfo*);
using PFN_gst_buffer_get_pts = uint64_t (*)(GstBuffer*);
using PFN_gst_buffer_get_duration = uint64_t (*)(GstBuffer*);
using PFN_gst_mini_object_unref = void (*)(void*);
using PFN_gst_app_sink_try_pull_sample = GstSample* (*)(GstAppSink*, uint64_t);
using PFN_gst_app_sink_is_eos = int (*)(GstAppSink*);

struct GstRuntime {
    void* lib_gst = nullptr;
    void* lib_app = nullptr;

    PFN_gst_init_check fn_init = nullptr;
    PFN_gst_parse_launch fn_parse = nullptr;
    PFN_gst_bin_get_by_name fn_get_by_name = nullptr;
    PFN_gst_element_set_state fn_set_state = nullptr;
    PFN_gst_element_query_duration fn_query_dur = nullptr;
    PFN_gst_element_seek_simple fn_seek_simple = nullptr;
    PFN_gst_object_unref fn_obj_unref = nullptr;
    PFN_gst_sample_get_buffer fn_sample_buf = nullptr;
    PFN_gst_sample_get_caps fn_sample_caps = nullptr;
    PFN_gst_caps_get_structure fn_caps_struct = nullptr;
    PFN_gst_structure_get_int fn_struct_int = nullptr;
    PFN_gst_structure_get_fraction fn_struct_frac = nullptr;
    PFN_gst_buffer_map fn_buf_map = nullptr;
    PFN_gst_buffer_unmap fn_buf_unmap = nullptr;
    PFN_gst_buffer_get_pts fn_buf_pts = nullptr;
    PFN_gst_buffer_get_duration fn_buf_dur = nullptr;
    PFN_gst_mini_object_unref fn_mini_unref = nullptr;
    PFN_gst_app_sink_try_pull_sample fn_pull_sample = nullptr;
    PFN_gst_app_sink_is_eos fn_is_eos = nullptr;

    bool available = false;

    GstRuntime() {
        lib_gst = dlopen("libgstreamer-1.0.so.0", RTLD_LAZY);
        lib_app = dlopen("libgstapp-1.0.so.0", RTLD_LAZY);
        if (!lib_gst || !lib_app) return;

        fn_init = reinterpret_cast<PFN_gst_init_check>(dlsym(lib_gst, "gst_init_check"));
        fn_parse = reinterpret_cast<PFN_gst_parse_launch>(dlsym(lib_gst, "gst_parse_launch"));
        fn_get_by_name = reinterpret_cast<PFN_gst_bin_get_by_name>(dlsym(lib_gst, "gst_bin_get_by_name"));
        fn_set_state = reinterpret_cast<PFN_gst_element_set_state>(dlsym(lib_gst, "gst_element_set_state"));
        fn_query_dur = reinterpret_cast<PFN_gst_element_query_duration>(dlsym(lib_gst, "gst_element_query_duration"));
        fn_seek_simple = reinterpret_cast<PFN_gst_element_seek_simple>(dlsym(lib_gst, "gst_element_seek_simple"));
        fn_obj_unref = reinterpret_cast<PFN_gst_object_unref>(dlsym(lib_gst, "gst_object_unref"));
        fn_sample_buf = reinterpret_cast<PFN_gst_sample_get_buffer>(dlsym(lib_gst, "gst_sample_get_buffer"));
        fn_sample_caps = reinterpret_cast<PFN_gst_sample_get_caps>(dlsym(lib_gst, "gst_sample_get_caps"));
        fn_caps_struct = reinterpret_cast<PFN_gst_caps_get_structure>(dlsym(lib_gst, "gst_caps_get_structure"));
        fn_struct_int = reinterpret_cast<PFN_gst_structure_get_int>(dlsym(lib_gst, "gst_structure_get_int"));
        fn_struct_frac = reinterpret_cast<PFN_gst_structure_get_fraction>(dlsym(lib_gst, "gst_structure_get_fraction"));
        fn_buf_map = reinterpret_cast<PFN_gst_buffer_map>(dlsym(lib_gst, "gst_buffer_map"));
        fn_buf_unmap = reinterpret_cast<PFN_gst_buffer_unmap>(dlsym(lib_gst, "gst_buffer_unmap"));
        fn_buf_pts = reinterpret_cast<PFN_gst_buffer_get_pts>(dlsym(lib_gst, "gst_buffer_get_pts"));
        fn_buf_dur = reinterpret_cast<PFN_gst_buffer_get_duration>(dlsym(lib_gst, "gst_buffer_get_duration"));
        fn_mini_unref = reinterpret_cast<PFN_gst_mini_object_unref>(dlsym(lib_gst, "gst_mini_object_unref"));
        fn_pull_sample = reinterpret_cast<PFN_gst_app_sink_try_pull_sample>(dlsym(lib_app, "gst_app_sink_try_pull_sample"));
        fn_is_eos = reinterpret_cast<PFN_gst_app_sink_is_eos>(dlsym(lib_app, "gst_app_sink_is_eos"));

        if (!fn_init || !fn_parse || !fn_get_by_name || !fn_set_state || !fn_query_dur ||
            !fn_seek_simple || !fn_obj_unref || !fn_sample_buf || !fn_sample_caps ||
            !fn_caps_struct || !fn_struct_int || !fn_struct_frac || !fn_buf_map ||
            !fn_buf_unmap || !fn_buf_pts || !fn_buf_dur || !fn_mini_unref ||
            !fn_pull_sample || !fn_is_eos) {
            return;
        }
        available = (fn_init(nullptr, nullptr, nullptr) != 0);
    }
};

GstRuntime& gstRuntime() {
    static GstRuntime rt;
    return rt;
}

std::string escapePipelinePath(const std::string& p) {
    std::string out;
    out.reserve(p.size() + 8);
    for (char c : p) {
        if (c == '\\' || c == '"') out.push_back('\\');
        out.push_back(c);
    }
    return out;
}

struct LinuxFrameSlot {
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

struct LinuxAudioRing {
    std::vector<float> buf;
    uint32_t channels = 2;
    uint32_t sample_rate = 48000;
    uint32_t capacity = 96000;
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

struct LinuxDecoder {
    std::string uri;
    std::string temp_file;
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
    std::deque<std::unique_ptr<LinuxFrameSlot>> queue;
    std::vector<std::unique_ptr<LinuxFrameSlot>> free_slots;
    std::vector<std::unique_ptr<LinuxFrameSlot>> checked_out;
    LinuxAudioRing audio_ring;

    uint64_t worker_epoch = 0;
    uint64_t consumer_epoch = 0;
    std::thread worker;

    ~LinuxDecoder() {
        if (!temp_file.empty()) {
            std::remove(temp_file.c_str());
        }
    }

    std::unique_ptr<LinuxFrameSlot> borrowSlotLocked() {
        if (!free_slots.empty()) {
            auto s = std::move(free_slots.back());
            free_slots.pop_back();
            return s;
        }
        return std::make_unique<LinuxFrameSlot>();
    }

    void workerMain() {
        auto& rt = gstRuntime();
        const std::string escaped = escapePipelinePath(uri);
        const bool is_uri = (uri.find("://") != std::string::npos);
        const std::string src_desc = is_uri
                                         ? ("uridecodebin uri=\"" + escaped + "\" name=dec ")
                                         : ("filesrc location=\"" + escaped + "\" ! decodebin name=dec ");
        const std::string pipe_desc =
            src_desc +
            "dec. ! queue ! videoconvert ! video/x-raw,format=NV12 ! appsink name=vsink max-buffers=4 drop=false sync=false "
            "dec. ! queue ! audioconvert ! audioresample ! audio/x-raw,format=F32LE,layout=interleaved,channels=2,rate=48000 ! appsink name=asink max-buffers=8 sync=false async=false";

        GstElement* pipeline = rt.fn_parse(pipe_desc.c_str(), nullptr);
        if (!pipeline) {
            std::lock_guard<std::mutex> lock(mutex);
            init_ok = false;
            init_done = true;
            cv_init.notify_all();
            return;
        }
        GstElement* vsink = rt.fn_get_by_name(reinterpret_cast<GstBin*>(pipeline), "vsink");
        GstElement* asink = rt.fn_get_by_name(reinterpret_cast<GstBin*>(pipeline), "asink");
        if (!vsink) {
            if (asink) rt.fn_obj_unref(asink);
            rt.fn_obj_unref(pipeline);
            std::lock_guard<std::mutex> lock(mutex);
            init_ok = false;
            init_done = true;
            cv_init.notify_all();
            return;
        }

        (void)rt.fn_set_state(pipeline, kGstStatePlaying);

        // Pull initial video sample to discover real dimensions & format.
        GstSample* first_sample = rt.fn_pull_sample(reinterpret_cast<GstAppSink*>(vsink), 3000000000ULL);
        int width = 0, height = 0, fps_num = 30, fps_den = 1;
        if (first_sample) {
            if (GstCaps* caps = rt.fn_sample_caps(first_sample)) {
                if (GstStructure* st = rt.fn_caps_struct(caps, 0u)) {
                    (void)rt.fn_struct_int(st, "width", &width);
                    (void)rt.fn_struct_int(st, "height", &height);
                    (void)rt.fn_struct_frac(st, "framerate", &fps_num, &fps_den);
                }
            }
        }
        if (!first_sample || width <= 0 || height <= 0) {
            if (first_sample) rt.fn_mini_unref(first_sample);
            (void)rt.fn_set_state(pipeline, kGstStateNull);
            rt.fn_obj_unref(vsink);
            if (asink) rt.fn_obj_unref(asink);
            rt.fn_obj_unref(pipeline);
            std::lock_guard<std::mutex> lock(mutex);
            init_ok = false;
            init_done = true;
            cv_init.notify_all();
            return;
        }

        int64_t dur_ns = 0;
        (void)rt.fn_query_dur(pipeline, kGstFormatTime, &dur_ns);
        const bool has_audio = (asink != nullptr);

        {
            std::lock_guard<std::mutex> lock(mutex);
            info.width = static_cast<uint32_t>(width);
            info.height = static_cast<uint32_t>(height);
            info.fps_num = static_cast<uint32_t>(std::max(1, fps_num));
            info.fps_den = static_cast<uint32_t>(std::max(1, fps_den));
            info.duration_us = (dur_ns > 0) ? static_cast<uint64_t>(dur_ns / 1000) : 0ULL;
            info.format = DONG_VIDEO_FORMAT_NV12;
            info.color_space = (height >= 720) ? DONG_VIDEO_COLOR_SPACE_BT709 : DONG_VIDEO_COLOR_SPACE_BT601;
            info.color_range = DONG_VIDEO_COLOR_RANGE_LIMITED;
            info.flags = has_audio ? DONG_VIDEO_STREAM_FLAG_HAS_AUDIO : DONG_VIDEO_STREAM_FLAG_NONE;
            audio_info.has_audio = has_audio ? 1u : 0u;
            audio_info.audio_sample_rate = 48000u;
            audio_info.audio_channels = 2u;
            if (has_audio) audio_ring.init(48000u, 2u);
            init_ok = true;
            init_done = true;
        }
        cv_init.notify_all();

        uint64_t cur_epoch = 0;
        auto pushVideoSample = [&](GstSample* sample) {
            GstBuffer* buf = rt.fn_sample_buf(sample);
            if (!buf) return;
            GstMapInfo map{};
            if (rt.fn_buf_map(buf, &map, kGstMapRead) && map.data) {
                const uint32_t w = static_cast<uint32_t>(width);
                const uint32_t h = static_cast<uint32_t>(height);
                const uint32_t uv_w = (w + 1u) / 2u;
                const uint32_t uv_h = (h + 1u) / 2u;
                const size_t y_bytes = static_cast<size_t>(w) * h;
                const size_t uv_bytes = static_cast<size_t>(uv_w) * 2u * uv_h;
                if (map.size >= y_bytes + uv_bytes) {
                    std::unique_ptr<LinuxFrameSlot> slot;
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        slot = borrowSlotLocked();
                    }
                    const uint64_t pts_ns = rt.fn_buf_pts(buf);
                    const uint64_t dur_b_ns = rt.fn_buf_dur(buf);
                    slot->width = w;
                    slot->height = h;
                    slot->format = DONG_VIDEO_FORMAT_NV12;
                    slot->color_space = (h >= 720u) ? DONG_VIDEO_COLOR_SPACE_BT709 : DONG_VIDEO_COLOR_SPACE_BT601;
                    slot->color_range = DONG_VIDEO_COLOR_RANGE_LIMITED;
                    slot->pts_us = (pts_ns != UINT64_MAX) ? (pts_ns / 1000ULL) : 0ULL;
                    slot->duration_us = (dur_b_ns != UINT64_MAX && dur_b_ns > 0ULL) ? (dur_b_ns / 1000ULL) : 33333ULL;
                    slot->plane_count = 2u;
                    slot->plane_w[0] = w; slot->plane_h[0] = h; slot->plane_stride[0] = w;
                    slot->plane_buf[0].assign(map.data, map.data + y_bytes);
                    slot->plane_w[1] = uv_w; slot->plane_h[1] = uv_h; slot->plane_stride[1] = uv_w * 2u;
                    slot->plane_buf[1].assign(map.data + y_bytes, map.data + y_bytes + uv_bytes);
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
                rt.fn_buf_unmap(buf, &map);
            }
        };

        pushVideoSample(first_sample);
        rt.fn_mini_unref(first_sample);

        while (true) {
            bool do_seek = false;
            uint64_t seek_us = 0;
            bool do_loop = false;
            bool need_v = false;
            bool need_a = false;
            {
                std::unique_lock<std::mutex> lock(mutex);
                cv_worker.wait(lock, [&]() {
                    need_v = (!video_eof && queue.size() < kMaxQueuedFrames);
                    need_a = (has_audio && !audio_eof && audio_ring.queued() < 36000u);
                    return stop || has_pending_seek || need_v || need_a;
                });
                if (stop) break;
                if (has_pending_seek) {
                    do_seek = true;
                    seek_us = pending_seek_us;
                    has_pending_seek = false;
                    video_eof = false;
                    audio_eof = false;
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
                (void)rt.fn_seek_simple(pipeline, kGstFormatTime,
                                        kGstSeekFlagFlush | kGstSeekFlagKeyUnit,
                                        static_cast<int64_t>(seek_us * 1000ULL));
                continue;
            }

            if (need_v) {
                GstSample* s = rt.fn_pull_sample(reinterpret_cast<GstAppSink*>(vsink), 10000000ULL);
                if (s) {
                    pushVideoSample(s);
                    rt.fn_mini_unref(s);
                } else if (rt.fn_is_eos(reinterpret_cast<GstAppSink*>(vsink))) {
                    if (do_loop) {
                        (void)rt.fn_seek_simple(pipeline, kGstFormatTime,
                                                kGstSeekFlagFlush | kGstSeekFlagKeyUnit, 0);
                        std::lock_guard<std::mutex> lock(mutex);
                        video_eof = false;
                        audio_eof = false;
                        cur_epoch = ++worker_epoch;
                    } else {
                        std::lock_guard<std::mutex> lock(mutex);
                        video_eof = true;
                    }
                }
            }

            if (need_a && asink) {
                GstSample* s = rt.fn_pull_sample(reinterpret_cast<GstAppSink*>(asink), 5000000ULL);
                if (s) {
                    if (GstBuffer* buf = rt.fn_sample_buf(s)) {
                        GstMapInfo map{};
                        if (rt.fn_buf_map(buf, &map, kGstMapRead) && map.data && map.size > 0u) {
                            const uint64_t pts_ns = rt.fn_buf_pts(buf);
                            const uint64_t pts_us = (pts_ns != UINT64_MAX) ? (pts_ns / 1000ULL) : 0ULL;
                            const uint32_t frames = static_cast<uint32_t>(map.size / (sizeof(float) * 2u));
                            std::lock_guard<std::mutex> lock(mutex);
                            if (!has_pending_seek) {
                                audio_ring.push(reinterpret_cast<const float*>(map.data), frames, pts_us);
                            }
                            rt.fn_buf_unmap(buf, &map);
                        }
                    }
                    rt.fn_mini_unref(s);
                } else if (rt.fn_is_eos(reinterpret_cast<GstAppSink*>(asink))) {
                    std::lock_guard<std::mutex> lock(mutex);
                    audio_eof = true;
                }
            }
        }

        (void)rt.fn_set_state(pipeline, kGstStateNull);
        rt.fn_obj_unref(vsink);
        if (asink) rt.fn_obj_unref(asink);
        rt.fn_obj_unref(pipeline);
    }
};

DongVideoResult startLinuxDecoder(std::unique_ptr<LinuxDecoder> dec, DongVideoDecoder** out_decoder) {
    dec->worker = std::thread(&LinuxDecoder::workerMain, dec.get());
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

DongVideoResult linuxOpen(void* /*ctx*/, const char* uri, DongVideoDecoder** out_decoder) {
    if (!uri || !uri[0] || !out_decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    *out_decoder = nullptr;
    if (!gstRuntime().available) return DONG_VIDEO_ERR_UNSUPPORTED;
    auto dec = std::make_unique<LinuxDecoder>();
    dec->uri = uri;
    return startLinuxDecoder(std::move(dec), out_decoder);
}

DongVideoResult linuxOpenMemory(void* /*ctx*/,
                                const void* data,
                                size_t size,
                                const char* /*mime_hint*/,
                                DongVideoDecoder** out_decoder) {
    if (!data || size == 0u || !out_decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    *out_decoder = nullptr;
    if (!gstRuntime().available) return DONG_VIDEO_ERR_UNSUPPORTED;
    char tmpl[] = "/tmp/dong_vid_XXXXXX";
    const int fd = mkstemp(tmpl);
    if (fd < 0) return DONG_VIDEO_ERR_IO;
    FILE* f = fdopen(fd, "wb");
    if (!f) return DONG_VIDEO_ERR_IO;
    const bool ok = (std::fwrite(data, 1u, size, f) == size);
    std::fclose(f);
    if (!ok) {
        std::remove(tmpl);
        return DONG_VIDEO_ERR_IO;
    }
    auto dec = std::make_unique<LinuxDecoder>();
    dec->temp_file = tmpl;
    dec->uri = tmpl;
    return startLinuxDecoder(std::move(dec), out_decoder);
}

void linuxClose(DongVideoDecoder* decoder) {
    if (!decoder) return;
    auto* dec = reinterpret_cast<LinuxDecoder*>(decoder);
    {
        std::lock_guard<std::mutex> lock(dec->mutex);
        dec->stop = true;
    }
    dec->cv_worker.notify_all();
    if (dec->worker.joinable()) dec->worker.join();
    delete dec;
}

DongVideoResult linuxGetInfo(const DongVideoDecoder* decoder, DongVideoStreamInfo* out_info) {
    if (!decoder || !out_info) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<LinuxDecoder*>(reinterpret_cast<const LinuxDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_info = dec->info;
    return DONG_VIDEO_OK;
}

DongVideoResult linuxAcquireFrame(DongVideoDecoder* decoder,
                                  uint64_t target_pts_us,
                                  DongVideoFrameDesc* out_frame) {
    if (!decoder || !out_frame) return DONG_VIDEO_ERR_INVALID_ARG;
    std::memset(out_frame, 0, sizeof(*out_frame));
    auto* dec = reinterpret_cast<LinuxDecoder*>(decoder);
    std::unique_lock<std::mutex> lock(dec->mutex);
    if (dec->has_pending_seek) return DONG_VIDEO_WOULD_BLOCK;
    if (dec->queue.empty()) {
        if (dec->video_eof && !dec->looping) return DONG_VIDEO_EOF;
        lock.unlock();
        dec->cv_worker.notify_one();
        return DONG_VIDEO_WOULD_BLOCK;
    }
    std::unique_ptr<LinuxFrameSlot> chosen;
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

void linuxReleaseFrame(DongVideoDecoder* decoder, const DongVideoFrameDesc* frame) {
    if (!decoder || !frame || !frame->frame_token) return;
    auto* dec = reinterpret_cast<LinuxDecoder*>(decoder);
    std::lock_guard<std::mutex> lock(dec->mutex);
    for (size_t i = 0; i < dec->checked_out.size(); ++i) {
        if (dec->checked_out[i].get() == frame->frame_token) {
            dec->free_slots.push_back(std::move(dec->checked_out[i]));
            dec->checked_out.erase(dec->checked_out.begin() + static_cast<ptrdiff_t>(i));
            return;
        }
    }
}

DongVideoResult linuxSeek(DongVideoDecoder* decoder, uint64_t pts_us) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = reinterpret_cast<LinuxDecoder*>(decoder);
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
    }
    dec->cv_worker.notify_one();
    return DONG_VIDEO_OK;
}

DongVideoResult linuxSetLooping(DongVideoDecoder* decoder, uint32_t loop) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = reinterpret_cast<LinuxDecoder*>(decoder);
    {
        std::lock_guard<std::mutex> lock(dec->mutex);
        dec->looping = (loop != 0u);
    }
    dec->cv_worker.notify_one();
    return DONG_VIDEO_OK;
}

void linuxSetPaused(DongVideoDecoder* decoder, uint32_t paused) {
    if (!decoder) return;
    auto* dec = reinterpret_cast<LinuxDecoder*>(decoder);
    std::lock_guard<std::mutex> lock(dec->mutex);
    dec->paused = (paused != 0u);
}

DongVideoResult linuxGetStats(const DongVideoDecoder* decoder, DongVideoStats* out_stats) {
    if (!decoder || !out_stats) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<LinuxDecoder*>(reinterpret_cast<const LinuxDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_stats = dec->stats;
    return DONG_VIDEO_OK;
}

DongVideoResult linuxGetAudioInfo(const DongVideoDecoder* decoder, DongVideoAudioInfo* out_audio) {
    if (!decoder || !out_audio) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<LinuxDecoder*>(reinterpret_cast<const LinuxDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_audio = dec->audio_info;
    return DONG_VIDEO_OK;
}

DongVideoResult linuxAcquireAudioFrames(DongVideoDecoder* decoder,
                                        float* out_interleaved_pcm,
                                        uint32_t max_frames,
                                        uint32_t* out_frames_read,
                                        uint64_t* out_pts_us) {
    if (!decoder || (max_frames > 0u && !out_interleaved_pcm)) return DONG_VIDEO_ERR_INVALID_ARG;
    if (out_frames_read) *out_frames_read = 0u;
    if (out_pts_us) *out_pts_us = 0ULL;
    auto* dec = reinterpret_cast<LinuxDecoder*>(decoder);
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

const DongVideoDecoderVTable kLinuxGStreamerVTable = {
    DONG_VIDEO_PROVIDER_API_VERSION,
    static_cast<uint32_t>(sizeof(DongVideoDecoderVTable)),
    (1u << DONG_VIDEO_FORMAT_NV12),
    DONG_VIDEO_CAP_YUV_PLANES | DONG_VIDEO_CAP_SEEK |
        DONG_VIDEO_CAP_LOOP | DONG_VIDEO_CAP_AUDIO,
    "gstreamer",
    &linuxOpen,
    &linuxOpenMemory,
    &linuxClose,
    &linuxGetInfo,
    &linuxAcquireFrame,
    &linuxReleaseFrame,
    &linuxSeek,
    &linuxSetLooping,
    &linuxSetPaused,
    &linuxGetStats,
    {nullptr, nullptr, nullptr, nullptr},
    &linuxGetAudioInfo,
    &linuxAcquireAudioFrames,
    {nullptr, nullptr},
};

} // namespace

DongVideoProvider defaultPlatformVideoProvider() noexcept {
    // Always returns the GStreamer vtable; open/open_memory return
    // DONG_VIDEO_ERR_UNSUPPORTED explicitly when libgstreamer-1.0.so.0 is absent.
    return DongVideoProvider{&kLinuxGStreamerVTable, nullptr};
}

} // namespace dong::media

#endif
