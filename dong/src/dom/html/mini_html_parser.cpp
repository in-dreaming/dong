#include "mini_html_parser.hpp"

#include <algorithm>
#include <array>

namespace dong::dom {

namespace {

inline bool isAsciiAlpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

inline bool isAsciiUpper(char c) {
    return c >= 'A' && c <= 'Z';
}

inline bool isAsciiDigit(char c) {
    return c >= '0' && c <= '9';
}

inline bool isAsciiAlnum(char c) {
    return isAsciiAlpha(c) || isAsciiDigit(c);
}

inline bool isAsciiSpace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}

inline char toAsciiLower(char c) {
    return isAsciiUpper(c) ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline int hexDigitValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

inline bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (toAsciiLower(a[i]) != toAsciiLower(b[i])) return false;
    }
    return true;
}

inline bool isAllWhitespace(std::string_view sv) {
    for (char c : sv) {
        if (!isAsciiSpace(c)) return false;
    }
    return true;
}

constexpr void appendReplacementChar(std::string& out) {
    out.append("\xEF\xBF\xBD", 3);
}

// Windows-1252 C1 mapping (0x80..0x9F) for HTML5 numeric character references.
constexpr std::array<uint16_t, 32> kWin1252Table = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

struct NamedEntity {
    std::string_view name;
    uint32_t codepoint;
};

// Strictly ASCII-sorted common HTML5 named character references.
constexpr NamedEntity kNamedEntities[] = {
    {"AElig", 0x00C6},   {"Aacute", 0x00C1}, {"Acirc", 0x00C2},  {"Agrave", 0x00C0},
    {"Alpha", 0x0391},   {"Aring", 0x00C5},  {"Atilde", 0x00C3}, {"Auml", 0x00C4},
    {"Beta", 0x0392},    {"Ccedil", 0x00C7}, {"Chi", 0x03A7},    {"Dagger", 0x2021},
    {"Delta", 0x0394},   {"ETH", 0x00D0},    {"Eacute", 0x00C9}, {"Ecirc", 0x00CA},
    {"Egrave", 0x00C8},  {"Epsilon", 0x0395},{"Eta", 0x0397},    {"Euml", 0x00CB},
    {"Gamma", 0x0393},   {"Iacute", 0x00CD}, {"Icirc", 0x00CE},  {"Igrave", 0x00CC},
    {"Iota", 0x0399},    {"Iuml", 0x00CF},   {"Kappa", 0x039A},  {"Lambda", 0x039B},
    {"Mu", 0x039C},      {"Ntilde", 0x00D1}, {"Nu", 0x039D},     {"OElig", 0x0152},
    {"Oacute", 0x00D3},  {"Ocirc", 0x00D4},  {"Ograve", 0x00D2}, {"Omega", 0x03A9},
    {"Omicron", 0x039F}, {"Oslash", 0x00D8}, {"Otilde", 0x00D5}, {"Ouml", 0x00D6},
    {"Phi", 0x03A6},     {"Pi", 0x03A0},     {"Prime", 0x2033},  {"Psi", 0x03A8},
    {"Rho", 0x03A1},     {"Sigma", 0x03A3},  {"THORN", 0x00DE},  {"Tau", 0x03A4},
    {"Theta", 0x0398},   {"Uacute", 0x00DA}, {"Ucirc", 0x00DB},  {"Ugrave", 0x00D9},
    {"Upsilon", 0x03A5}, {"Uuml", 0x00DC},   {"Xi", 0x039E},     {"Yacute", 0x00DD},
    {"Yuml", 0x0178},    {"Zeta", 0x0396},   {"aacute", 0x00E1}, {"acirc", 0x00E2},
    {"acute", 0x00B4},   {"aelig", 0x00E6},  {"agrave", 0x00E0}, {"alpha", 0x03B1},
    {"amp", 0x0026},     {"and", 0x2227},    {"ang", 0x2220},    {"apos", 0x0027},
    {"aring", 0x00E5},   {"asymp", 0x2248},  {"atilde", 0x00E3}, {"auml", 0x00E4},
    {"bdquo", 0x201E},   {"beta", 0x03B2},   {"brvbar", 0x00A6}, {"bull", 0x2022},
    {"cap", 0x2229},     {"ccedil", 0x00E7}, {"cedil", 0x00B8},  {"cent", 0x00A2},
    {"check", 0x2713},   {"chi", 0x03C7},    {"clubs", 0x2663},  {"cong", 0x2245},
    {"copy", 0x00A9},    {"crarr", 0x21B5},  {"cross", 0x2717},  {"cup", 0x222A},
    {"curren", 0x00A4},  {"dArr", 0x21D3},
    {"dagger", 0x2020},  {"darr", 0x2193},   {"deg", 0x00B0},    {"delta", 0x03B4},
    {"diams", 0x2666},   {"divide", 0x00F7}, {"eacute", 0x00E9}, {"ecirc", 0x00EA},
    {"egrave", 0x00E8},  {"empty", 0x2205},  {"emsp", 0x2003},   {"ensp", 0x2002},
    {"epsilon", 0x03B5}, {"equiv", 0x2261},  {"eta", 0x03B7},    {"eth", 0x00F0},
    {"euml", 0x00EB},    {"euro", 0x20AC},   {"exist", 0x2203},  {"fnof", 0x0192},
    {"forall", 0x2200},  {"frac12", 0x00BD}, {"frac14", 0x00BC}, {"frac34", 0x00BE},
    {"gamma", 0x03B3},   {"ge", 0x2265},     {"gt", 0x003E},     {"hArr", 0x21D4},
    {"harr", 0x2194},    {"hearts", 0x2665}, {"hellip", 0x2026}, {"iacute", 0x00ED},
    {"icirc", 0x00EE},   {"iexcl", 0x00A1},  {"igrave", 0x00EC}, {"infin", 0x221E},
    {"int", 0x222B},     {"iota", 0x03B9},   {"iquest", 0x00BF}, {"isin", 0x2208},
    {"iuml", 0x00EF},    {"kappa", 0x03BA},  {"lArr", 0x21D0},   {"lambda", 0x03BB},
    {"lang", 0x27E8},    {"laquo", 0x00AB},  {"larr", 0x2190},   {"lceil", 0x2308},
    {"ldquo", 0x201C},   {"le", 0x2264},     {"lfloor", 0x230A}, {"lowast", 0x2217},
    {"loz", 0x25CA},     {"lrm", 0x200E},    {"lsaquo", 0x2039}, {"lsquo", 0x2018},
    {"lt", 0x003C},      {"macr", 0x00AF},   {"mdash", 0x2014},  {"micro", 0x00B5},
    {"middot", 0x00B7},  {"minus", 0x2212},  {"mu", 0x03BC},     {"nabla", 0x2207},
    {"nbsp", 0x00A0},    {"ndash", 0x2013},  {"ne", 0x2260},     {"ni", 0x220B},
    {"not", 0x00AC},     {"notin", 0x2209},  {"ntilde", 0x00F1}, {"nu", 0x03BD},
    {"oacute", 0x00F3},  {"ocirc", 0x00F4},  {"oelig", 0x0153},  {"ograve", 0x00F2},
    {"oline", 0x203E},   {"omega", 0x03C9},  {"omicron", 0x03BF},{"oplus", 0x2295},
    {"or", 0x2228},      {"ordf", 0x00AA},   {"ordm", 0x00BA},   {"oslash", 0x00F8},
    {"otilde", 0x00F5},  {"otimes", 0x2297}, {"ouml", 0x00F6},   {"para", 0x00B6},
    {"part", 0x2202},    {"permil", 0x2030}, {"perp", 0x22A5},   {"phi", 0x03C6},
    {"pi", 0x03C0},      {"plusmn", 0x00B1}, {"pound", 0x00A3},  {"prime", 0x2032},
    {"prod", 0x220F},    {"prop", 0x221D},   {"psi", 0x03C8},    {"quot", 0x0022},
    {"rArr", 0x21D2},    {"radic", 0x221A},  {"rang", 0x27E9},   {"raquo", 0x00BB},
    {"rarr", 0x2192},    {"rceil", 0x2309},  {"rdquo", 0x201D},  {"reg", 0x00AE},
    {"rfloor", 0x230B},  {"rho", 0x03C1},    {"rlm", 0x200F},    {"rsaquo", 0x203A},
    {"rsquo", 0x2019},   {"sbquo", 0x201A},  {"sect", 0x00A7},   {"shy", 0x00AD},
    {"sigma", 0x03C3},   {"sigmaf", 0x03C2}, {"sim", 0x223C},    {"spades", 0x2660},
    {"sub", 0x2282},     {"sube", 0x2286},   {"sum", 0x2211},    {"sup", 0x2283},
    {"sup1", 0x00B9},    {"sup2", 0x00B2},   {"sup3", 0x00B3},   {"supe", 0x2287},
    {"szlig", 0x00DF},   {"tau", 0x03C4},    {"there4", 0x2234}, {"theta", 0x03B8},
    {"thinsp", 0x2009},  {"thorn", 0x00FE},  {"tilde", 0x02DC},  {"times", 0x00D7},
    {"trade", 0x2122},   {"uArr", 0x21D1},   {"uacute", 0x00FA}, {"uarr", 0x2191},
    {"ucirc", 0x00FB},   {"ugrave", 0x00F9}, {"uml", 0x00A8},    {"upsih", 0x03D2},
    {"upsilon", 0x03C5}, {"uuml", 0x00FC},   {"xi", 0x03BE},     {"yacute", 0x00FD},
    {"yen", 0x00A5},     {"yuml", 0x00FF},   {"zeta", 0x03B6},   {"zwj", 0x200D},
    {"zwnj", 0x200C},
};

constexpr bool isEntityTableSorted() {
    for (size_t i = 1; i < std::size(kNamedEntities); ++i) {
        if (!(kNamedEntities[i - 1].name < kNamedEntities[i].name)) {
            return false;
        }
    }
    return true;
}

static_assert(isEntityTableSorted(), "kNamedEntities must be strictly sorted by ASCII order");

