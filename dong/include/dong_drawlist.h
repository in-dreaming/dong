/**
 * @file dong_drawlist.h
 * @brief Dong Draw List - Stable public C ABI for consuming GPU draw commands.
 *
 * This header defines the draw list interface that host engines (UE, Unity, Godot,
 * custom engines) can consume to render Dong UI without depending on internal types.
 *
 * The draw list is a flat array of dong_draw_cmd_t structs, produced each tick by
 * dong_engine_tick(). The array is valid until the next call to dong_engine_tick().
 *
 * Usage:
 *   dong_engine_tick(engine);
 *   uint32_t count = 0;
 *   const dong_draw_cmd_t* cmds = dong_drawlist_get_commands(engine, &count);
 *   for (uint32_t i = 0; i < count; i++) {
 *       switch (cmds[i].type) { ... }
 *   }
 */

#ifndef DONG_DRAWLIST_H
#define DONG_DRAWLIST_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * DLL export/import macros (mirrors dong.h)
 * ============================================================================ */
#ifndef DONG_API
#if defined(_WIN32) || defined(_WIN64)
    #ifdef DONG_BUILDING_DLL
        #define DONG_API __declspec(dllexport)
    #elif defined(DONG_STATIC)
        #define DONG_API
    #else
        #define DONG_API __declspec(dllimport)
    #endif
#else
    #define DONG_API __attribute__((visibility("default")))
#endif
#endif

/* ============================================================================
 * ABI Version
 * ============================================================================ */

/**
 * Draw list ABI version. Bumped on any breaking change to struct layout or
 * semantic changes to field interpretation. Host engines should check this
 * at startup via dong_drawlist_get_abi_version() and refuse to operate if
 * it doesn't match their compiled-against version.
 */
#define DONG_DRAWLIST_ABI_VERSION 1u

/* ============================================================================
 * Forward Declarations
 * ============================================================================ */

typedef struct dong_engine_t dong_engine_t;

/* ============================================================================
 * Draw Command Types
 * ============================================================================ */

/**
 * Enumerates all draw command types in the draw list.
 *
 * Commands 0-9: Primitive drawing operations
 * Commands 10-19: State stack operations (clip, layer)
 * Commands 20+: Extension points
 */
typedef enum dong_draw_cmd_type_t {
    DONG_DRAW_CMD_RECT            = 0,   /**< Solid color rectangle fill */
    DONG_DRAW_CMD_ROUNDED_RECT    = 1,   /**< Rounded rectangle (fill or stroke) */
    DONG_DRAW_CMD_IMAGE           = 2,   /**< Textured quad (image_id + UV) */
    DONG_DRAW_CMD_TEXT            = 3,   /**< Text glyph run (glyph_data pointer) */
    DONG_DRAW_CMD_SHADOW          = 4,   /**< Box shadow with blur radius */
    DONG_DRAW_CMD_GRADIENT        = 5,   /**< Linear gradient fill */
    DONG_DRAW_CMD_CONIC_GRADIENT  = 6,   /**< Conic/angular gradient fill */

    DONG_DRAW_CMD_CLIP_PUSH       = 10,  /**< Push clip rectangle onto clip stack */
    DONG_DRAW_CMD_CLIP_POP        = 11,  /**< Pop clip rectangle from clip stack */
    DONG_DRAW_CMD_LAYER_PUSH      = 12,  /**< Push isolated layer (opacity/blend mode) */
    DONG_DRAW_CMD_LAYER_POP       = 13,  /**< Pop isolated layer, composite back */

    DONG_DRAW_CMD_HOST_VIEW       = 20,  /**< Host-provided content placeholder (P1-2) */
    DONG_DRAW_CMD_DECAL           = 21,  /**< World-space decal projection (P2-2) */
    DONG_DRAW_CMD_WORLD_TEXT      = 22,  /**< World-space billboard text (P2-1) */
    DONG_DRAW_CMD_WORLD_OVERLAY   = 23,  /**< World-space HTML overlay quad (P2-3) */
} dong_draw_cmd_type_t;

