// dock_render.c - Dock rendering pipeline and composition (in-dreaming/gpu native)

#include "dock_internal.h"

#include <string.h>

// =============================================================================
// Render Helpers
// =============================================================================

static void dock_blit_rect(dong_dock_t* dock,
                           GpuRenderPassEncoder pass,
                           DongGPUTexture src_tex,
                           int32_t x, int32_t y,
                           uint32_t w, uint32_t h,
                           uint32_t vp_w, uint32_t vp_h,
                           float opacity)
{
    if (!dock || !dock->driver || !pass || !src_tex || w == 0 || h == 0 || vp_w == 0 || vp_h == 0) {
        return;
    }
    (void)dong_gpu_backend_blit_texture_rect(
        dock->driver,
        pass,
        src_tex,
        (float)x,
        (float)y,
        (float)w,
        (float)h,
        (float)vp_w,
        (float)vp_h,
        opacity,
        1);
}

static DongGPUTexture dock_ensure_offscreen_texture(
    DongGPUDriver* driver, GpuCommandQueue queue, DongGPUTexture cached,
    uint32_t* cached_w, uint32_t* cached_h,
    uint32_t width, uint32_t height)
{
    if (!driver || width == 0 || height == 0) return NULL;
    if (cached && *cached_w == width && *cached_h == height) return cached;
    if (cached) {
        if (queue) {
            gpuQueueWaitOnHost(queue);
        }
        dong_gpu_destroy_texture(driver, cached);
    }

    DongGPUTextureDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.width = width;
    desc.height = height;
    desc.format = DONG_GPU_TEXTURE_FORMAT_RGBA8_UNORM;
    desc.usage = DONG_GPU_TEXTURE_USAGE_COLOR_TARGET | DONG_GPU_TEXTURE_USAGE_SAMPLER;
    desc.mip_levels = 1;
    desc.debug_name = "dock_pane_rt";

    DongGPUTexture tex = dong_gpu_create_texture(driver, &desc);
    if (tex) {
        *cached_w = width;
        *cached_h = height;
    }
    return tex;
}

// =============================================================================
// Offscreen Pane Rendering
// =============================================================================

static void dock_render_tree(dong_dock_t* dock, dock_node_t* node) {
    if (!node) return;

    if (node->type == DOCK_NODE_LEAF) {
        if (node->pane_count <= 0) return;
        int pi = node->pane_indices[node->active_tab];
        if (pi < 0 || pi >= dock->pane_count) return;
        dong_dock_pane_t* pane = &dock->panes[pi];
        if (!pane->alive || !pane->engine) return;

        // Content area = leaf area minus title bar
        int32_t cx, cy;
        uint32_t cw, ch;
        dock_leaf_content_rect(node, &cx, &cy, &cw, &ch);
        if (cw == 0) cw = 1;
        if (ch == 0) ch = 1;

        // Ensure offscreen texture sized to content region
        pane->offscreen_tex = dock_ensure_offscreen_texture(
            dock->driver, (GpuCommandQueue)dock->platform.queue, pane->offscreen_tex,
            &pane->tex_w, &pane->tex_h, cw, ch);
        if (!pane->offscreen_tex) return;

        // Resize engine to content dimensions
        dong_engine_resize(pane->engine, cw, ch);

        // Offscreen render
        if (dong_gpu_begin_frame_offscreen(dock->driver, pane->offscreen_tex, cw, ch)) {
            (void)dong_engine_tick(pane->engine);
            dong_gpu_end_frame_offscreen(dock->driver);
        }
        return;
    }

    dock_render_tree(dock, node->children[0]);
    dock_render_tree(dock, node->children[1]);
}

// =============================================================================
// Composite Pass Helpers
// =============================================================================

