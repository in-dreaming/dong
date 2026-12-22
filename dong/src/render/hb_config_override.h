#ifndef DONG_HB_CONFIG_OVERRIDE_H
#define DONG_HB_CONFIG_OVERRIDE_H

/*
 * Minimal HarfBuzz 12.x build configuration for Dong's zero-FreeType text stack
 * (HarfBuzz-lean -> Slug curve outline extraction + COLRv0/CBDT/sbix color emoji).
 *
 * Usage:
 *   Compile harfbuzz.cc with:
 *     -DHB_CONFIG_OVERRIDE_H="hb_config_override.h" -I<path/to/dong/src/render>
 *   Works whether or not -DHB_LEAN is also passed on the command line (this file
 *   is included at hb-config.hh:109, after HB_LEAN/HB_MINI and before dependent
 *   option closure at lines 114-188).
 */

/* --------------------------------------------------------------------------
 * Platform capabilities (POSIX mmap + pthreads; Win32 uses native APIs)
 * -------------------------------------------------------------------------- */
#if !defined(_WIN32) && (defined(__unix__) || defined(__APPLE__))
#ifndef HAVE_SYS_MMAN_H
#define HAVE_SYS_MMAN_H 1
#endif
#ifndef HAVE_UNISTD_H
#define HAVE_UNISTD_H 1
#endif
#ifndef HAVE_MMAP
#define HAVE_MMAP 1
#endif
#ifndef HAVE_PTHREAD
#define HAVE_PTHREAD 1
#endif
#endif

/* --------------------------------------------------------------------------
 * Re-enable features required by Dong (undoes HB_LEAN auto-disables)
 * -------------------------------------------------------------------------- */
#undef HB_NO_OT
#undef HB_NO_OT_FONT
#undef HB_NO_OT_LAYOUT
#undef HB_NO_OT_TAG
#undef HB_NO_OT_SHAPE

#undef HB_NO_DRAW          /* hb_font_draw_glyph + hb-outline.cc for Slug */
#undef HB_NO_OUTLINE
#undef HB_NO_CFF           /* CFF1/CFF2 outlines (OTF & NotoSansCJK TTC) */
#undef HB_NO_OT_FONT_CFF

#undef HB_NO_METRICS       /* hb_ot_metrics_get_position */
#undef HB_NO_STYLE         /* hb_style_get_value (weight/width/italic/slant) */

#if defined(__wasm__)
#ifndef HB_NO_OPEN
#define HB_NO_OPEN          /* Wasm loads fonts from memory blobs via registerMemoryBlob */
#endif
#ifndef HB_NO_MMAP
#define HB_NO_MMAP
#endif
#ifndef HB_NO_MT
#define HB_NO_MT            /* Single-threaded Wasm reactor */
#endif
#undef HB_NO_ERRNO          /* wasm-wasi-musl + libc++ requires real <cerrno> */
#else
#undef HB_NO_OPEN          /* hb_blob_create_from_file_or_fail */
#undef HB_NO_MMAP          /* zero-copy mmap / MapViewOfFile font loading */
#undef HB_NO_MT            /* Thread safety is mandatory for shared FontFaceRegistry */
#endif
#undef HB_NO_COLOR         /* hb_ot_color_has_layers / get_layers / has_png / reference_png */
#undef HB_NO_BITMAP        /* CBDT/sbix bitmap tables for color emoji fallback */
#undef HB_NO_OT_FONT_BITMAP
#undef HB_NO_ATEXIT        /* Clean up static lazy loaders on exit (ASan/LSan clean) */

/* --------------------------------------------------------------------------
 * Explicitly disable unused features for minimum static/binary footprint
 * -------------------------------------------------------------------------- */
