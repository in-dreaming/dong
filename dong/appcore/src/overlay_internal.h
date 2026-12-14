#ifndef OVERLAY_INTERNAL_H
#define OVERLAY_INTERNAL_H

#include "dong_overlay.h"
#include "dong.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Internal helper: return the shared dong_context_t owned by dong_app_t (may be NULL).
dong_context_t* dong_app_get_context_internal(dong_app_t* app);

// Internal helper: mark that a subsystem (e.g. Scene3D or Overlay) already presented
// the current frame to the swapchain so dong_app_present() will not clobber it.
void dong_app_mark_frame_presented_internal(dong_app_t* app);

// Internal helper: pop the next buffered event captured by dong_app_poll_events()
// when no custom event callback was installed. Returns 1 if an event was returned.
int dong_app_pop_buffered_event_internal(dong_app_t* app, dong_app_event_t* out_event);

typedef struct DongOverlayDrawDesc {
    void* texture;
    int32_t pos_x;
    int32_t pos_y;
    uint32_t width;
    uint32_t height;
    float opacity;
} DongOverlayDrawDesc;

// Populate draw descriptor if overlay is enabled and has a rendered texture.
// Returns 1 if drawable, 0 otherwise.
int dong_overlay_get_draw_desc(dong_overlay_t* overlay, DongOverlayDrawDesc* out_desc);

// Returns 1 if overlay was redrawn during the most recent dong_overlay_update().
int dong_overlay_consume_updated(dong_overlay_t* overlay);

// Internal helper: resize an existing overlay and its underlying dong_engine_t.
void dong_overlay_resize_internal(dong_overlay_t* overlay, uint32_t width, uint32_t height);

#ifdef __cplusplus
}
#endif

#endif /* OVERLAY_INTERNAL_H */
