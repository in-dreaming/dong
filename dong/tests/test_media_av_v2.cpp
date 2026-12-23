#include "../include/dong_audio_sink_v2.h"
#include "../include/dong_dom_abi.h"
#include "../include/dong_platform.h"
#include "../include/dong_tsfg_abi.h"
#include "../include/dong_video_provider.h"
#include "../include/dong_view_v2.h"
#include "../src/core/dong_runtime_v2.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool cond, const char* expr, int line, const char* msg = nullptr) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        if (msg) {
            std::fprintf(stderr, "[FAIL] line %d: %s (%s)\n", line, expr, msg);
        } else {
            std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
        }
    }
}

#define CHECK(cond) check((cond), #cond, __LINE__)
#define CHECK_MSG(cond, msg) check((cond), #cond, __LINE__, (msg))

DongStringView sv(const char* s) noexcept {
    return DongStringView{s, s ? std::strlen(s) : 0u};
}

DongStringView sv(const std::string& s) noexcept {
    return DongStringView{s.data(), s.size()};
}

struct EventCollector {
    std::vector<DongUiEvent> events;

    bool has(DongUiEventKind kind) const noexcept {
        for (const auto& e : events) {
            if (e.kind == kind) return true;
        }
        return false;
    }
};

uint8_t collectEventCb(void* user_data, DongView* /*view*/, const DongUiEvent* event) {
    if (user_data && event) {
        static_cast<EventCollector*>(user_data)->events.push_back(*event);
    }
    return DONG_EVT_ACTION_NONE;
}

void listenOn(DongView* view, DongNodeHandle node, DongUiEventKind kind) {
    uint64_t lid = 0;
    (void)dong_event_listen(view, node, kind, DONG_EVT_MASK_ALL, &lid);
}

// ============================================================================
// Host mixer callback probes (pull mode returns 0, push mode returns frame_count)
// ============================================================================
struct HostMixProbe {
    bool push_consume = false;
    uint64_t calls = 0;
    uint64_t total_frames_seen = 0;
    uint32_t last_channels = 0;
    uint32_t last_sample_rate = 0;
    std::vector<float> captured_push;
};

uint32_t hostMixCb(void* user_data,
                   const float* interleaved_pcm,
                   uint32_t frame_count,
                   uint32_t channels,
                   uint32_t sample_rate) {
    auto* p = static_cast<HostMixProbe*>(user_data);
    if (!p) return 0u;
    ++p->calls;
    p->total_frames_seen += frame_count;
    p->last_channels = channels;
    p->last_sample_rate = sample_rate;
    if (p->push_consume) {
        if (interleaved_pcm && frame_count > 0u && channels > 0u) {
            const size_t n = static_cast<size_t>(frame_count) * channels;
            p->captured_push.insert(p->captured_push.end(), interleaved_pcm, interleaved_pcm + n);
        }
        return frame_count;
    }
    return 0u;
}

// ============================================================================
// Memory VFS for fail-closed open_memory sandboxing
// ============================================================================
struct MemoryVfsState {
    std::unordered_map<std::string, std::vector<uint8_t>> files;
    int read_calls = 0;
};

int memVfsExists(DongFileSystem* fs, const char* path) {
    if (!fs || !fs->user_data || !path) return 0;
    auto* st = static_cast<MemoryVfsState*>(fs->user_data);
    return st->files.find(path) != st->files.end() ? 1 : 0;
}

DongFileSystemResult memVfsReadAll(DongFileSystem* fs, const char* path, DongFileData* out_data) {
    if (!fs || !fs->user_data || !path || !out_data) return DONG_FS_ERR_INVALID_ARG;
    auto* st = static_cast<MemoryVfsState*>(fs->user_data);
    ++st->read_calls;
    auto it = st->files.find(path);
    if (it == st->files.end()) return DONG_FS_ERR_NOT_FOUND;
    const auto& bytes = it->second;
    if (!bytes.empty()) {
        void* copy = std::malloc(bytes.size());
        if (!copy) return DONG_FS_ERR_IO;
        std::memcpy(copy, bytes.data(), bytes.size());
        out_data->data = copy;
    }
    out_data->size = bytes.size();
    return DONG_FS_OK;
}

void memVfsFree(DongFileSystem* /*fs*/, DongFileData* data) {
    if (data && data->data) {
        std::free(data->data);
        data->data = nullptr;
        data->size = 0;
    }
}

const DongFileSystemVTable kMemVfsVTable = {
    &memVfsExists,
    &memVfsReadAll,
    &memVfsFree,
};

// ============================================================================
// Synthetic v2 A/V Provider (video RGBA8 + deterministic 48kHz stereo f32 PCM)
// ============================================================================
struct SynthAvCounters {
    uint32_t open_calls = 0;
    uint32_t open_memory_calls = 0;
    uint32_t close_calls = 0;
    uint32_t live_decoders = 0;
    size_t last_open_memory_size = 0;
};

