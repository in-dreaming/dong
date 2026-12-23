#include "stb_image_impl.hpp"

#include <limits>

#if !defined(__wasm__)
#include <cstdio>
#include <string>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#endif

// Keep stb_image symbols TU-local to prevent linker clashes with any
// legacy caller not yet migrated onto stb_image_impl.hpp.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__wasm__)
#define STBI_NO_STDIO
#endif
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_MAX_DIMENSIONS 8192

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
#endif

#include "../../third_party/stb/stb_image.h"

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace dong::render {

uint8_t* stbiLoadFromMemory(const uint8_t* data,
                            size_t size,
                            int* out_width,
                            int* out_height,
                            int* out_channels,
                            int desired_channels) noexcept {
    if (out_width) *out_width = 0;
    if (out_height) *out_height = 0;
    if (out_channels) *out_channels = 0;
    if (!data || size == 0u || size > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return nullptr;
    }
    int w = 0;
    int h = 0;
    int comp = 0;
    stbi_uc* pixels = stbi_load_from_memory(
        data, static_cast<int>(size), &w, &h, &comp, desired_channels);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return nullptr;
    }
    if (out_width) *out_width = w;
    if (out_height) *out_height = h;
    if (out_channels) *out_channels = comp;
    return pixels;
}

uint8_t* stbiLoadFromFile(std::string_view utf8_path,
                          int* out_width,
                          int* out_height,
                          int* out_channels,
                          int desired_channels) noexcept {
    if (out_width) *out_width = 0;
    if (out_height) *out_height = 0;
    if (out_channels) *out_channels = 0;
#if defined(__wasm__)
    (void)utf8_path;
    (void)desired_channels;
    return nullptr;
#else
    if (utf8_path.empty()) return nullptr;
    std::FILE* fp = nullptr;
#if defined(_WIN32)
    if (utf8_path.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return nullptr;
    }
    const int src_len = static_cast<int>(utf8_path.size());
    const int wide_len = MultiByteToWideChar(CP_UTF8, 0, utf8_path.data(), src_len, nullptr, 0);
    if (wide_len <= 0) return nullptr;
    std::wstring wide_path(static_cast<size_t>(wide_len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8_path.data(), src_len, wide_path.data(), wide_len);
    fp = _wfopen(wide_path.c_str(), L"rb");
#else
    std::string path_str(utf8_path);
    fp = std::fopen(path_str.c_str(), "rb");
#endif
    if (!fp) return nullptr;
    int w = 0;
    int h = 0;
    int comp = 0;
    stbi_uc* pixels = stbi_load_from_file(fp, &w, &h, &comp, desired_channels);
    std::fclose(fp);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return nullptr;
    }
    if (out_width) *out_width = w;
    if (out_height) *out_height = h;
    if (out_channels) *out_channels = comp;
    return pixels;
#endif
}

bool stbiInfoFromMemory(const uint8_t* data,
                        size_t size,
                        int* out_width,
                        int* out_height,
                        int* out_channels) noexcept {
    if (out_width) *out_width = 0;
    if (out_height) *out_height = 0;
    if (out_channels) *out_channels = 0;
    if (!data || size == 0u || size > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return false;
    }
    int w = 0;
    int h = 0;
    int comp = 0;
    if (!stbi_info_from_memory(data, static_cast<int>(size), &w, &h, &comp) || w <= 0 || h <= 0) {
        return false;
    }
    if (out_width) *out_width = w;
    if (out_height) *out_height = h;
    if (out_channels) *out_channels = comp;
    return true;
}

void stbiImageFree(void* pixels) noexcept {
    if (pixels) {
        stbi_image_free(pixels);
    }
}

} // namespace dong::render
