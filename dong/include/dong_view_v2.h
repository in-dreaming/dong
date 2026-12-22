/**
 * @file dong_view_v2.h
 * @brief Public C11/C++20 lifecycle API for per-View DongViewV2 instances.
 *
 * Strictly standalone: no SDL, QuickJS, Lexbor, Yoga, FreeType, or C++ stdlib deps.
 */

#ifndef DONG_VIEW_V2_H
#define DONG_VIEW_V2_H

#include "dong_dom_abi.h"
#include "dong_taffy.h"
#include "dong_tsfg_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Optional leaf-measurement callback invoked during Taffy layout. */
typedef void (*DongMeasureTextCallback)(void* user_data,
                                        DongView* view,
                                        DongNodeHandle node,
                                        float known_w,
                                        float known_h,
                                        float avail_w,
                                        float avail_h,
                                        uint32_t w_kind,
                                        uint32_t h_kind,
                                        float* out_w,
                                        float* out_h);

/** Lifecycle & runtime exports for per-View DongViewV2 (zero global state). */
DONG_API DongView* dong_view_v2_create(uint32_t viewport_w, uint32_t viewport_h);
DONG_API void dong_view_v2_destroy(DongView* view);
DONG_API DongResult dong_view_v2_resize(DongView* view, uint32_t viewport_w, uint32_t viewport_h);
DONG_API DongResult dong_view_v2_load_html(DongView* view, DongStringView html_utf8);
DONG_API DongResult dong_view_v2_layout(DongView* view);
DONG_API DongResult dong_view_v2_get_layout(const DongView* view,
                                            DongNodeHandle node,
                                            DongTaffyLayout* out_layout);
DONG_API DongResult dong_view_v2_set_measure_callback(DongView* view,
                                                      DongMeasureTextCallback cb,
                                                      void* user_data);
DONG_API DongResult dong_view_v2_tick_events(DongView* view);
DONG_API DongResult dong_view_v2_set_modal_dialog(DongView* view, DongNodeHandle dialog_node);
DONG_API DongResult dong_view_v2_get_modal_dialog(const DongView* view, DongNodeHandle* out_node);
DONG_API DongResult dong_view_v2_set_focus(DongView* view, DongNodeHandle node);
DONG_API DongResult dong_view_v2_get_focus(const DongView* view, DongNodeHandle* out_node);

/** Resource root, dirty state, hit-testing & input interaction exports. */
DONG_API DongResult dong_view_v2_set_resource_root(DongView* view, DongStringView root_utf8);
DONG_API DongResult dong_view_v2_get_resource_root(const DongView* view, DongStringView* out_root);
DONG_API DongBool dong_view_v2_is_dirty(const DongView* view);
DONG_API void dong_view_v2_mark_dirty(DongView* view);
DONG_API DongResult dong_view_v2_hit_test(const DongView* view,
                                          int32_t x,
                                          int32_t y,
                                          DongBool ignore_transparent_root,
                                          DongNodeHandle* out_node);
DONG_API DongResult dong_view_v2_send_mouse_move(DongView* view, int32_t x, int32_t y);
DONG_API DongResult dong_view_v2_send_mouse_button(DongView* view,
                                                   int32_t button,
                                                   int32_t pressed,
                                                   int32_t x,
                                                   int32_t y);
DONG_API DongResult dong_view_v2_send_mouse_wheel(DongView* view,
                                                  int32_t x,
                                                  int32_t y,
                                                  float delta_x,
                                                  float delta_y);
DONG_API DongResult dong_view_v2_send_key(DongView* view, uint32_t key_code, int32_t pressed);
DONG_API DongResult dong_view_v2_send_text(DongView* view, DongStringView text_utf8);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* DONG_VIEW_V2_H */
