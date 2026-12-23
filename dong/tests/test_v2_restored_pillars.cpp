#include "../backends/gpu/dong_gpu_vk_ops_v2.hpp"
#include "../include/dong_platform.h"
#include "../include/dong_render_v2.h"
#include "../include/dong_tsfg_abi.h"
#include "../include/dong_video_provider.h"
#include "../include/dong_view_v2.h"
#include "../src/core/dong_runtime_v2.hpp"
#include "../src/render/font_face_registry.hpp"
#include "../src/render/font_resolver_v2.hpp"
#include "../src/render/slug/slug_text_system_v2.hpp"
#include "../src/render/text_layout_core_v2.hpp"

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

inline DongStringView sv(const char* s) noexcept {
    return DongStringView{s, s ? std::strlen(s) : 0u};
}

inline DongStringView sv(const std::string& s) noexcept {
    return DongStringView{s.data(), s.size()};
}

inline bool handleValid(DongNodeHandle h) noexcept {
    return h.index != 0u && h.generation != 0u;
}

inline bool handleEq(DongNodeHandle a, DongNodeHandle b) noexcept {
    return a.index == b.index && a.generation == b.generation;
}

struct EventCollector {
    std::vector<DongUiEvent> events;

    bool has(DongUiEventKind kind) const noexcept {
        for (const auto& e : events) {
            if (e.kind == kind) return true;
        }
        return false;
    }

    int count(DongUiEventKind kind) const noexcept {
        int n = 0;
        for (const auto& e : events) {
            if (e.kind == kind) ++n;
        }
        return n;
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
// Synthetic NV12 DongVideoProvider for deterministic YUV->RGB & media events
// ============================================================================
struct SynthNv12Decoder {
    uint32_t width = 64;
    uint32_t height = 64;
    uint64_t duration_us = 500000ULL;
    bool looping = false;
    bool paused = false;
    uint64_t last_pts_us = 0;
    bool emitted_first = false;
    std::vector<uint8_t> y_red, uv_red;
    std::vector<uint8_t> y_blue, uv_blue;
    DongVideoStats stats{};

    SynthNv12Decoder() {
        const size_t y_sz = static_cast<size_t>(width) * height;
        const size_t uv_sz = static_cast<size_t>(width) * (height / 2u);
        // BT.709 limited-range vivid Red (Y=63, U=102, V=240)
        y_red.assign(y_sz, 63u);
        uv_red.resize(uv_sz);
        for (size_t i = 0; i + 1 < uv_sz; i += 2) {
            uv_red[i] = 102u;
            uv_red[i + 1] = 240u;
        }
        // BT.709 limited-range vivid Blue (Y=32, U=240, V=118)
        y_blue.assign(y_sz, 32u);
        uv_blue.resize(uv_sz);
        for (size_t i = 0; i + 1 < uv_sz; i += 2) {
            uv_blue[i] = 240u;
            uv_blue[i + 1] = 118u;
        }
    }
};

DongVideoResult synthOpen(void* /*ctx*/, const char* uri, DongVideoDecoder** out_decoder) {
    if (!uri || !out_decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    *out_decoder = reinterpret_cast<DongVideoDecoder*>(new SynthNv12Decoder());
    return DONG_VIDEO_OK;
}

void synthClose(DongVideoDecoder* decoder) {
    delete reinterpret_cast<SynthNv12Decoder*>(decoder);
}

DongVideoResult synthGetInfo(const DongVideoDecoder* decoder, DongVideoStreamInfo* out_info) {
    if (!decoder || !out_info) return DONG_VIDEO_ERR_INVALID_ARG;
    const auto* d = reinterpret_cast<const SynthNv12Decoder*>(decoder);
    out_info->width = d->width;
    out_info->height = d->height;
    out_info->fps_num = 30u;
    out_info->fps_den = 1u;
    out_info->duration_us = d->duration_us;
    out_info->format = DONG_VIDEO_FORMAT_NV12;
    out_info->color_space = DONG_VIDEO_COLOR_SPACE_BT709;
    out_info->color_range = DONG_VIDEO_COLOR_RANGE_LIMITED;
    out_info->flags = 0u;
    return DONG_VIDEO_OK;
}

DongVideoResult synthAcquireFrame(DongVideoDecoder* decoder,
                                  uint64_t target_pts_us,
                                  DongVideoFrameDesc* out_frame) {
    if (!decoder || !out_frame) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* d = reinterpret_cast<SynthNv12Decoder*>(decoder);
    std::memset(out_frame, 0, sizeof(*out_frame));

    if (!d->looping && target_pts_us >= d->duration_us) {
        return DONG_VIDEO_EOF;
    }
    const uint64_t eff_pts = d->looping ? (target_pts_us % d->duration_us) : target_pts_us;
    const bool use_blue = (eff_pts >= 100000ULL);

    out_frame->width = d->width;
    out_frame->height = d->height;
    out_frame->format = DONG_VIDEO_FORMAT_NV12;
    out_frame->color_space = DONG_VIDEO_COLOR_SPACE_BT709;
    out_frame->color_range = DONG_VIDEO_COLOR_RANGE_LIMITED;
    out_frame->plane_count = 2u;
    out_frame->pts_us = eff_pts;
    out_frame->duration_us = 33333ULL;

    out_frame->planes[0].data = use_blue ? d->y_blue.data() : d->y_red.data();
    out_frame->planes[0].size = use_blue ? d->y_blue.size() : d->y_red.size();
    out_frame->planes[0].stride = d->width;
    out_frame->planes[0].width = d->width;
    out_frame->planes[0].height = d->height;

    out_frame->planes[1].data = use_blue ? d->uv_blue.data() : d->uv_red.data();
    out_frame->planes[1].size = use_blue ? d->uv_blue.size() : d->uv_red.size();
    out_frame->planes[1].stride = d->width;
    out_frame->planes[1].width = d->width / 2u;
    out_frame->planes[1].height = d->height / 2u;

    d->last_pts_us = eff_pts;
    d->emitted_first = true;
    d->stats.decoded_frames++;
    d->stats.last_pts_us = eff_pts;
    return DONG_VIDEO_OK;
}

void synthReleaseFrame(DongVideoDecoder* /*decoder*/, const DongVideoFrameDesc* /*frame*/) {}

DongVideoResult synthSeek(DongVideoDecoder* decoder, uint64_t pts_us) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    reinterpret_cast<SynthNv12Decoder*>(decoder)->last_pts_us = pts_us;
    return DONG_VIDEO_OK;
}

DongVideoResult synthSetLooping(DongVideoDecoder* decoder, uint32_t loop) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    reinterpret_cast<SynthNv12Decoder*>(decoder)->looping = (loop != 0u);
    return DONG_VIDEO_OK;
}

void synthSetPaused(DongVideoDecoder* decoder, uint32_t paused) {
    if (decoder) reinterpret_cast<SynthNv12Decoder*>(decoder)->paused = (paused != 0u);
}

DongVideoResult synthGetStats(const DongVideoDecoder* decoder, DongVideoStats* out_stats) {
    if (!decoder || !out_stats) return DONG_VIDEO_ERR_INVALID_ARG;
    *out_stats = reinterpret_cast<const SynthNv12Decoder*>(decoder)->stats;
    return DONG_VIDEO_OK;
}

const DongVideoDecoderVTable kSynthNv12VTable = {
    DONG_VIDEO_PROVIDER_API_VERSION,
    static_cast<uint32_t>(sizeof(DongVideoDecoderVTable)),
    (1u << DONG_VIDEO_FORMAT_NV12),
    DONG_VIDEO_CAP_YUV_PLANES | DONG_VIDEO_CAP_SEEK | DONG_VIDEO_CAP_LOOP,
    "synthetic_nv12",
    &synthOpen,
    nullptr,
    &synthClose,
    &synthGetInfo,
    &synthAcquireFrame,
    &synthReleaseFrame,
    &synthSeek,
    &synthSetLooping,
    &synthSetPaused,
    &synthGetStats,
    {nullptr, nullptr, nullptr, nullptr},
};

// ============================================================================
// Mock in-memory clipboard for deterministic Ctrl+C / Ctrl+X / Ctrl+V testing
// ============================================================================
struct MockClipboardState {
    std::string text;
};

char* mockClipGet(DongClipboard* cb) {
    auto* st = static_cast<MockClipboardState*>(cb->user_data);
    if (!st || st->text.empty()) return nullptr;
    char* out = static_cast<char*>(std::malloc(st->text.size() + 1u));
    if (out) {
        std::memcpy(out, st->text.data(), st->text.size());
        out[st->text.size()] = '\0';
    }
    return out;
}

int mockClipSet(DongClipboard* cb, const char* text) {
    auto* st = static_cast<MockClipboardState*>(cb->user_data);
    if (!st) return 0;
    st->text = text ? text : "";
    return 1;
}

int mockClipHas(DongClipboard* cb) {
    auto* st = static_cast<MockClipboardState*>(cb->user_data);
    return (st && !st->text.empty()) ? 1 : 0;
}

const DongClipboardVTable kMockClipVTable = {
    &mockClipGet,
    &mockClipSet,
    &mockClipHas,
};

// ============================================================================
// Test 1: Real Windows Media Foundation snow.mp4 decode + GPU YUV + no green fringe
// ============================================================================
void testRealMediaFoundationVideo(DongRenderContextV2* ctx) {
    std::printf("  [1] Testing native Media Foundation <video> (snow.mp4) + GPU NV12 + aperture crop...\n");
#if !defined(_WIN32)
    (void)ctx;
    std::printf("      (Skipping Win32 Media Foundation test on non-Windows)\n");
    return;
#else
    std::filesystem::path video_dir = "examples/data/video";
    if (!std::filesystem::exists(video_dir / "snow.mp4")) {
        video_dir = "dong/examples/data/video";
    }
    if (!std::filesystem::exists(video_dir / "snow.mp4")) {
        CHECK_MSG(false, "snow.mp4 asset not found");
        return;
    }

    constexpr uint32_t W = 480, H = 270;
    DongView* view = dong_view_v2_create(W, H);
    CHECK(view != nullptr);
    CHECK(dong_view_v2_set_resource_root(view, sv(video_dir.string())) == DONG_RESULT_OK);
    CHECK(dong_render_ctx_v2_attach_view(ctx, view) == DONG_RESULT_OK);

    const char* html =
        "<!doctype html><html><head><style>"
        "html,body{margin:0;padding:0;width:480px;height:270px;background:#000;overflow:hidden;}"
        "video{display:block;width:480px;height:270px;object-fit:cover;}"
        "</style></head><body>"
        "<video id='v' src='snow.mp4' autoplay loop muted></video>"
        "</body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);

    DongNodeHandle vnode = DONG_NODE_HANDLE_INVALID;
    CHECK(dong_dom_query_id_str(view, sv("v"), &vnode) == DONG_RESULT_OK);
    CHECK(handleValid(vnode));

    DongRenderTargetV2 rt = dong_render_ctx_v2_create_target(ctx, W, H);
    CHECK(rt != DONG_INVALID_RENDER_TARGET_V2);

    const float clear_blk[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    std::vector<uint8_t> px0(static_cast<size_t>(W) * H * 4u, 0u);
    uint32_t rw = 0, rh = 0;

    // Give the async MF worker thread time to decode frame 0.
    bool got_non_black = false;
    for (int attempt = 0; attempt < 30; ++attempt) {
        (void)dong_view_v2_tick(view, 0.005);
        CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_blk, DONG_TRUE, nullptr) == DONG_RESULT_OK);
        CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px0.data(), px0.size(), &rw, &rh) == DONG_RESULT_OK);
        const size_t mid = (static_cast<size_t>(H / 2u) * W + (W / 2u)) * 4u;
        if (px0[mid] > 15 || px0[mid + 1] > 15 || px0[mid + 2] > 15) {
            got_non_black = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK_MSG(got_non_black, "MF video frame 0 should render non-black pixels");

    // Verify bottom row has ZERO macroblock green padding fringe (Y=0,U=0,V=0 -> RGB(0,77,0)).
    int green_fringe_px = 0;
    for (uint32_t x = 8; x < W - 8; ++x) {
        const size_t off = (static_cast<size_t>(H - 1u) * W + x) * 4u;
        const int r = px0[off + 0];
        const int g = px0[off + 1];
        const int b = px0[off + 2];
        if (r < 10 && g > 50 && b < 10) {
            ++green_fringe_px;
        }
    }
    CHECK_MSG(green_fringe_px == 0, "bottom video scanline must not contain NV12 macroblock green padding");

    // Advance playback 0.6s and verify real frame delta + playback clock.
    for (int f = 0; f < 15; ++f) {
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
        (void)dong_view_v2_tick(view, 0.04);
        CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_blk, DONG_TRUE, nullptr) == DONG_RESULT_OK);
    }
    std::vector<uint8_t> pxN(static_cast<size_t>(W) * H * 4u, 0u);
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, pxN.data(), pxN.size(), &rw, &rh) == DONG_RESULT_OK);

    size_t diff_pixels = 0;
    for (size_t i = 0; i < px0.size(); i += 4u) {
        if (std::abs(static_cast<int>(px0[i]) - static_cast<int>(pxN[i])) > 4 ||
            std::abs(static_cast<int>(px0[i + 1]) - static_cast<int>(pxN[i + 1])) > 4 ||
            std::abs(static_cast<int>(px0[i + 2]) - static_cast<int>(pxN[i + 2])) > 4) {
            ++diff_pixels;
        }
    }
    CHECK_MSG(diff_pixels > 500u, "autoplay video frames should visibly advance");

    double cur_t = 0.0, dur = 0.0;
    DongBool paused = DONG_TRUE, ended = DONG_TRUE;
    CHECK(dong_view_v2_video_get_state(view, vnode, &cur_t, &dur, &paused, &ended) == DONG_RESULT_OK);
    CHECK(dur > 1.0);
    CHECK(cur_t > 0.3);
    CHECK(paused == DONG_FALSE);
    CHECK(ended == DONG_FALSE);

    CHECK(dong_view_v2_video_pause(view, vnode) == DONG_RESULT_OK);
    CHECK(dong_view_v2_video_seek(view, vnode, 0.25) == DONG_RESULT_OK);
    CHECK(dong_view_v2_video_get_state(view, vnode, &cur_t, &dur, &paused, &ended) == DONG_RESULT_OK);
    CHECK(paused == DONG_TRUE);
    CHECK(std::fabs(cur_t - 0.25) < 0.05);

    CHECK(dong_view_v2_video_play(view, vnode) == DONG_RESULT_OK);
    CHECK(dong_view_v2_video_get_state(view, vnode, &cur_t, &dur, &paused, &ended) == DONG_RESULT_OK);
    CHECK(paused == DONG_FALSE);

    // Verify seamless loop wrap-around under coarse 250ms ticks (4 FPS): seek near end (4.6s),
    // tick past 5.086s duration into the next loop, and assert pixels keep advancing without freezing!
    CHECK(dong_view_v2_video_seek(view, vnode, 4.6) == DONG_RESULT_OK);
    for (int f = 0; f < 4; ++f) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        (void)dong_view_v2_tick(view, 0.25);
        CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_blk, DONG_TRUE, nullptr) == DONG_RESULT_OK);
    }
    std::vector<uint8_t> px_wrap_a(static_cast<size_t>(W) * H * 4u, 0u);
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px_wrap_a.data(), px_wrap_a.size(), &rw, &rh) == DONG_RESULT_OK);
    for (int f = 0; f < 4; ++f) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        (void)dong_view_v2_tick(view, 0.25);
        CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_blk, DONG_TRUE, nullptr) == DONG_RESULT_OK);
    }
    std::vector<uint8_t> px_wrap_b(static_cast<size_t>(W) * H * 4u, 0u);
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px_wrap_b.data(), px_wrap_b.size(), &rw, &rh) == DONG_RESULT_OK);
    size_t wrap_diff = 0;
    for (size_t i = 0; i < px_wrap_a.size(); i += 4u) {
        if (std::abs(static_cast<int>(px_wrap_a[i]) - static_cast<int>(px_wrap_b[i])) > 4 ||
            std::abs(static_cast<int>(px_wrap_a[i + 1]) - static_cast<int>(px_wrap_b[i + 1])) > 4 ||
            std::abs(static_cast<int>(px_wrap_a[i + 2]) - static_cast<int>(px_wrap_b[i + 2])) > 4) {
            ++wrap_diff;
        }
    }
    CHECK_MSG(wrap_diff > 500u, "looping video must keep advancing smoothly after wrap-around");

    std::printf("      MF snow.mp4: dur=%.2fs cur=%.2fs diff_px=%zu wrap_diff_px=%zu bottom_green=%d\n",
                dur, cur_t, diff_pixels, wrap_diff, green_fringe_px);

    dong_render_ctx_v2_destroy_target(ctx, rt);
    dong_render_ctx_v2_detach_view(ctx, view);
    dong_view_v2_destroy(view);
