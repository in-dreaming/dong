#include "render_surface.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

namespace dong::render {

// ============================================================
// CPUBufferSurface Implementation
// ============================================================

CPUBufferSurface::CPUBufferSurface(uint32_t width, uint32_t height)
    : width_(width), height_(height), buffer_(nullptr), is_dirty_(true) {
    // Allocation is deferred until getCPUBuffer() is actually requested so GPU
    // and Wasm DrawList paths incur zero CPU framebuffer RAM overhead.
}

CPUBufferSurface::~CPUBufferSurface() {
    delete[] buffer_;
    buffer_ = nullptr;
}

uint8_t* CPUBufferSurface::ensureBuffer() const {
    if (buffer_) {
        return buffer_;
    }
    if (width_ == 0u || height_ == 0u) {
        return nullptr;
    }
    const uint64_t pixels = static_cast<uint64_t>(width_) * static_cast<uint64_t>(height_);
    if (pixels > (static_cast<uint64_t>(SIZE_MAX) / 4u) ||
        pixels > (static_cast<uint64_t>(UINT32_MAX) / 4u)) {
        return nullptr;
    }
    const size_t size = static_cast<size_t>(pixels * 4u);
    buffer_ = new (std::nothrow) uint8_t[size];
    if (!buffer_) {
        return nullptr;
    }
    std::memset(buffer_, 0, size); // 初始化为透明黑
    return buffer_;
}

void* CPUBufferSurface::getCPUBuffer() {
    return ensureBuffer();
}

const void* CPUBufferSurface::getCPUBuffer() const {
    return ensureBuffer();
}

void CPUBufferSurface::clear(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!buffer_ && r == 0u && g == 0u && b == 0u && a == 0u) {
        is_dirty_ = true;
        return;
    }
    uint8_t* buf = ensureBuffer();
    if (!buf) {
        is_dirty_ = true;
        return;
    }
    const uint32_t color = (static_cast<uint32_t>(a) << 24) |
                           (static_cast<uint32_t>(b) << 16) |
                           (static_cast<uint32_t>(g) << 8) |
                           static_cast<uint32_t>(r);
    uint32_t* pixels = reinterpret_cast<uint32_t*>(buf);
    const uint64_t count = static_cast<uint64_t>(width_) * static_cast<uint64_t>(height_);
    for (uint64_t i = 0; i < count; ++i) {
        pixels[i] = color;
    }
    is_dirty_ = true;
}

void CPUBufferSurface::resize(uint32_t new_width, uint32_t new_height) {
    if (new_width == width_ && new_height == height_) return;

    delete[] buffer_;
    buffer_ = nullptr;
    width_ = new_width;
    height_ = new_height;
    is_dirty_ = true;
}

// ============================================================
// GPUTextureSurface Implementation
// ============================================================

GPUTextureSurface::GPUTextureSurface(uint32_t width, uint32_t height, uint32_t texture_id)
    : width_(width), height_(height), texture_id_(texture_id), is_dirty_(true) {
}

GPUTextureSurface::~GPUTextureSurface() {
    // 基类不管理 GPU 资源，由后端子类（如 GPUTextureSurfaceImpl）负责释放
    // SDL 后端在 ~GPUTextureSurfaceImpl() 中调用 SDL_ReleaseGPUTexture
}

void GPUTextureSurface::clear(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    // 基类实现为空，由后端子类实现具体的 GPU 清空操作
    // SDL 后端在渲染 pass 中处理清空
    is_dirty_ = true;
}

void GPUTextureSurface::lock() {
    // 基类实现为空，由后端子类实现 GPU->CPU 同步（如需要）
    // 当前 SDL 后端不需要显式 lock，渲染时自动处理同步
}

void GPUTextureSurface::unlock() {
    // 基类实现为空，由后端子类实现 CPU->GPU 同步（如需要）
    // 当前 SDL 后端不需要显式 unlock
}

} // namespace dong::render
