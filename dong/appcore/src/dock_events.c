// dock_events.c - Dock event polling, routing, and chrome interaction (in-dreaming/gpu native)

#include "dock_internal.h"
#include "appcore_time.h"

#include <string.h>

static void dock_set_cursor(dong_dock_t* dock, const char* css_cursor) {
    if (!dock || !css_cursor) return;
    if (dock->current_cursor && strcmp(dock->current_cursor, css_cursor) == 0) return;
    dock->current_cursor = css_cursor;
    dong_gpu_app_platform_set_cursor(&dock->platform, css_cursor);
}

static void dock_forward_event_to_engine(dong_engine_t* engine,
                                         const dong_app_event_t* ev) {
    if (!engine || !ev) return;
    switch (ev->type) {
    case DONG_APP_EVENT_WINDOW_RESIZED:
        dong_engine_resize(engine, ev->window_resized.width, ev->window_resized.height);
        break;
    case DONG_APP_EVENT_MOUSE_MOVE:
        dong_engine_send_mouse_move(engine, ev->mouse_move.x, ev->mouse_move.y);
        break;
    case DONG_APP_EVENT_MOUSE_BUTTON:
        dong_engine_send_mouse_move(engine, ev->mouse_button.x, ev->mouse_button.y);
        dong_engine_send_mouse_button(engine, ev->mouse_button.button, ev->mouse_button.pressed);
        break;
    case DONG_APP_EVENT_MOUSE_WHEEL:
        dong_engine_send_mouse_move(engine, ev->mouse_wheel.x, ev->mouse_wheel.y);
        dong_engine_send_mouse_wheel(engine, ev->mouse_wheel.delta_x, ev->mouse_wheel.delta_y);
        break;
    case DONG_APP_EVENT_KEY:
        dong_engine_send_key(engine, ev->key.key_code, ev->key.pressed);
        break;
    case DONG_APP_EVENT_TEXT:
        dong_engine_send_text(engine, ev->text.text);
        break;
    case DONG_APP_EVENT_TEXT_EDITING:
        dong_engine_send_text_editing(engine, ev->text_editing.text,
                                       ev->text_editing.cursor,
                                       ev->text_editing.selection_length);
        break;
    default:
        break;
    }
}

// =============================================================================
// Poll Events
// =============================================================================