#endif
}

// ============================================================================
// Test 2: Synthetic NV12 Provider BT.709 Color Accuracy & Media Events
// ============================================================================
void testSyntheticNv12AndMediaEvents(DongRenderContextV2* ctx) {
    std::printf("  [2] Testing synthetic NV12 YUV->RGB accuracy and DONG_EVT_MEDIA_* events...\n");
    constexpr uint32_t W = 128, H = 128;
    DongView* view = dong_view_v2_create(W, H);
    CHECK(view != nullptr);
    DongVideoProvider provider{&kSynthNv12VTable, nullptr};
    CHECK(dong_view_v2_set_video_provider(view, &provider) == DONG_RESULT_OK);
    CHECK(dong_render_ctx_v2_attach_view(ctx, view) == DONG_RESULT_OK);

    EventCollector collector;
    CHECK(dong_event_set_callback(view, &collectEventCb, &collector) == DONG_RESULT_OK);

    const char* html =
        "<!doctype html><html><head><style>"
        "html,body{margin:0;padding:0;width:128px;height:128px;background:#000;}"
        "video{display:block;width:128px;height:128px;}"
        "</style></head><body>"
        "<video id='sv' src='memory://test.nv12' autoplay muted></video>"
        "</body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);

    DongNodeHandle vnode = DONG_NODE_HANDLE_INVALID;
    CHECK(dong_dom_query_id_str(view, sv("sv"), &vnode) == DONG_RESULT_OK);
    listenOn(view, vnode, DONG_EVT_MEDIA_LOADED_METADATA);
    listenOn(view, vnode, DONG_EVT_MEDIA_LOADED_DATA);
    listenOn(view, vnode, DONG_EVT_MEDIA_CAN_PLAY);
    listenOn(view, vnode, DONG_EVT_MEDIA_PLAY);
    listenOn(view, vnode, DONG_EVT_MEDIA_PLAYING);
    listenOn(view, vnode, DONG_EVT_MEDIA_PAUSE);
    listenOn(view, vnode, DONG_EVT_MEDIA_TIME_UPDATE);
    listenOn(view, vnode, DONG_EVT_MEDIA_SEEKED);
    listenOn(view, vnode, DONG_EVT_MEDIA_ENDED);

    DongRenderTargetV2 rt = dong_render_ctx_v2_create_target(ctx, W, H);
    CHECK(rt != DONG_INVALID_RENDER_TARGET_V2);

    const float clear_blk[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    std::vector<uint8_t> px(static_cast<size_t>(W) * H * 4u, 0u);
    uint32_t rw = 0, rh = 0;

    // Frame 0 (t=0.01s -> red NV12)
    (void)dong_view_v2_tick(view, 0.01);
    CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_blk, DONG_TRUE, nullptr) == DONG_RESULT_OK);
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px.data(), px.size(), &rw, &rh) == DONG_RESULT_OK);
    const size_t c = (static_cast<size_t>(H / 2u) * W + (W / 2u)) * 4u;
    CHECK_MSG(px[c] > 210 && px[c + 1] < 40 && px[c + 2] < 40, "BT.709 NV12 red pixel mismatch");

    // Advance past 0.10s -> blue NV12
    (void)dong_view_v2_tick(view, 0.15);
    CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_blk, DONG_TRUE, nullptr) == DONG_RESULT_OK);
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px.data(), px.size(), &rw, &rh) == DONG_RESULT_OK);
    CHECK_MSG(px[c] < 40 && px[c + 1] < 40 && px[c + 2] > 210, "BT.709 NV12 blue pixel mismatch");

    // Pause, seek, resume, advance to EOF (each tick clamps dt to 0.25s)
    CHECK(dong_view_v2_video_pause(view, vnode) == DONG_RESULT_OK);
    CHECK(dong_view_v2_video_seek(view, vnode, 0.02) == DONG_RESULT_OK);
    CHECK(dong_view_v2_video_play(view, vnode) == DONG_RESULT_OK);
    for (int i = 0; i < 4; ++i) {
        (void)dong_view_v2_tick(view, 0.20);
    }
    CHECK(dong_view_v2_tick_events(view) == DONG_RESULT_OK);

    double cur_t = 0.0, dur = 0.0;
    DongBool paused = DONG_FALSE, ended = DONG_FALSE;
    CHECK(dong_view_v2_video_get_state(view, vnode, &cur_t, &dur, &paused, &ended) == DONG_RESULT_OK);
    CHECK(ended == DONG_TRUE);
    CHECK(collector.has(DONG_EVT_MEDIA_LOADED_METADATA));
    CHECK(collector.has(DONG_EVT_MEDIA_PLAY));
    CHECK(collector.has(DONG_EVT_MEDIA_PAUSE));
    CHECK(collector.has(DONG_EVT_MEDIA_SEEKED));
    CHECK(collector.has(DONG_EVT_MEDIA_ENDED));

    dong_render_ctx_v2_destroy_target(ctx, rt);
    dong_render_ctx_v2_detach_view(ctx, view);
    dong_view_v2_destroy(view);
}

