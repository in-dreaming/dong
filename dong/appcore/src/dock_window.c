// dock_window.c - Dock window slot management, detach, and attach (in-dreaming/gpu native)

#include "dock_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static GpuSurfaceType dock_surface_type_for_device(GpuDevice device) {
    if (!device) return GPU_SURFACE_TYPE_VULKAN;
    switch (gpuGetBackendType(device)) {
    case GPU_BACKEND_D3D12:
        return GPU_SURFACE_TYPE_D3D12;
    case GPU_BACKEND_METAL:
        return GPU_SURFACE_TYPE_METAL;
    case GPU_BACKEND_WGPU:
        return GPU_SURFACE_TYPE_WEBGPU;
    case GPU_BACKEND_VULKAN:
    default:
        return GPU_SURFACE_TYPE_VULKAN;
    }
}

int dock_alloc_window_slot(dong_dock_t* dock) {
    for (int i = 0; i < dock->window_count; i++) {
        if (!dock->windows[i].alive) return i;
    }
    if (dock->window_count >= dock->window_cap) {
        int new_cap = dock->window_cap ? dock->window_cap * 2 : 4;
        dong_dock_window_t* arr = (dong_dock_window_t*)realloc(
            dock->windows, sizeof(dong_dock_window_t) * (size_t)new_cap);
        if (!arr) return -1;
        dock->windows = arr;
        dock->window_cap = new_cap;
    }
    int idx = dock->window_count++;
    memset(&dock->windows[idx], 0, sizeof(dong_dock_window_t));
    return idx;
}

void dock_destroy_secondary_window(dong_dock_t* dock, dong_dock_window_t* win) {
    if (!dock || !win || win->is_primary) return;

    if (dock->platform.queue) {
        gpuQueueWaitOnHost((GpuCommandQueue)dock->platform.queue);
    }
    if (win->surface && dock->platform.device) {
        gpuSurfaceUnconfigure((GpuSurface)win->surface);
        gpuDestroySurface((GpuDevice)dock->platform.device, (GpuSurface)win->surface);
        win->surface = NULL;
    }
    if (win->window) {
        gpuDestroyWindow((GpuWindow)win->window);
        win->window = NULL;
    }
    win->alive = 0;
}

void dock_window_remove_pane_index(dong_dock_t* dock, dong_dock_window_t* win, int pane_index) {
    if (!dock || !win || !win->alive || !win->root) return;

    dock_node_remove_pane(win->root, pane_index);
    if (win->root->type == DOCK_NODE_LEAF && win->root->pane_count == 0) {
        dock_node_free(win->root);
        win->root = NULL;
        if (!win->is_primary) {
            dock_destroy_secondary_window(dock, win);
        }
    }
}

DONG_APPCORE_API dong_dock_window_t* dong_dock_detach(
    dong_dock_t* dock, dong_dock_pane_t* pane,
    int window_x, int window_y,
    uint32_t window_w, uint32_t window_h)
{
    (void)window_x;
    (void)window_y;
    if (!dock || !pane || !pane->alive || !dock->platform.device) return NULL;

    int pi = pane->index;
    uint32_t w = window_w ? window_w : (pane->tex_w ? pane->tex_w : 640);
    uint32_t h = window_h ? window_h : (pane->tex_h ? pane->tex_h : 480);

    // Create secondary native window and GPU surface before mutating existing tree
    GpuWindow new_win = NULL;
    GpuWindowDesc wdesc;
    memset(&wdesc, 0, sizeof(wdesc));
    wdesc.title = pane->title[0] ? pane->title : "Detached";
    wdesc.width = w;
    wdesc.height = h;
    wdesc.resizable = true;
    wdesc.vsync = true;
    wdesc.fullscreen = false;

    if (gpuCreateWindow(&wdesc, &new_win) != GPU_SUCCESS || !new_win) {
        fprintf(stderr, "[DongDock] Failed to create detached window\n");
        return NULL;
    }

    gpuWindowStartTextInput(new_win);

    uint32_t pw = gpuWindowGetWidthInPixels(new_win);
    uint32_t ph = gpuWindowGetHeightInPixels(new_win);
    if (pw > 0 && ph > 0) {
        w = pw;
        h = ph;
    }

    GpuSurface new_surface = NULL;
    GpuSurfaceType stype = dock_surface_type_for_device((GpuDevice)dock->platform.device);
    if (gpuCreateSurface((GpuDevice)dock->platform.device, new_win, stype, &new_surface) != GPU_SUCCESS ||
        !new_surface) {
        fprintf(stderr, "[DongDock] gpuCreateSurface failed for detached window\n");
        gpuDestroyWindow(new_win);
        return NULL;
    }

    if (gpuSurfaceConfigure(new_surface, w, h, (GpuFormat)dock->platform.surface_fmt, true) != GPU_SUCCESS) {
        fprintf(stderr, "[DongDock] gpuSurfaceConfigure failed for detached window\n");
        gpuDestroySurface((GpuDevice)dock->platform.device, new_surface);
        gpuDestroyWindow(new_win);
        return NULL;
    }

    int wi = dock_alloc_window_slot(dock);
    if (wi < 0) {
        gpuSurfaceUnconfigure(new_surface);
        gpuDestroySurface((GpuDevice)dock->platform.device, new_surface);
        gpuDestroyWindow(new_win);
        return NULL;
    }

    // Remove pane from current window's split tree
    dong_dock_window_t* old_win = &dock->windows[pane->window_index];
    dock_window_remove_pane_index(dock, old_win, pi);

    dong_dock_window_t* nw = &dock->windows[wi];
    nw->alive = 1;
    nw->index = wi;
    nw->window = new_win;
    nw->surface = new_surface;
    nw->width = w;
    nw->height = h;
    nw->is_primary = 0;
    nw->root = dock_node_new_leaf(pi);

    pane->window_index = wi;
    pane->node = nw->root;

    return nw;
}

DONG_APPCORE_API void dong_dock_attach(
    dong_dock_t* dock, dong_dock_pane_t* pane,
    dong_dock_pane_t* target, dong_dock_edge_t edge)
{
    if (!dock || !pane || !target || pane == target || !pane->alive || !target->alive ||
        pane->index == target->index) {
        return;
    }

    int pi = pane->index;
    int old_wi = pane->window_index;

    // Remove from old window
    dong_dock_window_t* old_win = &dock->windows[old_wi];
    dock_window_remove_pane_index(dock, old_win, pi);

    // Insert into target's tree
    pane->window_index = target->window_index;
    dock_node_t* tleaf = dock_node_find_leaf(
        dock->windows[target->window_index].root, target->index);

    if (!tleaf) return;

    if (edge == DONG_DOCK_TAB) {
        dock_node_add_tab(tleaf, pi);
        pane->node = tleaf;
    } else {
        dock_node_t* nl = dock_node_split(tleaf, edge, pi, 0.5f);
        pane->node = nl;
        target->node = dock_node_find_leaf(
            dock->windows[target->window_index].root, target->index);
    }
}