DONG_APPCORE_API int dong_dock_poll_events(dong_dock_t* dock) {
    if (!dock) return 0;

    dong_dock_window_t* win = (dock->window_count > 0 && dock->windows[0].alive)
        ? &dock->windows[0]
        : NULL;

    for (int iter = 0; iter < 64; ++iter) {
        dong_app_event_t ev;
        int alive = dong_gpu_app_platform_poll_event(&dock->platform, &ev, NULL);
        if (!alive || ev.type == DONG_APP_EVENT_QUIT) {
            dock->running = 0;
            return 0;
        }
        if (ev.type == DONG_APP_EVENT_NONE) {
            break;
        }

        if (ev.type == DONG_APP_EVENT_WINDOW_RESIZED && win) {
            win->width = ev.window_resized.width;
            win->height = ev.window_resized.height;
            continue;
        }

        if (!win) continue;

        // Mouse events: hit-test dividers, title bars, tabs, and pane content
        if (ev.type == DONG_APP_EVENT_MOUSE_MOVE ||
            ev.type == DONG_APP_EVENT_MOUSE_BUTTON ||
            ev.type == DONG_APP_EVENT_MOUSE_WHEEL)
        {
            int32_t mx, my;
            if (ev.type == DONG_APP_EVENT_MOUSE_MOVE) {
                mx = ev.mouse_move.x; my = ev.mouse_move.y;
            } else if (ev.type == DONG_APP_EVENT_MOUSE_BUTTON) {
                mx = ev.mouse_button.x; my = ev.mouse_button.y;
            } else {
                mx = ev.mouse_wheel.x; my = ev.mouse_wheel.y;
            }

            if (win->root) {
                dock_node_layout(win->root, 0, 0, win->width, win->height);
            }

            // --- Divider drag interaction (priority over tab drag) ---
            if (dock->divider.state == DOCK_DIV_DRAGGING) {
                if (ev.type == DONG_APP_EVENT_MOUSE_MOVE) {
                    dock_node_t* dn = dock->divider.node;
                    if (dn) {
                        float new_ratio;
                        uint32_t dim;
                        if (dn->type == DOCK_NODE_SPLIT_H) {
                            new_ratio = (dn->w > 0) ? (float)(mx - dn->x) / (float)dn->w : 0.5f;
                            dim = dn->w;
                        } else {
                            new_ratio = (dn->h > 0) ? (float)(my - dn->y) / (float)dn->h : 0.5f;
                            dim = dn->h;
                        }
                        float min_ratio = (dim > 0) ? (float)DOCK_MIN_PANE_SIZE / (float)dim : 0.05f;
                        float max_ratio = 1.0f - min_ratio;
                        if (min_ratio > 0.45f) min_ratio = 0.45f;
                        if (max_ratio < 0.55f) max_ratio = 0.55f;
                        if (new_ratio < min_ratio) new_ratio = min_ratio;
                        if (new_ratio > max_ratio) new_ratio = max_ratio;
                        dn->ratio = new_ratio;
                    }
                    continue;
                }
                if (ev.type == DONG_APP_EVENT_MOUSE_BUTTON &&
                    ev.mouse_button.button == 1 &&
                    ev.mouse_button.pressed == 0) {
                    dock->divider.state = DOCK_DIV_IDLE;
                    dock->divider.node = NULL;
                    dock_set_cursor(dock, "default");
                    continue;
                }
            }

            // Divider click / double-click detection
            if (dock->drag.state == DOCK_DRAG_NONE &&
                dock->divider.state != DOCK_DIV_DRAGGING &&
                ev.type == DONG_APP_EVENT_MOUSE_BUTTON &&
                ev.mouse_button.button == 1 &&
                ev.mouse_button.pressed == 1)
            {
                dock_node_t* div_hit = win->root
                    ? dock_node_hit_test_divider(win->root, mx, my) : NULL;

                if (div_hit) {
                    uint64_t now_ms = appcore_now_ms();
                    if (dock->divider.last_click_node == div_hit &&
                        now_ms - dock->divider.last_click_time < 400) {
                        div_hit->ratio = 0.5f;
                        dock->divider.last_click_time = 0;
                        dock->divider.last_click_node = NULL;
                    } else {
                        dock->divider.state = DOCK_DIV_DRAGGING;
                        dock->divider.node = div_hit;
                        dock->divider.window_index = win->index;
                        dock->divider.last_click_time = now_ms;
                        dock->divider.last_click_node = div_hit;
                        dock_set_cursor(dock, div_hit->type == DOCK_NODE_SPLIT_H
                                                  ? "ew-resize"
                                                  : "ns-resize");
                    }
                    continue;
                }
            }

            // --- Handle active tab drag ---
            if (dock->drag.state != DOCK_DRAG_NONE) {
                if (ev.type == DONG_APP_EVENT_MOUSE_MOVE) {
                    dock_update_drag(dock, win->index, mx, my);
                    continue;
                }
                if (ev.type == DONG_APP_EVENT_MOUSE_BUTTON &&
                    ev.mouse_button.button == 1 &&
                    ev.mouse_button.pressed == 0) {
                    dock_update_drag(dock, win->index, mx, my);
                    dock_finish_drag(dock);
                    continue;
                }
            }

            dock_node_t* hit = win->root ? dock_node_hit_test(win->root, mx, my) : NULL;

            // --- Update hover state and cursor on mouse move ---
            if (ev.type == DONG_APP_EVENT_MOUSE_MOVE &&
                dock->drag.state == DOCK_DRAG_NONE &&
                dock->divider.state != DOCK_DIV_DRAGGING)
            {
                dock->hover.type = DOCK_HOVER_NONE;
                dock->hover.window_index = win->index;
                dock->hover.node = NULL;
                dock->hover.tab_index = -1;

                dock_node_t* div_hit = win->root
                    ? dock_node_hit_test_divider(win->root, mx, my) : NULL;
                if (div_hit) {
                    dock->hover.type = DOCK_HOVER_DIVIDER;
                    dock->hover.node = div_hit;
                    dock_set_cursor(dock, div_hit->type == DOCK_NODE_SPLIT_H
                                              ? "ew-resize"
                                              : "ns-resize");
                } else {
                    dock_set_cursor(dock, "default");
                    if (hit && hit->pane_count > 0 && (my - hit->y) < DOCK_TITLE_BAR_HEIGHT) {
                        int32_t by_btn = (DOCK_TITLE_BAR_HEIGHT - DOCK_BTN_SIZE) / 2;
                        int32_t bx_btn = (int32_t)win->width - DOCK_BTN_PAD - DOCK_BTN_SIZE;
                        if (mx >= bx_btn && mx < bx_btn + DOCK_BTN_SIZE &&
                            my >= by_btn && my < by_btn + DOCK_BTN_SIZE) {
                            dock->hover.type = DOCK_HOVER_WIN_CLOSE;
                        } else {
                            bx_btn -= (DOCK_BTN_SIZE + DOCK_BTN_PAD);
                            if (mx >= bx_btn && mx < bx_btn + DOCK_BTN_SIZE &&
                                my >= by_btn && my < by_btn + DOCK_BTN_SIZE) {
                                dock->hover.type = DOCK_HOVER_WIN_MAXIMIZE;
                            } else {
                                bx_btn -= (DOCK_BTN_SIZE + DOCK_BTN_PAD);
                                if (mx >= bx_btn && mx < bx_btn + DOCK_BTN_SIZE &&
                                    my >= by_btn && my < by_btn + DOCK_BTN_SIZE) {
                                    dock->hover.type = DOCK_HOVER_WIN_MINIMIZE;
                                }
                            }
                        }

                        if (dock->hover.type == DOCK_HOVER_NONE) {
                            uint32_t tab_w = dock_tab_width(hit);
                            if (tab_w > 0) {
                                for (int t = 0; t < hit->pane_count; t++) {
                                    int32_t tx = hit->x + DOCK_TAB_PAD + (int32_t)(t * (tab_w + DOCK_TAB_PAD));
                                    int32_t ty_tab = hit->y + 2;
                                    uint32_t th = DOCK_TITLE_BAR_HEIGHT - 4;
                                    if (mx >= tx && mx < tx + (int32_t)tab_w &&
                                        my >= ty_tab && my < ty_tab + (int32_t)th) {
                                        int32_t cbx = tx + (int32_t)tab_w - DOCK_TAB_CLOSE_PAD - DOCK_TAB_CLOSE_SIZE;
                                        int32_t cby = ty_tab + (int32_t)(th - DOCK_TAB_CLOSE_SIZE) / 2;
                                        if (mx >= cbx && mx < cbx + DOCK_TAB_CLOSE_SIZE &&
                                            my >= cby && my < cby + DOCK_TAB_CLOSE_SIZE) {
                                            dock->hover.type = DOCK_HOVER_TAB_CLOSE;
                                        } else {
                                            dock->hover.type = DOCK_HOVER_TAB;
                                        }
                                        dock->hover.node = hit;
                                        dock->hover.tab_index = t;
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
            }

            if (hit && hit->pane_count > 0) {
                int32_t local_y = my - hit->y;

                // --- Title bar area ---
                if (local_y < DOCK_TITLE_BAR_HEIGHT) {
                    if (ev.type == DONG_APP_EVENT_MOUSE_BUTTON &&
                        ev.mouse_button.button == 1 &&
                        ev.mouse_button.pressed == 1)
                    {
                        // Check window close button (top-right corner)
                        {
                            int32_t by = (DOCK_TITLE_BAR_HEIGHT - DOCK_BTN_SIZE) / 2;
                            int32_t bx = (int32_t)win->width - DOCK_BTN_PAD - DOCK_BTN_SIZE;

                            if (mx >= bx && mx < bx + DOCK_BTN_SIZE &&
                                my >= by && my < by + DOCK_BTN_SIZE) {
                                if (win->is_primary) {
                                    dock->running = 0;
                                    return 0;
                                }
                                if (!dock->window_close_cb ||
                                    dock->window_close_cb(win, dock->window_close_ud)) {
                                    for (int i = 0; i < dock->pane_count; i++) {
                                        dong_dock_pane_t* p = &dock->panes[i];
                                        if (!p->alive || p->window_index != win->index) continue;
                                        if (p->engine) dong_engine_destroy(p->engine);
                                        if (p->offscreen_tex && dock->driver)
                                            dong_gpu_destroy_texture(dock->driver, p->offscreen_tex);
                                        if (p->title_tex && dock->driver)
                                            dong_gpu_destroy_texture(dock->driver, p->title_tex);
                                        p->alive = 0;
                                        p->engine = NULL;
                                        p->offscreen_tex = NULL;
                                        p->title_tex = NULL;
                                    }
                                    dock_node_free(win->root);
                                    win->root = NULL;
                                    dock_destroy_secondary_window(dock, win);
                                }
                                continue;
                            }
                        }

                        // Check per-tab close buttons
                        {
                            uint32_t tab_w = dock_tab_width(hit);
                            if (tab_w > 0) {
                                for (int t = 0; t < hit->pane_count; t++) {
                                    int32_t tx = hit->x + DOCK_TAB_PAD + (int32_t)(t * (tab_w + DOCK_TAB_PAD));
                                    int32_t ty = hit->y + 2;
                                    uint32_t th = DOCK_TITLE_BAR_HEIGHT - 4;
                                    int32_t cbx = tx + (int32_t)tab_w - DOCK_TAB_CLOSE_PAD - DOCK_TAB_CLOSE_SIZE;
                                    int32_t cby = ty + (int32_t)(th - DOCK_TAB_CLOSE_SIZE) / 2;
                                    if (mx >= cbx && mx < cbx + DOCK_TAB_CLOSE_SIZE &&
                                        my >= cby && my < cby + DOCK_TAB_CLOSE_SIZE) {
                                        int pi = hit->pane_indices[t];
                                        if (pi >= 0 && pi < dock->pane_count &&
                                            dock->panes[pi].alive) {
                                            dong_dock_remove_pane(dock, &dock->panes[pi]);
                                        }
                                        goto title_bar_handled;
                                    }
                                }
                            }
                        }

                        // Compute which tab was clicked
                        int32_t local_x = mx - hit->x - DOCK_TAB_PAD;
                        uint32_t tab_w = dock_tab_width(hit);
                        int tab_idx = -1;
                        if (local_x >= 0 && tab_w > 0) {
                            tab_idx = local_x / (int32_t)(tab_w + DOCK_TAB_PAD);
                            if (tab_idx >= hit->pane_count) tab_idx = -1;
                        }

                        if (tab_idx >= 0) {
                            hit->active_tab = tab_idx;
                            int pi = hit->pane_indices[tab_idx];
                            dock->focused_pane_index = pi;

                            dock->drag.state = DOCK_DRAG_PENDING;
                            dock->drag.source_pane_index = pi;
                            dock->drag.source_window_index = win->index;
                            dock->drag.source_tab_index = tab_idx;
                            dock->drag.start_x = mx;
                            dock->drag.start_y = my;
                            dock->drag.current_x = mx;
                            dock->drag.current_y = my;
                            dock->drag.hover_window_index = win->index;
                            dock->drag.drop_zone = DOCK_DROP_NONE;
                        }
                    }
                    title_bar_handled:
                    continue;
                }

                // --- Content area (below title bar) ---
                int pi = hit->pane_indices[hit->active_tab];
                if (pi >= 0 && pi < dock->pane_count && dock->panes[pi].alive) {
                    dong_dock_pane_t* target = &dock->panes[pi];

                    int32_t lx = mx - hit->x;
                    int32_t ly = my - hit->y - DOCK_TITLE_BAR_HEIGHT;

                    dong_app_event_t local = ev;
                    if (local.type == DONG_APP_EVENT_MOUSE_MOVE) {
                        local.mouse_move.x = lx;
                        local.mouse_move.y = ly;
                    } else if (local.type == DONG_APP_EVENT_MOUSE_BUTTON) {
                        local.mouse_button.x = lx;
                        local.mouse_button.y = ly;
                        dock->focused_pane_index = pi;
                    } else {
                        local.mouse_wheel.x = lx;
                        local.mouse_wheel.y = ly;
                    }

                    dock_forward_event_to_engine(target->engine, &local);
                }
            }
        }
        // Key/text events: route to focused pane
        else if (ev.type == DONG_APP_EVENT_KEY ||
                 ev.type == DONG_APP_EVENT_TEXT ||
                 ev.type == DONG_APP_EVENT_TEXT_EDITING)
        {
            if (dock->focused_pane_index >= 0 &&
                dock->focused_pane_index < dock->pane_count &&
                dock->panes[dock->focused_pane_index].alive)
            {
                dock_forward_event_to_engine(
                    dock->panes[dock->focused_pane_index].engine, &ev);
            }
        }
    }

    // Frame timing
    double now_sec = appcore_now_sec();
    dock->delta_time = (float)(now_sec - dock->last_frame_sec);
    if (dock->delta_time < 0.0f) dock->delta_time = 0.0f;
    if (dock->delta_time > 0.25f) dock->delta_time = 0.25f;
    dock->last_frame_sec = now_sec;

    return dock->running;
}