uint32_t lookupNamedEntity(std::string_view name) {
    size_t lo = 0;
    size_t hi = std::size(kNamedEntities);
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const int cmp = kNamedEntities[mid].name.compare(name);
        if (cmp == 0) return kNamedEntities[mid].codepoint;
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

bool isLegacySemicolonlessEntity(std::string_view name) {
    return name == "amp" || name == "lt" || name == "gt" || name == "quot" ||
           name == "nbsp" || name == "copy" || name == "reg";
}

bool isHeadingTag(std::string_view tag) {
    return tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6';
}

bool isBlockClosingP(std::string_view tag) {
    return tag == "address" || tag == "article" || tag == "aside" ||
           tag == "blockquote" || tag == "center" || tag == "details" ||
           tag == "dialog" || tag == "dir" || tag == "div" || tag == "dl" ||
           tag == "fieldset" || tag == "figcaption" || tag == "figure" ||
           tag == "footer" || tag == "form" || tag == "header" ||
           tag == "hgroup" || tag == "hr" || tag == "listing" ||
           tag == "main" || tag == "menu" || tag == "nav" || tag == "ol" ||
           tag == "p" || tag == "pre" || tag == "search" || tag == "section" ||
           tag == "summary" || tag == "table" || tag == "ul" || isHeadingTag(tag);
}

bool isTableSectionTag(std::string_view tag) {
    return tag == "tbody" || tag == "thead" || tag == "tfoot";
}

bool isTableCellTag(std::string_view tag) {
    return tag == "td" || tag == "th";
}

bool isTableStructureTag(std::string_view tag) {
    return tag == "caption" || tag == "col" || tag == "colgroup" ||
           tag == "tbody" || tag == "thead" || tag == "tfoot" ||
           tag == "tr" || tag == "td" || tag == "th";
}

bool isHeadMetadataTag(std::string_view tag) {
    return tag == "base" || tag == "basefont" || tag == "bgsound" ||
           tag == "link" || tag == "meta" || tag == "noframes" ||
           tag == "script" || tag == "style" || tag == "template" ||
           tag == "title";
}

bool isRawTextTag(std::string_view tag) {
    return tag == "style" || tag == "iframe" || tag == "noembed" ||
           tag == "noframes" || tag == "xmp";
}

bool isRcDataTag(std::string_view tag) {
    return tag == "textarea" || tag == "title";
}

bool isSpecialElement(std::string_view tag) {
    return tag == "address" || tag == "applet" || tag == "area" ||
           tag == "article" || tag == "aside" || tag == "base" ||
           tag == "basefont" || tag == "bgsound" || tag == "blockquote" ||
           tag == "body" || tag == "br" || tag == "button" ||
           tag == "caption" || tag == "center" || tag == "col" ||
           tag == "colgroup" || tag == "dd" || tag == "details" ||
           tag == "dialog" || tag == "dir" || tag == "div" || tag == "dl" ||
           tag == "dt" || tag == "embed" || tag == "fieldset" ||
           tag == "figcaption" || tag == "figure" || tag == "footer" ||
           tag == "form" || tag == "frame" || tag == "frameset" ||
           isHeadingTag(tag) || tag == "head" || tag == "header" ||
           tag == "hgroup" || tag == "hr" || tag == "html" ||
           tag == "iframe" || tag == "img" || tag == "input" ||
           tag == "li" || tag == "link" || tag == "listing" ||
           tag == "main" || tag == "marquee" || tag == "menu" ||
           tag == "meta" || tag == "nav" || tag == "noembed" ||
           tag == "noframes" || tag == "noscript" || tag == "object" ||
           tag == "ol" || tag == "p" || tag == "param" || tag == "pre" ||
           tag == "script" || tag == "search" || tag == "section" ||
           tag == "select" || tag == "source" || tag == "style" ||
           tag == "summary" || tag == "table" || tag == "tbody" ||
           tag == "td" || tag == "template" || tag == "textarea" ||
           tag == "tfoot" || tag == "th" || tag == "thead" ||
           tag == "title" || tag == "tr" || tag == "track" || tag == "ul" ||
           tag == "wbr" || tag == "xmp";
}

bool isBlockEndTag(std::string_view tag) {
    return tag == "address" || tag == "article" || tag == "aside" ||
           tag == "blockquote" || tag == "button" || tag == "center" ||
           tag == "details" || tag == "dialog" || tag == "dir" ||
           tag == "div" || tag == "dl" || tag == "fieldset" ||
           tag == "figcaption" || tag == "figure" || tag == "footer" ||
           tag == "header" || tag == "hgroup" || tag == "listing" ||
           tag == "main" || tag == "menu" || tag == "nav" || tag == "ol" ||
           tag == "pre" || tag == "search" || tag == "section" ||
           tag == "summary" || tag == "ul";
}

bool isScopeBoundary(std::string_view tag, bool is_default_like) {
    if (tag == "applet" || tag == "caption" || tag == "html" ||
        tag == "table" || tag == "td" || tag == "th" ||
        tag == "marquee" || tag == "object" || tag == "template") {
        return true;
    }
    return !is_default_like && tag == "button";
}

} // namespace

const char* parseErrorCodeName(ParseErrorCode code) {
    switch (code) {
        case ParseErrorCode::None: return "None";
        case ParseErrorCode::UnexpectedEof: return "UnexpectedEof";
        case ParseErrorCode::InvalidTagName: return "InvalidTagName";
        case ParseErrorCode::InvalidAttributeName: return "InvalidAttributeName";
        case ParseErrorCode::UnexpectedCharacter: return "UnexpectedCharacter";
        case ParseErrorCode::UnclosedComment: return "UnclosedComment";
        case ParseErrorCode::UnclosedRawText: return "UnclosedRawText";
        case ParseErrorCode::DuplicateAttribute: return "DuplicateAttribute";
        case ParseErrorCode::MismatchedEndTag: return "MismatchedEndTag";
        case ParseErrorCode::UnexpectedStartTag: return "UnexpectedStartTag";
        case ParseErrorCode::UnexpectedEndTag: return "UnexpectedEndTag";
        case ParseErrorCode::InvalidNumericEntity: return "InvalidNumericEntity";
        case ParseErrorCode::NullByte: return "NullByte";
        case ParseErrorCode::MaxDepthExceeded: return "MaxDepthExceeded";
    }
    return "Unknown";
}

MiniHtmlParser::MiniHtmlParser(const HtmlParserOptions& options)
    : options_(options) {}

bool MiniHtmlParser::isVoidElement(std::string_view lower_tag) {
    return lower_tag == "area" || lower_tag == "base" || lower_tag == "br" ||
           lower_tag == "col" || lower_tag == "embed" || lower_tag == "hr" ||
           lower_tag == "img" || lower_tag == "input" || lower_tag == "link" ||
           lower_tag == "meta" || lower_tag == "param" || lower_tag == "source" ||
           lower_tag == "track" || lower_tag == "wbr";
}

void MiniHtmlParser::encodeUtf8(uint32_t codepoint, std::string& out) {
    if (codepoint <= 0x7F) {
        out.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
        appendReplacementChar(out);
    }
}

bool MiniHtmlParser::decodeEntity(std::string_view after_amp,
                                  std::string& out_utf8,
                                  bool in_attribute,
                                  size_t& consumed,
                                  bool* invalid_numeric) {
    consumed = 0;
    if (invalid_numeric) *invalid_numeric = false;
    if (after_amp.empty()) return false;

    if (after_amp[0] == '#') {
        size_t i = 1;
        bool is_hex = false;
        if (i < after_amp.size() && (after_amp[i] == 'x' || after_amp[i] == 'X')) {
            is_hex = true;
            ++i;
        }
        const size_t digits_start = i;
        uint32_t value = 0;
        bool overflow = false;
        while (i < after_amp.size()) {
            const int d = is_hex ? hexDigitValue(after_amp[i])
                                 : (isAsciiDigit(after_amp[i]) ? after_amp[i] - '0' : -1);
            if (d < 0) break;
            if (!overflow) {
                const uint32_t base = is_hex ? 16u : 10u;
                if (value > 0x10FFFFu) {
                    overflow = true;
                } else {
                    value = value * base + static_cast<uint32_t>(d);
                    if (value > 0x10FFFFu) overflow = true;
                }
            }
            ++i;
        }
        if (i == digits_start) {
            if (invalid_numeric) *invalid_numeric = true;
            return false;
        }
        if (i < after_amp.size() && after_amp[i] == ';') {
            ++i;
        } else if (invalid_numeric) {
            *invalid_numeric = true;
        }
        consumed = i;

        if (overflow || value == 0 || (value >= 0xD800 && value <= 0xDFFF)) {
            if (invalid_numeric) *invalid_numeric = true;
            appendReplacementChar(out_utf8);
            return true;
        }
        if (value >= 0x80 && value <= 0x9F) {
            value = kWin1252Table[value - 0x80];
        }
        encodeUtf8(value, out_utf8);
        return true;
    }

    size_t i = 0;
    while (i < after_amp.size() && isAsciiAlnum(after_amp[i]) && i < 32) {
        ++i;
    }
    if (i == 0) return false;

    const std::string_view candidate = after_amp.substr(0, i);
    const bool has_semi = (i < after_amp.size() && after_amp[i] == ';');
    if (has_semi) {
        const uint32_t cp = lookupNamedEntity(candidate);
        if (cp != 0) {
            encodeUtf8(cp, out_utf8);
            consumed = i + 1;
            return true;
        }
        return false;
    }

    // Legacy semicolon-less entities (HTML5 §13.2.5.73 attribute guard).
    if (isLegacySemicolonlessEntity(candidate)) {
        const char next = (i < after_amp.size()) ? after_amp[i] : '\0';
        if (in_attribute && (next == '=' || isAsciiAlnum(next))) {
            return false;
        }
        const uint32_t cp = lookupNamedEntity(candidate);
        if (cp != 0) {
            encodeUtf8(cp, out_utf8);
            consumed = i;
            return true;
        }
    }
    return false;
}

