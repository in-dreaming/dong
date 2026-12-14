// SPDX-License-Identifier: MIT
#include "dong_filesystem_bridge.hpp"

#include <cstdlib>
#include <cstring>

#include <godot_cpp/classes/file_access.hpp>

#include "dong_platform.h"

namespace dong::godot_ext {

const DongFileSystemVTable DongFileSystemBridge::kVTable = {
    &DongFileSystemBridge::vtable_exists,
    &DongFileSystemBridge::vtable_read_all,
    &DongFileSystemBridge::vtable_free_data,
};

DongFileSystem DongFileSystemBridge::instance_ = {
    &DongFileSystemBridge::kVTable,
    nullptr,
};

DongFileSystem* DongFileSystemBridge::previous_fs_ = nullptr;
bool DongFileSystemBridge::installed_ = false;

void DongFileSystemBridge::install() {
    if (installed_) return;
    DongPlatform* platform = dong_platform_get();
    if (!platform) return;
    previous_fs_ = dong_platform_get_file_system(platform);
    dong_platform_set_file_system(platform, &instance_);
    installed_ = true;
}

void DongFileSystemBridge::uninstall() {
    if (!installed_) return;
    DongPlatform* platform = dong_platform_get();
    if (platform && dong_platform_get_file_system(platform) == &instance_) {
        dong_platform_set_file_system(platform, previous_fs_);
    }
    previous_fs_ = nullptr;
    installed_ = false;
}

godot::String DongFileSystemBridge::normalize_godot_path(const char* raw_path) {
    if (!raw_path || !raw_path[0]) {
        return godot::String();
    }
    std::string p(raw_path);
    for (char& c : p) {
        if (c == '\\') c = '/';
    }
    // Repair accidental prefix + collapsed single-slash URI schemes (e.g. `.../res:/foo` -> `res://foo`).
    const auto repair_scheme = [&](const char* single_slash, const char* double_slash) {
        const size_t pos = p.find(single_slash);
        if (pos != std::string::npos) {
            if (pos > 0) {
                p.erase(0, pos);
            }
            const size_t slen = std::strlen(single_slash);
            size_t i = slen;
            while (i < p.size() && p[i] == '/') ++i;
            p.replace(0, i, double_slash);
        }
    };
    repair_scheme("res:/", "res://");
    repair_scheme("user:/", "user://");

    godot::String gp = godot::String::utf8(p.c_str(), static_cast<int64_t>(p.size()));
    if (gp.begins_with("res://") || gp.begins_with("user://")) {
        return gp;
    }
    if (godot::FileAccess::file_exists(gp)) {
        return gp;
    }
    // Try resolving relative asset paths inside Godot's `res://` virtual filesystem.
    godot::String res_candidate = godot::String("res://") + gp.trim_prefix("./").trim_prefix("/");
    if (godot::FileAccess::file_exists(res_candidate)) {
        return res_candidate;
    }
    return gp;
}

bool DongFileSystemBridge::read_file_bytes(const godot::String& path, godot::PackedByteArray& out_bytes) {
    out_bytes.clear();
    if (path.is_empty() || !godot::FileAccess::file_exists(path)) {
        return false;
    }
    godot::PackedByteArray data = godot::FileAccess::get_file_as_bytes(path);
    if (godot::FileAccess::get_open_error() != godot::OK) {
        return false;
    }
    out_bytes = data;
    return true;
}

bool DongFileSystemBridge::read_file_utf8(const godot::String& path, std::string& out_utf8) {
    out_utf8.clear();
    godot::PackedByteArray bytes;
    if (!read_file_bytes(path, bytes)) {
        return false;
    }
    if (bytes.size() > 0) {
        out_utf8.assign(reinterpret_cast<const char*>(bytes.ptr()), static_cast<size_t>(bytes.size()));
    }
    return true;
}

int DongFileSystemBridge::vtable_exists(DongFileSystem* /*fs*/, const char* path) {
    if (!path || !path[0]) return 0;
    const godot::String gp = normalize_godot_path(path);
    return (!gp.is_empty() && godot::FileAccess::file_exists(gp)) ? 1 : 0;
}

DongFileSystemResult DongFileSystemBridge::vtable_read_all(
    DongFileSystem* /*fs*/,
    const char* path,
    DongFileData* out_data
) {
    if (!path || !path[0] || !out_data) {
        return DONG_FS_ERR_INVALID_ARG;
    }
    out_data->data = nullptr;
    out_data->size = 0;

    const godot::String gp = normalize_godot_path(path);
    if (gp.is_empty() || !godot::FileAccess::file_exists(gp)) {
        return DONG_FS_ERR_NOT_FOUND;
    }

    godot::PackedByteArray bytes;
    if (!read_file_bytes(gp, bytes)) {
        return DONG_FS_ERR_IO;
    }

    const size_t sz = static_cast<size_t>(bytes.size());
    void* buf = std::malloc(sz > 0 ? sz : 1u);
    if (!buf) {
        return DONG_FS_ERR_IO;
    }
    if (sz > 0) {
        std::memcpy(buf, bytes.ptr(), sz);
    }
    out_data->data = buf;
    out_data->size = sz;
    return DONG_FS_OK;
}

void DongFileSystemBridge::vtable_free_data(DongFileSystem* /*fs*/, DongFileData* data) {
    if (!data) return;
    if (data->data) {
        std::free(data->data);
        data->data = nullptr;
    }
    data->size = 0;
}

} // namespace dong::godot_ext