struct SynthAvDecoder {
    SynthAvCounters* counters = nullptr;
    uint32_t width = 32;
    uint32_t height = 32;
    uint32_t sample_rate = 48000;
    uint32_t channels = 2;
    uint64_t duration_us = 2000000ULL; // 2.0s
    uint64_t audio_frame_cursor = 0;
    uint64_t last_video_pts_us = 0;
    bool looping = false;
    bool paused = false;
    std::vector<uint8_t> rgba;
    DongVideoStats stats{};

    explicit SynthAvDecoder(SynthAvCounters* c) : counters(c) {
        rgba.assign(static_cast<size_t>(width) * height * 4u, 255u);
    }
};

DongVideoResult synthAvOpen(void* ctx, const char* uri, DongVideoDecoder** out_decoder) {
    if (!uri || !out_decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* c = static_cast<SynthAvCounters*>(ctx);
    if (c) {
        ++c->open_calls;
        ++c->live_decoders;
    }
    *out_decoder = reinterpret_cast<DongVideoDecoder*>(new SynthAvDecoder(c));
    return DONG_VIDEO_OK;
}

DongVideoResult synthAvOpenMemory(void* ctx,
                                  const void* data,
                                  size_t size,
                                  const char* /*mime_hint*/,
                                  DongVideoDecoder** out_decoder) {
    if (!data || size == 0u || !out_decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* c = static_cast<SynthAvCounters*>(ctx);
    if (c) {
        ++c->open_memory_calls;
        ++c->live_decoders;
        c->last_open_memory_size = size;
    }
    *out_decoder = reinterpret_cast<DongVideoDecoder*>(new SynthAvDecoder(c));
    return DONG_VIDEO_OK;
}

void synthAvClose(DongVideoDecoder* decoder) {
    auto* d = reinterpret_cast<SynthAvDecoder*>(decoder);
    if (!d) return;
    if (d->counters && d->counters->live_decoders > 0u) {
        --d->counters->live_decoders;
        ++d->counters->close_calls;
    }
    delete d;
}

DongVideoResult synthAvGetInfo(const DongVideoDecoder* decoder, DongVideoStreamInfo* out_info) {
    if (!decoder || !out_info) return DONG_VIDEO_ERR_INVALID_ARG;
    const auto* d = reinterpret_cast<const SynthAvDecoder*>(decoder);
    out_info->width = d->width;
    out_info->height = d->height;
    out_info->fps_num = 30u;
    out_info->fps_den = 1u;
    out_info->duration_us = d->duration_us;
    out_info->format = DONG_VIDEO_FORMAT_RGBA8;
    out_info->color_space = DONG_VIDEO_COLOR_SPACE_SRGB;
    out_info->color_range = DONG_VIDEO_COLOR_RANGE_FULL;
    out_info->flags = DONG_VIDEO_STREAM_FLAG_HAS_AUDIO;
    return DONG_VIDEO_OK;
}

DongVideoResult synthAvAcquireFrame(DongVideoDecoder* decoder,
                                    uint64_t target_pts_us,
                                    DongVideoFrameDesc* out_frame) {
    if (!decoder || !out_frame) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* d = reinterpret_cast<SynthAvDecoder*>(decoder);
    std::memset(out_frame, 0, sizeof(*out_frame));
    if (!d->looping && target_pts_us >= d->duration_us) {
        return DONG_VIDEO_EOF;
    }
    const uint64_t eff_pts = d->looping ? (target_pts_us % d->duration_us) : target_pts_us;
    const uint8_t shade = static_cast<uint8_t>((eff_pts / 10000ULL) & 0xFFu);
    for (size_t i = 0; i < d->rgba.size(); i += 4u) {
        d->rgba[i + 0] = shade;
        d->rgba[i + 1] = 128u;
        d->rgba[i + 2] = static_cast<uint8_t>(255u - shade);
        d->rgba[i + 3] = 255u;
    }
    out_frame->width = d->width;
    out_frame->height = d->height;
    out_frame->format = DONG_VIDEO_FORMAT_RGBA8;
    out_frame->color_space = DONG_VIDEO_COLOR_SPACE_SRGB;
    out_frame->color_range = DONG_VIDEO_COLOR_RANGE_FULL;
    out_frame->plane_count = 1u;
    out_frame->pts_us = eff_pts;
    out_frame->duration_us = 33333ULL;
    out_frame->planes[0].data = d->rgba.data();
    out_frame->planes[0].size = d->rgba.size();
    out_frame->planes[0].stride = d->width * 4u;
    out_frame->planes[0].width = d->width;
    out_frame->planes[0].height = d->height;

    d->last_video_pts_us = eff_pts;
    ++d->stats.decoded_frames;
    d->stats.last_pts_us = eff_pts;
    return DONG_VIDEO_OK;
}

void synthAvReleaseFrame(DongVideoDecoder* /*decoder*/, const DongVideoFrameDesc* /*frame*/) {}

DongVideoResult synthAvSeek(DongVideoDecoder* decoder, uint64_t pts_us) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* d = reinterpret_cast<SynthAvDecoder*>(decoder);
    d->last_video_pts_us = pts_us;
    d->audio_frame_cursor = (pts_us * d->sample_rate) / 1000000ULL;
    return DONG_VIDEO_OK;
}

DongVideoResult synthAvSetLooping(DongVideoDecoder* decoder, uint32_t loop) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    reinterpret_cast<SynthAvDecoder*>(decoder)->looping = (loop != 0u);
    return DONG_VIDEO_OK;
}

