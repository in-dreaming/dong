#include "text_layout_core_v2.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace dong::render {

namespace {

inline void fnv1aMixBytes(uint64_t& h, const void* data, size_t len) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= bytes[i];
        h *= 1099511628211ULL;
    }
}

template <typename T>
inline void fnv1aMix(uint64_t& h, const T& v) {
    fnv1aMixBytes(h, &v, sizeof(T));
}

inline uint32_t decodeUtf8(std::string_view s, size_t& pos) {
    if (pos >= s.size()) return 0;
    const uint8_t b0 = static_cast<uint8_t>(s[pos]);
    if (b0 < 0x80) {
        ++pos;
        return b0;
    }
    if ((b0 & 0xE0) == 0xC0 && pos + 1 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        if ((b1 & 0xC0) == 0x80) {
            const uint32_t cp = (static_cast<uint32_t>(b0 & 0x1F) << 6) | (b1 & 0x3F);
            if (cp >= 0x80u) {
                pos += 2;
                return cp;
            }
        }
    } else if ((b0 & 0xF0) == 0xE0 && pos + 2 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
        if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
            const uint32_t cp = (static_cast<uint32_t>(b0 & 0x0F) << 12) |
                                (static_cast<uint32_t>(b1 & 0x3F) << 6) | (b2 & 0x3F);
            if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                pos += 3;
                return cp;
            }
        }
    } else if ((b0 & 0xF8) == 0xF0 && pos + 3 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
        const uint8_t b3 = static_cast<uint8_t>(s[pos + 3]);
        if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
            const uint32_t cp = (static_cast<uint32_t>(b0 & 0x07) << 18) |
                                (static_cast<uint32_t>(b1 & 0x3F) << 12) |
                                (static_cast<uint32_t>(b2 & 0x3F) << 6) | (b3 & 0x3F);
            if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                pos += 4;
                return cp;
            }
        }
    }
    ++pos;
    return 0xFFFDu;
}

inline void appendUtf8(uint32_t cp, std::string& out) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

inline uint32_t toUpperSimple(uint32_t cp) noexcept {
    // Basic Latin
    if (cp >= 'a' && cp <= 'z') return cp - 0x20u;
    // Latin-1 Supplement
    if (cp >= 0xE0u && cp <= 0xFEu && cp != 0xF7u) return cp - 0x20u;
    if (cp == 0x00B5u) return 0x039Cu; // micro sign -> Mu
    if (cp == 0x00FFu) return 0x0178u; // ÿ -> Ÿ
    // Latin Extended-A
    if (cp == 0x0131u) return 'I';    // dotless i -> I
    if (cp == 0x017Fu) return 'S';    // long s -> S
    if ((cp >= 0x0101u && cp <= 0x012Fu && (cp & 1u) == 1u) ||
        (cp >= 0x0133u && cp <= 0x0137u && (cp & 1u) == 1u) ||
        (cp >= 0x013Au && cp <= 0x0148u && (cp & 1u) == 0u) ||
        (cp >= 0x014Bu && cp <= 0x0177u && (cp & 1u) == 1u) ||
        (cp >= 0x017Au && cp <= 0x017Eu && (cp & 1u) == 0u)) {
        return cp - 1u;
    }
    // Latin Extended-B (major simple 1-to-1 pairs)
    if ((cp >= 0x01CEu && cp <= 0x01DCu && (cp & 1u) == 0u) ||
        (cp >= 0x01DFu && cp <= 0x01EFu && (cp & 1u) == 1u) ||
        (cp >= 0x01F9u && cp <= 0x021Fu && (cp & 1u) == 1u) ||
        (cp >= 0x0223u && cp <= 0x0233u && (cp & 1u) == 1u) ||
        (cp >= 0x0247u && cp <= 0x024Fu && (cp & 1u) == 1u)) {
        return cp - 1u;
    }
    // Greek and Coptic
    if (cp == 0x03C2u) return 0x03A3u; // final sigma -> Sigma
    if (cp >= 0x03B1u && cp <= 0x03C1u) return cp - 0x20u;
    if (cp >= 0x03C3u && cp <= 0x03CBu) return cp - 0x20u;
    if (cp == 0x03ACu) return 0x0386u; // ά -> Ά
    if (cp >= 0x03ADu && cp <= 0x03AFu) return cp - 0x25u; // έ..ί -> Έ..Ί
    if (cp == 0x03CCu) return 0x038Cu; // ό -> Ό
    if (cp >= 0x03CDu && cp <= 0x03CEu) return cp - 0x3Fu; // ύ,ώ -> Ύ,Ώ
    if (cp >= 0x03D9u && cp <= 0x03EFu && (cp & 1u) == 1u) return cp - 1u;
    // Cyrillic
    if (cp >= 0x0430u && cp <= 0x044Fu) return cp - 0x20u; // а..я -> А..Я
    if (cp >= 0x0450u && cp <= 0x045Fu) return cp - 0x50u; // ѐ..џ -> Ѐ..Џ
    if (cp == 0x04CFu) return 0x04C0u;
    if ((cp >= 0x0461u && cp <= 0x0481u && (cp & 1u) == 1u) ||
        (cp >= 0x048Bu && cp <= 0x04BFu && (cp & 1u) == 1u) ||
        (cp >= 0x04C2u && cp <= 0x04CEu && (cp & 1u) == 0u) ||
        (cp >= 0x04D1u && cp <= 0x052Fu && (cp & 1u) == 1u)) {
        return cp - 1u;
    }
    return cp;
}

inline uint32_t toLowerSimple(uint32_t cp) noexcept {
    // Basic Latin
    if (cp >= 'A' && cp <= 'Z') return cp + 0x20u;
    // Latin-1 Supplement
    if (cp >= 0xC0u && cp <= 0xDEu && cp != 0xD7u) return cp + 0x20u;
    // Latin Extended-A
    if (cp == 0x0178u) return 0x00FFu; // Ÿ -> ÿ
    if ((cp >= 0x0100u && cp <= 0x012Eu && (cp & 1u) == 0u) ||
        (cp >= 0x0132u && cp <= 0x0136u && (cp & 1u) == 0u) ||
        (cp >= 0x0139u && cp <= 0x0147u && (cp & 1u) == 1u) ||
        (cp >= 0x014Au && cp <= 0x0176u && (cp & 1u) == 0u) ||
        (cp >= 0x0179u && cp <= 0x017Du && (cp & 1u) == 1u)) {
        return cp + 1u;
    }
    // Latin Extended-B (major simple 1-to-1 pairs)
    if ((cp >= 0x01CDu && cp <= 0x01DBu && (cp & 1u) == 1u) ||
        (cp >= 0x01DEu && cp <= 0x01EEu && (cp & 1u) == 0u) ||
        (cp >= 0x01F8u && cp <= 0x021Eu && (cp & 1u) == 0u) ||
        (cp >= 0x0222u && cp <= 0x0232u && (cp & 1u) == 0u) ||
        (cp >= 0x0246u && cp <= 0x024Eu && (cp & 1u) == 0u)) {
        return cp + 1u;
    }
    // Greek and Coptic
    if (cp >= 0x0391u && cp <= 0x03A1u) return cp + 0x20u;
    if (cp >= 0x03A3u && cp <= 0x03ABu) return cp + 0x20u;
    if (cp == 0x0386u) return 0x03ACu;
    if (cp >= 0x0388u && cp <= 0x038Au) return cp + 0x25u;
    if (cp == 0x038Cu) return 0x03CCu;
    if (cp >= 0x038Eu && cp <= 0x038Fu) return cp + 0x3Fu;
    if (cp >= 0x03D8u && cp <= 0x03EEu && (cp & 1u) == 0u) return cp + 1u;
    // Cyrillic
    if (cp >= 0x0410u && cp <= 0x042Fu) return cp + 0x20u;
    if (cp >= 0x0400u && cp <= 0x040Fu) return cp + 0x50u;
    if (cp == 0x04C0u) return 0x04CFu;
    if ((cp >= 0x0460u && cp <= 0x0480u && (cp & 1u) == 0u) ||
        (cp >= 0x048Au && cp <= 0x04BEu && (cp & 1u) == 0u) ||
        (cp >= 0x04C1u && cp <= 0x04CDu && (cp & 1u) == 1u) ||
        (cp >= 0x04D0u && cp <= 0x052Eu && (cp & 1u) == 0u)) {
        return cp + 1u;
    }
    return cp;
}

inline bool isSeaScript(uint32_t cp) noexcept {
    return (cp >= 0x0E00u && cp <= 0x0E7Fu) || // Thai
           (cp >= 0x0E80u && cp <= 0x0EFFu) || // Lao
           (cp >= 0x1000u && cp <= 0x109Fu) || // Myanmar
           (cp >= 0x1780u && cp <= 0x17FFu) || // Khmer
           (cp >= 0xA9E0u && cp <= 0xA9FFu) || // Myanmar Ext-B
           (cp >= 0xAA60u && cp <= 0xAA7Fu);   // Myanmar Ext-A
}

inline bool isSeaLeadingVowel(uint32_t cp) noexcept {
    return (cp >= 0x0E40u && cp <= 0x0E44u) || // Thai เ แ โ ใ ไ
           (cp >= 0x0EC0u && cp <= 0x0EC4u);   // Lao ເ ແ ໂ ໃ ໄ
}

inline bool isSeaVirama(uint32_t cp) noexcept {
    return cp == 0x17D2u || cp == 0x1039u || cp == 0x0E3Au; // Khmer COENG, Myanmar virama, Thai phinthu
}

inline bool isSeaDependentMark(uint32_t cp) noexcept {
    return (cp >= 0x0E30u && cp <= 0x0E3Au) || (cp >= 0x0E47u && cp <= 0x0E4Eu) || // Thai vowels/tones
           (cp >= 0x0EB0u && cp <= 0x0EBCu) || (cp >= 0x0EC8u && cp <= 0x0ECDu) || // Lao vowels/tones
           (cp >= 0x102Bu && cp <= 0x103Eu) || (cp >= 0x1056u && cp <= 0x1059u) || // Myanmar marks
           (cp >= 0x105Eu && cp <= 0x1060u) || (cp >= 0x1062u && cp <= 0x1064u) ||
           (cp >= 0x1067u && cp <= 0x106Du) || (cp >= 0x1071u && cp <= 0x1074u) ||
           (cp >= 0x1082u && cp <= 0x108Du) ||
           (cp >= 0x17B4u && cp <= 0x17D3u) || cp == 0x17DDu;                      // Khmer marks
}

inline bool isBidiFormatControl(uint32_t cp) noexcept {
    return cp == 0x200Eu || cp == 0x200Fu || cp == 0x061Cu ||
           (cp >= 0x202Au && cp <= 0x202Eu) ||
           (cp >= 0x2066u && cp <= 0x2069u);
}

// =============================================================================
// Unicode UAX #9 Bidirectional Algorithm (embedding depth 0..125)
// =============================================================================

enum class BidiClass : uint8_t {
    L, R, AL, EN, ES, ET, AN, CS, NSM, BN, B, S, WS, ON,
    LRE, RLE, LRO, RLO, PDF, LRI, RLI, FSI, PDI
};

inline constexpr uint8_t kMaxBidiDepth = 125;

