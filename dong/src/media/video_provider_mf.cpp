#include "video_provider_platform.hpp"

#if defined(_WIN32) && !defined(__wasm__)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <objbase.h>
#include <propvarutil.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>
#include <mferror.h>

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

// Local GUID constants (zero mfuuid.lib linker dependency).
static constexpr GUID kGuidMajorType =
    {0x48eba18e, 0xf8c9, 0x4687, {0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f}};
static constexpr GUID kGuidSubtype =
    {0xf7e34c9a, 0x42e8, 0x4714, {0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5}};
static constexpr GUID kGuidFrameSize =
    {0x1652c33d, 0xd6b2, 0x4012, {0xb8, 0x34, 0x72, 0x03, 0x08, 0x49, 0xa3, 0x7d}};
static constexpr GUID kGuidFrameRate =
    {0xc459a2e8, 0x3d2c, 0x4e44, {0xb1, 0x32, 0xfe, 0xe5, 0x15, 0x6c, 0x7b, 0xb0}};
static constexpr GUID kGuidYuvMatrix =
    {0x3e23d450, 0x2c75, 0x4d25, {0xa0, 0x0e, 0xb9, 0x16, 0x70, 0xd1, 0x23, 0x27}};
static constexpr GUID kGuidNominalRange =
    {0xc21b8ee5, 0xb956, 0x4071, {0x8d, 0xaf, 0x32, 0x5e, 0xdf, 0x5c, 0xab, 0x11}};
static constexpr GUID kGuidDefaultStride =
    {0x644b4e48, 0x1e02, 0x4516, {0xb0, 0xeb, 0xc0, 0x1c, 0xa9, 0xd4, 0x9a, 0xc6}};
static constexpr GUID kGuidGeometricAperture =
    {0x66758743, 0x7e5f, 0x400d, {0x98, 0x0a, 0xaa, 0x85, 0x96, 0xc8, 0x56, 0x96}};
static constexpr GUID kGuidMinDisplayAperture =
    {0xd7388766, 0x18fe, 0x48c6, {0xa1, 0x77, 0xee, 0x89, 0x48, 0x67, 0xc8, 0xc4}};