void synthAvSetPaused(DongVideoDecoder* decoder, uint32_t paused) {
    if (decoder) reinterpret_cast<SynthAvDecoder*>(decoder)->paused = (paused != 0u);
}

DongVideoResult synthAvGetStats(const DongVideoDecoder* decoder, DongVideoStats* out_stats) {
    if (!decoder || !out_stats) return DONG_VIDEO_ERR_INVALID_ARG;
    *out_stats = reinterpret_cast<const SynthAvDecoder*>(decoder)->stats;
    return DONG_VIDEO_OK;
}

DongVideoResult synthAvGetAudioInfo(const DongVideoDecoder* decoder, DongVideoAudioInfo* out_audio) {
    if (!decoder || !out_audio) return DONG_VIDEO_ERR_INVALID_ARG;
    const auto* d = reinterpret_cast<const SynthAvDecoder*>(decoder);
    out_audio->has_audio = 1u;
    out_audio->audio_sample_rate = d->sample_rate;
    out_audio->audio_channels = d->channels;
    out_audio->flags = 0u;
    return DONG_VIDEO_OK;
}

DongVideoResult synthAvAcquireAudioFrames(DongVideoDecoder* decoder,
                                          float* out_interleaved_pcm,
                                          uint32_t max_frames,
                                          uint32_t* out_frames_read,
                                          uint64_t* out_pts_us) {
    if (!decoder || !out_interleaved_pcm || !out_frames_read) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* d = reinterpret_cast<SynthAvDecoder*>(decoder);
    const uint64_t total_frames = (d->duration_us * d->sample_rate) / 1000000ULL;
    if (d->audio_frame_cursor >= total_frames) {
        *out_frames_read = 0u;
        return DONG_VIDEO_EOF;
    }
    const uint64_t remaining = total_frames - d->audio_frame_cursor;
    const uint32_t n = static_cast<uint32_t>(std::min<uint64_t>(max_frames, remaining));
    if (out_pts_us) {
        *out_pts_us = (d->audio_frame_cursor * 1000000ULL) / d->sample_rate;
    }
    for (uint32_t i = 0; i < n; ++i) {
        const float sample = 0.6f; // deterministic constant for exact volume/mute assertions
        out_interleaved_pcm[static_cast<size_t>(i) * 2u + 0u] = sample;
        out_interleaved_pcm[static_cast<size_t>(i) * 2u + 1u] = -sample;
    }
    d->audio_frame_cursor += n;
    *out_frames_read = n;
    return DONG_VIDEO_OK;
}

const DongVideoDecoderVTable kSynthAvVTable = {
    DONG_VIDEO_PROVIDER_API_VERSION,
    static_cast<uint32_t>(sizeof(DongVideoDecoderVTable)),
    (1u << DONG_VIDEO_FORMAT_RGBA8),
    DONG_VIDEO_CAP_SEEK | DONG_VIDEO_CAP_LOOP | DONG_VIDEO_CAP_AUDIO,
    "synthetic_av_v2",
    &synthAvOpen,
    &synthAvOpenMemory,
    &synthAvClose,
    &synthAvGetInfo,
    &synthAvAcquireFrame,
    &synthAvReleaseFrame,
    &synthAvSeek,
    &synthAvSetLooping,
    &synthAvSetPaused,
    &synthAvGetStats,
    {nullptr, nullptr, nullptr, nullptr},
    &synthAvGetAudioInfo,
    &synthAvAcquireAudioFrames,
    {nullptr, nullptr},
};

bool readFileBytes(const std::filesystem::path& p, std::vector<uint8_t>& out) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return false;
    const std::streamsize sz = ifs.tellg();
    if (sz <= 0) return false;
    ifs.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    return static_cast<bool>(ifs.read(reinterpret_cast<char*>(out.data()), sz));
}