BidiClass getBidiClass(uint32_t cp) noexcept {
    if (cp == '\n' || cp == '\r' || cp == 0x0085u || cp == 0x2029u) return BidiClass::B;
    if (cp == '\t' || cp == 0x000Bu || cp == 0x001Fu) return BidiClass::S;
    if (cp == ' ' || cp == '\f' || (cp >= 0x2000u && cp <= 0x200Au) || cp == 0x2028u || cp == 0x3000u) {
        return BidiClass::WS;
    }
    if (cp == 0x200Eu) return BidiClass::L;   // LRM
    if (cp == 0x200Fu) return BidiClass::R;   // RLM
    if (cp == 0x061Cu) return BidiClass::AL;  // ALM
    if (cp == 0x202Au) return BidiClass::LRE;
    if (cp == 0x202Bu) return BidiClass::RLE;
    if (cp == 0x202Cu) return BidiClass::PDF;
    if (cp == 0x202Du) return BidiClass::LRO;
    if (cp == 0x202Eu) return BidiClass::RLO;
    if (cp == 0x2066u) return BidiClass::LRI;
    if (cp == 0x2067u) return BidiClass::RLI;
    if (cp == 0x2068u) return BidiClass::FSI;
    if (cp == 0x2069u) return BidiClass::PDI;
    if (cp == 0x200Bu || cp == 0x200Cu || cp == 0x200Du || cp == 0x2060u || cp == 0xFEFFu || cp == 0x00ADu) {
        return BidiClass::BN;
    }
    if (cp < 0x20u || (cp >= 0x7Fu && cp <= 0x9Fu)) return BidiClass::BN;
    // Digits & numeric punctuation
    if (cp >= '0' && cp <= '9') return BidiClass::EN;
    if (cp == 0x00B2u || cp == 0x00B3u || cp == 0x00B9u) return BidiClass::EN;
    if (cp >= 0x06F0u && cp <= 0x06F9u) return BidiClass::EN; // Extended Arabic-Indic
    if (cp >= 0x0660u && cp <= 0x0669u) return BidiClass::AN; // Arabic-Indic
    if (cp == 0x066Bu || cp == 0x066Cu || (cp >= 0x0600u && cp <= 0x0605u)) return BidiClass::AN;
    if (cp == '+' || cp == '-') return BidiClass::ES;
    if (cp == '#' || cp == '$' || cp == '%' || (cp >= 0x00A2u && cp <= 0x00A5u) ||
        cp == 0x00B0u || cp == 0x00B1u || cp == 0x20ACu || cp == 0x066Au) return BidiClass::ET;
    if (cp == ',' || cp == '.' || cp == '/' || cp == ':' || cp == 0x00A0u || cp == 0x060Cu) {
        return BidiClass::CS;
    }
    // Nonspacing marks
    if ((cp >= 0x0300u && cp <= 0x036Fu) ||
        (cp >= 0x0591u && cp <= 0x05BDu) || cp == 0x05BFu || cp == 0x05C1u || cp == 0x05C2u ||
        cp == 0x05C4u || cp == 0x05C5u || cp == 0x05C7u ||
        (cp >= 0x0610u && cp <= 0x061Au) || (cp >= 0x064Bu && cp <= 0x065Fu) ||
        cp == 0x0670u || (cp >= 0x06D6u && cp <= 0x06DCu) || (cp >= 0x06DFu && cp <= 0x06E4u) ||
        cp == 0x06E7u || cp == 0x06E8u || (cp >= 0x06EAu && cp <= 0x06EDu)) {
        return BidiClass::NSM;
    }
    // Arabic Letter (AL)
    if ((cp >= 0x0600u && cp <= 0x06FFu) ||
        (cp >= 0x0750u && cp <= 0x077Fu) ||
        (cp >= 0x0870u && cp <= 0x08FFu) ||
        (cp >= 0xFB50u && cp <= 0xFDFFu) ||
        (cp >= 0xFE70u && cp <= 0xFEFEu)) {
        return BidiClass::AL;
    }
    // Hebrew & other RTL strong scripts (R)
    if ((cp >= 0x0590u && cp <= 0x05FFu) ||
        (cp >= 0x0700u && cp <= 0x074Fu) ||
        (cp >= 0x0780u && cp <= 0x07FFu) ||
        (cp >= 0x0800u && cp <= 0x086Fu) ||
        (cp >= 0xFB1Du && cp <= 0xFB4Fu)) {
        return BidiClass::R;
    }
    // Common ASCII punctuation / symbols / brackets -> ON
    if ((cp >= 0x21u && cp <= 0x2Fu) || (cp >= 0x3Au && cp <= 0x40u) ||
        (cp >= 0x5Bu && cp <= 0x60u) || (cp >= 0x7Bu && cp <= 0x7Eu) ||
        (cp >= 0x2010u && cp <= 0x2027u) || (cp >= 0x2030u && cp <= 0x205Fu) ||
        (cp >= 0x2190u && cp <= 0x2BFFu) || (cp >= 0x3001u && cp <= 0x303Fu) ||
        (cp >= 0x1F000u && cp <= 0x1FAFFu)) {
        return BidiClass::ON;
    }
    return BidiClass::L;
}

inline bool isIsolateInitiator(BidiClass c) noexcept {
    return c == BidiClass::LRI || c == BidiClass::RLI || c == BidiClass::FSI;
}

inline bool isExplicitControl(BidiClass c) noexcept {
    return c == BidiClass::LRE || c == BidiClass::RLE || c == BidiClass::LRO ||
           c == BidiClass::RLO || c == BidiClass::PDF ||
           c == BidiClass::LRI || c == BidiClass::RLI || c == BidiClass::FSI ||
           c == BidiClass::PDI;
}

uint8_t findFirstStrongLevel(const std::vector<BidiClass>& classes, size_t start, size_t end) noexcept {
    int isolate_depth = 0;
    for (size_t i = start; i < end; ++i) {
        const BidiClass c = classes[i];
        if (isIsolateInitiator(c)) {
            ++isolate_depth;
            continue;
        }
        if (c == BidiClass::PDI) {
            if (isolate_depth > 0) --isolate_depth;
            continue;
        }
        if (isolate_depth > 0) continue;
        if (c == BidiClass::L) return 0u;
        if (c == BidiClass::R || c == BidiClass::AL) return 1u;
    }
    return 0u;
}

uint8_t resolveBidiParagraph(const std::vector<BidiClass>& orig,
                             size_t seg_start,
                             size_t seg_end,
                             TextDirectionMode dir_mode,
                             std::vector<uint8_t>& out_levels) {
    const size_t len = seg_end - seg_start;
    if (len == 0u) return (dir_mode == TextDirectionMode::Rtl) ? 1u : 0u;

    uint8_t para_level = 0u;
    if (dir_mode == TextDirectionMode::Ltr) para_level = 0u;
    else if (dir_mode == TextDirectionMode::Rtl) para_level = 1u;
    else para_level = findFirstStrongLevel(orig, seg_start, seg_end);

    enum class Override : uint8_t { Neutral, L, R };
    struct Status {
        uint8_t level = 0;
        Override override = Override::Neutral;
        bool is_isolate = false;
    };

    std::vector<BidiClass> types(len);
    std::vector<uint8_t> levels(len, para_level);
    std::vector<Status> stack;
    stack.reserve(16);
    stack.push_back(Status{para_level, Override::Neutral, false});
    uint32_t overflow_isolate = 0u;
    uint32_t overflow_embed = 0u;
    uint32_t valid_isolate = 0u;

    auto nextOdd = [](uint8_t lv) noexcept -> uint8_t { return static_cast<uint8_t>((lv + 1u) | 1u); };
    auto nextEven = [](uint8_t lv) noexcept -> uint8_t { return static_cast<uint8_t>((lv + 2u) & ~1u); };

    // X1-X8
    for (size_t i = 0; i < len; ++i) {
        const BidiClass c = orig[seg_start + i];
        types[i] = c;
        if (c == BidiClass::RLE || c == BidiClass::LRE || c == BidiClass::RLO || c == BidiClass::LRO) {
            const bool rtl = (c == BidiClass::RLE || c == BidiClass::RLO);
            const uint8_t target = rtl ? nextOdd(stack.back().level) : nextEven(stack.back().level);
            if (target <= kMaxBidiDepth && overflow_isolate == 0u && overflow_embed == 0u) {
                Override ov = Override::Neutral;
                if (c == BidiClass::LRO) ov = Override::L;
                else if (c == BidiClass::RLO) ov = Override::R;
                stack.push_back(Status{target, ov, false});
                levels[i] = target;
            } else if (overflow_isolate == 0u) {
                ++overflow_embed;
                levels[i] = stack.back().level;
            } else {
                levels[i] = stack.back().level;
            }
            types[i] = BidiClass::BN;
        } else if (isIsolateInitiator(c)) {
            levels[i] = stack.back().level;
            if (stack.back().override == Override::L) types[i] = BidiClass::L;
            else if (stack.back().override == Override::R) types[i] = BidiClass::R;
            bool rtl = (c == BidiClass::RLI);
            if (c == BidiClass::FSI) {
                rtl = (findFirstStrongLevel(orig, seg_start + i + 1u, seg_end) == 1u);
            }
            const uint8_t target = rtl ? nextOdd(stack.back().level) : nextEven(stack.back().level);
            if (target <= kMaxBidiDepth && overflow_isolate == 0u && overflow_embed == 0u) {
                ++valid_isolate;
                stack.push_back(Status{target, Override::Neutral, true});
            } else {
                ++overflow_isolate;
            }
        } else if (c == BidiClass::PDI) {
            if (overflow_isolate > 0u) {
                --overflow_isolate;
            } else if (valid_isolate > 0u) {
                overflow_embed = 0u;
                while (stack.size() > 1u && !stack.back().is_isolate) stack.pop_back();
                if (stack.size() > 1u) stack.pop_back();
                --valid_isolate;
            }
            levels[i] = stack.back().level;
            if (stack.back().override == Override::L) types[i] = BidiClass::L;
            else if (stack.back().override == Override::R) types[i] = BidiClass::R;
        } else if (c == BidiClass::PDF) {
            if (overflow_isolate == 0u) {
                if (overflow_embed > 0u) {
                    --overflow_embed;
                } else if (stack.size() > 1u && !stack.back().is_isolate) {
                    stack.pop_back();
                }
            }
            levels[i] = stack.back().level;
            types[i] = BidiClass::BN;
        } else if (c == BidiClass::B) {
            levels[i] = para_level;
        } else {
            levels[i] = stack.back().level;
            if (stack.back().override == Override::L) types[i] = BidiClass::L;
            else if (stack.back().override == Override::R) types[i] = BidiClass::R;
        }
    }

    // Group contiguous level runs (ignoring BN for weak/neutral resolution).
    size_t r_start = 0;
    while (r_start < len) {
        const uint8_t run_lv = levels[r_start];
        size_t r_end = r_start + 1u;
        while (r_end < len && (levels[r_end] == run_lv || orig[seg_start + r_end] == BidiClass::BN)) {
            ++r_end;
        }
        const uint8_t prev_lv = (r_start > 0u) ? levels[r_start - 1u] : para_level;
        const uint8_t next_lv = (r_end < len) ? levels[r_end] : para_level;
        const BidiClass sos = ((std::max(prev_lv, run_lv) & 1u) != 0u) ? BidiClass::R : BidiClass::L;
        const BidiClass eos = ((std::max(run_lv, next_lv) & 1u) != 0u) ? BidiClass::R : BidiClass::L;

        // W1: NSM -> previous non-BN type (or sos)
        BidiClass prev_t = sos;
        for (size_t i = r_start; i < r_end; ++i) {
            if (types[i] == BidiClass::BN) continue;
            if (types[i] == BidiClass::NSM) {
                types[i] = (orig[seg_start + i] == BidiClass::NSM && isIsolateInitiator(prev_t))
                               ? BidiClass::ON
                               : prev_t;
            }
            prev_t = types[i];
        }
        // W2: EN -> AN after AL
        BidiClass last_strong = sos;
        for (size_t i = r_start; i < r_end; ++i) {
            if (types[i] == BidiClass::AL || types[i] == BidiClass::R || types[i] == BidiClass::L) {
                last_strong = types[i];
            } else if (types[i] == BidiClass::EN && last_strong == BidiClass::AL) {
                types[i] = BidiClass::AN;
            }
        }
        // W3: AL -> R
        for (size_t i = r_start; i < r_end; ++i) {
            if (types[i] == BidiClass::AL) types[i] = BidiClass::R;
        }
        // W4: single ES/CS between numbers
        auto prevNonBn = [&](size_t idx) -> BidiClass {
            for (size_t k = idx; k > r_start; --k) {
                if (types[k - 1u] != BidiClass::BN) return types[k - 1u];
            }
            return sos;
        };
        auto nextNonBn = [&](size_t idx) -> BidiClass {
            for (size_t k = idx + 1u; k < r_end; ++k) {
                if (types[k] != BidiClass::BN) return types[k];
            }
            return eos;
        };
        for (size_t i = r_start; i < r_end; ++i) {
            if (types[i] == BidiClass::ES) {
                if (prevNonBn(i) == BidiClass::EN && nextNonBn(i) == BidiClass::EN) {
                    types[i] = BidiClass::EN;
                }
            } else if (types[i] == BidiClass::CS) {
                const BidiClass p = prevNonBn(i);
                const BidiClass nx = nextNonBn(i);
                if (p == BidiClass::EN && nx == BidiClass::EN) types[i] = BidiClass::EN;
                else if (p == BidiClass::AN && nx == BidiClass::AN) types[i] = BidiClass::AN;
            }
        }
        // W5: ET sequences adjacent to EN -> EN
        for (size_t i = r_start; i < r_end; ++i) {
            if (types[i] != BidiClass::ET) continue;
            size_t j = i;
            while (j < r_end && (types[j] == BidiClass::ET || types[j] == BidiClass::BN)) ++j;
            if (prevNonBn(i) == BidiClass::EN || nextNonBn(j - 1u) == BidiClass::EN) {
                for (size_t k = i; k < j; ++k) {
                    if (types[k] == BidiClass::ET) types[k] = BidiClass::EN;
                }
            }
            i = (j > i) ? (j - 1u) : i;
        }
        // W6: remaining separators/terminators -> ON
        for (size_t i = r_start; i < r_end; ++i) {
            if (types[i] == BidiClass::ES || types[i] == BidiClass::ET || types[i] == BidiClass::CS) {
                types[i] = BidiClass::ON;
            }
        }
        // W7: EN -> L when previous strong is L
        last_strong = sos;
        for (size_t i = r_start; i < r_end; ++i) {
            if (types[i] == BidiClass::R || types[i] == BidiClass::L) {
                last_strong = types[i];
            } else if (types[i] == BidiClass::EN && last_strong == BidiClass::L) {
                types[i] = BidiClass::L;
            }
        }
        // N1 / N2: resolve neutrals
        auto isNeutral = [](BidiClass c) noexcept -> bool {
            return c == BidiClass::B || c == BidiClass::S || c == BidiClass::WS ||
                   c == BidiClass::ON || c == BidiClass::BN || isExplicitControl(c);
        };
        auto strongForNeutral = [](BidiClass c) noexcept -> BidiClass {
            if (c == BidiClass::L) return BidiClass::L;
            if (c == BidiClass::R || c == BidiClass::EN || c == BidiClass::AN) return BidiClass::R;
            return BidiClass::ON;
        };
        const BidiClass embed_dir = ((run_lv & 1u) != 0u) ? BidiClass::R : BidiClass::L;
        for (size_t i = r_start; i < r_end; ++i) {
            if (!isNeutral(types[i])) continue;
            size_t j = i;
            while (j < r_end && isNeutral(types[j])) ++j;
            BidiClass lead = sos;
            for (size_t k = i; k > r_start; --k) {
                const BidiClass s = strongForNeutral(types[k - 1u]);
                if (s != BidiClass::ON) { lead = s; break; }
            }
            BidiClass trail = eos;
            for (size_t k = j; k < r_end; ++k) {
                const BidiClass s = strongForNeutral(types[k]);
                if (s != BidiClass::ON) { trail = s; break; }
            }
            const BidiClass resolved = (lead == trail) ? lead : embed_dir;
            for (size_t k = i; k < j; ++k) {
                if (types[k] != BidiClass::BN) types[k] = resolved;
            }
            i = j - 1u;
        }
        // I1 / I2: implicit levels
        for (size_t i = r_start; i < r_end; ++i) {
            const BidiClass t = types[i];
            if (t == BidiClass::BN) continue;
            const uint8_t lv = levels[i];
            if ((lv & 1u) == 0u) {
                if (t == BidiClass::R) levels[i] = static_cast<uint8_t>(lv + 1u);
                else if (t == BidiClass::AN || t == BidiClass::EN) levels[i] = static_cast<uint8_t>(lv + 2u);
            } else {
                if (t == BidiClass::L || t == BidiClass::EN || t == BidiClass::AN) {
                    levels[i] = static_cast<uint8_t>(lv + 1u);
                }
            }
        }
        r_start = r_end;
    }

    for (size_t i = 0; i < len; ++i) {
        out_levels[seg_start + i] = levels[i];
    }
    return para_level;
}