void MiniHtmlParser::resetState(std::string_view input, HtmlTreeSink& sink, bool fragment_mode) {
    sink_ = &sink;
    input_ = input;
    pos_ = 0;
    tag_start_offset_ = 0;
    fragment_mode_ = fragment_mode;
    doctype_seen_ = false;
    skip_next_leading_lf_ = false;
    mode_ = InsertionMode::Initial;
    raw_mode_ = RawMode::None;
    raw_end_tag_.clear();
    root_id_ = kInvalidNodeId;
    html_id_ = kInvalidNodeId;
    head_id_ = kInvalidNodeId;
    body_id_ = kInvalidNodeId;
    result_ = ParseResult{};
    stack_.clear();
    attr_spans_.clear();
    attrs_.clear();
    attr_arena_.clear();
}

ParseResult MiniHtmlParser::parse(std::string_view html, HtmlTreeSink& sink) {
    resetState(html, sink, false);
    root_id_ = sink.createDocument();
    result_.root = root_id_;
    if (root_id_ == kInvalidNodeId) {
        result_.ok = false;
        return result_;
    }
    runTokenizer();
    return result_;
}

ParseResult MiniHtmlParser::parseFragment(std::string_view html,
                                          std::string_view context_tag,
                                          HtmlTreeSink& sink) {
    resetState(html, sink, true);
    root_id_ = sink.createDocumentFragment();
    result_.root = root_id_;
    if (root_id_ == kInvalidNodeId) {
        result_.ok = false;
        return result_;
    }

    std::string lower_ctx;
    if (context_tag.empty()) {
        lower_ctx = "body";
    } else {
        lower_ctx.reserve(context_tag.size());
        for (char c : context_tag) lower_ctx.push_back(toAsciiLower(c));
    }

    OpenElement ctx_frame;
    ctx_frame.id = root_id_;
    ctx_frame.tag = lower_ctx;
    ctx_frame.is_context = true;
    ctx_frame.in_foreign = (lower_ctx == "svg" || lower_ctx == "math");
    stack_.push_back(std::move(ctx_frame));

    if (lower_ctx == "title" || lower_ctx == "textarea") {
        raw_mode_ = RawMode::RcData;
        raw_end_tag_ = lower_ctx;
        mode_ = InsertionMode::InBody;
    } else if (lower_ctx == "script") {
        raw_mode_ = RawMode::ScriptData;
        raw_end_tag_ = lower_ctx;
        mode_ = InsertionMode::InBody;
    } else if (isRawTextTag(lower_ctx)) {
        raw_mode_ = RawMode::RawText;
        raw_end_tag_ = lower_ctx;
        mode_ = InsertionMode::InBody;
    } else {
        resetInsertionMode();
    }

    runTokenizer();
    return result_;
}

void MiniHtmlParser::recordError(ParseErrorCode code, size_t offset, std::string_view detail) {
    if (result_.error_count == 0) {
        result_.first_error = code;
        result_.first_error_offset = offset;
    }
    ++result_.error_count;
    sink_->onParseError(code, offset, detail);
}

std::string_view MiniHtmlParser::copyLowered(std::string_view raw, std::string& storage) {
    bool needs_lower = false;
    for (char c : raw) {
        if (isAsciiUpper(c)) {
            needs_lower = true;
            break;
        }
    }
    if (!needs_lower) return raw;
    storage.resize(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        storage[i] = toAsciiLower(raw[i]);
    }
    return storage;
}

std::string_view MiniHtmlParser::decodeTextOrAttr(size_t start,
                                                  size_t end,
                                                  bool in_attribute,
                                                  bool strip_leading_lf,
                                                  std::string& storage) {
    if (strip_leading_lf && start < end) {
        if (input_[start] == '\r') {
            ++start;
            if (start < end && input_[start] == '\n') ++start;
        } else if (input_[start] == '\n') {
            ++start;
        }
    }
    if (start >= end) return {};

    bool needs_copy = false;
    for (size_t i = start; i < end; ++i) {
        const char c = input_[i];
        if (c == '&' || c == '\r' || c == '\0') {
            needs_copy = true;
            break;
        }
    }
    if (!needs_copy) {
        return input_.substr(start, end - start);
    }

    storage.clear();
    storage.reserve(end - start);
    for (size_t i = start; i < end; ++i) {
        const char c = input_[i];
        if (c == '\r') {
            if (i + 1 < end && input_[i + 1] == '\n') ++i;
            storage.push_back('\n');
        } else if (c == '\0') {
            recordError(ParseErrorCode::NullByte, i, "null byte replaced with U+FFFD");
            appendReplacementChar(storage);
        } else if (c == '&') {
            size_t consumed = 0;
            bool invalid_num = false;
            if (decodeEntity(input_.substr(i + 1, end - (i + 1)), storage, in_attribute, consumed, &invalid_num)) {
                if (invalid_num) {
                    recordError(ParseErrorCode::InvalidNumericEntity, i, "invalid or unterminated numeric entity");
                }
                i += consumed;
            } else {
                if (invalid_num) {
                    recordError(ParseErrorCode::InvalidNumericEntity, i, "invalid numeric entity");
                }
                storage.push_back('&');
            }
        } else {
            storage.push_back(c);
        }
    }
    return storage;
}

MiniHtmlParser::AttrSpan MiniHtmlParser::makeAttrSpan(std::string_view raw_name,
                                                       size_t val_start,
                                                       size_t val_end) {
    AttrSpan span;
    bool name_needs_lower = false;
    for (char c : raw_name) {
        if (isAsciiUpper(c) || c == '\0') {
            name_needs_lower = true;
            break;
        }
    }
    if (!name_needs_lower) {
        span.name_off = static_cast<size_t>(raw_name.data() - input_.data());
        span.name_len = raw_name.size();
        span.name_in_arena = false;
    } else {
        span.name_off = attr_arena_.size();
        span.name_len = raw_name.size();
        span.name_in_arena = true;
        for (char c : raw_name) {
            if (c == '\0') {
                recordError(ParseErrorCode::NullByte, tag_start_offset_, "null byte in attribute name");
                appendReplacementChar(attr_arena_);
            } else {
                attr_arena_.push_back(toAsciiLower(c));
            }
        }
        span.name_len = attr_arena_.size() - span.name_off;
    }

    if (val_start >= val_end) {
        span.val_off = 0;
        span.val_len = 0;
        span.val_in_arena = false;
        return span;
    }

    bool val_needs_copy = false;
    for (size_t i = val_start; i < val_end; ++i) {
        const char c = input_[i];
        if (c == '&' || c == '\r' || c == '\0') {
            val_needs_copy = true;
            break;
        }
    }
    if (!val_needs_copy) {
        span.val_off = val_start;
        span.val_len = val_end - val_start;
        span.val_in_arena = false;
    } else {
        span.val_off = attr_arena_.size();
        span.val_in_arena = true;
        for (size_t i = val_start; i < val_end; ++i) {
            const char c = input_[i];
            if (c == '\r') {
                if (i + 1 < val_end && input_[i + 1] == '\n') ++i;
                attr_arena_.push_back('\n');
            } else if (c == '\0') {
                recordError(ParseErrorCode::NullByte, i, "null byte in attribute value");
                appendReplacementChar(attr_arena_);
            } else if (c == '&') {
                size_t consumed = 0;
                bool invalid_num = false;
                if (decodeEntity(input_.substr(i + 1, val_end - (i + 1)), attr_arena_, true, consumed, &invalid_num)) {
                    if (invalid_num) {
                        recordError(ParseErrorCode::InvalidNumericEntity, i, "invalid numeric entity in attribute");
                    }
                    i += consumed;
                } else {
                    if (invalid_num) {
                        recordError(ParseErrorCode::InvalidNumericEntity, i, "invalid numeric entity in attribute");
                    }
                    attr_arena_.push_back('&');
                }
            } else {
                attr_arena_.push_back(c);
            }
        }
        span.val_len = attr_arena_.size() - span.val_off;
    }
    return span;
}

void MiniHtmlParser::materializeAttrs() {
    attrs_.clear();
    attrs_.reserve(attr_spans_.size());
    for (const AttrSpan& s : attr_spans_) {
        const std::string_view name = s.name_in_arena
            ? std::string_view(attr_arena_).substr(s.name_off, s.name_len)
            : input_.substr(s.name_off, s.name_len);
        bool dup = false;
        for (const Attribute& existing : attrs_) {
            if (existing.name == name) {
                dup = true;
                break;
            }
        }
        if (dup) {
            recordError(ParseErrorCode::DuplicateAttribute, tag_start_offset_, name);
            continue;
        }
        const std::string_view val = (s.val_len == 0)
            ? std::string_view{}
            : (s.val_in_arena
                   ? std::string_view(attr_arena_).substr(s.val_off, s.val_len)
                   : input_.substr(s.val_off, s.val_len));
        attrs_.push_back(Attribute{name, val});
    }
}

void MiniHtmlParser::runTokenizer() {
    while (pos_ < input_.size()) {
        if (raw_mode_ != RawMode::None) {
            scanRawOrRcData();
        } else if (input_[pos_] == '<') {
            scanMarkup();
        } else {
            scanText();
        }
    }
    if (raw_mode_ != RawMode::None && !(fragment_mode_ && stack_.size() == 1 && currentIsContext())) {
        recordError(ParseErrorCode::UnclosedRawText, input_.size(), raw_end_tag_);
    }
}

void MiniHtmlParser::scanText() {
    const size_t start = pos_;
    while (pos_ < input_.size() && input_[pos_] != '<') {
        ++pos_;
    }
    const bool strip_lf = skip_next_leading_lf_;
    skip_next_leading_lf_ = false;
    const std::string_view text = decodeTextOrAttr(start, pos_, false, strip_lf, text_buf_);
    if (!text.empty()) {
        processText(text, isAllWhitespace(text));
    }
}