// ============================================================================
// Test 1: DongAudioSinkV2 pull/push host callback, SRC, volume, mute, flush
// ============================================================================
void testAudioSinkV2Direct() {
    std::printf("  [1] DongAudioSinkV2 pull/push host callback, SRC, volume, mute, flush...\n");

    // Verify ABI v1/v2 vtable helpers.
    DongVideoDecoderVTable v1_vt = kSynthAvVTable;
    v1_vt.api_version = DONG_VIDEO_PROVIDER_API_VERSION_V1;
    v1_vt.struct_size = DONG_VIDEO_DECODER_VTABLE_V1_SIZE;
    CHECK(dong_video_vtable_has_get_audio_info(&v1_vt) == 0);
    CHECK(dong_video_vtable_has_acquire_audio(&v1_vt) == 0);
    CHECK(dong_video_vtable_has_get_audio_info(&kSynthAvVTable) == 1);
    CHECK(dong_video_vtable_has_acquire_audio(&kSynthAvVTable) == 1);

    DongAudioSinkConfigV2 cfg{};
    cfg.sample_rate = 48000u;
    cfg.channels = 2u;
    cfg.ring_capacity_frames = 48000u;
    cfg.allow_virtual_fallback = 1u;
    DongAudioSinkV2* sink = dong_audio_sink_v2_create(&cfg);
    CHECK(sink != nullptr);
    if (!sink) return;

    const uint32_t sink_sr = dong_audio_sink_v2_get_sample_rate(sink);
    CHECK(sink_sr >= 8000u && sink_sr <= 192000u);
    CHECK(dong_audio_sink_v2_get_channels(sink) == 2u);

    HostMixProbe probe{};
    probe.push_consume = false; // pull mode
    CHECK(dong_audio_sink_v2_set_host_callback(sink, &hostMixCb, &probe) == DONG_AUDIO_OK);
    CHECK(dong_audio_sink_v2_get_backend(sink) == DONG_AUDIO_BACKEND_HOST_CALLBACK);
    CHECK(dong_audio_sink_v2_set_volume(sink, 0.5f) == DONG_AUDIO_OK);
    CHECK(dong_audio_sink_v2_start(sink) == DONG_AUDIO_OK);

    // Write 2400 stereo frames at sink's active rate with value (0.8, -0.4).
    std::vector<float> src(2400u * 2u);
    for (size_t i = 0; i < 2400u; ++i) {
        src[i * 2u + 0u] = 0.8f;
        src[i * 2u + 1u] = -0.4f;
    }
    uint32_t written = 0u;
    CHECK(dong_audio_sink_v2_write_pcm(sink, src.data(), 2400u, 2u, sink_sr, 0ULL, &written) == DONG_AUDIO_OK);
    CHECK(written == 2400u);
    CHECK(probe.calls == 1u && probe.total_frames_seen == 2400u);
    CHECK(dong_audio_sink_v2_queued_frames(sink) == 2400u);

    std::vector<float> pull(1200u * 2u, 0.0f);
    uint32_t read_n = 0u;
    uint64_t pts_us = 999ULL;
    CHECK(dong_audio_sink_v2_pull_pcm(sink, pull.data(), 1200u, &read_n, &pts_us) == DONG_AUDIO_OK);
    CHECK(read_n == 1200u && pts_us == 0ULL);
    CHECK(std::fabs(pull[0] - 0.4f) < 1e-4f && std::fabs(pull[1] + 0.2f) < 1e-4f);
    const uint64_t expected_clock_1200 = (1200ULL * 1000000ULL) / sink_sr;
    CHECK(dong_audio_sink_v2_get_clock_us(sink) == expected_clock_1200);

    // Mute remaining samples -> pulled PCM must be strictly 0.0f while clock advances.
    CHECK(dong_audio_sink_v2_set_muted(sink, 1u) == DONG_AUDIO_OK);
    CHECK(dong_audio_sink_v2_write_pcm(sink, src.data(), 1200u, 2u, sink_sr, 50000ULL, &written) == DONG_AUDIO_OK);
    CHECK(written == 1200u);
    std::vector<float> pull2(2400u * 2u, 1.0f);
    CHECK(dong_audio_sink_v2_pull_pcm(sink, pull2.data(), 2400u, &read_n, &pts_us) == DONG_AUDIO_OK);
    CHECK(read_n == 2400u);
    bool all_zero = true;
    for (size_t i = 0u; i < static_cast<size_t>(read_n) * 2u; ++i) {
        if (std::fabs(pull2[i]) > 1e-6f) all_zero = false;
    }
    CHECK_MSG(all_zero, "muted samples must be silenced");
    const uint64_t expected_clock_3600 = (3600ULL * 1000000ULL) / sink_sr;
    CHECK(dong_audio_sink_v2_get_clock_us(sink) == expected_clock_3600);

    // Mono (sink_sr/2) -> Stereo (sink_sr) SRC adaptation (~2x output frames).
    CHECK(dong_audio_sink_v2_set_muted(sink, 0u) == DONG_AUDIO_OK);
    CHECK(dong_audio_sink_v2_flush(sink, 200000ULL) == DONG_AUDIO_OK);
    CHECK(dong_audio_sink_v2_queued_frames(sink) == 0u);
    CHECK(dong_audio_sink_v2_get_clock_us(sink) == 200000ULL);
    std::vector<float> mono_half(100u, 0.6f);
    CHECK(dong_audio_sink_v2_write_pcm(sink, mono_half.data(), 100u, 1u, sink_sr / 2u, 200000ULL, &written) == DONG_AUDIO_OK);
    CHECK(written >= 195u && written <= 205u);
    CHECK(dong_audio_sink_v2_queued_frames(sink) == written);

    // Push-mix host callback consumes immediately and advances master clock.
    CHECK(dong_audio_sink_v2_flush(sink, 0ULL) == DONG_AUDIO_OK);
    probe.push_consume = true;
    probe.captured_push.clear();
    CHECK(dong_audio_sink_v2_write_pcm(sink, src.data(), 480u, 2u, sink_sr, 0ULL, &written) == DONG_AUDIO_OK);
    CHECK(probe.captured_push.size() == 480u * 2u);
    CHECK(std::fabs(probe.captured_push[0] - 0.4f) < 1e-4f);
    CHECK(dong_audio_sink_v2_queued_frames(sink) == 0u);
    const uint64_t expected_clock_480 = (480ULL * 1000000ULL) / sink_sr;
    CHECK(dong_audio_sink_v2_get_clock_us(sink) == expected_clock_480);

    dong_audio_sink_v2_destroy(sink);
}