// ============================================================================
// Test 3: CSS @keyframes + transition + animation/transition events
// ============================================================================
void testCssAnimationsAndTransitions() {
    std::printf("  [3] Testing CSS @keyframes, transitions, and animation/transition events...\n");
    DongView* view = dong_view_v2_create(400, 300);
    CHECK(view != nullptr);
    EventCollector collector;
    CHECK(dong_event_set_callback(view, &collectEventCb, &collector) == DONG_RESULT_OK);

    const char* html =
        "<!doctype html><html><head><style>"
        "@keyframes fadeSlide {"
        "  0%   { opacity: 0.2; transform: translateX(0px); }"
        "  100% { opacity: 1.0; transform: translateX(100px); }"
        "}"
        "#anim { width: 50px; height: 50px; background: #38bdf8; animation: fadeSlide 0.5s linear 1 forwards; }"
        "#trans { width: 50px; height: 50px; background: #f43f5e; opacity: 0.2; transition: opacity 0.4s linear; }"
        "</style></head><body>"
        "<div id='anim'></div>"
        "<div id='trans'></div>"
        "</body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);

    DongNodeHandle anim = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle trans = DONG_NODE_HANDLE_INVALID;
    CHECK(dong_dom_query_id_str(view, sv("anim"), &anim) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("trans"), &trans) == DONG_RESULT_OK);

    listenOn(view, anim, DONG_EVT_ANIMATION_START);
    listenOn(view, anim, DONG_EVT_ANIMATION_END);
    listenOn(view, trans, DONG_EVT_TRANSITION_RUN);
    listenOn(view, trans, DONG_EVT_TRANSITION_END);

    // Initial layout establishes styles and starts @keyframes
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

    // Tick halfway through fadeSlide (0.25s of 0.5s -> opacity ~ 0.6, tx ~ 50px)
    CHECK(dong_view_v2_tick(view, 0.25) == DONG_TRUE);
    CHECK(dong_view_v2_tick_events(view) == DONG_RESULT_OK);
    const auto* st_mid = view->impl.styleFor(anim);
    CHECK(st_mid != nullptr);
    CHECK(st_mid->opacityFloat() > 0.45f && st_mid->opacityFloat() < 0.75f);
    CHECK(st_mid->rare().transform_tx > 35.0f && st_mid->rare().transform_tx < 65.0f);

    // Complete fadeSlide (0.30s more via 2x0.15s ticks -> forwards keeps opacity = 1.0, tx = 100px)
    (void)dong_view_v2_tick(view, 0.15);
    (void)dong_view_v2_tick(view, 0.15);
    CHECK(dong_view_v2_tick_events(view) == DONG_RESULT_OK);
    const auto* st_end = view->impl.styleFor(anim);
    CHECK(st_end != nullptr);
    CHECK(st_end->opacityFloat() > 0.95f);
    CHECK(std::fabs(st_end->rare().transform_tx - 100.0f) < 2.0f);
    CHECK(collector.has(DONG_EVT_ANIMATION_START));
    CHECK(collector.has(DONG_EVT_ANIMATION_END));

    // Trigger transition on #trans: opacity 0.2 -> 1.0 over 0.4s
    CHECK(dong_style_set_f32(view, trans, DONG_PROP_OPACITY, 1.0f) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    (void)dong_view_v2_tick(view, 0.20);
    CHECK(dong_view_v2_tick_events(view) == DONG_RESULT_OK);
    const auto* tr_mid = view->impl.styleFor(trans);
    CHECK(tr_mid != nullptr);
    CHECK(tr_mid->opacityFloat() > 0.40f && tr_mid->opacityFloat() < 0.85f);

    (void)dong_view_v2_tick(view, 0.15);
    (void)dong_view_v2_tick(view, 0.15);
    CHECK(dong_view_v2_tick_events(view) == DONG_RESULT_OK);
    const auto* tr_end = view->impl.styleFor(trans);
    CHECK(tr_end != nullptr);
    CHECK(tr_end->opacityFloat() > 0.95f);
    CHECK(collector.has(DONG_EVT_TRANSITION_RUN));
    CHECK(collector.has(DONG_EVT_TRANSITION_END));

    dong_view_v2_destroy(view);
}

// ============================================================================
// Test 4: GPU backdrop-filter blur, element filter grayscale, conic-gradient
// ============================================================================
void testGpuEffectsAndFilters(DongRenderContextV2* ctx) {
    std::printf("  [4] Testing GPU backdrop-filter blur, element filter:grayscale, conic-gradient...\n");
    constexpr uint32_t W = 400, H = 300;
    DongView* view = dong_view_v2_create(W, H);
    CHECK(view != nullptr);
    CHECK(dong_render_ctx_v2_attach_view(ctx, view) == DONG_RESULT_OK);

    const char* html =
        "<!doctype html><html><head><style>"
        "html,body{margin:0;padding:0;width:400px;height:300px;background:#111;position:relative;}"
        ".stripes{position:absolute;left:0;top:0;width:200px;height:300px;display:flex;}"
        ".s0{flex:1;background:#000000;}"
        ".s1{flex:1;background:#ffffff;}"
        ".glass{position:absolute;left:20px;top:60px;width:160px;height:180px;"
        "  background:rgba(128,128,128,0.08);backdrop-filter:blur(14px);}"
        ".gray-red{position:absolute;left:220px;top:20px;width:140px;height:110px;"
        "  background:#ff0000;filter:grayscale(100%);}"
        ".conic{position:absolute;left:220px;top:150px;width:140px;height:130px;"
        "  background:conic-gradient(from 0deg at 50% 50%, #ff0000 0%, #00ff00 33%, #0000ff 66%, #ff0000 100%);}"
        "</style></head><body>"
        "<div class='stripes'>"
        "  <div class='s0'></div><div class='s1'></div><div class='s0'></div><div class='s1'></div>"
        "  <div class='s0'></div><div class='s1'></div><div class='s0'></div><div class='s1'></div>"
        "  <div class='s0'></div><div class='s1'></div><div class='s0'></div><div class='s1'></div>"
        "  <div class='s0'></div><div class='s1'></div><div class='s0'></div><div class='s1'></div>"
        "</div>"
        "<div class='glass'></div>"
        "<div class='gray-red'></div>"
        "<div class='conic'></div>"
        "</body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);

    DongRenderTargetV2 rt = dong_render_ctx_v2_create_target(ctx, W, H);
    CHECK(rt != DONG_INVALID_RENDER_TARGET_V2);
    const float clear_bg[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_bg, DONG_TRUE, nullptr) == DONG_RESULT_OK);

    std::vector<uint8_t> px(static_cast<size_t>(W) * H * 4u, 0u);
    uint32_t rw = 0, rh = 0;
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px.data(), px.size(), &rw, &rh) == DONG_RESULT_OK);

    auto pxAt = [&](uint32_t x, uint32_t y) -> const uint8_t* {
        return &px[(static_cast<size_t>(y) * W + x) * 4u];
    };

    // Unblurred stripe band above .glass (y=20) should have full contrast (min < 15, max > 240).
    int raw_min = 255, raw_max = 0;
    for (uint32_t x = 40; x < 160; ++x) {
        const int r = pxAt(x, 20)[0];
        raw_min = std::min(raw_min, r);
        raw_max = std::max(raw_max, r);
    }
    CHECK(raw_min < 15 && raw_max > 240);

    // Inside .glass (y=150, x=45..155) Gaussian blur averages alternating 12.5px B/W stripes into mid-gray!
    int blur_min = 255, blur_max = 0;
    for (uint32_t x = 45; x < 155; ++x) {
        const int r = pxAt(x, 150)[0];
        blur_min = std::min(blur_min, r);
        blur_max = std::max(blur_max, r);
    }
    CHECK_MSG(blur_min > 45 && blur_max < 210 && (blur_max - blur_min) < 120,
              "backdrop-filter: blur(14px) must visibly blur underlying high-contrast stripes");

    // Element filter: grayscale(100%) on pure red -> neutral gray (R == G == B within tolerance)
    const uint8_t* gr = pxAt(290, 75);
    CHECK_MSG(std::abs(static_cast<int>(gr[0]) - static_cast<int>(gr[1])) <= 8 &&
                  std::abs(static_cast<int>(gr[1]) - static_cast<int>(gr[2])) <= 8 &&
                  gr[0] > 30 && gr[0] < 130,
              "filter: grayscale(100%) on #ff0000 must desaturate to neutral luma");

    // Conic gradient: distinct hues across angular sectors
    const uint8_t* c_tr = pxAt(320, 175); // ~45deg -> red/green blend
    const uint8_t* c_br = pxAt(325, 245); // ~135deg -> green dominant
    const uint8_t* c_bl = pxAt(250, 245); // ~225deg -> blue dominant
    CHECK(c_br[1] > c_br[0] + 40 && c_br[1] > c_br[2] + 40);
    CHECK(c_bl[2] > c_bl[0] + 40 && c_bl[2] > c_bl[1] + 40);
    CHECK(c_tr[0] > 100);

    std::printf("      stripes=[%d..%d] blurred=[%d..%d] grayscale_red=(%u,%u,%u)\n",
                raw_min, raw_max, blur_min, blur_max, gr[0], gr[1], gr[2]);

    dong_render_ctx_v2_destroy_target(ctx, rt);
    dong_render_ctx_v2_detach_view(ctx, view);
    dong_view_v2_destroy(view);
}

