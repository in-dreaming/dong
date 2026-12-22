#pragma once

#include "../../include/dong_video_provider.h"

namespace dong::media {

// Returns the built-in platform video decoder provider (e.g. Windows Media Foundation
// on Win32, zero FFmpeg / zero SDL3). Returns an empty provider (vtable == nullptr)
// on platforms without a built-in native decoder or when platform DLLs are absent.
DongVideoProvider defaultPlatformVideoProvider() noexcept;

} // namespace dong::media
