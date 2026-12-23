#include "dong_runtime_v2.hpp"
#include "dong_parse_utils.hpp"
#include "../../include/dong_platform.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace dong::core {

namespace {

inline bool isSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

inline char asciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && isSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isSpace(s.back())) s.remove_suffix(1);
    return s;
}

bool eqCI(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (asciiLower(a[i]) != asciiLower(b[i])) return false;
    }
    return true;
}

bool defaultEventBubbles(DongUiEventKind kind) noexcept {
    switch (kind) {
    case DONG_EVT_FOCUS:
    case DONG_EVT_BLUR:
    case DONG_EVT_MOUSE_ENTER:
    case DONG_EVT_MOUSE_LEAVE:
    case DONG_EVT_POINTER_ENTER:
    case DONG_EVT_POINTER_LEAVE:
        return false;
    default:
        return true;
    }
}

bool isScrollContainerStyle(const dom::ComputedStyleCore& st) noexcept {
    return st.overflow_x == DONG_OVERFLOW_SCROLL || st.overflow_x == DONG_OVERFLOW_AUTO ||
           st.overflow_y == DONG_OVERFLOW_SCROLL || st.overflow_y == DONG_OVERFLOW_AUTO;
}

uint32_t decodeUtf8One(std::string_view s, size_t& pos) noexcept {
    if (pos >= s.size()) return 0;
    const uint8_t b0 = static_cast<uint8_t>(s[pos]);
    if (b0 < 0x80u) { ++pos; return b0; }
    if ((b0 & 0xE0u) == 0xC0u && pos + 1 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        if ((b1 & 0xC0u) == 0x80u) {
            pos += 2;
            return ((static_cast<uint32_t>(b0 & 0x1Fu)) << 6) | (b1 & 0x3Fu);
        }
    } else if ((b0 & 0xF0u) == 0xE0u && pos + 2 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
        if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
            pos += 3;
            return ((static_cast<uint32_t>(b0 & 0x0Fu)) << 12) |
                   ((static_cast<uint32_t>(b1 & 0x3Fu)) << 6) | (b2 & 0x3Fu);
        }
    } else if ((b0 & 0xF8u) == 0xF0u && pos + 3 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
        const uint8_t b3 = static_cast<uint8_t>(s[pos + 3]);
        if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
            pos += 4;
            return ((static_cast<uint32_t>(b0 & 0x07u)) << 18) |
                   ((static_cast<uint32_t>(b1 & 0x3Fu)) << 12) |
                   ((static_cast<uint32_t>(b2 & 0x3Fu)) << 6) | (b3 & 0x3Fu);
        }
    }
    ++pos;
    return 0xFFFDu;
}

void encodeUtf8One(uint32_t cp, std::string& out) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

size_t prevUtf8Byte(std::string_view s, size_t pos) noexcept {
    if (pos == 0) return 0;
    size_t p = std::min(pos, s.size()) - 1u;
    while (p > 0 && (static_cast<uint8_t>(s[p]) & 0xC0u) == 0x80u) --p;
    return p;
}

size_t nextUtf8Byte(std::string_view s, size_t pos) noexcept {
    if (pos >= s.size()) return s.size();
    size_t p = pos + 1u;
    while (p < s.size() && (static_cast<uint8_t>(s[p]) & 0xC0u) == 0x80u) ++p;
    return p;
}

float estimateGlyphAdvance(uint32_t cp,
                           float font_size,
                           float letter_spacing,
                           float word_spacing,
                           float tab_size_px,
                           bool is_password) noexcept {
    if (is_password) {
        return std::max(1.0f, 0.55f * font_size + letter_spacing);
    }
    if (cp == '\t') return std::max(font_size * 0.5f, tab_size_px);
    if (cp == ' ') return std::max(1.0f, 0.32f * font_size + letter_spacing + word_spacing);
    float f = 0.55f;
    if ((cp >= 0x2E80u && cp <= 0x9FFFu) || (cp >= 0xAC00u && cp <= 0xD7AFu) ||
        (cp >= 0xF900u && cp <= 0xFAFFu) || (cp >= 0xFF00u && cp <= 0xFFEFu) || cp >= 0x1F300u) {
        f = 1.0f;
    } else if (cp == 'i' || cp == 'l' || cp == '1' || cp == '.' || cp == ',' || cp == ':' || cp == ';' || cp == '!') {
        f = 0.30f;
    } else if (cp == 'm' || cp == 'w' || cp == 'M' || cp == 'W') {
        f = 0.78f;
    } else if (cp >= 'A' && cp <= 'Z') {
        f = 0.64f;
    }
    return std::max(1.0f, f * font_size + letter_spacing);
}

bool isNonTextInputType(std::string_view raw_type) noexcept {
    const std::string_view t = trim(raw_type);
    return eqCI(t, "checkbox") || eqCI(t, "radio") || eqCI(t, "button") ||
           eqCI(t, "submit") || eqCI(t, "reset") || eqCI(t, "range") ||
           eqCI(t, "color") || eqCI(t, "file") || eqCI(t, "hidden");
}

} // namespace

// ============================================================================
// Focus & Modal Dialog (strictly per-View)
// ============================================================================

DongResult DongViewV2::setModalDialog(DongNodeHandle dialog_node) {
    if (dialog_node.index == 0 && dialog_node.generation == 0) {
        if (arena_.isAlive(modal_dialog_)) {
            arena_.setStateFlag(modal_dialog_, dom::kElemStateOpen, false);
            styles_dirty_ = true;
            layout_dirty_ = true;
            dirty_ = true;
        }
        modal_dialog_ = DONG_NODE_HANDLE_INVALID;
        return DONG_RESULT_OK;
    }
    const DongResult vr = arena_.validateHandle(dialog_node);
    if (vr != DONG_RESULT_OK) return vr;
    if (!arena_.getElement(dialog_node)) return DONG_RESULT_ERR_TYPE_MISMATCH;
    if (arena_.isAlive(modal_dialog_) &&
        (modal_dialog_.index != dialog_node.index || modal_dialog_.generation != dialog_node.generation)) {
        arena_.setStateFlag(modal_dialog_, dom::kElemStateOpen, false);
    }
    modal_dialog_ = dialog_node;
    arena_.setStateFlag(dialog_node, dom::kElemStateOpen, true);
    if (arena_.isAlive(open_select_) && isBlockedByModal(open_select_)) {
        closeSelectPopup();
    }
    if (arena_.isAlive(focused_node_) && isBlockedByModal(focused_node_)) {
        (void)setFocusInternal(dialog_node, true);
    }
    styles_dirty_ = true;
    layout_dirty_ = true;
    dirty_ = true;
    return DONG_RESULT_OK;
}

bool DongViewV2::isBlockedByModal(DongNodeHandle target) const noexcept {
    if (!arena_.isAlive(modal_dialog_)) return false;
    if (!arena_.isAlive(target)) return true;
    DongNodeHandle cur = target;
    while (arena_.isAlive(cur)) {
        if (cur.index == modal_dialog_.index && cur.generation == modal_dialog_.generation) {
            return false;
        }
        cur = arena_.parent(cur);
    }
    return true;
}

DongResult DongViewV2::setFocus(DongNodeHandle node) {
    bool focus_vis = false;
    if (arena_.isAlive(node)) {
        if (const dom::ElementData* e = arena_.getElement(node)) {
            if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea)) {
                focus_vis = true;
            } else if (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Input)) {
                std::string_view tv;
                (void)arena_.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Type), &tv);
                focus_vis = !isNonTextInputType(tv);
            }
        }
    }
    return setFocusInternal(node, focus_vis);
}

DongResult DongViewV2::setFocusInternal(DongNodeHandle node, bool focus_visible) {
    if (node.index != 0 || node.generation != 0) {
        const DongResult vr = arena_.validateHandle(node);
        if (vr != DONG_RESULT_OK) return vr;
        const dom::ElementData* e = arena_.getElement(node);
        if (!e) return DONG_RESULT_ERR_TYPE_MISMATCH;
        if ((e->state_flags & dom::kElemStateDisabled) != 0u) return DONG_RESULT_ERR_READ_ONLY;
        if (isBlockedByModal(node) || isSubtreeInertOrHidden(node)) return DONG_RESULT_ERR_READ_ONLY;
        for (DongNodeHandle anc = arena_.parent(node); arena_.isAlive(anc); anc = arena_.parent(anc)) {
            if (const dom::ElementData* ae = arena_.getElement(anc)) {
                if ((ae->state_flags & dom::kElemStateDisabled) != 0u) {
                    return DONG_RESULT_ERR_READ_ONLY;
                }
            }
        }
    }
    if (focused_node_.index == node.index && focused_node_.generation == node.generation) {
        if (arena_.isAlive(node)) {
            const auto fv_flag = static_cast<dom::ElementStateFlags>(dom::kElemStateFocusVisible);
            if (arena_.hasStateFlag(node, fv_flag) != focus_visible) {
                (void)arena_.setStateFlag(node, fv_flag, focus_visible);
                styles_dirty_ = true;
                dirty_ = true;
            }
        }
        return DONG_RESULT_OK;
    }

    const DongNodeHandle prev = focused_node_;
    const uint64_t my_epoch = ++focus_epoch_;
    if (arena_.isAlive(prev)) {
        arena_.setStateFlag(prev, dom::kElemStateFocus, false);
        arena_.setStateFlag(prev, static_cast<dom::ElementStateFlags>(dom::kElemStateFocusVisible), false);
        ime_comp_text_.clear();
        ime_comp_cursor_chars_ = 0;
        ime_comp_sel_len_chars_ = 0;
        ime_has_composition_ = false;
        DongUiEvent blur{};
        blur.kind = DONG_EVT_BLUR;
        blur.target = prev;
        blur.related_target = node;
        dispatchEvent(blur, nullptr);
    }
    if (focus_epoch_ != my_epoch) {
        return DONG_RESULT_OK;
    }
    if (node.index != 0 || node.generation != 0) {
        if (!arena_.isAlive(node) || isBlockedByModal(node) || isSubtreeInertOrHidden(node)) {
            focused_node_ = DONG_NODE_HANDLE_INVALID;
            styles_dirty_ = true;
            dirty_ = true;
            return DONG_RESULT_OK;
        }
    }
    focused_node_ = node;
    if (!arena_.isAlive(open_select_) ||
        open_select_.index != node.index || open_select_.generation != node.generation) {
        closeSelectPopup();
    }
    caret_pos_ = 0;
    sel_anchor_ = 0;
    input_scroll_x_ = 0.0f;
    if (arena_.isAlive(node)) {
        arena_.setStateFlag(node, dom::kElemStateFocus, true);
        arena_.setStateFlag(node, static_cast<dom::ElementStateFlags>(dom::kElemStateFocusVisible), focus_visible);
        if (const dom::ElementData* fe = arena_.getElement(node)) {
            if (fe->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Input) ||
                fe->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea)) {
                std::string_view vv;
                if (arena_.getAttr(node, static_cast<DongAtomId>(dom::BuiltinAtom::Value), &vv) == DONG_RESULT_OK) {
                    caret_pos_ = vv.size();
                } else if (fe->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea)) {
                    caret_pos_ = collectTextContent(node).size();
                }
                sel_anchor_ = caret_pos_;
            }
        }
        DongUiEvent focus{};
        focus.kind = DONG_EVT_FOCUS;
        focus.target = node;
        focus.related_target = prev;
        dispatchEvent(focus, nullptr);
    }
    styles_dirty_ = true;
    dirty_ = true;
    return DONG_RESULT_OK;
}

// ============================================================================
// <select> Options, <optgroup> Rows & Scrollable Popup
// ============================================================================

void DongViewV2::collectSelectOptions(DongNodeHandle select_node,
                                      std::vector<SelectOptionItem>& out) const {
    out.clear();
    if (!arena_.isAlive(select_node)) return;
    const DongAtomId opt_tag = static_cast<DongAtomId>(dom::BuiltinAtom::Option);
    const DongAtomId grp_tag = static_cast<DongAtomId>(dom::BuiltinAtom::Optgroup);
    const DongAtomId val_attr = static_cast<DongAtomId>(dom::BuiltinAtom::Value);
    const DongAtomId dis_attr = static_cast<DongAtomId>(dom::BuiltinAtom::Disabled);
    const DongAtomId lbl_attr = arena_.atoms().find("label");

    auto visit = [&](auto& self_fn, DongNodeHandle parent, bool grp_disabled, std::string_view grp_lbl) -> void {
        for (DongNodeHandle c = arena_.firstChild(parent); arena_.isAlive(c); c = arena_.nextSibling(c)) {
            const dom::ElementData* ce = arena_.getElement(c);
            if (!ce) continue;
            if (ce->tag == grp_tag) {
                std::string_view dv;
                const bool gdis = grp_disabled || (arena_.getAttr(c, dis_attr, &dv) == DONG_RESULT_OK);
                std::string_view lv;
                if (lbl_attr != DONG_ATOM_INVALID) {
                    (void)arena_.getAttr(c, lbl_attr, &lv);
                }
                self_fn(self_fn, c, gdis, lv);
            } else if (ce->tag == opt_tag) {
                SelectOptionItem item{};
                item.node = c;
                item.label = collectTextContent(c);
                item.group_label.assign(grp_lbl);
                std::string_view vv;
                if (arena_.getAttr(c, val_attr, &vv) == DONG_RESULT_OK) {
                    item.value.assign(vv);
                } else {
                    item.value = item.label;
                }
                std::string_view dv;
                item.disabled = grp_disabled || (arena_.getAttr(c, dis_attr, &dv) == DONG_RESULT_OK);
                out.push_back(std::move(item));
            }
        }
    };
    visit(visit, select_node, false, {});
}

