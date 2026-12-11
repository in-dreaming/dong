#ifndef DONG_GPU_FORMAT_H
#define DONG_GPU_FORMAT_H

#include "dong_gpu_driver.h"
#include "dong_image_decoder.h"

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

DONG_API DongGPUTextureFormat dong_image_format_to_gpu_texture_format(DongImageFormat format);
DONG_API DongImageFormat dong_gpu_texture_format_to_image_format(DongGPUTextureFormat format);

DONG_API int dong_image_format_is_gpu_compressed(DongImageFormat format);

#ifdef __cplusplus
}
#endif

#endif /* DONG_GPU_FORMAT_H */