static constexpr GUID kGuidMediaTypeVideo =
    {0x73646976, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr GUID kGuidVideoFormatNV12 =
    {0x3231564e, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr GUID kGuidVideoFormatRGB32 =
    {0x00000016, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr GUID kGuidEnableVideoProc =
    {0xfb394f3d, 0xccf1, 0x42ee, {0xbb, 0xb3, 0xf9, 0xb8, 0x45, 0xd5, 0x68, 0x1d}};
static constexpr GUID kGuidPdDuration =
    {0x6c990d33, 0xbb8e, 0x477a, {0x85, 0x98, 0x0d, 0x5d, 0x96, 0xfc, 0xd8, 0x8a}};
static constexpr GUID kGuidIidIMF2DBuffer =
    {0x7dc9d5f9, 0x9ed9, 0x44ec, {0x9b, 0xbf, 0x06, 0x00, 0xbb, 0x58, 0x9f, 0xbb}};
static constexpr GUID kGuidIidIMF2DBuffer2 =
    {0x33ae5ea6, 0x4316, 0x436f, {0x8d, 0xdd, 0xd7, 0x3d, 0x22, 0xf8, 0x29, 0xec}};
static constexpr GUID kGuidNull =
    {0x00000000, 0x0000, 0x0000, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};

using PFN_MFStartup = HRESULT(WINAPI*)(ULONG, DWORD);
using PFN_MFShutdown = HRESULT(WINAPI*)(void);
using PFN_MFCreateAttributes = HRESULT(WINAPI*)(IMFAttributes**, UINT32);
using PFN_MFCreateMediaType = HRESULT(WINAPI*)(IMFMediaType**);
using PFN_MFCreateSourceReaderFromURL =
    HRESULT(WINAPI*)(LPCWSTR, IMFAttributes*, IMFSourceReader**);
using PFN_CoInitializeEx = HRESULT(WINAPI*)(LPVOID, DWORD);
using PFN_CoUninitialize = void(WINAPI*)(void);
using PFN_PropVariantClear = HRESULT(WINAPI*)(PROPVARIANT*);

struct MfRuntime {
    HMODULE mod_mfplat = nullptr;
    HMODULE mod_mfreadwrite = nullptr;
    HMODULE mod_ole32 = nullptr;

    PFN_MFStartup fn_MFStartup = nullptr;
    PFN_MFShutdown fn_MFShutdown = nullptr;
    PFN_MFCreateAttributes fn_MFCreateAttributes = nullptr;
    PFN_MFCreateMediaType fn_MFCreateMediaType = nullptr;
    PFN_MFCreateSourceReaderFromURL fn_MFCreateSourceReaderFromURL = nullptr;
    PFN_CoInitializeEx fn_CoInitializeEx = nullptr;
    PFN_CoUninitialize fn_CoUninitialize = nullptr;
    PFN_PropVariantClear fn_PropVariantClear = nullptr;

    bool available = false;

    MfRuntime() {
        mod_ole32 = LoadLibraryW(L"ole32.dll");
        mod_mfplat = LoadLibraryW(L"mfplat.dll");
        mod_mfreadwrite = LoadLibraryW(L"mfreadwrite.dll");
        if (!mod_ole32 || !mod_mfplat || !mod_mfreadwrite) {
            return;
        }
        fn_CoInitializeEx = reinterpret_cast<PFN_CoInitializeEx>(
            GetProcAddress(mod_ole32, "CoInitializeEx"));
        fn_CoUninitialize = reinterpret_cast<PFN_CoUninitialize>(
            GetProcAddress(mod_ole32, "CoUninitialize"));
        fn_PropVariantClear = reinterpret_cast<PFN_PropVariantClear>(
            GetProcAddress(mod_ole32, "PropVariantClear"));
        fn_MFStartup = reinterpret_cast<PFN_MFStartup>(
            GetProcAddress(mod_mfplat, "MFStartup"));
        fn_MFShutdown = reinterpret_cast<PFN_MFShutdown>(
            GetProcAddress(mod_mfplat, "MFShutdown"));
        fn_MFCreateAttributes = reinterpret_cast<PFN_MFCreateAttributes>(
            GetProcAddress(mod_mfplat, "MFCreateAttributes"));
        fn_MFCreateMediaType = reinterpret_cast<PFN_MFCreateMediaType>(
            GetProcAddress(mod_mfplat, "MFCreateMediaType"));
        fn_MFCreateSourceReaderFromURL = reinterpret_cast<PFN_MFCreateSourceReaderFromURL>(
            GetProcAddress(mod_mfreadwrite, "MFCreateSourceReaderFromURL"));

        if (!fn_CoInitializeEx || !fn_CoUninitialize || !fn_MFStartup ||
            !fn_MFShutdown || !fn_MFCreateAttributes || !fn_MFCreateMediaType ||
            !fn_MFCreateSourceReaderFromURL) {
            return;
        }

        // MF_VERSION = (0x0002 << 16) | 0x0070
        HRESULT hr = fn_MFStartup(0x00020070u, 0u);
        if (FAILED(hr)) {
            hr = fn_MFStartup(0x00010070u, 0u);
        }
        available = SUCCEEDED(hr);
    }

    ~MfRuntime() {
        if (available && fn_MFShutdown) {
            fn_MFShutdown();
        }
    }
};

MfRuntime& mfRuntime() {
    static MfRuntime rt;
    return rt;
}

std::wstring utf8ToWide(const char* utf8) {
    if (!utf8 || !utf8[0]) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out.data(), n);
    return out;
}

struct DecodedFrameSlot {
    uint32_t width = 0;
    uint32_t height = 0;
    DongVideoPlaneFormat format = DONG_VIDEO_FORMAT_UNKNOWN;
    DongVideoColorSpace color_space = DONG_VIDEO_COLOR_SPACE_BT709;
    DongVideoColorRange color_range = DONG_VIDEO_COLOR_RANGE_LIMITED;
    uint64_t pts_us = 0;
    uint64_t duration_us = 0;
    uint64_t epoch = 0;
    uint32_t plane_count = 0;
    uint32_t plane_stride[DONG_VIDEO_MAX_PLANES]{};
    uint32_t plane_w[DONG_VIDEO_MAX_PLANES]{};
    uint32_t plane_h[DONG_VIDEO_MAX_PLANES]{};
    std::vector<uint8_t> plane_buf[DONG_VIDEO_MAX_PLANES];
};

struct MfDecoder {
    std::wstring url_wide;
    std::mutex mutex;
    std::condition_variable cv_worker;
    std::condition_variable cv_init;

    bool init_done = false;
    bool init_ok = false;
    bool stop = false;
    bool paused = false;
    bool looping = false;
    bool eof_reached = false;
    bool has_pending_seek = false;
    uint64_t pending_seek_us = 0;

    DongVideoStreamInfo info{};
    DongVideoStats stats{};

    static constexpr size_t kMaxQueuedFrames = 12u;
    std::deque<std::unique_ptr<DecodedFrameSlot>> queue;
    std::vector<std::unique_ptr<DecodedFrameSlot>> free_slots;
    std::vector<std::unique_ptr<DecodedFrameSlot>> checked_out;
    uint64_t last_delivered_pts_us = 0;
    uint64_t worker_epoch = 0;
    uint64_t consumer_epoch = 0;
    bool delivered_any = false;
    std::atomic<uint64_t> target_pts_hint_us{0};

    std::thread worker;

    std::unique_ptr<DecodedFrameSlot> borrowSlotLocked() {
        if (!free_slots.empty()) {
            auto s = std::move(free_slots.back());
            free_slots.pop_back();
            return s;
        }
        return std::make_unique<DecodedFrameSlot>();
    }

    void workerMain() {
        auto& rt = mfRuntime();
        const HRESULT hr_co = rt.fn_CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool co_inited = SUCCEEDED(hr_co);

        IMFSourceReader* reader = nullptr;
        IMFAttributes* attrs = nullptr;
        IMFMediaType* req_type = nullptr;
        IMFMediaType* cur_type = nullptr;
        DongVideoPlaneFormat active_fmt = DONG_VIDEO_FORMAT_NV12;
        uint32_t coded_width = 0;
        uint32_t coded_height = 0;
        uint32_t crop_x = 0;
        uint32_t crop_y = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        int32_t default_stride = 0;
        uint32_t fps_num = 30;
        uint32_t fps_den = 1;
        uint64_t duration_us = 0;
        DongVideoColorSpace color_space = DONG_VIDEO_COLOR_SPACE_BT709;
        DongVideoColorRange color_range = DONG_VIDEO_COLOR_RANGE_LIMITED;

        auto cleanupCom = [&]() {
            if (cur_type) { cur_type->Release(); cur_type = nullptr; }
            if (req_type) { req_type->Release(); req_type = nullptr; }
            if (attrs) { attrs->Release(); attrs = nullptr; }
            if (reader) { reader->Release(); reader = nullptr; }
            if (co_inited) { rt.fn_CoUninitialize(); }
        };

        auto failInit = [&]() {
            {
                std::lock_guard<std::mutex> lock(mutex);
                init_ok = false;
                init_done = true;
            }
            cv_init.notify_all();
            cleanupCom();
        };

        if (FAILED(rt.fn_MFCreateAttributes(&attrs, 1u)) || !attrs) {
            failInit();
            return;
        }
        attrs->SetUINT32(kGuidEnableVideoProc, TRUE);

        if (FAILED(rt.fn_MFCreateSourceReaderFromURL(url_wide.c_str(), attrs, &reader)) || !reader) {
            failInit();
            return;
        }
        attrs->Release();
        attrs = nullptr;

        // Deselect all streams except first video stream.
        reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
        reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);

        // Request NV12 planar output first (native H.264/HEVC output), fallback to RGB32 (BGRA8).
        auto tryConfigureFormat = [&](const GUID& subtype, DongVideoPlaneFormat fmt) -> bool {
            if (req_type) { req_type->Release(); req_type = nullptr; }
            if (FAILED(rt.fn_MFCreateMediaType(&req_type)) || !req_type) return false;
            req_type->SetGUID(kGuidMajorType, kGuidMediaTypeVideo);
            req_type->SetGUID(kGuidSubtype, subtype);
            HRESULT hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, req_type);
            req_type->Release();
            req_type = nullptr;
            if (SUCCEEDED(hr)) {
                active_fmt = fmt;
                return true;
            }
            return false;
        };

        if (!tryConfigureFormat(kGuidVideoFormatNV12, DONG_VIDEO_FORMAT_NV12) &&
            !tryConfigureFormat(kGuidVideoFormatRGB32, DONG_VIDEO_FORMAT_BGRA8)) {
            failInit();
            return;
        }

        auto refreshMediaType = [&]() -> bool {
            if (cur_type) { cur_type->Release(); cur_type = nullptr; }
            if (FAILED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur_type)) || !cur_type) {
                return false;
            }
            UINT64 sz = 0;
            if (SUCCEEDED(cur_type->GetUINT64(kGuidFrameSize, &sz))) {
                coded_width = static_cast<uint32_t>(sz >> 32u);
                coded_height = static_cast<uint32_t>(sz & 0xFFFFFFFFu);
            }
            crop_x = 0u;
            crop_y = 0u;
            width = coded_width;
            height = coded_height;

            auto tryApplyAperture = [&](IMFMediaType* mt) -> bool {
                if (!mt || coded_width == 0u || coded_height == 0u) return false;
                MFVideoArea area{};
                UINT32 blob_sz = 0;
                HRESULT hr_ap = mt->GetBlob(
                    kGuidMinDisplayAperture, reinterpret_cast<UINT8*>(&area), sizeof(area), &blob_sz);
                if (FAILED(hr_ap) || blob_sz != sizeof(MFVideoArea)) {
                    blob_sz = 0;
                    hr_ap = mt->GetBlob(
                        kGuidGeometricAperture, reinterpret_cast<UINT8*>(&area), sizeof(area), &blob_sz);
                }
                if (SUCCEEDED(hr_ap) && blob_sz == sizeof(MFVideoArea) &&
                    area.Area.cx > 0 && area.Area.cy > 0) {
                    uint32_t cx = (area.OffsetX.value > 0) ? static_cast<uint32_t>(area.OffsetX.value) : 0u;
                    uint32_t cy = (area.OffsetY.value > 0) ? static_cast<uint32_t>(area.OffsetY.value) : 0u;
                    if (active_fmt == DONG_VIDEO_FORMAT_NV12) {
                        cx &= ~1u;
                        cy &= ~1u;
                    }
                    if (cx < coded_width && cy < coded_height) {
                        const uint32_t vw = std::min(static_cast<uint32_t>(area.Area.cx), coded_width - cx);
                        const uint32_t vh = std::min(static_cast<uint32_t>(area.Area.cy), coded_height - cy);
                        if (vw > 0u && vh > 0u) {
                            crop_x = cx;
                            crop_y = cy;
                            width = vw;
                            height = vh;
                            return true;
                        }
                    }
                }
                return false;
            };

            if (!tryApplyAperture(cur_type)) {
                IMFMediaType* native_type = nullptr;
                if (SUCCEEDED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0u, &native_type)) &&
                    native_type) {
                    if (!tryApplyAperture(native_type)) {
                        UINT64 nsz = 0;
                        if (SUCCEEDED(native_type->GetUINT64(kGuidFrameSize, &nsz))) {
                            const uint32_t nw = static_cast<uint32_t>(nsz >> 32u);
                            const uint32_t nh = static_cast<uint32_t>(nsz & 0xFFFFFFFFu);
                            if (nw > 0u && nh > 0u && nw <= coded_width && nh <= coded_height) {
                                width = nw;
                                height = nh;
                            }
                        }
                    }
                    native_type->Release();
                }
            }

            UINT64 fr = 0;
            if (SUCCEEDED(cur_type->GetUINT64(kGuidFrameRate, &fr))) {
                const uint32_t num = static_cast<uint32_t>(fr >> 32u);
                const uint32_t den = static_cast<uint32_t>(fr & 0xFFFFFFFFu);
                if (num > 0u && den > 0u) {
                    fps_num = num;
                    fps_den = den;
                }
            }
            UINT32 stride_u32 = 0;
            if (SUCCEEDED(cur_type->GetUINT32(kGuidDefaultStride, &stride_u32))) {
                default_stride = static_cast<int32_t>(stride_u32);
            } else {
                default_stride = (active_fmt == DONG_VIDEO_FORMAT_NV12)
                                     ? static_cast<int32_t>(coded_width)
                                     : static_cast<int32_t>(coded_width * 4u);
            }
            UINT32 yuv_mtx = 0;
            if (SUCCEEDED(cur_type->GetUINT32(kGuidYuvMatrix, &yuv_mtx))) {
                if (yuv_mtx == 2u) color_space = DONG_VIDEO_COLOR_SPACE_BT601;
                else if (yuv_mtx == 1u) color_space = DONG_VIDEO_COLOR_SPACE_BT709;
            } else {
                color_space = (height >= 720u) ? DONG_VIDEO_COLOR_SPACE_BT709 : DONG_VIDEO_COLOR_SPACE_BT601;
            }
            UINT32 nom_range = 0;
            if (SUCCEEDED(cur_type->GetUINT32(kGuidNominalRange, &nom_range))) {
                color_range = (nom_range == 1u) ? DONG_VIDEO_COLOR_RANGE_FULL
                                                : DONG_VIDEO_COLOR_RANGE_LIMITED;
            } else {
                color_range = (active_fmt == DONG_VIDEO_FORMAT_BGRA8)
                                  ? DONG_VIDEO_COLOR_RANGE_FULL
                                  : DONG_VIDEO_COLOR_RANGE_LIMITED;
            }
            return width > 0u && height > 0u;
        };

        if (!refreshMediaType()) {
            failInit();
            return;
        }

        PROPVARIANT dur_var;
        PropVariantInit(&dur_var);
        if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, kGuidPdDuration, &dur_var))) {
            if (dur_var.vt == VT_UI8) {
                duration_us = static_cast<uint64_t>(dur_var.uhVal.QuadPart) / 10ULL;
            } else if (dur_var.vt == VT_I8 && dur_var.hVal.QuadPart > 0) {
                duration_us = static_cast<uint64_t>(dur_var.hVal.QuadPart) / 10ULL;
            }
        }
        if (rt.fn_PropVariantClear) rt.fn_PropVariantClear(&dur_var);

        {
            std::lock_guard<std::mutex> lock(mutex);
            info.width = width;
            info.height = height;
            info.fps_num = fps_num;
            info.fps_den = fps_den;
            info.duration_us = duration_us;
            info.format = active_fmt;
            info.color_space = color_space;
            info.color_range = color_range;
            info.flags = 0u;
            init_ok = true;
            init_done = true;
        }
        cv_init.notify_all();

        // Decode loop: keep up to kMaxQueuedFrames ready so UI thread never blocks on decode.
        uint64_t cur_epoch = 0;
        while (true) {
            bool do_seek = false;
            uint64_t seek_us = 0;
            bool do_loop = false;

            {
                std::unique_lock<std::mutex> lock(mutex);
                cv_worker.wait(lock, [&]() {
                    return stop || has_pending_seek ||
                           (!eof_reached && queue.size() < kMaxQueuedFrames);
                });
                if (stop) break;
                if (has_pending_seek) {
                    do_seek = true;
                    seek_us = pending_seek_us;
                    has_pending_seek = false;
                    eof_reached = false;
                    while (!queue.empty()) {
                        free_slots.push_back(std::move(queue.front()));
                        queue.pop_front();
                    }
                    cur_epoch = ++worker_epoch;
                }
                do_loop = looping;
            }

            if (do_seek) {
                PROPVARIANT pos;
                PropVariantInit(&pos);
                pos.vt = VT_I8;
                pos.hVal.QuadPart = static_cast<LONGLONG>(seek_us * 10ULL);
                (void)reader->SetCurrentPosition(kGuidNull, pos);
                if (rt.fn_PropVariantClear) rt.fn_PropVariantClear(&pos);
                continue;
            }

            DWORD stream_idx = 0;
            DWORD flags = 0;
            LONGLONG ts_100ns = 0;
            IMFSample* sample = nullptr;
            const HRESULT hr = reader->ReadSample(
                MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0u,
                &stream_idx, &flags, &ts_100ns, &sample);

            if (FAILED(hr)) {
                if (sample) sample->Release();
                std::lock_guard<std::mutex> lock(mutex);
                eof_reached = true;
                continue;
            }

            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                if (refreshMediaType()) {
                    std::lock_guard<std::mutex> lock(mutex);
                    info.width = width;
                    info.height = height;
                    info.fps_num = fps_num;
                    info.fps_den = fps_den;
                    info.color_space = color_space;
                    info.color_range = color_range;
                }
            }

            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                if (sample) sample->Release();
                bool loop_now = false;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    loop_now = looping;
                    if (!loop_now) {
                        eof_reached = true;
                    }
                }
                if (loop_now || do_loop) {
                    PROPVARIANT pos;
                    PropVariantInit(&pos);
                    pos.vt = VT_I8;
                    pos.hVal.QuadPart = 0;
                    if (FAILED(reader->SetCurrentPosition(kGuidNull, pos))) {
                        std::lock_guard<std::mutex> lock(mutex);
                        eof_reached = true;
                    } else {
                        std::lock_guard<std::mutex> lock(mutex);
                        cur_epoch = ++worker_epoch;
                    }
                    if (rt.fn_PropVariantClear) rt.fn_PropVariantClear(&pos);
                }
                continue;
            }

            if (!sample) {
                continue;
            }

            // Fast-skip NV12 buffer copy for frames already strictly behind the active playback clock,
            // keeping CPU/memory bandwidth lean under low-FPS rendering while never dropping frame 0 or tail frames.
            const uint64_t sample_pts_us = (ts_100ns > 0) ? static_cast<uint64_t>(ts_100ns) / 10ULL : 0ULL;
            const uint64_t hint_pts_us = target_pts_hint_us.load(std::memory_order_relaxed);
            if (hint_pts_us > 0ULL && sample_pts_us + 70000ULL < hint_pts_us &&
                (duration_us == 0ULL || sample_pts_us + 150000ULL < duration_us)) {
                bool can_skip = false;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (delivered_any && !has_pending_seek && cur_epoch == consumer_epoch) {
                        can_skip = true;
                        stats.dropped_frames++;
                    }
                }
                if (can_skip) {
                    sample->Release();
                    continue;
                }
            }

            IMFMediaBuffer* buf = nullptr;
            if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || !buf) {
                sample->Release();
                continue;
            }

            LONGLONG sample_dur_100ns = 0;
            (void)sample->GetSampleDuration(&sample_dur_100ns);

            BYTE* src_ptr = nullptr;
            BYTE* buf_start = nullptr;
            LONG src_pitch = 0;
            DWORD max_len = 0;
            DWORD cur_len = 0;
            IMF2DBuffer2* buf2d2 = nullptr;
            IMF2DBuffer* buf2d = nullptr;
            bool locked_2d2 = false;
            bool locked_2d = false;
            bool locked_1d = false;

            if (SUCCEEDED(buf->QueryInterface(kGuidIidIMF2DBuffer2, reinterpret_cast<void**>(&buf2d2))) && buf2d2) {
                if (SUCCEEDED(buf2d2->Lock2DSize(MF2DBuffer_LockFlags_Read, &src_ptr, &src_pitch, &buf_start, &cur_len)) &&
                    src_ptr) {
                    locked_2d2 = true;
                } else {
                    buf2d2->Release();
                    buf2d2 = nullptr;
                }
            }
            if (!locked_2d2) {
                if (SUCCEEDED(buf->QueryInterface(kGuidIidIMF2DBuffer, reinterpret_cast<void**>(&buf2d))) && buf2d) {
                    if (SUCCEEDED(buf2d->Lock2D(&src_ptr, &src_pitch)) && src_ptr) {
                        locked_2d = true;
                        (void)buf->GetCurrentLength(&cur_len);
                    } else {
                        buf2d->Release();
                        buf2d = nullptr;
                    }
                }
            }
            if (!locked_2d2 && !locked_2d) {
                if (SUCCEEDED(buf->Lock(&src_ptr, &max_len, &cur_len)) && src_ptr) {
                    locked_1d = true;
                    src_pitch = (default_stride != 0)
                                    ? default_stride
                                    : static_cast<LONG>(active_fmt == DONG_VIDEO_FORMAT_NV12 ? coded_width : coded_width * 4u);
                }
            }

            if ((locked_2d2 || locked_2d || locked_1d) && src_ptr && width > 0u && height > 0u) {
                std::unique_ptr<DecodedFrameSlot> slot;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    slot = borrowSlotLocked();
                }

                slot->width = width;
                slot->height = height;
                slot->format = active_fmt;
                slot->color_space = color_space;
                slot->color_range = color_range;
                slot->pts_us = (ts_100ns > 0) ? static_cast<uint64_t>(ts_100ns) / 10ULL : 0ULL;
                slot->duration_us = (sample_dur_100ns > 0)
                                        ? static_cast<uint64_t>(sample_dur_100ns) / 10ULL
                                        : (fps_num > 0u ? (1000000ULL * fps_den / fps_num) : 33333ULL);

                if (active_fmt == DONG_VIDEO_FORMAT_NV12) {
                    const uint32_t y_stride = width;
                    const uint32_t uv_h = (height + 1u) / 2u;
                    const uint32_t uv_w = (width + 1u) / 2u;
                    const uint32_t uv_row_bytes = uv_w * 2u;

                    slot->plane_count = 2u;
                    slot->plane_w[0] = width;
                    slot->plane_h[0] = height;
                    slot->plane_stride[0] = y_stride;
                    slot->plane_buf[0].resize(static_cast<size_t>(y_stride) * height);

                    slot->plane_w[1] = uv_w;
                    slot->plane_h[1] = uv_h;
                    slot->plane_stride[1] = uv_row_bytes;
                    slot->plane_buf[1].resize(static_cast<size_t>(uv_row_bytes) * uv_h);

                    const int64_t abs_pitch = (src_pitch >= 0) ? static_cast<int64_t>(src_pitch)
                                                               : -static_cast<int64_t>(src_pitch);
                    const uint8_t* y_src = src_ptr +
                                           static_cast<size_t>(crop_y) * static_cast<size_t>(abs_pitch) +
                                           static_cast<size_t>(crop_x);
                    for (uint32_t row = 0; row < height; ++row) {
                        std::memcpy(slot->plane_buf[0].data() + static_cast<size_t>(row) * y_stride,
                                    y_src + static_cast<size_t>(row) * static_cast<size_t>(abs_pitch),
                                    y_stride);
                    }

                    // In MF NV12 buffers, UV plane follows the full coded luma surface (coded_height rows,
                    // or 16-row macroblock-aligned height when buffer length explicitly reflects padding).
                    size_t plane_rows = static_cast<size_t>(coded_height > 0u ? coded_height : height);
                    if (cur_len > 0u && abs_pitch > 0) {
                        const size_t total_rows = static_cast<size_t>(cur_len) / static_cast<size_t>(abs_pitch);
                        const size_t expected_coded_rows = plane_rows + ((plane_rows + 1u) / 2u);
                        if (total_rows > expected_coded_rows) {
                            const size_t aligned_h = (plane_rows + 15u) & ~size_t(15u);
                            if (total_rows == aligned_h + ((aligned_h + 1u) / 2u)) {
                                plane_rows = aligned_h;
                            }
                        }
                    }
                    const size_t uv_offset = plane_rows * static_cast<size_t>(abs_pitch) +
                                             static_cast<size_t>(crop_y / 2u) * static_cast<size_t>(abs_pitch) +
                                             static_cast<size_t>(crop_x & ~1u);
                    const uint8_t* uv_src = src_ptr + uv_offset;
                    for (uint32_t row = 0; row < uv_h; ++row) {
                        std::memcpy(slot->plane_buf[1].data() + static_cast<size_t>(row) * uv_row_bytes,
                                    uv_src + static_cast<size_t>(row) * static_cast<size_t>(abs_pitch),
                                    uv_row_bytes);
                    }
                } else {
                    // RGB32 (BGRA8, alpha forced to 255 since MF RGB32 leaves alpha undefined/0).
                    const uint32_t dst_stride = width * 4u;
                    slot->plane_count = 1u;
                    slot->plane_w[0] = width;
                    slot->plane_h[0] = height;
                    slot->plane_stride[0] = dst_stride;
                    slot->plane_buf[0].resize(static_cast<size_t>(dst_stride) * height);

                    const bool bottom_up = (src_pitch < 0);
                    const int64_t abs_pitch = bottom_up ? -static_cast<int64_t>(src_pitch)
                                                        : static_cast<int64_t>(src_pitch);
                    for (uint32_t row = 0; row < height; ++row) {
                        const size_t src_row = static_cast<size_t>(crop_y + row);
                        const uint8_t* srow = (bottom_up
                                                   ? (src_ptr + static_cast<int64_t>(src_row) * src_pitch)
                                                   : (src_ptr + src_row * static_cast<size_t>(abs_pitch))) +
                                              static_cast<size_t>(crop_x) * 4u;
                        uint8_t* drow = slot->plane_buf[0].data() + static_cast<size_t>(row) * dst_stride;
                        for (uint32_t x = 0; x < width; ++x) {
                            drow[x * 4u + 0u] = srow[x * 4u + 0u];
                            drow[x * 4u + 1u] = srow[x * 4u + 1u];
                            drow[x * 4u + 2u] = srow[x * 4u + 2u];
                            drow[x * 4u + 3u] = 255u;
                        }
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

            if (locked_2d2 && buf2d2) {
                buf2d2->Unlock2D();
                buf2d2->Release();
            } else if (locked_2d && buf2d) {
                buf2d->Unlock2D();
                buf2d->Release();
            } else if (locked_1d) {
                buf->Unlock();
            }
            buf->Release();
            sample->Release();
        }

        cleanupCom();
    }
};

