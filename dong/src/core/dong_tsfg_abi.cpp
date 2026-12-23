#include "dong_runtime_v2.hpp"

#include <cmath>
#include <cstring>
#include <span>
#include <vector>

namespace {

inline bool toSv(DongStringView sv, std::string_view* out) noexcept {
    if (sv.len > 0 && !sv.ptr) return false;
    *out = (sv.len == 0) ? std::string_view{} : std::string_view(sv.ptr, sv.len);
    return true;
}

inline DongStringView fromSv(std::string_view sv) noexcept {
    return DongStringView{sv.empty() ? nullptr : sv.data(), sv.size()};
}

inline bool resolveBatchHandle(DongNodeHandle h,
                               DongSpan_NodeHandle temp_handles,
                               const std::vector<uint8_t>& written_temp,
                               DongNodeHandle* out_handle) noexcept {
    if (h.generation == DONG_NODE_HANDLE_TEMP_GEN) {
        if (!temp_handles.ptr || h.index >= temp_handles.len ||
            h.index >= written_temp.size() || !written_temp[h.index]) {
            *out_handle = DONG_NODE_HANDLE_INVALID;
            return false;
        }
        *out_handle = temp_handles.ptr[h.index];
        return true;
    }
    *out_handle = h;
    return true;
}

inline bool sliceBytes(DongReadSpan_u8 arena,
                       DongDomSlice32 sl,
                       std::string_view* out) noexcept {
    if (sl.len == 0) {
        *out = {};
        return true;
    }
    if (!arena.ptr || sl.offset > arena.len || sl.len > arena.len - sl.offset) return false;
    *out = std::string_view(reinterpret_cast<const char*>(arena.ptr + sl.offset), sl.len);
    return true;
}

inline bool sliceAtoms(DongReadSpan_AtomId arena,
                       DongDomSlice32 sl,
                       std::span<const DongAtomId>* out) noexcept {
    if (sl.len == 0) {
        *out = {};
        return true;
    }
    if (!arena.ptr || sl.offset > arena.len || sl.len > arena.len - sl.offset) return false;
    *out = std::span<const DongAtomId>(arena.ptr + sl.offset, sl.len);
    return true;
}

inline dong::dom::CSSDeclaration makeLengthDecl(DongPropertyId prop_id,
                                                float val,
                                                dong::dom::LengthUnit unit) noexcept {
    dong::dom::CSSDeclaration d{};
    d.prop_id = prop_id;
    d.value_kind = dong::dom::DeclValueKind::Length;
    d.v.compact_len = dong::dom::CompactLength::make(val, unit).bits;
    return d;
}

} // namespace