inline bool isAsciiOrLatinSpace(uint32_t cp) {
    return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f';
}

inline bool isWordSepForCapitalize(uint32_t cp) {
    return isAsciiOrLatinSpace(cp) || cp == 0x00A0u || cp == '-' || cp == '/' ||
           cp == '(' || cp == ')' || cp == '[' || cp == ']' || cp == '{' ||
           cp == '}' || cp == '"' || cp == '\'' || cp == 0x2013u || cp == 0x2014u;
}

inline bool isHyphenCodepoint(uint32_t cp) {
    return cp == '-' || cp == 0x2010u || cp == 0x2013u || cp == 0x2014u || cp == 0x00ADu;
}

inline bool isCjkCodepoint(uint32_t cp) {
    return (cp >= 0x2E80u && cp <= 0x2EFFu) || // CJK Radicals Supplement
           (cp >= 0x3000u && cp <= 0x303Fu) || // CJK Symbols and Punctuation
           (cp >= 0x3040u && cp <= 0x30FFu) || // Hiragana + Katakana
           (cp >= 0x3100u && cp <= 0x312Fu) || // Bopomofo
           (cp >= 0x31F0u && cp <= 0x31FFu) || // Katakana Phonetic Ext
           (cp >= 0x3400u && cp <= 0x4DBFu) || // CJK Ext A
           (cp >= 0x4E00u && cp <= 0x9FFFu) || // CJK Unified Ideographs
           (cp >= 0xAC00u && cp <= 0xD7AFu) || // Hangul Syllables
           (cp >= 0xF900u && cp <= 0xFAFFu) || // CJK Compatibility Ideographs
           (cp >= 0xFF01u && cp <= 0xFF60u) || // Fullwidth Forms
           (cp >= 0x20000u && cp <= 0x2CEAFu); // CJK Ext B..E
}

inline bool isNoLineStart(uint32_t cp) {
    switch (cp) {
        case '.': case ',': case '!': case '?': case ';': case ':':
        case ')': case ']': case '}': case '%':
        case 0x3001u: case 0x3002u: // 、 。
        case 0x3009u: case 0x300Bu: case 0x300Du: case 0x300Fu: case 0x3011u: // 〉》」』】
        case 0x3015u: case 0x3017u: case 0x3019u: case 0x301Bu: // 〕〗〙〛
        case 0x30FCu: case 0x30FBu: // ー ・
        case 0xFF01u: case 0xFF09u: case 0xFF0Cu: case 0xFF0Eu: // ！），．
        case 0xFF1Au: case 0xFF1Bu: case 0xFF1Fu: case 0xFF3Du: case 0xFF5Du: // ：；？］｝
            return true;
        default:
            return false;
    }
}

inline bool isNoLineEnd(uint32_t cp) {
    switch (cp) {
        case '(': case '[': case '{':
        case 0x3008u: case 0x300Au: case 0x300Cu: case 0x300Eu: case 0x3010u: // 〈《「『【
        case 0x3014u: case 0x3016u: case 0x3018u: case 0x301Au: // 〔〖〘〚
        case 0xFF08u: case 0xFF3Bu: case 0xFF5Bu: // （［｛
            return true;
        default:
            return false;
    }
}

struct WhiteSpaceFlags {
    bool collapses_ws = true;
    bool preserves_nl = false;
    bool allows_wrap = true;
    bool hangs_trailing = true;
    bool break_every_space = false;
};

inline WhiteSpaceFlags getWhiteSpaceFlags(WhiteSpaceMode mode) {
    switch (mode) {
        case WhiteSpaceMode::Normal:      return {true, false, true, true, false};
        case WhiteSpaceMode::Nowrap:      return {true, false, false, true, false};
        case WhiteSpaceMode::Pre:         return {false, true, false, false, false};
        case WhiteSpaceMode::PreWrap:     return {false, true, true, true, false};
        case WhiteSpaceMode::PreLine:     return {true, true, true, true, false};
        case WhiteSpaceMode::BreakSpaces: return {false, true, true, false, true};
    }
    return {};
}

inline float computeTabStop(float pen_x, const ParagraphStyle& style, float space_adv_px,
                            float line_indent = 0.0f) {
    const float unit = style.tab_size_is_px ? style.tab_size : (style.tab_size * space_adv_px);
    if (unit <= 0.01f) return pen_x;
    const float origin_x = pen_x + line_indent;
    const float next = (std::floor(origin_x / unit) + 1.0f) * unit;
    return ((next - origin_x < 0.01f) ? (next + unit) : next) - line_indent;
}

void computeStrutMetrics(const PreparedParagraph& prepared,
                         float& out_ascent,
                         float& out_descent,
                         float& out_line_box_h) {
    float base_asc = prepared.style.base_font_size_px * 0.8f;
    float base_desc = prepared.style.base_font_size_px * 0.2f;
    float base_gap = 0.0f;
    for (const auto& sp : prepared.spans) {
        if (!sp.is_atomic_box && (sp.ascent_px > 0.0f || sp.descent_px > 0.0f)) {
            base_asc = sp.ascent_px;
            base_desc = sp.descent_px;
            base_gap = sp.line_gap_px;
            break;
        }
    }
    const float natural_h = base_asc + base_desc + base_gap;
    out_line_box_h = prepared.style.line_height_is_px
        ? prepared.style.line_height
        : (prepared.style.line_height * prepared.style.base_font_size_px);
    if (out_line_box_h <= 0.0f) out_line_box_h = std::max(natural_h, 1.0f);
    const float leading = out_line_box_h - (base_asc + base_desc);
    out_ascent = base_asc + leading * 0.5f;
    out_descent = base_desc + leading * 0.5f;
}