/* ============================================================================
 * Common Data Types
 * ============================================================================ */

/** Axis-aligned rectangle (origin at top-left). */
typedef struct dong_rect_t {
    float x;       /**< Left edge */
    float y;       /**< Top edge */
    float width;   /**< Width (non-negative) */
    float height;  /**< Height (non-negative) */
} dong_rect_t;

/** RGBA color with straight (non-premultiplied) alpha, each component in [0.0, 1.0]. */
typedef struct dong_color_t {
    float r;  /**< Red */
    float g;  /**< Green */
    float b;  /**< Blue */
    float a;  /**< Alpha (0 = transparent, 1 = opaque) */
} dong_color_t;

/** Single shaped glyph entry referenced by DONG_DRAW_CMD_TEXT::glyph_data. */
typedef struct dong_draw_glyph_t {
    uint32_t glyph_id;        /**< Font glyph index */
    float pen_x_units;        /**< Horizontal pen offset in font design units */
    float pen_y_units;        /**< Vertical pen offset in font design units */
    uint16_t font_path_index; /**< 1-based font ID queryable via dong_engine_get_drawlist_font_path (0 = default) */
    uint16_t _pad;            /**< Reserved padding (0) */
    uint32_t units_per_em;    /**< Font units-per-em for design-unit scaling */
} dong_draw_glyph_t;

/** Single gradient color stop referenced by GRADIENT / CONIC_GRADIENT::stop_data. */
typedef struct dong_draw_gradient_stop_t {
    float position;           /**< Normalized stop position in [0.0, 1.0] */
    dong_color_t color;       /**< Stop color (straight RGBA) */
} dong_draw_gradient_stop_t;

/** Texture metadata returned for an image_id emitted by DONG_DRAW_CMD_IMAGE. */
typedef struct dong_drawlist_texture_info_t {
    uint32_t image_id;        /**< Stable non-zero image ID from dong_draw_cmd_t::image_id */
    uint32_t width;           /**< Texture width in pixels (0 if not yet decoded/uploaded) */
    uint32_t height;          /**< Texture height in pixels (0 if not yet decoded/uploaded) */
    const char* source_path;  /**< Resolved image source path/URI (valid until engine reload/destroy) */
    void* native_handle;      /**< Optional backend-specific native texture handle (NULL if unavailable) */
    uint32_t reserved[2];     /**< Reserved for future ABI extensions (0) */
} dong_drawlist_texture_info_t;

/* ============================================================================
 * Draw Command Struct
 * ============================================================================
 *
 * This is a flat "tagged union" style struct. Only fields relevant to the
 * command type are meaningful; others are zero-initialized. This design
 * trades memory for ABI stability - no pointers to variant structs needed.
 *
 * LAYOUT GUARANTEE: Fields are never reordered or removed. New fields are
 * added by consuming reserved slots. The struct size is stable across minor
 * ABI versions.
 */

