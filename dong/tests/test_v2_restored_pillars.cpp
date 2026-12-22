#include "../include/dong_platform.h"
#include "../include/dong_render_v2.h"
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
        dong_render_ctx_v2_destroy(ctx);
    }

    if (g_failures == 0) {
        std::printf("PASS: test_v2_restored_pillars (%d checks, 0 failures)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_v2_restored_pillars (%d/%d failures)\n", g_failures, g_checks);
    return 1;
}