// ============================================================================
// Test 5: Interactive <select>, <dialog>, <details>/<summary>
// ============================================================================
void testInteractiveControls() {
    std::printf("  [5] Testing <select> popup, <dialog> modal/Escape, <details>/<summary>...\n");
    DongView* view = dong_view_v2_create(640, 480);
    CHECK(view != nullptr);
    EventCollector collector;
    CHECK(dong_event_set_callback(view, &collectEventCb, &collector) == DONG_RESULT_OK);

    const char* html =
        "<!doctype html><html><head><style>"
        "html,body{margin:0;padding:16px;width:640px;height:480px;font-family:sans-serif;}"
        "#sel{width:200px;height:32px;display:block;}"
        "#det{margin-top:16px;width:300px;}"
        "#sum{height:28px;}"
        "#det-body{height:44px;background:#334155;}"
        "#dlg{width:240px;height:120px;background:#1e293b;color:#fff;}"
        "</style></head><body>"
        "<select id='sel'>"
        "  <option value='a'>Alpha</option>"
        "  <option value='b'>Beta</option>"
        "  <option value='c'>Gamma</option>"
        "</select>"
        "<details id='det'>"
        "  <summary id='sum'>Details Header</summary>"
        "  <div id='det-body'>Hidden body</div>"
        "</details>"
        "<dialog id='dlg'>Modal body</dialog>"
        "</body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

    DongNodeHandle sel = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle det = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle sum = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle det_body = DONG_NODE_HANDLE_INVALID;
    DongNodeHandle dlg = DONG_NODE_HANDLE_INVALID;
    CHECK(dong_dom_query_id_str(view, sv("sel"), &sel) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("det"), &det) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("sum"), &sum) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("det-body"), &det_body) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("dlg"), &dlg) == DONG_RESULT_OK);

    listenOn(view, sel, DONG_EVT_CHANGE);
    listenOn(view, det, DONG_EVT_TOGGLE);
    listenOn(view, dlg, DONG_EVT_CANCEL);
    listenOn(view, dlg, DONG_EVT_CLOSE);

    // --- 5a. <select> click open + ArrowDown + Enter + mouse pick ---
    const auto* sel_box = view->impl.absBoxFor(sel);
    CHECK(sel_box != nullptr && sel_box->valid);
    const int32_t sx = static_cast<int32_t>(sel_box->x + sel_box->w * 0.5f);
    const int32_t sy = static_cast<int32_t>(sel_box->y + sel_box->h * 0.5f);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 1, sx, sy) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 0, sx, sy) == DONG_RESULT_OK);
    CHECK(handleEq(view->impl.openSelect(), sel));

    CHECK(dong_view_v2_send_key(view, DONG_KEY_DOWN, 1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_DOWN, 0) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_ENTER, 1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_ENTER, 0) == DONG_RESULT_OK);
    CHECK(dong_view_v2_tick_events(view) == DONG_RESULT_OK);
    CHECK(!handleValid(view->impl.openSelect()));
    CHECK(view->impl.selectSelectedIndex(sel) == 1);
    CHECK(collector.has(DONG_EVT_CHANGE));

    // Reopen and click 3rd option (index 2 = Gamma)
    CHECK(dong_view_v2_send_mouse_button(view, 0, 1, sx, sy) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 0, sx, sy) == DONG_RESULT_OK);
    dong::core::DongViewV2::SelectPopupRect pop{};
    CHECK(view->impl.selectPopupRect(sel, pop));
    const int32_t opt2_x = static_cast<int32_t>(pop.x + pop.w * 0.5f);
    const int32_t opt2_y = static_cast<int32_t>(pop.y + pop.item_h * 2.5f);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 1, opt2_x, opt2_y) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 0, opt2_x, opt2_y) == DONG_RESULT_OK);
    CHECK(view->impl.selectSelectedIndex(sel) == 2);
    CHECK(!handleValid(view->impl.openSelect()));

    // --- 5b. <details>/<summary> toggle ---
    const auto* body_closed = view->impl.absBoxFor(det_body);
    CHECK(!body_closed || !body_closed->valid || body_closed->h < 1.0f);
    const auto* sum_box = view->impl.absBoxFor(sum);
    CHECK(sum_box != nullptr && sum_box->valid);
    const int32_t dx = static_cast<int32_t>(sum_box->x + sum_box->w * 0.5f);
    const int32_t dy = static_cast<int32_t>(sum_box->y + sum_box->h * 0.5f);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 1, dx, dy) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 0, dx, dy) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    CHECK(dong_view_v2_tick_events(view) == DONG_RESULT_OK);
    const auto* body_open = view->impl.absBoxFor(det_body);
    CHECK(body_open != nullptr && body_open->valid && std::fabs(body_open->h - 44.0f) < 2.0f);
    CHECK(collector.has(DONG_EVT_TOGGLE));

    // Toggle closed again
    CHECK(dong_view_v2_send_mouse_button(view, 0, 1, dx, dy) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 0, dx, dy) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    const auto* body_closed2 = view->impl.absBoxFor(det_body);
    CHECK(!body_closed2 || !body_closed2->valid || body_closed2->h < 1.0f);

    // --- 5c. <dialog> modal centering + Escape cancel/close ---
    CHECK(dong_view_v2_set_modal_dialog(view, dlg) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    DongNodeHandle cur_modal = DONG_NODE_HANDLE_INVALID;
    CHECK(dong_view_v2_get_modal_dialog(view, &cur_modal) == DONG_RESULT_OK);
    CHECK(handleEq(cur_modal, dlg));
    const auto* dlg_box = view->impl.absBoxFor(dlg);
    CHECK(dlg_box != nullptr && dlg_box->valid);
    // Centered in 640x480: x ~ (640-240)/2 = 200, y ~ (480-120)/2 = 180
    CHECK(std::fabs(dlg_box->x - 200.0f) < 20.0f);
    CHECK(std::fabs(dlg_box->y - 180.0f) < 20.0f);

    CHECK(dong_view_v2_send_key(view, DONG_KEY_ESCAPE, 1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_ESCAPE, 0) == DONG_RESULT_OK);
    CHECK(dong_view_v2_tick_events(view) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_modal_dialog(view, &cur_modal) == DONG_RESULT_OK);
    CHECK(!handleValid(cur_modal));
    CHECK(collector.has(DONG_EVT_CANCEL));
    CHECK(collector.has(DONG_EVT_CLOSE));

    dong_view_v2_destroy(view);
}

