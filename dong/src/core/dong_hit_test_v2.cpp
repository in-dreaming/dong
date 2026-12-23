#include "dong_runtime_v2.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace dong::core {

namespace {

inline bool isScrollContainerStyle(const dom::ComputedStyleCore& st) noexcept {
    return st.overflow_x == DONG_OVERFLOW_SCROLL || st.overflow_x == DONG_OVERFLOW_AUTO ||
           st.overflow_y == DONG_OVERFLOW_SCROLL || st.overflow_y == DONG_OVERFLOW_AUTO;
}

inline bool clipsOverflowStyle(const dom::ComputedStyleCore& st) noexcept {
    return st.overflow_x != DONG_OVERFLOW_VISIBLE || st.overflow_y != DONG_OVERFLOW_VISIBLE;
}

inline bool hitHasAnyTransform(const dom::ComputedStyleCore& st) noexcept {
    if (st.hasDefaultRare()) return false;
    const auto& r = st.rare();
    return std::fabs(r.transform_matrix[0] - 1.0f) > 1e-4f ||
           std::fabs(r.transform_matrix[1]) > 1e-4f ||
           std::fabs(r.transform_matrix[2]) > 1e-4f ||
           std::fabs(r.transform_matrix[3] - 1.0f) > 1e-4f ||
           std::fabs(r.transform_matrix[4]) > 1e-4f ||
           std::fabs(r.transform_matrix[5]) > 1e-4f ||
           std::fabs(r.transform_e_pct[0]) > 1e-4f ||
           std::fabs(r.transform_e_pct[1]) > 1e-4f ||
           std::fabs(r.transform_f_pct[0]) > 1e-4f ||
           std::fabs(r.transform_f_pct[1]) > 1e-4f ||
           std::fabs(r.transform_tx) > 1e-4f ||
           std::fabs(r.transform_ty) > 1e-4f ||
           std::fabs(r.transform_sx - 1.0f) > 1e-4f ||
           std::fabs(r.transform_sy - 1.0f) > 1e-4f ||
           std::fabs(r.transform_rotate) > 1e-4f ||
           std::fabs(r.transform_skew_x) > 1e-4f ||
           std::fabs(r.transform_skew_y) > 1e-4f;
}

inline bool hitCreatesRealSC(const dom::ComputedStyleCore& st, bool is_root) noexcept {
    if (is_root) return true;
    if (st.position == DONG_POSITION_FIXED) return true;
    if (st.position != DONG_POSITION_STATIC && st.z_index != dom::ComputedStyleCore::kZIndexAuto) return true;
    if (st.opacity < 255) return true;
    if (hitHasAnyTransform(st)) return true;
    if ((st.flags & dom::kStyleFlagIsolation) != 0) return true;
    if (!st.hasDefaultRare()) {
        const auto& r = st.rare();
        if (!r.filters.empty() || !r.backdrop_filters.empty() || r.mix_blend_mode != DONG_BLEND_NORMAL) {
            return true;
        }
    }
    return false;
}

// Invert element's full 2D 3x2 affine transform around its origin (bx + ox, by + oy).
// Forward transform maps local offset u = (lx - cx, ly - cy) -> (cx + m[0]*u.x + m[2]*u.y + m[4], cy + m[1]*u.x + m[3]*u.y + m[5]).
inline bool inverseTransformHitPoint(const dom::ComputedStyleCore& st,
                                     float bx, float by, float bw, float bh,
                                     float px, float py,
                                     float& out_x, float& out_y) noexcept {
    if (st.hasDefaultRare() || !hitHasAnyTransform(st)) {
        out_x = px;
        out_y = py;
        return true;
    }
    const auto& r = st.rare();
    float m[6];
    r.evalTransformMatrix(bw, bh, m);

    const float ox = r.transform_origin_x_pct ? (r.transform_origin_x * 0.01f * bw) : r.transform_origin_x;
    const float oy = r.transform_origin_y_pct ? (r.transform_origin_y * 0.01f * bh) : r.transform_origin_y;
    const float cx = bx + ox;
    const float cy = by + oy;

    const float a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5];
    const float det = a * d - b * c;
    if (std::fabs(det) < 1e-6f) return false;

