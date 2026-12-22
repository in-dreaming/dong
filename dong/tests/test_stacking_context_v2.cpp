#include "../src/render/stacking_context_v2.hpp"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

using namespace dong::render::v2;

int g_failures = 0;

void checkTrue(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        g_failures++;
    }
}

void checkNear(float a, float b, float eps, const char* expr, int line) {
    if (!(std::fabs(a - b) <= eps)) {
        std::fprintf(stderr, "FAIL line %d: %s (actual=%.4f expected=%.4f)\n",
                     line, expr, static_cast<double>(a), static_cast<double>(b));
        g_failures++;
    }
}

#define CHECK(x) checkTrue((x), #x, __LINE__)
#define CHECK_NEAR(a, b) checkNear((a), (b), 1e-3f, #a " ~= " #b, __LINE__)

// Tiny tree helper building intrusive first_child / next_sibling links.
struct TreeBuilder {
    std::vector<StackingNodeInput> nodes;

    uint32_t addNode(uint32_t parent, uint64_t handle, float x = 0.0f, float y = 0.0f,
                     float w = 100.0f, float h = 100.0f) {
        const uint32_t idx = static_cast<uint32_t>(nodes.size());
        StackingNodeInput n{};
        n.handle = handle;
        n.parent = parent;
        n.x = x;
        n.y = y;
        n.w = w;
        n.h = h;
        nodes.push_back(n);

        if (parent != kInvalidNodeIndex) {
            if (nodes[parent].first_child == kInvalidNodeIndex) {
                nodes[parent].first_child = idx;
            } else {
                uint32_t cur = nodes[parent].first_child;
                while (nodes[cur].next_sibling != kInvalidNodeIndex) {
                    cur = nodes[cur].next_sibling;
                }
                nodes[cur].next_sibling = idx;
            }
        }
        return idx;
    }
};

size_t indexOf(const std::vector<uint32_t>& order, uint32_t target) {
    for (size_t i = 0; i < order.size(); ++i) {
        if (order[i] == target) return i;
    }
    return order.size();
}

