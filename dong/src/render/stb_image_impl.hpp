#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace dong::render {

// Shared single-TU stb_image wrappers (no STB_IMAGE_IMPLEMENTATION in callers).
// Supports PNG, JPEG, BMP, GIF, and TGA (max dimensions: 8192x8192).
// Buffers returned by stbiLoadFrom* MUST be freed via stbiImageFree().
uint8_t* stbiLoadFromMemory(const uint8_t* data,
                            size_t size,
                            int* out_width,
                            int* out_height,
                            int* out_channels,
                            int desired_channels = 4) noexcept;

// Load an image from a UTF-8 filesystem path (_wfopen on Windows).
// Always returns nullptr on __wasm__ builds.
uint8_t* stbiLoadFromFile(std::string_view utf8_path,
                          int* out_width,
                          int* out_height,
                          int* out_channels,
                          int desired_channels = 4) noexcept;

bool stbiInfoFromMemory(const uint8_t* data,
                        size_t size,
                        int* out_width,
                        int* out_height,
                        int* out_channels) noexcept;

void stbiImageFree(void* pixels) noexcept;

} // namespace dong::render
