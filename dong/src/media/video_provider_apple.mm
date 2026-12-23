#include "video_provider_platform.hpp"

#if defined(__APPLE__) && !defined(__wasm__)

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#if __has_include(<Metal/Metal.h>)
#import <Metal/Metal.h>
#endif

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dong::media {
namespace {

#if !__has_feature(objc_arc)
#define DONG_OBJC_RETAIN(x) [(x) retain]
#define DONG_OBJC_RELEASE(x) do { if (x) { [(x) release]; (x) = nil; } } while (0)
#else
#define DONG_OBJC_RETAIN(x) (x)
#define DONG_OBJC_RELEASE(x) do { (x) = nil; } while (0)
#endif

struct AppleFrameSlot {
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

struct AppleAudioRing {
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

struct AppleDecoder {
    std::string uri;
    std::string temp_file_path;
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

    static constexpr size_t kMaxQueuedFrames = 12u;
    std::deque<std::unique_ptr<AppleFrameSlot>> queue;
    std::vector<std::unique_ptr<AppleFrameSlot>> free_slots;
    std::vector<std::unique_ptr<AppleFrameSlot>> checked_out;
    AppleAudioRing audio_ring;

    uint64_t worker_epoch = 0;
    uint64_t consumer_epoch = 0;
    uint64_t last_delivered_pts_us = 0;
    bool delivered_any = false;
    bool metal_tex_cache_ready = false;
    std::thread worker;

    ~AppleDecoder() {
        if (!temp_file_path.empty()) {
            @autoreleasepool {
                NSString* p = [NSString stringWithUTF8String:temp_file_path.c_str()];
                [[NSFileManager defaultManager] removeItemAtPath:p error:nil];
            }
        }
    }

    std::unique_ptr<AppleFrameSlot> borrowSlotLocked() {
        if (!free_slots.empty()) {
            auto s = std::move(free_slots.back());
            free_slots.pop_back();
            return s;
        }
        return std::make_unique<AppleFrameSlot>();
    }

    void workerMain() {
        @autoreleasepool {
            NSURL* url = nil;
            NSString* uri_ns = [NSString stringWithUTF8String:uri.c_str()];
            if ([uri_ns containsString:@"://"]) {
                url = [NSURL URLWithString:uri_ns];
            } else {
                url = [NSURL fileURLWithPath:uri_ns];
            }
            if (!url) {
                std::lock_guard<std::mutex> lock(mutex);
                init_ok = false;
                init_done = true;
                cv_init.notify_all();
                return;
            }

#if __has_include(<Metal/Metal.h>)
            id<MTLDevice> mtl_dev = MTLCreateSystemDefaultDevice();
            CVMetalTextureCacheRef tex_cache = nullptr;
            if (mtl_dev && CVMetalTextureCacheCreate(nullptr, nullptr, mtl_dev, nullptr, &tex_cache) == kCVReturnSuccess) {
                metal_tex_cache_ready = true;
                CFRelease(tex_cache);
            }
            DONG_OBJC_RELEASE(mtl_dev);
#endif

            AVURLAsset* asset = [[AVURLAsset alloc] initWithURL:url options:nil];
            NSArray<AVAssetTrack*>* vtracks = [asset tracksWithMediaType:AVMediaTypeVideo];
            if (!vtracks || vtracks.count == 0) {
                DONG_OBJC_RELEASE(asset);
                std::lock_guard<std::mutex> lock(mutex);
                init_ok = false;
                init_done = true;
                cv_init.notify_all();
                return;
            }
            AVAssetTrack* vtrack = vtracks[0];
            NSArray<AVAssetTrack*>* atracks = [asset tracksWithMediaType:AVMediaTypeAudio];
            AVAssetTrack* atrack = (atracks && atracks.count > 0) ? atracks[0] : nil;

            CGSize nsz = vtrack.naturalSize;
            const uint32_t width = static_cast<uint32_t>(std::max(0.0, static_cast<double>(nsz.width)));
            const uint32_t height = static_cast<uint32_t>(std::max(0.0, static_cast<double>(nsz.height)));
            const float fps = vtrack.nominalFrameRate > 0.0f ? vtrack.nominalFrameRate : 30.0f;
            const double dur_sec = CMTimeGetSeconds(asset.duration);
            const uint64_t dur_us = (dur_sec > 0.0 && std::isfinite(dur_sec))
                                        ? static_cast<uint64_t>(dur_sec * 1e6)
                                        : 0ULL;

            uint32_t audio_sr = 0;
            uint32_t audio_ch = 0;
            bool has_audio = (atrack != nil);
            if (has_audio) {
                NSArray* fds = atrack.formatDescriptions;
                if (fds && fds.count > 0) {
                    CMAudioFormatDescriptionRef afd =
                        (CMAudioFormatDescriptionRef)fds[0];
                    const AudioStreamBasicDescription* asbd =
                        CMAudioFormatDescriptionGetStreamBasicDescription(afd);
                    if (asbd) {
                        audio_sr = static_cast<uint32_t>(std::max(8000.0, asbd->mSampleRate));
                        audio_ch = std::max<uint32_t>(1u, asbd->mChannelsPerFrame);
                    }
                }
                if (audio_sr == 0u) audio_sr = 48000u;
                if (audio_ch == 0u) audio_ch = 2u;
            }

            AVAssetReader* reader = nil;
            AVAssetReaderTrackOutput* vout = nil;
            AVAssetReaderTrackOutput* aout = nil;
            DongVideoPlaneFormat active_fmt = DONG_VIDEO_FORMAT_NV12;

            auto releaseReader = [&]() {
                if (reader) {
                    [reader cancelReading];
                }
                DONG_OBJC_RELEASE(vout);
                DONG_OBJC_RELEASE(aout);
                DONG_OBJC_RELEASE(reader);
            };

            auto createReaderAt = [&](uint64_t start_us) -> bool {
                releaseReader();
                NSError* err = nil;
                reader = [[AVAssetReader alloc] initWithAsset:asset error:&err];
                if (!reader || err) {
                    releaseReader();
                    return false;
                }
                if (start_us > 0ULL) {
                    const CMTime start_t = CMTimeMake(static_cast<int64_t>(start_us), 1000000);
                    reader.timeRange = CMTimeRangeMake(start_t, kCMTimePositiveInfinity);
                }

                NSDictionary* vsettings_nv12 = @{
                    (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)
                };
                vout = [[AVAssetReaderTrackOutput alloc] initWithTrack:vtrack outputSettings:vsettings_nv12];
                vout.alwaysCopiesSampleData = NO;
                if ([reader canAddOutput:vout]) {
                    [reader addOutput:vout];
                    active_fmt = DONG_VIDEO_FORMAT_NV12;
                } else {
                    DONG_OBJC_RELEASE(vout);
                    NSDictionary* vsettings_bgra = @{
                        (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA)
                    };
                    vout = [[AVAssetReaderTrackOutput alloc] initWithTrack:vtrack outputSettings:vsettings_bgra];
                    vout.alwaysCopiesSampleData = NO;
                    if (![reader canAddOutput:vout]) {
                        releaseReader();
                        return false;
                    }
                    [reader addOutput:vout];
                    active_fmt = DONG_VIDEO_FORMAT_BGRA8;
                }

                if (has_audio && atrack) {
                    NSDictionary* asettings = @{
                        AVFormatIDKey: @(kAudioFormatLinearPCM),
                        AVLinearPCMIsFloatKey: @YES,
                        AVLinearPCMIsNonInterleaved: @NO,
                        AVLinearPCMBitDepthKey: @32,
                        AVSampleRateKey: @(audio_sr),
                        AVNumberOfChannelsKey: @(audio_ch)
                    };
                    aout = [[AVAssetReaderTrackOutput alloc] initWithTrack:atrack outputSettings:asettings];
                    aout.alwaysCopiesSampleData = NO;
                    if ([reader canAddOutput:aout]) {
                        [reader addOutput:aout];
                    } else {
                        DONG_OBJC_RELEASE(aout);
                        has_audio = false;
                    }
                }

                if (![reader startReading]) {
                    releaseReader();
                    return false;
                }
                return true;
            };

            if (!createReaderAt(0ULL)) {
                DONG_OBJC_RELEASE(asset);
                std::lock_guard<std::mutex> lock(mutex);
                init_ok = false;
                init_done = true;
                cv_init.notify_all();
                return;
            }

            const uint32_t audio_low_water = has_audio ? std::max<uint32_t>(8000u, audio_sr / 4u) : 0u;
            const uint32_t audio_high_water = has_audio ? std::max<uint32_t>(24000u, (audio_sr * 3u) / 4u) : 0u;

            {
                std::lock_guard<std::mutex> lock(mutex);
                info.width = width;
                info.height = height;
                info.fps_num = static_cast<uint32_t>(std::max(1.0f, fps * 1000.0f));
                info.fps_den = 1000u;
                info.duration_us = dur_us;
                info.format = active_fmt;
                info.color_space = (height >= 720u) ? DONG_VIDEO_COLOR_SPACE_BT709 : DONG_VIDEO_COLOR_SPACE_BT601;
                info.color_range = (active_fmt == DONG_VIDEO_FORMAT_BGRA8)
                                       ? DONG_VIDEO_COLOR_RANGE_FULL
                                       : DONG_VIDEO_COLOR_RANGE_LIMITED;
                info.flags = has_audio ? DONG_VIDEO_STREAM_FLAG_HAS_AUDIO : DONG_VIDEO_STREAM_FLAG_NONE;
                audio_info.has_audio = has_audio ? 1u : 0u;
                audio_info.audio_sample_rate = audio_sr;
                audio_info.audio_channels = audio_ch;
                if (has_audio) audio_ring.init(audio_sr, audio_ch);
                stats.is_hardware_accelerated = metal_tex_cache_ready ? 1u : 0u;
                init_ok = true;
                init_done = true;
            }
            cv_init.notify_all();

            uint64_t cur_epoch = 0;
            while (true) {
                bool do_seek = false;
                uint64_t seek_us = 0;
                bool read_audio = false;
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
                        while (!queue.empty()) {
                            free_slots.push_back(std::move(queue.front()));
                            queue.pop_front();
                        }
                        if (has_audio) audio_ring.clear(seek_us);
                        cur_epoch = ++worker_epoch;
                    } else {
                        const bool a_urgent = (has_audio && !audio_eof && audio_ring.queued() < audio_low_water);
                        const bool need_v = (!video_eof && queue.size() < kMaxQueuedFrames);
                        read_audio = a_urgent || !need_v;
                    }
                    do_loop = looping;
                }

                if (do_seek) {
                    (void)createReaderAt(seek_us);
                    continue;
                }

                @autoreleasepool {
                    if (read_audio && aout) {
                        CMSampleBufferRef sb = [aout copyNextSampleBuffer];
                        if (!sb) {
                            std::lock_guard<std::mutex> lock(mutex);
                            audio_eof = true;
                        } else {
                            CMBlockBufferRef bb = CMSampleBufferGetDataBuffer(sb);
                            if (bb) {
                                size_t total_bytes = 0;
                                char* data_ptr = nullptr;
                                if (CMBlockBufferGetDataPointer(bb, 0, nullptr, &total_bytes, &data_ptr) == noErr &&
                                    data_ptr && total_bytes > 0) {
                                    const double pts_sec = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sb));
                                    const uint64_t pts_us = (pts_sec > 0.0) ? static_cast<uint64_t>(pts_sec * 1e6) : 0ULL;
                                    const uint32_t frames = static_cast<uint32_t>(total_bytes / (sizeof(float) * audio_ch));
                                    std::lock_guard<std::mutex> lock(mutex);
                                    if (!has_pending_seek) {
                                        audio_ring.push(reinterpret_cast<const float*>(data_ptr), frames, pts_us);
                                    }
                                }
                            }
                            CFRelease(sb);
                        }
                    } else if (vout) {
                        CMSampleBufferRef sb = [vout copyNextSampleBuffer];
                        if (!sb) {
                            bool restart = false;
                            {
                                std::lock_guard<std::mutex> lock(mutex);
                                video_eof = true;
                                restart = do_loop && looping;
                            }
                            if (restart && createReaderAt(0ULL)) {
                                std::lock_guard<std::mutex> lock(mutex);
                                video_eof = false;
                                audio_eof = false;
                                cur_epoch = ++worker_epoch;
                            }
                        } else {
                            CVImageBufferRef img = CMSampleBufferGetImageBuffer(sb);
                            if (img && CVPixelBufferLockBaseAddress(img, kCVPixelBufferLock_ReadOnly) == kCVReturnSuccess) {
                                std::unique_ptr<AppleFrameSlot> slot;
                                {
                                    std::lock_guard<std::mutex> lock(mutex);
                                    slot = borrowSlotLocked();
                                }
                                const size_t pw = CVPixelBufferGetWidth(img);
                                const size_t ph = CVPixelBufferGetHeight(img);
                                const double pts_sec = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sb));
                                const double d_sec = CMTimeGetSeconds(CMSampleBufferGetDuration(sb));

                                slot->width = static_cast<uint32_t>(pw);
                                slot->height = static_cast<uint32_t>(ph);
                                slot->format = active_fmt;
                                slot->color_space = (ph >= 720u) ? DONG_VIDEO_COLOR_SPACE_BT709 : DONG_VIDEO_COLOR_SPACE_BT601;
                                slot->color_range = (active_fmt == DONG_VIDEO_FORMAT_BGRA8)
                                                        ? DONG_VIDEO_COLOR_RANGE_FULL
                                                        : DONG_VIDEO_COLOR_RANGE_LIMITED;
                                slot->pts_us = (pts_sec > 0.0) ? static_cast<uint64_t>(pts_sec * 1e6) : 0ULL;
                                slot->duration_us = (d_sec > 0.0 && std::isfinite(d_sec))
                                                        ? static_cast<uint64_t>(d_sec * 1e6)
                                                        : static_cast<uint64_t>(1e6 / fps);

                                if (active_fmt == DONG_VIDEO_FORMAT_NV12) {
                                    slot->plane_count = 2u;
                                    const uint8_t* y_ptr = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(img, 0));
                                    const size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(img, 0);
                                    slot->plane_w[0] = static_cast<uint32_t>(pw);
                                    slot->plane_h[0] = static_cast<uint32_t>(ph);
                                    slot->plane_stride[0] = static_cast<uint32_t>(pw);
                                    slot->plane_buf[0].resize(pw * ph);
                                    for (size_t r = 0; r < ph; ++r) {
                                        std::memcpy(slot->plane_buf[0].data() + r * pw, y_ptr + r * y_stride, pw);
                                    }

                                    const size_t uv_w = (pw + 1u) / 2u;
                                    const size_t uv_h = (ph + 1u) / 2u;
                                    const size_t uv_row = uv_w * 2u;
                                    const uint8_t* uv_ptr = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(img, 1));
                                    const size_t uv_stride = CVPixelBufferGetBytesPerRowOfPlane(img, 1);
                                    slot->plane_w[1] = static_cast<uint32_t>(uv_w);
                                    slot->plane_h[1] = static_cast<uint32_t>(uv_h);
                                    slot->plane_stride[1] = static_cast<uint32_t>(uv_row);
                                    slot->plane_buf[1].resize(uv_row * uv_h);
                                    for (size_t r = 0; r < uv_h; ++r) {
                                        std::memcpy(slot->plane_buf[1].data() + r * uv_row, uv_ptr + r * uv_stride, uv_row);
                                    }
                                } else {
                                    slot->plane_count = 1u;
                                    const uint8_t* p = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(img));
                                    const size_t stride = CVPixelBufferGetBytesPerRow(img);
                                    const size_t row_bytes = pw * 4u;
                                    slot->plane_w[0] = static_cast<uint32_t>(pw);
                                    slot->plane_h[0] = static_cast<uint32_t>(ph);
                                    slot->plane_stride[0] = static_cast<uint32_t>(row_bytes);
                                    slot->plane_buf[0].resize(row_bytes * ph);
                                    for (size_t r = 0; r < ph; ++r) {
                                        std::memcpy(slot->plane_buf[0].data() + r * row_bytes, p + r * stride, row_bytes);
                                    }
                                }

                                CVPixelBufferUnlockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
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
                            CFRelease(sb);
                        }
                    }
                }
            }

            releaseReader();
            DONG_OBJC_RELEASE(asset);
        }
    }
};

