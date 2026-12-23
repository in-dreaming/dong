#pragma once

#include "../../include/dong_video_provider.h"

namespace dong::media {

// Returns the built-in platform video decoder provider (Windows Media Foundation
// on Win32, AVFoundation on Apple, MediaCodec NDK on Android, GStreamer dlopen on
// Linux, empty provider on Wasm/other). Zero FFmpeg / zero SDL3.
DongVideoProvider defaultPlatformVideoProvider() noexcept;

} // namespace dong::media
