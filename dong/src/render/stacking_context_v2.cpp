#include "stacking_context_v2.hpp"

#include <algorithm>
#include <cmath>

namespace dong::render::v2 {

namespace {

inline bool createsStackingContext(const StackingNodeInput& n, bool is_root) noexcept {
    if (is_root) return true;
    if (n.is_positioned && n.has_z_index) return true;
    if (n.opacity < 1.0f) return true;
    if (n.has_transform) return true;
    if (n.isolation_isolate) return true;
    if (n.has_filter_or_blend) return true;
    return false;
}

inline void buildNodeStepMatrix(const StackingNodeInput& n, float out[6]) noexcept {
    if (!n.has_transform) {
        out[0] = 1.0f;
        out[1] = 0.0f;
        out[2] = 0.0f;
        out[3] = 1.0f;
        out[4] = n.x;
        out[5] = n.y;
        return;
    }

    // M = T(n.x + ox, n.y + oy) * local_affine * T(-ox, -oy)
    const float t_pre[6] = {1.0f, 0.0f, 0.0f, 1.0f,
                            -n.transform_origin_x, -n.transform_origin_y};
    const float t_post[6] = {1.0f, 0.0f, 0.0f, 1.0f,
                             n.x + n.transform_origin_x, n.y + n.transform_origin_y};
    float tmp[6]{};
    affineMultiply(n.local_affine, t_pre, tmp);
    affineMultiply(t_post, tmp, out);
}

inline void transformAabbToParent(const float m[6],
                                  float min_x, float min_y, float max_x, float max_y,
                                  float& out_min_x, float& out_min_y,
                                  float& out_max_x, float& out_max_y) noexcept {
    float cx[4]{};
    float cy[4]{};
    affineTransformPoint(m, min_x, min_y, cx[0], cy[0]);
    affineTransformPoint(m, max_x, min_y, cx[1], cy[1]);
    affineTransformPoint(m, max_x, max_y, cx[2], cy[2]);
    affineTransformPoint(m, min_x, max_y, cx[3], cy[3]);
    out_min_x = std::min(std::min(cx[0], cx[1]), std::min(cx[2], cx[3]));
    out_max_x = std::max(std::max(cx[0], cx[1]), std::max(cx[2], cx[3]));
    out_min_y = std::min(std::min(cy[0], cy[1]), std::min(cy[2], cy[3]));
    out_max_y = std::max(std::max(cy[0], cy[1]), std::max(cy[2], cy[3]));
}

inline bool isChildListValid(uint32_t idx, size_t count) noexcept {
    return idx < count;
}

} // namespace

uint32_t StackingContextBuilderV2::createContext(uint32_t node_idx,
                                                 uint32_t parent_ctx_idx,
                                                 const StackingNodeInput& node) {
    const uint32_t ctx_idx = static_cast<uint32_t>(contexts_.size());
    StackingContextRecord rec{};
    rec.node_index = node_idx;
    rec.parent_context = parent_ctx_idx;
    rec.z_index = node.has_z_index ? node.z_index : 0;
    rec.has_z_index = node.has_z_index;
    rec.tree_order = tree_order_[node_idx];
    contexts_.push_back(std::move(rec));
    node_results_[node_idx].creates_stacking_context = true;
    return ctx_idx;
}

void StackingContextBuilderV2::collectSubtreeOrders(const StackingNodeInput*, size_t) {}

void StackingContextBuilderV2::collectIntoContext(const StackingNodeInput* nodes,
                                                  size_t node_count,
                                                  uint32_t node_idx,
                                                  uint32_t enclosing_ctx_idx) {
    // Iterative DFS stack:
    // - local_ctx_idx receives non-SC descendants (stays inside pseudo-SC for step 8)
    // - real_ctx_idx receives real stacking-context descendants (so z-index escapes
    //   positioned z-index:auto wrappers per CSS 2.2 Appendix E!)
    struct Frame {
        uint32_t node_idx;
        uint32_t local_ctx_idx;
        uint32_t real_ctx_idx;
    };
    std::vector<Frame> stack;
    stack.reserve(node_count);

    auto pushChildren = [&](uint32_t parent_idx, uint32_t local_ctx, uint32_t real_ctx) {
        std::vector<uint32_t> children;
        uint32_t c = nodes[parent_idx].first_child;
        while (isChildListValid(c, node_count)) {
            if (!visited_[c]) {
                children.push_back(c);
            }
            c = nodes[c].next_sibling;
        }
        for (size_t i = children.size(); i > 0u; --i) {
            stack.push_back(Frame{children[i - 1u], local_ctx, real_ctx});
        }
    };

    pushChildren(node_idx, enclosing_ctx_idx, enclosing_ctx_idx);

    while (!stack.empty()) {
        const Frame f = stack.back();
        stack.pop_back();
        if (visited_[f.node_idx]) {
            continue;
        }
        visited_[f.node_idx] = 1u;
        const StackingNodeInput& n = nodes[f.node_idx];

        if (createsStackingContext(n, false)) {
            const bool escapes_pseudo_sc = n.is_positioned && n.has_z_index;
            const uint32_t target_ctx_idx = escapes_pseudo_sc ? f.real_ctx_idx : f.local_ctx_idx;
            const uint32_t child_ctx = createContext(f.node_idx, target_ctx_idx, n);
            StackingContextRecord& parent_ctx = contexts_[target_ctx_idx];
            const int32_t z = n.has_z_index ? n.z_index : 0;
            if (z < 0 && escapes_pseudo_sc) {
                parent_ctx.negative_z_contexts.push_back(child_ctx);
            } else if (z > 0 && escapes_pseudo_sc) {
                parent_ctx.positive_z_contexts.push_back(child_ctx);
            } else {
                parent_ctx.step8_entries.push_back(
                    StackingContextRecord::Step8Entry{child_ctx, true});
            }
            pushChildren(f.node_idx, child_ctx, child_ctx);
        } else if (n.is_positioned) {
            // position != static with z-index: auto forms a CSS 2.2 Appendix E step 8
            // pseudo-stacking-context for its non-SC descendants, while child real
            // stacking contexts (e.g. z-index != auto) still escape to f.real_ctx_idx.
            const uint32_t pseudo_ctx = static_cast<uint32_t>(contexts_.size());
            StackingContextRecord rec{};
            rec.node_index = f.node_idx;
            rec.parent_context = f.local_ctx_idx;
            rec.z_index = 0;
            rec.has_z_index = false;
            rec.tree_order = tree_order_[f.node_idx];
            contexts_.push_back(std::move(rec));
            contexts_[f.local_ctx_idx].step8_entries.push_back(
                StackingContextRecord::Step8Entry{pseudo_ctx, true});
            pushChildren(f.node_idx, pseudo_ctx, f.real_ctx_idx);
        } else if (n.is_float) {
            const uint32_t float_ctx = static_cast<uint32_t>(contexts_.size());
            StackingContextRecord rec{};
            rec.node_index = f.node_idx;
            rec.parent_context = f.local_ctx_idx;
            rec.z_index = 0;
            rec.has_z_index = false;
            rec.tree_order = tree_order_[f.node_idx];
            contexts_.push_back(std::move(rec));
            contexts_[f.local_ctx_idx].float_nodes.push_back(f.node_idx);
            contexts_[f.local_ctx_idx].float_contexts.push_back(float_ctx);
            pushChildren(f.node_idx, float_ctx, f.real_ctx_idx);
        } else {
            // Note: position: static ignores z-index per CSS 2.2 Appendix E.
            contexts_[f.local_ctx_idx].in_flow_nodes.push_back(f.node_idx);
            pushChildren(f.node_idx, f.local_ctx_idx, f.real_ctx_idx);
        }
    }
}

void StackingContextBuilderV2::sortContext(StackingContextRecord& ctx) {
    auto cmpZ = [&](uint32_t a, uint32_t b) noexcept {
        if (contexts_[a].z_index != contexts_[b].z_index) {
            return contexts_[a].z_index < contexts_[b].z_index;
        }
        return contexts_[a].tree_order < contexts_[b].tree_order;
    };
    std::stable_sort(ctx.negative_z_contexts.begin(), ctx.negative_z_contexts.end(), cmpZ);
    std::stable_sort(ctx.positive_z_contexts.begin(), ctx.positive_z_contexts.end(), cmpZ);

    auto entryOrder = [&](const StackingContextRecord::Step8Entry& e) noexcept {
        return e.is_context ? contexts_[e.index].tree_order : tree_order_[e.index];
    };
    std::stable_sort(ctx.step8_entries.begin(), ctx.step8_entries.end(),
                     [&](const auto& a, const auto& b) noexcept {
                         return entryOrder(a) < entryOrder(b);
                     });
}

void StackingContextBuilderV2::computeTransformsAndBounds(const StackingNodeInput* nodes,
                                                          size_t node_count,
                                                          uint32_t root_index) {
    // 1. Bottom-up pass (post_order_): compute subtree_paint_count, needs_isolated_layer,
    //    inflated_local_bounds, and layer_origin_x/y.
    std::vector<float> step_matrices(node_count * 6u, 0.0f);
    for (uint32_t idx = 0; idx < node_count; ++idx) {
        buildNodeStepMatrix(nodes[idx], &step_matrices[idx * 6u]);
    }

    for (uint32_t idx : post_order_) {
        const StackingNodeInput& n = nodes[idx];
        StackingNodeResult& res = node_results_[idx];

        uint32_t paints = n.self_paints ? 1u : 0u;
        float min_x = 0.0f;
        float min_y = 0.0f;
        float max_x = std::max(0.0f, n.w);
        float max_y = std::max(0.0f, n.h);

        uint32_t c = n.first_child;
        while (isChildListValid(c, node_count)) {
            const StackingNodeResult& cres = node_results_[c];
            paints += cres.subtree_paint_count;
            if (!n.is_scroll_container) {
                float c_min_x = 0.0f;
                float c_min_y = 0.0f;
                float c_max_x = 0.0f;
                float c_max_y = 0.0f;
                transformAabbToParent(&step_matrices[c * 6u],
                                      cres.inflated_min_x, cres.inflated_min_y,
                                      cres.inflated_max_x, cres.inflated_max_y,
                                      c_min_x, c_min_y, c_max_x, c_max_y);
                min_x = std::min(min_x, c_min_x);
                min_y = std::min(min_y, c_min_y);
                max_x = std::max(max_x, c_max_x);
                max_y = std::max(max_y, c_max_y);
            }
            c = nodes[c].next_sibling;
        }

        // Caller-supplied child_paint_count can reflect internal painted items (bg+border+text).
        const uint32_t caller_total = (n.self_paints ? 1u : 0u) + n.child_paint_count;
        res.subtree_paint_count = std::max(paints, caller_total);

        res.inflated_min_x = min_x;
        res.inflated_min_y = min_y;
        res.inflated_max_x = max_x;
        res.inflated_max_y = max_y;

        // Group opacity promotion: isolate when opacity < 1 and >= 2 painted elements can overlap,
        // or when a non-painting wrapper carries opacity for a single painted child,
        // or when filter/mix-blend-mode requires an offscreen backdrop/buffer.
        const bool clamped_opacity = (n.opacity < 1.0f);
        res.needs_isolated_layer =
            (clamped_opacity &&
             (res.subtree_paint_count >= 2u || (!n.self_paints && res.subtree_paint_count == 1u))) ||
            n.has_filter_or_blend;
        res.effective_opacity =
            (clamped_opacity && !res.needs_isolated_layer)
                ? std::clamp(n.opacity, 0.0f, 1.0f)
                : 1.0f;

        if (res.needs_isolated_layer && !n.is_scroll_container) {
            res.layer_origin_x = min_x;
            res.layer_origin_y = min_y;
        } else {
            res.layer_origin_x = 0.0f;
            res.layer_origin_y = 0.0f;
        }
    }

    // 2. Top-down pass (DFS pre-order): compute world_transform and composite_transform
    //    expressed in the enclosing parent isolated layer's local origin!
    struct TxFrame {
        uint32_t node_idx;
        uint32_t parent_layer_idx;
        float rel_to_parent_layer[6]; // maps node-local -> enclosing isolated layer RT coords
    };
    std::vector<TxFrame> stack;
    stack.reserve(node_count);

    {
        StackingNodeResult& root_res = node_results_[root_index];
        root_res.parent_isolated_layer = kInvalidNodeIndex;
        const float* root_step = &step_matrices[root_index * 6u];
        std::copy(root_step, root_step + 6, root_res.world_transform);
        std::copy(root_step, root_step + 6, root_res.composite_transform);

        // Children of root see root's RT origin (if root is isolated) or (0, 0).
        float next_parent_origin[6] = {
            1.0f, 0.0f, 0.0f, 1.0f,
            root_res.needs_isolated_layer ? -root_res.layer_origin_x : root_step[4],
            root_res.needs_isolated_layer ? -root_res.layer_origin_y : root_step[5],
        };
        if (!root_res.needs_isolated_layer) {
            std::copy(root_step, root_step + 6, next_parent_origin);
        }
        const uint32_t child_parent_layer = root_index;

        uint32_t c = nodes[root_index].first_child;
        while (isChildListValid(c, node_count)) {
            TxFrame tf{};
            tf.node_idx = c;
            tf.parent_layer_idx = child_parent_layer;
            std::copy(next_parent_origin, next_parent_origin + 6, tf.rel_to_parent_layer);
            stack.push_back(tf);
            c = nodes[c].next_sibling;
        }
    }

    while (!stack.empty()) {
        const TxFrame f = stack.back();
        stack.pop_back();
        const StackingNodeInput& n = nodes[f.node_idx];
        StackingNodeResult& res = node_results_[f.node_idx];
        const float* step = &step_matrices[f.node_idx * 6u];

        res.parent_isolated_layer = f.parent_layer_idx;
        if (n.parent < node_count) {
            affineMultiply(node_results_[n.parent].world_transform, step, res.world_transform);
        } else {
            std::copy(step, step + 6, res.world_transform);
        }

        // composite_transform maps this node's local box (0,0) directly into its enclosing
        // parent isolated layer's RT coordinate space (origin shifted by parent.layer_origin).
        affineMultiply(f.rel_to_parent_layer, step, res.composite_transform);

        // Prepare frame passed down to children.
        float child_rel[6]{};
        uint32_t child_parent_layer = f.parent_layer_idx;
        if (res.needs_isolated_layer) {
            // Reset relative origin to THIS node's isolated offscreen RT origin!
            child_parent_layer = f.node_idx;
            child_rel[0] = 1.0f;
            child_rel[1] = 0.0f;
            child_rel[2] = 0.0f;
            child_rel[3] = 1.0f;
            child_rel[4] = -res.layer_origin_x;
            child_rel[5] = -res.layer_origin_y;
        } else {
            std::copy(res.composite_transform, res.composite_transform + 6, child_rel);
        }

        uint32_t c = n.first_child;
        while (isChildListValid(c, node_count)) {
            TxFrame tf{};
            tf.node_idx = c;
            tf.parent_layer_idx = child_parent_layer;
            std::copy(child_rel, child_rel + 6, tf.rel_to_parent_layer);
            stack.push_back(tf);
            c = nodes[c].next_sibling;
        }
    }
}

void StackingContextBuilderV2::emitContextPaintOrder(const StackingNodeInput* nodes,
                                                     uint32_t root_ctx_idx) {
    enum class TaskKind : uint8_t { EnterCtx, EndLayer, PaintNode };
    struct Task {
        TaskKind kind;
        uint32_t index; // ctx_idx for EnterCtx/EndLayer; node_idx for PaintNode
    };

    std::vector<Task> stack;
    stack.reserve(contexts_.size() * 2u + node_results_.size());
    stack.push_back(Task{TaskKind::EnterCtx, root_ctx_idx});

    while (!stack.empty()) {
        const Task t = stack.back();
        stack.pop_back();

        if (t.kind == TaskKind::PaintNode) {
            if (nodes[t.index].self_paints) {
                flat_paint_order_.push_back(t.index);
                paint_ops_.push_back(StackingPaintOp{
                    StackingPaintOpKind::PaintNode,
                    t.index,
                    node_results_[t.index].handle,
                });
            }
            continue;
        }

        const StackingContextRecord& ctx = contexts_[t.index];
        const StackingNodeResult& nres = node_results_[ctx.node_index];

        if (t.kind == TaskKind::EndLayer) {
            paint_ops_.push_back(StackingPaintOp{
                StackingPaintOpKind::EndIsolatedLayer,
                ctx.node_index,
                nres.handle,
            });
            continue;
        }

        if (nres.needs_isolated_layer) {
            paint_ops_.push_back(StackingPaintOp{
                StackingPaintOpKind::BeginIsolatedLayer,
                ctx.node_index,
                nres.handle,
            });
            stack.push_back(Task{TaskKind::EndLayer, t.index});
        }

        // Push CSS 2.2 Appendix E steps in reverse execution order:
        // Step 9: positive z-index stacking contexts.
        for (size_t i = ctx.positive_z_contexts.size(); i > 0u; --i) {
            stack.push_back(Task{TaskKind::EnterCtx, ctx.positive_z_contexts[i - 1u]});
        }
        // Step 8: z-index: 0 stacking contexts and positioned z-index: auto entries.
        for (size_t i = ctx.step8_entries.size(); i > 0u; --i) {
            const auto& entry = ctx.step8_entries[i - 1u];
            stack.push_back(Task{
                entry.is_context ? TaskKind::EnterCtx : TaskKind::PaintNode,
                entry.index,
            });
        }
        // Step 5: non-positioned floats (enter pseudo-context so float bg paints before children).
        for (size_t i = ctx.float_contexts.size(); i > 0u; --i) {
            stack.push_back(Task{TaskKind::EnterCtx, ctx.float_contexts[i - 1u]});
        }
        // Step 4: in-flow non-positioned, non-float blocks.
        for (size_t i = ctx.in_flow_nodes.size(); i > 0u; --i) {
            stack.push_back(Task{TaskKind::PaintNode, ctx.in_flow_nodes[i - 1u]});
        }
        // Step 3: negative z-index stacking contexts.
        for (size_t i = ctx.negative_z_contexts.size(); i > 0u; --i) {
            stack.push_back(Task{TaskKind::EnterCtx, ctx.negative_z_contexts[i - 1u]});
        }
        // Step 1/2: context root background/border/self paint.
        stack.push_back(Task{TaskKind::PaintNode, ctx.node_index});
    }
}

bool StackingContextBuilderV2::build(const StackingNodeInput* nodes,
                                     size_t node_count,
                                     uint32_t root_index) {
    node_results_.clear();
    contexts_.clear();
    tree_order_.clear();
    post_order_.clear();
    visited_.clear();
    flat_paint_order_.clear();
    paint_ops_.clear();

    if (!nodes || node_count == 0u || root_index >= node_count) {
        return false;
    }

    node_results_.resize(node_count);
    tree_order_.assign(node_count, UINT32_MAX);
    post_order_.reserve(node_count);
    visited_.assign(node_count, 0u);
    flat_paint_order_.reserve(node_count);
    paint_ops_.reserve(node_count * 2u);

    for (size_t i = 0; i < node_count; ++i) {
        node_results_[i].handle = nodes[i].handle;
        node_results_[i].node_index = static_cast<uint32_t>(i);
    }

    // 1. Pre-order + post-order DFS traversal for stable tie-breaking and bottom-up bounds.
    struct DfsFrame {
        uint32_t node_idx;
        bool expanded;
    };
    std::vector<DfsFrame> dfs;
    dfs.reserve(node_count);
    dfs.push_back(DfsFrame{root_index, false});

    uint32_t order_counter = 0u;
    std::vector<uint32_t> children;
    while (!dfs.empty()) {
        DfsFrame f = dfs.back();
        dfs.pop_back();
        if (f.expanded) {
            post_order_.push_back(f.node_idx);
            continue;
        }
        if (tree_order_[f.node_idx] != UINT32_MAX) {
            continue; // cycle guard
        }
        tree_order_[f.node_idx] = order_counter++;
        dfs.push_back(DfsFrame{f.node_idx, true});

        children.clear();
        uint32_t c = nodes[f.node_idx].first_child;
        while (isChildListValid(c, node_count)) {
            if (tree_order_[c] == UINT32_MAX) {
                children.push_back(c);
            }
            c = nodes[c].next_sibling;
        }
        for (size_t i = children.size(); i > 0u; --i) {
            dfs.push_back(DfsFrame{children[i - 1u], false});
        }
    }

    // 2. Build CSS 2.2 Appendix E stacking context hierarchy.
    visited_[root_index] = 1u;
    const uint32_t root_ctx = createContext(root_index, kInvalidNodeIndex, nodes[root_index]);
    collectIntoContext(nodes, node_count, root_index, root_ctx);

    for (StackingContextRecord& ctx : contexts_) {
        sortContext(ctx);
    }

    // 3. Compute group opacity isolation, inflated overflow bounds, and layer-relative matrices.
    computeTransformsAndBounds(nodes, node_count, root_index);

    // 4. Emit exact Appendix E flattened paint order and Begin/EndIsolatedLayer ops.
    emitContextPaintOrder(nodes, root_ctx);

    return true;
}

} // namespace dong::render::v2