// ============================================================================
// Test 6: Text Caret Movement, Selection, Delete, & Clipboard (Ctrl+A/C/X/V)
// ============================================================================
void testTextCaretSelectionClipboard() {
    std::printf("  [6] Testing text caret, Shift+Arrows selection, Delete, Ctrl+A/C/X/V...\n");
    DongPlatform* plat = dong_platform_get();
    DongClipboard* prev_cb = dong_platform_get_clipboard(plat);

    MockClipboardState clip_state{};
    DongClipboard mock_cb{&kMockClipVTable, &clip_state};
    dong_platform_set_clipboard(plat, &mock_cb);

    DongView* view = dong_view_v2_create(400, 200);
    CHECK(view != nullptr);
    const char* html =
        "<!doctype html><html><body>"
        "<input id='inp' type='text' value='Hello World' style='width:240px;height:32px;'>"
        "</body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

    DongNodeHandle inp = DONG_NODE_HANDLE_INVALID;
    CHECK(dong_dom_query_id_str(view, sv("inp"), &inp) == DONG_RESULT_OK);
    CHECK(dong_view_v2_set_focus(view, inp) == DONG_RESULT_OK);

    DongAtomId val_atom = 0;
    CHECK(dong_atom_intern(view, sv("value"), &val_atom) == DONG_RESULT_OK);
    auto getVal = [&]() -> std::string {
        DongStringView out{};
        if (dong_dom_get_attr(view, inp, val_atom, &out) != DONG_RESULT_OK || !out.ptr) return {};
        return std::string(out.ptr, out.len);
    };
    auto tapKey = [&](uint32_t k) {
        CHECK(dong_view_v2_send_key(view, k, 1) == DONG_RESULT_OK);
        CHECK(dong_view_v2_send_key(view, k, 0) == DONG_RESULT_OK);
    };

    // Ctrl+A -> Ctrl+C
    CHECK(dong_view_v2_send_key(view, DONG_KEY_LEFT_CTRL, 1) == DONG_RESULT_OK);
    tapKey(DONG_KEY_A);
    tapKey(DONG_KEY_C);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_LEFT_CTRL, 0) == DONG_RESULT_OK);
    CHECK(clip_state.text == "Hello World");

    // Home -> Right x5 -> Delete (removes space -> "HelloWorld")
    tapKey(DONG_KEY_HOME);
    for (int i = 0; i < 5; ++i) tapKey(DONG_KEY_RIGHT);
    tapKey(DONG_KEY_DELETE);
    CHECK(getVal() == "HelloWorld");

    // Shift+End selects "World", Ctrl+X cuts it -> "Hello", clipboard="World"
    CHECK(dong_view_v2_send_key(view, DONG_KEY_LEFT_SHIFT, 1) == DONG_RESULT_OK);
    tapKey(DONG_KEY_END);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_LEFT_SHIFT, 0) == DONG_RESULT_OK);

    size_t caret = 0, anchor = 0;
    CHECK(view->impl.focusedTextSelection(inp, caret, anchor));
    CHECK(anchor == 5 && caret == 10);

    CHECK(dong_view_v2_send_key(view, DONG_KEY_LEFT_CTRL, 1) == DONG_RESULT_OK);
    tapKey(DONG_KEY_X);
    CHECK(getVal() == "Hello");
    CHECK(clip_state.text == "World");

    // Ctrl+V twice -> "HelloWorldWorld"
    tapKey(DONG_KEY_V);
    tapKey(DONG_KEY_V);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_LEFT_CTRL, 0) == DONG_RESULT_OK);
    CHECK(getVal() == "HelloWorldWorld");

    dong_view_v2_destroy(view);
    dong_platform_set_clipboard(plat, prev_cb);
}

// ============================================================================
// Test 7: <table> 2D Grid Layout (fixed vs auto, colspan/rowspan, thead/tbody/tfoot)
// ============================================================================
void testTableLayout() {
    std::printf("  [7] Testing <table> Taffy Grid layout (fixed, auto, colspan, rowspan, sections)...\n");
    DongView* view = dong_view_v2_create(600, 500);
    CHECK(view != nullptr);

    const char* html =
        "<!doctype html><html><head><style>"
        "html,body{margin:0;padding:10px;width:600px;height:500px;}"
        "table{border-collapse:collapse;}"
        "td,th{height:30px;padding:4px;}"
        "#tf{width:300px;table-layout:fixed;}"
        "#ta{width:400px;table-layout:auto;margin-top:20px;}"
        "</style></head><body>"
        "<table id='tf'>"
        "  <tr><td id='f0'>A</td><td id='f1'>Longer text cell</td><td id='f2'>C</td></tr>"
        "</table>"
        "<table id='ta'>"
        "  <thead><tr><th id='h0' colspan='2'>Header Span</th></tr></thead>"
        "  <tbody>"
        "    <tr><td id='rspan' rowspan='2'>R</td><td id='b0'>Row 1</td></tr>"
        "    <tr><td id='b1'>Row 2</td></tr>"
        "  </tbody>"
        "  <tfoot><tr><td id='ft0'>Foot 0</td><td id='ft1'>Foot 1</td></tr></tfoot>"
        "</table>"
        "</body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

    auto boxOf = [&](const char* id) -> const dong::core::DongViewV2::AbsBox* {
        DongNodeHandle n = DONG_NODE_HANDLE_INVALID;
        CHECK(dong_dom_query_id_str(view, sv(id), &n) == DONG_RESULT_OK);
        const auto* b = view->impl.absBoxFor(n);
        CHECK(b != nullptr && b->valid);
        return b;
    };

    // table-layout: fixed (300px / 3 cols = 100px each)
    const auto* f0 = boxOf("f0");
    const auto* f1 = boxOf("f1");
    const auto* f2 = boxOf("f2");
    CHECK(std::fabs(f0->w - 100.0f) < 3.0f);
    CHECK(std::fabs(f1->w - 100.0f) < 3.0f);
    CHECK(std::fabs(f2->w - 100.0f) < 3.0f);
    CHECK(f1->x > f0->x + 90.0f && f2->x > f1->x + 90.0f);
    CHECK(std::fabs(f0->y - f1->y) < 1.0f && std::fabs(f1->y - f2->y) < 1.0f);

    // colspan=2, rowspan=2, thead < tbody < tfoot vertical order
    const auto* h0 = boxOf("h0");
    const auto* rspan = boxOf("rspan");
    const auto* b0 = boxOf("b0");
    const auto* b1 = boxOf("b1");
    const auto* ft0 = boxOf("ft0");
    const auto* ft1 = boxOf("ft1");
    CHECK(h0->w > ft0->w + ft1->w - 6.0f);
    CHECK(rspan->h > b0->h * 1.5f);
    CHECK(b1->y > b0->y + 10.0f);
    CHECK(h0->y < b0->y && b1->y < ft0->y);

    dong_view_v2_destroy(view);
}

// ============================================================================
// Test 8: LiveReloaderV2 file change detection & reload
// ============================================================================
void testLiveReloader() {
    std::printf("  [8] Testing LiveReloaderV2 HTML modification detection & view reload...\n");
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "dong_v2_live_reload_unit_test.html";
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        ofs << "<!doctype html><html><body><div id='ver1'>Hello v1</div></body></html>";
    }

    DongView* view = dong_view_v2_create(320, 200);
    CHECK(view != nullptr);
    CHECK(dong_view_v2_load_html(
              view, sv("<!doctype html><html><body><div id='ver1'>Hello v1</div></body></html>")) ==
          DONG_RESULT_OK);
    CHECK(dong_view_v2_enable_live_reload(view, sv(tmp.string())) == DONG_RESULT_OK);

    DongNodeHandle n = DONG_NODE_HANDLE_INVALID;
    CHECK(dong_dom_query_id_str(view, sv("ver1"), &n) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("ver2"), &n) != DONG_RESULT_OK);

    // Immediate poll before any change -> false
    CHECK(dong_view_v2_poll_live_reload(view) == DONG_FALSE);

    // Wait past 150ms debounce and modify file content + size
    std::this_thread::sleep_for(std::chrono::milliseconds(180));
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        ofs << "<!doctype html><html><body><div id='ver2'>Reloaded content version two!</div></body></html>";
    }
    CHECK(dong_view_v2_poll_live_reload(view) == DONG_TRUE);
    CHECK(dong_dom_query_id_str(view, sv("ver2"), &n) == DONG_RESULT_OK);

    dong_view_v2_destroy(view);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}