void shapeEllipsis(PreparedParagraph& prepared,
                   TextShaperFn shaper,
                   void* user_data,
                   size_t& shaper_calls) {
    FontHandle font = prepared.style.fallback_font_handle;
    float font_size = prepared.style.base_font_size_px;
    for (const auto& sp : prepared.spans) {
        if (!sp.is_atomic_box && sp.font_handle != kInvalidFontHandle) {
            if (font == kInvalidFontHandle) font = sp.font_handle;
            font_size = sp.font_size;
            break;
        }
    }
    prepared.ellipsis_font_size_px = font_size;
    FontRequestParams req;
    req.font_handle = font;
    req.font_size = font_size;
    req.lang = prepared.style.lang;

    std::vector<ShapedGlyphV2> raw;
    if (shaper) {
        ++shaper_calls;
        shaper(user_data, "\xE2\x80\xA6", req, raw);
        if (raw.empty() || (raw.size() == 1 && raw[0].glyph_id == 0)) {
            raw.clear();
            ++shaper_calls;
            shaper(user_data, "...", req, raw);
        }
    }
    prepared.ellipsis_glyphs.clear();
    prepared.ellipsis_width_px = 0.0f;
    for (const auto& g : raw) {
        const float scale = (g.units_per_em > 0) ? (font_size / static_cast<float>(g.units_per_em)) : 1.0f;
        PreparedParagraph::GlyphItem item;
        item.glyph_id = g.glyph_id;
        item.cluster = g.cluster;
        item.x_advance_px = g.x_advance * scale;
        item.x_offset_px = g.x_offset * scale;
        item.y_offset_px = g.y_offset * scale;
        item.font_handle = (g.font_handle != kInvalidFontHandle) ? g.font_handle : font;
        item.ascent_px = (g.ascender > 0.0f) ? g.ascender * scale : font_size * 0.8f;
        item.descent_px = (g.descender < 0.0f) ? (-g.descender * scale) : font_size * 0.2f;
        item.line_gap_px = g.line_gap * scale;
        prepared.ellipsis_width_px += item.x_advance_px;
        prepared.ellipsis_glyphs.push_back(item);
    }
}

void computeIntrinsicFromPrepared(PreparedParagraph& prepared) {
    const WhiteSpaceFlags ws = getWhiteSpaceFlags(prepared.style.white_space);
    const size_t n = prepared.clusters.size();
    if (n == 0) {
        prepared.min_content_width = 0.0f;
        prepared.max_content_width = 0.0f;
        return;
    }

    // max-content: widest segment separated only by mandatory breaks.
    float max_w = 0.0f;
    float line_w = (prepared.style.text_indent_px > 0.0f) ? prepared.style.text_indent_px : 0.0f;
    float trailing_hang = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        const auto& c = prepared.clusters[i];
        if (c.is_mandatory_break) {
            max_w = std::max(max_w, line_w - trailing_hang);
            line_w = 0.0f;
            trailing_hang = 0.0f;
            continue;
        }
        const float adv = c.is_tab
            ? (computeTabStop(line_w, prepared.style, prepared.space_advance_px) - line_w)
            : c.advance_px;
        line_w += adv;
        if (c.is_space && !c.is_tab && ws.hangs_trailing) trailing_hang += adv;
        else trailing_hang = 0.0f;
    }
    max_w = std::max(max_w, line_w - trailing_hang);
    prepared.max_content_width = std::max(0.0f, max_w);

    if (!ws.allows_wrap) {
        prepared.min_content_width = prepared.max_content_width;
        return;
    }

    // min-content: widest unbreakable unit (respecting OverflowWrap::Anywhere).
    const bool break_anywhere = (prepared.style.overflow_wrap == OverflowWrapMode::Anywhere);
    float min_w = 0.0f;
    float unit_w = (prepared.style.text_indent_px > 0.0f) ? prepared.style.text_indent_px : 0.0f;
    float unit_hang = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        const auto& c = prepared.clusters[i];
        if (c.is_mandatory_break) {
            min_w = std::max(min_w, unit_w - unit_hang);
            unit_w = 0.0f;
            unit_hang = 0.0f;
            continue;
        }
        const float adv = c.is_tab
            ? (computeTabStop(unit_w, prepared.style, prepared.space_advance_px) - unit_w)
            : c.advance_px;
        unit_w += adv;
        if (c.is_space && !c.is_tab && ws.hangs_trailing) unit_hang += adv;
        else unit_hang = 0.0f;
        if (c.can_break_after || break_anywhere) {
            min_w = std::max(min_w, unit_w - unit_hang);
            unit_w = 0.0f;
            unit_hang = 0.0f;
        }
    }
    min_w = std::max(min_w, unit_w - unit_hang);
    prepared.min_content_width = std::max(0.0f, min_w);
}

struct PlacedLineItem {
    uint32_t cluster_index = 0;
    float x = 0.0f;
    float advance = 0.0f;
    float rel_baseline = 0.0f; // Relative to line main baseline (Y-down: + is lower)
    float ascent = 0.0f;
    float descent = 0.0f;
    bool is_top_or_bottom = false;
};

} // namespace

uint64_t hashParagraphInput(const ParagraphStyle& style,
                            const InlineSpanInput* spans,
                            size_t span_count) {
    uint64_t h = 14695981039346656037ULL;
    fnv1aMix(h, style.white_space);
    fnv1aMix(h, style.word_break);
    fnv1aMix(h, style.overflow_wrap);
    fnv1aMix(h, style.text_align);
    fnv1aMix(h, style.text_overflow);
    fnv1aMix(h, style.line_clamp);
    fnv1aMix(h, style.line_height);
    fnv1aMix(h, style.line_height_is_px);
    fnv1aMix(h, style.tab_size);
    fnv1aMix(h, style.tab_size_is_px);
    fnv1aMix(h, style.text_indent_px);
    fnv1aMix(h, style.base_font_size_px);
    fnv1aMix(h, style.fallback_font_handle);
    fnv1aMix(h, style.ellipsis_color_rgba8);
    fnv1aMix(h, style.direction);
    fnv1aMixBytes(h, style.lang.data(), style.lang.size());
    fnv1aMix(h, span_count);
    for (size_t i = 0; i < span_count; ++i) {
        const auto& s = spans[i];
        fnv1aMix(h, s.style_run_id);
        fnv1aMix(h, s.font_handle);
        fnv1aMix(h, s.color_rgba8);
        fnv1aMix(h, s.font_size);
        fnv1aMix(h, s.font_weight);
        fnv1aMix(h, s.italic);
        fnv1aMix(h, s.width_pct);
        fnv1aMix(h, s.letter_spacing_px);
        fnv1aMix(h, s.word_spacing_px);
        fnv1aMix(h, s.text_transform);
        fnv1aMix(h, s.vertical_align);
        fnv1aMix(h, s.vertical_offset_px);
        fnv1aMix(h, s.is_atomic_box);
        fnv1aMix(h, s.box_id);
        fnv1aMix(h, s.box_width_px);
        fnv1aMix(h, s.box_height_px);
        fnv1aMix(h, s.box_baseline_px);
        fnv1aMix(h, s.utf8_text.size());
        fnv1aMixBytes(h, s.utf8_text.data(), s.utf8_text.size());
        fnv1aMix(h, s.lang.size());
        fnv1aMixBytes(h, s.lang.data(), s.lang.size());
    }
    return h;
}

