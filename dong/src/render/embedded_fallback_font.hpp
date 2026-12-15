#pragma once

#include <cstddef>
#include <cstdint>

namespace dong::render {

/// Virtual font key for the built-in compact ASCII/Latin fallback TrueType font.
inline constexpr const char* kEmbeddedFallbackFontPath = "mem://__dong_fallback__:400:0";

/// Returns pointer to embedded DejaVu Sans ASCII/Latin subset TTF bytes (14,672 bytes).
const uint8_t* getEmbeddedFallbackFontData() noexcept;

/// Returns byte length of embedded fallback TTF data.
size_t getEmbeddedFallbackFontSize() noexcept;

} // namespace dong::render