#ifndef HB_DISABLE_DEPRECATED
#define HB_DISABLE_DEPRECATED
#endif
#ifndef HB_NO_BUFFER_MESSAGE
#define HB_NO_BUFFER_MESSAGE
#endif
#ifndef HB_NO_BUFFER_SERIALIZE
#define HB_NO_BUFFER_SERIALIZE
#endif
#ifndef HB_NO_BUFFER_VERIFY
#define HB_NO_BUFFER_VERIFY
#endif
#if !defined(__wasm__)
#ifndef HB_NO_ERRNO
#define HB_NO_ERRNO
#endif
#endif
#ifndef HB_NO_FACE_COLLECT_UNICODES
#define HB_NO_FACE_COLLECT_UNICODES
#endif
#ifndef HB_NO_GETENV
#define HB_NO_GETENV
#endif
#ifndef HB_NO_HINTING
#define HB_NO_HINTING
#endif
#undef HB_NO_LAYOUT_FEATURE_PARAMS /* Required in HB 12.3.2 when style is enabled (hb-style.cc:106) */
#ifndef HB_NO_LAYOUT_COLLECT_GLYPHS
#define HB_NO_LAYOUT_COLLECT_GLYPHS
#endif
#ifndef HB_NO_LAYOUT_RARELY_USED
#define HB_NO_LAYOUT_RARELY_USED
#endif
#ifndef HB_NO_LAYOUT_UNUSED
#define HB_NO_LAYOUT_UNUSED
#endif
#ifndef HB_NO_MATH
#define HB_NO_MATH
#endif
#ifndef HB_NO_META
#define HB_NO_META
#endif
#ifndef HB_NO_NAME
#define HB_NO_NAME
#endif
#ifndef HB_NO_OT_FONT_GLYPH_NAMES
#define HB_NO_OT_FONT_GLYPH_NAMES
#endif
#ifndef HB_NO_OT_SHAPE_FRACTIONS
#define HB_NO_OT_SHAPE_FRACTIONS
#endif
#ifndef HB_NO_PAINT
#define HB_NO_PAINT          /* COLRv1 paint API unused; COLRv0 layers + PNG kept */
#endif
#ifndef HB_NO_SETLOCALE
#define HB_NO_SETLOCALE
#endif
#ifndef HB_NO_SUBSET_LAYOUT
#define HB_NO_SUBSET_LAYOUT
#endif
#ifndef HB_NO_SUBSET_CFF
#define HB_NO_SUBSET_CFF
#endif
#ifndef HB_NO_VERTICAL
#define HB_NO_VERTICAL
#endif
#undef HB_NO_VAR           /* Required in HB 12.3.2 when draw is enabled (hb-ot-font.cc:906 accesses ot_face->gvar unguarded) */
#ifndef HB_NO_VAR_COMPOSITES
#define HB_NO_VAR_COMPOSITES
#endif
#ifndef HB_NO_VAR_HVF
#define HB_NO_VAR_HVF
#endif
#ifndef HB_NO_AAT
#define HB_NO_AAT            /* Also disables HB_NO_AAT_SHAPE & HB_NO_OT_NAME_LANGUAGE_AAT */
#endif
#ifndef HB_NO_AAT_SHAPE
#define HB_NO_AAT_SHAPE
#endif
#ifndef HB_NO_GDEF_CACHE
#define HB_NO_GDEF_CACHE
#endif
#ifndef HB_OPTIMIZE_SIZE
#define HB_OPTIMIZE_SIZE
#endif
#ifndef HB_OPTIMIZE_SIZE_MORE
#define HB_OPTIMIZE_SIZE_MORE        /* Drops OT rulesets fast-path codegen */
#endif
#ifndef HB_NO_UCD_UNASSIGNED
#define HB_NO_UCD_UNASSIGNED         /* Shrinks _hb_ucd_u8 / _hb_ucd_u16 tables */
#endif
#ifndef HB_NO_CMAP_LEGACY_SUBTABLES
#define HB_NO_CMAP_LEGACY_SUBTABLES  /* Drops pre-Unicode legacy cmap subtables */
#endif
#ifndef HB_NO_OT_LAYOUT_BLOCKLIST
#define HB_NO_OT_LAYOUT_BLOCKLIST
#endif
#ifndef HB_NO_AAT_LAYOUT_BLOCKLIST
#define HB_NO_AAT_LAYOUT_BLOCKLIST
#endif

/* Note: HB_NO_SET_DIGEST does not exist in HarfBuzz 12.3.2 (hb-config.hh). */

#endif /* DONG_HB_CONFIG_OVERRIDE_H */