    const float dx = px - (cx + e);
    const float dy = py - (cy + f);
    const float inv = 1.0f / det;
    out_x = cx + (d * dx - c * dy) * inv;
    out_y = cy + (-b * dx + a * dy) * inv;
    return true;
}

} // namespace

bool DongViewV2::isRootAxisScrollable(bool vertical) const noexcept {
    if (!arena_.isAlive(root_)) return false;
    auto blocksOverflow = [vertical](const dom::ComputedStyleCore* st) noexcept -> bool {
        if (!st) return false;
        const uint8_t ov = vertical ? st->overflow_y : st->overflow_x;
        return ov == DONG_OVERFLOW_HIDDEN || ov == DONG_OVERFLOW_CLIP;
    };
    if (blocksOverflow(styleFor(root_))) return false;
    for (DongNodeHandle c = arena_.firstChild(root_); arena_.isAlive(c); c = arena_.nextSibling(c)) {
        const dom::ElementData* e = arena_.getElement(c);
        if (e && e->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Body)) {
            if (blocksOverflow(styleFor(c))) return false;
            break;
        }
    }
    return true;
}

bool DongViewV2::isNodeInert(uint32_t slot) const noexcept {
    const DongAtomId inert_atom = arena_.atoms().find("inert");
    if (inert_atom == DONG_ATOM_INVALID) return false;
    const DongNodeHandle h = arena_.handleBySlot(slot);
    std::string_view v;
    return arena_.isAlive(h) && arena_.getAttr(h, inert_atom, &v) == DONG_RESULT_OK;
}

bool DongViewV2::isSubtreeInertOrHidden(DongNodeHandle node) const noexcept {
    const DongAtomId inert_atom = arena_.atoms().find("inert");
    const DongAtomId hidden_atom = static_cast<DongAtomId>(dom::BuiltinAtom::Hidden);
    for (DongNodeHandle cur = node; arena_.isAlive(cur); cur = arena_.parent(cur)) {
        if (arena_.nodeKind(cur) != DONG_NODE_ELEMENT) continue;
        std::string_view v;
        if (inert_atom != DONG_ATOM_INVALID && arena_.getAttr(cur, inert_atom, &v) == DONG_RESULT_OK) {
            return true;
        }
        if (arena_.getAttr(cur, hidden_atom, &v) == DONG_RESULT_OK) {
            return true;
        }
        if (const dom::ComputedStyleCore* st = styleFor(cur)) {
            if (st->display == DONG_DISPLAY_NONE) return true;
        }
    }
    return false;
}

