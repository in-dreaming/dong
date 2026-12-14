// SPDX-License-Identifier: MIT
#pragma once

#include <string>

#include <godot_cpp/variant/packed_byte_array.hpp>
#include <godot_cpp/variant/string.hpp>

#include "dong_file_system.h"

namespace dong::godot_ext {

// Bridges Dong Core's platform-injected `DongFileSystem` vtable onto `godot::FileAccess`.
// Transparently reads `res://` (including exported `.pck` packages), `user://`, and OS paths.
class DongFileSystemBridge {
public:
    static void install();
    static void uninstall();

    // Normalize a path (converting backslashes and preserving `res://` / `user://`).
    static godot::String normalize_godot_path(const char* raw_path);

    // Convenience helper for Godot extension classes reading files through FileAccess.
    static bool read_file_bytes(const godot::String& path, godot::PackedByteArray& out_bytes);
    static bool read_file_utf8(const godot::String& path, std::string& out_utf8);

private:
    static int vtable_exists(DongFileSystem* fs, const char* path);
    static DongFileSystemResult vtable_read_all(DongFileSystem* fs, const char* path, DongFileData* out_data);
    static void vtable_free_data(DongFileSystem* fs, DongFileData* data);

    static const DongFileSystemVTable kVTable;
    static DongFileSystem instance_;
    static DongFileSystem* previous_fs_;
    static bool installed_;
};

} // namespace dong::godot_ext