// ============================================================================
// Test 1b: Channel-count change safety (2->1 and 1->2) without ring overrun
// ============================================================================
void testAudioSinkChannelChangeSafety() {
    std::printf("  [1b] DongAudioSinkV2 ring safety across 2->1 and 1->2 channel transitions...\n");
    auto runChannelCase = [](uint32_t sink_ch, uint32_t src_ch) {
        DongAudioSinkConfigV2 cfg{};
        cfg.sample_rate = 48000u;
        cfg.channels = sink_ch;
        cfg.ring_capacity_frames = 4096u;
        cfg.allow_virtual_fallback = 1u;
        DongAudioSinkV2* sink = dong_audio_sink_v2_create(&cfg);
        CHECK(sink != nullptr);
        if (!sink) return;

        HostMixProbe probe{};
        probe.push_consume = false;
        CHECK(dong_audio_sink_v2_set_host_callback(sink, &hostMixCb, &probe) == DONG_AUDIO_OK);
        CHECK(dong_audio_sink_v2_start(sink) == DONG_AUDIO_OK);

        const uint32_t active_sr = dong_audio_sink_v2_get_sample_rate(sink);
        const uint32_t active_ch = dong_audio_sink_v2_get_channels(sink);
        CHECK(active_ch >= 1u && active_ch <= 2u);

        constexpr uint32_t kFrames = 1024u;
        std::vector<float> src(static_cast<size_t>(kFrames) * src_ch, 0.0f);
        for (uint32_t f = 0; f < kFrames; ++f) {
            if (src_ch == 2u) {
                src[static_cast<size_t>(f) * 2u + 0u] = 0.5f;
                src[static_cast<size_t>(f) * 2u + 1u] = -0.25f;
            } else {
                src[f] = 0.75f;
            }
        }

        // Write & pull across repeated flushes to confirm zero heap over-read or uninitialized tail.
        for (int iter = 0; iter < 3; ++iter) {
            uint32_t written = 0u;
            CHECK(dong_audio_sink_v2_write_pcm(sink, src.data(), kFrames, src_ch, active_sr,
                                               static_cast<uint64_t>(iter) * 10000ULL, &written) == DONG_AUDIO_OK);
            CHECK(written == kFrames);
            CHECK(dong_audio_sink_v2_queued_frames(sink) == kFrames);

            constexpr float kSentinel = 1234.5f;
            std::vector<float> out(static_cast<size_t>(kFrames) * active_ch, kSentinel);
            uint32_t got = 0u;
            uint64_t pts_us = 0ULL;
            CHECK(dong_audio_sink_v2_pull_pcm(sink, out.data(), kFrames, &got, &pts_us) == DONG_AUDIO_OK);
            CHECK(got == kFrames);

            bool ok = true;
            for (uint32_t f = 0; f < kFrames; ++f) {
                for (uint32_t c = 0; c < active_ch; ++c) {
                    const float s = out[static_cast<size_t>(f) * active_ch + c];
                    const float expected = (src_ch == 1u)
                                               ? 0.75f
                                               : ((c == 0u) ? 0.5f : ((c == 1u) ? -0.25f : 0.0f));
                    if (!std::isfinite(s) || std::fabs(s - expected) > 1e-4f) {
                        ok = false;
                    }
                }
            }
            CHECK_MSG(ok, "channel-converted ring read must match expected samples without overrun");
            CHECK(dong_audio_sink_v2_queued_frames(sink) == 0u);
            CHECK(dong_audio_sink_v2_flush(sink, 0ULL) == DONG_AUDIO_OK);
        }

        dong_audio_sink_v2_destroy(sink);
    };

    runChannelCase(1u, 2u); // stereo -> mono
    runChannelCase(2u, 1u); // mono -> stereo
}