// 1. Escaping z-index across non-SC wrapper <div>, static ignoring z-index,
//    negative vs positive z-index, float step 5, step 8 auto/z=0, and DOM tie-breaking.
void testCss22AppendixEOrdering() {
    TreeBuilder tb;
    const uint32_t root = tb.addNode(kInvalidNodeIndex, 100);

    // Non-SC wrapper (position: relative; z-index: auto) containing:
    // - an escaping z=10 child
    // - an escaping z=-5 child
    // - a non-positioned in-flow child (MUST paint inside wrapper's step 8 pseudo-SC!)
    const uint32_t wrapper = tb.addNode(root, 101);
    tb.nodes[wrapper].is_positioned = true;
    tb.nodes[wrapper].has_z_index = false;

    const uint32_t esc_pos10 = tb.addNode(wrapper, 102);
    tb.nodes[esc_pos10].is_positioned = true;
    tb.nodes[esc_pos10].has_z_index = true;
    tb.nodes[esc_pos10].z_index = 10;

    const uint32_t esc_neg5 = tb.addNode(wrapper, 103);
    tb.nodes[esc_neg5].is_positioned = true;
    tb.nodes[esc_neg5].has_z_index = true;
    tb.nodes[esc_neg5].z_index = -5;

    const uint32_t wrapper_inflow = tb.addNode(wrapper, 112);

    // position: static with z-index: 999 -> MUST ignore z-index and stay in-flow!
    const uint32_t static_z999 = tb.addNode(root, 104);
    tb.nodes[static_z999].is_positioned = false;
    tb.nodes[static_z999].has_z_index = true;
    tb.nodes[static_z999].z_index = 999;

    // Float element -> step 5 (after in-flow block, before step 8 positioned).
    const uint32_t float_el = tb.addNode(root, 105);
    tb.nodes[float_el].is_float = true;

    // Sibling positioned z=5 (MUST paint BELOW esc_pos10 even though wrapper came earlier!).
    const uint32_t sib_pos5 = tb.addNode(root, 106);
    tb.nodes[sib_pos5].is_positioned = true;
    tb.nodes[sib_pos5].has_z_index = true;
    tb.nodes[sib_pos5].z_index = 5;

    // Tie-breaking: two positioned z=10 nodes; esc_pos10 (earlier DOM order) < tie_pos10.
    const uint32_t tie_pos10 = tb.addNode(root, 107);
    tb.nodes[tie_pos10].is_positioned = true;
    tb.nodes[tie_pos10].has_z_index = true;
    tb.nodes[tie_pos10].z_index = 10;

    // Negative z=-1 (above root bg, below in-flow blocks).
    const uint32_t sib_neg1 = tb.addNode(root, 108);
    tb.nodes[sib_neg1].is_positioned = true;
    tb.nodes[sib_neg1].has_z_index = true;
    tb.nodes[sib_neg1].z_index = -1;

    // z-index: 0 stacking context after wrapper (step 8).
    const uint32_t sib_z0 = tb.addNode(root, 109);
    tb.nodes[sib_z0].is_positioned = true;
    tb.nodes[sib_z0].has_z_index = true;
    tb.nodes[sib_z0].z_index = 0;

    // Trapped z=999 inside an isolation: isolate context with z=2 -> MUST paint BELOW z=5!
    const uint32_t iso_z2 = tb.addNode(root, 110);
    tb.nodes[iso_z2].isolation_isolate = true;
    tb.nodes[iso_z2].is_positioned = true;
    tb.nodes[iso_z2].has_z_index = true;
    tb.nodes[iso_z2].z_index = 2;
    const uint32_t trapped_z999 = tb.addNode(iso_z2, 111);
    tb.nodes[trapped_z999].is_positioned = true;
    tb.nodes[trapped_z999].has_z_index = true;
    tb.nodes[trapped_z999].z_index = 999;

    StackingContextBuilderV2 builder;
    CHECK(builder.build(tb.nodes.data(), tb.nodes.size(), root));
    const auto& order = builder.flatPaintOrder();

    CHECK(order.size() == tb.nodes.size());
    CHECK(!builder.nodeResults()[wrapper].creates_stacking_context);
    CHECK(!builder.nodeResults()[static_z999].creates_stacking_context);
    CHECK(builder.nodeResults()[iso_z2].creates_stacking_context);

    // Expected exact CSS 2.2 Appendix E order:
    // root -> esc_neg5 (-5) -> sib_neg1 (-1) -> static_z999 (in-flow) -> float_el (float)
    //      -> wrapper (step8 auto) -> wrapper_inflow (wrapper's pseudo-SC)
    //      -> sib_z0 (step8 z=0) -> iso_z2 (z=2) -> trapped_z999 (inside z=2)
    //      -> sib_pos5 (z=5) -> esc_pos10 (z=10, DOM earlier) -> tie_pos10 (z=10, DOM later)
    const uint32_t expected[] = {
        root, esc_neg5, sib_neg1, static_z999, float_el, wrapper, wrapper_inflow,
        sib_z0, iso_z2, trapped_z999, sib_pos5, esc_pos10, tie_pos10,
    };
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
        if (order[i] != expected[i]) {
            std::fprintf(stderr, "ORDER MISMATCH at %zu: got %u expected %u\n",
                         i, order[i], expected[i]);
            g_failures++;
        }
    }
    CHECK(indexOf(order, trapped_z999) < indexOf(order, sib_pos5));
    CHECK(indexOf(order, sib_pos5) < indexOf(order, esc_pos10));
    CHECK(indexOf(order, esc_pos10) < indexOf(order, tie_pos10));
}

