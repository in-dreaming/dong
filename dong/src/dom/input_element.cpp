#include "input_element.hpp"
#include <algorithm>
#include <cctype>
#include <unordered_map>
#if defined(__cpp_exceptions)
#include <regex>
#endif
#include <cmath>
#include "core/dong_parse_utils.hpp"

namespace dong::dom {

InputElementState::InputElementState() = default;

void InputElementState::setValue(const std::string& value) {
    value_ = value;
    // 确保光标位置有效
    size_t char_count = utf8CharCount();
    if (cursor_position_ > char_count) {
        cursor_position_ = char_count;
    }
    clearSelection();
}

void InputElementState::setCursorPosition(size_t pos) {
    size_t max_pos = utf8CharCount();
    cursor_position_ = std::min(pos, max_pos);
    clearSelection();
}

void InputElementState::moveCursor(int delta) {
    if (delta < 0) {
        size_t abs_delta = static_cast<size_t>(-delta);
        cursor_position_ = (cursor_position_ > abs_delta) ? cursor_position_ - abs_delta : 0;
    } else {
        cursor_position_ = std::min(cursor_position_ + static_cast<size_t>(delta), utf8CharCount());
    }
    clearSelection();
}

void InputElementState::insertText(const std::string& text, DOMNodePtr node) {
    // Check maxlength attribute if node is provided
    if (node && node->hasAttribute("maxlength")) {
        int maxlength = -1;
        if (dong::parse::tryParseInt(node->getAttribute("maxlength"), maxlength) && maxlength >= 0) {
            size_t current_length = utf8CharCount();
            // Calculate how many characters we can insert
            size_t text_chars = 0;
            for (size_t i = 0; i < text.size(); ) {
                unsigned char c = text[i];
                if ((c & 0x80) == 0) i += 1;
                else if ((c & 0xE0) == 0xC0) i += 2;
                else if ((c & 0xF0) == 0xE0) i += 3;
                else i += 4;
                text_chars++;
            }

            // If we have a selection, it will be deleted first
            size_t chars_after_deletion = current_length;
            if (hasSelection()) {
                chars_after_deletion -= (selection_end_ - selection_start_);
            }

            // Check if we would exceed maxlength
            if (chars_after_deletion + text_chars > static_cast<size_t>(maxlength)) {
                // Truncate text to fit maxlength
                size_t available = static_cast<size_t>(maxlength) - chars_after_deletion;
                if (available == 0) {
                    return; // Cannot insert any characters
                }
                // Truncate text to available characters
                size_t byte_count = 0;
                size_t char_count = 0;
                for (size_t i = 0; i < text.size() && char_count < available; ) {
                    unsigned char c = text[i];
                    if ((c & 0x80) == 0) byte_count += 1, i += 1;
                    else if ((c & 0xE0) == 0xC0) byte_count += 2, i += 2;
                    else if ((c & 0xF0) == 0xE0) byte_count += 3, i += 3;
                    else byte_count += 4, i += 4;
                    char_count++;
                }
                std::string truncated_text = text.substr(0, byte_count);
                // Continue with truncated text
                if (hasSelection()) {
                    deleteSelection();
                }
                size_t byte_offset = utf8ByteOffset(cursor_position_);
                value_.insert(byte_offset, truncated_text);
                cursor_position_ += char_count;
                return;
            }
        }
    }

    if (hasSelection()) {
        deleteSelection();
    }

    // 在光标位置插入文本
    size_t byte_offset = utf8ByteOffset(cursor_position_);
    value_.insert(byte_offset, text);

    // 移动光标到插入文本之后
    // 计算插入文本的字符数
    size_t inserted_chars = 0;
    for (size_t i = 0; i < text.size(); ) {
        unsigned char c = text[i];
        if ((c & 0x80) == 0) i += 1;
        else if ((c & 0xE0) == 0xC0) i += 2;
        else if ((c & 0xF0) == 0xE0) i += 3;
        else i += 4;
        inserted_chars++;
    }
    cursor_position_ += inserted_chars;
}

void InputElementState::deleteBackward() {
    if (hasSelection()) {
        deleteSelection();
        return;
    }
    
    if (cursor_position_ == 0) return;
    
    // 删除光标前一个字符
    size_t byte_end = utf8ByteOffset(cursor_position_);
    cursor_position_--;
    size_t byte_start = utf8ByteOffset(cursor_position_);
    
    value_.erase(byte_start, byte_end - byte_start);
}

void InputElementState::deleteForward() {
    if (hasSelection()) {
        deleteSelection();
        return;
    }
    
    size_t char_count = utf8CharCount();
    if (cursor_position_ >= char_count) return;
    
    // 删除光标后一个字符
    size_t byte_start = utf8ByteOffset(cursor_position_);
    size_t byte_end = utf8ByteOffset(cursor_position_ + 1);
    
    value_.erase(byte_start, byte_end - byte_start);
}

void InputElementState::clear() {
    value_.clear();
    cursor_position_ = 0;
    clearSelection();
}

void InputElementState::setSelection(size_t start, size_t end) {
    size_t max_pos = utf8CharCount();
    selection_start_ = std::min(start, max_pos);
    selection_end_ = std::min(end, max_pos);
    if (selection_start_ > selection_end_) {
        std::swap(selection_start_, selection_end_);
    }
    // Keep cursor at the end of the selection for keyboard navigation
    cursor_position_ = selection_end_;
}

void InputElementState::clearSelection() {
    selection_start_ = cursor_position_;
    selection_end_ = cursor_position_;
}

void InputElementState::selectAll() {
    selection_start_ = 0;
    selection_end_ = utf8CharCount();
    cursor_position_ = selection_end_;
}

std::string InputElementState::getSelectedText() const {
    if (!hasSelection()) return "";
    
    size_t byte_start = utf8ByteOffset(selection_start_);
    size_t byte_end = utf8ByteOffset(selection_end_);
    
    return value_.substr(byte_start, byte_end - byte_start);
}

void InputElementState::deleteSelection() {
    if (!hasSelection()) return;
    
    size_t byte_start = utf8ByteOffset(selection_start_);
    size_t byte_end = utf8ByteOffset(selection_end_);
    
    value_.erase(byte_start, byte_end - byte_start);
    cursor_position_ = selection_start_;
    clearSelection();
}

size_t InputElementState::utf8CharCount() const {
    size_t count = 0;
    for (size_t i = 0; i < value_.size(); ) {
        unsigned char c = value_[i];
        if ((c & 0x80) == 0) i += 1;
        else if ((c & 0xE0) == 0xC0) i += 2;
        else if ((c & 0xF0) == 0xE0) i += 3;
        else i += 4;
        count++;
    }
    return count;
}

size_t InputElementState::utf8ByteOffset(size_t char_index) const {
    size_t byte_offset = 0;
    size_t char_count = 0;
    
    while (byte_offset < value_.size() && char_count < char_index) {
        unsigned char c = value_[byte_offset];
        if ((c & 0x80) == 0) byte_offset += 1;
        else if ((c & 0xE0) == 0xC0) byte_offset += 2;
        else if ((c & 0xF0) == 0xE0) byte_offset += 3;
        else byte_offset += 4;
        char_count++;
    }
    
    return byte_offset;
}

size_t InputElementState::utf8CharAt(size_t byte_offset) const {
    size_t char_count = 0;
    size_t current_offset = 0;
    
    while (current_offset < byte_offset && current_offset < value_.size()) {
        unsigned char c = value_[current_offset];
        if ((c & 0x80) == 0) current_offset += 1;
        else if ((c & 0xE0) == 0xC0) current_offset += 2;
        else if ((c & 0xF0) == 0xE0) current_offset += 3;
        else current_offset += 4;
        char_count++;
    }
    
    return char_count;
}

// --- IME composition ---

static size_t utf8CharCountOf(const std::string& s) {
    size_t count = 0;
    for (size_t i = 0; i < s.size(); ) {
        unsigned char c = s[i];
        if ((c & 0x80) == 0) i += 1;
        else if ((c & 0xE0) == 0xC0) i += 2;
        else if ((c & 0xF0) == 0xE0) i += 3;
        else i += 4;
        count++;
    }
    return count;
}

size_t InputElementState::getCompositionLength() const {
    return utf8CharCountOf(composition_text_);
}

void InputElementState::startComposition(const std::string& text) {
    if (hasSelection()) {
        deleteSelection();
    }
    is_composing_ = true;
    composition_start_ = cursor_position_;
    composition_text_ = text;

    // 在光标位置插入组合文本
    size_t byte_offset = utf8ByteOffset(cursor_position_);
    value_.insert(byte_offset, text);
    cursor_position_ += utf8CharCountOf(text);
}

void InputElementState::updateComposition(const std::string& text) {
    if (!is_composing_) {
        startComposition(text);
        return;
    }

    // 删除旧的组合文本
    size_t old_chars = utf8CharCountOf(composition_text_);
    size_t byte_start = utf8ByteOffset(composition_start_);
    size_t byte_end = utf8ByteOffset(composition_start_ + old_chars);
    value_.erase(byte_start, byte_end - byte_start);

    // 插入新的组合文本
    composition_text_ = text;
    value_.insert(byte_start, text);
    cursor_position_ = composition_start_ + utf8CharCountOf(text);
}

void InputElementState::endComposition() {
    if (!is_composing_) return;

    // 删除组合文本（SDL 会紧接着发 TextInput 提交最终文本）
    size_t comp_chars = utf8CharCountOf(composition_text_);
    size_t byte_start = utf8ByteOffset(composition_start_);
    size_t byte_end = utf8ByteOffset(composition_start_ + comp_chars);
    value_.erase(byte_start, byte_end - byte_start);
    cursor_position_ = composition_start_;

    is_composing_ = false;
    composition_text_.clear();
    composition_start_ = 0;
}

void InputElementState::cancelComposition() {
    if (!is_composing_) return;

    // 撤销组合文本
    size_t comp_chars = utf8CharCountOf(composition_text_);
    size_t byte_start = utf8ByteOffset(composition_start_);
    size_t byte_end = utf8ByteOffset(composition_start_ + comp_chars);
    value_.erase(byte_start, byte_end - byte_start);
    cursor_position_ = composition_start_;

    is_composing_ = false;
    composition_text_.clear();
    composition_start_ = 0;
}

// 辅助函数实现（状态存储在 DOMNode 稀有数据中，随节点销毁自动释放）
InputElementState* getInputState(DOMNodePtr node) {
    if (!node || !isInputElement(node)) return nullptr;

    if (auto* existing = node->getInputStatePtr()) {
        return existing;
    }

    auto state = std::make_unique<InputElementState>();
    // 从 DOM 属性初始化
    if (node->hasAttribute("value")) {
        std::string val = node->getAttribute("value");
        state->setValue(val);
        state->setDefaultValue(val);
    }
    if (node->hasAttribute("placeholder")) {
        state->setPlaceholder(node->getAttribute("placeholder"));
    }
    if (node->hasAttribute("type")) {
        state->setType(node->getAttribute("type"));
    }
    if (node->hasAttribute("pattern")) {
        state->setPattern(node->getAttribute("pattern"));
    }
    if (node->hasAttribute("min")) {
        state->setMin(node->getAttribute("min"));
    }
    if (node->hasAttribute("max")) {
        state->setMax(node->getAttribute("max"));
    }
    if (node->hasAttribute("step")) {
        state->setStep(node->getAttribute("step"));
    }
    auto* ptr = state.get();
    node->setInputStatePtr(std::move(state));
    return ptr;
}

bool isInputElement(const DOMNodePtr& node) {
    if (!node) return false;
    if (node->getType() != DOMNode::NodeType::ELEMENT) return false;
    const std::string& tag = node->getTagName();
    return tag == "input" || tag == "textarea";
}

bool isEditableElement(const DOMNodePtr& node) {
    if (!node) return false;
    if (isInputElement(node)) return true;
    if (node->hasAttribute("contenteditable")) {
        std::string value = node->getAttribute("contenteditable");
        return value != "false";
    }
    return false;
}

namespace {

constexpr int kMaxSimpleRegexSteps = 16384;
constexpr int kMaxSimpleRegexDepth = 64;

bool matchShorthand(char esc, char ch) {
    const unsigned char uc = static_cast<unsigned char>(ch);
    switch (esc) {
        case 'd': return std::isdigit(uc) != 0;
        case 'D': return std::isdigit(uc) == 0;
        case 'w': return std::isalnum(uc) != 0 || ch == '_';
        case 'W': return !(std::isalnum(uc) != 0 || ch == '_');
        case 's': return std::isspace(uc) != 0;
        case 'S': return std::isspace(uc) == 0;
        default: return false;
    }
}

char decodeSimpleEscapeChar(char esc) {
    switch (esc) {
        case 'n': return '\n';
        case 't': return '\t';
        case 'r': return '\r';
        default: return esc;
    }
}

bool isShorthandEscape(char esc) {
    return esc == 'd' || esc == 'D' || esc == 'w' || esc == 'W' || esc == 's' || esc == 'S';
}

bool parseClassItem(std::string_view pat, size_t& pi, bool& out_is_shorthand, char& out_ch) {
    if (pi >= pat.size()) return false;
    if (pat[pi] == '\\') {
        if (pi + 1 >= pat.size()) return false;
        const char esc = pat[pi + 1];
        pi += 2;
        if (isShorthandEscape(esc)) {
            out_is_shorthand = true;
            out_ch = esc;
        } else {
            out_is_shorthand = false;
            out_ch = decodeSimpleEscapeChar(esc);
        }
        return true;
    }
    out_is_shorthand = false;
    out_ch = pat[pi++];
    return true;
}

// Advance `pos` from opening '[' to one past the matching ']'. Returns false if unterminated.
bool scanCharClassEnd(std::string_view pat, size_t open_bracket, size_t& out_end) {
    size_t j = open_bracket + 1;
    if (j < pat.size() && pat[j] == '^') ++j;
    if (j < pat.size() && pat[j] == ']') ++j; // Leading ']' is a literal class member
    while (j < pat.size() && pat[j] != ']') {
        if (pat[j] == '\\' && j + 1 < pat.size()) {
            j += 2;
        } else {
            ++j;
        }
    }
    if (j >= pat.size() || pat[j] != ']') {
        return false;
    }
    out_end = j + 1;
    return true;
}

// Advance from opening '(' to one past matching ')'. Returns false if unbalanced/unterminated.
bool scanGroupEnd(std::string_view pat, size_t open_paren, size_t& out_end) {
    int depth = 1;
    size_t j = open_paren + 1;
    while (j < pat.size() && depth > 0) {
        if (pat[j] == '\\') {
            if (j + 1 >= pat.size()) return false;
            j += 2;
            continue;
        }
        if (pat[j] == '[') {
            size_t cls_end = 0;
            if (!scanCharClassEnd(pat, j, cls_end)) return false;
            j = cls_end;
            continue;
        }
        if (pat[j] == '(') {
            ++depth;
        } else if (pat[j] == ')') {
            --depth;
        }
        ++j;
    }
    if (depth != 0) return false;
    out_end = j;
    return true;
}

// Split `expr` on top-level '|' outside [...] and (...). Returns false on unbalanced delimiters.
bool splitTopLevelAlternatives(std::string_view expr, std::vector<std::string_view>& out_alts) {
    out_alts.clear();
    size_t start = 0;
    int paren_depth = 0;
    for (size_t i = 0; i < expr.size(); ++i) {
        const char c = expr[i];
        if (c == '\\') {
            if (i + 1 >= expr.size()) return false;
            ++i;
            continue;
        }
        if (c == '[') {
            size_t cls_end = 0;
            if (!scanCharClassEnd(expr, i, cls_end)) return false;
            i = cls_end - 1;
            continue;
        }
        if (c == '(') {
            ++paren_depth;
        } else if (c == ')') {
            if (paren_depth == 0) return false;
            --paren_depth;
        } else if (c == '|' && paren_depth == 0) {
            out_alts.push_back(expr.substr(start, i - start));
            start = i + 1;
        }
    }
    if (paren_depth != 0) return false;
    out_alts.push_back(expr.substr(start));
    return true;
}

bool matchCharClass(std::string_view pat, size_t atom_start, size_t atom_end, char ch) {
    if (atom_end <= atom_start + 1 || pat[atom_start] != '[' || pat[atom_end - 1] != ']') {
        return false;
    }
    size_t pi = atom_start + 1;
    const size_t limit = atom_end - 1;
    bool negate = false;
    if (pi < limit && pat[pi] == '^') {
        negate = true;
        ++pi;
    }
    bool matched = false;
    bool first = true;
    while (pi < limit) {
        if (!first && pat[pi] == ']') break;
        first = false;
        bool sh1 = false;
        char c1 = 0;
        if (!parseClassItem(pat.substr(0, limit), pi, sh1, c1)) {
            return false;
        }
        if (!sh1 && pi + 1 < limit && pat[pi] == '-') {
            const size_t saved_pi = pi;
            ++pi; // skip '-'
            bool sh2 = false;
            char c2 = 0;
            if (parseClassItem(pat.substr(0, limit), pi, sh2, c2) && !sh2) {
                const unsigned char u1 = static_cast<unsigned char>(c1);
                const unsigned char u2 = static_cast<unsigned char>(c2);
                if (u1 > u2) {
                    return false; // Invalid reversed range
                }
                const unsigned char uch = static_cast<unsigned char>(ch);
                if (uch >= u1 && uch <= u2) {
                    matched = true;
                }
                continue;
            }
            // Fall back to literal c1 if RHS is a shorthand class (e.g. [a-\d]).
            pi = saved_pi;
        }
        if (sh1) {
            if (matchShorthand(c1, ch)) matched = true;
        } else if (ch == c1) {
            matched = true;
        }
    }
    return negate ? !matched : matched;
}

bool matchSingleAtom(std::string_view pat, size_t atom_start, size_t atom_end, char ch) {
    if (atom_start >= atom_end) return false;
    const char c0 = pat[atom_start];
    if (c0 == '.') return ch != '\n' && ch != '\r';
    if (c0 == '[') return matchCharClass(pat, atom_start, atom_end, ch);
    if (c0 == '\\' && atom_start + 1 < atom_end) {
        const char esc = pat[atom_start + 1];
        if (isShorthandEscape(esc)) return matchShorthand(esc, ch);
        return ch == decodeSimpleEscapeChar(esc);
    }
    return ch == c0;
}

// Strict unsigned decimal integer parser: digits only, full token, bounded to 65536.
bool parseStrictQuantifierUint(std::string_view sv, size_t& out) {
    if (sv.empty()) return false;
    size_t val = 0;
    for (char c : sv) {
        if (c < '0' || c > '9') return false;
        val = val * 10u + static_cast<size_t>(c - '0');
        if (val > 65536u) return false;
    }
    out = val;
    return true;
}

struct RegexCont {
    std::string_view pat;
    size_t pi = 0;
    std::string_view repeat_group;
    size_t rep_done = 0;
    size_t rep_min = 0;
    size_t rep_max = 0;
    size_t rep_start_vi = 0;
    bool rep_lazy = false;
    bool is_group_repeat = false;
    const RegexCont* next = nullptr;
};

bool matchSeq(std::string_view pat, size_t pi, std::string_view val, size_t vi,
              const RegexCont* cont, int& steps, int depth);

bool matchAlternatives(std::string_view expr, std::string_view val, size_t vi,
                       const RegexCont* cont, int& steps, int depth) {
    if (depth > kMaxSimpleRegexDepth || ++steps > kMaxSimpleRegexSteps) return false;
    std::vector<std::string_view> alts;
    if (!splitTopLevelAlternatives(expr, alts)) return false;
    for (std::string_view alt : alts) {
        if (steps >= kMaxSimpleRegexSteps) return false;
        if (matchSeq(alt, 0, val, vi, cont, steps, depth + 1)) {
            return true;
        }
    }
    return false;
}

bool matchSeq(std::string_view pat, size_t pi, std::string_view val, size_t vi,
              const RegexCont* cont, int& steps, int depth) {
    if (depth > kMaxSimpleRegexDepth) return false;

    for (;;) {
        if (++steps > kMaxSimpleRegexSteps) return false;

        if (pi == pat.size()) {
            if (!cont) {
                return vi == val.size();
            }
            if (!cont->is_group_repeat) {
                pat = cont->pat;
                pi = cont->pi;
                cont = cont->next;
                continue;
            }
            // Completed one iteration of a quantified group.
            const bool zero_width = (vi == cont->rep_start_vi);
            const bool can_repeat = !zero_width && (cont->rep_done < cont->rep_max);
            const bool can_stop = (cont->rep_done >= cont->rep_min);

            if (cont->rep_lazy) {
                if (can_stop && matchSeq(cont->pat, cont->pi, val, vi, cont->next, steps, depth + 1)) {
                    return true;
                }
                if (can_repeat) {
                    RegexCont next_rep = *cont;
                    next_rep.rep_done = cont->rep_done + 1;
                    next_rep.rep_start_vi = vi;
                    return matchAlternatives(cont->repeat_group, val, vi, &next_rep, steps, depth + 1);
                }
                return false;
            } else {
                if (can_repeat) {
                    RegexCont next_rep = *cont;
                    next_rep.rep_done = cont->rep_done + 1;
                    next_rep.rep_start_vi = vi;
                    if (matchAlternatives(cont->repeat_group, val, vi, &next_rep, steps, depth + 1)) {
                        return true;
                    }
                }
                if (can_stop) {
                    pat = cont->pat;
                    pi = cont->pi;
                    cont = cont->next;
                    continue;
                }
                return false;
            }
        }

        // Strict start/end anchors: reject unescaped non-boundary ^ or $.
        if (pat[pi] == '^') {
            if (vi != 0) return false;
            ++pi;
            continue;
        }
        if (pat[pi] == '$') {
            if (vi != val.size()) return false;
            ++pi;
            continue;
        }
        if (pat[pi] == ')') {
            return false; // Unmatched ')'
        }

        // Parse next atom: group `(...)`/`(?:...)`, escape `\x`, char class `[...]`, or single char.
        size_t atom_start = pi;
        size_t atom_end = pi + 1;
        bool is_group = false;
        std::string_view group_body;

        if (pat[pi] == '\\') {
            if (pi + 1 >= pat.size()) return false;
            atom_end = pi + 2;
        } else if (pat[pi] == '[') {
            if (!scanCharClassEnd(pat, pi, atom_end)) return false;
        } else if (pat[pi] == '(') {
            if (!scanGroupEnd(pat, pi, atom_end)) return false;
            is_group = true;
            size_t body_start = pi + 1;
            const size_t body_end = atom_end - 1;
            if (body_start + 2 <= body_end && pat[body_start] == '?' && pat[body_start + 1] == ':') {
                body_start += 2;
            }
            group_body = pat.substr(body_start, body_end - body_start);
        }

        // Parse optional quantifier + optional lazy '?' suffix.
        size_t next_pi = atom_end;
        size_t min_rep = 1;
        size_t max_rep = 1;
        bool has_quantifier = false;
        bool lazy = false;

        if (next_pi < pat.size()) {
            const char q = pat[next_pi];
            if (q == '*') {
                min_rep = 0;
                max_rep = val.size() - vi;
                ++next_pi;
                has_quantifier = true;
            } else if (q == '+') {
                min_rep = 1;
                max_rep = std::max<size_t>(1u, val.size() - vi);
                ++next_pi;
                has_quantifier = true;
            } else if (q == '?') {
                min_rep = 0;
                max_rep = 1;
                ++next_pi;
                has_quantifier = true;
            } else if (q == '{') {
                const size_t close = pat.find('}', next_pi + 1);
                if (close != std::string_view::npos) {
                    const std::string_view inner = pat.substr(next_pi + 1, close - next_pi - 1);
                    const size_t comma = inner.find(',');
                    size_t mn = 0;
                    size_t mx = 0;
                    if (comma == std::string_view::npos) {
                        if (parseStrictQuantifierUint(inner, mn)) {
                            min_rep = max_rep = mn;
                            next_pi = close + 1;
                            has_quantifier = true;
                        }
                    } else if (parseStrictQuantifierUint(inner.substr(0, comma), mn)) {
                        const std::string_view hi = inner.substr(comma + 1);
                        if (hi.empty()) {
                            min_rep = mn;
                            max_rep = std::max(mn, val.size() - vi + 1u);
                            next_pi = close + 1;
                            has_quantifier = true;
                        } else if (parseStrictQuantifierUint(hi, mx) && mx >= mn) {
                            min_rep = mn;
                            max_rep = mx;
                            next_pi = close + 1;
                            has_quantifier = true;
                        }
                    }
                }
            }
        }
        if (has_quantifier && next_pi < pat.size() && pat[next_pi] == '?') {
            lazy = true;
            ++next_pi;
        }

        if (is_group) {
            if (max_rep < min_rep) {
                return false;
            }
            if (min_rep == 1 && max_rep == 1) {
                RegexCont next_cont{};
                next_cont.pat = pat;
                next_cont.pi = next_pi;
                next_cont.is_group_repeat = false;
                next_cont.next = cont;
                return matchAlternatives(group_body, val, vi, &next_cont, steps, depth + 1);
            }
            if (max_rep == 0) {
                pi = next_pi;
                continue;
            }
            RegexCont rep_cont{};
            rep_cont.pat = pat;
            rep_cont.pi = next_pi;
            rep_cont.repeat_group = group_body;
            rep_cont.rep_done = 1;
            rep_cont.rep_min = min_rep;
            rep_cont.rep_max = max_rep;
            rep_cont.rep_start_vi = vi;
            rep_cont.rep_lazy = lazy;
            rep_cont.is_group_repeat = true;
            rep_cont.next = cont;

            if (lazy) {
                if (min_rep == 0 && matchSeq(pat, next_pi, val, vi, cont, steps, depth + 1)) {
                    return true;
                }
                return matchAlternatives(group_body, val, vi, &rep_cont, steps, depth + 1);
            } else {
                if (matchAlternatives(group_body, val, vi, &rep_cont, steps, depth + 1)) {
                    return true;
                }
                if (min_rep == 0) {
                    pi = next_pi;
                    continue;
                }
                return false;
            }
        }

        // Fast iterative path for non-quantified single-character atoms (zero recursion!).
        if (min_rep == 1 && max_rep == 1) {
            if (vi >= val.size() || !matchSingleAtom(pat, atom_start, atom_end, val[vi])) {
                return false;
            }
            ++vi;
            pi = next_pi;
            continue;
        }

        // Quantified single-character atom: count max consecutive matches, then backtrack greedy/lazy.
        const size_t limit_rep = std::min(max_rep, val.size() - vi);
        size_t max_possible = 0;
        while (max_possible < limit_rep &&
               matchSingleAtom(pat, atom_start, atom_end, val[vi + max_possible])) {
            ++max_possible;
        }
        if (max_possible < min_rep) return false;

        if (min_rep == max_possible) {
            vi += min_rep;
            pi = next_pi;
            continue;
        }

        if (lazy) {
            for (size_t cnt = min_rep; cnt <= max_possible; ++cnt) {
                if (steps >= kMaxSimpleRegexSteps) return false;
                if (matchSeq(pat, next_pi, val, vi + cnt, cont, steps, depth + 1)) {
                    return true;
                }
            }
        } else {
            for (size_t cnt = max_possible + 1; cnt-- > min_rep; ) {
                if (steps >= kMaxSimpleRegexSteps) return false;
                if (matchSeq(pat, next_pi, val, vi + cnt, cont, steps, depth + 1)) {
                    return true;
                }
            }
        }
        return false;
    }
}

} // namespace

bool matchSimpleRegexPattern(std::string_view pattern, std::string_view value) {
    if (pattern.empty()) return true;
    int steps = 0;
    return matchAlternatives(pattern, value, 0, nullptr, steps, 0);
}

// Pattern validation implementation
bool InputElementState::matchesPattern(const std::string& value) const {
    if (pattern_.empty()) return true;
    if (value.empty()) return false;

    // CSS pattern attribute implicitly anchors: must match full string
#if defined(__cpp_exceptions)
    // Use ECMAScript regex (same as JS regex used in CSS pattern attribute)
    try {
        std::regex re(pattern_, std::regex::ECMAScript);
        return std::regex_match(value, re);
    } catch (...) {
        // Invalid regex pattern: treat value as invalid
        return false;
    }
#else
    return matchSimpleRegexPattern(pattern_, value);
#endif
}

// Range validation implementation
bool InputElementState::isInRange(const std::string& value) const {
    if (value.empty()) return true;

    // For numeric types
    if (type_ == "number" || type_ == "range") {
        double num_value = 0.0;
        if (!dong::parse::tryParseDouble(value, num_value)) {
            return false;
        }

        // Check min constraint
        double min_val = 0.0;
        bool has_min = false;
        if (!min_.empty()) {
            if (!dong::parse::tryParseDouble(min_, min_val)) {
                return false;
            }
            has_min = true;
            if (num_value < min_val) return false;
        }

        // Check max constraint
        if (!max_.empty()) {
            double max_val = 0.0;
            if (!dong::parse::tryParseDouble(max_, max_val)) {
                return false;
            }
            if (num_value > max_val) return false;
        }

        // Check step constraint
        if (!step_.empty() && step_ != "any") {
            double step_val = 0.0;
            if (!dong::parse::tryParseDouble(step_, step_val)) {
                return false;
            }
            if (step_val > 0 && has_min) {
                double remainder = std::fmod(num_value - min_val, step_val);
                // Allow for floating point precision issues
                if (std::abs(remainder) > 1e-10 && std::abs(remainder - step_val) > 1e-10) {
                    return false;
                }
            }
        }

        return true;
    }

    // For date/time types (simplified implementation)
    if (type_ == "date" || type_ == "time" || type_ == "datetime-local") {
        // Simple string comparison for date/time ranges
        if (!min_.empty() && value < min_) return false;
        if (!max_.empty() && value > max_) return false;
        return true;
    }

    // For other input types, range validation doesn't apply
    return true;
}

} // namespace dong::dom