// ============================================================================
// Test 2: Audio Master Clock A/V Sync + Mute/Unmute Clock Handoff
// ============================================================================
void testAudioMasterClockAndMuteHandoff() {
    std::printf("  [2] Audio Master Clock A/V sync + mute/unmute handoff (no jump/freeze)...\n");
    SynthAvCounters counters{};
    DongVideoProvider prov{&kSynthAvVTable, &counters};
    HostMixProbe mix_probe{};
    mix_probe.push_consume = false;

    DongView* view = dong_view_v2_create(128, 128);
    CHECK(view != nullptr);
    CHECK(dong_view_v2_set_video_provider(view, &prov) == DONG_RESULT_OK);
    view->impl.videoController().setAudioHostCallback(&hostMixCb, &mix_probe);

    const char* html =
        "<!doctype html><html><body>"
        "<video id='av' src='memory://synth_av.bin' autoplay></video>"
        "</body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);

    DongNodeHandle vnode = DONG_NODE_HANDLE_INVALID;
    CHECK(dong_dom_query_id_str(view, sv("av"), &vnode) == DONG_RESULT_OK);

    // Trigger initial DOM sync and audio sink creation.
    (void)dong_view_v2_tick(view, 0.001);
    dong::media::VideoPlaybackInfo info{};
    CHECK(view->impl.videoController().getPlaybackInfo(vnode.index, info));
    CHECK(info.has_audio && info.audio_sample_rate == 48000u && info.audio_channels == 2u);
    CHECK(!info.muted && !info.paused && info.has_frame);
    CHECK(mix_probe.calls > 0u);

    DongAudioSinkV2* sink = view->impl.videoController().audioSink(vnode.index);
    CHECK(sink != nullptr);
    CHECK(dong_audio_sink_v2_get_backend(sink) == DONG_AUDIO_BACKEND_HOST_CALLBACK);

    const uint32_t sink_sr = dong_audio_sink_v2_get_sample_rate(sink);
    const uint32_t frames_100ms = sink_sr / 10u;
    const uint32_t frames_200ms = sink_sr / 5u;

    // Pull 100 ms from the audio sink while passing tiny dt=0.001s to tick().
    // Audio Master Clock MUST advance video current_time by ~100 ms!
    std::vector<float> pull_buf(static_cast<size_t>(frames_200ms) * 2u, 0.0f);
    uint32_t got = 0u;
    uint64_t pts_us = 0ULL;
    CHECK(dong_audio_sink_v2_pull_pcm(sink, pull_buf.data(), frames_100ms, &got, &pts_us) == DONG_AUDIO_OK);
    CHECK(got == frames_100ms);
    CHECK(std::fabs(pull_buf[0] - 0.6f) < 1e-4f && std::fabs(pull_buf[1] + 0.6f) < 1e-4f);

    (void)dong_view_v2_tick(view, 0.001);
    CHECK(view->impl.videoController().getPlaybackInfo(vnode.index, info));
    CHECK_MSG(std::fabs(info.current_time - 0.10) < 0.015,
              "video clock must follow Audio Master Clock (~0.10s) despite 1ms dt");

    // Pull another 200 ms -> total 0.30s.
    CHECK(dong_audio_sink_v2_pull_pcm(sink, pull_buf.data(), frames_200ms, &got, &pts_us) == DONG_AUDIO_OK);
    CHECK(got == frames_200ms);
    (void)dong_view_v2_tick(view, 0.001);
    CHECK(view->impl.videoController().getPlaybackInfo(vnode.index, info));
    CHECK(std::fabs(info.current_time - 0.30) < 0.015);
    const auto* snap = view->impl.videoController().latestFrame(vnode.index);
    CHECK(snap != nullptr && snap->pts_us >= 285000ULL && snap->pts_us <= 315000ULL);

    // Mute handoff: clock must NOT jump, then must advance smoothly on wall-clock dt (no freeze).
    const double t_before_mute = info.current_time;
    CHECK(view->impl.videoController().setMuted(vnode, true));
    CHECK(view->impl.videoController().getPlaybackInfo(vnode.index, info));
    CHECK(std::fabs(info.current_time - t_before_mute) < 0.005);

    (void)dong_view_v2_tick(view, 0.15);
    CHECK(view->impl.videoController().getPlaybackInfo(vnode.index, info));
    CHECK_MSG(std::fabs(info.current_time - (t_before_mute + 0.15)) < 0.01,
              "muted video must keep advancing on dt without freezing");

    // Unmute handoff: clock must NOT jump back to old audio clock (0.30s) or 0.0s!
    const double t_before_unmute = info.current_time;
    CHECK(view->impl.videoController().setMuted(vnode, false));
    CHECK(view->impl.videoController().getPlaybackInfo(vnode.index, info));
    CHECK_MSG(std::fabs(info.current_time - t_before_unmute) < 0.005,
              "unmute must preserve current playback timestamp without jumping");

    // Pull 100 ms post-unmute -> audio master clock resumes smoothly from ~0.45s to ~0.55s.
    (void)dong_view_v2_tick(view, 0.001);
    CHECK(dong_audio_sink_v2_pull_pcm(sink, pull_buf.data(), frames_100ms, &got, &pts_us) == DONG_AUDIO_OK);
    CHECK(got == frames_100ms);
    (void)dong_view_v2_tick(view, 0.001);
    CHECK(view->impl.videoController().getPlaybackInfo(vnode.index, info));
    CHECK_MSG(std::fabs(info.current_time - (t_before_unmute + 0.10)) < 0.02,
              "audio master clock must resume cleanly after unmute");

    // Volume scaling check + seek.
    CHECK(view->impl.videoController().setVolume(vnode, 0.25f));
    CHECK(view->impl.videoController().seek(vnode, 1.0, view->impl.arena(), nullptr, nullptr));
    CHECK(dong_audio_sink_v2_pull_pcm(sink, pull_buf.data(), 256u, &got, &pts_us) == DONG_AUDIO_OK);
    CHECK(got == 256u && std::fabs(pull_buf[0] - (0.6f * 0.25f)) < 1e-4f);
    CHECK(view->impl.videoController().getPlaybackInfo(vnode.index, info));
    CHECK(std::fabs(info.current_time - 1.0) < 0.05);

    dong_view_v2_destroy(view);
    CHECK_MSG(counters.live_decoders == 0u, "all synthetic decoders must be closed on view destroy");
}