void MiniHtmlParser::scanRawOrRcData() {
    const size_t content_start = pos_;
    const size_t end_tag_len = raw_end_tag_.size();
    bool script_escaped = false;
    bool script_double_escaped = false;
    size_t close_pos = std::string_view::npos;
    size_t after_close_pos = input_.size();

    while (pos_ < input_.size()) {
        const char c = input_[pos_];
        if (raw_mode_ == RawMode::ScriptData && c == '<' && pos_ + 4 <= input_.size() &&
            input_.substr(pos_, 4) == "<!--") {
            script_escaped = true;
            pos_ += 4;
            continue;
        }
        if (raw_mode_ == RawMode::ScriptData && script_escaped && c == '-' &&
            pos_ + 3 <= input_.size() && input_.substr(pos_, 3) == "-->") {
            script_escaped = false;
            script_double_escaped = false;
            pos_ += 3;
            continue;
        }
        if (raw_mode_ == RawMode::ScriptData && script_escaped && !script_double_escaped &&
            c == '<' && pos_ + 1 + end_tag_len < input_.size() &&
            equalsIgnoreCaseAscii(input_.substr(pos_ + 1, end_tag_len), raw_end_tag_)) {
            const char after = input_[pos_ + 1 + end_tag_len];
            if (isAsciiSpace(after) || after == '/' || after == '>') {
                script_double_escaped = true;
                pos_ += 1 + end_tag_len;
                continue;
            }
        }
        if (c == '<' && pos_ + 2 + end_tag_len <= input_.size() && input_[pos_ + 1] == '/' &&
            equalsIgnoreCaseAscii(input_.substr(pos_ + 2, end_tag_len), raw_end_tag_)) {
            const size_t delim_pos = pos_ + 2 + end_tag_len;
            const char delim = (delim_pos < input_.size()) ? input_[delim_pos] : '\0';
            if (isAsciiSpace(delim) || delim == '/' || delim == '>') {
                if (raw_mode_ == RawMode::ScriptData && script_double_escaped) {
                    script_double_escaped = false;
                    pos_ = delim_pos;
                    continue;
                }
                close_pos = pos_;
                size_t scan = delim_pos;
                // Skip optional attributes on closing tag until '>'.
                while (scan < input_.size() && input_[scan] != '>') {
                    ++scan;
                }
                if (scan < input_.size()) {
                    ++scan;
                    after_close_pos = scan;
                    break;
                }
                // Unclosed closing tag at EOF: treat rest as raw text.
                close_pos = std::string_view::npos;
                pos_ = input_.size();
                break;
            }
        }
        ++pos_;
    }

    const size_t content_end = (close_pos != std::string_view::npos) ? close_pos : input_.size();
    const bool strip_lf = skip_next_leading_lf_;
    skip_next_leading_lf_ = false;

    if (raw_mode_ == RawMode::RcData) {
        const std::string_view text = decodeTextOrAttr(content_start, content_end, false, strip_lf, text_buf_);
        if (!text.empty()) {
            appendTextToCurrent(text);
        }
    } else {
        // RAWTEXT / ScriptData: normalize CRLF/CR and replace null bytes, no entity decoding.
        size_t s = content_start;
        if (strip_lf && s < content_end) {
            if (input_[s] == '\r') {
                ++s;
                if (s < content_end && input_[s] == '\n') ++s;
            } else if (input_[s] == '\n') {
                ++s;
            }
        }
        if (s < content_end) {
            bool needs_norm = false;
            for (size_t i = s; i < content_end; ++i) {
                if (input_[i] == '\r' || input_[i] == '\0') {
                    needs_norm = true;
                    break;
                }
            }
            if (!needs_norm) {
                appendTextToCurrent(input_.substr(s, content_end - s));
            } else {
                text_buf_.clear();
                text_buf_.reserve(content_end - s);
                for (size_t i = s; i < content_end; ++i) {
                    if (input_[i] == '\r') {
                        if (i + 1 < content_end && input_[i + 1] == '\n') ++i;
                        text_buf_.push_back('\n');
                    } else if (input_[i] == '\0') {
                        recordError(ParseErrorCode::NullByte, i, "null byte in raw text");
                        appendReplacementChar(text_buf_);
                    } else {
                        text_buf_.push_back(input_[i]);
                    }
                }
                appendTextToCurrent(text_buf_);
            }
        }
    }

    if (close_pos != std::string_view::npos) {
        const std::string closed_tag = raw_end_tag_;
        raw_mode_ = RawMode::None;
        raw_end_tag_.clear();
        pos_ = after_close_pos;
        processEndTag(closed_tag);
    } else {
        pos_ = input_.size();
    }
}

void MiniHtmlParser::scanMarkup() {
    tag_start_offset_ = pos_;
    skip_next_leading_lf_ = false;
    if (pos_ + 1 >= input_.size()) {
        // Lone '<' at EOF is emitted as literal text.
        ++pos_;
        processText("<", false);
        return;
    }

    const char next = input_[pos_ + 1];
    if (isAsciiAlpha(next)) {
        scanStartTag(pos_ + 1);
    } else if (next == '/') {
        if (pos_ + 2 >= input_.size()) {
            recordError(ParseErrorCode::UnexpectedEof, pos_, "truncated end tag");
            pos_ = input_.size();
            processText("</", false);
        } else if (input_[pos_ + 2] == '>') {
            recordError(ParseErrorCode::InvalidTagName, pos_, "empty end tag </>");
            pos_ += 3;
        } else if (isAsciiAlpha(input_[pos_ + 2])) {
            scanEndTag(pos_ + 2);
        } else {
            recordError(ParseErrorCode::InvalidTagName, pos_, "bogus comment from </");
            scanBogusComment(pos_ + 2);
        }
    } else if (next == '!') {
        if (pos_ + 4 <= input_.size() && input_.substr(pos_ + 2, 2) == "--") {
            scanComment(pos_ + 4);
        } else if (pos_ + 9 <= input_.size() &&
                   equalsIgnoreCaseAscii(input_.substr(pos_ + 2, 7), "doctype")) {
            scanDoctype(pos_ + 9);
        } else {
            recordError(ParseErrorCode::UnexpectedCharacter, pos_, "bogus comment from <!");
            scanBogusComment(pos_ + 2);
        }
    } else if (next == '?') {
        recordError(ParseErrorCode::UnexpectedCharacter, pos_, "processing instruction as comment");
        scanBogusComment(pos_ + 1);
    } else {
        // Literal '<' followed by non-tag character (e.g. "3 < 5").
        ++pos_;
        processText("<", false);
    }
}

void MiniHtmlParser::scanComment(size_t content_start) {
    pos_ = content_start;
    // HTML5 abrupt closing: <!--> and <!--->
    if (pos_ < input_.size() && input_[pos_] == '>') {
        recordError(ParseErrorCode::UnexpectedCharacter, tag_start_offset_, "abrupt comment close");
        ++pos_;
        processComment({});
        return;
    }
    if (pos_ + 1 < input_.size() && input_[pos_] == '-' && input_[pos_ + 1] == '>') {
        recordError(ParseErrorCode::UnexpectedCharacter, tag_start_offset_, "abrupt comment close");
        pos_ += 2;
        processComment({});
        return;
    }

    size_t content_end = input_.size();
    bool closed = false;
    while (pos_ < input_.size()) {
        if (input_[pos_] == '-' && pos_ + 2 < input_.size() &&
            input_[pos_ + 1] == '-' && input_[pos_ + 2] == '>') {
            content_end = pos_;
            pos_ += 3;
            closed = true;
            break;
        }
        if (input_[pos_] == '-' && pos_ + 3 < input_.size() &&
            input_[pos_ + 1] == '-' && input_[pos_ + 2] == '!' && input_[pos_ + 3] == '>') {
            recordError(ParseErrorCode::UnexpectedCharacter, pos_, "comment closed with --!>");
            content_end = pos_;
            pos_ += 4;
            closed = true;
            break;
        }
        ++pos_;
    }
    if (!closed) {
        recordError(ParseErrorCode::UnclosedComment, tag_start_offset_, "unclosed comment");
    }

    if (!options_.emit_comments) return;
    bool needs_norm = false;
    for (size_t i = content_start; i < content_end; ++i) {
        if (input_[i] == '\r' || input_[i] == '\0') {
            needs_norm = true;
            break;
        }
    }
    if (!needs_norm) {
        processComment(input_.substr(content_start, content_end - content_start));
    } else {
        comment_buf_.clear();
        comment_buf_.reserve(content_end - content_start);
        for (size_t i = content_start; i < content_end; ++i) {
            if (input_[i] == '\r') {
                if (i + 1 < content_end && input_[i + 1] == '\n') ++i;
                comment_buf_.push_back('\n');
            } else if (input_[i] == '\0') {
                recordError(ParseErrorCode::NullByte, i, "null byte in comment");
                appendReplacementChar(comment_buf_);
            } else {
                comment_buf_.push_back(input_[i]);
            }
        }
        processComment(comment_buf_);
    }
}

void MiniHtmlParser::scanBogusComment(size_t content_start) {
    pos_ = content_start;
    const size_t gt = input_.find('>', pos_);
    const size_t content_end = (gt == std::string_view::npos) ? input_.size() : gt;
    pos_ = (gt == std::string_view::npos) ? input_.size() : gt + 1;
    if (options_.emit_comments) {
        processComment(input_.substr(content_start, content_end - content_start));
    }
}

void MiniHtmlParser::scanDoctype(size_t start_after_doctype) {
    pos_ = start_after_doctype;
    while (pos_ < input_.size() && isAsciiSpace(input_[pos_])) ++pos_;

    doctype_name_buf_.clear();
    doctype_pub_buf_.clear();
    doctype_sys_buf_.clear();

    if (pos_ < input_.size() && input_[pos_] != '>') {
        const size_t name_start = pos_;
        while (pos_ < input_.size() && !isAsciiSpace(input_[pos_]) && input_[pos_] != '>') {
            ++pos_;
        }
        const std::string_view raw_name = input_.substr(name_start, pos_ - name_start);
        doctype_name_buf_.reserve(raw_name.size());
        for (char c : raw_name) doctype_name_buf_.push_back(toAsciiLower(c));

        auto readQuoted = [&](std::string& dst) {
            while (pos_ < input_.size() && isAsciiSpace(input_[pos_])) ++pos_;
            if (pos_ >= input_.size() || input_[pos_] == '>') return;
            const char q = input_[pos_];
            if (q != '"' && q != '\'') return;
            ++pos_;
            const size_t s = pos_;
            while (pos_ < input_.size() && input_[pos_] != q && input_[pos_] != '>') ++pos_;
            dst.assign(input_.substr(s, pos_ - s));
            if (pos_ < input_.size() && input_[pos_] == q) ++pos_;
        };

        while (pos_ < input_.size() && isAsciiSpace(input_[pos_])) ++pos_;
        if (pos_ + 6 <= input_.size() && equalsIgnoreCaseAscii(input_.substr(pos_, 6), "public")) {
            pos_ += 6;
            readQuoted(doctype_pub_buf_);
            readQuoted(doctype_sys_buf_);
        } else if (pos_ + 6 <= input_.size() && equalsIgnoreCaseAscii(input_.substr(pos_, 6), "system")) {
            pos_ += 6;
            readQuoted(doctype_sys_buf_);
        }
    }

    const size_t gt = input_.find('>', pos_);
    if (gt == std::string_view::npos) {
        recordError(ParseErrorCode::UnexpectedEof, tag_start_offset_, "unclosed doctype");
        pos_ = input_.size();
    } else {
        pos_ = gt + 1;
    }
    processDoctype(doctype_name_buf_, doctype_pub_buf_, doctype_sys_buf_);
}

