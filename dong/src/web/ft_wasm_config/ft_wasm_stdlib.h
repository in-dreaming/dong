#ifndef FT_WASM_STDLIB_H_
#define FT_WASM_STDLIB_H_

/*
 * FreeType standard library override for WebAssembly (wasm32-wasi / freestanding).
 *
 * Zig 0.16's wasm-wasi-musl <setjmp.h> rejects compilation unless the
 * experimental Wasm exception-handling SJLJ extension is enabled. FreeType only
 * uses ft_setjmp/ft_longjmp inside optional OpenType/GX table validators and
 * malformed-cmap validation errors, never during normal TrueType/CFF/sfnt
 * shaping or rasterization. Providing a no-setjmp override keeps FreeType
 * 100% MVP-compatible without patching third_party/freetype.
 */

#define FTSTDLIB_H_

#include <stddef.h>
#define ft_ptrdiff_t  ptrdiff_t

#include <limits.h>
#define FT_CHAR_BIT    CHAR_BIT
#define FT_USHORT_MAX  USHRT_MAX
#define FT_INT_MAX     INT_MAX
#define FT_INT_MIN     INT_MIN
#define FT_UINT_MAX    UINT_MAX
#define FT_LONG_MIN    LONG_MIN
#define FT_LONG_MAX    LONG_MAX
#define FT_ULONG_MAX   ULONG_MAX
#ifdef LLONG_MAX
#define FT_LLONG_MAX   LLONG_MAX
#endif
#ifdef LLONG_MIN
#define FT_LLONG_MIN   LLONG_MIN
#endif
#ifdef ULLONG_MAX
#define FT_ULLONG_MAX  ULLONG_MAX
#endif

#include <string.h>
#define ft_memchr   memchr
#define ft_memcmp   memcmp
#define ft_memcpy   memcpy
#define ft_memmove  memmove
#define ft_memset   memset
#define ft_strcat   strcat
#define ft_strcmp   strcmp
#define ft_strcpy   strcpy
#define ft_strlen   strlen
#define ft_strncmp  strncmp
#define ft_strncpy  strncpy
#define ft_strrchr  strrchr
#define ft_strstr   strstr

#include <stdio.h>
/* All wasm32 fonts open via FT_New_Memory_Face; stub FT_FILE I/O so ftsystem.c
 * never pulls WASI path_open / fd_fdstat_set_flags / fd_prestat_* imports. */
#define FT_FILE      void
static inline void* dong_ft_wasm_fopen( const char* path, const char* mode )
{
    (void)path;
    (void)mode;
    return NULL;
}
static inline int dong_ft_wasm_fclose( void* stream )
{
    (void)stream;
    return 0;
}
static inline size_t dong_ft_wasm_fread( void* ptr, size_t size, size_t nmemb, void* stream )
{
    (void)ptr;
    (void)size;
    (void)nmemb;
    (void)stream;
    return 0;
}
static inline int dong_ft_wasm_fseek( void* stream, long offset, int whence )
{
    (void)stream;
    (void)offset;
    (void)whence;
    return -1;
}
static inline long dong_ft_wasm_ftell( void* stream )
{
    (void)stream;
    return -1L;
}
#define ft_fclose    dong_ft_wasm_fclose
#define ft_fopen     dong_ft_wasm_fopen
#define ft_fread     dong_ft_wasm_fread
#define ft_fseek     dong_ft_wasm_fseek
#define ft_ftell     dong_ft_wasm_ftell
#define ft_snprintf  snprintf

#include <stdlib.h>
#define ft_qsort     qsort
#define ft_scalloc   calloc
#define ft_sfree     free
#define ft_smalloc   malloc
#define ft_srealloc  realloc
#define ft_strtol    strtol
#define ft_getenv    getenv

typedef int ft_jmp_buf[1];
#define ft_setjmp( b )     ((void)(b), 0)
#define ft_longjmp( b, e ) ((void)(b), (void)(e), __builtin_trap())

#include <stdarg.h>

#endif /* FT_WASM_STDLIB_H_ */
