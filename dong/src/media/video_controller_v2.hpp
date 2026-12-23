#pragma once

#include "../../include/dong_audio_sink_v2.h"
#include "../../include/dong_dom_abi.h"
#include "../../include/dong_tsfg_abi.h"
#include "../../include/dong_video_provider.h"
#include "../dom/dom_arena.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dong::media {

struct VideoPlaneCopy {
    std::vector<uint8_t> data;
    uint32_t stride = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

// CPU snapshot of the most recently acquired decoded video frame for one <video> element.
struct VideoFrameSnapshot {
    uint32_t width = 0;
    uint32_t height = 0;
    DongVideoPlaneFormat format = DONG_VIDEO_FORMAT_UNKNOWN;
    DongVideoColorSpace color_space = DONG_VIDEO_COLOR_SPACE_BT709;
    DongVideoColorRange color_range = DONG_VIDEO_COLOR_RANGE_LIMITED;
    uint32_t flags = 0;
    uint32_t plane_count = 0;
    uint64_t pts_us = 0;
    uint64_t external_texture = 0;
    uint64_t serial = 0; // Incremented on every new frame upload
    VideoPlaneCopy planes[DONG_VIDEO_MAX_PLANES];
};

struct VideoPlaybackInfo {
    uint32_t video_width = 0;
    uint32_t video_height = 0;
    double current_time = 0.0;
    double duration = 0.0;
    bool paused = true;
    bool ended = false;
    bool has_frame = false;
    bool has_controls = false;
    bool muted = false;
    bool loop = false;
    // Additive v2 audio fields.
    float volume = 1.0f;
    bool has_audio = false;
    uint32_t audio_sample_rate = 0;
    uint32_t audio_channels = 0;
    uint64_t audio_master_clock_us = 0;
};

using MediaEventEmitFn = void (*)(void* user_data,
                                  DongNodeHandle target,
                                  DongUiEventKind kind,
                                  double current_time,
                                  double duration);

// Per-View <video> lifecycle, audio-master clock synchronization, VFS open_memory
// loading, frame acquisition, and event dispatch.
class VideoControllerV2 {
public:
    VideoControllerV2() = default;
    ~VideoControllerV2();

    VideoControllerV2(const VideoControllerV2&) = delete;
    VideoControllerV2& operator=(const VideoControllerV2&) = delete;

    // Set a custom provider (nullptr restores defaultPlatformVideoProvider()).
    void setProvider(const DongVideoProvider* provider);
    DongVideoProvider activeProvider() const noexcept;

    // Optional host engine mixer callback applied to all current and future audio sinks.
    void setAudioHostCallback(DongAudioHostMixCallbackV2 callback, void* user_data);

    // Close all open streams (called on HTML reload or view destruction).
    void reset();

    // Reconcile open <video> streams against the current DOM tree.
    void syncDom(dom::DOMArena& arena,
                 DongNodeHandle root,
                 std::string_view resource_root,
                 MediaEventEmitFn emit_fn,
                 void* emit_user);

    // Advance playback clocks and pull decoded video/audio frames. Returns true if any frame changed.
    bool tick(double dt_seconds,
              dom::DOMArena& arena,
              MediaEventEmitFn emit_fn,
              void* emit_user);

    // Programmatic playback controls.
    bool play(DongNodeHandle video_node,
              dom::DOMArena& arena,
              MediaEventEmitFn emit_fn,
              void* emit_user);
    bool pause(DongNodeHandle video_node,
               dom::DOMArena& arena,
               MediaEventEmitFn emit_fn,
               void* emit_user);
    bool togglePlayPause(DongNodeHandle video_node,
                         dom::DOMArena& arena,
                         MediaEventEmitFn emit_fn,
                         void* emit_user);
    bool seek(DongNodeHandle video_node,
              double seconds,
              dom::DOMArena& arena,
              MediaEventEmitFn emit_fn,
              void* emit_user);
    bool setVolume(DongNodeHandle video_node, float volume);
    bool setMuted(DongNodeHandle video_node, bool muted);

    // Read-only queries for PainterV2, DongRenderContextV2, and C ABI.
    bool hasActiveStreams() const noexcept { return !streams_.empty(); }
    bool hasPlayingStreams() const noexcept;
    void activeStreamSlots(std::vector<uint32_t>& out_slots) const;
    const VideoFrameSnapshot* latestFrame(uint32_t node_slot) const noexcept;
    bool getPlaybackInfo(uint32_t node_slot, VideoPlaybackInfo& out_info) const noexcept;
    DongAudioSinkV2* audioSink(uint32_t node_slot) noexcept;
    const DongAudioSinkV2* audioSink(uint32_t node_slot) const noexcept;

private:
    struct StreamState {
        DongNodeHandle node = DONG_NODE_HANDLE_INVALID;
        std::string resolved_url;
        std::string last_volume_attr;
        DongVideoProvider provider{};
        DongVideoDecoder* decoder = nullptr;
        DongVideoStreamInfo info{};
        DongVideoAudioInfo audio_info{};
        DongAudioSinkV2* audio_sink = nullptr;
        std::vector<float> audio_pull_buf;
        VideoFrameSnapshot frame{};

        double current_time = 0.0;
        double duration = 0.0;
        double last_timeupdate_emit = -1.0;
        uint64_t last_audio_clock_us = 0;
        uint64_t pending_audio_skip_until_us = 0;
        float volume = 1.0f;

        bool autoplay = false;
        bool loop = false;
        bool muted = false;
        bool dom_muted_seen = false;
        bool last_dom_muted = false;
        bool muted_set_by_api = false;
        bool controls = false;
        bool preload = true;
        bool playing = false;
        bool ended = false;
        bool meta_ready = false;
        bool loaded_data_sent = false;
        bool error_sent = false;
        bool open_attempted = false;
        bool using_audio_clock = false;
        bool audio_eof = false;
    };

    void closeStream(StreamState& st);
    bool openStream(StreamState& st,
                    dom::DOMArena& arena,
                    MediaEventEmitFn emit_fn,
                    void* emit_user);
    void initAudioSink(StreamState& st);
    void pumpAudio(StreamState& st);
    void applyMuteTransition(StreamState& st, bool new_muted);
    bool pullFrame(StreamState& st,
                   uint64_t target_pts_us,
                   dom::DOMArena& arena,
                   MediaEventEmitFn emit_fn,
                   void* emit_user);
    void syncStateAttrs(StreamState& st, dom::DOMArena& arena);

    DongVideoProvider custom_provider_{};
    bool has_custom_provider_ = false;
    DongAudioHostMixCallbackV2 host_audio_cb_ = nullptr;
    void* host_audio_user_ = nullptr;
    std::unordered_map<uint32_t, StreamState> streams_;
};

} // namespace dong::media