void DongViewV2::collectSelectPopupRows(DongNodeHandle select_node,
                                        std::vector<SelectPopupRow>& out) const {
    out.clear();
    if (!arena_.isAlive(select_node)) return;
    const DongAtomId opt_tag = static_cast<DongAtomId>(dom::BuiltinAtom::Option);
    const DongAtomId grp_tag = static_cast<DongAtomId>(dom::BuiltinAtom::Optgroup);
    const DongAtomId dis_attr = static_cast<DongAtomId>(dom::BuiltinAtom::Disabled);
    const DongAtomId lbl_attr = arena_.atoms().find("label");
    int32_t opt_idx = 0;

    auto visit = [&](auto& self_fn, DongNodeHandle parent, bool grp_disabled, uint8_t indent) -> void {
        for (DongNodeHandle c = arena_.firstChild(parent); arena_.isAlive(c); c = arena_.nextSibling(c)) {
            const dom::ElementData* ce = arena_.getElement(c);
            if (!ce) continue;
            if (ce->tag == grp_tag) {
                std::string_view dv;
                const bool gdis = grp_disabled || (arena_.getAttr(c, dis_attr, &dv) == DONG_RESULT_OK);
                std::string_view lv;
                if (lbl_attr != DONG_ATOM_INVALID &&
                    arena_.getAttr(c, lbl_attr, &lv) == DONG_RESULT_OK && !trim(lv).empty()) {
                    SelectPopupRow hdr{};
                    hdr.node = c;
                    hdr.label.assign(trim(lv));
                    hdr.option_index = -1;
                    hdr.indent_level = indent;
                    hdr.is_group_header = true;
                    hdr.disabled = true;
                    out.push_back(std::move(hdr));
                    self_fn(self_fn, c, gdis, static_cast<uint8_t>(indent + 1u));
                } else {
                    self_fn(self_fn, c, gdis, indent);
                }
            } else if (ce->tag == opt_tag) {
                SelectPopupRow row{};
                row.node = c;
                row.label = collectTextContent(c);
                row.option_index = opt_idx++;
                row.indent_level = indent;
                row.is_group_header = false;
                std::string_view dv;
                row.disabled = grp_disabled || (arena_.getAttr(c, dis_attr, &dv) == DONG_RESULT_OK);
                out.push_back(std::move(row));
            }
        }
    };
    visit(visit, select_node, false, 0u);
}

int32_t DongViewV2::selectSelectedIndex(DongNodeHandle select_node) const {
    std::vector<SelectOptionItem> opts;
    collectSelectOptions(select_node, opts);
    if (opts.empty()) return -1;
    const DongAtomId sel_attr = static_cast<DongAtomId>(dom::BuiltinAtom::Selected);
    for (size_t i = 0; i < opts.size(); ++i) {
        std::string_view sv;
        if (arena_.getAttr(opts[i].node, sel_attr, &sv) == DONG_RESULT_OK) {
            return static_cast<int32_t>(i);
        }
    }
    for (size_t i = 0; i < opts.size(); ++i) {
        if (!opts[i].disabled) return static_cast<int32_t>(i);
    }
    return 0;
}

bool DongViewV2::selectPopupRect(DongNodeHandle select_node, SelectPopupRect& out) const noexcept {
    if (!arena_.isAlive(select_node)) return false;
    const AbsBox* sb = absBoxFor(select_node);
    if (!sb) return false;
    std::vector<SelectPopupRow> rows;
    collectSelectPopupRows(select_node, rows);
    if (rows.empty()) return false;

    const float item_h = 26.0f;
    const size_t vis_count = std::min<size_t>(rows.size(), 10u);
    const float pop_w = std::max(sb->w, 120.0f);
    const float pop_h = static_cast<float>(vis_count) * item_h + 8.0f;
    float root_sx = 0.0f, root_sy = 0.0f;
    if (!sb->is_fixed) {
        if (const AbsBox* rb = absBoxBySlot(root_.index)) {
            root_sx = rb->scroll_x;
            root_sy = rb->scroll_y;
        }
    }
    float px = sb->x - root_sx;
    float py = (sb->y - root_sy) + sb->h + 2.0f;
    if (py + pop_h > static_cast<float>(viewport_h_) && (sb->y - root_sy) >= pop_h + 2.0f) {
        py = (sb->y - root_sy) - pop_h - 2.0f;
    }
    px = std::clamp(px, 2.0f, std::max(2.0f, static_cast<float>(viewport_w_) - pop_w - 2.0f));
    out = SelectPopupRect{px, py, pop_w, pop_h, item_h};
    return true;
}

void DongViewV2::closeSelectPopup() noexcept {
    if (open_select_.generation != 0u) {
        open_select_ = DONG_NODE_HANDLE_INVALID;
        select_highlight_idx_ = -1;
        select_popup_scroll_y_ = 0.0f;
        dirty_ = true;
    }
}

void DongViewV2::ensureSelectHighlightVisible(DongNodeHandle select_node, int32_t option_index) noexcept {
    if (!arena_.isAlive(select_node) || option_index < 0) return;
    std::vector<SelectPopupRow> rows;
    collectSelectPopupRows(select_node, rows);
    if (rows.size() <= 10u) {
        select_popup_scroll_y_ = 0.0f;
        return;
    }
    constexpr float kItemH = 26.0f;
    const float vis_h = 10.0f * kItemH;
    const float max_sy = std::max(0.0f, static_cast<float>(rows.size()) * kItemH - vis_h);
    for (size_t i = 0; i < rows.size(); ++i) {
        if (!rows[i].is_group_header && rows[i].option_index == option_index) {
            const float row_top = static_cast<float>(i) * kItemH;
            const float row_bot = row_top + kItemH;
            if (row_top < select_popup_scroll_y_) {
                select_popup_scroll_y_ = row_top;
            } else if (row_bot > select_popup_scroll_y_ + vis_h) {
                select_popup_scroll_y_ = row_bot - vis_h;
            }
            break;
        }
    }
    select_popup_scroll_y_ = std::clamp(select_popup_scroll_y_, 0.0f, max_sy);
}

bool DongViewV2::commitSelectOption(DongNodeHandle select_node, int32_t index) {
    if (!arena_.isAlive(select_node)) return false;
    std::vector<SelectOptionItem> opts;
    collectSelectOptions(select_node, opts);
    if (index < 0 || static_cast<size_t>(index) >= opts.size()) return false;
    if (opts[static_cast<size_t>(index)].disabled) return false;

    const int32_t prev_idx = selectSelectedIndex(select_node);
    const DongAtomId sel_attr = static_cast<DongAtomId>(dom::BuiltinAtom::Selected);
    for (size_t i = 0; i < opts.size(); ++i) {
        if (static_cast<int32_t>(i) == index) {
            (void)arena_.setAttr(opts[i].node, sel_attr, "");
            (void)arena_.setStateFlag(opts[i].node, dom::kElemStateSelected, true);
        } else {
            (void)arena_.removeAttr(opts[i].node, sel_attr);
            (void)arena_.setStateFlag(opts[i].node, dom::kElemStateSelected, false);
        }
    }
    (void)arena_.setAttr(select_node, static_cast<DongAtomId>(dom::BuiltinAtom::Value),
                         opts[static_cast<size_t>(index)].value);
    dirty_ = true;
    if (prev_idx != index) {
        DongUiEvent ie{};
        ie.kind = DONG_EVT_INPUT;
        ie.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
        ie.target = select_node;
        (void)dispatchEvent(ie, nullptr);

        DongUiEvent ce{};
        ce.kind = DONG_EVT_CHANGE;
        ce.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
        ce.target = select_node;
        (void)dispatchEvent(ce, nullptr);
    }
    return true;
}

// ============================================================================
// Text Control Caret Hit-Test, Horizontal Scroll & Pre-Edit IME Composition
// ============================================================================

bool DongViewV2::focusedTextSelection(DongNodeHandle node,
                                      size_t& out_caret,
                                      size_t& out_anchor) const noexcept {
    if (!arena_.isAlive(focused_node_) ||
        focused_node_.index != node.index || focused_node_.generation != node.generation) {
        return false;
    }
    out_caret = caret_pos_;
    out_anchor = sel_anchor_;
    return true;
}

float DongViewV2::focusedInputScrollX(DongNodeHandle node) const noexcept {
    if (!arena_.isAlive(focused_node_) ||
        focused_node_.index != node.index || focused_node_.generation != node.generation) {
        return 0.0f;
    }
    return input_scroll_x_;
}

bool DongViewV2::focusedTextComposition(DongNodeHandle node,
                                        std::string_view& out_text,
                                        int32_t& out_cursor_chars,
                                        int32_t& out_sel_len_chars) const noexcept {
    if (!ime_has_composition_ || !arena_.isAlive(focused_node_) ||
        focused_node_.index != node.index || focused_node_.generation != node.generation) {
        return false;
    }
    out_text = ime_comp_text_;
    out_cursor_chars = ime_comp_cursor_chars_;
    out_sel_len_chars = ime_comp_sel_len_chars_;
    return true;
}

DongResult DongViewV2::setTextComposition(std::string_view text_utf8,
                                          int32_t cursor_chars,
                                          int32_t sel_len_chars) {
    if (text_utf8.empty()) {
        return clearTextComposition();
    }
    ime_comp_text_.assign(text_utf8.data(), text_utf8.size());
    int32_t total_cps = 0;
    for (size_t p = 0; p < ime_comp_text_.size(); ) {
        (void)decodeUtf8One(ime_comp_text_, p);
        ++total_cps;
    }
    ime_comp_cursor_chars_ = std::clamp<int32_t>(cursor_chars, 0, total_cps);
    ime_comp_sel_len_chars_ = std::clamp<int32_t>(sel_len_chars, 0, total_cps - ime_comp_cursor_chars_);
    ime_has_composition_ = true;
    ensureFocusedInputCaretVisible();
    dirty_ = true;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::clearTextComposition() {
    if (ime_has_composition_ || !ime_comp_text_.empty()) {
        ime_comp_text_.clear();
        ime_comp_cursor_chars_ = 0;
        ime_comp_sel_len_chars_ = 0;
        ime_has_composition_ = false;
        ensureFocusedInputCaretVisible();
        dirty_ = true;
    }
    return DONG_RESULT_OK;
}

void DongViewV2::computeTextControlCaretPos(DongNodeHandle ctrl,
                                            size_t byte_offset,
                                            int32_t extra_comp_chars,
                                            float& out_local_x,
                                            float& out_local_y,
                                            float& out_line_h) const {
    out_local_x = 0.0f;
    out_local_y = 0.0f;
    const dom::ComputedStyleCore* st = styleFor(ctrl);
    const float fs = (st && st->font_size > 0.0f) ? st->font_size : 16.0f;
    float lh = fs * 1.25f;
    if (st && (st->flags & dom::kStyleFlagHasLineHeight) != 0 && !st->line_height.isAuto() &&
        st->line_height.value() > 0.0f) {
        if ((st->flags & dom::kStyleFlagLineHeightNum) != 0 ||
            st->line_height.unit() == dom::LengthUnit::Unitless) {
            lh = st->line_height.value() * fs;
        } else if (st->line_height.isPercent()) {
            lh = (st->line_height.value() * 0.01f) * fs;
        } else {
            lh = st->line_height.value();
        }
    }
    out_line_h = lh;
    const float ls = (st && !st->hasDefaultRare()) ? st->rare().letter_spacing : 0.0f;
    const float ws = (st && !st->hasDefaultRare()) ? st->rare().word_spacing : 0.0f;
    const float tab_px = (st && !st->hasDefaultRare())
                             ? (st->rare().tab_size_is_px ? st->rare().tab_size
                                                          : st->rare().tab_size * (0.55f * fs))
                             : (8.0f * 0.55f * fs);

    const dom::ElementData* e = arena_.getElement(ctrl);
    if (!e) return;
    const bool is_ta = (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea));
    bool is_pw = false;
    if (!is_ta) {
        std::string_view tv;
        if (arena_.getAttr(ctrl, static_cast<DongAtomId>(dom::BuiltinAtom::Type), &tv) == DONG_RESULT_OK) {
            is_pw = eqCI(trim(tv), "password");
        }
    }

    std::string buf;
    std::string_view vv;
    if (arena_.getAttr(ctrl, static_cast<DongAtomId>(dom::BuiltinAtom::Value), &vv) == DONG_RESULT_OK) {
        buf.assign(vv);
    } else if (is_ta) {
        buf = collectTextContent(ctrl);
    }

    const size_t clamped = std::min(byte_offset, buf.size());
    float cx = 0.0f;
    float cy = 0.0f;
    size_t p = 0;
    while (p < clamped) {
        const uint32_t cp = decodeUtf8One(buf, p);
        if (is_ta && cp == '\n') {
            cx = 0.0f;
            cy += lh;
        } else if (cp != '\r') {
            cx += estimateGlyphAdvance(cp, fs, ls, ws, tab_px, is_pw);
        }
    }
    if (extra_comp_chars > 0 && ime_has_composition_ && !ime_comp_text_.empty()) {
        size_t cp_pos = 0;
        int32_t n = 0;
        while (cp_pos < ime_comp_text_.size() && n < extra_comp_chars) {
            const uint32_t cp = decodeUtf8One(ime_comp_text_, cp_pos);
            cx += estimateGlyphAdvance(cp, fs, ls, ws, tab_px, is_pw);
            ++n;
        }
    }
    out_local_x = cx;
    out_local_y = cy;
}

void DongViewV2::ensureFocusedInputCaretVisible() {
    if (!hasFocusedTextInput()) return;
    const dom::ElementData* e = arena_.getElement(focused_node_);
    if (!e || e->tag != static_cast<DongAtomId>(dom::BuiltinAtom::Input)) {
        input_scroll_x_ = 0.0f;
        return;
    }
    const AbsBox* box = absBoxFor(focused_node_);
    if (!box) return;
    const float inner_w = std::max(8.0f, box->w - box->border[3] - box->border[1] - box->padding[3] - box->padding[1]);
    float cx = 0.0f, cy = 0.0f, lh = 16.0f;
    const int32_t comp_c = ime_has_composition_ ? ime_comp_cursor_chars_ : 0;
    computeTextControlCaretPos(focused_node_, caret_pos_, comp_c, cx, cy, lh);
    if (cx - input_scroll_x_ > inner_w - 4.0f) {
        input_scroll_x_ = cx - (inner_w - 4.0f);
    } else if (cx < input_scroll_x_) {
        input_scroll_x_ = std::max(0.0f, cx - 4.0f);
    }
}