bool prepareParagraph(const ParagraphStyle& style,
                      const InlineSpanInput* spans,
                      size_t span_count,
                      TextShaperFn shaper,
                      void* user_data,
                      PreparedParagraph& out_prepared,
                      size_t* out_shaper_calls) {
    out_prepared = PreparedParagraph{};
    out_prepared.style = style;
    out_prepared.space_advance_px = std::max(style.base_font_size_px * 0.25f, 1.0f);

    size_t local_calls = 0;
    const WhiteSpaceFlags ws = getWhiteSpaceFlags(style.white_space);
    bool prev_was_collapsible_ws = true;
    bool prev_was_word_sep = true;
    bool found_space_adv = false;

    std::string normalized;
    std::vector<ShapedGlyphV2> raw_glyphs;

    auto stripTrailingCollapsibleSpaces = [&]() {
        if (!ws.collapses_ws) return;
        while (!out_prepared.clusters.empty() && out_prepared.clusters.back().is_space &&
               !out_prepared.clusters.back().is_nbsp && !out_prepared.clusters.back().is_mandatory_break) {
            out_prepared.clusters.pop_back();
        }
    };

    auto pushMandatoryBreak = [&](uint32_t span_idx) {
        stripTrailingCollapsibleSpaces();
        PreparedParagraph::Cluster br;
        br.span_index = span_idx;
        br.codepoint = '\n';
        br.is_mandatory_break = true;
        br.can_break_after = true;
        out_prepared.clusters.push_back(br);
        out_prepared.has_hard_break = true;
        prev_was_collapsible_ws = true;
        prev_was_word_sep = true;
    };

    auto pushTab = [&](uint32_t span_idx) {
        PreparedParagraph::Cluster tab;
        tab.span_index = span_idx;
        tab.codepoint = '\t';
        tab.is_tab = true;
        tab.is_space = true;
        tab.can_break_after = ws.allows_wrap;
        out_prepared.clusters.push_back(tab);
        prev_was_word_sep = true;
    };

    auto shapePiece = [&](uint32_t span_idx, const InlineSpanInput& sp, std::string_view piece,
                          uint8_t bidi_level, uint8_t para_level) {
        if (piece.empty() || !shaper) return;
        FontRequestParams req;
        req.style_run_id = sp.style_run_id;
        req.font_handle = sp.font_handle;
        req.font_size = sp.font_size;
        req.font_weight = sp.font_weight;
        req.italic = sp.italic;
        req.width_pct = sp.width_pct;
        req.is_rtl = (bidi_level & 1u) != 0u;
        req.lang = sp.lang.empty() ? style.lang : sp.lang;

        raw_glyphs.clear();
        ++local_calls;
        if (!shaper(user_data, piece, req, raw_glyphs) || raw_glyphs.empty()) {
            return;
        }
        // Normalize visual-order RTL shaper output (descending cluster byte offsets,
        // e.g. raw HarfBuzz HB_DIRECTION_RTL) back into logical ascending cluster order,
        // preserving intra-cluster glyph order so L2 reversal restores exact visual order.
        if (raw_glyphs.size() > 1u && raw_glyphs.front().cluster > raw_glyphs.back().cluster) {
            struct ClusterRange { size_t begin; size_t end; };
            std::vector<ClusterRange> ranges;
            size_t ci = 0;
            while (ci < raw_glyphs.size()) {
                size_t cj = ci + 1u;
                const uint32_t cl = raw_glyphs[ci].cluster;
                while (cj < raw_glyphs.size() && raw_glyphs[cj].cluster == cl) ++cj;
                ranges.push_back(ClusterRange{ci, cj});
                ci = cj;
            }
            if (ranges.size() > 1u) {
                std::vector<ShapedGlyphV2> reordered;
                reordered.reserve(raw_glyphs.size());
                for (size_t ri = ranges.size(); ri > 0u; --ri) {
                    const auto& r = ranges[ri - 1u];
                    for (size_t k = r.begin; k < r.end; ++k) {
                        reordered.push_back(raw_glyphs[k]);
                    }
                }
                raw_glyphs.swap(reordered);
            }
        }

        auto& meta = out_prepared.spans[span_idx];
        size_t g_idx = 0;
        while (g_idx < raw_glyphs.size()) {
            const uint32_t cluster_byte = raw_glyphs[g_idx].cluster;
            const uint32_t glyph_start = static_cast<uint32_t>(out_prepared.glyphs.size());
            float cluster_adv = 0.0f;

            while (g_idx < raw_glyphs.size() && raw_glyphs[g_idx].cluster == cluster_byte) {
                const auto& g = raw_glyphs[g_idx];
                const float scale = (g.units_per_em > 0)
                    ? (sp.font_size / static_cast<float>(g.units_per_em))
                    : 1.0f;
                PreparedParagraph::GlyphItem item;
                item.glyph_id = g.glyph_id;
                item.cluster = g.cluster;
                item.x_advance_px = g.x_advance * scale;
                item.x_offset_px = g.x_offset * scale;
                item.y_offset_px = g.y_offset * scale;
                item.font_handle = (g.font_handle != kInvalidFontHandle) ? g.font_handle : sp.font_handle;
                item.ascent_px = (g.ascender > 0.0f) ? (g.ascender * scale) : (sp.font_size * 0.8f);
                item.descent_px = (g.descender < 0.0f) ? (-g.descender * scale) : (sp.font_size * 0.2f);
                item.line_gap_px = g.line_gap * scale;
                if (item.ascent_px > meta.ascent_px) meta.ascent_px = item.ascent_px;
                if (item.descent_px > meta.descent_px) meta.descent_px = item.descent_px;
                if (item.line_gap_px > meta.line_gap_px) meta.line_gap_px = item.line_gap_px;
                cluster_adv += item.x_advance_px;
                out_prepared.glyphs.push_back(item);
                ++g_idx;
            }

            size_t cp_pos = std::min<size_t>(cluster_byte, piece.size());
            const uint32_t cp = (cp_pos < piece.size()) ? decodeUtf8(piece, cp_pos) : 0;

            PreparedParagraph::Cluster cl;
            cl.glyph_offset = glyph_start;
            cl.glyph_count = static_cast<uint32_t>(out_prepared.glyphs.size()) - glyph_start;
            cl.span_index = span_idx;
            cl.codepoint = cp;
            cl.raw_advance_px = cluster_adv;
            cl.is_space = (cp == ' ');
            cl.is_nbsp = (cp == 0x00A0u);
            cl.is_hyphen = isHyphenCodepoint(cp);
            cl.is_cjk = isCjkCodepoint(cp);
            cl.is_no_line_start = isNoLineStart(cp);
            cl.is_no_line_end = isNoLineEnd(cp);
            cl.bidi_level = bidi_level;
            cl.para_bidi_level = para_level;
            const BidiClass bc = getBidiClass(cp);
            cl.is_bidi_ws = (bc == BidiClass::WS || bc == BidiClass::S || bc == BidiClass::B);
            cl.is_sea_script = isSeaScript(cp);
            cl.is_sea_leading_vowel = isSeaLeadingVowel(cp);
            cl.is_sea_dependent_mark = isSeaDependentMark(cp);
            cl.is_sea_virama = isSeaVirama(cp);

            float extra = sp.letter_spacing_px;
            if (cl.is_space || cl.is_nbsp) {
                extra += sp.word_spacing_px;
                if (!found_space_adv && cluster_adv > 0.0f) {
                    out_prepared.space_advance_px = cluster_adv;
                    found_space_adv = true;
                }
            }
            if (cl.glyph_count > 0 && extra != 0.0f) {
                out_prepared.glyphs.back().x_advance_px += extra;
            }
            cl.advance_px = cluster_adv + extra;
            out_prepared.clusters.push_back(cl);
        }
    };

    auto ensureSoftHyphenGlyph = [&](uint32_t span_idx, const InlineSpanInput& sp) {
        auto& meta = out_prepared.spans[span_idx];
        if (!meta.soft_hyphen_glyphs.empty() || !shaper) return;
        FontRequestParams req;
        req.style_run_id = sp.style_run_id;
        req.font_handle = sp.font_handle;
        req.font_size = sp.font_size;
        req.font_weight = sp.font_weight;
        req.italic = sp.italic;
        req.width_pct = sp.width_pct;
        req.lang = sp.lang.empty() ? style.lang : sp.lang;
        raw_glyphs.clear();
        ++local_calls;
        if (shaper(user_data, "-", req, raw_glyphs) && !raw_glyphs.empty()) {
            meta.soft_hyphen_width_px = 0.0f;
            for (const auto& g : raw_glyphs) {
                const float scale = (g.units_per_em > 0)
                    ? (sp.font_size / static_cast<float>(g.units_per_em)) : 1.0f;
                PreparedParagraph::GlyphItem item;
                item.glyph_id = g.glyph_id;
                item.cluster = g.cluster;
                item.x_advance_px = g.x_advance * scale;
                item.x_offset_px = g.x_offset * scale;
                item.y_offset_px = g.y_offset * scale;
                item.font_handle = (g.font_handle != kInvalidFontHandle) ? g.font_handle : sp.font_handle;
                item.ascent_px = (g.ascender > 0.0f) ? (g.ascender * scale) : (sp.font_size * 0.8f);
                item.descent_px = (g.descender < 0.0f) ? (-g.descender * scale) : (sp.font_size * 0.2f);
                item.line_gap_px = g.line_gap * scale;
                meta.soft_hyphen_width_px += item.x_advance_px;
                meta.soft_hyphen_glyphs.push_back(item);
            }
        }
    };

    // Build flat normalized token stream across all spans for paragraph-wide UAX #9 Bidi.
    enum class TokKind : uint8_t {
        Text,
        MandatoryBreak,
        Tab,
        AtomicBox,
        Zwsp,
        WordJoiner,
        Bom,
        SoftHyphen,
        BidiControl,
    };
    struct NormTok {
        uint32_t span_index = 0;
        uint32_t cp = 0;
        TokKind kind = TokKind::Text;
    };
    std::vector<NormTok> tokens;
    std::vector<BidiClass> tok_classes;

    out_prepared.spans.reserve(span_count);
    for (size_t s_i = 0; s_i < span_count; ++s_i) {
        const auto& sp = spans[s_i];
        PreparedParagraph::SpanMeta meta;
        meta.style_run_id = sp.style_run_id;
        meta.font_handle = sp.font_handle;
        meta.color_rgba8 = sp.color_rgba8;
        meta.font_size = sp.font_size;
        meta.font_weight = sp.font_weight;
        meta.width_pct = sp.width_pct;
        meta.italic = sp.italic;
        meta.letter_spacing_px = sp.letter_spacing_px;
        meta.word_spacing_px = sp.word_spacing_px;
        meta.vertical_align = sp.vertical_align;
        meta.vertical_offset_px = sp.vertical_offset_px;
        meta.is_atomic_box = sp.is_atomic_box;
        meta.box_id = sp.box_id;
        meta.box_width_px = sp.box_width_px;
        meta.box_height_px = sp.box_height_px;
        meta.box_baseline_px = (sp.box_baseline_px >= 0.0f) ? sp.box_baseline_px : sp.box_height_px;
        if (!sp.is_atomic_box) {
            meta.ascent_px = sp.font_size * 0.8f;
            meta.descent_px = sp.font_size * 0.2f;
        } else {
            meta.ascent_px = meta.box_baseline_px;
            meta.descent_px = std::max(0.0f, sp.box_height_px - meta.box_baseline_px);
        }
        const uint32_t span_idx = static_cast<uint32_t>(out_prepared.spans.size());
        out_prepared.spans.push_back(meta);

        if (sp.is_atomic_box) {
            tokens.push_back(NormTok{span_idx, 0u, TokKind::AtomicBox});
            prev_was_collapsible_ws = false;
            prev_was_word_sep = true;
            continue;
        }
        if (sp.utf8_text.empty()) continue;

        auto stripTokTrailingSpaces = [&]() {
            if (!ws.collapses_ws) return;
            while (!tokens.empty() && tokens.back().kind == TokKind::Text && tokens.back().cp == ' ') {
                tokens.pop_back();
            }
        };

        size_t pos = 0;
        while (pos < sp.utf8_text.size()) {
            uint32_t cp = decodeUtf8(sp.utf8_text, pos);
            if (cp == '\r') {
                if (pos < sp.utf8_text.size() && sp.utf8_text[pos] == '\n') ++pos;
                cp = '\n';
            }
            if (cp == '\n') {
                if (ws.preserves_nl) {
                    stripTokTrailingSpaces();
                    tokens.push_back(NormTok{span_idx, '\n', TokKind::MandatoryBreak});
                    prev_was_collapsible_ws = true;
                    prev_was_word_sep = true;
                } else if (ws.collapses_ws) {
                    if (!prev_was_collapsible_ws) {
                        tokens.push_back(NormTok{span_idx, ' ', TokKind::Text});
                        prev_was_collapsible_ws = true;
                    }
                    prev_was_word_sep = true;
                }
                continue;
            }
            if (cp == '\t') {
                if (!ws.collapses_ws) {
                    tokens.push_back(NormTok{span_idx, '\t', TokKind::Tab});
                    prev_was_word_sep = true;
                } else if (!prev_was_collapsible_ws) {
                    tokens.push_back(NormTok{span_idx, ' ', TokKind::Text});
                    prev_was_collapsible_ws = true;
                    prev_was_word_sep = true;
                }
                continue;
            }
            if (cp == 0x200Bu) {
                tokens.push_back(NormTok{span_idx, cp, TokKind::Zwsp});
                prev_was_word_sep = true;
                continue;
            }
            if (cp == 0x2060u) {
                tokens.push_back(NormTok{span_idx, cp, TokKind::WordJoiner});
                continue;
            }
            if (cp == 0xFEFFu) {
                tokens.push_back(NormTok{span_idx, cp, TokKind::Bom});
                continue;
            }
            if (cp == 0x00ADu) {
                tokens.push_back(NormTok{span_idx, cp, TokKind::SoftHyphen});
                ensureSoftHyphenGlyph(span_idx, sp);
                continue;
            }
            if (isBidiFormatControl(cp)) {
                tokens.push_back(NormTok{span_idx, cp, TokKind::BidiControl});
                continue;
            }
            if (isAsciiOrLatinSpace(cp)) {
                if (ws.collapses_ws) {
                    if (!prev_was_collapsible_ws) {
                        tokens.push_back(NormTok{span_idx, ' ', TokKind::Text});
                        prev_was_collapsible_ws = true;
                    }
                } else {
                    tokens.push_back(NormTok{span_idx, ' ', TokKind::Text});
                }
                prev_was_word_sep = true;
                continue;
            }

            prev_was_collapsible_ws = false;
            if (sp.text_transform == TextTransformMode::Uppercase) {
                cp = toUpperSimple(cp);
            } else if (sp.text_transform == TextTransformMode::Lowercase) {
                cp = toLowerSimple(cp);
            } else if (sp.text_transform == TextTransformMode::Capitalize) {
                if (prev_was_word_sep && !isWordSepForCapitalize(cp)) {
                    cp = toUpperSimple(cp);
                }
            }
            prev_was_word_sep = isWordSepForCapitalize(cp);
            tokens.push_back(NormTok{span_idx, cp, TokKind::Text});
        }
    }

    if (ws.collapses_ws) {
        while (!tokens.empty() && tokens.back().kind == TokKind::Text && tokens.back().cp == ' ') {
            tokens.pop_back();
        }
    }

    // Resolve UAX #9 Bidi levels per hard-break-delimited paragraph segment.
    tok_classes.resize(tokens.size());
    for (size_t i = 0; i < tokens.size(); ++i) {
        tok_classes[i] = (tokens[i].kind == TokKind::AtomicBox)
            ? BidiClass::ON
            : (tokens[i].kind == TokKind::MandatoryBreak)
                  ? BidiClass::B
                  : (tokens[i].kind == TokKind::Tab)
                        ? BidiClass::S
                        : getBidiClass(tokens[i].cp);
    }
    std::vector<uint8_t> tok_levels(tokens.size(), 0u);
    std::vector<uint8_t> tok_para_levels(tokens.size(), 0u);
    uint8_t first_para_level = (style.direction == TextDirectionMode::Rtl) ? 1u : 0u;
    bool got_first_para = false;
    size_t seg_start = 0;
    while (seg_start < tokens.size()) {
        size_t seg_end = seg_start;
        while (seg_end < tokens.size() && tokens[seg_end].kind != TokKind::MandatoryBreak) {
            ++seg_end;
        }
        const uint8_t pl = resolveBidiParagraph(tok_classes, seg_start, seg_end, style.direction, tok_levels);
        if (!got_first_para) {
            first_para_level = pl;
            got_first_para = true;
        }
        for (size_t k = seg_start; k < seg_end; ++k) tok_para_levels[k] = pl;
        if (seg_end < tokens.size()) {
            tok_levels[seg_end] = pl;
            tok_para_levels[seg_end] = pl;
            seg_start = seg_end + 1u;
        } else {
            break;
        }
    }
    out_prepared.base_bidi_level = first_para_level;

    // Shape contiguous (span_index, bidi_level) text runs in logical order.
    size_t ti = 0;
    while (ti < tokens.size()) {
        const auto& tk = tokens[ti];
        const uint8_t lv = tok_levels[ti];
        const uint8_t plv = tok_para_levels[ti];
        if (tk.kind == TokKind::Text) {
            normalized.clear();
            size_t tj = ti;
            while (tj < tokens.size() &&
                   tokens[tj].kind == TokKind::Text &&
                   tokens[tj].span_index == tk.span_index &&
                   tok_levels[tj] == lv) {
                appendUtf8(tokens[tj].cp, normalized);
                ++tj;
            }
            shapePiece(tk.span_index, spans[tk.span_index], normalized, lv, plv);
            ti = tj;
            continue;
        }
        if (tk.kind == TokKind::MandatoryBreak) {
            pushMandatoryBreak(tk.span_index);
            out_prepared.clusters.back().bidi_level = plv;
            out_prepared.clusters.back().para_bidi_level = plv;
            out_prepared.clusters.back().is_bidi_ws = true;
        } else if (tk.kind == TokKind::Tab) {
            pushTab(tk.span_index);
            out_prepared.clusters.back().bidi_level = lv;
            out_prepared.clusters.back().para_bidi_level = plv;
            out_prepared.clusters.back().is_bidi_ws = true;
        } else if (tk.kind == TokKind::AtomicBox) {
            const auto& sp = spans[tk.span_index];
            PreparedParagraph::Cluster box_cl;
            box_cl.span_index = tk.span_index;
            box_cl.advance_px = sp.box_width_px;
            box_cl.raw_advance_px = sp.box_width_px;
            box_cl.is_atomic_box = true;
            box_cl.bidi_level = lv;
            box_cl.para_bidi_level = plv;
            out_prepared.clusters.push_back(box_cl);
        } else if (tk.kind == TokKind::Zwsp) {
            PreparedParagraph::Cluster z;
            z.span_index = tk.span_index;
            z.codepoint = 0x200Bu;
            z.is_zwsp = true;
            z.bidi_level = lv;
            z.para_bidi_level = plv;
            out_prepared.clusters.push_back(z);
        } else if (tk.kind == TokKind::WordJoiner) {
            PreparedParagraph::Cluster wj;
            wj.span_index = tk.span_index;
            wj.codepoint = 0x2060u;
            wj.is_wj = true;
            wj.bidi_level = lv;
            wj.para_bidi_level = plv;
            out_prepared.clusters.push_back(wj);
        } else if (tk.kind == TokKind::Bom) {
            PreparedParagraph::Cluster bm;
            bm.span_index = tk.span_index;
            bm.codepoint = 0xFEFFu;
            bm.is_bom = true;
            bm.bidi_level = lv;
            bm.para_bidi_level = plv;
            out_prepared.clusters.push_back(bm);
        } else if (tk.kind == TokKind::SoftHyphen) {
            PreparedParagraph::Cluster sh;
            sh.span_index = tk.span_index;
            sh.codepoint = 0x00ADu;
            sh.is_soft_hyphen = true;
            sh.is_hyphen = true;
            sh.bidi_level = lv;
            sh.para_bidi_level = plv;
            out_prepared.clusters.push_back(sh);
        }
        ++ti;
    }

    stripTrailingCollapsibleSpaces();

    // Compute soft break opportunities between adjacent clusters in logical order.
    const size_t cn = out_prepared.clusters.size();
    for (size_t i = 0; i < cn; ++i) {
        auto& cur = out_prepared.clusters[i];
        if (cur.is_mandatory_break) {
            cur.can_break_after = true;
            continue;
        }
        if (i + 1 >= cn) {
            cur.can_break_after = ws.allows_wrap;
            continue;
        }
        const auto& nxt = out_prepared.clusters[i + 1];
        if (!ws.allows_wrap || nxt.is_mandatory_break) {
            continue;
        }
        // Word Joiner (U+2060) and BOM/ZWNBSP (U+FEFF) glue both neighbors.
        if (cur.is_wj || cur.is_bom || nxt.is_wj || nxt.is_bom) {
            continue;
        }
        if (cur.is_zwsp || cur.is_soft_hyphen) {
            cur.can_break_after = true;
            continue;
        }
        if (cur.is_tab) {
            cur.can_break_after = true;
            continue;
        }
        if (cur.is_space && !cur.is_nbsp) {
            if (ws.break_every_space || !nxt.is_space || nxt.is_nbsp) {
                cur.can_break_after = true;
            }
            continue;
        }
        if (cur.is_atomic_box || nxt.is_atomic_box) {
            if (!cur.is_nbsp && !nxt.is_nbsp && !nxt.is_no_line_start && !cur.is_no_line_end) {
                cur.can_break_after = true;
            }
            continue;
        }
        if (style.word_break == WordBreakMode::BreakAll) {
            if (!cur.is_no_line_end && !nxt.is_no_line_start && !nxt.is_space &&
                !cur.is_nbsp && !nxt.is_nbsp && !nxt.is_sea_dependent_mark) {
                cur.can_break_after = true;
            }
            continue;
        }
        if (cur.is_hyphen && !nxt.is_no_line_start && !nxt.is_space) {
            cur.can_break_after = true;
            continue;
        }
        if (style.word_break == WordBreakMode::Normal &&
            (cur.is_cjk || nxt.is_cjk) &&
            !cur.is_no_line_end && !nxt.is_no_line_start &&
            !nxt.is_space && !cur.is_nbsp && !nxt.is_nbsp) {
            cur.can_break_after = true;
            continue;
        }
        // Thai / Lao / Khmer / Myanmar cluster break opportunities (syllable bases only).
        if (style.word_break == WordBreakMode::Normal &&
            cur.is_sea_script && nxt.is_sea_script &&
            !cur.is_sea_leading_vowel && !cur.is_sea_virama &&
            !nxt.is_sea_dependent_mark && !nxt.is_no_line_start && !cur.is_no_line_end &&
            !cur.is_nbsp && !nxt.is_nbsp) {
            cur.can_break_after = true;
        }
    }

    if (style.text_overflow == TextOverflowMode::Ellipsis || style.line_clamp > 0) {
        shapeEllipsis(out_prepared, shaper, user_data, local_calls);
    }
    computeIntrinsicFromPrepared(out_prepared);

    if (out_shaper_calls) *out_shaper_calls += local_calls;
    return true;
}