// ============================================================================
// Helpers for Wave 4 Lavapipe pixel assertions (Tests 9..15)
// ============================================================================
std::vector<uint8_t> makeNineSliceBmp30() {
    constexpr uint32_t w = 30u, h = 30u;
    const uint32_t row_stride = ((w * 3u + 3u) / 4u) * 4u;
    const uint32_t pixel_bytes = row_stride * h;
    const uint32_t file_size = 54u + pixel_bytes;
    std::vector<uint8_t> buf(file_size, 0u);
    auto put16 = [&](size_t off, uint16_t v) {
        buf[off] = static_cast<uint8_t>(v & 0xFFu);
        buf[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
    };
    auto put32 = [&](size_t off, uint32_t v) {
        buf[off] = static_cast<uint8_t>(v & 0xFFu);
        buf[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
        buf[off + 2] = static_cast<uint8_t>((v >> 16u) & 0xFFu);
        buf[off + 3] = static_cast<uint8_t>((v >> 24u) & 0xFFu);
    };
    buf[0] = 'B';
    buf[1] = 'M';
    put32(2, file_size);
    put32(10, 54u);
    put32(14, 40u);
    put32(18, w);
    put32(22, static_cast<uint32_t>(-static_cast<int32_t>(h))); // top-down DIB
    put16(26, 1u);
    put16(28, 24u);
    put32(34, pixel_bytes);
    for (uint32_t y = 0; y < h; ++y) {
        const bool y_edge = (y < 10u || y >= 20u);
        for (uint32_t x = 0; x < w; ++x) {
            const bool x_edge = (x < 10u || x >= 20u);
            uint8_t r = 0, g = 220, b = 40; // center = green
            if (x_edge && y_edge) {
                r = 255; g = 0; b = 0;      // corner = red
            } else if (x_edge || y_edge) {
                r = 0; g = 80; b = 255;     // edge = blue
            }
            const size_t off = 54u + static_cast<size_t>(y) * row_stride + static_cast<size_t>(x) * 3u;
            buf[off + 0] = b;
            buf[off + 1] = g;
            buf[off + 2] = r;
        }
    }
    return buf;
}

struct PillarsVfsData {
    std::vector<uint8_t> nine_slice_bmp;
};

int pillarsVfsExists(DongFileSystem* fs, const char* path) {
    if (!fs || !fs->user_data || !path) return 0;
    return std::strcmp(path, "vfs://pillars/nine_slice_30.bmp") == 0 ? 1 : 0;
}

DongFileSystemResult pillarsVfsReadAll(DongFileSystem* fs, const char* path, DongFileData* out_data) {
    if (!fs || !fs->user_data || !path || !out_data) return DONG_FS_ERR_INVALID_ARG;
    if (std::strcmp(path, "vfs://pillars/nine_slice_30.bmp") != 0) return DONG_FS_ERR_NOT_FOUND;
    const auto* d = static_cast<const PillarsVfsData*>(fs->user_data);
    void* copy = std::malloc(d->nine_slice_bmp.size());
    if (!copy) return DONG_FS_ERR_IO;
    std::memcpy(copy, d->nine_slice_bmp.data(), d->nine_slice_bmp.size());
    out_data->data = copy;
    out_data->size = d->nine_slice_bmp.size();
    return DONG_FS_OK;
}

void pillarsVfsFree(DongFileSystem* /*fs*/, DongFileData* data) {
    if (data && data->data) {
        std::free(data->data);
        data->data = nullptr;
        data->size = 0;
    }
}

const DongFileSystemVTable kPillarsVfsVTable = {
    &pillarsVfsExists,
    &pillarsVfsReadAll,
    &pillarsVfsFree,
};

const uint8_t* pxAt(const std::vector<uint8_t>& px, uint32_t w, uint32_t x, uint32_t y) {
    return &px[(static_cast<size_t>(y) * w + x) * 4u];
}

// ============================================================================
// Test 9: 9-slice border-image corner / edge / center colors (Lavapipe)
// ============================================================================
void testNineSliceBorderImage(DongRenderContextV2* ctx) {
    std::printf("  [9] Testing 9-slice border-image corner/edge/center pixels (Lavapipe)...\n");
    DongPlatform* plat = dong_platform_get();
    DongFileSystem* prev_fs = dong_platform_get_file_system(plat);
    PillarsVfsData vfs_data{makeNineSliceBmp30()};
    DongFileSystem vfs{&kPillarsVfsVTable, &vfs_data};
    dong_platform_set_file_system(plat, &vfs);

    constexpr uint32_t W = 240, H = 180;
    DongView* view = dong_view_v2_create(W, H);
    CHECK(dong_render_ctx_v2_attach_view(ctx, view) == DONG_RESULT_OK);

    const char* html =
        "<!doctype html><html><head><style>"
        "html,body{margin:0;padding:0;width:240px;height:180px;background:#000;}"
        ".box{box-sizing:border-box;position:absolute;left:20px;top:20px;width:200px;height:140px;"
        "  border:20px solid transparent;"
        "  border-image-source:url('vfs://pillars/nine_slice_30.bmp');"
        "  border-image-slice:10 fill;border-image-width:20px;border-image-repeat:stretch;}"
        "</style></head><body><div class='box'></div></body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);

    DongRenderTargetV2 rt = dong_render_ctx_v2_create_target(ctx, W, H);
    const float clear_blk[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_blk, DONG_TRUE, nullptr) == DONG_RESULT_OK);

    std::vector<uint8_t> px(static_cast<size_t>(W) * H * 4u, 0u);
    uint32_t rw = 0, rh = 0;
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px.data(), px.size(), &rw, &rh) == DONG_RESULT_OK);

    const uint8_t* tl = pxAt(px, W, 30, 30);
    const uint8_t* tr = pxAt(px, W, 210, 30);
    const uint8_t* bl = pxAt(px, W, 30, 150);
    const uint8_t* br = pxAt(px, W, 210, 150);
    const uint8_t* top = pxAt(px, W, 120, 30);
    const uint8_t* left = pxAt(px, W, 30, 90);
    const uint8_t* ctr = pxAt(px, W, 120, 90);
    CHECK_MSG(tl[0] > 220 && tl[1] < 30 && tl[2] < 30, "9-slice TL corner must be red");
    CHECK_MSG(tr[0] > 220 && tr[1] < 30 && tr[2] < 30, "9-slice TR corner must be red");
    CHECK_MSG(bl[0] > 220 && bl[1] < 30 && bl[2] < 30, "9-slice BL corner must be red");
    CHECK_MSG(br[0] > 220 && br[1] < 30 && br[2] < 30, "9-slice BR corner must be red");
    CHECK_MSG(top[2] > 220 && top[0] < 30, "9-slice top edge must be blue");
    CHECK_MSG(left[2] > 220 && left[0] < 30, "9-slice left edge must be blue");
    CHECK_MSG(ctr[1] > 190 && ctr[0] < 30 && ctr[2] < 70, "9-slice center fill must be green");

    dong_render_ctx_v2_destroy_target(ctx, rt);
    dong_render_ctx_v2_detach_view(ctx, view);
    dong_view_v2_destroy(view);
    dong_platform_set_file_system(plat, prev_fs);
}

// ============================================================================
// Test 10: position: fixed visual invariance under scroll (Lavapipe)
// ============================================================================
void testPositionFixedScrollInvariance(DongRenderContextV2* ctx) {
    std::printf("  [10] Testing position: fixed visual invariance under scroll (Lavapipe)...\n");
    constexpr uint32_t W = 300, H = 240;
    DongView* view = dong_view_v2_create(W, H);
    CHECK(dong_render_ctx_v2_attach_view(ctx, view) == DONG_RESULT_OK);

    const char* html =
        "<!doctype html><html><head><style>"
        "html,body{margin:0;padding:0;width:300px;background:#111;}"
        "#spacer{position:relative;width:300px;height:1200px;}"
        "#flow{position:absolute;left:20px;top:90px;width:80px;height:40px;background:#00ff00;}"
        "#fix{position:fixed;left:20px;top:20px;width:80px;height:40px;background:#ff00ff;}"
        "</style></head><body>"
        "<div id='spacer'><div id='flow'></div></div>"
        "<div id='fix'></div>"
        "</body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);

    DongRenderTargetV2 rt = dong_render_ctx_v2_create_target(ctx, W, H);
    const float clear_blk[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_blk, DONG_TRUE, nullptr) == DONG_RESULT_OK);
    std::vector<uint8_t> px0(static_cast<size_t>(W) * H * 4u, 0u);
    uint32_t rw = 0, rh = 0;
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px0.data(), px0.size(), &rw, &rh) == DONG_RESULT_OK);

    const uint8_t* fix0 = pxAt(px0, W, 60, 40);
    const uint8_t* flow0 = pxAt(px0, W, 60, 110);
    CHECK(fix0[0] > 230 && fix0[1] < 20 && fix0[2] > 230);
    CHECK(flow0[1] > 230 && flow0[0] < 20 && flow0[2] < 20);

    // Scroll down 200px (delta_y > 0 moves content up).
    CHECK(dong_view_v2_send_mouse_wheel(view, 150, 150, 0.0f, 200.0f) == DONG_RESULT_OK);
    CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_blk, DONG_TRUE, nullptr) == DONG_RESULT_OK);
    std::vector<uint8_t> px1(static_cast<size_t>(W) * H * 4u, 0u);
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px1.data(), px1.size(), &rw, &rh) == DONG_RESULT_OK);

    int fix_diff_px = 0;
    for (uint32_t y = 22; y < 58; ++y) {
        for (uint32_t x = 22; x < 98; ++x) {
            const uint8_t* a = pxAt(px0, W, x, y);
            const uint8_t* b = pxAt(px1, W, x, y);
            if (a[0] != b[0] || a[1] != b[1] || a[2] != b[2]) ++fix_diff_px;
        }
    }
    const uint8_t* flow1 = pxAt(px1, W, 60, 110);
    CHECK_MSG(fix_diff_px == 0, "position: fixed element pixels must be invariant under scroll");
    CHECK_MSG(flow1[1] < 40, "scrolling down must move normal-flow #flow off-screen");

    dong_render_ctx_v2_destroy_target(ctx, rt);
    dong_render_ctx_v2_detach_view(ctx, view);
    dong_view_v2_destroy(view);
}

// ============================================================================
// Test 11: Multi-span IFC wrapping with mixed styles (Lavapipe)
// ============================================================================
void testMultiSpanIfcWrapping(DongRenderContextV2* ctx) {
    std::printf("  [11] Testing multi-span IFC wrapping across line breaks (Lavapipe)...\n");
    constexpr uint32_t W = 200, H = 160;
    DongView* view = dong_view_v2_create(W, H);
    CHECK(dong_render_ctx_v2_attach_view(ctx, view) == DONG_RESULT_OK);

    const char* html =
        "<!doctype html><html><head><style>"
        "html,body{margin:0;padding:8px;width:200px;height:160px;background:#000;font-family:sans-serif;}"
        "#wrap{width:140px;font-size:20px;line-height:1.3;}"
        ".r{color:#ff0000;}"
        ".g{color:#00ff00;}"
        ".b{color:#0088ff;}"
        "</style></head><body>"
        "<div id='wrap'>"
        "<span class='r'>RedAlpha </span>"
        "<span class='g'>GreenBetaGamma </span>"
        "<span class='b'>BlueDelta</span>"
        "</div></body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);

    DongRenderTargetV2 rt = dong_render_ctx_v2_create_target(ctx, W, H);
    const float clear_blk[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_blk, DONG_TRUE, nullptr) == DONG_RESULT_OK);

    DongNodeHandle wrap = DONG_NODE_HANDLE_INVALID;
    CHECK(dong_dom_query_id_str(view, sv("wrap"), &wrap) == DONG_RESULT_OK);
    const auto* wb = view->impl.absBoxFor(wrap);
    CHECK_MSG(wb && wb->valid && wb->h > 44.0f, "multi-span IFC container must wrap onto multiple lines");

    std::vector<uint8_t> px(static_cast<size_t>(W) * H * 4u, 0u);
    uint32_t rw = 0, rh = 0;
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px.data(), px.size(), &rw, &rh) == DONG_RESULT_OK);

    double red_y_sum = 0.0, green_y_sum = 0.0, blue_y_sum = 0.0;
    int red_cnt = 0, green_cnt = 0, blue_cnt = 0;
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            const uint8_t* p = pxAt(px, W, x, y);
            if (p[0] > 160 && p[1] < 60 && p[2] < 60) { red_y_sum += y; ++red_cnt; }
            else if (p[1] > 160 && p[0] < 60 && p[2] < 60) { green_y_sum += y; ++green_cnt; }
            else if (p[2] > 160 && p[0] < 60) { blue_y_sum += y; ++blue_cnt; }
        }
    }
    CHECK(red_cnt > 20 && green_cnt > 20 && blue_cnt > 20);
    const double red_cy = red_cnt ? (red_y_sum / red_cnt) : 0.0;
    const double blue_cy = blue_cnt ? (blue_y_sum / blue_cnt) : 0.0;
    CHECK_MSG(blue_cy > red_cy + 18.0, "blue span must wrap below red span across lines");
    std::printf("      multi-span px: red=%d (cy=%.1f) green=%d blue=%d (cy=%.1f) box_h=%.1f\n",
                red_cnt, red_cy, green_cnt, blue_cnt, blue_cy, wb ? wb->h : 0.0f);

    dong_render_ctx_v2_destroy_target(ctx, rt);
    dong_render_ctx_v2_detach_view(ctx, view);
    dong_view_v2_destroy(view);
}