size_t DongViewV2::hitTestTextControlByteOffset(DongNodeHandle ctrl, float screen_x, float screen_y) const {
    const dom::ElementData* e = arena_.getElement(ctrl);
    if (!e) return 0;
    const AbsBox* box = absBoxFor(ctrl);
    if (!box) return 0;

    // Convert viewport screen coordinates to control's un-scrolled content origin.
    float doc_x = screen_x;
    float doc_y = screen_y;
    if (!box->is_fixed) {
        if (const AbsBox* rb = absBoxBySlot(root_.index)) {
            const dom::ComputedStyleCore* rst = styleFor(root_);
            if (!rst || !isScrollContainerStyle(*rst)) {
                doc_x += rb->scroll_x;
                doc_y += rb->scroll_y;
            }
        }
        for (DongNodeHandle anc = arena_.parent(ctrl); arena_.isAlive(anc); anc = arena_.parent(anc)) {
            const dom::ComputedStyleCore* ast = styleFor(anc);
            const AbsBox* ab = absBoxFor(anc);
            if (ast && ab && isScrollContainerStyle(*ast)) {
                doc_x += ab->scroll_x;
                doc_y += ab->scroll_y;
            }
        }
    }

    const bool is_ta = (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea));
    const float content_left = box->x + box->border[3] + box->padding[3];
    const float content_top = box->y + box->border[0] + box->padding[0];
    const float scroll_x = (!is_ta && focused_node_.index == ctrl.index) ? input_scroll_x_ : box->scroll_x;
    const float rel_x = (doc_x - content_left) + scroll_x;
    const float rel_y = (doc_y - content_top) + box->scroll_y;

    const dom::ComputedStyleCore* st = styleFor(ctrl);
    const float fs = (st && st->font_size > 0.0f) ? st->font_size : 16.0f;
    float lh = fs * 1.25f;
    if (st && (st->flags & dom::kStyleFlagHasLineHeight) != 0 && !st->line_height.isAuto() &&
        st->line_height.value() > 0.0f) {
        if ((st->flags & dom::kStyleFlagLineHeightNum) != 0 ||
            st->line_height.unit() == dom::LengthUnit::Unitless) {
            lh = st->line_height.value() * fs;
        } else if (st->line_height.isPercent()) {
            lh = (st->line_height.value() * 0.01f) * fs;
        } else {
            lh = st->line_height.value();
        }
    }
    const float ls = (st && !st->hasDefaultRare()) ? st->rare().letter_spacing : 0.0f;
    const float ws = (st && !st->hasDefaultRare()) ? st->rare().word_spacing : 0.0f;
    const float tab_px = (st && !st->hasDefaultRare())
                             ? (st->rare().tab_size_is_px ? st->rare().tab_size
                                                          : st->rare().tab_size * (0.55f * fs))
                             : (8.0f * 0.55f * fs);
    bool is_pw = false;
    if (!is_ta) {
        std::string_view tv;
        if (arena_.getAttr(ctrl, static_cast<DongAtomId>(dom::BuiltinAtom::Type), &tv) == DONG_RESULT_OK) {
            is_pw = eqCI(trim(tv), "password");
        }
    }

    std::string buf;
    std::string_view vv;
    if (arena_.getAttr(ctrl, static_cast<DongAtomId>(dom::BuiltinAtom::Value), &vv) == DONG_RESULT_OK) {
        buf.assign(vv);
    } else if (is_ta) {
        buf = collectTextContent(ctrl);
    }
    if (buf.empty()) return 0;

    // Split into lines (1 line for <input>, \n-separated for <textarea>).
    struct LineSpan { size_t start = 0; size_t end = 0; };
    std::vector<LineSpan> lines;
    if (!is_ta) {
        lines.push_back(LineSpan{0, buf.size()});
    } else {
        size_t ls_idx = 0;
        for (size_t i = 0; i < buf.size(); ++i) {
            if (buf[i] == '\n') {
                lines.push_back(LineSpan{ls_idx, i});
                ls_idx = i + 1u;
            }
        }
        lines.push_back(LineSpan{ls_idx, buf.size()});
    }

    size_t target_line = 0;
    if (is_ta && lh > 0.0f && rel_y > 0.0f) {
        target_line = std::min(lines.size() - 1u, static_cast<size_t>(rel_y / lh));
    }
    const LineSpan& ln = lines[target_line];
    if (rel_x <= 0.0f) return ln.start;

    float cur_x = 0.0f;
    size_t p = ln.start;
    while (p < ln.end) {
        const size_t char_start = p;
        const uint32_t cp = decodeUtf8One(buf, p);
        if (cp == '\r') continue;
        const float adv = estimateGlyphAdvance(cp, fs, ls, ws, tab_px, is_pw);
        if (rel_x < cur_x + adv * 0.5f) {
            return char_start;
        }
        cur_x += adv;
    }
    return ln.end;
}

DongResult DongViewV2::getImeCaretRect(float* out_x, float* out_y, float* out_w, float* out_h) const {
    if (!hasFocusedTextInput()) return DONG_RESULT_ERR_NOT_FOUND;
    if (isStylesDirty() || isLayoutDirty() || absBoxFor(focused_node_) == nullptr) {
        (void)const_cast<DongViewV2*>(this)->computeLayout();
    }
    const AbsBox* box = absBoxFor(focused_node_);
    if (!box) return DONG_RESULT_ERR_NOT_FOUND;

    const dom::ElementData* e = arena_.getElement(focused_node_);
    const bool is_ta = e && (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea));

    float local_x = 0.0f, local_y = 0.0f, line_h = 16.0f;
    const int32_t comp_c = ime_has_composition_ ? ime_comp_cursor_chars_ : 0;
    computeTextControlCaretPos(focused_node_, caret_pos_, comp_c, local_x, local_y, line_h);

    const float inner_h = std::max(line_h, box->h - box->border[0] - box->border[2] - box->padding[0] - box->padding[2]);
    const float vcenter_off = !is_ta ? std::max(0.0f, (inner_h - line_h) * 0.5f) : 0.0f;

    float vx = box->x + box->border[3] + box->padding[3] + local_x - (is_ta ? box->scroll_x : input_scroll_x_);
    float vy = box->y + box->border[0] + box->padding[0] + vcenter_off + local_y - (is_ta ? box->scroll_y : 0.0f);

    if (!box->is_fixed) {
        for (DongNodeHandle anc = arena_.parent(focused_node_); arena_.isAlive(anc); anc = arena_.parent(anc)) {
            const dom::ComputedStyleCore* ast = styleFor(anc);
            const AbsBox* ab = absBoxFor(anc);
            if (ast && ab && isScrollContainerStyle(*ast)) {
                vx -= ab->scroll_x;
                vy -= ab->scroll_y;
            }
        }
        if (const AbsBox* rb = absBoxBySlot(root_.index)) {
            const dom::ComputedStyleCore* rst = styleFor(root_);
            if (!rst || !isScrollContainerStyle(*rst)) {
                vx -= rb->scroll_x;
                vy -= rb->scroll_y;
            }
        }
    }

    if (out_x) *out_x = vx;
    if (out_y) *out_y = vy;
    if (out_w) *out_w = 2.0f;
    if (out_h) *out_h = line_h;
    return DONG_RESULT_OK;
}

// ============================================================================
// Focus Traversal (Tab/Shift+Tab), D-Pad Spatial Nav, Radio & <label> UX
// ============================================================================

bool DongViewV2::getTabStopInfo(DongNodeHandle node, int32_t& out_tabindex, bool& out_focusable) const noexcept {
    out_tabindex = 0;
    out_focusable = false;
    if (!arena_.isAlive(node) || arena_.nodeKind(node) != DONG_NODE_ELEMENT) return false;
    if (isBlockedByModal(node) || isSubtreeInertOrHidden(node)) return false;

    const dom::ElementData* e = arena_.getElement(node);
    if (!e || (e->state_flags & dom::kElemStateDisabled) != 0u) return false;

    for (DongNodeHandle anc = arena_.parent(node); arena_.isAlive(anc); anc = arena_.parent(anc)) {
        if (const dom::ElementData* ae = arena_.getElement(anc)) {
            if ((ae->state_flags & dom::kElemStateDisabled) != 0u) return false;
            if (ae->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Dialog) &&
                (ae->state_flags & dom::kElemStateOpen) == 0u) {
                return false;
            }
            if (ae->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Details) &&
                (ae->state_flags & dom::kElemStateOpen) == 0u) {
                // Inside closed <details>, only its first <summary> child (and descendants) are visible.
                DongNodeHandle first_sum = DONG_NODE_HANDLE_INVALID;
                for (DongNodeHandle dc = arena_.firstChild(anc); arena_.isAlive(dc); dc = arena_.nextSibling(dc)) {
                    if (const dom::ElementData* de = arena_.getElement(dc);
                        de && de->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Summary)) {
                        first_sum = dc;
                        break;
                    }
                }
                bool in_summary = false;
                for (DongNodeHandle walk = node; arena_.isAlive(walk) && walk.index != anc.index;
                     walk = arena_.parent(walk)) {
                    if (walk.index == first_sum.index) { in_summary = true; break; }
                }
                if (!in_summary) return false;
            }
        }
        if (const dom::ComputedStyleCore* ast = styleFor(anc)) {
            if (ast->display == DONG_DISPLAY_NONE || ast->visibility != DONG_VISIBILITY_VISIBLE) {
                return false;
            }
        }
    }
    if (const dom::ComputedStyleCore* st = styleFor(node)) {
        if (st->display == DONG_DISPLAY_NONE || st->visibility != DONG_VISIBILITY_VISIBLE) {
            return false;
        }
    }

    if (const DongAtomId ti_atom = arena_.atoms().find("tabindex"); ti_atom != DONG_ATOM_INVALID) {
        std::string_view ti_v;
        if (arena_.getAttr(node, ti_atom, &ti_v) == DONG_RESULT_OK) {
            int parsed = 0;
            size_t pos = 0;
            const std::string_view t = trim(ti_v);
            if (parse::tryParseInt(t, parsed, &pos, 10) && trim(t.substr(pos)).empty()) {
                out_focusable = true;
                out_tabindex = static_cast<int32_t>(parsed);
                return true;
            }
        }
    }

    using B = dom::BuiltinAtom;
    if (e->tag == static_cast<DongAtomId>(B::Button) ||
        e->tag == static_cast<DongAtomId>(B::Select) ||
        e->tag == static_cast<DongAtomId>(B::Textarea)) {
        out_focusable = true;
        out_tabindex = 0;
        return true;
    }
    if (e->tag == static_cast<DongAtomId>(B::Input)) {
        std::string_view tv;
        if (arena_.getAttr(node, static_cast<DongAtomId>(B::Type), &tv) == DONG_RESULT_OK &&
            eqCI(trim(tv), "hidden")) {
            return false;
        }
        out_focusable = true;
        out_tabindex = 0;
        return true;
    }
    if (e->tag == static_cast<DongAtomId>(B::A)) {
        std::string_view hv;
        if (arena_.getAttr(node, static_cast<DongAtomId>(B::Href), &hv) == DONG_RESULT_OK) {
            out_focusable = true;
            out_tabindex = 0;
            return true;
        }
    }
    if (e->tag == static_cast<DongAtomId>(B::Summary)) {
        const DongNodeHandle par = arena_.parent(node);
        if (const dom::ElementData* pe = arena_.getElement(par);
            pe && pe->tag == static_cast<DongAtomId>(B::Details)) {
            out_focusable = true;
            out_tabindex = 0;
            return true;
        }
    }
    if (const DongAtomId ce_atom = arena_.atoms().find("contenteditable"); ce_atom != DONG_ATOM_INVALID) {
        std::string_view cv;
        if (arena_.getAttr(node, ce_atom, &cv) == DONG_RESULT_OK && !eqCI(trim(cv), "false")) {
            out_focusable = true;
            out_tabindex = 0;
            return true;
        }
    }
    return false;
}

bool DongViewV2::advanceTabFocus(bool reverse) {
    if (styles_dirty_) (void)recomputeStyles();

    struct TabEntry {
        DongNodeHandle node;
        int32_t tabindex;
        uint32_t dom_order;
    };
    std::vector<TabEntry> stops;
    uint32_t order = 0;
    uint32_t focused_dom_order = 0;
    bool saw_focused_in_dom = false;

    const DongNodeHandle scope = arena_.isAlive(modal_dialog_) ? modal_dialog_ : document_;
    if (!arena_.isAlive(scope)) return false;

    auto walk = [&](auto& self_fn, DongNodeHandle cur) -> void {
        const uint32_t my_order = order++;
        if (cur.index == focused_node_.index && cur.generation == focused_node_.generation) {
            focused_dom_order = my_order;
            saw_focused_in_dom = true;
        }
        int32_t ti = 0;
        bool focusable = false;
        if (getTabStopInfo(cur, ti, focusable) && focusable && ti >= 0) {
            stops.push_back(TabEntry{cur, ti, my_order});
        }
        for (DongNodeHandle c = arena_.firstChild(cur); arena_.isAlive(c); c = arena_.nextSibling(c)) {
            self_fn(self_fn, c);
        }
    };
    walk(walk, scope);

    if (stops.empty()) return false;

    std::stable_sort(stops.begin(), stops.end(), [](const TabEntry& a, const TabEntry& b) noexcept {
        if (a.tabindex > 0 && b.tabindex > 0) return a.tabindex < b.tabindex;
        if (a.tabindex > 0 && b.tabindex == 0) return true;
        if (a.tabindex == 0 && b.tabindex > 0) return false;
        return a.dom_order < b.dom_order;
    });

    size_t next_idx = reverse ? (stops.size() - 1u) : 0u;
    bool found_in_stops = false;
    for (size_t i = 0; i < stops.size(); ++i) {
        if (stops[i].node.index == focused_node_.index &&
            stops[i].node.generation == focused_node_.generation) {
            found_in_stops = true;
            next_idx = reverse ? ((i + stops.size() - 1u) % stops.size())
                               : ((i + 1u) % stops.size());
            break;
        }
    }
    if (!found_in_stops && saw_focused_in_dom) {
        // Currently focused node had tabindex="-1"; advance to next/prev sequential DOM stop.
        if (!reverse) {
            for (size_t i = 0; i < stops.size(); ++i) {
                if (stops[i].dom_order > focused_dom_order) { next_idx = i; break; }
            }
        } else {
            for (size_t i = stops.size(); i > 0; --i) {
                if (stops[i - 1u].dom_order < focused_dom_order) { next_idx = i - 1u; break; }
            }
        }
    }

    return setFocusInternal(stops[next_idx].node, true) == DONG_RESULT_OK;
}

