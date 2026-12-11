#pragma once

#include "../dom/dom.hpp"

#include <string>

namespace dong {

/// Check if a <script> DOM element uses type="application/tsfg" (case-insensitive).
bool isTsfgScript(const dom::DOMNodePtr& script_node);

/// Resolve a relative script path against the view's resource root.
std::string resolveScriptPath(const std::string& path, const std::string& resource_root);

/// Check whether `path` refers to a native dynamic library (.dll/.so/.dylib).
bool isNativeScriptLibraryPath(const std::string& path);

/// Return true when DONG_LIVE_RELOAD or DONG_HOT_RELOAD is enabled in the environment.
bool isLiveReloadEnvEnabled();

/// Read a file via the injected DongPlatform file system (e.g., .dpkg virtual assets).
bool readTextFileFromPlatformFS(const std::string& path,
                                const std::string& resource_root,
                                std::string& out);

} // namespace dong