// ============================================================================
// Test 12: Bidi RTL multi-line visual glyph ordering + right-aligned pixels
// ============================================================================
void testBidiRtlMultilineOrdering(DongRenderContextV2* ctx) {
    std::printf("  [12] Testing Bidi RTL multi-line visual glyph ordering (Lavapipe)...\n");
    using namespace dong::render;
    using namespace dong::render::slug;

    SlugTextSystemV2 text_sys;
    FontResolverV2 resolver(text_sys.registry());
    resolver.ensureSystemFontsScanned();

    // Probe Hebrew U+05D0 ('א') or Arabic U+0645 ('م').
    const uint32_t probe_cp = 0x05D0u;
    ResolvedFont rf = resolver.findFallbackForCodepoint(probe_cp, "sans-serif", 400, false);
    const FontHandle fh = rf.valid() ? text_sys.registerFontFile(rf.path, rf.face_index) : kInvalidFontHandle;
    if (fh == kInvalidFontHandle) {
        std::printf("      [SKIP] No Hebrew/RTL font installed on host\n");
        return;
    }

    // Two distinct RTL lines separated by spaces to wrap cleanly at max_width=130px.
    const std::string rtl_text =
        "\xD7\x90\xD7\x91\xD7\x92\xD7\x93 \xD7\x94\xD7\x95\xD7\x96\xD7\x97 "
        "\xD7\x98\xD7\x99\xD7\x9B\xD7\x9C \xD7\x9E\xD7\xA0\xD7\xA1\xD7\xA2";
    InlineSpanInput span{};
    span.style_run_id = 1;
    span.utf8_text = rtl_text;
    span.font_handle = fh;
    span.color_rgba8 = 0xFFFFFFFFu;
    span.font_size = 22.0f;

    ParagraphStyle ps{};
    ps.direction = TextDirectionMode::Rtl;
    ps.text_align = TextAlignMode::Right;
    ps.line_height = 1.3f;
    ps.base_font_size_px = 22.0f;

    ParagraphLayoutCache cache;
    const uint64_t h = hashParagraphInput(ps, &span, 1);
    const ParagraphLayout* lay = cache.getOrLayout(
        h, 130.0f, ps, &span, 1, &SlugTextSystemV2::textShaperCallback, &text_sys);
    CHECK(lay != nullptr && lay->lines.size() >= 2u);
    if (lay && lay->lines.size() >= 2u) {
        for (size_t li = 0; li < lay->lines.size(); ++li) {
            const auto& ln = lay->lines[li];
            CHECK(ln.run_count > 0u);
            // Collect glyphs on this line and check UAX #9 L2 reversal: higher cluster sits left of lower cluster.
            std::vector<std::pair<uint32_t, float>> cluster_x;
            for (uint32_t ri = 0; ri < ln.run_count; ++ri) {
                const auto& r = lay->positioned_runs[ln.run_offset + ri];
                for (uint32_t gi = 0; gi < r.glyph_count; ++gi) {
                    const auto& g = lay->positioned_glyphs[r.glyph_offset + gi];
                    cluster_x.push_back({g.cluster, g.x});
                }
            }
            CHECK(cluster_x.size() >= 2u);
            if (cluster_x.size() >= 2u) {
                std::sort(cluster_x.begin(), cluster_x.end(),
                          [](const auto& a, const auto& b) { return a.first < b.first; });
                CHECK_MSG(cluster_x.back().second < cluster_x.front().second,
                          "RTL line glyphs must run right-to-left (higher cluster x < lower cluster x)");
            }
        }
    }

    // Pixel verification via full HTML/CSS render with right-aligned RTL container.
    constexpr uint32_t W = 260, H = 120;
    DongView* view = dong_view_v2_create(W, H);
    CHECK(dong_render_ctx_v2_attach_view(ctx, view) == DONG_RESULT_OK);
    const std::string html =
        "<!doctype html><html><head><style>"
        "html,body{margin:0;padding:8px;width:260px;height:120px;background:#000;}"
        "#rtl{width:240px;direction:rtl;text-align:right;color:#fff;font-size:22px;font-family:sans-serif;}"
        "</style></head><body><div id='rtl'>\xD7\x90\xD7\x91\xD7\x92\xD7\x93</div></body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);

    DongRenderTargetV2 rt = dong_render_ctx_v2_create_target(ctx, W, H);
    const float clear_blk[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_blk, DONG_TRUE, nullptr) == DONG_RESULT_OK);
    std::vector<uint8_t> px(static_cast<size_t>(W) * H * 4u, 0u);
    uint32_t rw = 0, rh = 0;
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px.data(), px.size(), &rw, &rh) == DONG_RESULT_OK);
    int left_cov = 0, right_cov = 0;
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            if (pxAt(px, W, x, y)[0] > 100) {
                if (x < W / 2u) ++left_cov;
                else ++right_cov;
            }
        }
    }
    CHECK_MSG(right_cov > 30 && right_cov > left_cov, "RTL right-aligned text must render on right half");
    std::printf("      RTL lines=%zu left_cov=%d right_cov=%d\n",
                lay ? lay->lines.size() : 0u, left_cov, right_cov);

    dong_render_ctx_v2_destroy_target(ctx, rt);
    dong_render_ctx_v2_detach_view(ctx, view);
    dong_view_v2_destroy(view);
}

// ============================================================================
// Test 13: Variable font wght width & ink coverage delta (Lavapipe)
// ============================================================================
void testVariableFontWeightDelta(DongRenderContextV2* ctx) {
    std::printf("  [13] Testing variable font wght width/coverage delta (Lavapipe)...\n");
    using namespace dong::render;
    using namespace dong::render::slug;

    constexpr uint32_t kWghtTag = 0x77676874u; // 'wght'
    FontFaceRegistry reg;
    FontResolverV2 res(reg);
    res.ensureSystemFontsScanned();

    std::string vf_path;
    uint32_t vf_idx = 0;
    std::string vf_family;
    bool vf_is_mono = false;
    float wght_min = 300.0f, wght_max = 700.0f;

    const auto indexed = res.getIndexedFonts();
    for (int pass = 0; pass < 2 && vf_path.empty(); ++pass) {
        const bool require_proportional = (pass == 0);
        for (const auto& rec : indexed) {
            if (rec.path.empty()) continue;
            if (require_proportional && rec.is_monospace) continue;
            auto face = reg.getOrLoadFace(rec.path, rec.face_index);
            if (!face || !face->isVariable()) continue;
            for (const auto& ax : face->variationAxes()) {
                if (ax.tag == kWghtTag && ax.max_value > ax.min_value + 100.0f) {
                    vf_path = rec.path;
                    vf_idx = rec.face_index;
                    vf_family = rec.family;
                    vf_is_mono = rec.is_monospace;
                    wght_min = ax.min_value;
                    wght_max = ax.max_value;
                    break;
                }
            }
            if (!vf_path.empty()) break;
        }
    }

    if (vf_path.empty()) {
        std::printf("      [SKIP] No variable font with wght axis installed on host\n");
        return;
    }

    // Verify HarfBuzz variation outline/coverage delta using Slug + FontFaceRegistry.
    auto vf_face = reg.getOrLoadFace(vf_path, vf_idx);
    CHECK(vf_face != nullptr);
    uint32_t gid_h = 0;
    CHECK(FontFaceRegistry::getNominalGlyph(*vf_face, 'H', gid_h));
    FontVariationParams vp_light{wght_min, 100.0f, false, 48.0f};
    FontVariationParams vp_bold{wght_max, 100.0f, false, 48.0f};
    int32_t adv_light = 0, adv_bold = 0;
    CHECK(FontFaceRegistry::getGlyphAdvance(*vf_face, gid_h, adv_light, &vp_light));
    CHECK(FontFaceRegistry::getGlyphAdvance(*vf_face, gid_h, adv_bold, &vp_bold));
    std::vector<QuadraticBezier> c_light, c_bold;
    BBox b_light{}, b_bold{};
    CHECK(FontFaceRegistry::getGlyphOutline(*vf_face, gid_h, c_light, &b_light, &vp_light));
    CHECK(FontFaceRegistry::getGlyphOutline(*vf_face, gid_h, c_bold, &b_bold, &vp_bold));

    // Render light vs bold in HTML/CSS via Lavapipe and compare white-ink coverage pixels.
    constexpr uint32_t W = 380, H = 160;
    DongView* view = dong_view_v2_create(W, H);
    CHECK(dong_render_ctx_v2_attach_view(ctx, view) == DONG_RESULT_OK);
    char html[768];
    std::snprintf(
        html, sizeof(html),
        "<!doctype html><html><head><style>"
        "html,body{margin:0;padding:8px;width:380px;height:160px;background:#000;color:#fff;font-family:'%s';}"
        ".t{font-size:40px;line-height:1.2;}"
        "#light{font-weight:%d;}"
        "#bold{font-weight:%d;}"
        "</style></head><body>"
        "<div id='light' class='t'>HAMBURG</div>"
        "<div id='bold' class='t'>HAMBURG</div>"
        "</body></html>",
        vf_family.c_str(),
        static_cast<int>(wght_min),
        static_cast<int>(wght_max));
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);

    DongRenderTargetV2 rt = dong_render_ctx_v2_create_target(ctx, W, H);
    const float clear_blk[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_blk, DONG_TRUE, nullptr) == DONG_RESULT_OK);
    std::vector<uint8_t> px(static_cast<size_t>(W) * H * 4u, 0u);
    uint32_t rw = 0, rh = 0;
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px.data(), px.size(), &rw, &rh) == DONG_RESULT_OK);

    auto inkSum = [&](uint32_t y0, uint32_t y1) -> uint64_t {
        uint64_t s = 0;
        for (uint32_t y = y0; y < y1; ++y) {
            for (uint32_t x = 0; x < W; ++x) {
                s += pxAt(px, W, x, y)[0];
            }
        }
        return s;
    };
    const uint64_t light_ink = inkSum(8, 56);
    const uint64_t bold_ink = inkSum(56, 112);
    CHECK_MSG(bold_ink > light_ink, "bold variable font wght must produce greater ink coverage than light");
    bool curves_differ = (c_bold.size() != c_light.size());
    for (size_t i = 0; !curves_differ && i < c_bold.size(); ++i) {
        if (std::fabs(c_bold[i].p0.x - c_light[i].p0.x) > 1e-4f ||
            std::fabs(c_bold[i].p1.x - c_light[i].p1.x) > 1e-4f) {
            curves_differ = true;
        }
    }
    CHECK_MSG(curves_differ, "variable font wght outlines must differ between min and max weight");
    if (!vf_is_mono) {
        CHECK(adv_bold != adv_light || std::fabs((b_bold.max_x - b_bold.min_x) - (b_light.max_x - b_light.min_x)) > 1e-3f);
    }
    std::printf("      varfont '%s' mono=%d wght=[%.0f..%.0f] adv=(%d,%d) ink=(%llu,%llu)\n",
                vf_family.c_str(), vf_is_mono ? 1 : 0, wght_min, wght_max, adv_light, adv_bold,
                static_cast<unsigned long long>(light_ink),
                static_cast<unsigned long long>(bold_ink));

    dong_render_ctx_v2_destroy_target(ctx, rt);
    dong_render_ctx_v2_detach_view(ctx, view);
    dong_view_v2_destroy(view);
}