bool DongViewV2::navigateSpatialFocus(uint32_t arrow_key_code) {
    if (styles_dirty_ || layout_dirty_) {
        (void)computeLayout();
    }

    int dir = -1; // 0=up, 1=down, 2=left, 3=right (matches StyleRareData::nav_target[0..3])
    switch (arrow_key_code) {
    case DONG_KEY_UP:    dir = 0; break;
    case DONG_KEY_DOWN:  dir = 1; break;
    case DONG_KEY_LEFT:  dir = 2; break;
    case DONG_KEY_RIGHT: dir = 3; break;
    default: return false;
    }

    // 1. Explicit CSS nav-up / nav-right / nav-down / nav-left target (#id).
    if (arena_.isAlive(focused_node_)) {
        if (const dom::ComputedStyleCore* fst = styleFor(focused_node_);
            fst && !fst->hasDefaultRare()) {
            const DongAtomId nav_atom = fst->rare().nav_target[dir];
            if (nav_atom != DONG_ATOM_INVALID) {
                std::string_view target_sv = trim(arena_.atoms().resolve(nav_atom));
                if (eqCI(target_sv, "current")) {
                    return true;
                }
                if (!target_sv.empty() && !eqCI(target_sv, "auto")) {
                    if (target_sv.front() == '#') target_sv.remove_prefix(1);
                    // Strip any trailing target frame token after whitespace.
                    if (const size_t sp = target_sv.find_first_of(" \t"); sp != std::string_view::npos) {
                        target_sv = target_sv.substr(0, sp);
                    }
                    const DongNodeHandle explicit_target = arena_.queryId(target_sv);
                    int32_t ti = 0;
                    bool foc = false;
                    if (arena_.isAlive(explicit_target) && getTabStopInfo(explicit_target, ti, foc) && foc) {
                        return setFocusInternal(explicit_target, true) == DONG_RESULT_OK;
                    }
                }
            }
        }
    }

    // 2. Geometric nearest-neighbor spatial navigation across focusable boxes.
    const DongNodeHandle scope = arena_.isAlive(modal_dialog_) ? modal_dialog_ : document_;
    if (!arena_.isAlive(scope)) return false;

    std::vector<DongNodeHandle> cands;
    auto collect = [&](auto& self_fn, DongNodeHandle cur) -> void {
        int32_t ti = 0;
        bool foc = false;
        if (getTabStopInfo(cur, ti, foc) && foc && ti >= 0) {
            if (const AbsBox* b = absBoxFor(cur); b && b->w > 0.5f && b->h > 0.5f) {
                cands.push_back(cur);
            }
        }
        for (DongNodeHandle c = arena_.firstChild(cur); arena_.isAlive(c); c = arena_.nextSibling(c)) {
            self_fn(self_fn, c);
        }
    };
    collect(collect, scope);
    if (cands.empty()) return false;

    const AbsBox* src = arena_.isAlive(focused_node_) ? absBoxFor(focused_node_) : nullptr;
    if (!src) {
        return setFocusInternal(cands.front(), true) == DONG_RESULT_OK;
    }

    const float scx = src->x + src->w * 0.5f;
    const float scy = src->y + src->h * 0.5f;
    float best_score = 1e30f;
    DongNodeHandle best = DONG_NODE_HANDLE_INVALID;

    for (const DongNodeHandle cand : cands) {
        if (cand.index == focused_node_.index && cand.generation == focused_node_.generation) continue;
        const AbsBox* cb = absBoxFor(cand);
        if (!cb) continue;
        const float ccx = cb->x + cb->w * 0.5f;
        const float ccy = cb->y + cb->h * 0.5f;

        float primary = 0.0f;
        float ortho_gap = 0.0f;
        float ortho_center = 0.0f;
        if (dir == 0) { // Up
            if (ccy >= scy - 0.5f) continue;
            primary = std::max(0.0f, src->y - (cb->y + cb->h));
            if (primary == 0.0f) primary = (scy - ccy) * 0.5f;
            ortho_gap = std::max({0.0f, cb->x - (src->x + src->w), src->x - (cb->x + cb->w)});
            ortho_center = std::fabs(ccx - scx);
        } else if (dir == 1) { // Down
            if (ccy <= scy + 0.5f) continue;
            primary = std::max(0.0f, cb->y - (src->y + src->h));
            if (primary == 0.0f) primary = (ccy - scy) * 0.5f;
            ortho_gap = std::max({0.0f, cb->x - (src->x + src->w), src->x - (cb->x + cb->w)});
            ortho_center = std::fabs(ccx - scx);
        } else if (dir == 2) { // Left
            if (ccx >= scx - 0.5f) continue;
            primary = std::max(0.0f, src->x - (cb->x + cb->w));
            if (primary == 0.0f) primary = (scx - ccx) * 0.5f;
            ortho_gap = std::max({0.0f, cb->y - (src->y + src->h), src->y - (cb->y + cb->h)});
            ortho_center = std::fabs(ccy - scy);
        } else { // Right (dir == 3)
            if (ccx <= scx + 0.5f) continue;
            primary = std::max(0.0f, cb->x - (src->x + src->w));
            if (primary == 0.0f) primary = (ccx - scx) * 0.5f;
            ortho_gap = std::max({0.0f, cb->y - (src->y + src->h), src->y - (cb->y + cb->h)});
            ortho_center = std::fabs(ccy - scy);
        }

        const float score = primary + ortho_gap * 2.5f + ortho_center * 0.25f;
        if (score < best_score) {
            best_score = score;
            best = cand;
        }
    }

    if (arena_.isAlive(best)) {
        return setFocusInternal(best, true) == DONG_RESULT_OK;
    }
    return false;
}

void DongViewV2::checkRadioExclusive(DongNodeHandle radio_node) {
    const dom::ElementData* re = arena_.getElement(radio_node);
    if (!re) return;
    const bool was_checked = (re->state_flags & dom::kElemStateChecked) != 0u;

    const DongAtomId name_atom = static_cast<DongAtomId>(dom::BuiltinAtom::Name);
    const DongAtomId type_atom = static_cast<DongAtomId>(dom::BuiltinAtom::Type);
    const DongAtomId checked_atom = static_cast<DongAtomId>(dom::BuiltinAtom::Checked);
    std::string_view name_v;
    if (arena_.getAttr(radio_node, name_atom, &name_v) == DONG_RESULT_OK && !trim(name_v).empty()) {
        const std::string group_name(trim(name_v));
        DongNodeHandle scope = document_;
        for (DongNodeHandle anc = arena_.parent(radio_node); arena_.isAlive(anc); anc = arena_.parent(anc)) {
            if (const dom::ElementData* ae = arena_.getElement(anc);
                ae && ae->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Form)) {
                scope = anc;
                break;
            }
        }
        auto uncheckOthers = [&](auto& self_fn, DongNodeHandle cur) -> void {
            if (cur.index != radio_node.index || cur.generation != radio_node.generation) {
                if (const dom::ElementData* ce = arena_.getElement(cur);
                    ce && ce->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Input)) {
                    std::string_view tv, nv;
                    if (arena_.getAttr(cur, type_atom, &tv) == DONG_RESULT_OK &&
                        eqCI(trim(tv), "radio") &&
                        arena_.getAttr(cur, name_atom, &nv) == DONG_RESULT_OK &&
                        trim(nv) == group_name) {
                        if ((ce->state_flags & dom::kElemStateChecked) != 0u) {
                            (void)arena_.setStateFlag(cur, dom::kElemStateChecked, false);
                            (void)arena_.removeAttr(cur, checked_atom);
                        }
                    }
                }
            }
            for (DongNodeHandle c = arena_.firstChild(cur); arena_.isAlive(c); c = arena_.nextSibling(c)) {
                self_fn(self_fn, c);
            }
        };
        if (arena_.isAlive(scope)) {
            uncheckOthers(uncheckOthers, scope);
        }
    }

    (void)arena_.setStateFlag(radio_node, dom::kElemStateChecked, true);
    markStylesDirty();
    if (!was_checked) {
        DongUiEvent ie{};
        ie.kind = DONG_EVT_INPUT;
        ie.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
        ie.target = radio_node;
        (void)dispatchEvent(ie, nullptr);

        DongUiEvent chg{};
        chg.kind = DONG_EVT_CHANGE;
        chg.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
        chg.target = radio_node;
        (void)dispatchEvent(chg, nullptr);
    }
}

DongNodeHandle DongViewV2::resolveLabelControl(DongNodeHandle hit_node) const noexcept {
    using B = dom::BuiltinAtom;
    auto isLabelableControl = [&](DongNodeHandle n) noexcept -> bool {
        const dom::ElementData* e = arena_.getElement(n);
        if (!e) return false;
        if (e->tag == static_cast<DongAtomId>(B::Button) ||
            e->tag == static_cast<DongAtomId>(B::Select) ||
            e->tag == static_cast<DongAtomId>(B::Textarea)) {
            return true;
        }
        if (e->tag == static_cast<DongAtomId>(B::Input)) {
            std::string_view tv;
            if (arena_.getAttr(n, static_cast<DongAtomId>(B::Type), &tv) == DONG_RESULT_OK &&
                eqCI(trim(tv), "hidden")) {
                return false;
            }
            return true;
        }
        return false;
    };

    DongNodeHandle label_node = DONG_NODE_HANDLE_INVALID;
    for (DongNodeHandle cur = hit_node; arena_.isAlive(cur); cur = arena_.parent(cur)) {
        const dom::ElementData* e = arena_.getElement(cur);
        if (!e) continue;
        // If the user clicked directly on an interactive control inside the label, let that control handle it directly.
        if (cur.index != hit_node.index && isLabelableControl(cur)) {
            return DONG_NODE_HANDLE_INVALID;
        }
        if (cur.index == hit_node.index && isLabelableControl(cur)) {
            return DONG_NODE_HANDLE_INVALID;
        }
        if (e->tag == static_cast<DongAtomId>(B::Label)) {
            label_node = cur;
            break;
        }
    }
    if (!arena_.isAlive(label_node)) return DONG_NODE_HANDLE_INVALID;

    // 1. <label for="id">
    const DongAtomId for_atom = static_cast<DongAtomId>(B::For);
    std::string_view for_v;
    if (arena_.getAttr(label_node, for_atom, &for_v) == DONG_RESULT_OK) {
        const std::string_view fid = trim(for_v);
        if (!fid.empty()) {
            const DongNodeHandle target = arena_.queryId(fid);
            if (arena_.isAlive(target) && isLabelableControl(target)) {
                return target;
            }
        }
        return DONG_NODE_HANDLE_INVALID;
    }

    // 2. First labelable descendant inside <label>...</label>.
    std::vector<DongNodeHandle> stack;
    for (DongNodeHandle c = arena_.lastChild(label_node); arena_.isAlive(c); c = arena_.prevSibling(c)) {
        stack.push_back(c);
    }
    while (!stack.empty()) {
        const DongNodeHandle n = stack.back();
        stack.pop_back();
        if (isLabelableControl(n)) return n;
        for (DongNodeHandle c = arena_.lastChild(n); arena_.isAlive(c); c = arena_.prevSibling(c)) {
            stack.push_back(c);
        }
    }
    return DONG_NODE_HANDLE_INVALID;
}