static void dock_blit_tree(dock_node_t* node, dong_dock_t* dock,
                           GpuRenderPassEncoder pass,
                           dong_dock_window_t* win)
{
    if (!node) return;

    if (node->type == DOCK_NODE_LEAF) {
        if (node->pane_count <= 0) return;

        // --- Title bar background ---
        dock_blit_rect(dock, pass, dock->tex_tab_bg,
                       node->x, node->y, node->w, DOCK_TITLE_BAR_HEIGHT,
                       win->width, win->height, 1.0f);

        // --- Individual tab rects ---
        uint32_t tab_w = dock_tab_width(node);
        for (int t = 0; t < node->pane_count; t++) {
            int pi = node->pane_indices[t];
            if (pi < 0 || pi >= dock->pane_count) continue;

            int32_t tx = node->x + DOCK_TAB_PAD + (int32_t)(t * (tab_w + DOCK_TAB_PAD));
            int32_t ty = node->y + 2;
            uint32_t th = DOCK_TITLE_BAR_HEIGHT - 4;

            // Choose tab background: active > dragging(dim) > hover > default
            int is_drag_source = (dock->drag.state == DOCK_DRAG_ACTIVE &&
                                  pi == dock->drag.source_pane_index);
            int is_hovered = (dock->hover.node == node && dock->hover.tab_index == t &&
                              (dock->hover.type == DOCK_HOVER_TAB ||
                               dock->hover.type == DOCK_HOVER_TAB_CLOSE));
            DongGPUTexture tab_tex;
            if (is_drag_source)
                tab_tex = dock->tex_tab_bg;
            else if (t == node->active_tab)
                tab_tex = dock->tex_tab_active;
            else if (is_hovered)
                tab_tex = dock->tex_btn_hover;
            else
                tab_tex = dock->tex_tab_bg;

            dock_blit_rect(dock, pass, tab_tex, tx, ty, tab_w, th,
                           win->width, win->height, 1.0f);

            // Per-tab close button (right edge of tab)
            {
                int32_t cbx = tx + (int32_t)tab_w - DOCK_TAB_CLOSE_PAD - DOCK_TAB_CLOSE_SIZE;
                int32_t cby = ty + (int32_t)(th - DOCK_TAB_CLOSE_SIZE) / 2;

                int skip_close = 0;
                if (node->y == 0) {
                    int32_t win_btn_left = (int32_t)win->width
                        - 3 * (DOCK_BTN_SIZE + DOCK_BTN_PAD) - DOCK_BTN_PAD;
                    if (cbx + DOCK_TAB_CLOSE_SIZE > win_btn_left)
                        skip_close = 1;
                }

                if (!skip_close && !is_drag_source) {
                    int close_hovered = (dock->hover.node == node &&
                                         dock->hover.tab_index == t &&
                                         dock->hover.type == DOCK_HOVER_TAB_CLOSE);
                    DongGPUTexture close_tex = close_hovered
                        ? dock->tex_close_hover_bg
                        : dock->tex_btn_close;
                    dock_blit_rect(dock, pass, close_tex,
                                   cbx, cby, DOCK_TAB_CLOSE_SIZE, DOCK_TAB_CLOSE_SIZE,
                                   win->width, win->height, 1.0f);
                }
            }

            // Blit title text centered vertically in the tab
            dong_dock_pane_t* tab_pane = &dock->panes[pi];
            if (tab_pane->alive && !is_drag_source) {
                dock_render_title_texture(dock, tab_pane);
                if (tab_pane->title_tex && tab_pane->title_tex_w > 0) {
                    uint32_t text_w = tab_pane->title_tex_w;
                    uint32_t text_h = tab_pane->title_tex_h;
                    uint32_t reserve = DOCK_TAB_CLOSE_SIZE + DOCK_TAB_CLOSE_PAD + 4;
                    uint32_t max_text_w = (tab_w > reserve) ? (tab_w - reserve) : 1;
                    if (text_w > max_text_w) text_w = max_text_w;
                    int32_t text_x = tx + 4;
                    int32_t text_y = ty + (int32_t)(th - text_h) / 2;

                    dock_blit_rect(dock, pass, tab_pane->title_tex,
                                   text_x, text_y, text_w, text_h,
                                   win->width, win->height, 1.0f);
                }
            }
        }

        // --- Pane content (below title bar) ---
        int pi = node->pane_indices[node->active_tab];
        if (pi < 0 || pi >= dock->pane_count) return;
        dong_dock_pane_t* pane = &dock->panes[pi];
        if (!pane->alive || !pane->offscreen_tex) return;

        int32_t cx, cy;
        uint32_t cw, ch;
        dock_leaf_content_rect(node, &cx, &cy, &cw, &ch);

        dock_blit_rect(dock, pass, pane->offscreen_tex,
                       cx, cy, cw, ch,
                       win->width, win->height, 1.0f);
        return;
    }

    dock_blit_tree(node->children[0], dock, pass, win);
    dock_blit_tree(node->children[1], dock, pass, win);
}

