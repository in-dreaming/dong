#include "mini_html_sink.hpp"

#include <cstring>

namespace dong::dom {

namespace {

inline bool isSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

} // namespace

// ============================================================================
// InlineStyleStore
// ============================================================================

bool InlineStyleStore::allocSlice(std::vector<FreeSlice>& free_list,
                                  uint32_t need,
                                  uint32_t& out_offset) {
    if (need == 0) return false;
    size_t best_idx = free_list.size();
    uint32_t best_cap = UINT32_MAX;
    for (size_t i = 0; i < free_list.size(); ++i) {
        const FreeSlice& s = free_list[i];
        if (s.cap >= need && s.cap < best_cap) {
            best_cap = s.cap;
            best_idx = i;
            if (s.cap == need) break;
        }
    }
    if (best_idx == free_list.size()) return false;
    FreeSlice& chosen = free_list[best_idx];
    out_offset = chosen.offset;
    if (chosen.cap == need) {
        free_list.erase(free_list.begin() + static_cast<std::ptrdiff_t>(best_idx));
    } else {
        chosen.offset += need;
        chosen.cap -= need;
    }
    return true;
}

void InlineStyleStore::freeSlice(std::vector<FreeSlice>& free_list,
                                 uint32_t offset,
                                 uint32_t cap) {
    if (cap == 0) return;
    size_t pos = 0;
    while (pos < free_list.size() && free_list[pos].offset < offset) {
        ++pos;
    }
    const bool merge_prev = (pos > 0 && free_list[pos - 1].offset + free_list[pos - 1].cap == offset);
    const bool merge_next = (pos < free_list.size() && offset + cap == free_list[pos].offset);
    if (merge_prev && merge_next) {
        free_list[pos - 1].cap += cap + free_list[pos].cap;
        free_list.erase(free_list.begin() + static_cast<std::ptrdiff_t>(pos));
    } else if (merge_prev) {
        free_list[pos - 1].cap += cap;
    } else if (merge_next) {
        free_list[pos].offset = offset;
        free_list[pos].cap += cap;
    } else {
        free_list.insert(free_list.begin() + static_cast<std::ptrdiff_t>(pos), FreeSlice{offset, cap});
    }
}

void InlineStyleStore::trimTrailingFreeDecls() {
    while (!free_decl_slices_.empty()) {
        const FreeSlice& back = free_decl_slices_.back();
        if (static_cast<size_t>(back.offset) + back.cap == decls.size()) {
            decls.resize(back.offset);
            free_decl_slices_.pop_back();
        } else {
            break;
        }
    }
}

void InlineStyleStore::trimTrailingFreeStrings() {
    while (!free_string_slices_.empty()) {
        const FreeSlice& back = free_string_slices_.back();
        if (static_cast<size_t>(back.offset) + back.cap == string_arena.size()) {
            string_arena.resize(back.offset);
            free_string_slices_.pop_back();
        } else {
            break;
        }
    }
}

uint32_t InlineStyleStore::allocRangeSlot(InlineDeclRange r) {
    if (!free_range_slots_.empty()) {
        const uint32_t idx = free_range_slots_.back();
        free_range_slots_.pop_back();
        ranges[idx] = r;
        return idx;
    }
    const uint32_t idx = static_cast<uint32_t>(ranges.size());
    ranges.push_back(r);
    return idx;
}

uint32_t InlineStyleStore::allocStringSlice(std::string_view raw_value) {
    if (raw_value.empty()) return 0;
    const uint32_t len = static_cast<uint32_t>(raw_value.size());
    uint32_t offset = 0;
    if (allocSlice(free_string_slices_, len, offset)) {
        std::memcpy(string_arena.data() + offset, raw_value.data(), len);
        return offset;
    }
    offset = static_cast<uint32_t>(string_arena.size());
    string_arena.append(raw_value.data(), len);
    return offset;
}

void InlineStyleStore::freeStringSlice(uint32_t offset, uint32_t len) {
    if (len == 0 || static_cast<size_t>(offset) + len > string_arena.size()) return;
    freeSlice(free_string_slices_, offset, len);
    trimTrailingFreeStrings();
}

void InlineStyleStore::freeDeclStrings(const CSSDeclaration& d) {
    if (d.value_kind == DeclValueKind::RawString && d.v.raw_len > 0) {
        freeStringSlice(d.raw_offset, d.v.raw_len);
    }
}

uint32_t InlineStyleStore::allocDeclSlice(uint32_t count) {
    if (count == 0) return 0;
    uint32_t offset = 0;
    if (allocSlice(free_decl_slices_, count, offset)) {
        return offset;
    }
    offset = static_cast<uint32_t>(decls.size());
    decls.resize(decls.size() + count);
    return offset;
}

void InlineStyleStore::freeDeclSlice(uint32_t offset, uint32_t count) {
    if (count == 0 || static_cast<size_t>(offset) + count > decls.size()) return;
    freeSlice(free_decl_slices_, offset, count);
    trimTrailingFreeDecls();
}

uint32_t InlineStyleStore::addDeclarations(std::string_view css_decl_block, AtomTable& atoms) {
    if (css_decl_block.empty()) return 0;
    std::string tmp_arena;
    std::vector<CSSDeclaration> tmp_decls;
    compileDeclarations(css_decl_block, atoms, tmp_arena, tmp_decls);
    if (tmp_decls.empty()) return 0;

    for (CSSDeclaration& d : tmp_decls) {
        if (d.value_kind == DeclValueKind::RawString && d.v.raw_len > 0 &&
            static_cast<size_t>(d.raw_offset) + d.v.raw_len <= tmp_arena.size()) {
            const std::string_view raw_sv(tmp_arena.data() + d.raw_offset, d.v.raw_len);
            d.raw_offset = allocStringSlice(raw_sv);
        }
    }
    const uint32_t count = static_cast<uint32_t>(tmp_decls.size());
    const uint32_t start = allocDeclSlice(count);
    for (uint32_t i = 0; i < count; ++i) {
        decls[start + i] = tmp_decls[i];
    }
    return allocRangeSlot(InlineDeclRange{start, count});
}

void InlineStyleStore::replaceDeclarations(uint32_t& slot_index,
                                           std::string_view css_decl_block,
                                           AtomTable& atoms) {
    std::string block_copy;
    if (!string_arena.empty() &&
        css_decl_block.data() >= string_arena.data() &&
        css_decl_block.data() < string_arena.data() + string_arena.size()) {
        block_copy.assign(css_decl_block.data(), css_decl_block.size());
        css_decl_block = block_copy;
    }
    if (slot_index != 0) {
        freeRange(slot_index);
        slot_index = 0;
    }
    slot_index = addDeclarations(css_decl_block, atoms);
}

uint32_t InlineStyleStore::addSingleDeclaration(const CSSDeclaration& decl,
                                                std::string_view raw_value) {
    std::string raw_copy;
    if (decl.value_kind == DeclValueKind::RawString && !string_arena.empty() &&
        raw_value.data() >= string_arena.data() &&
        raw_value.data() < string_arena.data() + string_arena.size()) {
        raw_copy.assign(raw_value.data(), raw_value.size());
        raw_value = raw_copy;
    }
    CSSDeclaration copy = decl;
    if (copy.value_kind == DeclValueKind::RawString) {
        copy.v.raw_len = static_cast<uint32_t>(raw_value.size());
        copy.raw_offset = allocStringSlice(raw_value);
    }
    const uint32_t start = allocDeclSlice(1);
    decls[start] = copy;
    return allocRangeSlot(InlineDeclRange{start, 1});
}

void InlineStyleStore::setOrReplaceInline(uint32_t& slot_index,
                                          DongPropertyId prop_id,
                                          const CSSDeclaration& decl,
                                          std::string_view raw_value) {
    std::string raw_copy;
    if (decl.value_kind == DeclValueKind::RawString && !string_arena.empty() &&
        raw_value.data() >= string_arena.data() &&
        raw_value.data() < string_arena.data() + string_arena.size()) {
        raw_copy.assign(raw_value.data(), raw_value.size());
        raw_value = raw_copy;
    }
    CSSDeclaration copy = decl;
    copy.prop_id = prop_id;
    auto finalizeRawString = [&]() {
        if (copy.value_kind == DeclValueKind::RawString) {
            copy.v.raw_len = static_cast<uint32_t>(raw_value.size());
            copy.raw_offset = allocStringSlice(raw_value);
        }
    };

    if (slot_index != 0 && slot_index < ranges.size() && ranges[slot_index].count > 0) {
        const uint32_t old_off = ranges[slot_index].offset;
        const uint32_t old_count = ranges[slot_index].count;
        uint32_t tombstone_idx = old_count;
        for (uint32_t i = 0; i < old_count; ++i) {
            CSSDeclaration& cur = decls[old_off + i];
            if (cur.prop_id == prop_id) {
                freeDeclStrings(cur);
                finalizeRawString();
                cur = copy;
                return;
            }
            if (cur.prop_id == DONG_PROP_NONE && tombstone_idx == old_count) {
                tombstone_idx = i;
            }
        }
        if (tombstone_idx < old_count) {
            freeDeclStrings(decls[old_off + tombstone_idx]);
            finalizeRawString();
            decls[old_off + tombstone_idx] = copy;
            return;
        }
        finalizeRawString();
        std::vector<CSSDeclaration> live_decls;
        live_decls.reserve(old_count + 1);
        for (uint32_t i = 0; i < old_count; ++i) {
            const CSSDeclaration& cur = decls[old_off + i];
            if (cur.prop_id == DONG_PROP_NONE) {
                freeDeclStrings(cur);
            } else {
                live_decls.push_back(cur);
            }
        }
        live_decls.push_back(copy);
        freeDeclSlice(old_off, old_count);
        const uint32_t new_count = static_cast<uint32_t>(live_decls.size());
        const uint32_t new_off = allocDeclSlice(new_count);
        for (uint32_t i = 0; i < new_count; ++i) {
            decls[new_off + i] = live_decls[i];
        }
        ranges[slot_index] = InlineDeclRange{new_off, new_count};
        return;
    }

    finalizeRawString();
    const uint32_t start = allocDeclSlice(1);
    decls[start] = copy;
    if (slot_index != 0 && slot_index < ranges.size() && ranges[slot_index].count == 0) {
        ranges[slot_index] = InlineDeclRange{start, 1};
    } else {
        slot_index = allocRangeSlot(InlineDeclRange{start, 1});
    }
}

bool InlineStyleStore::unsetProperty(uint32_t& slot_index, DongPropertyId prop_id) {
    if (slot_index == 0 || slot_index >= ranges.size() || ranges[slot_index].count == 0) {
        return false;
    }
    const uint32_t old_off = ranges[slot_index].offset;
    const uint32_t old_count = ranges[slot_index].count;
    uint32_t hit = old_count;
    for (uint32_t i = 0; i < old_count; ++i) {
        if (decls[old_off + i].prop_id == prop_id) {
            hit = i;
            break;
        }
    }
    if (hit == old_count) return false;
    freeDeclStrings(decls[old_off + hit]);
    if (old_count == 1) {
        freeDeclSlice(old_off, 1);
        ranges[slot_index] = InlineDeclRange{};
        free_range_slots_.push_back(slot_index);
        slot_index = 0;
        return true;
    }
    for (uint32_t i = hit; i + 1 < old_count; ++i) {
        decls[old_off + i] = decls[old_off + i + 1];
    }
    freeDeclSlice(old_off + old_count - 1, 1);
    ranges[slot_index].count = old_count - 1;
    return true;
}

void InlineStyleStore::freeRange(uint32_t slot_index) {
    if (slot_index == 0 || slot_index >= ranges.size()) return;
    const InlineDeclRange r = ranges[slot_index];
    if (r.count == 0) return;
    for (uint32_t i = 0; i < r.count; ++i) {
        freeDeclStrings(decls[r.offset + i]);
    }
    freeDeclSlice(r.offset, r.count);
    ranges[slot_index] = InlineDeclRange{};
    free_range_slots_.push_back(slot_index);
}

InlineDeclRange InlineStyleStore::range(uint32_t one_based_index) const noexcept {
    if (one_based_index == 0 || one_based_index >= ranges.size()) return InlineDeclRange{};
    return ranges[one_based_index];
}

// ============================================================================
// MiniHtmlToArenaSink
// ============================================================================

MiniHtmlToArenaSink::MiniHtmlToArenaSink(DOMArena& arena,
                                         StyleSheetV2* stylesheet,
                                         InlineStyleStore* inline_styles)
    : arena_(arena), stylesheet_(stylesheet), inline_styles_(inline_styles) {}

NodeId MiniHtmlToArenaSink::registerHandle(DongNodeHandle handle) {
    if (!arena_.isAlive(handle)) return kInvalidNodeId;
    const NodeId id = static_cast<NodeId>(id_to_handle_.size());
    id_to_handle_.push_back(handle);
    return id;
}

DongNodeHandle MiniHtmlToArenaSink::handleFor(NodeId id) const noexcept {
    if (id >= id_to_handle_.size()) return DONG_NODE_HANDLE_INVALID;
    return id_to_handle_[id];
}

NodeId MiniHtmlToArenaSink::createDocument() {
    return registerHandle(arena_.createDocument());
}

NodeId MiniHtmlToArenaSink::createDocumentFragment() {
    return registerHandle(arena_.createDocumentFragment());
}

NodeId MiniHtmlToArenaSink::createElement(std::string_view tag_name) {
    const DongAtomId tag_atom = arena_.atoms().intern(tag_name);
    const DongNodeHandle h = arena_.createElement(tag_atom);
    if (tag_atom == static_cast<DongAtomId>(BuiltinAtom::Style)) {
        style_elements_.push_back(h);
    }
    return registerHandle(h);
}

void MiniHtmlToArenaSink::parseClassAttr(DongNodeHandle elem, std::string_view value) {
    class_scratch_.clear();
    size_t i = 0;
    while (i < value.size()) {
        while (i < value.size() && isSpace(value[i])) ++i;
        const size_t s = i;
        while (i < value.size() && !isSpace(value[i])) ++i;
        if (i > s) {
            class_scratch_.push_back(arena_.atoms().intern(value.substr(s, i - s)));
        }
    }
    arena_.setClasses(elem, class_scratch_);
}

bool MiniHtmlToArenaSink::hasAttribute(NodeId element, std::string_view name) const {
    const DongNodeHandle h = handleFor(element);
    if (!arena_.isAlive(h)) return false;
    const DongAtomId atom = arena_.atoms().find(name);
    if (atom == DONG_ATOM_INVALID) return false;
    std::string_view existing;
    return arena_.getAttr(h, atom, &existing) == DONG_RESULT_OK;
}

void MiniHtmlToArenaSink::setAttribute(NodeId element, std::string_view name, std::string_view value) {
    const DongNodeHandle h = handleFor(element);
    if (!arena_.isAlive(h)) return;
    const DongAtomId atom = arena_.atoms().intern(name);
    if (atom == DONG_ATOM_INVALID) return;

    // HTML5 duplicate attribute rule: preserve first value.
    std::string_view existing;
    if (arena_.getAttr(h, atom, &existing) == DONG_RESULT_OK) return;

    arena_.setAttr(h, atom, value);
    if (atom == static_cast<DongAtomId>(BuiltinAtom::Class)) {
        parseClassAttr(h, value);
    } else if (atom == static_cast<DongAtomId>(BuiltinAtom::Style) && inline_styles_) {
        if (ElementData* e = arena_.getElement(h)) {
            e->inline_style_offset = inline_styles_->addDeclarations(value, arena_.atoms());
        }
    } else if (atom == static_cast<DongAtomId>(BuiltinAtom::Disabled)) {
        arena_.setStateFlag(h, kElemStateDisabled, true);
    } else if (atom == static_cast<DongAtomId>(BuiltinAtom::Checked)) {
        arena_.setStateFlag(h, kElemStateChecked, true);
    } else if (atom == static_cast<DongAtomId>(BuiltinAtom::Open)) {
        arena_.setStateFlag(h, kElemStateOpen, true);
    } else if (atom == static_cast<DongAtomId>(BuiltinAtom::Selected)) {
        arena_.setStateFlag(h, kElemStateSelected, true);
    } else if (atom == static_cast<DongAtomId>(BuiltinAtom::Readonly)) {
        arena_.setStateFlag(h, kElemStateReadonly, true);
    }
}

void MiniHtmlToArenaSink::appendChild(NodeId parent, NodeId child) {
    const DongNodeHandle ph = handleFor(parent);
    const DongNodeHandle ch = handleFor(child);
    if (!arena_.isAlive(ph) || !arena_.isAlive(ch)) return;
    arena_.appendChild(ph, ch);
}

void MiniHtmlToArenaSink::appendText(NodeId parent, std::string_view text) {
    if (text.empty()) return;
    const DongNodeHandle ph = handleFor(parent);
    if (!arena_.isAlive(ph)) return;

    const DongNodeHandle last = arena_.lastChild(ph);
    if (arena_.isAlive(last) && arena_.nodeKind(last) == DONG_NODE_TEXT) {
        std::string_view prev;
        if (arena_.getText(last, &prev) == DONG_RESULT_OK) {
            text_coalesce_buf_.clear();
            text_coalesce_buf_.reserve(prev.size() + text.size());
            text_coalesce_buf_.append(prev);
            text_coalesce_buf_.append(text);
            arena_.setText(last, text_coalesce_buf_);
            return;
        }
    }
    const DongNodeHandle txt = arena_.createText(text);
    arena_.appendChild(ph, txt);
}

NodeId MiniHtmlToArenaSink::createComment(std::string_view text) {
    return registerHandle(arena_.createComment(text));
}

void MiniHtmlToArenaSink::flushStyleElements() {
    if (!stylesheet_) return;
    std::string combined;
    for (DongNodeHandle style_el : style_elements_) {
        if (!arena_.isAlive(style_el)) continue;
        combined.clear();
        for (DongNodeHandle child = arena_.firstChild(style_el);
             arena_.isAlive(child);
             child = arena_.nextSibling(child)) {
            if (arena_.nodeKind(child) != DONG_NODE_TEXT) continue;
            std::string_view css;
            if (arena_.getText(child, &css) == DONG_RESULT_OK) {
                combined.append(css);
            }
        }
        if (!combined.empty()) {
            stylesheet_->parse(combined, arena_.atoms());
        }
    }
}

ParseResult parseHtmlIntoArena(std::string_view html,
                               DOMArena& arena,
                               StyleSheetV2* out_stylesheet,
                               InlineStyleStore* out_inline_styles,
                               DongNodeHandle* out_root) {
    MiniHtmlParser parser;
    MiniHtmlToArenaSink sink(arena, out_stylesheet, out_inline_styles);
    ParseResult res = parser.parse(html, sink);
    sink.flushStyleElements();
    if (out_root) *out_root = sink.handleFor(res.root);
    return res;
}

ParseResult parseHtmlFragmentIntoArena(std::string_view html,
                                       std::string_view context_tag,
                                       DOMArena& arena,
                                       StyleSheetV2* out_stylesheet,
                                       InlineStyleStore* out_inline_styles,
                                       DongNodeHandle* out_fragment) {
    MiniHtmlParser parser;
    MiniHtmlToArenaSink sink(arena, out_stylesheet, out_inline_styles);
    ParseResult res = parser.parseFragment(html, context_tag, sink);
    sink.flushStyleElements();
    if (out_fragment) *out_fragment = sink.handleFor(res.root);
    return res;
}

} // namespace dong::dom