bool DongViewV2::activateControlDefault(DongNodeHandle ctrl,
                                        int32_t click_x,
                                        int32_t click_y,
                                        bool from_keyboard) {
    if (!arena_.isAlive(ctrl)) return false;
    const dom::ElementData* he = arena_.getElement(ctrl);
    if (!he || (he->state_flags & dom::kElemStateDisabled) != 0u) return false;

    using B = dom::BuiltinAtom;
    if (he->tag == static_cast<DongAtomId>(B::Input)) {
        std::string_view itype;
        (void)arena_.getAttr(ctrl, static_cast<DongAtomId>(B::Type), &itype);
        const std::string_view it = trim(itype);
        if (eqCI(it, "checkbox")) {
            const bool next_checked = (he->state_flags & dom::kElemStateChecked) == 0u;
            (void)arena_.setStateFlag(ctrl, dom::kElemStateChecked, next_checked);
            markStylesDirty();
            DongUiEvent ie{};
            ie.kind = DONG_EVT_INPUT;
            ie.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
            ie.target = ctrl;
            (void)dispatchEvent(ie, nullptr);

            DongUiEvent chg{};
            chg.kind = DONG_EVT_CHANGE;
            chg.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
            chg.target = ctrl;
            (void)dispatchEvent(chg, nullptr);
            return true;
        }
        if (eqCI(it, "radio")) {
            checkRadioExclusive(ctrl);
            return true;
        }
        return false;
    }

    if (he->tag == static_cast<DongAtomId>(B::Select)) {
        open_select_ = ctrl;
        select_highlight_idx_ = selectSelectedIndex(ctrl);
        select_popup_scroll_y_ = 0.0f;
        ensureSelectHighlightVisible(ctrl, select_highlight_idx_);
        dirty_ = true;
        return true;
    }

    if (he->tag == static_cast<DongAtomId>(B::Video)) {
        syncVideoDomIfNeeded();
        media::VideoPlaybackInfo vinfo{};
        const bool has_info = video_ctrl_.getPlaybackInfo(ctrl.index, vinfo);
        const AbsBox* vb = absBoxFor(ctrl);
        bool handled_seek = false;
        if (!from_keyboard && has_info && vinfo.has_controls && vb && vb->h >= 40.0f && vb->w >= 80.0f) {
            const float local_x = static_cast<float>(click_x) - vb->x;
            const float local_y = static_cast<float>(click_y) - vb->y;
            const float bar_h = 28.0f;
            if (local_y >= vb->h - bar_h && local_x >= 42.0f && local_x <= vb->w - 14.0f &&
                vinfo.duration > 0.0) {
                const float track_w = std::max(1.0f, vb->w - 56.0f);
                const double frac = std::clamp(
                    static_cast<double>(local_x - 42.0f) / static_cast<double>(track_w), 0.0, 1.0);
                (void)video_ctrl_.seek(ctrl, frac * vinfo.duration, arena_,
                                       &DongViewV2::mediaEventTrampoline, this);
                dirty_ = true;
                handled_seek = true;
            }
        }
        if (!handled_seek) {
            (void)video_ctrl_.togglePlayPause(ctrl, arena_,
                                              &DongViewV2::mediaEventTrampoline, this);
            dirty_ = true;
        }
        return true;
    }

    // <summary> (or descendant inside <summary>) toggles parent <details>.
    for (DongNodeHandle cur = ctrl; arena_.isAlive(cur); cur = arena_.parent(cur)) {
        const dom::ElementData* ce = arena_.getElement(cur);
        if (!ce) continue;
        if (ce->tag == static_cast<DongAtomId>(B::Summary)) {
            const DongNodeHandle parent_det = arena_.parent(cur);
            const dom::ElementData* pe = arena_.getElement(parent_det);
            if (pe && pe->tag == static_cast<DongAtomId>(B::Details)) {
                const bool now_open = (pe->state_flags & dom::kElemStateOpen) == 0u;
                (void)arena_.setStateFlag(parent_det, dom::kElemStateOpen, now_open);
                if (now_open) {
                    (void)arena_.setAttr(parent_det, static_cast<DongAtomId>(B::Open), "");
                } else {
                    (void)arena_.removeAttr(parent_det, static_cast<DongAtomId>(B::Open));
                }
                (void)arena_.markDirty(parent_det, dom::kNodeFlagDirtyStyle | dom::kNodeFlagDirtyLayout);
                for (DongNodeHandle ch = arena_.firstChild(parent_det);
                     arena_.isAlive(ch); ch = arena_.nextSibling(ch)) {
                    (void)arena_.markDirty(ch, dom::kNodeFlagDirtyStyle | dom::kNodeFlagDirtyLayout);
                }
                markStylesDirty();
                layout_dirty_ = true;
                DongUiEvent te{};
                te.kind = DONG_EVT_TOGGLE;
                te.flags = DONG_EVT_FLAG_TRUSTED;
                te.target = parent_det;
                (void)dispatchEvent(te, nullptr);
                return true;
            }
            break;
        }
    }

    // <label> click forwarding to associated control!
    if (!from_keyboard) {
        const DongNodeHandle labeled_ctrl = resolveLabelControl(ctrl);
        if (arena_.isAlive(labeled_ctrl) && !isBlockedByModal(labeled_ctrl)) {
            bool is_dis = false;
            for (DongNodeHandle c = labeled_ctrl; arena_.isAlive(c); c = arena_.parent(c)) {
                if (const dom::ElementData* ce = arena_.getElement(c);
                    ce && (ce->state_flags & dom::kElemStateDisabled) != 0u) {
                    is_dis = true;
                    break;
                }
            }
            if (!is_dis) {
                (void)setFocus(labeled_ctrl);
                DongUiEvent syn_click{};
                syn_click.kind = DONG_EVT_CLICK;
                syn_click.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
                syn_click.target = labeled_ctrl;
                syn_click.x = static_cast<float>(click_x);
                syn_click.y = static_cast<float>(click_y);
                syn_click.button = 0;
                uint8_t syn_act = DONG_EVT_ACTION_NONE;
                (void)dispatchEvent(syn_click, &syn_act);
                if (!(syn_act & DONG_EVT_ACTION_PREVENT_DEFAULT)) {
                    (void)activateControlDefault(labeled_ctrl, click_x, click_y, true);
                }
                return true;
            }
        }
    }
    return false;
}

// ============================================================================
// Hover LCA Chain, Mouse / Wheel / Key / Text Interaction
// ============================================================================

void DongViewV2::setChainStateFlag(DongNodeHandle leaf, dom::ElementStateFlags flag, bool enabled) {
    DongNodeHandle cur = leaf;
    while (arena_.isAlive(cur)) {
        if (arena_.nodeKind(cur) == DONG_NODE_ELEMENT) {
            arena_.setStateFlag(cur, flag, enabled);
        }
        cur = arena_.parent(cur);
    }
}

void DongViewV2::updateHoverChainLca(DongNodeHandle prev_hover,
                                     DongNodeHandle next_hover,
                                     int32_t x,
                                     int32_t y) {
    std::vector<DongNodeHandle> prev_path; // [root..prev_hover]
    for (DongNodeHandle cur = prev_hover; arena_.isAlive(cur); cur = arena_.parent(cur)) {
        if (arena_.nodeKind(cur) == DONG_NODE_ELEMENT) prev_path.push_back(cur);
    }
    std::reverse(prev_path.begin(), prev_path.end());

    std::vector<DongNodeHandle> next_path; // [root..next_hover]
    for (DongNodeHandle cur = next_hover; arena_.isAlive(cur); cur = arena_.parent(cur)) {
        if (arena_.nodeKind(cur) == DONG_NODE_ELEMENT) next_path.push_back(cur);
    }
    std::reverse(next_path.begin(), next_path.end());

    size_t lca_len = 0;
    while (lca_len < prev_path.size() && lca_len < next_path.size() &&
           prev_path[lca_len].index == next_path[lca_len].index &&
           prev_path[lca_len].generation == next_path[lca_len].generation) {
        ++lca_len;
    }

    // Clear :hover only on exited elements (prev_hover up to LCA).
    for (size_t i = prev_path.size(); i > lca_len; --i) {
        arena_.setStateFlag(prev_path[i - 1u], dom::kElemStateHover, false);
    }
    // Set :hover only on newly entered elements (below LCA down to next_hover).
    for (size_t i = lca_len; i < next_path.size(); ++i) {
        arena_.setStateFlag(next_path[i], dom::kElemStateHover, true);
    }
    if (lca_len < prev_path.size() || lca_len < next_path.size()) {
        styles_dirty_ = true;
        dirty_ = true;
    }

    // Dispatch non-bubbling MOUSE_LEAVE bottom-up on exited elements (prev_hover -> above LCA).
    for (size_t i = prev_path.size(); i > lca_len; --i) {
        const DongNodeHandle target = prev_path[i - 1u];
        if (!arena_.isAlive(target)) continue;
        DongUiEvent le{};
        le.kind = DONG_EVT_MOUSE_LEAVE;
        le.flags = DONG_EVT_FLAG_TRUSTED;
        le.target = target;
        le.related_target = next_hover;
        le.x = static_cast<float>(x);
        le.y = static_cast<float>(y);
        le.button = -1;
        le.buttons = mouse_buttons_;
        (void)dispatchEvent(le, nullptr);
    }

    // Dispatch non-bubbling MOUSE_ENTER top-down on entered elements (below LCA -> next_hover).
    for (size_t i = lca_len; i < next_path.size(); ++i) {
        const DongNodeHandle target = next_path[i];
        if (!arena_.isAlive(target)) continue;
        DongUiEvent ee{};
        ee.kind = DONG_EVT_MOUSE_ENTER;
        ee.flags = DONG_EVT_FLAG_TRUSTED;
        ee.target = target;
        ee.related_target = prev_hover;
        ee.x = static_cast<float>(x);
        ee.y = static_cast<float>(y);
        ee.button = -1;
        ee.buttons = mouse_buttons_;
        (void)dispatchEvent(ee, nullptr);
    }
}

bool DongViewV2::hasMatchingListenerOnChain(DongNodeHandle target, DongUiEventKind kind) const noexcept {
    if (listeners_.empty() || !arena_.isAlive(target)) return false;
    for (DongNodeHandle cur = target; arena_.isAlive(cur); cur = arena_.parent(cur)) {
        const bool is_target = (cur.index == target.index && cur.generation == target.generation);
        for (const auto& l : listeners_) {
            if (l.node.index != cur.index || l.node.generation != cur.generation) continue;
            if (l.kind != kind && l.kind != DONG_EVT_NONE) continue;
            if (is_target) {
                if ((l.phase_mask & DONG_EVT_MASK_TARGET) != 0) return true;
            } else {
                if ((l.phase_mask & (DONG_EVT_MASK_CAPTURE | DONG_EVT_MASK_BUBBLE)) != 0) return true;
            }
        }
    }
    return false;
}

