// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <mutex>

#include "dong.h"

namespace dong::godot_ext {

// Process-wide shared `dong_context_t` holder for all DongViewControl and DongScreen3D nodes.
// Shares MSDF GlyphAtlas and SlugFontCache across every 2D HUD and 3D spatial screen in Godot.
class DongContextSingleton {
public:
    static bool initialize();
    static void shutdown();

    static dong_context_t* acquire();
    static void release();

    static dong_context_t* get_context();
    static bool get_stats(dong_context_stats_t& out_stats);

private:
    static std::mutex mutex_;
    static dong_context_t* context_;
    static uint32_t ref_count_;
    static bool initialized_;
};

} // namespace dong::godot_ext
