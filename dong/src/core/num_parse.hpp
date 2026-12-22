#pragma once

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

#if !defined(__cpp_lib_to_chars) || __cpp_lib_to_chars < 201611L
#include <cerrno>
#include <clocale>
#if defined(_WIN32)
#include <locale.h>
#else
#include <locale.h>
#if defined(__APPLE__)
#include <xlocale.h>
#endif
#endif
#endif

namespace dong::core {

namespace detail {

inline bool isAsciiSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

inline size_t skipLeadingSpace(std::string_view sv) noexcept {
    size_t i = 0;
    while (i < sv.size() && isAsciiSpace(sv[i])) {
        ++i;
    }
    return i;
}

inline bool isAllTrailingSpace(std::string_view sv, size_t pos) noexcept {
    while (pos < sv.size()) {
        if (!isAsciiSpace(sv[pos])) {
            return false;
        }
        ++pos;
    }
    return true;
}

inline bool stripLeadingPlus(std::string_view sv, size_t& pos) noexcept {
    if (pos < sv.size() && sv[pos] == '+') {
        ++pos;
        if (pos >= sv.size() || isAsciiSpace(sv[pos]) || sv[pos] == '+' || sv[pos] == '-') {
            return false;
        }
    }
    return pos < sv.size();
}

template <typename T>
inline bool parseIntegralImpl(std::string_view sv, T& out, int base, bool strict, size_t* consumed) noexcept {
    if (base < 2 || base > 36) {
        return false;
    }
    size_t pos = skipLeadingSpace(sv);
    if (!stripLeadingPlus(sv, pos)) {
        return false;
    }
    if constexpr (std::is_unsigned_v<T>) {
        if (sv[pos] == '-') {
            return false;
        }
    }

    const char* begin = sv.data() + pos;
    const char* end = sv.data() + sv.size();
    T val{};
    const auto [ptr, ec] = std::from_chars(begin, end, val, base);
    if (ec != std::errc{} || ptr == begin) {
        return false;
    }

    const size_t total_consumed = static_cast<size_t>(ptr - sv.data());
    if (strict && !isAllTrailingSpace(sv, total_consumed)) {
        return false;
    }

    out = val;
    if (consumed) {
        *consumed = total_consumed;
    }
    return true;
}

#if !defined(__cpp_lib_to_chars) || __cpp_lib_to_chars < 201611L
template <typename T>
inline bool parseFloatingFallback(const char* begin, const char* end, T& out, const char*& out_ptr) noexcept {
    const size_t len = static_cast<size_t>(end - begin);
    // Reject hex floats (0x...) to match std::from_chars(..., std::chars_format::general).
    size_t check = (len > 0 && begin[0] == '-') ? 1u : 0u;
    if (len >= check + 2u && begin[check] == '0' &&
        (begin[check + 1u] == 'x' || begin[check + 1u] == 'X')) {
        return false;
    }
    char stack_buf[128];
    std::string heap_buf;
    const char* cstr = nullptr;
    if (len < sizeof(stack_buf)) {
        for (size_t i = 0; i < len; ++i) {
            stack_buf[i] = begin[i];
        }
        stack_buf[len] = '\0';
        cstr = stack_buf;
    } else {
        heap_buf.assign(begin, len);
        cstr = heap_buf.c_str();
    }

    errno = 0;
    char* end_ptr = nullptr;
    T val{};
#if defined(_WIN32)
    static const _locale_t c_loc = _create_locale(LC_NUMERIC, "C");
    if constexpr (std::is_same_v<T, float>) {
        val = c_loc ? _strtof_l(cstr, &end_ptr, c_loc) : std::strtof(cstr, &end_ptr);
    } else {
        val = c_loc ? _strtod_l(cstr, &end_ptr, c_loc) : std::strtod(cstr, &end_ptr);
    }
#elif defined(__GLIBC__) || defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
    static const locale_t c_loc = newlocale(LC_NUMERIC_MASK, "C", static_cast<locale_t>(0));
    if constexpr (std::is_same_v<T, float>) {
        val = c_loc ? strtof_l(cstr, &end_ptr, c_loc) : std::strtof(cstr, &end_ptr);
    } else {
        val = c_loc ? strtod_l(cstr, &end_ptr, c_loc) : std::strtod(cstr, &end_ptr);
    }
#else
    if constexpr (std::is_same_v<T, float>) {
        val = std::strtof(cstr, &end_ptr);
    } else {
        val = std::strtod(cstr, &end_ptr);
    }
#endif

    if (end_ptr == cstr || !std::isfinite(val)) {
        return false;
    }
    out = val;
    out_ptr = begin + (end_ptr - cstr);
    return true;
}
#endif

template <typename T>
inline bool parseFloatingImpl(std::string_view sv, T& out, bool strict, size_t* consumed) noexcept {
    size_t pos = skipLeadingSpace(sv);
    if (!stripLeadingPlus(sv, pos)) {
        return false;
    }

    const char* begin = sv.data() + pos;
    const char* end = sv.data() + sv.size();
    T val{};
    const char* ptr = begin;

#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
    const auto res = std::from_chars(begin, end, val, std::chars_format::general);
    if (res.ec != std::errc{} || res.ptr == begin || !std::isfinite(val)) {
        return false;
    }
    ptr = res.ptr;
#else
    if (!parseFloatingFallback(begin, end, val, ptr)) {
        return false;
    }
#endif

    const size_t total_consumed = static_cast<size_t>(ptr - sv.data());
    if (strict && !isAllTrailingSpace(sv, total_consumed)) {
        return false;
    }

    out = val;
    if (consumed) {
        *consumed = total_consumed;
    }
    return true;
}

} // namespace detail

inline bool parseFloat(std::string_view sv, float& out) noexcept {
    return detail::parseFloatingImpl(sv, out, true, nullptr);
}

inline float parseFloatOr(std::string_view sv, float default_value) noexcept {
    float out = default_value;
    return parseFloat(sv, out) ? out : default_value;
}

inline bool parseFloatPrefix(std::string_view sv, float& out, size_t* consumed = nullptr) noexcept {
    return detail::parseFloatingImpl(sv, out, false, consumed);
}

inline float parseFloatPrefixOr(std::string_view sv, float default_value) noexcept {
    float out = default_value;
    return parseFloatPrefix(sv, out) ? out : default_value;
}

inline bool parseDouble(std::string_view sv, double& out) noexcept {
    return detail::parseFloatingImpl(sv, out, true, nullptr);
}

inline double parseDoubleOr(std::string_view sv, double default_value) noexcept {
    double out = default_value;
    return parseDouble(sv, out) ? out : default_value;
}

inline bool parseDoublePrefix(std::string_view sv, double& out, size_t* consumed = nullptr) noexcept {
    return detail::parseFloatingImpl(sv, out, false, consumed);
}

inline double parseDoublePrefixOr(std::string_view sv, double default_value) noexcept {
    double out = default_value;
    return parseDoublePrefix(sv, out) ? out : default_value;
}

inline bool parseInt(std::string_view sv, int& out, int base = 10) noexcept {
    return detail::parseIntegralImpl(sv, out, base, true, nullptr);
}

inline int parseIntOr(std::string_view sv, int default_value, int base = 10) noexcept {
    int out = default_value;
    return parseInt(sv, out, base) ? out : default_value;
}

inline bool parseIntPrefix(std::string_view sv, int& out, int base = 10, size_t* consumed = nullptr) noexcept {
    return detail::parseIntegralImpl(sv, out, base, false, consumed);
}

inline int parseIntPrefixOr(std::string_view sv, int default_value, int base = 10) noexcept {
    int out = default_value;
    return parseIntPrefix(sv, out, base) ? out : default_value;
}

inline bool parseUInt32(std::string_view sv, uint32_t& out, int base = 10) noexcept {
    return detail::parseIntegralImpl(sv, out, base, true, nullptr);
}

inline uint32_t parseUInt32Or(std::string_view sv, uint32_t default_value, int base = 10) noexcept {
    uint32_t out = default_value;
    return parseUInt32(sv, out, base) ? out : default_value;
}

inline bool parseInt64(std::string_view sv, int64_t& out, int base = 10) noexcept {
    return detail::parseIntegralImpl(sv, out, base, true, nullptr);
}

inline int64_t parseInt64Or(std::string_view sv, int64_t default_value, int base = 10) noexcept {
    int64_t out = default_value;
    return parseInt64(sv, out, base) ? out : default_value;
}

} // namespace dong::core