void layoutParagraph(const PreparedParagraph& prepared,
                     float avail_width,
                     ParagraphLayout& out_layout) {
    out_layout = ParagraphLayout{};
    out_layout.avail_width = avail_width;
    out_layout.min_content_width = prepared.min_content_width;
    out_layout.max_content_width = prepared.max_content_width;
    out_layout.base_bidi_level = prepared.base_bidi_level;

    const size_t n = prepared.clusters.size();
    if (n == 0) return;

    const ParagraphStyle& style = prepared.style;
    const WhiteSpaceFlags ws = getWhiteSpaceFlags(style.white_space);
    const bool constrained = std::isfinite(avail_width) && avail_width >= 0.0f;
    const bool can_force_break = (style.overflow_wrap == OverflowWrapMode::BreakWord ||
                                  style.overflow_wrap == OverflowWrapMode::Anywhere);

    float strut_asc = 0.0f;
    float strut_desc = 0.0f;
    float strut_h = 0.0f;
    computeStrutMetrics(prepared, strut_asc, strut_desc, strut_h);
    const float base_x_height = style.base_font_size_px * 0.5f;

    float cursor_y = 0.0f;
    size_t idx = 0;
    uint32_t line_idx = 0;
    bool ended_with_hard_break = false;
    std::vector<PlacedLineItem> items;
    std::vector<float> extra_space_add;

    while (idx < n) {
        const float line_indent = (line_idx == 0) ? style.text_indent_px : 0.0f;
        const float max_w = constrained ? std::max(0.0f, avail_width - line_indent)
                                        : std::numeric_limits<float>::infinity();

        size_t line_start = idx;
        size_t line_end = idx;
        size_t last_break_end = idx;
        size_t last_non_sh_break_end = idx;
        float pen_x = 0.0f;
        bool hard_break = false;
        bool wrapped_soft = false;

        items.clear();
        for (size_t i = line_start; i < n; ++i) {
            const auto& c = prepared.clusters[i];
            if (c.is_mandatory_break) {
                line_end = i;
                idx = i + 1;
                hard_break = true;
                break;
            }
            const float adv = c.is_tab
                ? (computeTabStop(pen_x, style, prepared.space_advance_px, line_indent) - pen_x)
                : c.advance_px;

            if (constrained && ws.allows_wrap && (pen_x + adv > max_w + 1e-4f)) {
                if (c.is_space && !c.is_tab && ws.hangs_trailing) {
                    items.push_back(PlacedLineItem{static_cast<uint32_t>(i), pen_x, adv, 0.0f, 0.0f, 0.0f, false});
                    pen_x += adv;
                    line_end = i + 1;
                    if (c.can_break_after) {
                        last_break_end = i + 1;
                        last_non_sh_break_end = i + 1;
                    }
                    idx = i + 1;
                    continue;
                }
                if (last_break_end > line_start) {
                    line_end = last_break_end;
                    idx = last_break_end;
                    wrapped_soft = true;
                    break;
                }
                if (can_force_break && i > line_start) {
                    line_end = i;
                    idx = i;
                    wrapped_soft = true;
                    break;
                }
            }

            items.push_back(PlacedLineItem{static_cast<uint32_t>(i), pen_x, adv, 0.0f, 0.0f, 0.0f, false});
            pen_x += adv;
            line_end = i + 1;
            idx = i + 1;
            if (c.can_break_after) {
                if (c.is_soft_hyphen) {
                    const float sh_w = prepared.spans[c.span_index].soft_hyphen_width_px;
                    if (!constrained || (pen_x + sh_w <= max_w + 1e-4f)) {
                        last_break_end = i + 1;
                    } else if (last_non_sh_break_end > line_start) {
                        last_break_end = last_non_sh_break_end;
                    }
                } else {
                    last_break_end = i + 1;
                    last_non_sh_break_end = i + 1;
                }
            }
        }

        const size_t keep_count = line_end - line_start;
        if (keep_count < items.size()) items.resize(keep_count);
        ended_with_hard_break = hard_break && (idx == n);

        // Trim trailing hanging spaces from line width & visible glyphs.
        size_t visible_count = items.size();
        if (ws.hangs_trailing) {
            while (visible_count > 0) {
                const auto& tc = prepared.clusters[items[visible_count - 1].cluster_index];
                if (!tc.is_space || tc.is_nbsp || tc.is_tab) break;
                --visible_count;
            }
        }
        items.resize(visible_count);

        // Check if this wrapped line broke directly after a soft hyphen (U+00AD).
        bool synthesize_soft_hyphen = false;
        uint32_t soft_hyphen_cluster_idx = 0;
        if (wrapped_soft && !hard_break && idx < n && !items.empty()) {
            const uint32_t last_ci = items.back().cluster_index;
            const auto& last_cl = prepared.clusters[last_ci];
            if (last_cl.is_soft_hyphen && !prepared.spans[last_cl.span_index].soft_hyphen_glyphs.empty()) {
                synthesize_soft_hyphen = true;
                soft_hyphen_cluster_idx = last_ci;
            }
        }

        const float sh_extra_w = synthesize_soft_hyphen
            ? prepared.spans[prepared.clusters[soft_hyphen_cluster_idx].span_index].soft_hyphen_width_px
            : 0.0f;
        float line_w = (items.empty() ? 0.0f : (items.back().x + items.back().advance)) + sh_extra_w;
        const bool is_last_line = (idx >= n);
        const bool clamped_here = (style.line_clamp > 0 && (line_idx + 1 == style.line_clamp) && !is_last_line);
        const bool wants_ellipsis =
            clamped_here ||
            (style.text_overflow == TextOverflowMode::Ellipsis && constrained &&
             line_w > max_w + 1e-4f);

        bool add_ellipsis = false;
        if (wants_ellipsis && !prepared.ellipsis_glyphs.empty()) {
            const float budget = constrained ? std::max(0.0f, max_w - prepared.ellipsis_width_px)
                                             : std::numeric_limits<float>::infinity();
            if (clamped_here || line_w > max_w + 1e-4f) {
                while (!items.empty() && (items.back().x + items.back().advance > budget + 1e-4f)) {
                    items.pop_back();
                }
                while (!items.empty()) {
                    const auto& tc = prepared.clusters[items.back().cluster_index];
                    if (!tc.is_space || tc.is_nbsp || tc.is_tab) break;
                    items.pop_back();
                }
                line_w = items.empty() ? 0.0f : (items.back().x + items.back().advance);
                add_ellipsis = true;
                out_layout.truncated = true;
            }
        } else if (clamped_here) {
            out_layout.truncated = true;
        }

        const float total_line_w = line_w + (add_ellipsis ? prepared.ellipsis_width_px : 0.0f);

        // CSS 2.1 §10.8.1 inline vertical alignment passes.
        float top_extent = strut_asc;     // Magnitude above baseline (>= 0)
        float bottom_extent = strut_desc; // Magnitude below baseline (>= 0)

        for (auto& it : items) {
            const auto& c = prepared.clusters[it.cluster_index];
            const auto& sp = prepared.spans[c.span_index];
            it.ascent = sp.ascent_px;
            it.descent = sp.descent_px;
            switch (sp.vertical_align) {
                case VerticalAlignMode::Baseline:
                    it.rel_baseline = -sp.vertical_offset_px;
                    break;
                case VerticalAlignMode::Sub:
                    it.rel_baseline = style.base_font_size_px * 0.2f - sp.vertical_offset_px;
                    break;
                case VerticalAlignMode::Super:
                    it.rel_baseline = -style.base_font_size_px * 0.35f - sp.vertical_offset_px;
                    break;
                case VerticalAlignMode::Middle: {
                    const float half = (it.ascent + it.descent) * 0.5f;
                    // Item center aligns to baseline - x_height / 2.
                    it.rel_baseline = (it.ascent - half) - (base_x_height * 0.5f) - sp.vertical_offset_px;
                    break;
                }
                case VerticalAlignMode::Top:
                case VerticalAlignMode::Bottom:
                    it.is_top_or_bottom = true;
                    break;
            }
            if (!it.is_top_or_bottom) {
                top_extent = std::max(top_extent, it.ascent - it.rel_baseline);
                bottom_extent = std::max(bottom_extent, it.descent + it.rel_baseline);
            }
        }
        float line_h = std::max(top_extent + bottom_extent, strut_h);
        for (const auto& it : items) {
            if (it.is_top_or_bottom) {
                line_h = std::max(line_h, it.ascent + it.descent);
            }
        }
        // Extra height from Top/Bottom distributes below (Top) or above (Bottom).
        for (auto& it : items) {
            const auto& sp = prepared.spans[prepared.clusters[it.cluster_index].span_index];
            if (sp.vertical_align == VerticalAlignMode::Top) {
                it.rel_baseline = (-top_extent) + it.ascent - sp.vertical_offset_px;
            } else if (sp.vertical_align == VerticalAlignMode::Bottom) {
                it.rel_baseline = (line_h - top_extent) - it.descent - sp.vertical_offset_px;
            }
        }

        const uint8_t line_base_level = (line_start < n)
            ? prepared.clusters[line_start].para_bidi_level
            : prepared.base_bidi_level;

        // Horizontal alignment & justify distribution (with Start/End resolved via base direction).
        float align_dx = line_indent;
        extra_space_add.assign(items.size(), 0.0f);
        float final_line_w = total_line_w;

        TextAlignMode effective_align = style.text_align;
        if (effective_align == TextAlignMode::Start) {
            effective_align = ((line_base_level & 1u) != 0u) ? TextAlignMode::Right : TextAlignMode::Left;
        } else if (effective_align == TextAlignMode::End) {
            effective_align = ((line_base_level & 1u) != 0u) ? TextAlignMode::Left : TextAlignMode::Right;
        }

        // Apply UAX #9 L1/L2 visual reordering to wrapped line items (logical -> visual).
        std::vector<uint8_t> vis_levels(items.size(), line_base_level);
        bool has_rtl_item = (line_base_level & 1u) != 0u;
        for (size_t k = 0; k < items.size(); ++k) {
            const auto& cl = prepared.clusters[items[k].cluster_index];
            vis_levels[k] = cl.bidi_level;
            if ((cl.bidi_level & 1u) != 0u) has_rtl_item = true;
        }
        if (has_rtl_item && !items.empty()) {
            // L1: Reset segment/paragraph separators and trailing whitespace to line_base_level.
            for (size_t k = items.size(); k > 0u; --k) {
                const auto& cl = prepared.clusters[items[k - 1u].cluster_index];
                if (cl.is_bidi_ws || cl.is_space || cl.is_tab) {
                    vis_levels[k - 1u] = line_base_level;
                } else {
                    break;
                }
            }
            for (size_t k = 0; k < items.size(); ++k) {
                const auto& cl = prepared.clusters[items[k].cluster_index];
                if (cl.is_tab || cl.is_mandatory_break) {
                    vis_levels[k] = line_base_level;
                }
            }
            // L2: Reverse contiguous subsequences from max_level down to lowest odd level.
            uint8_t max_lv = 0u;
            uint8_t min_odd = 255u;
            for (uint8_t lv : vis_levels) {
                if (lv > max_lv) max_lv = lv;
                if ((lv & 1u) != 0u && lv < min_odd) min_odd = lv;
            }
            if (min_odd <= max_lv) {
                for (int lv = static_cast<int>(max_lv); lv >= static_cast<int>(min_odd); --lv) {
                    size_t s = 0;
                    while (s < items.size()) {
                        while (s < items.size() && vis_levels[s] < static_cast<uint8_t>(lv)) ++s;
                        size_t e = s;
                        while (e < items.size() && vis_levels[e] >= static_cast<uint8_t>(lv)) ++e;
                        if (e - s > 1u) {
                            std::reverse(items.begin() + static_cast<ptrdiff_t>(s),
                                         items.begin() + static_cast<ptrdiff_t>(e));
                            std::reverse(vis_levels.begin() + static_cast<ptrdiff_t>(s),
                                         vis_levels.begin() + static_cast<ptrdiff_t>(e));
                        }
                        s = e;
                    }
                }
            }
        }

        if (constrained) {
            if (effective_align == TextAlignMode::Center) {
                align_dx = line_indent + (max_w - total_line_w) * 0.5f;
            } else if (effective_align == TextAlignMode::Right) {
                align_dx = line_indent + (max_w - total_line_w);
            } else if (effective_align == TextAlignMode::Justify &&
                       !hard_break && !is_last_line && !add_ellipsis && !clamped_here &&
                       total_line_w < max_w - 1e-4f && items.size() > 1) {
                size_t space_gaps = 0;
                for (size_t k = 0; k + 1 < items.size(); ++k) {
                    const auto& c = prepared.clusters[items[k].cluster_index];
                    if (c.is_space && !c.is_nbsp && !c.is_tab) ++space_gaps;
                }
                const float spare = max_w - total_line_w;
                if (space_gaps > 0) {
                    const float per_gap = spare / static_cast<float>(space_gaps);
                    for (size_t k = 0; k + 1 < items.size(); ++k) {
                        const auto& c = prepared.clusters[items[k].cluster_index];
                        if (c.is_space && !c.is_nbsp && !c.is_tab) extra_space_add[k] = per_gap;
                    }
                    final_line_w = max_w;
                } else {
                    size_t cjk_gaps = 0;
                    for (size_t k = 0; k + 1 < items.size(); ++k) {
                        if (prepared.clusters[items[k].cluster_index].is_cjk ||
                            prepared.clusters[items[k + 1].cluster_index].is_cjk) {
                            ++cjk_gaps;
                        }
                    }
                    if (cjk_gaps > 0) {
                        const float per_gap = spare / static_cast<float>(cjk_gaps);
                        for (size_t k = 0; k + 1 < items.size(); ++k) {
                            if (prepared.clusters[items[k].cluster_index].is_cjk ||
                                prepared.clusters[items[k + 1].cluster_index].is_cjk) {
                                extra_space_add[k] = per_gap;
                            }
                        }
                        final_line_w = max_w;
                    }
                }
            }
        }

        ParagraphLine line;
        line.x = align_dx;
        line.y = cursor_y;
        line.width = final_line_w;
        line.height = line_h;
        line.ascent = top_extent;
        line.descent = line_h - top_extent;
        line.baseline_y = cursor_y + top_extent;
        line.run_offset = static_cast<uint32_t>(out_layout.positioned_runs.size());
        line.box_offset = static_cast<uint32_t>(out_layout.positioned_boxes.size());
        line.hard_break = hard_break;
        line.truncated_with_ellipsis = add_ellipsis;
        line.base_bidi_level = line_base_level;

        // Emit positioned runs, glyphs, and atomic boxes in visual order.
        float pen = align_dx;
        bool force_new_run = true;
        auto emitExtraGlyphs = [&](uint32_t span_idx, const std::vector<PreparedParagraph::GlyphItem>& gvec,
                                   float item_baseline_y, uint8_t item_bidi_lv) {
            const auto& sp = prepared.spans[span_idx];
            for (const auto& g : gvec) {
                const bool can_merge =
                    !force_new_run &&
                    !out_layout.positioned_runs.empty() &&
                    out_layout.positioned_runs.size() > line.run_offset &&
                    !out_layout.positioned_runs.back().is_ellipsis &&
                    out_layout.positioned_runs.back().font_handle == g.font_handle &&
                    out_layout.positioned_runs.back().color_rgba8 == sp.color_rgba8 &&
                    out_layout.positioned_runs.back().font_size == sp.font_size &&
                    out_layout.positioned_runs.back().font_weight == sp.font_weight &&
                    out_layout.positioned_runs.back().width_pct == sp.width_pct &&
                    out_layout.positioned_runs.back().italic == sp.italic &&
                    out_layout.positioned_runs.back().style_run_id == sp.style_run_id &&
                    out_layout.positioned_runs.back().bidi_level == item_bidi_lv &&
                    std::fabs(out_layout.positioned_runs.back().baseline_y - item_baseline_y) < 1e-3f;
                if (!can_merge) {
                    PositionedGlyphRun run;
                    run.font_handle = g.font_handle;
                    run.color_rgba8 = sp.color_rgba8;
                    run.font_size = sp.font_size;
                    run.font_weight = sp.font_weight;
                    run.width_pct = sp.width_pct;
                    run.italic = sp.italic;
                    run.bidi_level = item_bidi_lv;
                    run.style_run_id = sp.style_run_id;
                    run.baseline_x = pen;
                    run.baseline_y = item_baseline_y;
                    run.glyph_offset = static_cast<uint32_t>(out_layout.positioned_glyphs.size());
                    out_layout.positioned_runs.push_back(run);
                    force_new_run = false;
                }
                PositionedGlyph pg;
                pg.glyph_id = g.glyph_id;
                pg.cluster = g.cluster;
                pg.x = pen + g.x_offset_px;
                pg.y = item_baseline_y - g.y_offset_px;
                pg.x_advance = g.x_advance_px;
                out_layout.positioned_glyphs.push_back(pg);
                out_layout.positioned_runs.back().glyph_count += 1;
                out_layout.positioned_runs.back().advance_width += g.x_advance_px;
                pen += g.x_advance_px;
            }
        };

        for (size_t k = 0; k < items.size(); ++k) {
            const auto& it = items[k];
            const auto& c = prepared.clusters[it.cluster_index];
            const auto& sp = prepared.spans[c.span_index];
            const float item_baseline_y = line.baseline_y + it.rel_baseline;
            const float gap_add = extra_space_add[k];
            const uint8_t item_bidi_lv = vis_levels[k];

            if (c.is_atomic_box) {
                PositionedAtomicBox box;
                box.box_id = sp.box_id;
                box.style_run_id = sp.style_run_id;
                box.x = pen;
                box.y = item_baseline_y - sp.box_baseline_px;
                box.width = sp.box_width_px;
                box.height = sp.box_height_px;
                box.baseline_y = item_baseline_y;
                out_layout.positioned_boxes.push_back(box);
                pen += it.advance + gap_add;
                force_new_run = true;
                continue;
            }

            if (synthesize_soft_hyphen && it.cluster_index == soft_hyphen_cluster_idx) {
                emitExtraGlyphs(c.span_index, sp.soft_hyphen_glyphs, item_baseline_y, item_bidi_lv);
                continue;
            }

            if (c.is_tab || c.glyph_count == 0) {
                pen += it.advance + gap_add;
                if (c.is_tab) force_new_run = true;
                continue;
            }

            for (uint32_t gi = 0; gi < c.glyph_count; ++gi) {
                const auto& g = prepared.glyphs[c.glyph_offset + gi];
                const float g_adv = g.x_advance_px + ((gi + 1 == c.glyph_count) ? gap_add : 0.0f);
                const bool can_merge =
                    !force_new_run &&
                    !out_layout.positioned_runs.empty() &&
                    out_layout.positioned_runs.size() > line.run_offset &&
                    !out_layout.positioned_runs.back().is_ellipsis &&
                    out_layout.positioned_runs.back().font_handle == g.font_handle &&
                    out_layout.positioned_runs.back().color_rgba8 == sp.color_rgba8 &&
                    out_layout.positioned_runs.back().font_size == sp.font_size &&
                    out_layout.positioned_runs.back().font_weight == sp.font_weight &&
                    out_layout.positioned_runs.back().width_pct == sp.width_pct &&
                    out_layout.positioned_runs.back().italic == sp.italic &&
                    out_layout.positioned_runs.back().style_run_id == sp.style_run_id &&
                    out_layout.positioned_runs.back().bidi_level == item_bidi_lv &&
                    std::fabs(out_layout.positioned_runs.back().baseline_y - item_baseline_y) < 1e-3f;
                if (!can_merge) {
                    PositionedGlyphRun run;
                    run.font_handle = g.font_handle;
                    run.color_rgba8 = sp.color_rgba8;
                    run.font_size = sp.font_size;
                    run.font_weight = sp.font_weight;
                    run.width_pct = sp.width_pct;
                    run.italic = sp.italic;
                    run.bidi_level = item_bidi_lv;
                    run.style_run_id = sp.style_run_id;
                    run.baseline_x = pen;
                    run.baseline_y = item_baseline_y;
                    run.glyph_offset = static_cast<uint32_t>(out_layout.positioned_glyphs.size());
                    out_layout.positioned_runs.push_back(run);
                    force_new_run = false;
                }
                PositionedGlyph pg;
                pg.glyph_id = g.glyph_id;
                pg.cluster = g.cluster;
                pg.x = pen + g.x_offset_px;
                pg.y = item_baseline_y - g.y_offset_px;
                pg.x_advance = g_adv;
                out_layout.positioned_glyphs.push_back(pg);
                out_layout.positioned_runs.back().glyph_count += 1;
                out_layout.positioned_runs.back().advance_width += g_adv;
                pen += g_adv;
            }
        }

        if (add_ellipsis) {
            PositionedGlyphRun erun;
            erun.font_handle = prepared.ellipsis_glyphs[0].font_handle;
            erun.color_rgba8 = style.ellipsis_color_rgba8;
            erun.font_size = prepared.ellipsis_font_size_px;
            erun.baseline_x = pen;
            erun.baseline_y = line.baseline_y;
            erun.advance_width = prepared.ellipsis_width_px;
            erun.glyph_offset = static_cast<uint32_t>(out_layout.positioned_glyphs.size());
            erun.glyph_count = static_cast<uint32_t>(prepared.ellipsis_glyphs.size());
            erun.is_ellipsis = true;
            for (const auto& g : prepared.ellipsis_glyphs) {
                PositionedGlyph pg;
                pg.glyph_id = g.glyph_id;
                pg.cluster = g.cluster;
                pg.x = pen + g.x_offset_px;
                pg.y = line.baseline_y - g.y_offset_px;
                pg.x_advance = g.x_advance_px;
                out_layout.positioned_glyphs.push_back(pg);
                pen += g.x_advance_px;
            }
            out_layout.positioned_runs.push_back(erun);
        }

        line.run_count = static_cast<uint32_t>(out_layout.positioned_runs.size()) - line.run_offset;
        line.box_count = static_cast<uint32_t>(out_layout.positioned_boxes.size()) - line.box_offset;
        out_layout.content_width = std::max(out_layout.content_width, line.x + line.width);
        out_layout.lines.push_back(line);

        cursor_y += line_h;
        ++line_idx;
        if (clamped_here) break;
    }

    if (ended_with_hard_break && (style.line_clamp == 0 || line_idx < style.line_clamp)) {
        ParagraphLine blank;
        blank.y = cursor_y;
        blank.height = strut_h;
        blank.ascent = strut_asc;
        blank.descent = strut_desc;
        blank.baseline_y = cursor_y + strut_asc;
        blank.run_offset = static_cast<uint32_t>(out_layout.positioned_runs.size());
        blank.box_offset = static_cast<uint32_t>(out_layout.positioned_boxes.size());
        out_layout.lines.push_back(blank);
        cursor_y += strut_h;
    }

    out_layout.content_height = cursor_y;
}

