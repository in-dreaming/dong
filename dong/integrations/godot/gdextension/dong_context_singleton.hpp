// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>

#include "dong_drawlist_v2.h"

namespace dong::godot_ext {

// Process-wide shared `DongHostContextV2` holder for all DongViewControl and DongScreen3D nodes.
// Shares HarfBuzz fonts, image caches, and Bezier glyph rasterizer state across every 2D HUD
// and 3D spatial screen in Godot.
class DongContextSingleton {
public:
    static bool initialize();
    static void shutdown();

    static DongHostContextV2* acquire();
    static void release();

    static DongHostContextV2* get_context();
    static bool get_stats(DongHostContextStatsV2& out_stats);
    static bool register_memory_font(const char* family,
                                     int32_t weight,
                                     int32_t italic,
                                     const uint8_t* data,
                                     size_t len);

private:
    static std::mutex mutex_;
    static DongHostContextV2* context_;
    static uint32_t ref_count_;
    static bool initialized_;
};

} // namespace dong::godot_ext