extern "C" {

// ============================================================================
// Version / contract hash / atom interning
// ============================================================================

DONG_API uint32_t dong_tsfg_get_abi_version(void) {
    return DONG_TSFG_ABI_VERSION;
}

DONG_API uint64_t dong_tsfg_get_abi_hash(void) {
    return DONG_TSFG_ABI_SCHEMA_HASH;
}

DONG_API DongResult dong_tsfg_verify_abi(uint32_t expected_version, uint64_t expected_hash) {
    if (expected_version != DONG_TSFG_ABI_VERSION) return DONG_RESULT_ERR_VERSION_MISMATCH;
    if (expected_hash != DONG_TSFG_ABI_SCHEMA_HASH) return DONG_RESULT_ERR_ABI_HASH_MISMATCH;
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_atom_intern(DongView* view,
                                     DongStringView text,
                                     DongAtomId* out_atom) {
    if (!view || !out_atom) return DONG_RESULT_ERR_INVALID_ARG;
    std::string_view sv;
    if (!toSv(text, &sv)) return DONG_RESULT_ERR_INVALID_ARG;
    *out_atom = view->impl.atoms().intern(sv);
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_atom_resolve(const DongView* view,
                                      DongAtomId atom,
                                      DongStringView* out_text) {
    if (!view || !out_text) return DONG_RESULT_ERR_INVALID_ARG;
    const std::string_view sv = view->impl.atoms().resolve(atom);
    if (atom == DONG_ATOM_INVALID || sv.empty()) return DONG_RESULT_ERR_NOT_FOUND;
    *out_text = fromSv(sv);
    return DONG_RESULT_OK;
}

// ============================================================================
// 1. DOM tree operations
// ============================================================================

DONG_API DongResult dong_dom_get_document(const DongView* view, DongNodeHandle* out_node) {
    if (!view || !out_node) return DONG_RESULT_ERR_INVALID_ARG;
    *out_node = view->impl.documentHandle();
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_dom_get_root(const DongView* view, DongNodeHandle* out_node) {
    if (!view || !out_node) return DONG_RESULT_ERR_INVALID_ARG;
    *out_node = view->impl.rootHandle();
    return DONG_RESULT_OK;
}

DONG_API DongBool dong_dom_is_alive(const DongView* view, DongNodeHandle node) {
    if (!view) return DONG_FALSE;
    return view->impl.arena().isAlive(node) ? DONG_TRUE : DONG_FALSE;
}

DONG_API DongResult dong_dom_get_node_kind(const DongView* view,
                                           DongNodeHandle node,
                                           DongNodeKind* out_kind) {
    if (!view || !out_kind) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult vr = view->impl.arena().validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    *out_kind = view->impl.arena().nodeKind(node);
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_dom_create_element(DongView* view,
                                            DongAtomId tag_atom,
                                            DongNodeHandle* out_node) {
    if (!view || !out_node || tag_atom == DONG_ATOM_INVALID) return DONG_RESULT_ERR_INVALID_ARG;
    *out_node = view->impl.arena().createElement(tag_atom);
    if (out_node->index != 0) view->impl.clearNodeCaches(out_node->index);
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_dom_create_text(DongView* view,
                                         DongStringView text,
                                         DongNodeHandle* out_node) {
    if (!view || !out_node) return DONG_RESULT_ERR_INVALID_ARG;
    std::string_view sv;
    if (!toSv(text, &sv)) return DONG_RESULT_ERR_INVALID_ARG;
    *out_node = view->impl.arena().createText(sv);
    if (out_node->index != 0) view->impl.clearNodeCaches(out_node->index);
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_dom_destroy_node(DongView* view, DongNodeHandle node) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    const DongNodeHandle doc = view->impl.documentHandle();
    if (node.index == doc.index && node.generation == doc.generation) {
        return DONG_RESULT_ERR_INVALID_ARG;
    }
    const DongResult r = view->impl.arena().destroyNode(node);
    if (r == DONG_RESULT_OK) {
        view->impl.clearNodeCaches(node.index);
        view->impl.markStylesDirty();
    }
    return r;
}

DONG_API DongResult dong_dom_set_text(DongView* view,
                                      DongNodeHandle node,
                                      DongStringView text) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    std::string_view sv;
    if (!toSv(text, &sv)) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult r = view->impl.arena().setText(node, sv);
    if (r == DONG_RESULT_OK) view->impl.markLayoutDirty();
    return r;
}

DONG_API DongResult dong_dom_get_text(const DongView* view,
                                      DongNodeHandle node,
                                      DongStringView* out_text) {
    if (!view || !out_text) return DONG_RESULT_ERR_INVALID_ARG;
    std::string_view sv;
    const DongResult r = view->impl.arena().getText(node, &sv);
    if (r == DONG_RESULT_OK) *out_text = fromSv(sv);
    return r;
}

DONG_API DongResult dong_dom_set_attr(DongView* view,
                                      DongNodeHandle node,
                                      DongAtomId name_atom,
                                      DongStringView value) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    std::string_view sv;
    if (!toSv(value, &sv)) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult r = view->impl.arena().setAttr(node, name_atom, sv);
    if (r == DONG_RESULT_OK) {
        view->impl.syncElementAttrSideEffects(node, name_atom, sv, false);
        view->impl.markStylesDirty();
    }
    return r;
}

DONG_API DongResult dong_dom_get_attr(const DongView* view,
                                      DongNodeHandle node,
                                      DongAtomId name_atom,
                                      DongStringView* out_value) {
    if (!view || !out_value) return DONG_RESULT_ERR_INVALID_ARG;
    std::string_view sv;
    const DongResult r = view->impl.arena().getAttr(node, name_atom, &sv);
    if (r == DONG_RESULT_OK) *out_value = fromSv(sv);
    return r;
}

DONG_API DongResult dong_dom_remove_attr(DongView* view,
                                         DongNodeHandle node,
                                         DongAtomId name_atom) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult r = view->impl.arena().removeAttr(node, name_atom);
    if (r == DONG_RESULT_OK) {
        view->impl.syncElementAttrSideEffects(node, name_atom, {}, true);
        view->impl.markStylesDirty();
    }
    return r;
}

DONG_API DongResult dong_dom_append_child(DongView* view,
                                          DongNodeHandle parent,
                                          DongNodeHandle child) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult r = view->impl.arena().appendChild(parent, child);
    if (r == DONG_RESULT_OK) view->impl.markStylesDirty();
    return r;
}

DONG_API DongResult dong_dom_insert_before(DongView* view,
                                           DongNodeHandle parent,
                                           DongNodeHandle child,
                                           DongNodeHandle ref_child) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult r = view->impl.arena().insertBefore(parent, child, ref_child);
    if (r == DONG_RESULT_OK) view->impl.markStylesDirty();
    return r;
}

DONG_API DongResult dong_dom_remove(DongView* view, DongNodeHandle node) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult r = view->impl.arena().remove(node);
    if (r == DONG_RESULT_OK) view->impl.markStylesDirty();
    return r;
}

