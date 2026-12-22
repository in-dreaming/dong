#pragma once

#include <cstdint>
#include <vector>

#include <hb.h>

namespace dong::render {

struct RasterizedGlyphBitmap {
    uint32_t width = 0;
    uint32_t height = 0;
    int32_t bearing_x = 0;
    int32_t bearing_y = 0;
    float advance_x = 0.0f;
    bool is_rgba = false;
    uint32_t actual_px_size = 0;
    std::vector<uint8_t> pixels; // 1 byte/px alpha (is_rgba=false) or 4 bytes/px RGBA8 (is_rgba=true)
};

// Pure C++20 HarfBuzz-lean analytical signed-area antialiased glyph rasterizer.
// Zero FreeType dependency: uses `hb_font_draw_glyph` (quadratic & cubic Beziers),
// COLRv0 multi-layer vector color glyphs, and CBDT/CBLC embedded PNG color emoji.
bool rasterizeGlyphWithHarfBuzz(hb_font_t* font,
                                uint32_t glyph_id,
                                float px_size,
                                RasterizedGlyphBitmap& out_bitmap);

} // namespace dong::render