DongNodeHandle DongViewV2::hitTestInFlowChildren(uint32_t parent_slot,
                                                 float test_x,
                                                 float test_y,
                                                 float raw_vp_x,
                                                 float raw_vp_y,
                                                 float inherited_tx,
                                                 float inherited_ty,
                                                 const HitRect& cb,
                                                 const HitScrollFrame& sf,
                                                 bool ignore_transparent_root) const noexcept {
    const dom::NodeHeader* ph = arena_.headerBySlot(parent_slot);
    if (!ph) return DONG_NODE_HANDLE_INVALID;
    std::vector<uint32_t> rev;
    for (uint32_t c = ph->first_child; c != 0; ) {
        const dom::NodeHeader* ch = arena_.headerBySlot(c);
        rev.push_back(c);
        c = ch ? ch->next_sibling : 0;
    }
    std::reverse(rev.begin(), rev.end());

    for (uint32_t slot : rev) {
        const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
        if (!hdr || (hdr->kind != DONG_NODE_ELEMENT && hdr->kind != DONG_NODE_PSEUDO_ELEMENT)) continue;
        if (isNodeInert(slot)) continue;
        if (slot >= has_style_.size() || !has_style_[slot]) continue;
        const dom::ComputedStyleCore& st = styles_[slot];
        if (st.display == DONG_DISPLAY_NONE || st.opacity == 0 ||
            st.visibility != DONG_VISIBILITY_VISIBLE) continue;

        if (st.display == DONG_DISPLAY_CONTENTS) {
            const DongNodeHandle h = hitTestInFlowChildren(
                slot, test_x, test_y, raw_vp_x, raw_vp_y,
                inherited_tx, inherited_ty, cb, sf, ignore_transparent_root);
            if (h.index != 0) return h;
            continue;
        }
        // Stacking contexts and positioned elements are hit-tested in Appendix E reverse order.
        if (hitCreatesRealSC(st, false) || st.position != DONG_POSITION_STATIC) continue;
        if (slot >= abs_boxes_.size() || !abs_boxes_[slot].valid) continue;

        const AbsBox& box = abs_boxes_[slot];
        const float bx = box.x + inherited_tx;
        const float by = box.y + inherited_ty;
        const HitRect child_pad{
            bx + box.border[3],
            by + box.border[0],
            std::max(0.0f, box.w - box.border[3] - box.border[1]),
            std::max(0.0f, box.h - box.border[0] - box.border[2]),
        };

        bool allow_children = true;
        if (clipsOverflowStyle(st)) {
            if (test_x < child_pad.x || test_x >= child_pad.x + child_pad.w ||
                test_y < child_pad.y || test_y >= child_pad.y + child_pad.h) {
                allow_children = false;
            }
        }
        if (allow_children) {
            float cx = test_x, cy = test_y;
            HitScrollFrame child_sf = sf;
            if (isScrollContainerStyle(st)) {
                cx += box.scroll_x;
                cy += box.scroll_y;
                child_sf.viewport = child_pad;
                child_sf.scroll_x = box.scroll_x;
                child_sf.scroll_y = box.scroll_y;
            }
            const DongNodeHandle h = hitTestInFlowChildren(
                slot, cx, cy, raw_vp_x, raw_vp_y,
                inherited_tx, inherited_ty, child_pad, child_sf, ignore_transparent_root);
            if (h.index != 0) return h;
        }

        if (st.pointer_events != DONG_POINTER_EVENTS_NONE &&
            test_x >= bx && test_x < bx + box.w && test_y >= by && test_y < by + box.h) {
            const DongNodeHandle cand = arena_.handleBySlot(slot);
            if (ignore_transparent_root) {
                const dom::ElementData* elem = arena_.elementBySlot(slot);
                if (elem && (elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Html) ||
                             elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Body))) {
                    const bool has_bg = !st.background_color.isTransparent();
                    const bool has_grad = !st.hasDefaultRare() && !st.rare().gradient_stops.empty();
                    const bool has_img = !st.hasDefaultRare() && st.rare().background_image != DONG_ATOM_INVALID;
                    bool has_border = false;
                    for (int s = 0; s < 4; ++s) {
                        const uint8_t bs = st.borderStyle(s);
                        if (st.borderWidthPx(s) > 0.0f &&
                            bs != DONG_BORDER_STYLE_NONE && bs != DONG_BORDER_STYLE_HIDDEN &&
                            bs != DONG_BORDER_STYLE_UNSET) {
                            has_border = true;
                            break;
                        }
                    }
                    if (!has_bg && !has_grad && !has_img && !has_border) continue;
                }
            }
            return cand;
        }
    }
    return DONG_NODE_HANDLE_INVALID;
}