DONG_API DongResult dong_dom_clear_children(DongView* view, DongNodeHandle parent) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    auto& arena = view->impl.arena();
    bool had_pseudo = false;
    for (DongNodeHandle c = arena.firstChild(parent); arena.isAlive(c); c = arena.nextSibling(c)) {
        if (arena.nodeKind(c) == DONG_NODE_PSEUDO_ELEMENT) {
            had_pseudo = true;
            break;
        }
    }
    const DongResult r = arena.clearChildren(parent);
    if (r == DONG_RESULT_OK) {
        if (had_pseudo) {
            (void)arena.markDirty(parent, dong::dom::kNodeFlagDirtyStyle);
        }
        view->impl.markStylesDirty();
    }
    return r;
}

DONG_API DongResult dong_dom_get_parent(const DongView* view,
                                        DongNodeHandle node,
                                        DongNodeHandle* out_parent) {
    if (!view || !out_parent) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult vr = view->impl.arena().validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    *out_parent = view->impl.arena().parent(node);
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_dom_get_first_child(const DongView* view,
                                             DongNodeHandle node,
                                             DongNodeHandle* out_child) {
    if (!view || !out_child) return DONG_RESULT_ERR_INVALID_ARG;
    const auto& arena = view->impl.arena();
    const DongResult vr = arena.validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    DongNodeHandle cur = arena.firstChild(node);
    while (arena.isAlive(cur) && arena.nodeKind(cur) == DONG_NODE_PSEUDO_ELEMENT) {
        cur = arena.nextSibling(cur);
    }
    *out_child = cur;
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_dom_get_last_child(const DongView* view,
                                            DongNodeHandle node,
                                            DongNodeHandle* out_child) {
    if (!view || !out_child) return DONG_RESULT_ERR_INVALID_ARG;
    const auto& arena = view->impl.arena();
    const DongResult vr = arena.validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    DongNodeHandle cur = arena.lastChild(node);
    while (arena.isAlive(cur) && arena.nodeKind(cur) == DONG_NODE_PSEUDO_ELEMENT) {
        cur = arena.prevSibling(cur);
    }
    *out_child = cur;
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_dom_get_prev_sibling(const DongView* view,
                                              DongNodeHandle node,
                                              DongNodeHandle* out_sibling) {
    if (!view || !out_sibling) return DONG_RESULT_ERR_INVALID_ARG;
    const auto& arena = view->impl.arena();
    const DongResult vr = arena.validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    DongNodeHandle cur = arena.prevSibling(node);
    while (arena.isAlive(cur) && arena.nodeKind(cur) == DONG_NODE_PSEUDO_ELEMENT) {
        cur = arena.prevSibling(cur);
    }
    *out_sibling = cur;
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_dom_get_next_sibling(const DongView* view,
                                              DongNodeHandle node,
                                              DongNodeHandle* out_sibling) {
    if (!view || !out_sibling) return DONG_RESULT_ERR_INVALID_ARG;
    const auto& arena = view->impl.arena();
    const DongResult vr = arena.validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    DongNodeHandle cur = arena.nextSibling(node);
    while (arena.isAlive(cur) && arena.nodeKind(cur) == DONG_NODE_PSEUDO_ELEMENT) {
        cur = arena.nextSibling(cur);
    }
    *out_sibling = cur;
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_dom_query_id(const DongView* view,
                                      DongAtomId id_atom,
                                      DongNodeHandle* out_node) {
    if (!view || !out_node) return DONG_RESULT_ERR_INVALID_ARG;
    const DongNodeHandle h = view->impl.arena().queryId(id_atom);
    if (!view->impl.arena().isAlive(h)) return DONG_RESULT_ERR_NOT_FOUND;
    *out_node = h;
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_dom_query_id_str(const DongView* view,
                                          DongStringView id_utf8,
                                          DongNodeHandle* out_node) {
    if (!view || !out_node) return DONG_RESULT_ERR_INVALID_ARG;
    std::string_view sv;
    if (!toSv(id_utf8, &sv)) return DONG_RESULT_ERR_INVALID_ARG;
    const DongNodeHandle h = view->impl.arena().queryId(sv);
    if (!view->impl.arena().isAlive(h)) return DONG_RESULT_ERR_NOT_FOUND;
    *out_node = h;
    return DONG_RESULT_OK;
}

// ============================================================================
// 2. Typed style fast-paths
// ============================================================================

DONG_API DongResult dong_style_set_px(DongView* view,
                                      DongNodeHandle node,
                                      DongPropertyId prop_id,
                                      float value_px) {
    if (!view || !std::isfinite(value_px)) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.setInlineStyleDecl(
        node, prop_id, makeLengthDecl(prop_id, value_px, dong::dom::LengthUnit::Px));
}

DONG_API DongResult dong_style_set_percent(DongView* view,
                                           DongNodeHandle node,
                                           DongPropertyId prop_id,
                                           float value_percent) {
    if (!view || !std::isfinite(value_percent)) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.setInlineStyleDecl(
        node, prop_id, makeLengthDecl(prop_id, value_percent, dong::dom::LengthUnit::Percent));
}

DONG_API DongResult dong_style_set_f32(DongView* view,
                                       DongNodeHandle node,
                                       DongPropertyId prop_id,
                                       float value) {
    if (!view || !std::isfinite(value)) return DONG_RESULT_ERR_INVALID_ARG;
    dong::dom::CSSDeclaration d{};
    d.prop_id = prop_id;
    d.value_kind = dong::dom::DeclValueKind::Float;
    d.v.f32 = value;
    return view->impl.setInlineStyleDecl(node, prop_id, d);
}

DONG_API DongResult dong_style_set_i32(DongView* view,
                                       DongNodeHandle node,
                                       DongPropertyId prop_id,
                                       int32_t value) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    dong::dom::CSSDeclaration d{};
    d.prop_id = prop_id;
    d.value_kind = dong::dom::DeclValueKind::Int;
    d.v.i32 = value;
    return view->impl.setInlineStyleDecl(node, prop_id, d);
}

DONG_API DongResult dong_style_set_color_rgba8(DongView* view,
                                               DongNodeHandle node,
                                               DongPropertyId prop_id,
                                               DongColorRgba8 rgba8) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    dong::dom::CSSDeclaration d{};
    d.prop_id = prop_id;
    d.value_kind = dong::dom::DeclValueKind::ColorRgba8;
    d.v.rgba8 = rgba8;
    return view->impl.setInlineStyleDecl(node, prop_id, d);
}

DONG_API DongResult dong_style_set_enum(DongView* view,
                                        DongNodeHandle node,
                                        DongPropertyId prop_id,
                                        uint16_t enum_value) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    dong::dom::CSSDeclaration d{};
    d.prop_id = prop_id;
    d.value_kind = dong::dom::DeclValueKind::Enum;
    d.v.enum_val = enum_value;
    return view->impl.setInlineStyleDecl(node, prop_id, d);
}

DONG_API DongResult dong_style_set_auto(DongView* view,
                                        DongNodeHandle node,
                                        DongPropertyId prop_id) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.setInlineStyleDecl(
        node, prop_id, makeLengthDecl(prop_id, 0.0f, dong::dom::LengthUnit::Auto));
}

DONG_API DongResult dong_style_unset(DongView* view,
                                     DongNodeHandle node,
                                     DongPropertyId prop_id) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.unsetInlineStyle(node, prop_id);
}

DONG_API DongResult dong_style_set_class_atoms(DongView* view,
                                               DongNodeHandle node,
                                               DongReadSpan_AtomId class_atoms) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    if (class_atoms.len > 0 && !class_atoms.ptr) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult r = view->impl.arena().setClasses(
        node, std::span<const DongAtomId>(class_atoms.ptr, class_atoms.len));
    if (r == DONG_RESULT_OK) view->impl.markStylesDirty();
    return r;
}