// ============================================================================
// Test 3: Fail-closed VFS open_memory sandboxing
// ============================================================================
void testVfsOpenMemorySandboxing() {
    std::printf("  [3] Fail-closed VFS open_memory sandboxing (reject missing/escaping paths)...\n");
    const std::filesystem::path escape_file =
        std::filesystem::temp_directory_path() / "dong_media_vfs_escape.bin";
    {
        std::ofstream ofs(escape_file, std::ios::binary | std::ios::trunc);
        ofs << "FAKE_MP4_BYTES_SHOULD_NEVER_OPEN";
    }

    DongPlatform* plat = dong_platform_get();
    DongFileSystem* prev_fs = dong_platform_get_file_system(plat);

    MemoryVfsState vfs{};
    vfs.files["vfs://media/allowed.bin"] = std::vector<uint8_t>{1, 2, 3, 4, 5, 6, 7, 8};
    DongFileSystem mem_fs{&kMemVfsVTable, &vfs};
    dong_platform_set_file_system(plat, &mem_fs);

    // 3a. Custom v2 provider: allowed VFS path MUST go through open_memory (zero URI open);
    //     missing/escaping paths MUST fail closed with zero open / open_memory calls.
    {
        SynthAvCounters counters{};
        DongVideoProvider prov{&kSynthAvVTable, &counters};
        DongView* view = dong_view_v2_create(128, 128);
        EventCollector events;
        CHECK(dong_event_set_callback(view, &collectEventCb, &events) == DONG_RESULT_OK);
        CHECK(dong_view_v2_set_video_provider(view, &prov) == DONG_RESULT_OK);

        CHECK(dong_view_v2_load_html(
                  view, sv("<!doctype html><html><body><video id='v' src='vfs://media/allowed.bin'></video></body></html>")) ==
              DONG_RESULT_OK);
        (void)dong_view_v2_tick(view, 0.01);
        CHECK(counters.open_memory_calls == 1u);
        CHECK(counters.open_calls == 0u);
        CHECK(counters.last_open_memory_size == 8u);

        // Missing & escaping paths under active VFS must fail closed.
        const std::string bad_html =
            "<!doctype html><html><body>"
            "<video id='m' src='vfs://media/missing.bin'></video>"
            "<video id='e' src='" + escape_file.string() + "'></video>"
            "</body></html>";
        CHECK(dong_view_v2_load_html(view, sv(bad_html)) == DONG_RESULT_OK);
        DongNodeHandle m = DONG_NODE_HANDLE_INVALID;
        DongNodeHandle e = DONG_NODE_HANDLE_INVALID;
        CHECK(dong_dom_query_id_str(view, sv("m"), &m) == DONG_RESULT_OK);
        CHECK(dong_dom_query_id_str(view, sv("e"), &e) == DONG_RESULT_OK);
        listenOn(view, m, DONG_EVT_MEDIA_ERROR);
        listenOn(view, e, DONG_EVT_MEDIA_ERROR);
        view->impl.syncVideoDomIfNeeded();
        CHECK(dong_view_v2_tick_events(view) == DONG_RESULT_OK);
        CHECK(counters.open_memory_calls == 1u);
        CHECK(counters.open_calls == 0u);
        CHECK(events.has(DONG_EVT_MEDIA_ERROR));

        dong_view_v2_destroy(view);
        CHECK(counters.live_decoders == 0u);
    }

    // 3b. Default platform provider under active VFS must also deny disk escape paths.
    {
        DongView* view = dong_view_v2_create(128, 128);
        EventCollector events;
        CHECK(dong_event_set_callback(view, &collectEventCb, &events) == DONG_RESULT_OK);
        const std::string bad_html =
            "<!doctype html><html><body><video id='esc' src='" + escape_file.string() +
            "' autoplay></video></body></html>";
        CHECK(dong_view_v2_load_html(view, sv(bad_html)) == DONG_RESULT_OK);
        DongNodeHandle esc = DONG_NODE_HANDLE_INVALID;
        CHECK(dong_dom_query_id_str(view, sv("esc"), &esc) == DONG_RESULT_OK);
        listenOn(view, esc, DONG_EVT_MEDIA_ERROR);
        view->impl.syncVideoDomIfNeeded();
        CHECK(dong_view_v2_tick_events(view) == DONG_RESULT_OK);
        CHECK(events.has(DONG_EVT_MEDIA_ERROR));
        dong_view_v2_destroy(view);
    }

    dong_platform_set_file_system(plat, prev_fs);
    std::error_code ec;
    std::filesystem::remove(escape_file, ec);
}