DongNodeHandle DongViewV2::hitTestStackingContext(uint32_t slot,
                                                  float test_x,
                                                  float test_y,
                                                  float raw_vp_x,
                                                  float raw_vp_y,
                                                  float inherited_tx,
                                                  float inherited_ty,
                                                  const HitRect& cb,
                                                  const HitScrollFrame& sf,
                                                  bool is_root_sc,
                                                  bool is_real_sc,
                                                  bool has_transformed_ancestor,
                                                  bool ignore_transparent_root) const noexcept {
    const dom::NodeHeader* hdr = arena_.headerBySlot(slot);
    if (!hdr || (hdr->kind != DONG_NODE_ELEMENT && hdr->kind != DONG_NODE_PSEUDO_ELEMENT)) {
        return DONG_NODE_HANDLE_INVALID;
    }
    if (isNodeInert(slot)) return DONG_NODE_HANDLE_INVALID;
    if (slot >= has_style_.size() || !has_style_[slot]) return DONG_NODE_HANDLE_INVALID;
    const dom::ComputedStyleCore& st = styles_[slot];
    if (st.display == DONG_DISPLAY_NONE || st.opacity == 0 ||
        st.visibility != DONG_VISIBILITY_VISIBLE) {
        return DONG_NODE_HANDLE_INVALID;
    }
    if (slot >= abs_boxes_.size() || !abs_boxes_[slot].valid) {
        return DONG_NODE_HANDLE_INVALID;
    }
    const AbsBox& box = abs_boxes_[slot];

    float sticky_dx = 0.0f, sticky_dy = 0.0f;
    if (st.position == DONG_POSITION_STICKY && !st.hasDefaultRare()) {
        const auto& rare = st.rare();
        const float el_x = box.x + inherited_tx;
        const float el_y = box.y + inherited_ty;
        const float vp_top = sf.viewport.y + sf.scroll_y;
        const float vp_bottom = vp_top + sf.viewport.h;
        const float vp_left = sf.viewport.x + sf.scroll_x;
        const float vp_right = vp_left + sf.viewport.w;
        auto resolveInset = [](dom::CompactLength len, float ref_sz) noexcept -> float {
            if (len.isPx()) return len.value();
            if (len.isPercent()) return (len.value() * 0.01f) * ref_sz;
            return 0.0f;
        };
        if (rare.inset[0].isPx() || rare.inset[0].isPercent()) {
            const float top_px = resolveInset(rare.inset[0], sf.viewport.h);
            const float max_dy = std::max(0.0f, (cb.y + cb.h) - (el_y + box.h));
            sticky_dy = std::clamp((vp_top + top_px) - el_y, 0.0f, max_dy);
        } else if (rare.inset[2].isPx() || rare.inset[2].isPercent()) {
            const float bot_px = resolveInset(rare.inset[2], sf.viewport.h);
            const float min_dy = std::min(0.0f, cb.y - el_y);
            sticky_dy = std::clamp(((vp_bottom - bot_px) - box.h) - el_y, min_dy, 0.0f);
        }
        if (rare.inset[3].isPx() || rare.inset[3].isPercent()) {
            const float left_px = resolveInset(rare.inset[3], sf.viewport.w);
            const float max_dx = std::max(0.0f, (cb.x + cb.w) - (el_x + box.w));
            sticky_dx = std::clamp((vp_left + left_px) - el_x, 0.0f, max_dx);
        } else if (rare.inset[1].isPx() || rare.inset[1].isPercent()) {
            const float right_px = resolveInset(rare.inset[1], sf.viewport.w);
            const float min_dx = std::min(0.0f, cb.x - el_x);
            sticky_dx = std::clamp(((vp_right - right_px) - box.w) - el_x, min_dx, 0.0f);
        }
    }

    const float total_tx = inherited_tx + sticky_dx;
    const float total_ty = inherited_ty + sticky_dy;
    const float bx = box.x + total_tx;
    const float by = box.y + total_ty;

    float local_x = test_x;
    float local_y = test_y;
    if (!inverseTransformHitPoint(st, bx, by, box.w, box.h, test_x, test_y, local_x, local_y)) {
        return DONG_NODE_HANDLE_INVALID;
    }
    const bool self_transformed = has_transformed_ancestor || hitHasAnyTransform(st);

    const HitRect child_pad{
        bx + box.border[3],
        by + box.border[0],
        std::max(0.0f, box.w - box.border[3] - box.border[1]),
        std::max(0.0f, box.h - box.border[0] - box.border[2]),
    };

    bool allow_children = true;
    if (clipsOverflowStyle(st)) {
        if (local_x < child_pad.x || local_x >= child_pad.x + child_pad.w ||
            local_y < child_pad.y || local_y >= child_pad.y + child_pad.h) {
            allow_children = false;
        }
    }

    float child_x = local_x;
    float child_y = local_y;
    HitScrollFrame child_sf = sf;
    if (isScrollContainerStyle(st)) {
        child_x += box.scroll_x;
        child_y += box.scroll_y;
        child_sf.viewport = child_pad;
        child_sf.scroll_x = box.scroll_x;
        child_sf.scroll_y = box.scroll_y;
    }

    // Collect child stacking contexts per CSS 2.2 Appendix E.
    // Even when allow_children is false (clipped by overflow), viewport-fixed descendants
    // (when !self_transformed) escape ancestor overflow clips and scroll offsets!
    struct ScEntry {
        uint32_t slot = 0;
        int32_t z_index = 0;
        uint32_t dom_order = 0;
        bool is_real_sc = true;
        bool is_viewport_fixed = false;
    };
    std::vector<ScEntry> neg_z, step8, pos_z;
    uint32_t order_counter = 0;

    if (allow_children || !self_transformed) {
        auto collect = [&](auto& self, uint32_t cur_slot, bool inside_pseudo) -> void {
            const dom::NodeHeader* chdr = arena_.headerBySlot(cur_slot);
            if (!chdr) return;
            for (uint32_t c = chdr->first_child; c != 0; ) {
                const dom::NodeHeader* ch = arena_.headerBySlot(c);
                const uint32_t next = ch ? ch->next_sibling : 0;
                if (ch && (ch->kind == DONG_NODE_ELEMENT || ch->kind == DONG_NODE_PSEUDO_ELEMENT) &&
                    !isNodeInert(c) &&
                    c < has_style_.size() && has_style_[c]) {
                    const dom::ComputedStyleCore& cs = styles_[c];
                    if (cs.display != DONG_DISPLAY_NONE && cs.opacity > 0 &&
                        cs.visibility == DONG_VISIBILITY_VISIBLE) {
                        if (cs.display == DONG_DISPLAY_CONTENTS) {
                            self(self, c, inside_pseudo);
                        } else {
                            const bool vp_fixed = (cs.position == DONG_POSITION_FIXED && !self_transformed);
                            if (!allow_children && !vp_fixed) {
                                // Clipped non-fixed child SC cannot itself be hit, but may still
                                // contain a nested viewport-fixed descendant if not transformed!
                                if (!hitHasAnyTransform(cs)) {
                                    self(self, c, inside_pseudo);
                                }
                                c = next;
                                continue;
                            }
                            const bool real_sc = hitCreatesRealSC(cs, false);
                            const bool has_z =
                                (cs.position != DONG_POSITION_STATIC &&
                                 cs.z_index != dom::ComputedStyleCore::kZIndexAuto);
                            if (real_sc) {
                                if (has_z) {
                                    if (is_real_sc) {
                                        const ScEntry e{c, cs.z_index, order_counter++, true, vp_fixed};
                                        if (cs.z_index < 0) neg_z.push_back(e);
                                        else if (cs.z_index > 0) pos_z.push_back(e);
                                        else step8.push_back(e);
                                    }
                                } else if (!inside_pseudo) {
                                    step8.push_back(ScEntry{c, 0, order_counter++, true, vp_fixed});
                                }
                            } else if (cs.position != DONG_POSITION_STATIC) {
                                if (!inside_pseudo) {
                                    step8.push_back(ScEntry{c, 0, order_counter++, false, vp_fixed});
                                }
                                if (is_real_sc) self(self, c, true);
                            } else {
                                self(self, c, inside_pseudo);
                            }
                        }
                    }
                }
                c = next;
            }
        };
        collect(collect, slot, false);
    }

    auto cmpZ = [](const ScEntry& a, const ScEntry& b) noexcept {
        if (a.z_index != b.z_index) return a.z_index < b.z_index;
        return a.dom_order < b.dom_order;
    };
    if (neg_z.size() > 1) std::stable_sort(neg_z.begin(), neg_z.end(), cmpZ);
    if (pos_z.size() > 1) std::stable_sort(pos_z.begin(), pos_z.end(), cmpZ);

    const HitRect full_vp{0.0f, 0.0f, static_cast<float>(viewport_w_), static_cast<float>(viewport_h_)};
    const HitScrollFrame full_vp_sf{full_vp, 0.0f, 0.0f};

    auto testEntry = [&](const ScEntry& e) -> DongNodeHandle {
        if (e.is_viewport_fixed) {
            return hitTestStackingContext(e.slot, raw_vp_x, raw_vp_y, raw_vp_x, raw_vp_y,
                                          0.0f, 0.0f, full_vp, full_vp_sf,
                                          false, true, false, ignore_transparent_root);
        }
        std::vector<uint32_t> chain;
        for (uint32_t anc = arena_.headerBySlot(e.slot) ? arena_.headerBySlot(e.slot)->parent : 0u;
             anc != 0u && anc != slot; ) {
            chain.push_back(anc);
            const dom::NodeHeader* ah = arena_.headerBySlot(anc);
            anc = ah ? ah->parent : 0u;
        }
        std::reverse(chain.begin(), chain.end());

        float ex = child_x, ey = child_y;
        float etx = total_tx, ety = total_ty;
        HitRect ecb = child_pad;
        HitScrollFrame esf = child_sf;
        bool chain_transformed = self_transformed;
        for (uint32_t anc : chain) {
            if (isNodeInert(anc)) return DONG_NODE_HANDLE_INVALID;
            if (anc >= has_style_.size() || !has_style_[anc]) continue;
            const dom::ComputedStyleCore& as = styles_[anc];
            if (as.display == DONG_DISPLAY_CONTENTS) continue;
            if (anc >= abs_boxes_.size() || !abs_boxes_[anc].valid) continue;
            const AbsBox& ab = abs_boxes_[anc];
            const float abx = ab.x + etx;
            const float aby = ab.y + ety;
            if (!inverseTransformHitPoint(as, abx, aby, ab.w, ab.h, ex, ey, ex, ey)) {
                return DONG_NODE_HANDLE_INVALID;
            }
            if (hitHasAnyTransform(as)) chain_transformed = true;
            const HitRect apad{
                abx + ab.border[3], aby + ab.border[0],
                std::max(0.0f, ab.w - ab.border[3] - ab.border[1]),
                std::max(0.0f, ab.h - ab.border[0] - ab.border[2]),
            };
            if (clipsOverflowStyle(as)) {
                if (ex < apad.x || ex >= apad.x + apad.w || ey < apad.y || ey >= apad.y + apad.h) {
                    return DONG_NODE_HANDLE_INVALID;
                }
            }
            ecb = apad;
            if (isScrollContainerStyle(as)) {
                ex += ab.scroll_x;
                ey += ab.scroll_y;
                esf.viewport = apad;
                esf.scroll_x = ab.scroll_x;
                esf.scroll_y = ab.scroll_y;
            }
        }
        return hitTestStackingContext(e.slot, ex, ey, raw_vp_x, raw_vp_y, etx, ety, ecb, esf,
                                      false, e.is_real_sc, chain_transformed, ignore_transparent_root);
    };

    for (size_t i = pos_z.size(); i > 0; --i) {
        const DongNodeHandle h = testEntry(pos_z[i - 1]);
        if (h.index != 0) return h;
    }
    for (size_t i = step8.size(); i > 0; --i) {
        const DongNodeHandle h = testEntry(step8[i - 1]);
        if (h.index != 0) return h;
    }
    if (allow_children) {
        const DongNodeHandle h = hitTestInFlowChildren(
            slot, child_x, child_y, raw_vp_x, raw_vp_y,
            total_tx, total_ty, child_pad, child_sf, ignore_transparent_root);
        if (h.index != 0) return h;
    }
    for (size_t i = neg_z.size(); i > 0; --i) {
        const DongNodeHandle h = testEntry(neg_z[i - 1]);
        if (h.index != 0) return h;
    }

    (void)is_root_sc;
    if (st.pointer_events == DONG_POINTER_EVENTS_NONE) {
        return DONG_NODE_HANDLE_INVALID;
    }
    if (local_x >= bx && local_x < bx + box.w && local_y >= by && local_y < by + box.h) {
        if (ignore_transparent_root) {
            const dom::ElementData* elem = arena_.elementBySlot(slot);
            if (elem && (elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Html) ||
                         elem->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Body))) {
                const bool has_bg = !st.background_color.isTransparent();
                const bool has_grad = !st.hasDefaultRare() && !st.rare().gradient_stops.empty();
                const bool has_img = !st.hasDefaultRare() && st.rare().background_image != DONG_ATOM_INVALID;
                bool has_border = false;
                for (int s = 0; s < 4; ++s) {
                    const uint8_t bs = st.borderStyle(s);
                    if (st.borderWidthPx(s) > 0.0f &&
                        bs != DONG_BORDER_STYLE_NONE && bs != DONG_BORDER_STYLE_HIDDEN &&
                        bs != DONG_BORDER_STYLE_UNSET) {
                        has_border = true;
                        break;
                    }
                }
                if (!has_bg && !has_grad && !has_img && !has_border) {
                    return DONG_NODE_HANDLE_INVALID;
                }
            }
        }
        return arena_.handleBySlot(slot);
    }
    return DONG_NODE_HANDLE_INVALID;
}