DONG_API DongResult dong_style_add_class_atom(DongView* view,
                                              DongNodeHandle node,
                                              DongAtomId class_atom) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult r = view->impl.arena().addClass(node, class_atom);
    if (r == DONG_RESULT_OK) view->impl.markStylesDirty();
    return r;
}

DONG_API DongResult dong_style_remove_class_atom(DongView* view,
                                                 DongNodeHandle node,
                                                 DongAtomId class_atom) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult r = view->impl.arena().removeClass(node, class_atom);
    if (r == DONG_RESULT_OK) view->impl.markStylesDirty();
    return r;
}

DONG_API DongResult dong_style_set_raw_value(DongView* view,
                                             DongNodeHandle node,
                                             DongPropertyId prop_id,
                                             DongStringView css_value) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    std::string_view sv;
    if (!toSv(css_value, &sv)) return DONG_RESULT_ERR_INVALID_ARG;
    dong::dom::CSSDeclaration d{};
    d.prop_id = prop_id;
    d.value_kind = dong::dom::DeclValueKind::RawString;
    return view->impl.setInlineStyleDecl(node, prop_id, d, sv);
}

// ============================================================================
// 3. Batch DOM mutation command buffer
// ============================================================================

DONG_API DongResult dong_dom_apply_mutations(DongView* view,
                                             const DongDomMutationBatch* batch,
                                             uint32_t* out_failed_index) {
    if (!view || !batch) return DONG_RESULT_ERR_INVALID_ARG;
    if (batch->mutations.len > 0 && !batch->mutations.ptr) return DONG_RESULT_ERR_INVALID_ARG;
    if (batch->out_handles.len > 0 && !batch->out_handles.ptr) return DONG_RESULT_ERR_INVALID_ARG;

    std::vector<uint8_t> written_temp(batch->out_handles.len, 0u);

    for (size_t i = 0; i < batch->mutations.len; ++i) {
        const DongDomMutation& m = batch->mutations.ptr[i];
        DongResult r = DONG_RESULT_OK;

        DongNodeHandle target = DONG_NODE_HANDLE_INVALID;
        DongNodeHandle node = DONG_NODE_HANDLE_INVALID;
        const bool is_create = (m.op == DONG_MUT_CREATE_ELEMENT || m.op == DONG_MUT_CREATE_TEXT);
        if (!resolveBatchHandle(m.target, batch->out_handles, written_temp, &target)) {
            r = DONG_RESULT_ERR_INVALID_HANDLE;
        } else if (!is_create && !resolveBatchHandle(m.node, batch->out_handles, written_temp, &node)) {
            r = DONG_RESULT_ERR_INVALID_HANDLE;
        }

        if (r == DONG_RESULT_OK) {
            switch (m.op) {
            case DONG_MUT_NOP:
                break;
            case DONG_MUT_CREATE_ELEMENT: {
                DongNodeHandle created = DONG_NODE_HANDLE_INVALID;
                r = dong_dom_create_element(view, m.atom, &created);
                const bool has_parent = (m.target.index != 0 || m.target.generation != 0);
                if (r == DONG_RESULT_OK && has_parent) {
                    r = dong_dom_append_child(view, target, created);
                }
                if (r == DONG_RESULT_OK && m.node.generation == DONG_NODE_HANDLE_TEMP_GEN) {
                    if (!batch->out_handles.ptr || m.node.index >= batch->out_handles.len) {
                        r = DONG_RESULT_ERR_OUT_OF_BOUNDS;
                    } else {
                        batch->out_handles.ptr[m.node.index] = created;
                        written_temp[m.node.index] = 1u;
                    }
                }
                if (r != DONG_RESULT_OK && created.index != 0) {
                    (void)dong_dom_destroy_node(view, created);
                }
                break;
            }
            case DONG_MUT_CREATE_TEXT: {
                std::string_view sv;
                if (!sliceBytes(batch->string_data, m.payload.slice, &sv)) {
                    r = DONG_RESULT_ERR_OUT_OF_BOUNDS;
                    break;
                }
                DongNodeHandle created = DONG_NODE_HANDLE_INVALID;
                r = dong_dom_create_text(view, fromSv(sv), &created);
                const bool has_parent = (m.target.index != 0 || m.target.generation != 0);
                if (r == DONG_RESULT_OK && has_parent) {
                    r = dong_dom_append_child(view, target, created);
                }
                if (r == DONG_RESULT_OK && m.node.generation == DONG_NODE_HANDLE_TEMP_GEN) {
                    if (!batch->out_handles.ptr || m.node.index >= batch->out_handles.len) {
                        r = DONG_RESULT_ERR_OUT_OF_BOUNDS;
                    } else {
                        batch->out_handles.ptr[m.node.index] = created;
                        written_temp[m.node.index] = 1u;
                    }
                }
                if (r != DONG_RESULT_OK && created.index != 0) {
                    (void)dong_dom_destroy_node(view, created);
                }
                break;
            }
            case DONG_MUT_DESTROY_NODE:
                r = dong_dom_destroy_node(view, target);
                break;
            case DONG_MUT_SET_TEXT: {
                std::string_view sv;
                if (!sliceBytes(batch->string_data, m.payload.slice, &sv)) {
                    r = DONG_RESULT_ERR_OUT_OF_BOUNDS;
                    break;
                }
                r = dong_dom_set_text(view, target, fromSv(sv));
                break;
            }
            case DONG_MUT_SET_ATTR: {
                std::string_view sv;
                if (!sliceBytes(batch->string_data, m.payload.slice, &sv)) {
                    r = DONG_RESULT_ERR_OUT_OF_BOUNDS;
                    break;
                }
                r = dong_dom_set_attr(view, target, m.atom, fromSv(sv));
                break;
            }
            case DONG_MUT_REMOVE_ATTR:
                r = dong_dom_remove_attr(view, target, m.atom);
                break;
            case DONG_MUT_APPEND_CHILD:
                r = dong_dom_append_child(view, target, node);
                break;
            case DONG_MUT_INSERT_BEFORE: {
                DongNodeHandle ref = DONG_NODE_HANDLE_INVALID;
                if (!resolveBatchHandle(m.payload.handle, batch->out_handles, written_temp, &ref)) {
                    r = DONG_RESULT_ERR_INVALID_HANDLE;
                } else {
                    r = dong_dom_insert_before(view, target, node, ref);
                }
                break;
            }
            case DONG_MUT_REMOVE:
                r = dong_dom_remove(view, target);
                break;
            case DONG_MUT_CLEAR_CHILDREN:
                r = dong_dom_clear_children(view, target);
                break;
            case DONG_MUT_SET_ELEMENT_TEXT: {
                std::string_view sv;
                if (!sliceBytes(batch->string_data, m.payload.slice, &sv)) {
                    r = DONG_RESULT_ERR_OUT_OF_BOUNDS;
                    break;
                }
                r = view->impl.setElementTextContent(target, sv);
                break;
            }
            case DONG_MUT_SET_VALUE: {
                std::string_view sv;
                if (!sliceBytes(batch->string_data, m.payload.slice, &sv)) {
                    r = DONG_RESULT_ERR_OUT_OF_BOUNDS;
                    break;
                }
                r = view->impl.arena().setAttr(
                    target, static_cast<DongAtomId>(dong::dom::BuiltinAtom::Value), sv);
                if (r == DONG_RESULT_OK) {
                    view->impl.markLayoutDirty();
                }
                break;
            }
            case DONG_MUT_SET_INNER_HTML: {
                std::string_view sv;
                if (!sliceBytes(batch->string_data, m.payload.slice, &sv)) {
                    r = DONG_RESULT_ERR_OUT_OF_BOUNDS;
                    break;
                }
                r = view->impl.setInnerHtml(target, sv);
                break;
            }
            case DONG_MUT_SET_BOOL_STATE: {
                const bool enabled = (m.payload.u32 != 0u);
                if (m.atom == DONG_BOOL_STATE_CHECKED) {
                    r = view->impl.arena().setStateFlag(target, dong::dom::kElemStateChecked, enabled);
                } else if (m.atom == DONG_BOOL_STATE_DISABLED) {
                    r = view->impl.arena().setStateFlag(target, dong::dom::kElemStateDisabled, enabled);
                } else {
                    r = DONG_RESULT_ERR_INVALID_ARG;
                }
                if (r == DONG_RESULT_OK) {
                    view->impl.markStylesDirty();
                }
                break;
            }
            case DONG_MUT_DOM_ACTION: {
                const DongResult vr = view->impl.arena().validateHandle(target);
                if (vr != DONG_RESULT_OK) {
                    r = vr;
                    break;
                }
                switch (m.atom) {
                case DONG_DOM_ACTION_FOCUS:
                    r = view->impl.setFocus(target);
                    break;
                case DONG_DOM_ACTION_BLUR:
                    if (view->impl.focusedNode().index == target.index &&
                        view->impl.focusedNode().generation == target.generation) {
                        r = view->impl.setFocus(DONG_NODE_HANDLE_INVALID);
                    }
                    break;
                case DONG_DOM_ACTION_CLICK: {
                    DongUiEvent ev{};
                    ev.kind = DONG_EVT_CLICK;
                    ev.target = target;
                    ev.flags = DONG_EVT_FLAG_BUBBLES | DONG_EVT_FLAG_CANCELABLE;
                    r = view->impl.dispatchEvent(ev, nullptr);
                    break;
                }
                case DONG_DOM_ACTION_DIALOG_SHOW:
                    r = view->impl.arena().setStateFlag(target, dong::dom::kElemStateOpen, true);
                    if (r == DONG_RESULT_OK) view->impl.markStylesDirty();
                    break;
                case DONG_DOM_ACTION_DIALOG_SHOW_MODAL:
                    r = view->impl.arena().setStateFlag(target, dong::dom::kElemStateOpen, true);
                    if (r == DONG_RESULT_OK) {
                        r = view->impl.setModalDialog(target);
                        view->impl.markStylesDirty();
                    }
                    break;
                case DONG_DOM_ACTION_DIALOG_CLOSE:
                    r = view->impl.arena().setStateFlag(target, dong::dom::kElemStateOpen, false);
                    if (view->impl.modalDialog().index == target.index &&
                        view->impl.modalDialog().generation == target.generation) {
                        (void)view->impl.setModalDialog(DONG_NODE_HANDLE_INVALID);
                    }
                    if (r == DONG_RESULT_OK) view->impl.markStylesDirty();
                    break;
                default:
                    r = DONG_RESULT_ERR_INVALID_ARG;
                    break;
                }
                break;
            }
            case DONG_MUT_STYLE_SET_PX:
                r = dong_style_set_px(view, target, m.prop_id, m.payload.f32);
                break;
            case DONG_MUT_STYLE_SET_PERCENT:
                r = dong_style_set_percent(view, target, m.prop_id, m.payload.f32);
                break;
            case DONG_MUT_STYLE_SET_F32:
                r = dong_style_set_f32(view, target, m.prop_id, m.payload.f32);
                break;
            case DONG_MUT_STYLE_SET_I32:
                r = dong_style_set_i32(view, target, m.prop_id, m.payload.i32);
                break;
            case DONG_MUT_STYLE_SET_COLOR_RGBA8:
                r = dong_style_set_color_rgba8(view, target, m.prop_id, m.payload.u32);
                break;
            case DONG_MUT_STYLE_SET_ENUM:
                if (m.payload.u32 > 0xFFFFu) {
                    r = DONG_RESULT_ERR_INVALID_ARG;
                } else {
                    r = dong_style_set_enum(view, target, m.prop_id, static_cast<uint16_t>(m.payload.u32));
                }
                break;
            case DONG_MUT_STYLE_SET_AUTO:
                r = dong_style_set_auto(view, target, m.prop_id);
                break;
            case DONG_MUT_STYLE_UNSET:
                r = dong_style_unset(view, target, m.prop_id);
                break;
            case DONG_MUT_STYLE_SET_CLASS_ATOMS: {
                std::span<const DongAtomId> atoms;
                if (!sliceAtoms(batch->atom_data, m.payload.slice, &atoms)) {
                    r = DONG_RESULT_ERR_OUT_OF_BOUNDS;
                    break;
                }
                r = dong_style_set_class_atoms(view, target, DongReadSpan_AtomId{atoms.data(), atoms.size()});
                break;
            }
            case DONG_MUT_STYLE_ADD_CLASS_ATOM:
                r = dong_style_add_class_atom(view, target, m.atom);
                break;
            case DONG_MUT_STYLE_REMOVE_CLASS_ATOM:
                r = dong_style_remove_class_atom(view, target, m.atom);
                break;
            case DONG_MUT_STYLE_TOGGLE_CLASS_ATOM: {
                const DongResult vr = view->impl.arena().validateHandle(target);
                if (vr != DONG_RESULT_OK) {
                    r = vr;
                    break;
                }
                if (view->impl.arena().hasClass(target, m.atom)) {
                    r = dong_style_remove_class_atom(view, target, m.atom);
                } else {
                    r = dong_style_add_class_atom(view, target, m.atom);
                }
                break;
            }
            case DONG_MUT_SET_SCROLL: {
                const DongResult vr = view->impl.arena().validateHandle(target);
                if (vr != DONG_RESULT_OK) {
                    r = vr;
                    break;
                }
                view->impl.setScrollOffset(target.index, m.payload.f32x2[1], m.payload.f32x2[0]);
                break;
            }
            case DONG_MUT_STYLE_SET_RAW_VALUE: {
                std::string_view sv;
                if (!sliceBytes(batch->string_data, m.payload.slice, &sv)) {
                    r = DONG_RESULT_ERR_OUT_OF_BOUNDS;
                    break;
                }
                r = dong_style_set_raw_value(view, target, m.prop_id, fromSv(sv));
                break;
            }
            default:
                r = DONG_RESULT_ERR_INVALID_ARG;
                break;
            }
        }

        if (r != DONG_RESULT_OK) {
            if (out_failed_index) *out_failed_index = static_cast<uint32_t>(i);
            return r;
        }
    }
    return DONG_RESULT_OK;
}