// 2. Group opacity promotion: only isolate when opacity < 1 AND subtree has >= 2 painted elements.
void testGroupOpacityPromotion() {
    TreeBuilder tb;
    const uint32_t root = tb.addNode(kInvalidNodeIndex, 200);

    // Single leaf with opacity 0.5 and 1 painted element -> NO isolated layer needed.
    const uint32_t single = tb.addNode(root, 201);
    tb.nodes[single].opacity = 0.5f;
    tb.nodes[single].self_paints = true;

    // Container with opacity 0.5 and 2 children -> MUST promote to isolated layer!
    const uint32_t group = tb.addNode(root, 202);
    tb.nodes[group].opacity = 0.5f;
    tb.nodes[group].self_paints = false;
    (void)tb.addNode(group, 203);
    (void)tb.addNode(group, 204);

    // Filter node with 1 painted element -> MUST promote!
    const uint32_t filtered = tb.addNode(root, 205);
    tb.nodes[filtered].has_filter_or_blend = true;

    // Leaf with opacity 0.7 and caller-reported child_paint_count = 2 -> MUST promote!
    const uint32_t multi_leaf = tb.addNode(root, 206);
    tb.nodes[multi_leaf].opacity = 0.7f;
    tb.nodes[multi_leaf].child_paint_count = 2;

    StackingContextBuilderV2 builder;
    CHECK(builder.build(tb.nodes.data(), tb.nodes.size(), root));
    const auto& res = builder.nodeResults();

    CHECK(res[single].creates_stacking_context);
    CHECK(!res[single].needs_isolated_layer);
    CHECK(res[group].needs_isolated_layer);
    CHECK(res[group].subtree_paint_count == 2u);
    CHECK(res[filtered].needs_isolated_layer);
    CHECK(res[multi_leaf].needs_isolated_layer);

    // Verify BeginIsolatedLayer / EndIsolatedLayer ops bracket group properly.
    int begin_group = 0;
    int end_group = 0;
    for (const auto& op : builder.paintOps()) {
        if (op.node_index == group && op.kind == StackingPaintOpKind::BeginIsolatedLayer) {
            begin_group++;
        } else if (op.node_index == group && op.kind == StackingPaintOpKind::EndIsolatedLayer) {
            end_group++;
        }
    }
    CHECK(begin_group == 1 && end_group == 1);
}

