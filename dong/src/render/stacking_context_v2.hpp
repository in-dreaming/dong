#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dong::render::v2 {

inline constexpr uint32_t kInvalidNodeIndex = UINT32_MAX;

// 2D affine matrix [a, b, c, d, tx, ty]:
//   x' = a*x + c*y + tx
//   y' = b*x + d*y + ty
// Matches CSS 2D transform and Dong LayerTree transform[6] conventions.
struct Affine2D {
    float m[6] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
};

inline void affineTransformPoint(const float m[6], float x, float y,
                                 float& out_x, float& out_y) noexcept {
    out_x = m[0] * x + m[2] * y + m[4];
    out_y = m[1] * x + m[3] * y + m[5];
}

// Returns A * B (apply B first, then A).
inline void affineMultiply(const float a[6], const float b[6], float out[6]) noexcept {
    const float r0 = a[0] * b[0] + a[2] * b[1];
    const float r1 = a[1] * b[0] + a[3] * b[1];
    const float r2 = a[0] * b[2] + a[2] * b[3];
    const float r3 = a[1] * b[2] + a[3] * b[3];
    const float r4 = a[0] * b[4] + a[2] * b[5] + a[4];
    const float r5 = a[1] * b[4] + a[3] * b[5] + a[5];
    out[0] = r0;
    out[1] = r1;
    out[2] = r2;
    out[3] = r3;
    out[4] = r4;
    out[5] = r5;
}

// Lightweight abstract node view (zero DOMNode / std::shared_ptr dependency).
struct StackingNodeInput {
    uint64_t handle = 0;                     // Opaque node handle (e.g. packed {index, gen})
    uint32_t parent = kInvalidNodeIndex;     // Index into input nodes[] (kInvalidNodeIndex for root)
    uint32_t first_child = kInvalidNodeIndex;
    uint32_t next_sibling = kInvalidNodeIndex;

    // Border-box geometry relative to parent's local coordinate space (px).
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;

    bool is_positioned = false;              // CSS position != static
    bool has_z_index = false;                // CSS z-index != auto (integer)
    int32_t z_index = 0;
    float opacity = 1.0f;                    // [0.0, 1.0]
    bool has_transform = false;
    float transform_origin_x = 0.0f;         // Relative to node's own top-left (px)
    float transform_origin_y = 0.0f;
    float local_affine[6] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};

    bool isolation_isolate = false;          // CSS isolation: isolate
    bool is_scroll_container = false;        // CSS overflow != visible (clips transformed overflow)
    bool has_filter_or_blend = false;        // filter != none || mix-blend-mode != normal
    bool is_float = false;                   // CSS float != none (Appendix E step 5)
    bool self_paints = true;                 // Node paints background/border/content
    uint32_t child_paint_count = 0;          // Optional caller-supplied painted element count
};

struct StackingNodeResult {
    uint64_t handle = 0;
    uint32_t node_index = kInvalidNodeIndex;
    uint32_t parent_isolated_layer = kInvalidNodeIndex; // Enclosing isolated layer node (or root)
    uint32_t subtree_paint_count = 0;

    bool creates_stacking_context = false;
    bool needs_isolated_layer = false;
    // Non-layer opacity multiplier callers must apply when !needs_isolated_layer.
    float effective_opacity = 1.0f;

    // Offscreen RT origin offset relative to this node's own top-left box corner (px).
    // (0, 0) unless overflow: visible descendants (e.g. rotated/translated children) extend
    // above/left of the node's border box.
    float layer_origin_x = 0.0f;
    float layer_origin_y = 0.0f;
    // Inflated bounding box in this node's own local space (includes transformed descendants
    // when !is_scroll_container).
    float inflated_min_x = 0.0f;
    float inflated_min_y = 0.0f;
    float inflated_max_x = 0.0f;
    float inflated_max_y = 0.0f;

    // Transform from this node's local border-box origin (0, 0) directly into its enclosing
    // parent isolated layer's offscreen RT origin (parent.layer_origin_x, parent.layer_origin_y).
    // Avoids the legacy bug of drawing global screen-space origins into parent offscreen RTs.
    float composite_transform[6] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};

    // Cumulative transform from this node's local border-box origin (0, 0) to viewport/root space.
    float world_transform[6] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
};

struct StackingContextRecord {
    uint32_t node_index = kInvalidNodeIndex;
    uint32_t parent_context = kInvalidNodeIndex;
    int32_t z_index = 0;
    bool has_z_index = false;
    uint32_t tree_order = 0;

    // CSS 2.2 Appendix E ordered child lists (populated as ranges into flat pools below).
    std::vector<uint32_t> negative_z_contexts;   // Indices into contexts[]
    std::vector<uint32_t> in_flow_nodes;         // Indices into nodes[]
    std::vector<uint32_t> float_nodes;           // Indices into nodes[]
    std::vector<uint32_t> float_contexts;        // Pseudo-contexts for floats (background before children)
    // Step 8: z-index: 0 stacking contexts & position!=static z-index:auto nodes in tree order.
    struct Step8Entry {
        uint32_t index = kInvalidNodeIndex;
        bool is_context = false;
    };
    std::vector<Step8Entry> step8_entries;
    std::vector<uint32_t> positive_z_contexts;   // Indices into contexts[]
};

enum class StackingPaintOpKind : uint8_t {
    PaintNode = 0,
    BeginIsolatedLayer = 1,
    EndIsolatedLayer = 2,
};

struct StackingPaintOp {
    StackingPaintOpKind kind = StackingPaintOpKind::PaintNode;
    uint32_t node_index = kInvalidNodeIndex;
    uint64_t handle = 0;
};

class StackingContextBuilderV2 {
public:
    StackingContextBuilderV2() = default;

    // Builds CSS 2.2 Appendix E stacking contexts, group-opacity isolation flags,
    // inflated overflow bounds, and parent-layer-relative composite transforms.
    // Returns false if nodes is empty or root_index is out of bounds.
    bool build(const StackingNodeInput* nodes, size_t node_count, uint32_t root_index);

    const std::vector<StackingNodeResult>& nodeResults() const noexcept { return node_results_; }
    const std::vector<StackingContextRecord>& contexts() const noexcept { return contexts_; }
    const std::vector<uint32_t>& flatPaintOrder() const noexcept { return flat_paint_order_; }
    const std::vector<StackingPaintOp>& paintOps() const noexcept { return paint_ops_; }

private:
    void collectSubtreeOrders(const StackingNodeInput* nodes, size_t node_count);
    uint32_t createContext(uint32_t node_idx, uint32_t parent_ctx_idx,
                           const StackingNodeInput& node);
    void collectIntoContext(const StackingNodeInput* nodes, size_t node_count,
                            uint32_t node_idx, uint32_t enclosing_ctx_idx);
    void sortContext(StackingContextRecord& ctx);
    void computeTransformsAndBounds(const StackingNodeInput* nodes, size_t node_count,
                                    uint32_t root_index);
    void emitContextPaintOrder(const StackingNodeInput* nodes, uint32_t ctx_idx);

    std::vector<StackingNodeResult> node_results_;
    std::vector<StackingContextRecord> contexts_;
    std::vector<uint32_t> tree_order_;
    std::vector<uint32_t> post_order_;
    std::vector<uint8_t> visited_;
    std::vector<uint32_t> flat_paint_order_;
    std::vector<StackingPaintOp> paint_ops_;
};

} // namespace dong::render::v2