// ============================================================================
// 4. Flat UI events
// ============================================================================

DONG_API DongResult dong_event_set_callback(DongView* view,
                                            DongUiEventCallback callback,
                                            void* user_data) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.setEventCallback(callback, user_data);
}

DONG_API DongResult dong_event_listen(DongView* view,
                                      DongNodeHandle node,
                                      DongUiEventKind kind,
                                      uint8_t phase_mask,
                                      uint64_t* out_listener_id) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.addEventListener(node, kind, phase_mask, out_listener_id);
}

DONG_API DongResult dong_event_unlisten(DongView* view,
                                        DongNodeHandle node,
                                        uint64_t listener_id) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult vr = view->impl.arena().validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    return view->impl.removeEventListener(node, listener_id);
}

DONG_API DongResult dong_event_poll(DongView* view,
                                    DongSpan_UiEvent out_events,
                                    uint32_t* out_count) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.pollEvents(out_events, out_count);
}

DONG_API DongResult dong_event_dispatch(DongView* view,
                                        const DongUiEvent* event,
                                        uint8_t* out_action_flags) {
    if (!view || !event) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.dispatchEvent(*event, out_action_flags);
}

// ============================================================================
// 5a. SceneGraph fast-path
// ============================================================================

DONG_API DongResult dong_scene_create_node(DongView* view,
                                           DongSceneNodeHandle parent,
                                           DongSceneNodeHandle* out_node) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.sceneCreateNode(parent, out_node);
}

