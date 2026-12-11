#pragma once

#include <cstdint>
#include <string_view>

#include "../render/text_layout_core.hpp"
#include "../render/text_shaper.hpp"

namespace dong::render {
class OverlayDraw;
}

namespace dong::script {

struct OverlayTextMetrics {
    float width = 0.0f;
    float height = 0.0f;
};

// Engine-agnostic C++ host service for Direct Draw (OverlayDraw) and text measurement.
class ScriptHostOverlay {
public:
    explicit ScriptHostOverlay(dong::render::OverlayDraw* overlay = nullptr);
    ~ScriptHostOverlay() = default;

    void setTarget(dong::render::OverlayDraw* overlay) { overlay_ = overlay; }
    dong::render::OverlayDraw* target() const { return overlay_; }

    // Fast structured Direct Draw API (called directly by TsfgCmdDecoder).
    void clearOverlay();
    void drawRectFast(float x, float y, float w, float h, float radius,
                      uint32_t rgba, float stroke_width = 0.0f);
    void drawCircleFast(float cx, float cy, float r, uint32_t rgba,
                        float stroke_width = 0.0f);
    void renderTextFast(float x, float y, float font_size, uint32_t rgba,
                        std::string_view text,
                        std::string_view font_family = "sans-serif",
                        std::string_view font_weight = "normal",
                        std::string_view font_style = "normal");

    // Fast text measurement (used by host_measure_text -> Vec2f).
    OverlayTextMetrics measureTextFast(std::string_view text,
                                       float font_size,
                                       float max_width = 0.0f,
                                       std::string_view font_family = "sans-serif",
                                       std::string_view font_weight = "normal",
                                       std::string_view font_style = "normal");

private:
    dong::render::OverlayDraw* overlay_ = nullptr;
    dong::render::TextShaper shaper_;
    dong::render::TextLayoutCore layout_core_;
};

} // namespace dong::script