// ============================================================================
// Test 4: Real MP4 playback on Win32 Media Foundation (file + VFS open_memory)
// ============================================================================
void testRealMediaFoundationPlayback() {
    std::printf("  [4] Real MP4 playback on Win32 Media Foundation (snow.mp4 file & VFS open_memory)...\n");
#if !defined(_WIN32)
    std::printf("      [SKIP] Win32 Media Foundation unavailable on non-Windows host\n");
    return;
#else
    std::filesystem::path mp4_path = "examples/data/video/snow.mp4";
    if (!std::filesystem::exists(mp4_path)) {
        mp4_path = "dong/examples/data/video/snow.mp4";
    }
    if (!std::filesystem::exists(mp4_path)) {
        CHECK_MSG(false, "examples/data/video/snow.mp4 not found");
        return;
    }

    // 4a. Direct file playback.
    {
        DongView* view = dong_view_v2_create(320, 180);
        CHECK(dong_view_v2_set_resource_root(view, sv(mp4_path.parent_path().string())) == DONG_RESULT_OK);
        CHECK(dong_view_v2_load_html(
                  view, sv("<!doctype html><html><body><video id='v' src='snow.mp4' autoplay muted></video></body></html>")) ==
              DONG_RESULT_OK);
        DongNodeHandle vnode = DONG_NODE_HANDLE_INVALID;
        CHECK(dong_dom_query_id_str(view, sv("v"), &vnode) == DONG_RESULT_OK);

        dong::media::VideoPlaybackInfo info{};
        bool got_frame = false;
        for (int i = 0; i < 40; ++i) {
            (void)dong_view_v2_tick(view, 0.02);
            if (view->impl.videoController().getPlaybackInfo(vnode.index, info) && info.has_frame) {
                got_frame = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK_MSG(got_frame, "MF file playback must decode frame 0");
        CHECK(info.video_width > 0u && info.video_height > 0u && info.duration > 1.0);
        CHECK(dong_view_v2_video_pause(view, vnode) == DONG_RESULT_OK);
        CHECK(dong_view_v2_video_seek(view, vnode, 0.5) == DONG_RESULT_OK);
        CHECK(dong_view_v2_video_get_state(view, vnode, &info.current_time, &info.duration, nullptr, nullptr) == DONG_RESULT_OK);
        CHECK(std::fabs(info.current_time - 0.5) < 0.05);
        std::printf("      MF file snow.mp4: %ux%u dur=%.2fs has_audio=%d sr=%u ch=%u\n",
                    info.video_width, info.video_height, info.duration,
                    info.has_audio ? 1 : 0, info.audio_sample_rate, info.audio_channels);
        dong_view_v2_destroy(view);
    }

    // 4b. VFS open_memory playback (real snow.mp4 bytes served exclusively through MemoryVfs).
    {
        std::vector<uint8_t> mp4_bytes;
        CHECK(readFileBytes(mp4_path, mp4_bytes));

        DongPlatform* plat = dong_platform_get();
        DongFileSystem* prev_fs = dong_platform_get_file_system(plat);
        MemoryVfsState vfs{};
        vfs.files["vfs://video/snow.mp4"] = std::move(mp4_bytes);
        DongFileSystem mem_fs{&kMemVfsVTable, &vfs};
        dong_platform_set_file_system(plat, &mem_fs);

        DongView* view = dong_view_v2_create(320, 180);
        CHECK(dong_view_v2_load_html(
                  view, sv("<!doctype html><html><body><video id='mv' src='vfs://video/snow.mp4' autoplay muted></video></body></html>")) ==
              DONG_RESULT_OK);
        DongNodeHandle mv = DONG_NODE_HANDLE_INVALID;
        CHECK(dong_dom_query_id_str(view, sv("mv"), &mv) == DONG_RESULT_OK);

        dong::media::VideoPlaybackInfo info{};
        bool got_frame = false;
        for (int i = 0; i < 40; ++i) {
            (void)dong_view_v2_tick(view, 0.02);
            if (view->impl.videoController().getPlaybackInfo(mv.index, info) && info.has_frame) {
                got_frame = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK_MSG(got_frame, "MF VFS open_memory playback must decode snow.mp4");
        CHECK(vfs.read_calls >= 1);
        CHECK(info.video_width > 0u && info.video_height > 0u && info.duration > 1.0);
        dong_view_v2_destroy(view);
        dong_platform_set_file_system(plat, prev_fs);
    }
#endif
}

} // namespace

int main() {
    std::printf("Running test_media_av_v2...\n");
    testAudioSinkV2Direct();
    testAudioSinkChannelChangeSafety();
    testAudioMasterClockAndMuteHandoff();
    testVfsOpenMemorySandboxing();
    testRealMediaFoundationPlayback();

    if (g_failures == 0) {
        std::printf("PASS: test_media_av_v2 (%d checks, 0 failures)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_media_av_v2 (%d/%d failures)\n", g_failures, g_checks);
    return 1;
}