void MiniHtmlParser::scanStartTag(size_t tag_name_start) {
    pos_ = tag_name_start;
    while (pos_ < input_.size() && !isAsciiSpace(input_[pos_]) &&
           input_[pos_] != '/' && input_[pos_] != '>') {
        ++pos_;
    }
    const std::string_view raw_tag = input_.substr(tag_name_start, pos_ - tag_name_start);
    const std::string_view tag = copyLowered(raw_tag, tag_buf_);

    attr_spans_.clear();
    attr_arena_.clear();
    bool self_closing = false;
    bool saw_ws_after_prev = true;

    while (pos_ < input_.size()) {
        const size_t ws_start = pos_;
        while (pos_ < input_.size() && isAsciiSpace(input_[pos_])) ++pos_;
        const bool had_ws = saw_ws_after_prev || (pos_ > ws_start);
        if (!attr_spans_.empty() && !had_ws &&
            pos_ < input_.size() && input_[pos_] != '/' && input_[pos_] != '>') {
            recordError(ParseErrorCode::UnexpectedCharacter, pos_, "missing whitespace between attributes");
        }
        saw_ws_after_prev = false;
        if (pos_ >= input_.size()) {
            recordError(ParseErrorCode::UnexpectedEof, tag_start_offset_, "unclosed start tag");
            return;
        }
        if (input_[pos_] == '>') {
            ++pos_;
            break;
        }
        if (input_[pos_] == '/') {
            ++pos_;
            if (pos_ < input_.size() && input_[pos_] == '>') {
                self_closing = true;
                ++pos_;
                break;
            }
            recordError(ParseErrorCode::UnexpectedCharacter, pos_, "unexpected '/' in start tag");
            continue;
        }

        // Attribute name (leading '=' is consumed as part of name per HTML5 §13.2.5.32).
        const size_t name_start = pos_;
        if (input_[pos_] == '=') {
            recordError(ParseErrorCode::InvalidAttributeName, pos_, "attribute name starts with '='");
            ++pos_;
        }
        while (pos_ < input_.size() && !isAsciiSpace(input_[pos_]) &&
               input_[pos_] != '=' && input_[pos_] != '/' && input_[pos_] != '>') {
            ++pos_;
        }
        const std::string_view raw_name = input_.substr(name_start, pos_ - name_start);
        const size_t after_name_ws = pos_;
        while (pos_ < input_.size() && isAsciiSpace(input_[pos_])) ++pos_;
        const bool had_ws_after_name = (pos_ > after_name_ws);

        size_t val_start = 0;
        size_t val_end = 0;
        if (pos_ < input_.size() && input_[pos_] == '=') {
            ++pos_;
            while (pos_ < input_.size() && isAsciiSpace(input_[pos_])) ++pos_;
            if (pos_ >= input_.size()) {
                recordError(ParseErrorCode::UnexpectedEof, tag_start_offset_, "eof in attribute value");
                return;
            }
            const char c = input_[pos_];
            if (c == '"' || c == '\'') {
                const char q = c;
                ++pos_;
                val_start = pos_;
                while (pos_ < input_.size() && input_[pos_] != q) ++pos_;
                val_end = pos_;
                if (pos_ >= input_.size()) {
                    recordError(ParseErrorCode::UnexpectedEof, tag_start_offset_, "unclosed quoted attribute");
                    return;
                }
                ++pos_;
            } else if (c != '>') {
                val_start = pos_;
                while (pos_ < input_.size() && !isAsciiSpace(input_[pos_]) && input_[pos_] != '>') {
                    ++pos_;
                }
                val_end = pos_;
            }
        } else {
            saw_ws_after_prev = had_ws_after_name;
        }
        attr_spans_.push_back(makeAttrSpan(raw_name, val_start, val_end));
    }

    materializeAttrs();
    processStartTag(tag, attrs_, self_closing);
}

void MiniHtmlParser::scanEndTag(size_t tag_name_start) {
    pos_ = tag_name_start;
    while (pos_ < input_.size() && !isAsciiSpace(input_[pos_]) &&
           input_[pos_] != '/' && input_[pos_] != '>') {
        ++pos_;
    }
    const std::string_view raw_tag = input_.substr(tag_name_start, pos_ - tag_name_start);
    const std::string_view tag = copyLowered(raw_tag, tag_buf_);

    // Skip trailing whitespace / stray attributes up to '>'.
    while (pos_ < input_.size() && input_[pos_] != '>') {
        if (input_[pos_] == '"' || input_[pos_] == '\'') {
            const char q = input_[pos_++];
            while (pos_ < input_.size() && input_[pos_] != q) ++pos_;
            if (pos_ < input_.size()) ++pos_;
        } else {
            ++pos_;
        }
    }
    if (pos_ >= input_.size()) {
        recordError(ParseErrorCode::UnexpectedEof, tag_start_offset_, "unclosed end tag");
        return;
    }
    ++pos_;
    processEndTag(tag);
}

// ---------------------------------------------------------------------------
// Tree Builder
// ---------------------------------------------------------------------------

NodeId MiniHtmlParser::currentNodeId() const {
    return stack_.empty() ? root_id_ : stack_.back().id;
}

const MiniHtmlParser::OpenElement* MiniHtmlParser::currentElement() const {
    return stack_.empty() ? nullptr : &stack_.back();
}

bool MiniHtmlParser::currentIsContext() const {
    return !stack_.empty() && stack_.back().is_context;
}

bool MiniHtmlParser::inForeignContent() const {
    return !stack_.empty() && stack_.back().in_foreign;
}

NodeId MiniHtmlParser::insertElement(std::string_view tag,
                                     const std::vector<Attribute>& attrs,
                                     bool push_to_stack,
                                     bool enters_foreign) {
    const NodeId id = sink_->createElement(tag);
    if (id == kInvalidNodeId) return kInvalidNodeId;

    for (const Attribute& attr : attrs) {
        sink_->setAttribute(id, attr.name, attr.value);
        ++result_.attribute_count;
    }

    const NodeId parent = currentNodeId();
    if (!stack_.empty()) stack_.back().last_child_is_text = false;
    sink_->appendChild(parent, id);
    ++result_.element_count;

    if (push_to_stack) {
        if (stack_.size() >= options_.max_depth) {
            recordError(ParseErrorCode::MaxDepthExceeded, tag_start_offset_, tag);
        } else {
            OpenElement frame;
            frame.id = id;
            frame.tag.assign(tag);
            frame.is_context = false;
            frame.in_foreign = enters_foreign || inForeignContent();
            frame.last_child_is_text = false;
            stack_.push_back(std::move(frame));
        }
    }
    return id;
}

NodeId MiniHtmlParser::insertImplicitElement(std::string_view tag) {
    return insertElement(tag, {}, true, false);
}

void MiniHtmlParser::mergeAttributes(NodeId target, const std::vector<Attribute>& attrs) {
    if (target == kInvalidNodeId) return;
    for (const Attribute& attr : attrs) {
        if (!sink_->hasAttribute(target, attr.name)) {
            sink_->setAttribute(target, attr.name, attr.value);
            ++result_.attribute_count;
        }
    }
}

void MiniHtmlParser::appendTextToCurrent(std::string_view text) {
    if (text.empty()) return;
    const NodeId parent = currentNodeId();
    if (!stack_.empty()) {
        if (!stack_.back().last_child_is_text) {
            ++result_.text_count;
            stack_.back().last_child_is_text = true;
        }
    } else {
        ++result_.text_count;
    }
    sink_->appendText(parent, text);
}

void MiniHtmlParser::appendCommentToCurrent(std::string_view text) {
    if (!options_.emit_comments) return;
    const NodeId comment_id = sink_->createComment(text);
    if (comment_id == kInvalidNodeId) return;
    if (!stack_.empty()) stack_.back().last_child_is_text = false;
    sink_->appendChild(currentNodeId(), comment_id);
    ++result_.comment_count;
}

void MiniHtmlParser::popOne() {
    if (!stack_.empty() && !stack_.back().is_context) {
        stack_.pop_back();
    }
}

void MiniHtmlParser::popToTag(std::string_view tag) {
    while (!stack_.empty() && !stack_.back().is_context) {
        const bool match = (stack_.back().tag == tag);
        stack_.pop_back();
        if (match) return;
    }
}

void MiniHtmlParser::popToTableContext() {
    while (!stack_.empty() && !stack_.back().is_context &&
           stack_.back().tag != "table" && stack_.back().tag != "template" &&
           stack_.back().tag != "html") {
        stack_.pop_back();
    }
}

void MiniHtmlParser::popToTableBodyContext() {
    while (!stack_.empty() && !stack_.back().is_context &&
           !isTableSectionTag(stack_.back().tag) &&
           stack_.back().tag != "template" && stack_.back().tag != "html") {
        stack_.pop_back();
    }
}

void MiniHtmlParser::popToRowContext() {
    while (!stack_.empty() && !stack_.back().is_context &&
           stack_.back().tag != "tr" &&
           stack_.back().tag != "template" && stack_.back().tag != "html") {
        stack_.pop_back();
    }
}