ParagraphLayoutCache::ParagraphLayoutCache(size_t max_layout_entries,
                                           size_t max_prepared_entries)
    : max_layout_entries_(std::max<size_t>(1, max_layout_entries)),
      max_prepared_entries_(std::max<size_t>(1, max_prepared_entries)) {}

int32_t ParagraphLayoutCache::quantizeWidth(float avail_width) {
    if (!std::isfinite(avail_width) || avail_width < 0.0f) {
        return std::numeric_limits<int32_t>::max();
    }
    const double scaled = static_cast<double>(avail_width) * 64.0;
    if (scaled >= static_cast<double>(std::numeric_limits<int32_t>::max() - 1)) {
        return std::numeric_limits<int32_t>::max() - 1;
    }
    return static_cast<int32_t>(std::llround(scaled));
}

const PreparedParagraph* ParagraphLayoutCache::getOrPrepare(uint64_t content_version_hash,
                                                            const ParagraphStyle& style,
                                                            const InlineSpanInput* spans,
                                                            size_t span_count,
                                                            TextShaperFn shaper,
                                                            void* user_data) {
    auto it = prepared_.find(content_version_hash);
    if (it != prepared_.end()) {
        ++stats_.prepare_cache_hits;
        return it->second.get();
    }
    if (prepared_.size() >= max_prepared_entries_) {
        prepared_.erase(prepared_.begin());
    }
    auto prep = std::make_unique<PreparedParagraph>();
    ++stats_.shaping_passes;
    prepareParagraph(style, spans, span_count, shaper, user_data, *prep, &stats_.shaper_callbacks);
    const PreparedParagraph* ptr = prep.get();
    prepared_.emplace(content_version_hash, std::move(prep));
    return ptr;
}