typedef struct dong_draw_cmd_t {
    /** Command type tag - determines which fields are active. */
    dong_draw_cmd_type_t type;

    /** Destination rectangle in viewport coordinates (pixels).
     *  Used by: RECT, ROUNDED_RECT, IMAGE, TEXT, SHADOW, GRADIENT,
     *           CONIC_GRADIENT, CLIP_PUSH, HOST_VIEW */
    dong_rect_t rect;

    /** Primary color.
     *  Used by: RECT (fill color), ROUNDED_RECT (fill/stroke color),
     *           SHADOW (shadow color), TEXT (text color) */
    dong_color_t color;

    /** Corner radius in pixels.
     *  Used by: ROUNDED_RECT (corner rounding), SHADOW (source box radius),
     *           GRADIENT / CONIC_GRADIENT, CLIP_PUSH (rounded clip) */
    float radius;

    /** Stroke width in pixels. 0 means filled.
     *  Used by: ROUNDED_RECT */
    float stroke_width;

    /** Blur radius in pixels (Gaussian sigma).
     *  Used by: SHADOW */
    float blur;

    /** Layer or image opacity [0.0, 1.0].
     *  Used by: LAYER_PUSH, IMAGE, HOST_VIEW */
    float opacity;

    /** Opaque image handle (engine-managed texture ID).
     *  Used by: IMAGE. The host engine resolves this via dong image API.
     *  Value 0 means no image. */
    uint32_t image_id;

    /** UV coordinates for texture sampling: [u0, v0, u1, v1].
     *  Used by: IMAGE. (0,0) is top-left, (1,1) is bottom-right. */
    float uv[4];

    /** Number of glyphs in the glyph run.
     *  Used by: TEXT */
    uint32_t glyph_count;

    /** Pointer to glyph position/atlas data array (const dong_draw_glyph_t*).
     *  Used by: TEXT. Pointer is valid until the next dong_engine_tick() call. */
    const void* glyph_data;

    /** CSS gradient angle in degrees (0 = up/to top, 90 = right/to right, 180 = down/to bottom).
     *  Used by: GRADIENT, CONIC_GRADIENT */
    float gradient_angle;

    /** Number of color stops in the gradient.
     *  Used by: GRADIENT, CONIC_GRADIENT */
    uint32_t stop_count;

    /** Pointer to gradient color stop array (const dong_draw_gradient_stop_t*).
     *  Used by: GRADIENT, CONIC_GRADIENT. Valid until next dong_engine_tick(). */
    const void* stop_data;

    /** Host view identifier for host-rendered content regions.
     *  Used by: HOST_VIEW. The host engine maps this to its own content. */
    uint32_t host_view_id;

    /** Decal projection parameters (P2-2).
     *  Used by: DECAL. Host engine projects this onto scene geometry. */
    struct {
        float position[3];        /**< World-space center of decal volume */
        float direction[3];       /**< Projection direction (normalized) */
        float size[2];            /**< Width/height in world units */
        float depth;              /**< Projection depth */
        float normal_threshold;   /**< Dot product threshold for surface filtering */
        float rotation;           /**< Rotation around projection axis (radians) */
        const char* texture_path; /**< Texture path (NULL = solid color) */
    } decal;

    /** Text run font size in viewport pixels (TEXT commands only; 0 otherwise). */
    float text_font_size;

    /** Text run baseline origin X in viewport pixels (TEXT commands only; 0 otherwise). */
    float text_baseline_x;

    /** Text run baseline origin Y in viewport pixels (TEXT commands only; 0 otherwise). */
    float text_baseline_y;

    /** Reserved for future ABI-compatible extensions. Must be zero. */
    uint32_t reserved;

} dong_draw_cmd_t;

/* ============================================================================
 * Draw List API Functions
 * ============================================================================ */

/**
 * Get the draw command array for the current frame.
 *
 * Returns a pointer to a contiguous array of dong_draw_cmd_t. The array is
 * owned by the engine and valid until the next call to dong_engine_tick().
 *
 * @param engine    The engine instance (must not be NULL).
 * @param out_count Receives the number of commands in the array.
 *                  Set to 0 if engine has no commands. Must not be NULL.
 * @return Pointer to the first command, or NULL if no commands exist.
 */
DONG_API const dong_draw_cmd_t* dong_drawlist_get_commands(dong_engine_t* engine,
                                                           uint32_t* out_count);

/**
 * Query the draw list ABI version compiled into the library.
 *
 * Host engines should call this at initialization and compare against
 * DONG_DRAWLIST_ABI_VERSION to detect version mismatches.
 *
 * @return DONG_DRAWLIST_ABI_VERSION as compiled into dong.dll
 */
DONG_API uint32_t dong_drawlist_get_abi_version(void);

/**
 * Helper: extract the command type from a draw command.
 *
 * Equivalent to cmd->type but provides a function-call interface for
 * languages that cannot directly read C struct fields (e.g., via FFI).
 *
 * @param cmd Pointer to a draw command (must not be NULL).
 * @return The command type enum value.
 */
DONG_API dong_draw_cmd_type_t dong_draw_cmd_get_type(const dong_draw_cmd_t* cmd);