DongVideoResult mfOpen(void* /*ctx*/, const char* uri, DongVideoDecoder** out_decoder) {
    if (!uri || !uri[0] || !out_decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    *out_decoder = nullptr;
    if (!mfRuntime().available) return DONG_VIDEO_ERR_UNSUPPORTED;

    auto* dec = new MfDecoder();
    dec->url_wide = utf8ToWide(uri);
    if (dec->url_wide.empty()) {
        delete dec;
        return DONG_VIDEO_ERR_INVALID_ARG;
    }

    dec->worker = std::thread(&MfDecoder::workerMain, dec);

    {
        std::unique_lock<std::mutex> lock(dec->mutex);
        dec->cv_init.wait(lock, [&]() { return dec->init_done; });
        if (!dec->init_ok) {
            dec->stop = true;
            lock.unlock();
            dec->cv_worker.notify_all();
            if (dec->worker.joinable()) dec->worker.join();
            delete dec;
            return DONG_VIDEO_ERR_IO;
        }
    }

    *out_decoder = reinterpret_cast<DongVideoDecoder*>(dec);
    return DONG_VIDEO_OK;
}

void mfClose(DongVideoDecoder* decoder) {
    if (!decoder) return;
    auto* dec = reinterpret_cast<MfDecoder*>(decoder);
    {
        std::lock_guard<std::mutex> lock(dec->mutex);
        dec->stop = true;
    }
    dec->cv_worker.notify_all();
    if (dec->worker.joinable()) {
        dec->worker.join();
    }
    delete dec;
}

DongVideoResult mfGetInfo(const DongVideoDecoder* decoder, DongVideoStreamInfo* out_info) {
    if (!decoder || !out_info) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<MfDecoder*>(reinterpret_cast<const MfDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_info = dec->info;
    return DONG_VIDEO_OK;
}

DongVideoResult mfAcquireFrame(DongVideoDecoder* decoder,
                               uint64_t target_pts_us,
                               DongVideoFrameDesc* out_frame) {
    if (!decoder || !out_frame) return DONG_VIDEO_ERR_INVALID_ARG;
    std::memset(out_frame, 0, sizeof(*out_frame));

    auto* dec = reinterpret_cast<MfDecoder*>(decoder);
    dec->target_pts_hint_us.store(target_pts_us, std::memory_order_relaxed);
    std::unique_lock<std::mutex> lock(dec->mutex);

    if (dec->has_pending_seek) {
        lock.unlock();
        dec->cv_worker.notify_one();
        return DONG_VIDEO_WOULD_BLOCK;
    }

    if (dec->queue.empty()) {
        if (dec->eof_reached && !dec->looping) {
            return DONG_VIDEO_EOF;
        }
        lock.unlock();
        dec->cv_worker.notify_one();
        return DONG_VIDEO_WOULD_BLOCK;
    }

    std::unique_ptr<DecodedFrameSlot> chosen;
    if (!dec->delivered_any) {
        dec->consumer_epoch = dec->queue.front()->epoch;
        while (!dec->queue.empty() && dec->queue.front()->epoch == dec->consumer_epoch) {
            if (chosen && dec->queue.front()->pts_us > target_pts_us) {
                break;
            }
            if (chosen) {
                dec->stats.dropped_frames++;
                dec->free_slots.push_back(std::move(chosen));
            }
            chosen = std::move(dec->queue.front());
            dec->queue.pop_front();
        }
        dec->delivered_any = (chosen != nullptr);
    } else {
        // Detect playback clock wrapping back to loop start.
        const bool clock_wrapped =
            dec->looping && (target_pts_us + 250000ULL < dec->last_delivered_pts_us);

        if (clock_wrapped) {
            while (!dec->queue.empty() && dec->queue.front()->epoch <= dec->consumer_epoch) {
                dec->free_slots.push_back(std::move(dec->queue.front()));
                dec->queue.pop_front();
            }
            if (!dec->queue.empty()) {
                // Worker already reached EOF and queued the wrapped loop's frames: switch epochs seamlessly.
                dec->consumer_epoch = dec->queue.front()->epoch;
                dec->last_delivered_pts_us = 0ULL;
            } else {
                // Playback clock wrapped ahead of decoder EOF: seek decoder directly to the new loop start.
                dec->has_pending_seek = true;
                dec->pending_seek_us = (target_pts_us < 100000ULL) ? 0ULL : target_pts_us;
                dec->eof_reached = false;
                dec->delivered_any = false;
                dec->last_delivered_pts_us = dec->pending_seek_us;
                lock.unlock();
                dec->cv_worker.notify_one();
                return DONG_VIDEO_WOULD_BLOCK;
            }
        }

        // Discard any stale pre-epoch frames.
        while (!dec->queue.empty() && dec->queue.front()->epoch < dec->consumer_epoch) {
            dec->free_slots.push_back(std::move(dec->queue.front()));
            dec->queue.pop_front();
        }
        if (dec->queue.empty()) {
            lock.unlock();
            dec->cv_worker.notify_one();
            return DONG_VIDEO_WOULD_BLOCK;
        }

        const uint64_t front_epoch = dec->queue.front()->epoch;
        const uint64_t front_pts = dec->queue.front()->pts_us;

        if (front_epoch > dec->consumer_epoch) {
            // Worker wrapped ahead of playback clock (e.g., video track ended slightly before container duration).
            if (target_pts_us > front_pts + 250000ULL) {
                return DONG_VIDEO_WOULD_BLOCK;
            }
            dec->consumer_epoch = front_epoch;
            dec->last_delivered_pts_us = 0ULL;
        } else if (front_pts > target_pts_us + 500000ULL && dec->looping) {
            // Defensive recovery if decoder ever gets far ahead of a looping clock.
            while (!dec->queue.empty()) {
                dec->free_slots.push_back(std::move(dec->queue.front()));
                dec->queue.pop_front();
            }
            dec->has_pending_seek = true;
            dec->pending_seek_us = (target_pts_us < 100000ULL) ? 0ULL : target_pts_us;
            dec->eof_reached = false;
            dec->delivered_any = false;
            dec->last_delivered_pts_us = dec->pending_seek_us;
            lock.unlock();
            dec->cv_worker.notify_one();
            return DONG_VIDEO_WOULD_BLOCK;
        } else if (front_pts > target_pts_us + 4000ULL) {
            return DONG_VIDEO_WOULD_BLOCK;
        }

        while (!dec->queue.empty() && dec->queue.front()->epoch == dec->consumer_epoch) {
            const uint64_t cand_pts = dec->queue.front()->pts_us;
            if (chosen && cand_pts > target_pts_us) {
                break;
            }
            if (chosen) {
                dec->stats.dropped_frames++;
                dec->free_slots.push_back(std::move(chosen));
            }
            chosen = std::move(dec->queue.front());
            dec->queue.pop_front();
        }
    }

    if (!chosen) {
        return DONG_VIDEO_WOULD_BLOCK;
    }

    dec->last_delivered_pts_us = chosen->pts_us;
    out_frame->width = chosen->width;
    out_frame->height = chosen->height;
    out_frame->format = chosen->format;
    out_frame->color_space = chosen->color_space;
    out_frame->color_range = chosen->color_range;
    out_frame->flags = DONG_VIDEO_FRAME_FLAG_NONE;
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

void mfReleaseFrame(DongVideoDecoder* decoder, const DongVideoFrameDesc* frame) {
    if (!decoder || !frame || !frame->frame_token) return;
    auto* dec = reinterpret_cast<MfDecoder*>(decoder);
    std::lock_guard<std::mutex> lock(dec->mutex);
    for (size_t i = 0; i < dec->checked_out.size(); ++i) {
        if (dec->checked_out[i].get() == frame->frame_token) {
            dec->free_slots.push_back(std::move(dec->checked_out[i]));
            dec->checked_out.erase(dec->checked_out.begin() + static_cast<ptrdiff_t>(i));
            return;
        }
    }
}

DongVideoResult mfSeek(DongVideoDecoder* decoder, uint64_t pts_us) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = reinterpret_cast<MfDecoder*>(decoder);
    dec->target_pts_hint_us.store(pts_us, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(dec->mutex);
        while (!dec->queue.empty()) {
            dec->free_slots.push_back(std::move(dec->queue.front()));
            dec->queue.pop_front();
        }
        dec->has_pending_seek = true;
        dec->pending_seek_us = pts_us;
        dec->eof_reached = false;
        dec->delivered_any = false;
        dec->last_delivered_pts_us = pts_us;
    }
    dec->cv_worker.notify_one();
    return DONG_VIDEO_OK;
}

DongVideoResult mfSetLooping(DongVideoDecoder* decoder, uint32_t loop) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = reinterpret_cast<MfDecoder*>(decoder);
    {
        std::lock_guard<std::mutex> lock(dec->mutex);
        dec->looping = (loop != 0u);
    }
    dec->cv_worker.notify_one();
    return DONG_VIDEO_OK;
}

void mfSetPaused(DongVideoDecoder* decoder, uint32_t paused) {
    if (!decoder) return;
    auto* dec = reinterpret_cast<MfDecoder*>(decoder);
    std::lock_guard<std::mutex> lock(dec->mutex);
    dec->paused = (paused != 0u);
}

DongVideoResult mfGetStats(const DongVideoDecoder* decoder, DongVideoStats* out_stats) {
    if (!decoder || !out_stats) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<MfDecoder*>(reinterpret_cast<const MfDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_stats = dec->stats;
    return DONG_VIDEO_OK;
}

const DongVideoDecoderVTable kMfVTable = {
    DONG_VIDEO_PROVIDER_API_VERSION,
    static_cast<uint32_t>(sizeof(DongVideoDecoderVTable)),
    (1u << DONG_VIDEO_FORMAT_NV12) | (1u << DONG_VIDEO_FORMAT_BGRA8),
    DONG_VIDEO_CAP_HARDWARE | DONG_VIDEO_CAP_YUV_PLANES |
        DONG_VIDEO_CAP_SEEK | DONG_VIDEO_CAP_LOOP,
    "mediafoundation",
    &mfOpen,
    nullptr,
    &mfClose,
    &mfGetInfo,
    &mfAcquireFrame,
    &mfReleaseFrame,
    &mfSeek,
    &mfSetLooping,
    &mfSetPaused,
    &mfGetStats,
    {nullptr, nullptr, nullptr, nullptr},
};

} // namespace

DongVideoProvider defaultPlatformVideoProvider() noexcept {
    if (!mfRuntime().available) {
        return DongVideoProvider{nullptr, nullptr};
    }
    return DongVideoProvider{&kMfVTable, nullptr};
}

} // namespace dong::media

#else

namespace dong::media {

DongVideoProvider defaultPlatformVideoProvider() noexcept {
    return DongVideoProvider{nullptr, nullptr};
}

} // namespace dong::media

#endif