bool MiniHtmlParser::hasElementInScope(std::string_view tag, Scope scope) const {
    for (size_t i = stack_.size(); i > 0; --i) {
        const OpenElement& el = stack_[i - 1];
        if (el.tag == tag) return !el.is_context;
        if (el.is_context) return false;
        switch (scope) {
            case Scope::Default:
                if (isScopeBoundary(el.tag, true)) return false;
                break;
            case Scope::Button:
                if (isScopeBoundary(el.tag, false)) return false;
                break;
            case Scope::ListItem:
                if (isScopeBoundary(el.tag, true) || el.tag == "ol" || el.tag == "ul") return false;
                break;
            case Scope::Table:
                if (el.tag == "html" || el.tag == "table" || el.tag == "template") return false;
                break;
            case Scope::Select:
                if (el.tag != "optgroup" && el.tag != "option") return false;
                break;
        }
    }
    return false;
}

bool MiniHtmlParser::hasAnyHeadingInScope() const {
    for (size_t i = stack_.size(); i > 0; --i) {
        const OpenElement& el = stack_[i - 1];
        if (isHeadingTag(el.tag)) return !el.is_context;
        if (el.is_context || isScopeBoundary(el.tag, true)) return false;
    }
    return false;
}

void MiniHtmlParser::closePElementIfInButtonScope() {
    if (hasElementInScope("p", Scope::Button)) {
        popToTag("p");
    }
}

void MiniHtmlParser::closeListItemIfInScope(std::string_view tag) {
    for (size_t i = stack_.size(); i > 0; --i) {
        const OpenElement& el = stack_[i - 1];
        if (el.is_context) return;
        const bool match = (tag == "li") ? (el.tag == "li") : (el.tag == "dd" || el.tag == "dt");
        if (match) {
            while (stack_.size() >= i && !stack_.back().is_context) {
                stack_.pop_back();
            }
            return;
        }
        if (isSpecialElement(el.tag) && el.tag != "address" && el.tag != "div" && el.tag != "p") {
            return;
        }
    }
}

void MiniHtmlParser::closeCell() {
    if (hasElementInScope("td", Scope::Table)) {
        popToTag("td");
    } else if (hasElementInScope("th", Scope::Table)) {
        popToTag("th");
    }
    resetInsertionMode();
}

void MiniHtmlParser::closeHeadingIfInScope() {
    while (!stack_.empty() && !stack_.back().is_context) {
        const bool is_h = isHeadingTag(stack_.back().tag);
        stack_.pop_back();
        if (is_h) return;
    }
}

void MiniHtmlParser::resetInsertionMode() {
    for (size_t i = stack_.size(); i > 0; --i) {
        const std::string_view tag = stack_[i - 1].tag;
        if (tag == "select") {
            mode_ = InsertionMode::InSelect;
            return;
        }
        if (isTableCellTag(tag)) {
            mode_ = InsertionMode::InCell;
            return;
        }
        if (tag == "tr") {
            mode_ = InsertionMode::InRow;
            return;
        }
        if (isTableSectionTag(tag)) {
            mode_ = InsertionMode::InTableBody;
            return;
        }
        if (tag == "caption") {
            mode_ = InsertionMode::InCaption;
            return;
        }
        if (tag == "colgroup") {
            mode_ = InsertionMode::InColumnGroup;
            return;
        }
        if (tag == "table") {
            mode_ = InsertionMode::InTable;
            return;
        }
        if (tag == "head") {
            mode_ = InsertionMode::InHead;
            return;
        }
        if (tag == "body") {
            mode_ = InsertionMode::InBody;
            return;
        }
        if (tag == "html") {
            mode_ = (head_id_ == kInvalidNodeId) ? InsertionMode::BeforeHead : InsertionMode::AfterHead;
            return;
        }
    }
    mode_ = InsertionMode::InBody;
}

void MiniHtmlParser::enterRawModeIfNeeded(std::string_view tag, bool self_closing) {
    if (self_closing && inForeignContent()) return;
    if (tag == "script") {
        raw_mode_ = RawMode::ScriptData;
        raw_end_tag_.assign(tag);
    } else if (isRawTextTag(tag)) {
        raw_mode_ = RawMode::RawText;
        raw_end_tag_.assign(tag);
    } else if (isRcDataTag(tag)) {
        raw_mode_ = RawMode::RcData;
        raw_end_tag_.assign(tag);
        if (tag == "textarea") skip_next_leading_lf_ = true;
    } else if (tag == "pre" || tag == "listing") {
        skip_next_leading_lf_ = true;
    }
}

void MiniHtmlParser::processDoctype(std::string_view name,
                                    std::string_view public_id,
                                    std::string_view system_id) {
    if (mode_ == InsertionMode::Initial) {
        doctype_seen_ = true;
        if (options_.emit_doctype) {
            sink_->setDoctype(root_id_, name, public_id, system_id);
        }
        mode_ = InsertionMode::BeforeHtml;
    } else {
        recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, "unexpected doctype");
    }
}

void MiniHtmlParser::processComment(std::string_view text) {
    appendCommentToCurrent(text);
}

void MiniHtmlParser::processText(std::string_view text, bool is_all_whitespace) {
    if (mode_ == InsertionMode::Initial || mode_ == InsertionMode::BeforeHtml ||
        mode_ == InsertionMode::BeforeHead || mode_ == InsertionMode::AfterHead ||
        mode_ == InsertionMode::AfterBody ||
        (mode_ == InsertionMode::InHead && !is_all_whitespace)) {
        if (is_all_whitespace) {
            if (options_.preserve_structural_whitespace && mode_ == InsertionMode::AfterHead) {
                appendTextToCurrent(text);
            }
            return;
        }
        if (mode_ == InsertionMode::InHead) {
            popToTag("head");
            mode_ = InsertionMode::AfterHead;
        }
        if (mode_ == InsertionMode::Initial) {
            mode_ = InsertionMode::BeforeHtml;
        }
        if (mode_ == InsertionMode::BeforeHtml) {
            html_id_ = insertImplicitElement("html");
            mode_ = InsertionMode::BeforeHead;
        }
        if (mode_ == InsertionMode::BeforeHead) {
            head_id_ = insertImplicitElement("head");
            popOne();
            mode_ = InsertionMode::AfterHead;
        }
        if (mode_ == InsertionMode::AfterHead) {
            body_id_ = insertImplicitElement("body");
            mode_ = InsertionMode::InBody;
        } else if (mode_ == InsertionMode::AfterBody) {
            mode_ = InsertionMode::InBody;
        }
        appendTextToCurrent(text);
        return;
    }

    if (mode_ == InsertionMode::InTable || mode_ == InsertionMode::InTableBody ||
        mode_ == InsertionMode::InRow || mode_ == InsertionMode::InColumnGroup) {
        if (is_all_whitespace) {
            if (options_.preserve_structural_whitespace) appendTextToCurrent(text);
            return;
        }
        recordError(ParseErrorCode::UnexpectedCharacter, pos_, "non-whitespace text inside table structure");
        appendTextToCurrent(text);
        return;
    }

    appendTextToCurrent(text);
}

void MiniHtmlParser::processStartTag(std::string_view tag,
                                     const std::vector<Attribute>& attrs,
                                     bool self_closing) {
    // Inside foreign content (<svg>/<math>), honor self-closing directly.
    if (inForeignContent() && tag != "script") {
        insertElement(tag, attrs, !self_closing, false);
        return;
    }

    switch (mode_) {
        case InsertionMode::Initial: handleStartInInitial(tag, attrs, self_closing); break;
        case InsertionMode::BeforeHtml: handleStartInBeforeHtml(tag, attrs, self_closing); break;
        case InsertionMode::BeforeHead: handleStartInBeforeHead(tag, attrs, self_closing); break;
        case InsertionMode::InHead: handleStartInHead(tag, attrs, self_closing); break;
        case InsertionMode::AfterHead: handleStartInAfterHead(tag, attrs, self_closing); break;
        case InsertionMode::InBody: handleStartInBody(tag, attrs, self_closing); break;
        case InsertionMode::InTable: handleStartInTable(tag, attrs, self_closing); break;
        case InsertionMode::InTableBody: handleStartInTableBody(tag, attrs, self_closing); break;
        case InsertionMode::InRow: handleStartInRow(tag, attrs, self_closing); break;
        case InsertionMode::InCell: handleStartInCell(tag, attrs, self_closing); break;
        case InsertionMode::InCaption: handleStartInCaption(tag, attrs, self_closing); break;
        case InsertionMode::InColumnGroup: handleStartInColumnGroup(tag, attrs, self_closing); break;
        case InsertionMode::InSelect: handleStartInSelect(tag, attrs, self_closing); break;
        case InsertionMode::AfterBody:
            mode_ = InsertionMode::InBody;
            handleStartInBody(tag, attrs, self_closing);
            break;
    }
}

void MiniHtmlParser::handleStartInInitial(std::string_view tag,
                                          const std::vector<Attribute>& attrs,
                                          bool self_closing) {
    mode_ = InsertionMode::BeforeHtml;
    handleStartInBeforeHtml(tag, attrs, self_closing);
}

void MiniHtmlParser::handleStartInBeforeHtml(std::string_view tag,
                                             const std::vector<Attribute>& attrs,
                                             bool self_closing) {
    if (tag == "html") {
        html_id_ = insertElement("html", attrs, true);
        mode_ = InsertionMode::BeforeHead;
        return;
    }
    html_id_ = insertImplicitElement("html");
    mode_ = InsertionMode::BeforeHead;
    handleStartInBeforeHead(tag, attrs, self_closing);
}

void MiniHtmlParser::handleStartInBeforeHead(std::string_view tag,
                                             const std::vector<Attribute>& attrs,
                                             bool self_closing) {
    if (tag == "html") {
        mergeAttributes(html_id_, attrs);
        return;
    }
    if (tag == "head") {
        head_id_ = insertElement("head", attrs, true);
        mode_ = InsertionMode::InHead;
        return;
    }
    head_id_ = insertImplicitElement("head");
    mode_ = InsertionMode::InHead;
    handleStartInHead(tag, attrs, self_closing);
}

