#include "dong_gpu_driver.h"
#include "gpu_gpu_driver_ui_graph.hpp"
#include "gpu_gpu_driver.hpp"

#include "../../src/core/log.h"
#include "../../src/render/gpu_ir.hpp"

#include "dong_ui_graph.h"

#include <vector>

#ifdef DONG_HAS_IN_DREAMING_GPU
#include "gpu/gpu.h"
#include "gpu/rendergraph/gpu_render_graph.h"
#include "gpu/platform/gpu_surface.h"
#endif

namespace dong::gpu_backend {

#ifdef DONG_HAS_IN_DREAMING_GPU
static void upload_pass_callback(GpuGraphPassContext* ctx, void* user_data) {
    auto* impl = static_cast<GpuGPUDriverImpl*>(user_data);
    if (impl) {
        impl->flushUploadPass(ctx);
    }
}

static void ui_main_pass_callback(GpuGraphPassContext* ctx, void* user_data) {
    auto* payload = static_cast<UiMainPassPayload*>(user_data);
    if (payload && payload->impl && payload->bundle) {
        payload->impl->executeUiMainPass(ctx, payload->bundle);
        payload->consumed = true;
    }
}

void gpu_register_ui_passes_on_graph(GpuGraph graph,
                                     const DongUiPassBundle* bundle,
                                     GpuGraphResource color_target,
                                     DongUiCompositeMode composite_mode,
                                     GpuGPUDriverImpl* impl) {
    if (!graph || !bundle) {
        return;
    }

    // Preserve host-rendered target contents when compositing UI over/with an existing
    // target (DONG_UI_COMPOSITE_OVERLAY / DONG_UI_COMPOSITE_UNDER_UI_HOOK); only clear on
    // the first pass when Dong owns a fresh offscreen/standalone target.
    bool color_target_initialized = (composite_mode != DONG_UI_COMPOSITE_OFFSCREEN);
    auto bindColorTarget = [&](GpuGraphPass pass) {
        if (color_target == GPU_GRAPH_NULL_RESOURCE) {
            return;
        }
        GpuGraphColorAttachment ca{};
        ca.resource = color_target;
        ca.storeOp = GPU_STORE_OP_STORE;
        if (!color_target_initialized) {
            ca.loadOp = GPU_LOAD_OP_CLEAR;
            ca.clearColor[0] = 0.0f;
            ca.clearColor[1] = 0.0f;
            ca.clearColor[2] = 0.0f;
            ca.clearColor[3] = 1.0f;
            color_target_initialized = true;
        } else {
            ca.loadOp = GPU_LOAD_OP_LOAD;
        }
        gpuGraphPassSetColorAttachments(pass, 1, &ca);
    };

    if (bundle->has_upload && impl) {
        GpuGraphPass upload = gpuGraphAddCopyPass(graph, "Dong.ResourceUpload");
        gpuGraphPassSetCallback(upload, upload_pass_callback, impl);
    }

    // G2: Plan and register post-order offscreen passes for all BeginIsolatedLayer/EndIsolatedLayer
    // blocks BEFORE Dong.UIMain so every child layer is rasterized & transitioned to SHADER_RESOURCE
    // before its parent pass composites it.
    std::vector<GpuGraphResource> top_level_layer_reads;
    if (impl && bundle->command_list) {
        const auto* list = static_cast<const render::GPUCommandList*>(bundle->command_list);
        if (list) {
            impl->registerIsolatedLayerPasses(graph, *list, top_level_layer_reads);
        }
    }

    if (bundle->has_ui_main && impl) {
        UiMainPassPayload* payload = impl->allocUiMainPassPayload(bundle);
        GpuGraphPass ui = gpuGraphAddRenderPass(graph, "Dong.UIMain");
        bindColorTarget(ui);
        for (GpuGraphResource layer_res : top_level_layer_reads) {
            gpuGraphPassRead(ui, layer_res);
        }
        gpuGraphPassSetCallback(ui, ui_main_pass_callback, payload);
    }
}
#endif

static void gpu_ui_graph_add_passes(DongGPUDriver* driver, DongUiGraphContext* ctx) {
    auto* impl = gpu_driver_impl(driver);
    if (!impl || !ctx) {
        return;
    }

#ifdef DONG_HAS_IN_DREAMING_GPU
    const DongUiPassBundle* bundle = dong_ui_graph_get_pass_bundle(ctx);
    auto* graph = static_cast<GpuGraph>(ctx->host_graph);
    GpuGraphResource target = ctx->composite_target
        ? static_cast<GpuGraphResource>(reinterpret_cast<uintptr_t>(ctx->composite_target))
        : GPU_GRAPH_NULL_RESOURCE;
    gpu_register_ui_passes_on_graph(graph, bundle, target, ctx->composite_mode, impl);
#else
    (void)impl;
    (void)ctx;
#endif
}

void gpu_register_ui_graph_vtable(DongGPUDriverVTable* vtable) {
    if (vtable) {
        vtable->ui_graph_add_passes = gpu_ui_graph_add_passes;
    }
}

} // namespace dong::gpu_backend