DONG_API DongResult dong_scene_destroy_node(DongView* view, DongSceneNodeHandle node) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.sceneDestroyNode(node);
}

DONG_API DongResult dong_scene_clear(DongView* view) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    view->impl.sceneClear();
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_scene_find_by_name(const DongView* view,
                                            DongStringView name,
                                            DongSceneNodeHandle* out_node) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    std::string_view sv;
    if (!toSv(name, &sv)) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.sceneFindByName(sv, out_node);
}

DONG_API DongResult dong_scene_set_f32(DongView* view,
                                       DongSceneNodeHandle node,
                                       DongScenePropId prop_id,
                                       float value) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.sceneSetF32(node, prop_id, value);
}

DONG_API DongResult dong_scene_set_color(DongView* view,
                                         DongSceneNodeHandle node,
                                         DongScenePropId prop_id,
                                         DongColorRgba8 rgba8) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.sceneSetColor(node, prop_id, rgba8);
}

DONG_API DongResult dong_scene_set_text(DongView* view,
                                        DongSceneNodeHandle node,
                                        DongScenePropId prop_id,
                                        DongStringView text) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    std::string_view sv;
    if (!toSv(text, &sv)) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.sceneSetText(node, prop_id, sv);
}

DONG_API DongResult dong_scene_set_bool(DongView* view,
                                        DongSceneNodeHandle node,
                                        DongScenePropId prop_id,
                                        DongBool value) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.sceneSetBool(node, prop_id, value);
}

// ============================================================================
// 5b. DirectDraw fast-path
// ============================================================================

DONG_API DongResult dong_direct_draw_clear(DongView* view) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    view->impl.directDrawClear();
    return DONG_RESULT_OK;
}

DONG_API DongResult dong_direct_draw_quads(DongView* view,
                                           DongReadSpan_QuadInstance quads) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.directDrawQuads(0, 0, quads);
}

DONG_API DongResult dong_direct_draw_quads_layered(DongView* view,
                                                   int32_t layer_z,
                                                   uint32_t clip_id,
                                                   DongReadSpan_QuadInstance quads) {
    if (!view) return DONG_RESULT_ERR_INVALID_ARG;
    return view->impl.directDrawQuads(layer_z, clip_id, quads);
}

} // extern "C"
