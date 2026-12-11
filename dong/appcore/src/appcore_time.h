#ifndef APPCORE_TIME_H
#define APPCORE_TIME_H

#include <stdint.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <sys/stat.h>
#else
#include <time.h>
#include <sys/stat.h>
#endif

static inline double appcore_now_sec(void) {
#if defined(_WIN32)
    static LARGE_INTEGER s_freq = {0};
    static LARGE_INTEGER s_start = {0};
    LARGE_INTEGER now;
    if (s_freq.QuadPart == 0) {
        QueryPerformanceFrequency(&s_freq);
        QueryPerformanceCounter(&s_start);
    }
    QueryPerformanceCounter(&now);
    return (double)(now.QuadPart - s_start.QuadPart) / (double)s_freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
}

static inline uint64_t appcore_now_ms(void) {
    return (uint64_t)(appcore_now_sec() * 1000.0);
}

static inline int appcore_file_mtime(const char* path, int64_t* out_mtime) {
    if (!path || !path[0] || !out_mtime) {
        return 0;
    }
#if defined(_WIN32)
    struct _stat64 st;
    if (_stat64(path, &st) != 0) {
        return 0;
    }
    *out_mtime = (int64_t)st.st_mtime;
    return 1;
#else
    struct stat st;
    if (stat(path, &st) != 0) {
        return 0;
    }
    *out_mtime = (int64_t)st.st_mtime;
    return 1;
#endif
}

#endif /* APPCORE_TIME_H */
