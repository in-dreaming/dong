#ifndef DONG_HOST_TEXT_H
#define DONG_HOST_TEXT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// =============================================================================
// Dong Host Text Provider (Platform-injected, 0-KB Web/Minigame System Fonts)
// =============================================================================
// Enables Web browsers (Canvas2D) and WeChat/Douyin Minigames (offscreen 2D Canvas)
// to supply system font coverage queries, text measurement, and async @font-face
// download triggers without shipping multi-megabyte CJK font files inside Wasm.

typedef struct DongHostTextMetrics {
    float width_px;       // Advance width of the measured text run in pixels
    float ascent_px;      // Positive distance above baseline in pixels
    float descent_px;     // Negative distance below baseline in pixels (e.g. -3.2f)
    float line_height_px; // Recommended line height in pixels
} DongHostTextMetrics;

typedef struct DongHostTextProvider DongHostTextProvider;

typedef struct DongHostTextProviderVTable {
    // Optional: returns 1 if the host system font stack covers `codepoint` for `family`,
    // or 0 if unsupported (triggers fallback to embedded/CDN memory font).
    // When NULL, the provider is assumed to cover all codepoints.
    int (*can_handle_codepoint)(DongHostTextProvider* provider,
                                uint32_t codepoint,
                                const char* family);

    // Measure UTF-8 text run at `font_size_px`. Returns 1 on success, 0 on failure.
    int (*measure_text)(DongHostTextProvider* provider,
                        const char* text_utf8,
                        size_t text_len,
                        const char* family,
                        int weight,
                        int italic,
                        float font_size_px,
                        DongHostTextMetrics* out_metrics);

    // Optional: notify host about a CSS `@font-face` source URL that is not yet available
    // locally so the host can fetch/cache it (e.g. IndexedDB / wx.getFileSystemManager)
    // and register the bytes via `dong_font_register_memory()`.
    void (*request_font_load)(DongHostTextProvider* provider,
                              const char* family_utf8,
                              int weight,
                              int italic,
                              const char* url_utf8);
} DongHostTextProviderVTable;

struct DongHostTextProvider {
    const DongHostTextProviderVTable* vtable;
    void* user_data;
};

static inline int dong_host_text_can_handle(DongHostTextProvider* provider,
                                            uint32_t codepoint,
                                            const char* family) {
    if (!provider || !provider->vtable) {
        return 0;
    }
    if (!provider->vtable->can_handle_codepoint) {
        return 1;
    }
    return provider->vtable->can_handle_codepoint(provider, codepoint, family ? family : "");
}

static inline int dong_host_text_measure(DongHostTextProvider* provider,
                                         const char* text_utf8,
                                         size_t text_len,
                                         const char* family,
                                         int weight,
                                         int italic,
                                         float font_size_px,
                                         DongHostTextMetrics* out_metrics) {
    if (!provider || !provider->vtable || !provider->vtable->measure_text || !out_metrics) {
        return 0;
    }
    return provider->vtable->measure_text(
        provider, text_utf8, text_len, family ? family : "", weight, italic, font_size_px, out_metrics);
}

static inline void dong_host_text_request_font(DongHostTextProvider* provider,
                                               const char* family_utf8,
                                               int weight,
                                               int italic,
                                               const char* url_utf8) {
    if (!provider || !provider->vtable || !provider->vtable->request_font_load || !url_utf8) {
        return;
    }
    provider->vtable->request_font_load(
        provider, family_utf8 ? family_utf8 : "", weight, italic ? 1 : 0, url_utf8);
}

#ifdef __cplusplus
}
#endif

#endif // DONG_HOST_TEXT_H
