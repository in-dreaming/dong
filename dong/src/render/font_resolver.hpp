#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dong::render {

// 解析 CSS font-family 字符串并拆分候选字体族
std::vector<std::string> splitFontFamilies(const std::string& css_value);

// 将字体族名映射到标准化别名（sans-serif / serif / monospace 等）
std::string canonicalFontFamily(const std::string& name);

// Register an in-memory TTF/OTF font under (family, weight, italic).
// Opens via FT_New_Memory_Face and invalidates font resolution & shaping caches.
bool registerMemoryFont(const std::string& family,
                        int weight,
                        bool italic,
                        const uint8_t* data,
                        size_t len);

// Register a parsed CSS @font-face rule (loads data: URI or DongFileSystem file into memory font store,
// or notifies DongHostTextProvider::request_font_load for remote/uncached URLs).
void registerCssFontFaceRule(const std::string& family,
                             const std::string& src,
                             const std::string& weight,
                             const std::string& style,
                             const std::string& resource_root);

// Snapshot list of all currently registered memory font virtual paths ("mem://...").
std::vector<std::string> getRegisteredMemoryFontPaths();

// Monotonic generation counter bumped whenever memory fonts are registered/replaced
// or the DongHostTextProvider changes. LayoutEngine & EngineView observe this to
// invalidate cached shaped paragraphs and trigger relayout/repaint.
uint64_t getFontRegistryGeneration() noexcept;
uint64_t bumpFontRegistryGeneration() noexcept;

// Clear FontResolver memoization cache and font-file property cache
// (e.g. after registering new fonts or host text providers).
void invalidateFontResolverCache();

// Reset pending remote `@font-face` deduplication entries for fonts not yet registered,
// allowing retries across document loads or after transient network failures.
void resetPendingRemoteFontRequests();

// Normalize CSS font-weight ("normal"/"bold"/100..900) and font-style ("italic"/"oblique").
int normalizeCssFontWeight(const std::string& css_weight);
bool isCssFontStyleItalic(const std::string& css_style);

// Virtual host-rendered font path helpers ("host://<family>:<weight>:<italic>").
bool isHostVirtualFontPath(std::string_view path);
std::string makeHostVirtualFontPath(const std::string& family, int weight, bool italic);
bool parseHostVirtualFontPath(std::string_view path,
                              std::string& out_family,
                              int& out_weight,
                              bool& out_italic);

// 根据 font-family 声明返回本地可用的字体文件路径（不含 font-weight 信息，等价于 CSS 的 400/normal）
std::string resolveFontPath(const std::string& requested_family);

// 根据 font-family + font-weight 返回本地可用的字体文件路径
// font_weight 支持 "normal"/"bold"/数值 100–900 等 CSS 写法
std::string resolveFontPath(const std::string& requested_family,
                            const std::string& font_weight);

// 根据 font-family + font-weight + font-style 返回本地可用的字体文件路径
// font_style 支持 "normal"/"italic"/"oblique"（oblique 目前按 italic 处理）
std::string resolveFontPath(const std::string& requested_family,
                            const std::string& font_weight,
                            const std::string& font_style);


// 获取 CJK（中日韩）字体回退列表
// 返回系统中存在的 CJK 字体路径列表，按优先级排序
const std::vector<std::string>& getCJKFallbackFonts();

// 获取 Emoji 字体回退列表
// 返回系统中存在的 emoji 字体路径列表，按优先级排序
const std::vector<std::string>& getEmojiFallbackFonts();

// 查找支持指定 Unicode 码点的字体
// 首先检查 primary_font，如果不支持则尝试 CJK 回退字体
// 返回支持该字符的字体路径，如果都不支持则返回空字符串
std::string findFontForCodepoint(uint32_t codepoint, 
                                  const std::string& primary_font);

} // namespace dong::render
