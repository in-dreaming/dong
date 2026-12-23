#pragma once

#include "../core/dong_mutex.hpp"
#include "font_face_registry.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dong::render {

// Resolved font file + TTC face index.
struct ResolvedFont {
    std::string path;
    uint32_t face_index = 0;

    bool valid() const noexcept { return !path.empty(); }
    bool operator==(const ResolvedFont& o) const noexcept {
        return face_index == o.face_index && path == o.path;
    }
};

// Parsed OpenType metadata stored once per discovered face (zero FreeType, no HB_OT_NAME).
struct FontRecord {
    std::string path;
    uint32_t face_index = 0;
    std::string family;              // nameID 1 (or 16 fallback)
    std::string typographic_family;  // nameID 16 (empty if absent)
    std::string subfamily;           // nameID 17 (or 2 fallback)
    std::string full_name;           // nameID 4
    uint16_t weight = 400;           // OS/2 usWeightClass (100..900)
    float width = 100.0f;            // OS/2 width class mapped to %
    bool is_italic = false;
    bool is_bold = false;
    bool is_monospace = false;
    bool is_serif = false;
    bool is_color_emoji = false;     // Has CBDT/sbix PNG, COLRv0 layers, or COLRv1 paint
    bool is_custom = false;          // Added via addCustomFontPath / addCustomFontDirectory
    bool has_cmap_pages = false;     // True when cmap_pages bitset was populated from OpenType cmap
    // 256-codepoint page coverage bitset across U+0000..U+10FFFF (4352 pages = 68 x 64-bit words).
    std::array<uint64_t, 68> cmap_pages{};

    bool hasCmapPage(uint32_t codepoint) const noexcept {
        if (!has_cmap_pages) return true;
        const uint32_t page = codepoint >> 8;
        if (page >= 4352u) return false;
        return (cmap_pages[page >> 6] & (1ULL << (page & 63u))) != 0ULL;
    }
};

struct FontResolverStats {
    size_t indexed_faces = 0;
    size_t indexed_files = 0;
    size_t custom_faces = 0;
    size_t memo_entries = 0;
    uint64_t memo_hits = 0;
    uint64_t memo_misses = 0;
    uint64_t cmap_skipped = 0;
    uint64_t cmap_probed = 0;
    double last_scan_ms = 0.0;
};

// Thread-safe, zero-FreeType font discovery and CSS Fonts 4 resolver.
// - Scans system font directories once (no repeated disk walks or font opens).
// - Parses OpenType name/OS2/head/post tables directly from mmap hb_blob_t, so
//   HarfBuzz-lean keeps HB_NO_NAME enabled.
// - Tags custom fonts with their actual parsed family/weight/italic (fixing the
//   legacy addCustomFontPath() bug that blindly returned system_matches[0]).
// - Memoizes (css_font_family_list, weight, italic, script_bucket) lookups and
//   verifies cmap coverage via FontFaceRegistry for codepoint fallback.
class FontResolverV2 {
public:
    explicit FontResolverV2(FontFaceRegistry& registry);
    ~FontResolverV2() = default;

    FontResolverV2(const FontResolverV2&) = delete;
    FontResolverV2& operator=(const FontResolverV2&) = delete;

    // Scan platform system font directories once (idempotent, thread-safe).
    // Returns total number of indexed faces.
    size_t ensureSystemFontsScanned();

    // Scan a specific directory (used for system override in tests or custom dirs).
    // Returns number of newly indexed faces.
    size_t scanDirectory(std::string_view dir_path, bool is_custom = true);

    // Register a single custom font file (TTF/OTF/TTC/OTC) with real parsed metadata.
    // Returns number of faces added from the file.
    size_t addCustomFontPath(std::string_view file_path);

    // Register an in-memory TTF/OTF/TTC font (for @font-face, Web VFS/CDN, or engine resources).
    // Returns number of faces added.
    size_t addCustomFontMemory(std::string_view family_override,
                               const uint8_t* bytes,
                               size_t size,
                               uint16_t weight_override = 0,
                               bool italic_override = false);

    // Register all fonts recursively inside a custom directory.
    size_t addCustomFontDirectory(std::string_view dir_path);