static void dock_blit_window_buttons(dong_dock_t* dock,
                                     GpuRenderPassEncoder pass,
                                     dong_dock_window_t* win)
{
    int32_t by = (DOCK_TITLE_BAR_HEIGHT - DOCK_BTN_SIZE) / 2;
    int32_t bx = (int32_t)win->width - DOCK_BTN_PAD - DOCK_BTN_SIZE;
    int is_hover_win = (dock->hover.window_index == win->index);

    // Close button (rightmost, red)
    DongGPUTexture close_tex = (is_hover_win && dock->hover.type == DOCK_HOVER_WIN_CLOSE)
        ? dock->tex_close_hover_bg : dock->tex_btn_close;
    dock_blit_rect(dock, pass, close_tex, bx, by, DOCK_BTN_SIZE, DOCK_BTN_SIZE,
                   win->width, win->height, 1.0f);
    bx -= (DOCK_BTN_SIZE + DOCK_BTN_PAD);

    // Maximize indicator
    DongGPUTexture max_tex = (is_hover_win && dock->hover.type == DOCK_HOVER_WIN_MAXIMIZE)
        ? dock->tex_btn_hover : dock->tex_btn_maximize;
    dock_blit_rect(dock, pass, max_tex, bx, by, DOCK_BTN_SIZE, DOCK_BTN_SIZE,
                   win->width, win->height, 1.0f);
    bx -= (DOCK_BTN_SIZE + DOCK_BTN_PAD);

    // Minimize indicator
    DongGPUTexture min_tex = (is_hover_win && dock->hover.type == DOCK_HOVER_WIN_MINIMIZE)
        ? dock->tex_btn_hover : dock->tex_btn_minimize;
    dock_blit_rect(dock, pass, min_tex, bx, by, DOCK_BTN_SIZE, DOCK_BTN_SIZE,
                   win->width, win->height, 1.0f);
}

static void dock_blit_dividers(dock_node_t* node, dong_dock_t* dock,
                               GpuRenderPassEncoder pass,
                               dong_dock_window_t* win)
{
    if (!node || node->type == DOCK_NODE_LEAF) return;

    int is_active = (dock->divider.state == DOCK_DIV_DRAGGING && dock->divider.node == node) ||
                    (dock->hover.type == DOCK_HOVER_DIVIDER && dock->hover.node == node);
    DongGPUTexture div_tex = is_active ? dock->tex_divider_hover : dock->tex_divider;

    if (node->type == DOCK_NODE_SPLIT_H) {
        int32_t dx = node->children[0]->x + (int32_t)node->children[0]->w
                     - (int32_t)(DOCK_DIVIDER_THICKNESS / 2);
        dock_blit_rect(dock, pass, div_tex, dx, node->y, DOCK_DIVIDER_THICKNESS, node->h,
                       win->width, win->height, 1.0f);
    } else {
        int32_t dy = node->children[0]->y + (int32_t)node->children[0]->h
                     - (int32_t)(DOCK_DIVIDER_THICKNESS / 2);
        dock_blit_rect(dock, pass, div_tex, node->x, dy, node->w, DOCK_DIVIDER_THICKNESS,
                       win->width, win->height, 1.0f);
    }

    dock_blit_dividers(node->children[0], dock, pass, win);
    dock_blit_dividers(node->children[1], dock, pass, win);
}

static void dock_blit_drop_indicator(dong_dock_t* dock,
                                     GpuRenderPassEncoder pass,
                                     dong_dock_window_t* win)
{
    if (dock->drag.state != DOCK_DRAG_ACTIVE) return;
    if (dock->drag.hover_window_index != win->index) return;
    if (dock->drag.drop_zone == DOCK_DROP_NONE) return;
    if (dock->drag.target_w == 0 || dock->drag.target_h == 0) return;

    dock_blit_rect(dock, pass, dock->tex_drop_indicator,
                   dock->drag.target_x, dock->drag.target_y,
                   dock->drag.target_w, dock->drag.target_h,
                   win->width, win->height, 0.55f);
}