// ============================================================================
// Test 14: Dual-Kawase blur(16px) smoothness via HTML/CSS (Lavapipe)
// ============================================================================
void testDualKawaseBlur16Smoothness(DongRenderContextV2* ctx) {
    std::printf("  [14] Testing Dual-Kawase blur(16px) smoothness via HTML/CSS (Lavapipe)...\n");
    constexpr uint32_t W = 240, H = 200;
    DongView* view = dong_view_v2_create(W, H);
    CHECK(dong_render_ctx_v2_attach_view(ctx, view) == DONG_RESULT_OK);

    const char* html =
        "<!doctype html><html><head><style>"
        "html,body{margin:0;padding:0;width:240px;height:200px;background:#000;position:relative;}"
        ".bar{position:absolute;left:80px;top:40px;width:40px;height:120px;"
        "  background:#ffffff;filter:blur(16px);}"
        "</style></head><body><div class='bar'></div></body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);

    DongRenderTargetV2 rt = dong_render_ctx_v2_create_target(ctx, W, H);
    const float clear_blk[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(dong_render_ctx_v2_render_view(ctx, view, rt, clear_blk, DONG_TRUE, nullptr) == DONG_RESULT_OK);

    std::vector<uint8_t> px(static_cast<size_t>(W) * H * 4u, 0u);
    uint32_t rw = 0, rh = 0;
    CHECK(dong_render_ctx_v2_readback_rgba(ctx, rt, px.data(), px.size(), &rw, &rh) == DONG_RESULT_OK);

    const uint8_t ctr = pxAt(px, W, 100, 100)[0];
    const uint8_t tail16 = pxAt(px, W, 136, 100)[0]; // +16px past right edge x=120
    CHECK(ctr > 120u);
    CHECK_MSG(tail16 >= 8u, "Dual-Kawase blur(16px) must preserve smooth non-zero tail at +16px");
    uint8_t prev = ctr;
    int non_mono = 0;
    for (uint32_t x = 101; x <= 155; ++x) {
        const uint8_t cur = pxAt(px, W, x, 100)[0];
        if (cur > static_cast<uint8_t>(prev + 2u)) ++non_mono;
        prev = cur;
    }
    CHECK_MSG(non_mono == 0, "blur(16px) falloff must be monotonically non-increasing (zero ghosting)");
    std::printf("      blur16 ctr=%u tail16=%u non_mono=%d\n", ctr, tail16, non_mono);

    dong_render_ctx_v2_destroy_target(ctx, rt);
    dong_render_ctx_v2_detach_view(ctx, view);
    dong_view_v2_destroy(view);
}

// ============================================================================
// Test 15: 2-frames-in-flight single-submit GPU telemetry
// ============================================================================
void testSingleSubmitTwoFramesInFlight(DongRenderContextV2* ctx) {
    std::printf("  [15] Testing 2-frames-in-flight single-submit GPU stats (Lavapipe)...\n");
    auto* vk = static_cast<dong::gpu_backend::v2::VulkanOpsV2*>(dong_render_ctx_v2_get_vulkan_ops(ctx));
    CHECK(vk != nullptr);
    if (!vk) return;
    CHECK(vk->liveCounts().frames_in_flight_limit == 2u);

    constexpr uint32_t W = 256, H = 160;
    DongView* view = dong_view_v2_create(W, H);
    CHECK(dong_render_ctx_v2_attach_view(ctx, view) == DONG_RESULT_OK);
    const char* html =
        "<!doctype html><html><body style='margin:0;background:#1e293b;color:#f8fafc;padding:12px;'>"
        "<div style='width:200px;height:60px;background:linear-gradient(90deg,#ef4444,#3b82f6);border-radius:10px;'></div>"
        "<div style='margin-top:8px;font-size:18px;'>Single Submit</div>"
        "</body></html>";
    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);

    DongRenderTargetV2 rt_a = dong_render_ctx_v2_create_target(ctx, W, H);
    DongRenderTargetV2 rt_b = dong_render_ctx_v2_create_target(ctx, W, H);
    const float clear_bg[4] = {0.0f, 0.0f, 0.0f, 1.0f};

    DongRenderFrameStatsV2 st_a{}, st_b{};
    const uint64_t sub0 = vk->queueSubmitCount();
    CHECK(dong_render_ctx_v2_render_view(ctx, view, rt_a, clear_bg, DONG_TRUE, &st_a) == DONG_RESULT_OK);
    const uint64_t sub1 = vk->queueSubmitCount();
    CHECK_MSG(sub1 - sub0 == 1u, "frame A must execute in exactly 1 vkQueueSubmit");

    dong_view_v2_mark_dirty(view);
    CHECK(dong_render_ctx_v2_render_view(ctx, view, rt_b, clear_bg, DONG_TRUE, &st_b) == DONG_RESULT_OK);
    const uint64_t sub2 = vk->queueSubmitCount();
    CHECK_MSG(sub2 - sub1 == 1u, "back-to-back frame B must execute in exactly 1 vkQueueSubmit");
    CHECK(st_a.render_passes >= 1u && st_b.render_passes >= 1u);
    std::printf("      frames_in_flight=%u submits_A=%llu submits_B=%llu\n",
                vk->liveCounts().frames_in_flight_limit,
                static_cast<unsigned long long>(sub1 - sub0),
                static_cast<unsigned long long>(sub2 - sub1));

    dong_render_ctx_v2_destroy_target(ctx, rt_a);
    dong_render_ctx_v2_destroy_target(ctx, rt_b);
    dong_render_ctx_v2_detach_view(ctx, view);
    dong_view_v2_destroy(view);
}

} // namespace

int main() {
    std::printf("Running test_v2_restored_pillars...\n");

    DongRenderCtxVulkanConfigV2 cfg{};
    cfg.prefer_software_device = 0;
    cfg.enable_surface = 0;
    DongRenderContextV2* ctx = dong_render_ctx_v2_create_vulkan(&cfg);
    CHECK_MSG(ctx != nullptr, "Vulkan DongRenderContextV2 creation failed");

    if (ctx) {
        std::printf("  Vulkan device: %s\n", dong_render_ctx_v2_device_name(ctx));
        testRealMediaFoundationVideo(ctx);
        testSyntheticNv12AndMediaEvents(ctx);
        testCssAnimationsAndTransitions();
        testGpuEffectsAndFilters(ctx);
        testInteractiveControls();
        testTextCaretSelectionClipboard();
        testTableLayout();
        testLiveReloader();
        testNineSliceBorderImage(ctx);
        testPositionFixedScrollInvariance(ctx);
        testMultiSpanIfcWrapping(ctx);
        testBidiRtlMultilineOrdering(ctx);
        testVariableFontWeightDelta(ctx);
        testDualKawaseBlur16Smoothness(ctx);
        testSingleSubmitTwoFramesInFlight(ctx);
        dong_render_ctx_v2_destroy(ctx);
    }

    if (g_failures == 0) {
        std::printf("PASS: test_v2_restored_pillars (%d checks, 0 failures)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_v2_restored_pillars (%d/%d failures)\n", g_failures, g_checks);
    return 1;
}
