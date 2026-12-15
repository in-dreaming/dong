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

#if !defined(__cpp_exceptions)
namespace {

bool matchCharClass(std::string_view pat, size_t& pi, char ch) {
    bool negate = false;
    if (pi < pat.size() && pat[pi] == '^') {
        negate = true;
        ++pi;
    }
    bool matched = false;
    bool first = true;
    while (pi < pat.size() && (first || pat[pi] != ']')) {
        first = false;
        char c1 = pat[pi++];
        if (c1 == '\\' && pi < pat.size()) {
            char esc = pat[pi++];
            if (esc == 'd') matched = matched || (std::isdigit(static_cast<unsigned char>(ch)) != 0);
            else if (esc == 'w') matched = matched || (std::isalnum(static_cast<unsigned char>(ch)) != 0 || ch == '_');
            else if (esc == 's') matched = matched || (std::isspace(static_cast<unsigned char>(ch)) != 0);
            else matched = matched || (ch == esc);
            continue;
        }
        if (pi + 1 < pat.size() && pat[pi] == '-' && pat[pi + 1] != ']') {
            ++pi;
            char c2 = pat[pi++];
            if (static_cast<unsigned char>(ch) >= static_cast<unsigned char>(c1) &&
                static_cast<unsigned char>(ch) <= static_cast<unsigned char>(c2)) {
                matched = true;
            }
        } else if (ch == c1) {
            matched = true;
        }
    }
    if (pi >= pat.size() || pat[pi] != ']') {
        return false; // malformed class
    }
    ++pi;
    return negate ? !matched : matched;
}

bool matchAtom(std::string_view pat, size_t atom_start, size_t atom_end, char ch) {
    if (atom_start >= atom_end) return false;
    const char c0 = pat[atom_start];
    if (c0 == '.') return ch != '\n' && ch != '\r';
    if (c0 == '[' && atom_end > atom_start + 1) {
        size_t idx = atom_start + 1;
        return matchCharClass(pat, idx, ch);
    }
    if (c0 == '\\' && atom_start + 1 < atom_end) {
        char esc = pat[atom_start + 1];
        if (esc == 'd') return std::isdigit(static_cast<unsigned char>(ch)) != 0;
        if (esc == 'D') return std::isdigit(static_cast<unsigned char>(ch)) == 0;
        if (esc == 'w') return std::isalnum(static_cast<unsigned char>(ch)) != 0 || ch == '_';
        if (esc == 'W') return !(std::isalnum(static_cast<unsigned char>(ch)) != 0 || ch == '_');
        if (esc == 's') return std::isspace(static_cast<unsigned char>(ch)) != 0;
        if (esc == 'S') return std::isspace(static_cast<unsigned char>(ch)) == 0;
        return ch == esc;
    }
    return ch == c0;
}

constexpr int kMaxSimpleRegexSteps = 4096;

bool matchSimpleRegex(std::string_view pat, size_t pi, std::string_view val, size_t vi,
                      int& steps, int depth = 0) {
    if (depth > 128 || ++steps > kMaxSimpleRegexSteps) return false;
    if (pi == pat.size()) return vi == val.size();

    // Ignore anchors ^ at start / $ at end (full match is implicitly anchored).
    if (pat[pi] == '^' && vi == 0) return matchSimpleRegex(pat, pi + 1, val, vi, steps, depth + 1);
    if (pat[pi] == '$' && pi + 1 == pat.size()) return vi == val.size();

    // Parse next atom [atom_start, atom_end)
    size_t atom_start = pi;
    size_t atom_end = pi + 1;
    if (pat[pi] == '\\') {
        if (pi + 1 >= pat.size()) return false;
        atom_end = pi + 2;
    } else if (pat[pi] == '[') {
        size_t j = pi + 1;
        if (j < pat.size() && pat[j] == '^') ++j;
        if (j < pat.size() && pat[j] == ']') ++j;
        while (j < pat.size() && pat[j] != ']') {
            if (pat[j] == '\\' && j + 1 < pat.size()) ++j;
            ++j;
        }
        if (j >= pat.size()) return false; // Unterminated '['
        atom_end = j + 1;
    }

    size_t next_pi = atom_end;
    size_t min_rep = 1;
    size_t max_rep = 1;
    if (next_pi < pat.size()) {
        char q = pat[next_pi];
        if (q == '*') { min_rep = 0; max_rep = val.size() - vi; ++next_pi; }
        else if (q == '+') { min_rep = 1; max_rep = val.size() - vi; ++next_pi; }
        else if (q == '?') { min_rep = 0; max_rep = 1; ++next_pi; }
        else if (q == '{') {
            size_t close = pat.find('}', next_pi + 1);
            if (close != std::string_view::npos) {
                std::string_view inner = pat.substr(next_pi + 1, close - next_pi - 1);
                size_t comma = inner.find(',');
                int mn = 0, mx = 0;
                if (comma == std::string_view::npos) {
                    if (dong::parse::tryParseInt(inner, mn) && mn >= 0) {
                        min_rep = max_rep = static_cast<size_t>(mn);
                        next_pi = close + 1;
                    }
                } else {
                    if (dong::parse::tryParseInt(inner.substr(0, comma), mn) && mn >= 0) {
                        min_rep = static_cast<size_t>(mn);
                        std::string_view hi = inner.substr(comma + 1);
                        if (hi.empty()) {
                            max_rep = val.size() - vi;
                            next_pi = close + 1;
                        } else if (dong::parse::tryParseInt(hi, mx) && mx >= mn) {
                            max_rep = static_cast<size_t>(mx);
                            next_pi = close + 1;
                        }
                    }
                }
            }
        }
    }

    size_t max_possible = 0;
    while (max_possible < max_rep && vi + max_possible < val.size() &&
           matchAtom(pat, atom_start, atom_end, val[vi + max_possible])) {
        ++max_possible;
    }
    if (max_possible < min_rep) return false;
    for (size_t cnt = max_possible + 1; cnt-- > min_rep; ) {
        if (steps >= kMaxSimpleRegexSteps) return false;
        if (matchSimpleRegex(pat, next_pi, val, vi + cnt, steps, depth + 1)) {
            return true;
        }
    }
    return false;
}

} // namespace
#endif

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
    // Split top-level '|' alternatives
    int steps = 0;
    size_t start = 0;
    int bracket = 0;
    for (size_t i = 0; i <= pattern_.size(); ++i) {
        if (i < pattern_.size() && pattern_[i] == '\\') { ++i; continue; }
        if (i < pattern_.size() && pattern_[i] == '[') { ++bracket; continue; }
        if (i < pattern_.size() && pattern_[i] == ']' && bracket > 0) { --bracket; continue; }
        if (i == pattern_.size() || (pattern_[i] == '|' && bracket == 0)) {
            if (matchSimpleRegex(std::string_view(pattern_).substr(start, i - start), 0, value, 0, steps)) {
                return true;
            }
            if (steps >= kMaxSimpleRegexSteps) {
                return false;
            }
            start = i + 1;
        }
    }
    return false;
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