static void dock_blit_reorder_indicator(dong_dock_t* dock,
                                        GpuRenderPassEncoder pass,
                                        dong_dock_window_t* win)
{
    if (dock->drag.state != DOCK_DRAG_ACTIVE) return;
    if (dock->drag.reorder_insert_pos < 0) return;
    if (dock->drag.hover_window_index != win->index) return;

    int src_pi = dock->drag.source_pane_index;
    if (src_pi < 0 || src_pi >= dock->pane_count) return;

    dock_node_t* leaf = dock_node_find_leaf(win->root, src_pi);
    if (!leaf || leaf->type != DOCK_NODE_LEAF || leaf->pane_count <= 1) return;

    uint32_t tab_w = dock_tab_width(leaf);
    int pos = dock->drag.reorder_insert_pos;

    int32_t ix = leaf->x + DOCK_TAB_PAD + (int32_t)(pos * (tab_w + DOCK_TAB_PAD))
                 - (int32_t)(DOCK_TAB_PAD / 2);
    int32_t iy = leaf->y + 2;
    uint32_t ih = DOCK_TITLE_BAR_HEIGHT - 4;

    dock_blit_rect(dock, pass, dock->tex_focus_border, ix, iy, 3, ih,
                   win->width, win->height, 1.0f);
}

static void dock_blit_drag_ghost(dong_dock_t* dock,
                                 GpuRenderPassEncoder pass,
                                 dong_dock_window_t* win)
{
    if (dock->drag.state != DOCK_DRAG_ACTIVE) return;
    int src_pi = dock->drag.source_pane_index;
    if (src_pi < 0 || src_pi >= dock->pane_count) return;
    dong_dock_pane_t* pane = &dock->panes[src_pi];
    if (!pane->alive) return;

    int target_wi = dock->drag.hover_window_index;
    if (target_wi < 0) target_wi = dock->drag.source_window_index;
    if (target_wi != win->index) return;

    int32_t ghost_x = dock->drag.current_x - 40;
    int32_t ghost_y = dock->drag.current_y - 10;
    uint32_t ghost_w = 120;
    uint32_t ghost_h = DOCK_TITLE_BAR_HEIGHT - 4;

    if (ghost_x < 0) ghost_x = 0;
    if (ghost_y < 0) ghost_y = 0;
    if (ghost_x + (int32_t)ghost_w > (int32_t)win->width)
        ghost_x = (int32_t)win->width - (int32_t)ghost_w;
    if (ghost_y + (int32_t)ghost_h > (int32_t)win->height)
        ghost_y = (int32_t)win->height - (int32_t)ghost_h;

    // Ghost tab background
    dock_blit_rect(dock, pass, dock->tex_tab_active,
                   ghost_x, ghost_y, ghost_w, ghost_h,
                   win->width, win->height, 0.9f);

    // Ghost border (1px accent color frame)
    dock_blit_rect(dock, pass, dock->tex_focus_border, ghost_x, ghost_y, ghost_w, 1,
                   win->width, win->height, 1.0f);
    dock_blit_rect(dock, pass, dock->tex_focus_border, ghost_x, ghost_y + (int32_t)ghost_h - 1, ghost_w, 1,
                   win->width, win->height, 1.0f);
    dock_blit_rect(dock, pass, dock->tex_focus_border, ghost_x, ghost_y, 1, ghost_h,
                   win->width, win->height, 1.0f);
    dock_blit_rect(dock, pass, dock->tex_focus_border, ghost_x + (int32_t)ghost_w - 1, ghost_y, 1, ghost_h,
                   win->width, win->height, 1.0f);

    // Ghost title text
    dock_render_title_texture(dock, pane);
    if (pane->title_tex && pane->title_tex_w > 0) {
        uint32_t text_w = pane->title_tex_w;
        uint32_t text_h = pane->title_tex_h;
        if (text_w > ghost_w - 8) text_w = ghost_w - 8;
        int32_t text_x = ghost_x + 4;
        int32_t text_y = ghost_y + (int32_t)(ghost_h - text_h) / 2;

        dock_blit_rect(dock, pass, pane->title_tex, text_x, text_y, text_w, text_h,
                       win->width, win->height, 1.0f);
    }
}

static void dock_blit_focus_border(dong_dock_t* dock,
                                   GpuRenderPassEncoder pass,
                                   dong_dock_window_t* win)
{
    if (dock->focused_pane_index < 0) return;
    if (dock->focused_pane_index >= dock->pane_count) return;
    dong_dock_pane_t* fp = &dock->panes[dock->focused_pane_index];
    if (!fp->alive || fp->window_index != win->index) return;

    dock_node_t* leaf = dock_node_find_leaf(win->root, dock->focused_pane_index);
    if (!leaf) return;

    int32_t bw = DOCK_FOCUS_BORDER_W;
    int32_t nx = leaf->x, ny = leaf->y;
    uint32_t nw = leaf->w, nh = leaf->h;

    dock_blit_rect(dock, pass, dock->tex_focus_border, nx, ny, nw, (uint32_t)bw,
                   win->width, win->height, 1.0f);
    dock_blit_rect(dock, pass, dock->tex_focus_border, nx, ny + (int32_t)nh - bw, nw, (uint32_t)bw,
                   win->width, win->height, 1.0f);
    if (nh > (uint32_t)(2 * bw)) {
        dock_blit_rect(dock, pass, dock->tex_focus_border, nx, ny + bw, (uint32_t)bw, nh - 2 * (uint32_t)bw,
                       win->width, win->height, 1.0f);
        dock_blit_rect(dock, pass, dock->tex_focus_border, nx + (int32_t)nw - bw, ny + bw,
                       (uint32_t)bw, nh - 2 * (uint32_t)bw,
                       win->width, win->height, 1.0f);
    }
}