    // Ensure the built-in in-memory fallback font (embedded_fallback_font.cpp) is registered.
    bool registerEmbeddedFallback();

    // Clear memoized resolution results (does not drop indexed fonts).
    void clearMemoCache();

    // Resolve a CSS comma-separated font-family list (e.g. "Inter, 'Noto Sans CJK SC', sans-serif")
    // using CSS Fonts 4 weight/italic matching. Does not require scanning if custom fonts satisfy it,
    // unless auto_scan_system is true (default).
    ResolvedFont resolve(std::string_view css_font_family_list,
                         uint16_t weight = 400,
                         bool italic = false,
                         bool auto_scan_system = true);

    // Resolve the best font covering a specific Unicode codepoint.
    // Tries the preferred CSS family chain first, then emoji/CJK/system fonts using
    // FontFaceRegistry cmap checks (hb_font_get_nominal_glyph).
    ResolvedFont findFallbackForCodepoint(uint32_t codepoint,
                                          std::string_view preferred_family_list = "sans-serif",
                                          uint16_t weight = 400,
                                          bool italic = false,
                                          bool auto_scan_system = true);

    // Parse all face metadata records inside a font file without modifying resolver state.
    static std::vector<FontRecord> parseFontFileMetadata(std::string_view file_path,
                                                         bool is_custom = false);

    // Parse a CSS comma-separated font-family list into trimmed unquoted entries.
    static std::vector<std::string> parseFamilyList(std::string_view css_font_family_list);

    // Read-only snapshot of indexed metadata & statistics.
    std::vector<FontRecord> getIndexedFonts() const;
    FontResolverStats getStats() const;

    // Platform default system font directories.
    static std::vector<std::string> defaultSystemFontDirs();

private:
    struct MemoKey {
        std::string family_list;
        uint16_t weight = 400;
        bool italic = false;
        uint32_t script_bucket = 0;  // 0 = general resolve; non-zero = codepoint script bucket

        bool operator==(const MemoKey& o) const noexcept {
            return weight == o.weight &&
                   italic == o.italic &&
                   script_bucket == o.script_bucket &&
                   family_list == o.family_list;
        }
    };

    struct MemoKeyHash {
        size_t operator()(const MemoKey& k) const noexcept;
    };

    size_t indexFileLocked(const std::string& path, bool is_custom);
    size_t scanDirectoryLocked(const std::string& dir_path, bool is_custom);
    void registerRecordLocked(FontRecord rec);
    void ensureSystemScannedLocked();
    bool ensureEmbeddedFallbackLocked();

    bool resolveFromIndexLocked(const std::vector<std::string>& families,
                                uint16_t weight,
                                bool italic,
                                ResolvedFont& out) const;
    bool matchNamedFamilyLocked(std::string_view lower_name,
                                uint16_t weight,
                                bool italic,
                                size_t& out_idx) const;
    bool matchGenericFamilyLocked(std::string_view generic,
                                  uint16_t weight,
                                  bool italic,
                                  size_t& out_idx) const;
    bool faceCoversCodepoint(const FontRecord& rec, uint32_t codepoint) const;

    FontFaceRegistry& registry_;

    mutable dong::SharedMutex mutex_;
    bool system_scanned_ = false;
    bool embedded_fallback_registered_ = false;
    double last_scan_ms_ = 0.0;
    std::unordered_set<std::string> indexed_files_;
    std::vector<FontRecord> records_;
    // Lowercased family / typographic family / full name -> indices into records_.
    std::unordered_map<std::string, std::vector<size_t>> family_map_;
    // Memoization cache for resolve() and script-bucket fallback hints.
    mutable std::unordered_map<MemoKey, ResolvedFont, MemoKeyHash> memo_cache_;
    std::atomic<uint64_t> memory_font_seq_{0};
    mutable std::atomic<uint64_t> memo_hits_{0};
    mutable std::atomic<uint64_t> memo_misses_{0};
    mutable std::atomic<uint64_t> cmap_skipped_{0};
    mutable std::atomic<uint64_t> cmap_probed_{0};
};

} // namespace dong::render