/**
 * Query texture metadata for an `image_id` from a DONG_DRAW_CMD_IMAGE command.
 *
 * @param engine   The engine instance (must not be NULL).
 * @param image_id Non-zero image_id emitted in a DONG_DRAW_CMD_IMAGE command.
 * @param out_info Receives texture metadata (must not be NULL).
 * @return 1 if `image_id` is known for this engine, 0 otherwise.
 */
DONG_API int dong_engine_get_drawlist_texture_info(dong_engine_t* engine,
                                                   uint32_t image_id,
                                                   dong_drawlist_texture_info_t* out_info);

/**
 * Query the resolved font file path for a 1-based `font_id` stored in
 * `dong_draw_glyph_t::font_path_index`.
 *
 * Returned pointer is owned by the engine and valid until engine reload/destroy.
 * Returns NULL if `font_id` is 0 or unknown.
 */
DONG_API const char* dong_engine_get_drawlist_font_path(dong_engine_t* engine,
                                                        uint32_t font_id);

/**
 * Typed helper: inspect shaped glyph run from a DONG_DRAW_CMD_TEXT command.
 * Returns NULL (and sets *out_count = 0) if cmd is NULL or not DONG_DRAW_CMD_TEXT.
 */
DONG_API const dong_draw_glyph_t* dong_draw_cmd_get_glyphs(const dong_draw_cmd_t* cmd,
                                                           uint32_t* out_count);

/**
 * Typed helper: inspect gradient stops from a DONG_DRAW_CMD_GRADIENT or
 * DONG_DRAW_CMD_CONIC_GRADIENT command.
 * Returns NULL (and sets *out_count = 0) if cmd is NULL or not a gradient command.
 */
DONG_API const dong_draw_gradient_stop_t* dong_draw_cmd_get_gradient_stops(const dong_draw_cmd_t* cmd,
                                                                           uint32_t* out_count);

/** Bitmap metadata returned by dong_engine_rasterize_glyph_bitmap(). */
typedef struct dong_glyph_bitmap_info_t {
    uint32_t width;          /**< Rasterized bitmap width in pixels */
    uint32_t height;         /**< Rasterized bitmap height in pixels */
    int32_t  bearing_x;      /**< Horizontal bearing in pixels right of pen */
    int32_t  bearing_y;      /**< Vertical bearing in pixels above baseline */
    float    advance_x;      /**< Horizontal advance in pixels */
    uint32_t is_rgba;        /**< 0 = 1-byte/px alpha8 mask, 1 = 4-byte/px straight-alpha RGBA8 color glyph */
    uint32_t required_bytes; /**< Required output buffer size: width * height * (is_rgba ? 4 : 1) */
    uint32_t reserved;       /**< Actual rasterized pixel size (0 = exact requested size, >0 = clamped/strike px used by FreeType) */
} dong_glyph_bitmap_info_t;

/**
 * Rasterize a FreeType glyph from a DrawList font_id into an alpha8 or RGBA8 bitmap
 * for host GPU atlas upload (WebGL2 / custom renderers).
 *
 * When out_buf is NULL or out_cap < out_info->required_bytes, still populates *out_info
 * so callers can query required dimensions/bytes before allocating.
 * Returns 1 on success (including size query when out_buf == NULL), 0 on error or
 * when font_id refers to a host-rendered virtual font ("host://...").
 */
DONG_API int dong_engine_rasterize_glyph_bitmap(dong_engine_t* engine,
                                                uint32_t font_id,
                                                uint32_t glyph_id,
                                                float font_size_px,
                                                uint8_t* out_buf,
                                                uint32_t out_cap,
                                                dong_glyph_bitmap_info_t* out_info);

/**
 * Update known decoded dimensions for a registered DrawList image_id (e.g. after async
 * browser/minigame image decode). Returns 1 if image_id was found and updated, 0 otherwise.
 */
DONG_API int dong_engine_set_drawlist_image_dimensions(dong_engine_t* engine,
                                                       uint32_t image_id,
                                                       uint32_t width,
                                                       uint32_t height);

#ifdef __cplusplus
}
#endif

#endif /* DONG_DRAWLIST_H */