// 3. Nested rotated/scaled isolated layer transform math + overflow:visible inflated bounds.
void testNestedIsolatedLayerTransformsAndOverflow() {
    TreeBuilder tb;
    const uint32_t root = tb.addNode(kInvalidNodeIndex, 300, 0.0f, 0.0f, 800.0f, 600.0f);

    // Parent isolated layer at (100, 50), size 100x50, scaled 2x around center (50, 25).
    const uint32_t parent = tb.addNode(root, 301, 100.0f, 50.0f, 100.0f, 50.0f);
    tb.nodes[parent].opacity = 0.8f;
    tb.nodes[parent].has_transform = true;
    tb.nodes[parent].transform_origin_x = 50.0f;
    tb.nodes[parent].transform_origin_y = 25.0f;
    tb.nodes[parent].local_affine[0] = 2.0f;
    tb.nodes[parent].local_affine[3] = 2.0f;

    // Child nested isolated layer at (10, 20) inside parent, rotated +90 deg around (0, 0),
    // size 20x10 (so rotated corners spill left to x=-10, inflating parent RT origin_x = -10!).
    const uint32_t child = tb.addNode(parent, 302, 10.0f, 20.0f, 20.0f, 10.0f);
    tb.nodes[child].opacity = 0.5f;
    tb.nodes[child].has_transform = true;
    tb.nodes[child].transform_origin_x = 0.0f;
    tb.nodes[child].transform_origin_y = 0.0f;
    // Rotate +90 degrees: x' = -y, y' = x
    tb.nodes[child].local_affine[0] = 0.0f;
    tb.nodes[child].local_affine[1] = 1.0f;
    tb.nodes[child].local_affine[2] = -1.0f;
    tb.nodes[child].local_affine[3] = 0.0f;

    // Second paint inside child so child is promoted to its own isolated layer.
    (void)tb.addNode(child, 303, 0.0f, 0.0f, 20.0f, 10.0f);

    StackingContextBuilderV2 builder;
    CHECK(builder.build(tb.nodes.data(), tb.nodes.size(), root));
    const auto& pres = builder.nodeResults()[parent];
    const auto& cres = builder.nodeResults()[child];

    CHECK(pres.needs_isolated_layer);
    CHECK(cres.needs_isolated_layer);
    CHECK(cres.parent_isolated_layer == parent);

    // Rotated child corners in parent-local space: (10,20), (10,40), (0,40), (0,20)
    // Now test a child whose rotation spills negative x: width=20, height=30 at (10,20)
    // rotates to x in [-20, 10], y in [20, 40]!
    tb.nodes[child].h = 30.0f;
    CHECK(builder.build(tb.nodes.data(), tb.nodes.size(), root));
    const auto& pres2 = builder.nodeResults()[parent];
    const auto& cres2 = builder.nodeResults()[child];

    // Parent inflated bounds must include x=-20 so overflow:visible child is NOT clipped!
    CHECK_NEAR(pres2.inflated_min_x, -20.0f);
    CHECK_NEAR(pres2.layer_origin_x, -20.0f);
    CHECK_NEAR(pres2.layer_origin_y, 0.0f);

    // Transform child-local point (15, 25) through child.composite_transform (into parent RT),
    // then shift by parent.layer_origin, then apply parent.composite_transform (into screen).
    // Must match world_transform EXACTLY!
    float px = 0.0f;
    float py = 0.0f;
    affineTransformPoint(cres2.composite_transform, 15.0f, 25.0f, px, py);
    // In parent RT coords (shifted by -(-20) = +20 on x):
    // Rot90(15, 25) = (-25, 15); + (10, 20) = (-15, 35); + (20, 0) = (5, 35)!
    CHECK_NEAR(px, 5.0f);
    CHECK_NEAR(py, 35.0f);

    // Re-express in parent border-box space, then transform to screen:
    float sx = 0.0f;
    float sy = 0.0f;
    affineTransformPoint(pres2.composite_transform,
                         px + pres2.layer_origin_x, py + pres2.layer_origin_y, sx, sy);

    float wx = 0.0f;
    float wy = 0.0f;
    affineTransformPoint(cres2.world_transform, 15.0f, 25.0f, wx, wy);

    CHECK_NEAR(sx, wx);
    CHECK_NEAR(sy, wy);
    // Hand check: parent center=(150,75), local (-15,35) - (50,25) = (-65,10), *2 = (-130,20)
    //             -> screen = (20, 95)!
    CHECK_NEAR(sx, 20.0f);
    CHECK_NEAR(sy, 95.0f);

    // If parent is a scroll container, overflow MUST stay clipped to [0, 100]x[0, 50].
    tb.nodes[parent].is_scroll_container = true;
    CHECK(builder.build(tb.nodes.data(), tb.nodes.size(), root));
    const auto& pres_clip = builder.nodeResults()[parent];
    CHECK_NEAR(pres_clip.inflated_min_x, 0.0f);
    CHECK_NEAR(pres_clip.inflated_max_x, 100.0f);
    CHECK_NEAR(pres_clip.layer_origin_x, 0.0f);
}

} // namespace

int main() {
    testCss22AppendixEOrdering();
    testGroupOpacityPromotion();
    testNestedIsolatedLayerTransformsAndOverflow();

    if (g_failures == 0) {
        std::printf("PASS: all stacking_context_v2 tests succeeded\n");
        return 0;
    }
    std::fprintf(stderr, "FAILED: %d assertion(s)\n", g_failures);
    return 1;
}