void MiniHtmlParser::handleStartInHead(std::string_view tag,
                                       const std::vector<Attribute>& attrs,
                                       bool self_closing) {
    if (tag == "html") {
        mergeAttributes(html_id_, attrs);
        return;
    }
    if (tag == "head") {
        recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, "duplicate <head>");
        return;
    }
    if (tag == "base" || tag == "basefont" || tag == "bgsound" || tag == "link" || tag == "meta") {
        insertElement(tag, attrs, false);
        return;
    }
    if (tag == "title" || tag == "style" || tag == "script" || tag == "noframes") {
        insertElement(tag, attrs, true);
        enterRawModeIfNeeded(tag, false);
        return;
    }
    if (tag == "noscript" || tag == "template") {
        insertElement(tag, attrs, !isVoidElement(tag));
        return;
    }
    // Any non-head start tag implicitly closes <head>.
    popToTag("head");
    mode_ = InsertionMode::AfterHead;
    handleStartInAfterHead(tag, attrs, self_closing);
}

void MiniHtmlParser::handleStartInAfterHead(std::string_view tag,
                                            const std::vector<Attribute>& attrs,
                                            bool self_closing) {
    if (tag == "html") {
        mergeAttributes(html_id_, attrs);
        return;
    }
    if (tag == "head") {
        recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, "unexpected <head> after head");
        return;
    }
    if (tag == "body") {
        body_id_ = insertElement("body", attrs, true);
        mode_ = InsertionMode::InBody;
        return;
    }
    if (isHeadMetadataTag(tag) && head_id_ != kInvalidNodeId) {
        // Per HTML5 §13.2.6.4.6, temporarily re-enter <head> for late metadata tags.
        OpenElement tmp;
        tmp.id = head_id_;
        tmp.tag = "head";
        stack_.push_back(std::move(tmp));
        mode_ = InsertionMode::InHead;
        handleStartInHead(tag, attrs, self_closing);
        if (currentElement() && currentElement()->id == head_id_) {
            popOne();
            mode_ = InsertionMode::AfterHead;
        }
        return;
    }
    body_id_ = insertImplicitElement("body");
    mode_ = InsertionMode::InBody;
    handleStartInBody(tag, attrs, self_closing);
}

void MiniHtmlParser::handleStartInBody(std::string_view tag,
                                       const std::vector<Attribute>& attrs,
                                       bool self_closing) {
    if (tag == "html") {
        mergeAttributes(html_id_, attrs);
        return;
    }
    if (tag == "body") {
        mergeAttributes(body_id_, attrs);
        return;
    }
    if (tag == "head") {
        recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, "unexpected <head> in body");
        return;
    }
    if (isTableStructureTag(tag)) {
        recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, tag);
        return;
    }
    if (tag == "option" || tag == "optgroup") {
        if (currentElement() && currentElement()->tag == "option" && !currentIsContext()) {
            popOne();
        }
        if (tag == "optgroup" && currentElement() && currentElement()->tag == "optgroup" &&
            !currentIsContext()) {
            popOne();
        }
        insertElement(tag, attrs, true);
        return;
    }
    if (tag == "select") {
        insertElement(tag, attrs, true);
        mode_ = InsertionMode::InSelect;
        return;
    }
    if (tag == "table") {
        closePElementIfInButtonScope();
        insertElement(tag, attrs, true);
        mode_ = InsertionMode::InTable;
        return;
    }
    if (tag == "li") {
        closeListItemIfInScope("li");
        closePElementIfInButtonScope();
        insertElement(tag, attrs, true);
        return;
    }
    if (tag == "dd" || tag == "dt") {
        closeListItemIfInScope("dd");
        closePElementIfInButtonScope();
        insertElement(tag, attrs, true);
        return;
    }
    if (isHeadingTag(tag)) {
        closePElementIfInButtonScope();
        if (currentElement() && isHeadingTag(currentElement()->tag) && !currentIsContext()) {
            recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, "nested heading");
            popOne();
        }
        insertElement(tag, attrs, true);
        return;
    }
    if (isBlockClosingP(tag)) {
        closePElementIfInButtonScope();
    }

    if (tag == "svg" || tag == "math") {
        insertElement(tag, attrs, !self_closing, true);
        return;
    }
    if (isVoidElement(tag)) {
        insertElement(tag, attrs, false);
        return;
    }
    if (self_closing) {
        recordError(ParseErrorCode::UnexpectedCharacter, tag_start_offset_,
                    "non-void HTML element cannot self-close");
    }
    insertElement(tag, attrs, true);
    enterRawModeIfNeeded(tag, self_closing);
}

void MiniHtmlParser::handleStartInTable(std::string_view tag,
                                        const std::vector<Attribute>& attrs,
                                        bool self_closing) {
    if (tag == "caption") {
        popToTableContext();
        insertElement(tag, attrs, true);
        mode_ = InsertionMode::InCaption;
        return;
    }
    if (tag == "colgroup") {
        popToTableContext();
        insertElement(tag, attrs, true);
        mode_ = InsertionMode::InColumnGroup;
        return;
    }
    if (tag == "col") {
        popToTableContext();
        insertImplicitElement("colgroup");
        mode_ = InsertionMode::InColumnGroup;
        handleStartInColumnGroup(tag, attrs, self_closing);
        return;
    }
    if (isTableSectionTag(tag)) {
        popToTableContext();
        insertElement(tag, attrs, true);
        mode_ = InsertionMode::InTableBody;
        return;
    }
    if (tag == "tr" || isTableCellTag(tag)) {
        popToTableContext();
        insertImplicitElement("tbody");
        mode_ = InsertionMode::InTableBody;
        handleStartInTableBody(tag, attrs, self_closing);
        return;
    }
    if (tag == "style" || tag == "script" || tag == "template") {
        insertElement(tag, attrs, true);
        enterRawModeIfNeeded(tag, false);
        return;
    }
    if (tag == "table") {
        recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, "nested <table> without cell");
        if (hasElementInScope("table", Scope::Table)) {
            popToTag("table");
            resetInsertionMode();
            processStartTag(tag, attrs, self_closing);
        }
        return;
    }
    if (tag == "input") {
        insertElement(tag, attrs, false);
        return;
    }
    recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, tag);
    handleStartInBody(tag, attrs, self_closing);
}

void MiniHtmlParser::handleStartInTableBody(std::string_view tag,
                                            const std::vector<Attribute>& attrs,
                                            bool self_closing) {
    if (tag == "tr") {
        popToTableBodyContext();
        insertElement(tag, attrs, true);
        mode_ = InsertionMode::InRow;
        return;
    }
    if (isTableCellTag(tag)) {
        popToTableBodyContext();
        insertImplicitElement("tr");
        mode_ = InsertionMode::InRow;
        handleStartInRow(tag, attrs, self_closing);
        return;
    }
    if (tag == "caption" || tag == "col" || tag == "colgroup" || isTableSectionTag(tag)) {
        if (currentIsContext()) {
            recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, tag);
            return;
        }
        popToTableBodyContext();
        popOne();
        mode_ = InsertionMode::InTable;
        handleStartInTable(tag, attrs, self_closing);
        return;
    }
    handleStartInTable(tag, attrs, self_closing);
}

void MiniHtmlParser::handleStartInRow(std::string_view tag,
                                      const std::vector<Attribute>& attrs,
                                      bool self_closing) {
    if (isTableCellTag(tag)) {
        popToRowContext();
        insertElement(tag, attrs, true);
        mode_ = InsertionMode::InCell;
        return;
    }
    if (tag == "caption" || tag == "col" || tag == "colgroup" ||
        isTableSectionTag(tag) || tag == "tr") {
        if (currentIsContext()) {
            recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, tag);
            return;
        }
        popToRowContext();
        popOne();
        mode_ = InsertionMode::InTableBody;
        handleStartInTableBody(tag, attrs, self_closing);
        return;
    }
    handleStartInTable(tag, attrs, self_closing);
}

void MiniHtmlParser::handleStartInCell(std::string_view tag,
                                       const std::vector<Attribute>& attrs,
                                       bool self_closing) {
    if (isTableStructureTag(tag)) {
        if (currentIsContext()) {
            recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, tag);
            return;
        }
        closeCell();
        processStartTag(tag, attrs, self_closing);
        return;
    }
    handleStartInBody(tag, attrs, self_closing);
}

void MiniHtmlParser::handleStartInCaption(std::string_view tag,
                                          const std::vector<Attribute>& attrs,
                                          bool self_closing) {
    if (isTableStructureTag(tag)) {
        if (currentIsContext()) {
            recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, tag);
            return;
        }
        popToTag("caption");
        resetInsertionMode();
        processStartTag(tag, attrs, self_closing);
        return;
    }
    handleStartInBody(tag, attrs, self_closing);
}

void MiniHtmlParser::handleStartInColumnGroup(std::string_view tag,
                                              const std::vector<Attribute>& attrs,
                                              bool self_closing) {
    if (tag == "col") {
        insertElement(tag, attrs, false);
        return;
    }
    if (tag == "template") {
        insertElement(tag, attrs, true);
        return;
    }
    if (currentIsContext()) {
        recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, tag);
        return;
    }
    popOne();
    resetInsertionMode();
    processStartTag(tag, attrs, self_closing);
}

void MiniHtmlParser::handleStartInSelect(std::string_view tag,
                                         const std::vector<Attribute>& attrs,
                                         bool self_closing) {
    if (tag == "option") {
        if (currentElement() && currentElement()->tag == "option" && !currentIsContext()) {
            popOne();
        }
        insertElement(tag, attrs, true);
        return;
    }
    if (tag == "optgroup") {
        if (currentElement() && currentElement()->tag == "option" && !currentIsContext()) {
            popOne();
        }
        if (currentElement() && currentElement()->tag == "optgroup" && !currentIsContext()) {
            popOne();
        }
        insertElement(tag, attrs, true);
        return;
    }
    if (tag == "select") {
        recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, "nested <select>");
        handleEndInSelect("select");
        return;
    }
    if (tag == "input" || tag == "textarea" || tag == "keygen") {
        recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, tag);
        if (hasElementInScope("select", Scope::Select)) {
            popToTag("select");
            resetInsertionMode();
            processStartTag(tag, attrs, self_closing);
        }
        return;
    }
    if (tag == "script" || tag == "template") {
        insertElement(tag, attrs, true);
        enterRawModeIfNeeded(tag, false);
        return;
    }
    if (tag == "hr") {
        if (currentElement() && currentElement()->tag == "option" && !currentIsContext()) {
            popOne();
        }
        insertElement(tag, attrs, false);
        return;
    }
    recordError(ParseErrorCode::UnexpectedStartTag, tag_start_offset_, tag);
}