DongResult DongViewV2::sendMouseMove(int32_t x, int32_t y) {
    // Defer computeLayout() out of high-frequency raw mouse moves unless hit-test geometry is actually dirty!
    if (styles_dirty_) {
        (void)recomputeStyles();
    }
    if (layout_dirty_ || !had_initial_layout_) {
        (void)computeLayout();
    }
    last_mouse_x_ = x;
    last_mouse_y_ = y;

    // Live mouse drag text selection inside focused <input>/<textarea>.
    if (dragging_text_selection_ && (mouse_buttons_ & 1u) != 0u && arena_.isAlive(drag_selection_node_)) {
        const size_t next_caret = hitTestTextControlByteOffset(
            drag_selection_node_, static_cast<float>(x), static_cast<float>(y));
        if (next_caret != caret_pos_) {
            caret_pos_ = next_caret;
            ensureFocusedInputCaretVisible();
            dirty_ = true;
        }
    } else if ((mouse_buttons_ & 1u) == 0u) {
        dragging_text_selection_ = false;
        drag_selection_node_ = DONG_NODE_HANDLE_INVALID;
    }

    if (arena_.isAlive(open_select_)) {
        SelectPopupRect pr{};
        if (selectPopupRect(open_select_, pr) &&
            static_cast<float>(x) >= pr.x && static_cast<float>(x) < pr.x + pr.w &&
            static_cast<float>(y) >= pr.y && static_cast<float>(y) < pr.y + pr.h) {
            std::vector<SelectPopupRow> rows;
            collectSelectPopupRows(open_select_, rows);
            const float local_y = (static_cast<float>(y) - (pr.y + 4.0f)) + select_popup_scroll_y_;
            const int32_t r_idx = static_cast<int32_t>(std::floor(local_y / pr.item_h));
            if (r_idx >= 0 && static_cast<size_t>(r_idx) < rows.size()) {
                const auto& row = rows[static_cast<size_t>(r_idx)];
                if (!row.is_group_header && !row.disabled && row.option_index != select_highlight_idx_) {
                    select_highlight_idx_ = row.option_index;
                    dirty_ = true;
                }
            }
            return DONG_RESULT_OK;
        }
    }

    DongNodeHandle hit = DONG_NODE_HANDLE_INVALID;
    (void)hitTest(x, y, false, &hit);

    const bool hover_changed =
        (hit.index != hovered_node_.index || hit.generation != hovered_node_.generation);
    if (hover_changed) {
        const DongNodeHandle prev = hovered_node_;
        hovered_node_ = hit;
        updateHoverChainLca(prev, hit, x, y);
    }

    // Listener-filtered MOUSE_MOVE: only dispatch when at least one listener is registered on the path!
    if (arena_.isAlive(hit) && hasMatchingListenerOnChain(hit, DONG_EVT_MOUSE_MOVE)) {
        DongUiEvent mv{};
        mv.kind = DONG_EVT_MOUSE_MOVE;
        mv.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
        mv.target = hit;
        mv.x = static_cast<float>(x);
        mv.y = static_cast<float>(y);
        if (const AbsBox* b = absBoxFor(hit)) {
            mv.offset_x = mv.x - b->x;
            mv.offset_y = mv.y - b->y;
        }
        mv.button = -1;
        mv.buttons = mouse_buttons_;
        (void)dispatchEvent(mv, nullptr);
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sendMouseButton(int32_t button, int32_t pressed, int32_t x, int32_t y) {
    if (styles_dirty_) {
        (void)recomputeStyles();
    }
    if (layout_dirty_ || !had_initial_layout_) {
        (void)computeLayout();
    }
    last_mouse_x_ = x;
    last_mouse_y_ = y;

    if (button >= 0 && button < 8) {
        const uint8_t bit = (button == 0) ? 1u
                          : (button == 2) ? 2u
                          : (button == 1) ? 4u
                                          : static_cast<uint8_t>(1u << button);
        if (pressed) mouse_buttons_ |= bit;
        else mouse_buttons_ &= static_cast<uint8_t>(~bit);
    }
    if (!pressed && button == 0) {
        dragging_text_selection_ = false;
        drag_selection_node_ = DONG_NODE_HANDLE_INVALID;
    }

    if (arena_.isAlive(open_select_)) {
        SelectPopupRect pr{};
        const bool in_popup =
            selectPopupRect(open_select_, pr) &&
            static_cast<float>(x) >= pr.x && static_cast<float>(x) < pr.x + pr.w &&
            static_cast<float>(y) >= pr.y && static_cast<float>(y) < pr.y + pr.h;
        if (pressed) {
            if (in_popup) {
                std::vector<SelectPopupRow> rows;
                collectSelectPopupRows(open_select_, rows);
                const float local_y = (static_cast<float>(y) - (pr.y + 4.0f)) + select_popup_scroll_y_;
                const int32_t r_idx = static_cast<int32_t>(std::floor(local_y / pr.item_h));
                if (r_idx >= 0 && static_cast<size_t>(r_idx) < rows.size()) {
                    const auto& row = rows[static_cast<size_t>(r_idx)];
                    if (!row.is_group_header && !row.disabled && row.option_index >= 0) {
                        const DongNodeHandle target_sel = open_select_;
                        closeSelectPopup();
                        (void)commitSelectOption(target_sel, row.option_index);
                    }
                }
                return DONG_RESULT_OK;
            }
            DongNodeHandle outside_hit = DONG_NODE_HANDLE_INVALID;
            (void)hitTest(x, y, false, &outside_hit);
            const bool clicked_same_select =
                (outside_hit.index == open_select_.index &&
                 outside_hit.generation == open_select_.generation);
            closeSelectPopup();
            if (clicked_same_select) {
                return DONG_RESULT_OK;
            }
        } else if (in_popup) {
            return DONG_RESULT_OK;
        }
    }

    DongNodeHandle hit = DONG_NODE_HANDLE_INVALID;
    (void)hitTest(x, y, false, &hit);

    auto makeMouseEvt = [&](DongUiEventKind kind, DongNodeHandle target) {
        DongUiEvent e{};
        e.kind = kind;
        e.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
        e.modifiers = key_mods_;
        e.target = target;
        e.x = static_cast<float>(x);
        e.y = static_cast<float>(y);
        if (const AbsBox* b = absBoxFor(target)) {
            e.offset_x = e.x - b->x;
            e.offset_y = e.y - b->y;
        }
        e.button = static_cast<int8_t>(std::clamp<int32_t>(button, -1, 4));
        e.buttons = mouse_buttons_;
        return e;
    };

    auto isNodeDisabled = [&](DongNodeHandle n) noexcept -> bool {
        for (DongNodeHandle cur = n; arena_.isAlive(cur); cur = arena_.parent(cur)) {
            if (const dom::ElementData* e = arena_.getElement(cur)) {
                if ((e->state_flags & dom::kElemStateDisabled) != 0u) return true;
            }
        }
        return false;
    };

    if (pressed) {
        if (arena_.isAlive(active_node_)) {
            setChainStateFlag(active_node_, dom::kElemStateActive, false);
        }
        const bool hit_disabled = arena_.isAlive(hit) && isNodeDisabled(hit);
        active_node_ = hit_disabled ? DONG_NODE_HANDLE_INVALID : hit;
        if (arena_.isAlive(hit) && !hit_disabled) {
            setChainStateFlag(hit, dom::kElemStateActive, true);
            markStylesDirty();

            DongNodeHandle focus_cand = DONG_NODE_HANDLE_INVALID;
            for (DongNodeHandle cur = hit; arena_.isAlive(cur); cur = arena_.parent(cur)) {
                int32_t ti = 0;
                bool foc = false;
                if (getTabStopInfo(cur, ti, foc) && foc) {
                    focus_cand = cur;
                    break;
                }
            }
            bool want_focus_vis = false;
            if (arena_.isAlive(focus_cand)) {
                if (const dom::ElementData* fe = arena_.getElement(focus_cand)) {
                    if (fe->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea)) {
                        want_focus_vis = true;
                    } else if (fe->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Input)) {
                        std::string_view tv;
                        (void)arena_.getAttr(focus_cand, static_cast<DongAtomId>(dom::BuiltinAtom::Type), &tv);
                        want_focus_vis = !isNonTextInputType(tv);
                    }
                }
            }
            (void)setFocusInternal(focus_cand, want_focus_vis);

            // Click-to-place-caret & begin drag selection inside <input>/<textarea>.
            if (button == 0 && arena_.isAlive(focus_cand) && want_focus_vis) {
                caret_pos_ = hitTestTextControlByteOffset(
                    focus_cand, static_cast<float>(x), static_cast<float>(y));
                if ((key_mods_ & DONG_MOD_SHIFT) == 0u) {
                    sel_anchor_ = caret_pos_;
                }
                dragging_text_selection_ = true;
                drag_selection_node_ = focus_cand;
                ensureFocusedInputCaretVisible();
                dirty_ = true;
            }

            (void)dispatchEvent(makeMouseEvt(DONG_EVT_MOUSE_DOWN, hit), nullptr);
        } else if (!hit_disabled) {
            (void)setFocusInternal(DONG_NODE_HANDLE_INVALID, false);
        }
    } else {
        const DongNodeHandle prev_active = active_node_;
        const bool hit_disabled = arena_.isAlive(hit) && isNodeDisabled(hit);
        if (arena_.isAlive(hit) && !hit_disabled) {
            (void)dispatchEvent(makeMouseEvt(DONG_EVT_MOUSE_UP, hit), nullptr);
        }
        if (arena_.isAlive(prev_active)) {
            setChainStateFlag(prev_active, dom::kElemStateActive, false);
            markStylesDirty();
            auto isDescendantOrEq = [&](DongNodeHandle anc, DongNodeHandle node) noexcept -> bool {
                for (DongNodeHandle cur = node; arena_.isAlive(cur); cur = arena_.parent(cur)) {
                    if (cur.index == anc.index && cur.generation == anc.generation) return true;
                }
                return false;
            };
            if (arena_.isAlive(hit) && !hit_disabled &&
                (isDescendantOrEq(prev_active, hit) || isDescendantOrEq(hit, prev_active))) {
                uint8_t click_actions = DONG_EVT_ACTION_NONE;
                (void)dispatchEvent(makeMouseEvt(DONG_EVT_CLICK, hit), &click_actions);
                if (!(click_actions & DONG_EVT_ACTION_PREVENT_DEFAULT)) {
                    (void)activateControlDefault(hit, x, y, false);
                }
            }
        }
        active_node_ = DONG_NODE_HANDLE_INVALID;
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sendMouseWheel(int32_t x, int32_t y, float delta_x, float delta_y) {
    if (styles_dirty_) {
        (void)recomputeStyles();
    }
    if (layout_dirty_ || !had_initial_layout_) {
        (void)computeLayout();
    }
    last_mouse_x_ = x;
    last_mouse_y_ = y;

    // Scroll open <select> popup when pointer is inside popup bounds.
    if (arena_.isAlive(open_select_)) {
        SelectPopupRect pr{};
        if (selectPopupRect(open_select_, pr) &&
            static_cast<float>(x) >= pr.x && static_cast<float>(x) < pr.x + pr.w &&
            static_cast<float>(y) >= pr.y && static_cast<float>(y) < pr.y + pr.h) {
            std::vector<SelectPopupRow> rows;
            collectSelectPopupRows(open_select_, rows);
            if (rows.size() > 10u) {
                const float max_sy = std::max(0.0f, static_cast<float>(rows.size() - 10u) * pr.item_h);
                const float next_sy = std::clamp(select_popup_scroll_y_ + delta_y, 0.0f, max_sy);
                if (std::fabs(next_sy - select_popup_scroll_y_) > 1e-4f) {
                    select_popup_scroll_y_ = next_sy;
                    dirty_ = true;
                }
            }
            return DONG_RESULT_OK;
        }
    }

    DongNodeHandle hit = DONG_NODE_HANDLE_INVALID;
    (void)hitTest(x, y, false, &hit);
    if (!arena_.isAlive(hit)) hit = root_;

    uint8_t wheel_actions = DONG_EVT_ACTION_NONE;
    if (arena_.isAlive(hit)) {
        DongUiEvent we{};
        we.kind = DONG_EVT_WHEEL;
        we.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
        we.modifiers = key_mods_;
        we.target = hit;
        we.x = static_cast<float>(x);
        we.y = static_cast<float>(y);
        we.delta_x = delta_x;
        we.delta_y = delta_y;
        we.button = -1;
        we.buttons = mouse_buttons_;
        (void)dispatchEvent(we, &wheel_actions);
    }
    if ((wheel_actions & DONG_EVT_ACTION_PREVENT_DEFAULT) != 0) {
        return DONG_RESULT_OK;
    }

    DongNodeHandle scrolled_node = DONG_NODE_HANDLE_INVALID;
    for (DongNodeHandle cur = hit; arena_.isAlive(cur); cur = arena_.parent(cur)) {
        const dom::ComputedStyleCore* st = styleFor(cur);
        const AbsBox* box = absBoxFor(cur);
        if (!st || !box) continue;
        const bool is_root_node = (cur.index == root_.index);
        if (!isScrollContainerStyle(*st) && !is_root_node) continue;

        const float vp_w = is_root_node
                               ? static_cast<float>(viewport_w_)
                               : std::max(0.0f, box->w - box->border[3] - box->border[1]);
        const float vp_h = is_root_node
                               ? static_cast<float>(viewport_h_)
                               : std::max(0.0f, box->h - box->border[0] - box->border[2]);
        const bool can_x = is_root_node ? isRootAxisScrollable(false) : true;
        const bool can_y = is_root_node ? isRootAxisScrollable(true) : true;
        const float max_sx = can_x ? std::max(0.0f, box->content_w - vp_w) : 0.0f;
        const float max_sy = can_y ? std::max(0.0f, box->content_h - vp_h) : 0.0f;

        if (max_sx > 0.5f || max_sy > 0.5f) {
            const auto [old_x, old_y] = scrollOffset(cur.index);
            const float new_x = std::clamp(old_x + delta_x, 0.0f, max_sx);
            const float new_y = std::clamp(old_y + delta_y, 0.0f, max_sy);
            if (std::fabs(new_x - old_x) > 1e-4f || std::fabs(new_y - old_y) > 1e-4f) {
                setScrollOffset(cur.index, new_x, new_y);
                scrolled_node = cur;
                break;
            }
        }

        // Honor CSS overscroll-behavior: contain | none (halt scroll chaining to ancestors).
        if (!is_root_node && !st->hasDefaultRare()) {
            const auto& r = st->rare();
            const bool block_y = (std::fabs(delta_y) > 1e-4f &&
                                  (r.overscroll_behavior_y == DONG_OVERSCROLL_CONTAIN ||
                                   r.overscroll_behavior_y == DONG_OVERSCROLL_NONE));
            const bool block_x = (std::fabs(delta_x) > 1e-4f &&
                                  (r.overscroll_behavior_x == DONG_OVERSCROLL_CONTAIN ||
                                   r.overscroll_behavior_x == DONG_OVERSCROLL_NONE));
            if (block_y || block_x) {
                break;
            }
        }
    }

    if (arena_.isAlive(scrolled_node)) {
        DongUiEvent se{};
        se.kind = DONG_EVT_SCROLL;
        se.flags = DONG_EVT_FLAG_TRUSTED;
        se.target = scrolled_node;
        se.delta_x = delta_x;
        se.delta_y = delta_y;
        se.button = -1;
        se.buttons = mouse_buttons_;
        (void)dispatchEvent(se, nullptr);
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sendKey(uint32_t key_code, int32_t pressed) {
    auto updateMod = [&](uint8_t bit) {
        if (pressed) key_mods_ |= bit;
        else key_mods_ &= static_cast<uint8_t>(~bit);
    };
    switch (key_code) {
        case DONG_KEY_LEFT_SHIFT:
        case DONG_KEY_RIGHT_SHIFT: updateMod(DONG_MOD_SHIFT); break;
        case DONG_KEY_LEFT_CTRL:
        case DONG_KEY_RIGHT_CTRL:  updateMod(DONG_MOD_CTRL);  break;
        case DONG_KEY_LEFT_ALT:
        case DONG_KEY_RIGHT_ALT:   updateMod(DONG_MOD_ALT);   break;
        case DONG_KEY_LEFT_META:
        case DONG_KEY_RIGHT_META:  updateMod(DONG_MOD_META);  break;
        default: break;
    }

    DongNodeHandle target = arena_.isAlive(focused_node_) ? focused_node_ : root_;
    if (arena_.isAlive(modal_dialog_) && (!arena_.isAlive(target) || isBlockedByModal(target))) {
        target = modal_dialog_;
    }
    if (!arena_.isAlive(target)) return DONG_RESULT_OK;

    DongUiEvent ke{};
    ke.kind = pressed ? DONG_EVT_KEY_DOWN : DONG_EVT_KEY_UP;
    ke.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
    ke.modifiers = key_mods_;
    ke.target = target;
    ke.key_code = key_code;
    ke.button = -1;
    ke.buttons = mouse_buttons_;
    uint8_t actions = DONG_EVT_ACTION_NONE;
    (void)dispatchEvent(ke, &actions);

    if (!pressed || (actions & DONG_EVT_ACTION_PREVENT_DEFAULT)) {
        return DONG_RESULT_OK;
    }

    // 1. Escape closes open <select> popup or cancels/closes active modal <dialog>.
    if (key_code == DONG_KEY_ESCAPE) {
        if (arena_.isAlive(open_select_)) {
            closeSelectPopup();
            return DONG_RESULT_OK;
        }
        if (arena_.isAlive(modal_dialog_)) {
            const DongNodeHandle dlg = modal_dialog_;
            DongUiEvent cancel_evt{};
            cancel_evt.kind = DONG_EVT_CANCEL;
            cancel_evt.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_CANCELABLE;
            cancel_evt.target = dlg;
            uint8_t cancel_act = DONG_EVT_ACTION_NONE;
            (void)dispatchEvent(cancel_evt, &cancel_act);
            if (!(cancel_act & DONG_EVT_ACTION_PREVENT_DEFAULT)) {
                (void)setModalDialog(DONG_NODE_HANDLE_INVALID);
                DongUiEvent close_evt{};
                close_evt.kind = DONG_EVT_CLOSE;
                close_evt.flags = DONG_EVT_FLAG_TRUSTED;
                close_evt.target = dlg;
                (void)dispatchEvent(close_evt, nullptr);
            }
            return DONG_RESULT_OK;
        }
    }

    // 2. Tab / Shift+Tab sequential focus traversal.
    if (key_code == DONG_KEY_TAB) {
        closeSelectPopup();
        (void)advanceTabFocus((key_mods_ & DONG_MOD_SHIFT) != 0u);
        return DONG_RESULT_OK;
    }

    if (!arena_.isAlive(focused_node_)) {
        if (key_code == DONG_KEY_UP || key_code == DONG_KEY_DOWN ||
            key_code == DONG_KEY_LEFT || key_code == DONG_KEY_RIGHT) {
            (void)navigateSpatialFocus(key_code);
        }
        return DONG_RESULT_OK;
    }
    const dom::ElementData* e = arena_.getElement(focused_node_);
    if (!e) return DONG_RESULT_OK;

    using B = dom::BuiltinAtom;

    // 3. <select> keyboard navigation (ArrowUp/ArrowDown/Home/End/Enter/Space).
    if (e->tag == static_cast<DongAtomId>(B::Select) &&
        (e->state_flags & dom::kElemStateDisabled) == 0u) {
        std::vector<SelectOptionItem> opts;
        collectSelectOptions(focused_node_, opts);
        if (!opts.empty()) {
            const bool is_open = (open_select_.index == focused_node_.index &&
                                  open_select_.generation == focused_node_.generation);
            int32_t cur = is_open ? select_highlight_idx_ : selectSelectedIndex(focused_node_);
            if (cur < 0 || static_cast<size_t>(cur) >= opts.size()) cur = 0;

            auto findNextEnabled = [&](int32_t start, int32_t step) -> int32_t {
                int32_t i = start + step;
                while (i >= 0 && static_cast<size_t>(i) < opts.size()) {
                    if (!opts[static_cast<size_t>(i)].disabled) return i;
                    i += step;
                }
                return start;
            };

            if (key_code == DONG_KEY_DOWN || key_code == DONG_KEY_UP ||
                key_code == DONG_KEY_HOME || key_code == DONG_KEY_END) {
                int32_t next_idx = cur;
                if (key_code == DONG_KEY_DOWN) next_idx = findNextEnabled(cur, 1);
                else if (key_code == DONG_KEY_UP) next_idx = findNextEnabled(cur, -1);
                else if (key_code == DONG_KEY_HOME) next_idx = findNextEnabled(-1, 1);
                else if (key_code == DONG_KEY_END) next_idx = findNextEnabled(static_cast<int32_t>(opts.size()), -1);

                if (is_open) {
                    select_highlight_idx_ = next_idx;
                    ensureSelectHighlightVisible(focused_node_, select_highlight_idx_);
                    dirty_ = true;
                } else {
                    (void)commitSelectOption(focused_node_, next_idx);
                }
                return DONG_RESULT_OK;
            }
            if (key_code == DONG_KEY_ENTER || key_code == DONG_KEY_SPACE) {
                if (is_open) {
                    closeSelectPopup();
                    (void)commitSelectOption(focused_node_, cur);
                } else {
                    open_select_ = focused_node_;
                    select_highlight_idx_ = cur;
                    select_popup_scroll_y_ = 0.0f;
                    ensureSelectHighlightVisible(focused_node_, select_highlight_idx_);
                    dirty_ = true;
                }
                return DONG_RESULT_OK;
            }
        }
    }

    const bool is_input = (e->tag == static_cast<DongAtomId>(B::Input));
    const bool is_ta = (e->tag == static_cast<DongAtomId>(B::Textarea));
    std::string_view input_type_sv;
    if (is_input) {
        (void)arena_.getAttr(focused_node_, static_cast<DongAtomId>(B::Type), &input_type_sv);
    }
    const std::string_view itype = trim(input_type_sv);
    const bool is_text_input = is_input && !isNonTextInputType(itype);

    // 4. Enter / Space keyboard activation on buttons, links, checkboxes, radios, <summary>, etc.
    if (!is_text_input && !is_ta && (e->state_flags & dom::kElemStateDisabled) == 0u) {
        if (key_code == DONG_KEY_ENTER || key_code == DONG_KEY_SPACE) {
            const bool is_btn = (e->tag == static_cast<DongAtomId>(B::Button)) ||
                                (is_input && (eqCI(itype, "button") || eqCI(itype, "submit") || eqCI(itype, "reset")));
            const bool is_link = (e->tag == static_cast<DongAtomId>(B::A));
            const bool is_cb_or_radio = is_input && (eqCI(itype, "checkbox") || eqCI(itype, "radio"));
            const bool is_summary = (e->tag == static_cast<DongAtomId>(B::Summary));

            const bool should_activate =
                (is_btn) ||
                (is_summary) ||
                (is_link && key_code == DONG_KEY_ENTER) ||
                (is_cb_or_radio && (key_code == DONG_KEY_SPACE || key_code == DONG_KEY_ENTER));
            if (should_activate) {
                const DongNodeHandle act_target = focused_node_;
                DongUiEvent ce{};
                ce.kind = DONG_EVT_CLICK;
                ce.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
                ce.modifiers = key_mods_;
                ce.target = act_target;
                ce.key_code = key_code;
                ce.button = 0;
                uint8_t click_act = DONG_EVT_ACTION_NONE;
                (void)dispatchEvent(ce, &click_act);
                if (!(click_act & DONG_EVT_ACTION_PREVENT_DEFAULT)) {
                    (void)activateControlDefault(act_target, 0, 0, true);
                }
                return DONG_RESULT_OK;
            }
        }

        // D-pad / Arrow spatial navigation when focused on non-text controls.
        if (key_code == DONG_KEY_UP || key_code == DONG_KEY_DOWN ||
            key_code == DONG_KEY_LEFT || key_code == DONG_KEY_RIGHT) {
            (void)navigateSpatialFocus(key_code);
            return DONG_RESULT_OK;
        }
        return DONG_RESULT_OK;
    }

    if (!is_text_input && !is_ta) return DONG_RESULT_OK;

    // 5. Editable <input>/<textarea> caret movement, multi-line Up/Down, selection & clipboard.
    const bool writable = (e->state_flags & (dom::kElemStateDisabled | dom::kElemStateReadonly)) == 0u;
    const DongAtomId val_atom = static_cast<DongAtomId>(B::Value);
    auto readBuf = [&]() -> std::string {
        std::string_view cur_val;
        if (arena_.getAttr(focused_node_, val_atom, &cur_val) == DONG_RESULT_OK) {
            return std::string(cur_val);
        }
        return is_ta ? collectTextContent(focused_node_) : std::string{};
    };
    auto fireBeforeInputCancelable = [&]() -> bool {
        DongUiEvent bi{};
        bi.kind = DONG_EVT_BEFORE_INPUT;
        bi.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
        bi.modifiers = key_mods_;
        bi.target = focused_node_;
        bi.key_code = key_code;
        bi.button = -1;
        uint8_t bi_act = DONG_EVT_ACTION_NONE;
        (void)dispatchEvent(bi, &bi_act);
        return (bi_act & DONG_EVT_ACTION_PREVENT_DEFAULT) == 0u;
    };
    auto writeBuf = [&](const std::string& buf) {
        (void)arena_.setAttr(focused_node_, val_atom, buf);
        ensureFocusedInputCaretVisible();
        markLayoutDirty();
        DongUiEvent ie{};
        ie.kind = DONG_EVT_INPUT;
        ie.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
        ie.target = focused_node_;
        (void)dispatchEvent(ie, nullptr);
    };

    std::string buf = readBuf();
    caret_pos_ = std::min(caret_pos_, buf.size());
    sel_anchor_ = std::min(sel_anchor_, buf.size());
    const size_t sel_lo = std::min(caret_pos_, sel_anchor_);
    const size_t sel_hi = std::max(caret_pos_, sel_anchor_);
    const bool has_sel = (sel_lo < sel_hi);
    const bool shift = (key_mods_ & DONG_MOD_SHIFT) != 0u;
    const bool ctrl = (key_mods_ & (DONG_MOD_CTRL | DONG_MOD_META)) != 0u;

    if (ctrl && key_code == DONG_KEY_A) {
        sel_anchor_ = 0;
        caret_pos_ = buf.size();
        ensureFocusedInputCaretVisible();
        dirty_ = true;
        return DONG_RESULT_OK;
    }
    if (ctrl && key_code == DONG_KEY_C) {
        if (has_sel) {
            if (DongClipboard* cb = DONG_CLIPBOARD()) {
                const std::string sub = buf.substr(sel_lo, sel_hi - sel_lo);
                (void)dong_clipboard_set_text(cb, sub.c_str());
            }
            DongUiEvent ce{};
            ce.kind = DONG_EVT_COPY;
            ce.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
            ce.target = focused_node_;
            (void)dispatchEvent(ce, nullptr);
        }
        return DONG_RESULT_OK;
    }
    if (ctrl && key_code == DONG_KEY_X) {
        if (has_sel && writable && fireBeforeInputCancelable()) {
            if (DongClipboard* cb = DONG_CLIPBOARD()) {
                const std::string sub = buf.substr(sel_lo, sel_hi - sel_lo);
                (void)dong_clipboard_set_text(cb, sub.c_str());
            }
            buf.erase(sel_lo, sel_hi - sel_lo);
            caret_pos_ = sel_anchor_ = sel_lo;
            writeBuf(buf);
            DongUiEvent ce{};
            ce.kind = DONG_EVT_CUT;
            ce.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
            ce.target = focused_node_;
            (void)dispatchEvent(ce, nullptr);
        }
        return DONG_RESULT_OK;
    }
    if (ctrl && key_code == DONG_KEY_V) {
        if (writable && fireBeforeInputCancelable()) {
            if (DongClipboard* cb = DONG_CLIPBOARD()) {
                if (char* clip = dong_clipboard_get_text(cb)) {
                    std::string paste_str(clip);
                    std::free(clip);
                    if (!is_ta) {
                        paste_str.erase(std::remove(paste_str.begin(), paste_str.end(), '\r'), paste_str.end());
                        paste_str.erase(std::remove(paste_str.begin(), paste_str.end(), '\n'), paste_str.end());
                    }
                    if (has_sel) {
                        buf.erase(sel_lo, sel_hi - sel_lo);
                        caret_pos_ = sel_lo;
                    }
                    buf.insert(caret_pos_, paste_str);
                    caret_pos_ += paste_str.size();
                    sel_anchor_ = caret_pos_;
                    writeBuf(buf);
                    DongUiEvent pe{};
                    pe.kind = DONG_EVT_PASTE;
                    pe.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
                    pe.target = focused_node_;
                    (void)dispatchEvent(pe, nullptr);
                }
            }
        }
        return DONG_RESULT_OK;
    }

    if (key_code == DONG_KEY_LEFT) {
        if (has_sel && !shift) caret_pos_ = sel_lo;
        else caret_pos_ = prevUtf8Byte(buf, caret_pos_);
        if (!shift) sel_anchor_ = caret_pos_;
        ensureFocusedInputCaretVisible();
        dirty_ = true;
    } else if (key_code == DONG_KEY_RIGHT) {
        if (has_sel && !shift) caret_pos_ = sel_hi;
        else caret_pos_ = nextUtf8Byte(buf, caret_pos_);
        if (!shift) sel_anchor_ = caret_pos_;
        ensureFocusedInputCaretVisible();
        dirty_ = true;
    } else if (is_ta && (key_code == DONG_KEY_UP || key_code == DONG_KEY_DOWN)) {
        // Multi-line <textarea> vertical line navigation preserving UTF-8 character column!
        struct LineRange { size_t start = 0; size_t end = 0; };
        std::vector<LineRange> lines;
        size_t ls_idx = 0;
        for (size_t i = 0; i < buf.size(); ++i) {
            if (buf[i] == '\n') {
                lines.push_back(LineRange{ls_idx, i});
                ls_idx = i + 1u;
            }
        }
        lines.push_back(LineRange{ls_idx, buf.size()});

        size_t cur_line = 0;
        for (size_t i = 0; i < lines.size(); ++i) {
            if (caret_pos_ >= lines[i].start && caret_pos_ <= lines[i].end) {
                cur_line = i;
                break;
            }
        }
        size_t col_cps = 0;
        for (size_t p = lines[cur_line].start; p < caret_pos_; ) {
            (void)decodeUtf8One(buf, p);
            ++col_cps;
        }
        if (key_code == DONG_KEY_UP) {
            if (cur_line == 0) {
                caret_pos_ = 0;
            } else {
                const LineRange& prev_ln = lines[cur_line - 1u];
                size_t p = prev_ln.start;
                size_t n = 0;
                while (p < prev_ln.end && n < col_cps) {
                    (void)decodeUtf8One(buf, p);
                    ++n;
                }
                caret_pos_ = std::min(p, prev_ln.end);
            }
        } else {
            if (cur_line + 1u >= lines.size()) {
                caret_pos_ = buf.size();
            } else {
                const LineRange& next_ln = lines[cur_line + 1u];
                size_t p = next_ln.start;
                size_t n = 0;
                while (p < next_ln.end && n < col_cps) {
                    (void)decodeUtf8One(buf, p);
                    ++n;
                }
                caret_pos_ = std::min(p, next_ln.end);
            }
        }
        if (!shift) sel_anchor_ = caret_pos_;
        dirty_ = true;
    } else if (!is_ta && (key_code == DONG_KEY_UP || key_code == DONG_KEY_DOWN)) {
        // Single-line <input>: Up/Down navigates spatially if a target exists.
        (void)navigateSpatialFocus(key_code);
    } else if (key_code == DONG_KEY_HOME) {
        if (is_ta && !ctrl) {
            size_t ls_pos = caret_pos_;
            while (ls_pos > 0 && buf[ls_pos - 1u] != '\n') --ls_pos;
            caret_pos_ = ls_pos;
        } else {
            caret_pos_ = 0;
        }
        if (!shift) sel_anchor_ = caret_pos_;
        ensureFocusedInputCaretVisible();
        dirty_ = true;
    } else if (key_code == DONG_KEY_END) {
        if (is_ta && !ctrl) {
            size_t le_pos = caret_pos_;
            while (le_pos < buf.size() && buf[le_pos] != '\n') ++le_pos;
            caret_pos_ = le_pos;
        } else {
            caret_pos_ = buf.size();
        }
        if (!shift) sel_anchor_ = caret_pos_;
        ensureFocusedInputCaretVisible();
        dirty_ = true;
    } else if (writable && key_code == DONG_KEY_BACKSPACE) {
        if ((has_sel || caret_pos_ > 0) && fireBeforeInputCancelable()) {
            if (has_sel) {
                buf.erase(sel_lo, sel_hi - sel_lo);
                caret_pos_ = sel_anchor_ = sel_lo;
            } else {
                const size_t prev = prevUtf8Byte(buf, caret_pos_);
                buf.erase(prev, caret_pos_ - prev);
                caret_pos_ = sel_anchor_ = prev;
            }
            writeBuf(buf);
        }
    } else if (writable && key_code == DONG_KEY_DELETE) {
        if ((has_sel || caret_pos_ < buf.size()) && fireBeforeInputCancelable()) {
            if (has_sel) {
                buf.erase(sel_lo, sel_hi - sel_lo);
                caret_pos_ = sel_anchor_ = sel_lo;
            } else {
                const size_t nxt = nextUtf8Byte(buf, caret_pos_);
                buf.erase(caret_pos_, nxt - caret_pos_);
                sel_anchor_ = caret_pos_;
            }
            writeBuf(buf);
        }
    } else if (writable && is_ta && key_code == DONG_KEY_ENTER) {
        if (fireBeforeInputCancelable()) {
            if (has_sel) {
                buf.erase(sel_lo, sel_hi - sel_lo);
                caret_pos_ = sel_lo;
            }
            buf.insert(caret_pos_, 1u, '\n');
            ++caret_pos_;
            sel_anchor_ = caret_pos_;
            writeBuf(buf);
        }
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::sendText(std::string_view text_utf8) {
    if (text_utf8.empty()) return DONG_RESULT_OK;
    if ((key_mods_ & (DONG_MOD_CTRL | DONG_MOD_META)) != 0u) {
        return DONG_RESULT_OK;
    }
    DongNodeHandle target = arena_.isAlive(focused_node_) ? focused_node_ : root_;
    if (arena_.isAlive(modal_dialog_) && (!arena_.isAlive(target) || isBlockedByModal(target))) {
        target = modal_dialog_;
    }
    if (!arena_.isAlive(target)) return DONG_RESULT_OK;

    // Clear active pre-edit IME composition when final committed text arrives.
    if (ime_has_composition_) {
        ime_comp_text_.clear();
        ime_comp_cursor_chars_ = 0;
        ime_comp_sel_len_chars_ = 0;
        ime_has_composition_ = false;
        dirty_ = true;
    }

    // 1. Pre-mutation cancelable DONG_EVT_TEXT_INPUT per codepoint!
    std::string accepted_utf8;
    accepted_utf8.reserve(text_utf8.size());
    size_t pos = 0;
    while (pos < text_utf8.size()) {
        const uint32_t cp = decodeUtf8One(text_utf8, pos);
        if (cp == 0) break;
        DongUiEvent te{};
        te.kind = DONG_EVT_TEXT_INPUT;
        te.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
        te.modifiers = key_mods_;
        te.target = target;
        te.codepoint_or_id = cp;
        te.button = -1;
        te.buttons = mouse_buttons_;
        uint8_t act = DONG_EVT_ACTION_NONE;
        (void)dispatchEvent(te, &act);
        if ((act & DONG_EVT_ACTION_PREVENT_DEFAULT) == 0u) {
            encodeUtf8One(cp, accepted_utf8);
        }
    }

    if (accepted_utf8.empty()) {
        return DONG_RESULT_OK;
    }

    // 2. Pre-mutation cancelable DONG_EVT_BEFORE_INPUT + buffer insertion on focused editable control.
    if (hasFocusedTextInput()) {
        const dom::ElementData* e = arena_.getElement(focused_node_);
        const bool is_ta = e && (e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Textarea));

        DongUiEvent bi{};
        bi.kind = DONG_EVT_BEFORE_INPUT;
        bi.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
        bi.modifiers = key_mods_;
        bi.target = focused_node_;
        bi.button = -1;
        bi.buttons = mouse_buttons_;
        uint8_t bi_act = DONG_EVT_ACTION_NONE;
        (void)dispatchEvent(bi, &bi_act);
        if ((bi_act & DONG_EVT_ACTION_PREVENT_DEFAULT) != 0u) {
            return DONG_RESULT_OK;
        }

        const DongAtomId val_atom = static_cast<DongAtomId>(dom::BuiltinAtom::Value);
        std::string_view cur_val;
        std::string updated;
        if (arena_.getAttr(focused_node_, val_atom, &cur_val) == DONG_RESULT_OK) {
            updated.assign(cur_val);
        } else if (is_ta) {
            updated = collectTextContent(focused_node_);
        }
        caret_pos_ = std::min(caret_pos_, updated.size());
        sel_anchor_ = std::min(sel_anchor_, updated.size());
        const size_t sel_lo = std::min(caret_pos_, sel_anchor_);
        const size_t sel_hi = std::max(caret_pos_, sel_anchor_);
        if (sel_lo < sel_hi) {
            updated.erase(sel_lo, sel_hi - sel_lo);
            caret_pos_ = sel_lo;
        }

        int32_t max_len = -1;
        std::string_view ml_v;
        if (const DongAtomId ml_atom = arena_.atoms().find("maxlength");
            ml_atom != DONG_ATOM_INVALID &&
            arena_.getAttr(focused_node_, ml_atom, &ml_v) == DONG_RESULT_OK) {
            int parsed = -1;
            if (parse::tryParseInt(trim(ml_v), parsed) && parsed >= 0) {
                max_len = static_cast<int32_t>(parsed);
            }
        }
        std::string to_insert;
        if (max_len >= 0) {
            size_t existing_cps = 0;
            for (size_t p = 0; p < updated.size(); ) { (void)decodeUtf8One(updated, p); ++existing_cps; }
            size_t p = 0;
            while (p < accepted_utf8.size() && static_cast<int32_t>(existing_cps) < max_len) {
                const size_t start = p;
                (void)decodeUtf8One(accepted_utf8, p);
                to_insert.append(accepted_utf8.substr(start, p - start));
                ++existing_cps;
            }
        } else {
            to_insert = std::move(accepted_utf8);
        }
        if (!is_ta) {
            to_insert.erase(std::remove(to_insert.begin(), to_insert.end(), '\r'), to_insert.end());
            to_insert.erase(std::remove(to_insert.begin(), to_insert.end(), '\n'), to_insert.end());
        }
        updated.insert(caret_pos_, to_insert);
        caret_pos_ += to_insert.size();
        sel_anchor_ = caret_pos_;
        (void)arena_.setAttr(focused_node_, val_atom, updated);
        ensureFocusedInputCaretVisible();
        markLayoutDirty();

        DongUiEvent ie{};
        ie.kind = DONG_EVT_INPUT;
        ie.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
        ie.target = focused_node_;
        (void)dispatchEvent(ie, nullptr);
    }
    return DONG_RESULT_OK;
}

// ============================================================================
// Single-Pass Capture -> Target -> Bubble Event Dispatcher
// ============================================================================

DongResult DongViewV2::setEventCallback(DongUiEventCallback cb, void* user_data) {
    event_cb_ = cb;
    event_user_data_ = user_data;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::addEventListener(DongNodeHandle node,
                                        DongUiEventKind kind,
                                        uint8_t phase_mask,
                                        uint64_t* out_listener_id) {
    if (!out_listener_id) return DONG_RESULT_ERR_INVALID_ARG;
    if ((phase_mask & ~0x07u) != 0u) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult vr = arena_.validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    ensureStyleSlots(node.index);
    slot_generation_[node.index] = node.generation;
    const uint64_t id = next_listener_id_++;
    listeners_.push_back(EventListenerV2{id, node, kind, phase_mask, 0});
    *out_listener_id = id;
    return DONG_RESULT_OK;
}

DongResult DongViewV2::removeEventListener(DongNodeHandle node, uint64_t listener_id) {
    for (size_t i = 0; i < listeners_.size(); ++i) {
        if (listeners_[i].id == listener_id &&
            listeners_[i].node.index == node.index &&
            listeners_[i].node.generation == node.generation) {
            listeners_.erase(listeners_.begin() + static_cast<std::ptrdiff_t>(i));
            return DONG_RESULT_OK;
        }
    }
    return DONG_RESULT_ERR_NOT_FOUND;
}

DongResult DongViewV2::enqueueEvent(const DongUiEvent& evt) {
    pending_events_.push_back(evt);
    return DONG_RESULT_OK;
}

DongResult DongViewV2::tickEvents() {
    std::vector<DongUiEvent> batch;
    batch.swap(pending_events_);
    for (const DongUiEvent& e : batch) {
        dispatchEvent(e, nullptr);
    }
    return DONG_RESULT_OK;
}

DongResult DongViewV2::pollEvents(DongSpan_UiEvent out_events, uint32_t* out_count) {
    if (!out_count) return DONG_RESULT_ERR_INVALID_ARG;
    if (out_events.len > 0 && !out_events.ptr) return DONG_RESULT_ERR_INVALID_ARG;
    const size_t n = std::min(out_events.len, poll_queue_.size());
    for (size_t i = 0; i < n; ++i) {
        out_events.ptr[i] = poll_queue_[i];
    }
    if (n > 0) {
        poll_queue_.erase(poll_queue_.begin(), poll_queue_.begin() + static_cast<std::ptrdiff_t>(n));
    }
    *out_count = static_cast<uint32_t>(n);
    return DONG_RESULT_OK;
}

DongResult DongViewV2::dispatchEvent(const DongUiEvent& evt, uint8_t* out_action_flags) {
    if (out_action_flags) *out_action_flags = DONG_EVT_ACTION_NONE;
    const DongResult vr = arena_.validateHandle(evt.target);
    if (vr != DONG_RESULT_OK) return vr;
    if (isBlockedByModal(evt.target)) {
        if (out_action_flags) {
            *out_action_flags = DONG_EVT_ACTION_PREVENT_DEFAULT | DONG_EVT_ACTION_STOP_PROPAGATION;
        }
        return DONG_RESULT_OK;
    }

    std::vector<DongNodeHandle> path;
    DongNodeHandle cur = evt.target;
    while (arena_.isAlive(cur)) {
        path.push_back(cur);
        cur = arena_.parent(cur);
    }
    std::reverse(path.begin(), path.end());

    DongUiEvent e = evt;
    const bool bubbles = (evt.flags & DONG_EVT_FLAG_BUBBLES) != 0 || defaultEventBubbles(evt.kind);
    if (bubbles) e.flags |= DONG_EVT_FLAG_BUBBLES;

    uint8_t agg_actions = DONG_EVT_ACTION_NONE;
    bool stopped = false;
    bool stopped_immediate = false;
    bool any_listener_invoked = false;

    auto listenerStillRegistered = [&](uint64_t id) -> bool {
        for (const auto& cur_l : listeners_) {
            if (cur_l.id == id) return true;
        }
        return false;
    };

    auto fireOnNode = [&](DongNodeHandle node, DongEventPhase phase, uint8_t required_mask) {
        if (!arena_.isAlive(node)) return;
        e.current_target = node;
        e.phase = phase;
        std::vector<EventListenerV2> snapshot;
        for (const auto& l : listeners_) {
            if (l.node.index != node.index || l.node.generation != node.generation) continue;
            if (l.kind != e.kind && l.kind != DONG_EVT_NONE) continue;
            if ((l.phase_mask & required_mask) == 0) continue;
            snapshot.push_back(l);
        }
        for (const EventListenerV2& l : snapshot) {
            if (!arena_.isAlive(node) || !listenerStillRegistered(l.id)) continue;
            any_listener_invoked = true;
            if (event_cb_) {
                const uint8_t act = event_cb_(event_user_data_, public_handle_, &e);
                agg_actions |= act;
                if (act & DONG_EVT_ACTION_PREVENT_DEFAULT) e.flags |= DONG_EVT_FLAG_PREVENTED;
                if (act & DONG_EVT_ACTION_STOP_PROPAGATION) {
                    e.flags |= DONG_EVT_FLAG_STOPPED;
                    stopped = true;
                }
                if (act & DONG_EVT_ACTION_STOP_IMMEDIATE) {
                    e.flags |= DONG_EVT_FLAG_STOPPED_IMMEDIATE | DONG_EVT_FLAG_STOPPED;
                    stopped = true;
                    stopped_immediate = true;
                    return;
                }
            } else {
                poll_queue_.push_back(e);
            }
        }
    };

    for (size_t i = 0; i + 1 < path.size() && !stopped; ++i) {
        fireOnNode(path[i], DONG_EVT_PHASE_CAPTURING, DONG_EVT_MASK_CAPTURE);
        if (stopped_immediate) break;
    }

    if (!stopped && !path.empty()) {
        fireOnNode(path.back(), DONG_EVT_PHASE_AT_TARGET, DONG_EVT_MASK_TARGET);
    }

    if (!stopped && bubbles && path.size() > 1) {
        for (size_t i = path.size() - 1; i > 0 && !stopped; --i) {
            fireOnNode(path[i - 1], DONG_EVT_PHASE_BUBBLING, DONG_EVT_MASK_BUBBLE);
            if (stopped_immediate) break;
        }
    }

    if (!any_listener_invoked && arena_.isAlive(evt.target) &&
        e.kind != DONG_EVT_MOUSE_MOVE &&
        e.kind != DONG_EVT_MOUSE_ENTER &&
        e.kind != DONG_EVT_MOUSE_LEAVE) {
        e.current_target = evt.target;
        e.phase = DONG_EVT_PHASE_AT_TARGET;
        if (event_cb_) {
            agg_actions |= event_cb_(event_user_data_, public_handle_, &e);
        } else {
            poll_queue_.push_back(e);
        }
    }

    if (out_action_flags) *out_action_flags = agg_actions;
    return DONG_RESULT_OK;
}

} // namespace dong::core
