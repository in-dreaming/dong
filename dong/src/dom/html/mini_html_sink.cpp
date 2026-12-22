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

uint32_t InlineStyleStore::addDeclarations(std::string_view css_decl_block, AtomTable& atoms) {
    if (css_decl_block.empty()) return 0;
    const uint32_t start = static_cast<uint32_t>(decls.size());
    compileDeclarations(css_decl_block, atoms, string_arena, decls);
    const uint32_t count = static_cast<uint32_t>(decls.size()) - start;
    if (count == 0) return 0;
    const uint32_t idx = static_cast<uint32_t>(ranges.size());
    ranges.push_back(InlineDeclRange{start, count});
    return idx;
}

uint32_t InlineStyleStore::addSingleDeclaration(const CSSDeclaration& decl,
                                                std::string_view raw_value) {
    CSSDeclaration copy = decl;
    if (copy.value_kind == DeclValueKind::RawString && !raw_value.empty()) {
        copy.raw_offset = static_cast<uint32_t>(string_arena.size());
        copy.v.raw_len = static_cast<uint32_t>(raw_value.size());
        string_arena.append(raw_value);
    }
    const uint32_t start = static_cast<uint32_t>(decls.size());
    decls.push_back(copy);
    const uint32_t idx = static_cast<uint32_t>(ranges.size());
    ranges.push_back(InlineDeclRange{start, 1});
    return idx;
}

void InlineStyleStore::setOrReplaceInline(uint32_t& slot_index,
                                          DongPropertyId prop_id,
                                          const CSSDeclaration& decl,
                                          std::string_view raw_value) {
    CSSDeclaration copy = decl;
    copy.prop_id = prop_id;
    if (copy.value_kind == DeclValueKind::RawString) {
        copy.raw_offset = static_cast<uint32_t>(string_arena.size());
        copy.v.raw_len = static_cast<uint32_t>(raw_value.size());
        string_arena.append(raw_value);
    }

    if (slot_index != 0 && slot_index < ranges.size()) {
        InlineDeclRange& r = ranges[slot_index];
        for (uint32_t i = 0; i < r.count; ++i) {
            if (decls[r.offset + i].prop_id == prop_id) {
                decls[r.offset + i] = copy;
                return;
            }
        }
        // Append copy of existing range + new declaration into a contiguous range.
        const uint32_t new_off = static_cast<uint32_t>(decls.size());
        decls.reserve(new_off + r.count + 1);
        for (uint32_t i = 0; i < r.count; ++i) {
            decls.push_back(decls[r.offset + i]);
        }
        decls.push_back(copy);
        r.offset = new_off;
        r.count += 1;
        return;
    }

    const uint32_t start = static_cast<uint32_t>(decls.size());
    decls.push_back(copy);
    slot_index = static_cast<uint32_t>(ranges.size());
    ranges.push_back(InlineDeclRange{start, 1});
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
