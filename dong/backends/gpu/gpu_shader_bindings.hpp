#pragma once

#ifdef DONG_HAS_IN_DREAMING_GPU

#include "gpu/core/gpu_command.h"
#include "gpu/core/gpu_internal.h"
#include <slang-rhi/shader-cursor.h>

#include <algorithm>

namespace dong::gpu_backend {

inline rhi::IShaderObject* gpuPassRootObject(GpuRenderPassEncoder pass) {
    if (!pass) {
        return nullptr;
    }
    return static_cast<GpuRenderPassEncoder_t*>(pass)->rootShaderObject;
}

inline bool gpuPassSetCbuffer(GpuRenderPassEncoder pass, const char* block_name, const void* data, size_t size) {
    rhi::IShaderObject* root = gpuPassRootObject(pass);
    if (!root || !block_name || !data || size == 0) {
        return false;
    }
    rhi::ShaderCursor cursor(root);
    rhi::ShaderCursor block = cursor[block_name];
    if (!block.isValid()) {
        return false;
    }
    // A global `cbuffer Foo { ... }` is reflected as a ConstantBuffer-typed
    // field whose contents live in a sub-object. Writing via the field cursor
    // directly would land in the root's inline storage and never be uploaded.
    // Dereference through the constant buffer / parameter block to obtain the
    // sub-object cursor that actually owns the uniform data.
    rhi::ShaderCursor deref = block.getDereferenced();
    rhi::ShaderCursor target = deref.isValid() ? deref : block;
    return SLANG_SUCCEEDED(target.setData(data, size));
}

inline bool gpuPassBindTexture(GpuDevice device, GpuRenderPassEncoder pass, const char* field,
                               GpuTextureHandle texture) {
    rhi::IShaderObject* root = gpuPassRootObject(pass);
    if (!root || !device || texture.index == 0) {
        return false;
    }
    rhi::ITexture* tex = device->texturePool.resolve(texture.index, texture.generation);
    if (!tex) {
        return false;
    }
    rhi::ShaderCursor cursor(root);
    rhi::ShaderCursor field_cursor = cursor[field];
    if (!field_cursor.isValid()) {
        return false;
    }
    return SLANG_SUCCEEDED(field_cursor.setBinding(tex->getDefaultView()));
}

// slang-rhi's RenderPassEncoder::setRenderState() replaces the complete state
// (`m_renderState = state;`), not a partial merge. Committing viewport,
// hardware scissor, and optional vertex buffer together in one call prevents
// any draw or clip change from wiping out the others.
inline bool gpuPassApplyRenderState(GpuDevice device, GpuRenderPassEncoder pass,
                                    float vp_x, float vp_y, float vp_w, float vp_h,
                                    int32_t sc_min_x, int32_t sc_min_y,
                                    int32_t sc_max_x, int32_t sc_max_y,
                                    uint32_t vb_slot = 0,
                                    GpuBufferHandle vb = {},
                                    uint64_t vb_offset = 0) {
    auto* encoder = static_cast<GpuRenderPassEncoder_t*>(pass);
    if (!device || !encoder || !encoder->rhiPassEncoder) {
        return false;
    }

    rhi::RenderState state = {};
    if (vb.index != 0) {
        rhi::IBuffer* rhi_buf = device->bufferPool.resolve(vb.index, vb.generation);
        if (!rhi_buf) {
            return false;
        }
        state.vertexBuffers[vb_slot] = rhi::BufferOffsetPair(rhi_buf, vb_offset);
        state.vertexBufferCount = vb_slot + 1;
    }

    state.viewportCount = 1;
    state.viewports[0].originX = vp_x;
    state.viewports[0].originY = vp_y;
    state.viewports[0].extentX = vp_w;
    state.viewports[0].extentY = vp_h;
    state.viewports[0].minZ = 0.0f;
    state.viewports[0].maxZ = 1.0f;

    const int32_t min_x = std::max<int32_t>(0, sc_min_x);
    const int32_t min_y = std::max<int32_t>(0, sc_min_y);
    const int32_t max_x = std::max<int32_t>(min_x, sc_max_x);
    const int32_t max_y = std::max<int32_t>(min_y, sc_max_y);
    state.scissorRectCount = 1;
    state.scissorRects[0].minX = min_x;
    state.scissorRects[0].minY = min_y;
    state.scissorRects[0].maxX = max_x;
    state.scissorRects[0].maxY = max_y;

    encoder->renderState = state;
    encoder->rhiPassEncoder->setRenderState(state);
    return true;
}

inline bool gpuPassSetVertexBufferWithViewport(GpuDevice device, GpuRenderPassEncoder pass, uint32_t slot,
                                               GpuBufferHandle buffer, uint64_t offset, float x, float y,
                                               float width, float height) {
    if (buffer.index == 0) {
        return false;
    }
    return gpuPassApplyRenderState(device, pass, x, y, width, height,
                                   static_cast<int32_t>(x), static_cast<int32_t>(y),
                                   static_cast<int32_t>(x + width), static_cast<int32_t>(y + height),
                                   slot, buffer, offset);
}

inline bool gpuPassBindSampler(GpuDevice device, GpuRenderPassEncoder pass, const char* field,
                               GpuSamplerHandle sampler) {
    rhi::IShaderObject* root = gpuPassRootObject(pass);
    if (!root || !device || sampler.index == 0) {
        return false;
    }
    rhi::ISampler* samp = device->samplerPool.resolve(sampler.index, sampler.generation);
    if (!samp) {
        return false;
    }
    rhi::ShaderCursor cursor(root);
    rhi::ShaderCursor field_cursor = cursor[field];
    if (!field_cursor.isValid()) {
        return false;
    }
    return SLANG_SUCCEEDED(field_cursor.setBinding(samp));
}

} // namespace dong::gpu_backend

#endif
