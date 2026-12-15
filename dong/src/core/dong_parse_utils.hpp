#pragma once

// Zero-exception number parsing helpers replacing throwing std::stoi/std::stof/std::stod
// across Dong Core so the engine compiles cleanly under -fno-exceptions -fno-rtti.

#include <cctype>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace dong::parse {

namespace detail {

inline const char* ensureNullTerminated(std::string_view sv, char (&stack_buf)[128], std::string& heap_buf) {
    if (sv.size() < sizeof(stack_buf)) {
        if (!sv.empty()) {
            std::memcpy(stack_buf, sv.data(), sv.size());
        }
        stack_buf[sv.size()] = '\0';
        return stack_buf;
    }
    heap_buf.assign(sv.data(), sv.size());
    return heap_buf.c_str();
}

} // namespace detail

inline bool tryParseInt(std::string_view s, int& out, size_t* out_pos = nullptr, int base = 10) {
    if (s.empty()) {
        return false;
    }
    char stack_buf[128];
    std::string heap_buf;
    const char* cstr = detail::ensureNullTerminated(s, stack_buf, heap_buf);
    char* end = nullptr;
    errno = 0;
    const long val = std::strtol(cstr, &end, base);
    if (end == cstr || errno == ERANGE || val < INT_MIN || val > INT_MAX) {
        return false;
    }
    out = static_cast<int>(val);
    if (out_pos) {
        *out_pos = static_cast<size_t>(end - cstr);
    }
    return true;
}

inline int parseIntOr(std::string_view s, int fallback, int base = 10) {
    int out = fallback;
    return tryParseInt(s, out, nullptr, base) ? out : fallback;
}

inline bool tryParseUInt32(std::string_view s, uint32_t& out, size_t* out_pos = nullptr, int base = 10) {
    if (s.empty()) {
        return false;
    }
    char stack_buf[128];
    std::string heap_buf;
    const char* cstr = detail::ensureNullTerminated(s, stack_buf, heap_buf);
    const char* p = cstr;
    while (*p != '\0' && std::isspace(static_cast<unsigned char>(*p)) != 0) {
        ++p;
    }
    if (*p == '-') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long val = std::strtoul(cstr, &end, base);
    if (end == cstr || errno == ERANGE || val > UINT32_MAX) {
        return false;
    }
    out = static_cast<uint32_t>(val);
    if (out_pos) {
        *out_pos = static_cast<size_t>(end - cstr);
    }
    return true;
}

inline bool tryParseFloat(std::string_view s, float& out, size_t* out_pos = nullptr) {
    if (s.empty()) {
        return false;
    }
    char stack_buf[128];
    std::string heap_buf;
    const char* cstr = detail::ensureNullTerminated(s, stack_buf, heap_buf);
    char* end = nullptr;
    errno = 0;
    const float val = std::strtof(cstr, &end);
    if (end == cstr || errno == ERANGE || !std::isfinite(val)) {
        return false;
    }
    out = val;
    if (out_pos) {
        *out_pos = static_cast<size_t>(end - cstr);
    }
    return true;
}

inline float parseFloatOr(std::string_view s, float fallback) {
    float out = fallback;
    return tryParseFloat(s, out) ? out : fallback;
}

inline bool tryParseDouble(std::string_view s, double& out, size_t* out_pos = nullptr) {
    if (s.empty()) {
        return false;
    }
    char stack_buf[128];
    std::string heap_buf;
    const char* cstr = detail::ensureNullTerminated(s, stack_buf, heap_buf);
    char* end = nullptr;
    errno = 0;
    const double val = std::strtod(cstr, &end);
    if (end == cstr || errno == ERANGE || !std::isfinite(val)) {
        return false;
    }
    out = val;
    if (out_pos) {
        *out_pos = static_cast<size_t>(end - cstr);
    }
    return true;
}

inline double parseDoubleOr(std::string_view s, double fallback) {
    double out = fallback;
    return tryParseDouble(s, out) ? out : fallback;
}

} // namespace dong::parse
