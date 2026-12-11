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

#ifdef __cplusplus
}
#endif

#endif /* OVERLAY_INTERNAL_H */
