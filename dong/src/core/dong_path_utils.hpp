#pragma once

// Zero-exception, zero-<filesystem> lexical path helpers for Dong Core.
// Works identically on Windows, POSIX, and wasm32-wasi (where libc++ omits <filesystem>).

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

#include "dong_platform.h"
#include "dong_file_system.h"

namespace dong::path {

namespace detail {

inline bool startsWithIgnoreCase(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) {
        return false;
    }
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

inline bool isOpaqueUri(std::string_view p) {
    return startsWithIgnoreCase(p, "data:") || startsWithIgnoreCase(p, "blob:");
}

} // namespace detail

inline bool hasUriScheme(std::string_view p) {
    if (detail::isOpaqueUri(p)) {
        return true;
    }
    const size_t pos = p.find("://");
    if (pos == std::string_view::npos || pos == 0) {
        return false;
    }
    if (!std::isalpha(static_cast<unsigned char>(p[0]))) {
        return false;
    }
    for (size_t i = 1; i < pos; ++i) {
        const unsigned char c = static_cast<unsigned char>(p[i]);
        if (!(std::isalnum(c) || c == '+' || c == '-' || c == '.')) {
            return false;
        }
    }
    return true;
}

inline bool isAbsolute(std::string_view p) {
    if (hasUriScheme(p)) {
        return true;
    }
    if (p.size() >= 2 && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == ':') {
        return true;
    }
    if (!p.empty() && (p[0] == '/' || p[0] == '\\')) {
        return true;
    }
    return false;
}

inline std::string stripFileUrlPrefix(std::string_view src) {
    if (detail::startsWithIgnoreCase(src, "file://")) {
        std::string out(src.substr(7));
        if (out.size() >= 3 && out[0] == '/' &&
            std::isalpha(static_cast<unsigned char>(out[1])) && out[2] == ':') {
            out.erase(out.begin());
        }
        return out;
    }
    return std::string(src);
}

// Pure lexical normalization matching std::filesystem::path::lexically_normal().generic_string().
inline std::string normalizeLexical(std::string_view input) {
    if (input.empty()) {
        return {};
    }

    // Preserve opaque URIs (`data:...`, `blob:...`) verbatim.
    if (detail::isOpaqueUri(input)) {
        return std::string(input);
    }

    // Preserve `<scheme>://` and authority/root semantics intact (preventing `..` from popping hostnames
    // and keeping the leading `/` in `file:///abs/path`).
    const size_t scheme_pos = input.find("://");
    if (scheme_pos != std::string_view::npos && hasUriScheme(input)) {
        std::string scheme(input.substr(0, scheme_pos + 3));
        std::string_view rest = input.substr(scheme_pos + 3);
        if (rest.empty()) {
            return scheme;
        }
        if (rest.front() == '/' || rest.front() == '\\') {
            // Empty authority with rooted path (e.g. `file:///abs/path`).
            return scheme + normalizeLexical(rest);
        }
        const size_t slash = rest.find_first_of("/\\");
        if (slash == std::string_view::npos) {
            return scheme + std::string(rest);
        }
        std::string_view authority = rest.substr(0, slash);
        std::string_view path_part = rest.substr(slash); // starts with '/' -> rooted, protects authority
        return scheme + std::string(authority) + normalizeLexical(path_part);
    }

    std::string prefix;
    size_t start = 0;
    bool leading_slash = false;

    if (input.size() >= 2 && std::isalpha(static_cast<unsigned char>(input[0])) && input[1] == ':') {
        prefix.assign(input.substr(0, 2));
        start = 2;
        if (start < input.size() && (input[start] == '/' || input[start] == '\\')) {
            leading_slash = true;
            while (start < input.size() && (input[start] == '/' || input[start] == '\\')) {
                ++start;
            }
        }
    } else if (input[0] == '/' || input[0] == '\\') {
        leading_slash = true;
        while (start < input.size() && (input[start] == '/' || input[start] == '\\')) {
            ++start;
        }
    }

    std::vector<std::string_view> parts;
    size_t i = start;
    while (i < input.size()) {
        while (i < input.size() && (input[i] == '/' || input[i] == '\\')) {
            ++i;
        }
        if (i >= input.size()) {
            break;
        }
        size_t j = i;
        while (j < input.size() && input[j] != '/' && input[j] != '\\') {
            ++j;
        }
        std::string_view seg = input.substr(i, j - i);
        if (seg == ".") {
            // Skip current-dir segment.
        } else if (seg == "..") {
            if (!parts.empty() && parts.back() != "..") {
                parts.pop_back();
            } else if (!leading_slash) {
                parts.push_back(seg);
            }
        } else {
            parts.push_back(seg);
        }
        i = j;
    }

    std::string out = prefix;
    if (leading_slash) {
        out.push_back('/');
    }
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k > 0) {
            out.push_back('/');
        }
        out.append(parts[k].data(), parts[k].size());
    }
    if (out.empty()) {
        return ".";
    }
    return out;
}

inline std::string joinAndNormalize(std::string_view base, std::string_view rel) {
    if (rel.empty()) {
        return {};
    }
    if (detail::isOpaqueUri(rel)) {
        return std::string(rel);
    }
    if (base.empty() || isAbsolute(rel)) {
        return normalizeLexical(rel);
    }

    std::string combined(base);
    if (!combined.empty() && combined.back() != '/' && combined.back() != '\\') {
        combined.push_back('/');
    }
    combined.append(rel.data(), rel.size());
    return normalizeLexical(combined);
}

inline std::string_view filename(std::string_view p) {
    const size_t slash = p.find_last_of("/\\");
    return (slash == std::string_view::npos) ? p : p.substr(slash + 1);
}

inline std::string extensionLower(std::string_view p) {
    std::string_view name = filename(p);
    const size_t dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0) {
        return {};
    }
    std::string ext(name.substr(dot));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext;
}

inline bool existsViaPlatformFS(const std::string& p) {
    if (p.empty()) {
        return false;
    }
    DongPlatform* platform = dong_platform_get();
    DongFileSystem* fs = platform ? dong_platform_get_file_system(platform) : nullptr;
    return fs != nullptr && dong_fs_exists(fs, p.c_str()) != 0;
}

inline bool readAllViaPlatformFS(const std::string& p, std::vector<uint8_t>& out) {
    out.clear();
    if (p.empty()) {
        return false;
    }
    DongPlatform* platform = dong_platform_get();
    DongFileSystem* fs = platform ? dong_platform_get_file_system(platform) : nullptr;
    if (!fs) {
        return false;
    }
    DongFileData data{};
    if (dong_fs_read_all(fs, p.c_str(), &data) != DONG_FS_OK || !data.data || data.size == 0) {
        dong_fs_free_data(fs, &data);
        return false;
    }
    out.resize(data.size);
    std::copy_n(static_cast<const uint8_t*>(data.data), data.size, out.data());
    dong_fs_free_data(fs, &data);
    return true;
}

} // namespace dong::path
