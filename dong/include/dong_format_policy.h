#ifndef DONG_FORMAT_POLICY_H
#define DONG_FORMAT_POLICY_H

#include "dong_image_decoder.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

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

typedef enum DongTextureUsage {
    DONG_TEXTURE_USAGE_UI_COLOR = 0,
    DONG_TEXTURE_USAGE_NORMAL_MAP,
    DONG_TEXTURE_USAGE_SINGLE_CHANNEL,
    DONG_TEXTURE_USAGE_HDR,
} DongTextureUsage;

typedef struct DongFormatPolicyCaps {
    int supports_bcn;
    int supports_astc;
} DongFormatPolicyCaps;

DONG_API DongImageFormat dong_format_policy_choose(DongTextureUsage usage,
                                                   const DongFormatPolicyCaps* caps);

DONG_API DongImageFormat dong_format_policy_atlas_default(const DongFormatPolicyCaps* caps);

#ifdef __cplusplus
}
#endif

#endif /* DONG_FORMAT_POLICY_H */
