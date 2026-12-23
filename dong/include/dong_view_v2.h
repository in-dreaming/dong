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
#include "dong_video_provider.h"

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

/** Returns DONG_TRUE when <html> has transparent background and <body> is styled as a rounded card. */
DONG_API DongBool dong_view_v2_wants_transparent_canvas(const DongView* view);

/** Returns DONG_TRUE when the currently focused node is an editable <input> or <textarea>. */
DONG_API DongBool dong_view_v2_has_focused_text_input(const DongView* view);

/** Pre-edit IME text composition & candidate window anchor geometry. */
DONG_API DongResult dong_view_v2_set_text_composition(DongView* view,
                                                      DongStringView text,
                                                      int32_t cursor_chars,
                                                      int32_t sel_len_chars);
DONG_API DongResult dong_view_v2_clear_text_composition(DongView* view);
DONG_API DongResult dong_view_v2_get_ime_caret_rect(const DongView* view,
                                                    float* out_x,
                                                    float* out_y,
                                                    float* out_w,
                                                    float* out_h);

/** Configure `@media (prefers-color-scheme: dark|light)` evaluation for this view. */
DONG_API DongResult dong_view_v2_set_color_scheme(DongView* view, uint32_t is_dark);

/**
 * Advance per-view time-based subsystems (video playback, CSS animations/transitions).
 * Returns DONG_TRUE when visual or layout state changed and requires re-rendering.
 */
DONG_API DongBool dong_view_v2_tick(DongView* view, double dt_seconds);

/** Set a custom DongVideoProvider for `<video>` playback in this view (NULL restores platform default). */
DONG_API DongResult dong_view_v2_set_video_provider(DongView* view,
                                                    const DongVideoProvider* provider);

/** Programmatic `<video>` controls & state inspection. */
DONG_API DongResult dong_view_v2_video_play(DongView* view, DongNodeHandle video_node);
DONG_API DongResult dong_view_v2_video_pause(DongView* view, DongNodeHandle video_node);
DONG_API DongResult dong_view_v2_video_seek(DongView* view,
                                            DongNodeHandle video_node,
                                            double seconds);
DONG_API DongResult dong_view_v2_video_get_state(const DongView* view,
                                                 DongNodeHandle video_node,
                                                 double* out_current_time,
                                                 double* out_duration,
                                                 DongBool* out_paused,
                                                 DongBool* out_ended);

/** Live reload file watcher (HTML + referenced <link rel="stylesheet"> CSS files). */
DONG_API DongResult dong_view_v2_enable_live_reload(DongView* view, DongStringView html_file_path);
DONG_API DongBool dong_view_v2_poll_live_reload(DongView* view);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* DONG_VIEW_V2_H */