DongResult DongViewV2::hitTest(int32_t x,
                               int32_t y,
                               bool ignore_transparent_root,
                               DongNodeHandle* out_node) const {
    if (!out_node) return DONG_RESULT_ERR_INVALID_ARG;
    *out_node = DONG_NODE_HANDLE_INVALID;
    if (!arena_.isAlive(root_)) return DONG_RESULT_OK;
    const HitRect vp{0.0f, 0.0f, static_cast<float>(viewport_w_), static_cast<float>(viewport_h_)};
    const float raw_vx = static_cast<float>(x);
    const float raw_vy = static_cast<float>(y);

    if (arena_.isAlive(modal_dialog_) && absBoxFor(modal_dialog_)) {
        const HitScrollFrame modal_sf{vp, 0.0f, 0.0f};
        *out_node = hitTestStackingContext(modal_dialog_.index,
                                           raw_vx, raw_vy, raw_vx, raw_vy,
                                           0.0f, 0.0f,
                                           vp, modal_sf,
                                           false, true, false,
                                           false);
        return DONG_RESULT_OK;
    }

    float root_sx = 0.0f, root_sy = 0.0f;
    if (const AbsBox* rb = absBoxBySlot(root_.index)) {
        const dom::ComputedStyleCore* rst = styleFor(root_);
        if (!rst || !isScrollContainerStyle(*rst)) {
            root_sx = rb->scroll_x;
            root_sy = rb->scroll_y;
        }
    }
    const HitScrollFrame root_sf{vp, root_sx, root_sy};
    *out_node = hitTestStackingContext(root_.index,
                                       raw_vx + root_sx,
                                       raw_vy + root_sy,
                                       raw_vx,
                                       raw_vy,
                                       0.0f, 0.0f,
                                       vp, root_sf,
                                       true, true, false,
                                       ignore_transparent_root);
    return DONG_RESULT_OK;
}

} // namespace dong::core