IntrinsicWidths ParagraphLayoutCache::measureIntrinsic(uint64_t content_version_hash,
                                                       const ParagraphStyle& style,
                                                       const InlineSpanInput* spans,
                                                       size_t span_count,
                                                       TextShaperFn shaper,
                                                       void* user_data) {
    const PreparedParagraph* prep = getOrPrepare(content_version_hash, style, spans, span_count, shaper, user_data);
    return IntrinsicWidths{prep->min_content_width, prep->max_content_width};
}

const ParagraphLayout* ParagraphLayoutCache::getOrLayout(uint64_t content_version_hash,
                                                         float avail_width,
                                                         const ParagraphStyle& style,
                                                         const InlineSpanInput* spans,
                                                         size_t span_count,
                                                         TextShaperFn shaper,
                                                         void* user_data) {
    const LayoutKey key{content_version_hash, quantizeWidth(avail_width)};
    auto lit = layouts_.find(key);
    if (lit != layouts_.end()) {
        ++stats_.layout_cache_hits;
        return lit->second.get();
    }
    const PreparedParagraph* prep = getOrPrepare(content_version_hash, style, spans, span_count, shaper, user_data);
    if (layouts_.size() >= max_layout_entries_) {
        layouts_.erase(layouts_.begin());
    }
    auto layout = std::make_unique<ParagraphLayout>();
    ++stats_.layout_passes;
    layoutParagraph(*prep, avail_width, *layout);
    const ParagraphLayout* ptr = layout.get();
    layouts_.emplace(key, std::move(layout));
    return ptr;
}

const ParagraphLayout* ParagraphLayoutCache::findLayout(uint64_t content_version_hash,
                                                        float avail_width) const {
    const LayoutKey key{content_version_hash, quantizeWidth(avail_width)};
    auto lit = layouts_.find(key);
    return (lit != layouts_.end()) ? lit->second.get() : nullptr;
}

void ParagraphLayoutCache::invalidate(uint64_t content_version_hash) {
    prepared_.erase(content_version_hash);
    for (auto it = layouts_.begin(); it != layouts_.end();) {
        if (it->first.content_hash == content_version_hash) {
            it = layouts_.erase(it);
        } else {
            ++it;
        }
    }
}

void ParagraphLayoutCache::clear() {
    prepared_.clear();
    layouts_.clear();
}

} // namespace dong::render