// =============================================================================
// Public Render Entrypoint
// =============================================================================

DONG_APPCORE_API void dong_dock_render(dong_dock_t* dock) {
    if (!dock || !dock->driver || !dock->platform.device || !dock->platform.queue) return;

    for (int wi = 0; wi < dock->window_count; wi++) {
        dong_dock_window_t* wn = &dock->windows[wi];
        if (!wn->alive || !wn->window || !wn->surface || !wn->root) continue;

        uint32_t cur_w = gpuWindowGetWidthInPixels((GpuWindow)wn->window);
        uint32_t cur_h = gpuWindowGetHeightInPixels((GpuWindow)wn->window);
        if (cur_w == 0 || cur_h == 0) continue;

        if (cur_w != wn->width || cur_h != wn->height) {
            gpuQueueWaitOnHost((GpuCommandQueue)dock->platform.queue);
            wn->width = cur_w;
            wn->height = cur_h;
            (void)gpuSurfaceConfigure((GpuSurface)wn->surface, wn->width, wn->height,
                                      (GpuFormat)dock->platform.surface_fmt, true);
        }

        // Layout split tree
        dock_node_layout(wn->root, 0, 0, wn->width, wn->height);

        // Offscreen render active panes
        dock_render_tree(dock, wn->root);

        // Acquire swapchain image and composite in one render pass
        GpuSurfaceTexture backbuffer = NULL;
        if (gpuSurfaceAcquireNextImage((GpuSurface)wn->surface, &backbuffer) != GPU_SUCCESS || !backbuffer) {
            continue;
        }

        GpuCommandEncoder encoder = gpuBeginCommandEncoder(
            (GpuDevice)dock->platform.device, (GpuCommandQueue)dock->platform.queue);
        if (!encoder) {
            gpuSurfaceTextureRelease(backbuffer);
            continue;
        }

        GpuRenderPassColorAttachment color_att;
        memset(&color_att, 0, sizeof(color_att));
        color_att.attachment = backbuffer;
        color_att.loadOp = GPU_LOAD_OP_CLEAR;
        color_att.storeOp = GPU_STORE_OP_STORE;
        color_att.clearValue[0] = 0.08f;
        color_att.clearValue[1] = 0.08f;
        color_att.clearValue[2] = 0.12f;
        color_att.clearValue[3] = 1.0f;

        GpuRenderPassDesc rp_desc;
        memset(&rp_desc, 0, sizeof(rp_desc));
        rp_desc.colorAttachmentCount = 1;
        rp_desc.colorAttachments = &color_att;
        rp_desc.depthAttachment = NULL;

        GpuRenderPassEncoder pass = gpuCmdBeginRenderPass(encoder, &rp_desc);
        if (pass) {
            gpuCmdSetViewport(pass, 0.0f, 0.0f, (float)wn->width, (float)wn->height);

            dock_blit_tree(wn->root, dock, pass, wn);
            dock_blit_dividers(wn->root, dock, pass, wn);
            dock_blit_window_buttons(dock, pass, wn);
            dock_blit_focus_border(dock, pass, wn);
            dock_blit_drop_indicator(dock, pass, wn);
            dock_blit_reorder_indicator(dock, pass, wn);
            dock_blit_drag_ghost(dock, pass, wn);

            gpuCmdEndRenderPass(pass);
        }

        GpuCommandBuffer cmd = gpuFinishCommandEncoder(encoder);
        if (cmd) {
            gpuQueueSubmit((GpuCommandQueue)dock->platform.queue, 1, &cmd);
        }

        gpuSurfacePresent((GpuSurface)wn->surface);
        gpuSurfaceTextureRelease(backbuffer);
    }
}