DongVideoResult startAppleDecoder(std::unique_ptr<AppleDecoder> dec, DongVideoDecoder** out_decoder) {
    dec->worker = std::thread(&AppleDecoder::workerMain, dec.get());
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

DongVideoResult appleOpen(void* /*ctx*/, const char* uri, DongVideoDecoder** out_decoder) {
    if (!uri || !uri[0] || !out_decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    *out_decoder = nullptr;
    auto dec = std::make_unique<AppleDecoder>();
    dec->uri = uri;
    return startAppleDecoder(std::move(dec), out_decoder);
}

DongVideoResult appleOpenMemory(void* /*ctx*/,
                                const void* data,
                                size_t size,
                                const char* mime_hint,
                                DongVideoDecoder** out_decoder) {
    if (!data || size == 0u || !out_decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    *out_decoder = nullptr;
    std::string temp_path;
    @autoreleasepool {
        NSString* ext = @"mp4";
        if (mime_hint) {
            if (std::strstr(mime_hint, "quicktime")) ext = @"mov";
            else if (std::strstr(mime_hint, "m4v")) ext = @"m4v";
        }
        NSString* name = [NSString stringWithFormat:@"dong_vid_%@.%@", [[NSUUID UUID] UUIDString], ext];
        NSString* full = [NSTemporaryDirectory() stringByAppendingPathComponent:name];
        NSData* bytes = [NSData dataWithBytes:data length:size];
        if (![bytes writeToFile:full atomically:YES]) {
            return DONG_VIDEO_ERR_IO;
        }
        temp_path = [full UTF8String];
    }
    auto dec = std::make_unique<AppleDecoder>();
    dec->temp_file_path = temp_path;
    dec->uri = temp_path;
    return startAppleDecoder(std::move(dec), out_decoder);
}

void appleClose(DongVideoDecoder* decoder) {
    if (!decoder) return;
    auto* dec = reinterpret_cast<AppleDecoder*>(decoder);
    {
        std::lock_guard<std::mutex> lock(dec->mutex);
        dec->stop = true;
    }
    dec->cv_worker.notify_all();
    if (dec->worker.joinable()) dec->worker.join();
    delete dec;
}

DongVideoResult appleGetInfo(const DongVideoDecoder* decoder, DongVideoStreamInfo* out_info) {
    if (!decoder || !out_info) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<AppleDecoder*>(reinterpret_cast<const AppleDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_info = dec->info;
    return DONG_VIDEO_OK;
}

DongVideoResult appleAcquireFrame(DongVideoDecoder* decoder,
                                  uint64_t target_pts_us,
                                  DongVideoFrameDesc* out_frame) {
    if (!decoder || !out_frame) return DONG_VIDEO_ERR_INVALID_ARG;
    std::memset(out_frame, 0, sizeof(*out_frame));
    auto* dec = reinterpret_cast<AppleDecoder*>(decoder);
    std::unique_lock<std::mutex> lock(dec->mutex);
    if (dec->has_pending_seek) return DONG_VIDEO_WOULD_BLOCK;
    if (dec->queue.empty()) {
        if (dec->video_eof && !dec->looping) return DONG_VIDEO_EOF;
        lock.unlock();
        dec->cv_worker.notify_one();
        return DONG_VIDEO_WOULD_BLOCK;
    }
    std::unique_ptr<AppleFrameSlot> chosen;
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
    dec->delivered_any = true;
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

void appleReleaseFrame(DongVideoDecoder* decoder, const DongVideoFrameDesc* frame) {
    if (!decoder || !frame || !frame->frame_token) return;
    auto* dec = reinterpret_cast<AppleDecoder*>(decoder);
    std::lock_guard<std::mutex> lock(dec->mutex);
    for (size_t i = 0; i < dec->checked_out.size(); ++i) {
        if (dec->checked_out[i].get() == frame->frame_token) {
            dec->free_slots.push_back(std::move(dec->checked_out[i]));
            dec->checked_out.erase(dec->checked_out.begin() + static_cast<ptrdiff_t>(i));
            return;
        }
    }
}

DongVideoResult appleSeek(DongVideoDecoder* decoder, uint64_t pts_us) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = reinterpret_cast<AppleDecoder*>(decoder);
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
        dec->delivered_any = false;
        dec->last_delivered_pts_us = pts_us;
    }
    dec->cv_worker.notify_one();
    return DONG_VIDEO_OK;
}

DongVideoResult appleSetLooping(DongVideoDecoder* decoder, uint32_t loop) {
    if (!decoder) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = reinterpret_cast<AppleDecoder*>(decoder);
    {
        std::lock_guard<std::mutex> lock(dec->mutex);
        dec->looping = (loop != 0u);
    }
    dec->cv_worker.notify_one();
    return DONG_VIDEO_OK;
}

void appleSetPaused(DongVideoDecoder* decoder, uint32_t paused) {
    if (!decoder) return;
    auto* dec = reinterpret_cast<AppleDecoder*>(decoder);
    std::lock_guard<std::mutex> lock(dec->mutex);
    dec->paused = (paused != 0u);
}

DongVideoResult appleGetStats(const DongVideoDecoder* decoder, DongVideoStats* out_stats) {
    if (!decoder || !out_stats) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<AppleDecoder*>(reinterpret_cast<const AppleDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_stats = dec->stats;
    return DONG_VIDEO_OK;
}

DongVideoResult appleGetAudioInfo(const DongVideoDecoder* decoder, DongVideoAudioInfo* out_audio) {
    if (!decoder || !out_audio) return DONG_VIDEO_ERR_INVALID_ARG;
    auto* dec = const_cast<AppleDecoder*>(reinterpret_cast<const AppleDecoder*>(decoder));
    std::lock_guard<std::mutex> lock(dec->mutex);
    *out_audio = dec->audio_info;
    return DONG_VIDEO_OK;
}

DongVideoResult appleAcquireAudioFrames(DongVideoDecoder* decoder,
                                        float* out_interleaved_pcm,
                                        uint32_t max_frames,
                                        uint32_t* out_frames_read,
                                        uint64_t* out_pts_us) {
    if (!decoder || (max_frames > 0u && !out_interleaved_pcm)) return DONG_VIDEO_ERR_INVALID_ARG;
    if (out_frames_read) *out_frames_read = 0u;
    if (out_pts_us) *out_pts_us = 0ULL;
    auto* dec = reinterpret_cast<AppleDecoder*>(decoder);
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

const DongVideoDecoderVTable kAppleVTable = {
    DONG_VIDEO_PROVIDER_API_VERSION,
    static_cast<uint32_t>(sizeof(DongVideoDecoderVTable)),
    (1u << DONG_VIDEO_FORMAT_NV12) | (1u << DONG_VIDEO_FORMAT_BGRA8),
    DONG_VIDEO_CAP_HARDWARE | DONG_VIDEO_CAP_YUV_PLANES |
        DONG_VIDEO_CAP_SEEK | DONG_VIDEO_CAP_LOOP | DONG_VIDEO_CAP_AUDIO,
    "avfoundation",
    &appleOpen,
    &appleOpenMemory,
    &appleClose,
    &appleGetInfo,
    &appleAcquireFrame,
    &appleReleaseFrame,
    &appleSeek,
    &appleSetLooping,
    &appleSetPaused,
    &appleGetStats,
    {nullptr, nullptr, nullptr, nullptr},
    &appleGetAudioInfo,
    &appleAcquireAudioFrames,
    {nullptr, nullptr},
};

} // namespace

DongVideoProvider defaultPlatformVideoProvider() noexcept {
    return DongVideoProvider{&kAppleVTable, nullptr};
}

} // namespace dong::media

#endif