void MiniHtmlParser::processEndTag(std::string_view tag) {
    if (inForeignContent() && !currentIsContext()) {
        for (size_t i = stack_.size(); i > 0; --i) {
            if (stack_[i - 1].is_context) break;
            if (stack_[i - 1].tag == tag) {
                while (stack_.size() >= i && !stack_.back().is_context) {
                    stack_.pop_back();
                }
                resetInsertionMode();
                return;
            }
            if (!stack_[i - 1].in_foreign) break;
        }
        recordError(ParseErrorCode::MismatchedEndTag, tag_start_offset_, tag);
        return;
    }

    switch (mode_) {
        case InsertionMode::Initial:
        case InsertionMode::BeforeHtml:
        case InsertionMode::BeforeHead:
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
            break;
        case InsertionMode::InHead:
            if (tag == "head") {
                popToTag("head");
                mode_ = InsertionMode::AfterHead;
            } else if (tag == "body" || tag == "html" || tag == "br") {
                popToTag("head");
                mode_ = InsertionMode::AfterHead;
                processEndTag(tag);
            } else if (tag == "template" || tag == "script" || tag == "style" || tag == "title" ||
                       tag == "noframes") {
                if (hasElementInScope(tag, Scope::Default)) popToTag(tag);
            } else {
                recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
            }
            break;
        case InsertionMode::AfterHead:
            if (tag == "body" || tag == "html" || tag == "br") {
                body_id_ = insertImplicitElement("body");
                mode_ = InsertionMode::InBody;
                handleEndInBody(tag);
            } else {
                recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
            }
            break;
        case InsertionMode::InBody: handleEndInBody(tag); break;
        case InsertionMode::InTable: handleEndInTable(tag); break;
        case InsertionMode::InTableBody: handleEndInTableBody(tag); break;
        case InsertionMode::InRow: handleEndInRow(tag); break;
        case InsertionMode::InCell: handleEndInCell(tag); break;
        case InsertionMode::InCaption: handleEndInCaption(tag); break;
        case InsertionMode::InColumnGroup: handleEndInColumnGroup(tag); break;
        case InsertionMode::InSelect: handleEndInSelect(tag); break;
        case InsertionMode::AfterBody:
            if (tag == "html") return;
            mode_ = InsertionMode::InBody;
            handleEndInBody(tag);
            break;
    }
}

void MiniHtmlParser::handleEndInBody(std::string_view tag) {
    if (tag == "body" || tag == "html") {
        if (!fragment_mode_) {
            mode_ = InsertionMode::AfterBody;
        }
        return;
    }
    if (tag == "br") {
        recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, "</br> treated as <br>");
        insertElement("br", {}, false);
        return;
    }
    if (tag == "p") {
        if (hasElementInScope("p", Scope::Button)) {
            if (currentElement() && currentElement()->tag != "p") {
                recordError(ParseErrorCode::MismatchedEndTag, tag_start_offset_, tag);
            }
            popToTag("p");
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, "stray </p>");
        }
        return;
    }
    if (tag == "li") {
        if (hasElementInScope("li", Scope::ListItem)) {
            if (currentElement() && currentElement()->tag != "li") {
                recordError(ParseErrorCode::MismatchedEndTag, tag_start_offset_, tag);
            }
            popToTag("li");
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, "stray </li>");
        }
        return;
    }
    if (tag == "dd" || tag == "dt") {
        if (hasElementInScope(tag, Scope::Default)) {
            popToTag(tag);
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (isHeadingTag(tag)) {
        if (hasAnyHeadingInScope()) {
            closeHeadingIfInScope();
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (isBlockEndTag(tag) || tag == "form") {
        if (hasElementInScope(tag, Scope::Default)) {
            if (currentElement() && currentElement()->tag != tag) {
                recordError(ParseErrorCode::MismatchedEndTag, tag_start_offset_, tag);
            }
            popToTag(tag);
            resetInsertionMode();
        } else {
            recordError(ParseErrorCode::MismatchedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (tag == "option" || tag == "optgroup") {
        if (currentElement() && currentElement()->tag == tag && !currentIsContext()) {
            popOne();
        } else {
            recordError(ParseErrorCode::MismatchedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (isTableStructureTag(tag) || tag == "table") {
        recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        return;
    }

    // HTML5 "any other end tag" recovery: stop at the first special element.
    for (size_t i = stack_.size(); i > 0; --i) {
        const OpenElement& el = stack_[i - 1];
        if (el.is_context) {
            recordError(ParseErrorCode::MismatchedEndTag, tag_start_offset_, tag);
            return;
        }
        if (el.tag == tag) {
            if (i != stack_.size()) {
                recordError(ParseErrorCode::MismatchedEndTag, tag_start_offset_, tag);
            }
            while (stack_.size() >= i && !stack_.back().is_context) {
                stack_.pop_back();
            }
            resetInsertionMode();
            return;
        }
        if (isSpecialElement(el.tag)) {
            recordError(ParseErrorCode::MismatchedEndTag, tag_start_offset_, tag);
            return;
        }
    }
    recordError(ParseErrorCode::MismatchedEndTag, tag_start_offset_, tag);
}

void MiniHtmlParser::handleEndInTable(std::string_view tag) {
    if (tag == "table") {
        if (hasElementInScope("table", Scope::Table)) {
            popToTag("table");
            resetInsertionMode();
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (tag == "body" || tag == "caption" || tag == "col" || tag == "colgroup" ||
        tag == "html" || isTableSectionTag(tag) || isTableCellTag(tag) || tag == "tr") {
        recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        return;
    }
    handleEndInBody(tag);
}

void MiniHtmlParser::handleEndInTableBody(std::string_view tag) {
    if (isTableSectionTag(tag)) {
        if (hasElementInScope(tag, Scope::Table)) {
            popToTableBodyContext();
            popOne();
            mode_ = InsertionMode::InTable;
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (tag == "table") {
        if (currentIsContext()) {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
            return;
        }
        popToTableBodyContext();
        popOne();
        mode_ = InsertionMode::InTable;
        handleEndInTable(tag);
        return;
    }
    if (tag == "body" || tag == "caption" || tag == "col" || tag == "colgroup" ||
        tag == "html" || isTableCellTag(tag) || tag == "tr") {
        recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        return;
    }
    handleEndInTable(tag);
}

void MiniHtmlParser::handleEndInRow(std::string_view tag) {
    if (tag == "tr") {
        if (hasElementInScope("tr", Scope::Table)) {
            popToRowContext();
            popOne();
            mode_ = InsertionMode::InTableBody;
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (tag == "table" || isTableSectionTag(tag)) {
        if (currentIsContext()) {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
            return;
        }
        popToRowContext();
        popOne();
        mode_ = InsertionMode::InTableBody;
        handleEndInTableBody(tag);
        return;
    }
    if (tag == "body" || tag == "caption" || tag == "col" || tag == "colgroup" ||
        tag == "html" || isTableCellTag(tag)) {
        recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        return;
    }
    handleEndInTable(tag);
}

void MiniHtmlParser::handleEndInCell(std::string_view tag) {
    if (isTableCellTag(tag)) {
        if (hasElementInScope(tag, Scope::Table)) {
            if (currentElement() && currentElement()->tag != tag) {
                recordError(ParseErrorCode::MismatchedEndTag, tag_start_offset_, tag);
            }
            popToTag(tag);
            resetInsertionMode();
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (tag == "table" || isTableSectionTag(tag) || tag == "tr") {
        if (hasElementInScope(tag, Scope::Table)) {
            closeCell();
            processEndTag(tag);
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (tag == "body" || tag == "caption" || tag == "col" || tag == "colgroup" || tag == "html") {
        recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        return;
    }
    handleEndInBody(tag);
}

void MiniHtmlParser::handleEndInCaption(std::string_view tag) {
    if (tag == "caption") {
        if (hasElementInScope("caption", Scope::Table)) {
            popToTag("caption");
            resetInsertionMode();
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (tag == "table") {
        if (currentIsContext()) {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
            return;
        }
        popToTag("caption");
        resetInsertionMode();
        processEndTag(tag);
        return;
    }
    if (tag == "body" || tag == "col" || tag == "colgroup" || tag == "html" ||
        isTableSectionTag(tag) || isTableCellTag(tag) || tag == "tr") {
        recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        return;
    }
    handleEndInBody(tag);
}

void MiniHtmlParser::handleEndInColumnGroup(std::string_view tag) {
    if (tag == "colgroup") {
        if (!currentIsContext() && currentElement() && currentElement()->tag == "colgroup") {
            popOne();
            resetInsertionMode();
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (tag == "col") {
        recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        return;
    }
    if (currentIsContext()) {
        recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        return;
    }
    popOne();
    resetInsertionMode();
    processEndTag(tag);
}

void MiniHtmlParser::handleEndInSelect(std::string_view tag) {
    if (tag == "optgroup") {
        if (stack_.size() >= 2 && stack_.back().tag == "option" &&
            !stack_.back().is_context && stack_[stack_.size() - 2].tag == "optgroup") {
            popOne();
        }
        if (currentElement() && currentElement()->tag == "optgroup" && !currentIsContext()) {
            popOne();
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (tag == "option") {
        if (currentElement() && currentElement()->tag == "option" && !currentIsContext()) {
            popOne();
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (tag == "select") {
        if (hasElementInScope("select", Scope::Select)) {
            popToTag("select");
            resetInsertionMode();
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (tag == "script") {
        if (currentElement() && currentElement()->tag == "script" && !currentIsContext()) {
            popOne();
        } else {
            recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
        }
        return;
    }
    if (tag == "template") {
        if (hasElementInScope("template", Scope::Default)) {
            popToTag("template");
            resetInsertionMode();
        }
        return;
    }
    recordError(ParseErrorCode::UnexpectedEndTag, tag_start_offset_, tag);
}

} // namespace dong::dom
