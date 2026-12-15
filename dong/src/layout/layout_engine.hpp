#pragma once

#include "../dom/dom/dom_node.hpp"
#include "../render/text_shaper.hpp"


#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Forward declare Yoga types
extern "C" {
    typedef struct YGNode YGNode;
    typedef struct YGConfig YGConfig;
}

namespace dong::layout {

struct StickyMetadata;

// Dirty rectangle for incremental rendering
struct DirtyRect {
    float x = 0;
    float y = 0;
    float width = 0;
    float height = 0;
    bool is_empty = true;

    bool isEmpty() const { return is_empty; }
    void expand(float px, float py, float pw, float ph);
    bool intersects(float px, float py, float pw, float ph) const;
};

// Layout node properties
struct LayoutNode {
    float x = 0;
    float y = 0;
    float width = 0;
    float height = 0;
    // Previous frame final rect (post-passes included) for accurate DirtyRect tracking
    float prev_x = 0;
    float prev_y = 0;
    float prev_width = 0;
    float prev_height = 0;
    bool has_prev_rect = false;
    YGNode* yoga_node = nullptr;
    LayoutNode* parent = nullptr;
    LayoutNode* first_child = nullptr;
    LayoutNode* next_sibling = nullptr;
    bool layout_recalculated = false;  // Whether this node's layout was recalculated in current pass

    // Layout result structure
    struct Layout {
        float position[2] = {0, 0};  // x, y
        float dimensions[2] = {0, 0}; // width, height
    } layout;

    std::unique_ptr<StickyMetadata> sticky_metadata;

    // Weak identity of the owning DOMNode to detect and evict ABA address reuse in layout_cache.
    std::weak_ptr<dom::DOMNode> owner;
    bool is_anon_wrapper = false;

    LayoutNode() = default;
    ~LayoutNode();
};

// Pre-broken visual line slice into a shaped segment's glyph array.
struct ShapedLineSlice {
    uint32_t glyph_start = 0; // Inclusive start index into segment.shaped.glyphs
    uint32_t glyph_end = 0;   // Exclusive end index into segment.shaped.glyphs
    float width_px = 0.0f;    // Measured visual width of this line in pixels
};

struct ShapedParagraphSegment {
    std::string text;
    render::ShapedText shaped;
    std::vector<ShapedLineSlice> lines;
};

// Shared shaped paragraph cached during LayoutEngine measurement (YGMeasureFunc)
// and reused by Painter to avoid shaping the same text twice per frame.
struct CachedShapedParagraph {
    std::string text;
    std::string font_family;
    std::string font_weight;
    std::string font_style;
    std::string lang;
    float font_size = 0.0f;
    float letter_spacing_em = 0.0f;
    float word_spacing_px = 0.0f;
    dom::CSSWhiteSpace white_space = dom::CSSWhiteSpace::Normal;
    bool has_forced_newlines = false;
    float wrap_width_px = -1.0f;
    std::vector<ShapedParagraphSegment> segments;
    float scale_to_pixels = 0.0f;
    float ascent_units = 0.0f;
    float descent_units = 0.0f;
    float line_height_units = 0.0f;
    uint32_t units_per_em = 0;
    uint64_t font_generation = 0;
    bool valid = false;

    bool matches(const std::string& req_text,
                 const dom::ComputedStyle& style,
                 float req_font_size,
                 const std::string& req_lang) const;
};

// Yoga-based layout engine
class Engine {
public:
    Engine();
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Calculate layout for DOM tree
    void calculateLayout(dom::DOMNodePtr root, float width, float height);

    float getViewportWidth() const { return viewport_width_; }
    float getViewportHeight() const { return viewport_height_; }

    // Get layout info for a node
    const LayoutNode* getLayout(dom::DOMNodePtr node) const;


    // Get mutable layout info (for post-layout passes like table layout)
    LayoutNode* getLayoutMutable(dom::DOMNodePtr node);

    // Update layout when DOM changes
    void markDirty(dom::DOMNodePtr node);

    // Clear cached shaped paragraphs and mark persistent Yoga text leaves dirty after font updates.
    void invalidateTextLayoutForFontChange();

    // Get the dirty region (union of all changed areas)
    const DirtyRect& getDirtyRect() const { return dirty_rect_; }
    bool hasDirtyRegion() const { return !dirty_rect_.isEmpty(); }

    // Internal callback target for Yoga leaf text measurement (uses member text_shaper_).
    void measureTextLeafNode(const dom::DOMNode* dom_node,
                             float width, int width_mode,
                             float height, int height_mode,
                             float& out_width, float& out_height);

    // Query a shaped paragraph cached during layout for reuse by Painter.
    // Returns nullptr if no matching cached entry exists for `dom_node`.
    const CachedShapedParagraph* getCachedShapedParagraph(const dom::DOMNode* dom_node,
                                                          const std::string& normalized_text,
                                                          const dom::ComputedStyle& style,
                                                          float font_size,
                                                          const std::string& lang) const;

    size_t getCachedShapedParagraphCount() const { return shaped_paragraphs_.size(); }

private:
    YGConfig* yoga_config = nullptr;
    YGNode* default_style_node_ = nullptr;
    YGNode* scratch_style_node_ = nullptr;
    render::TextShaper text_shaper_;
    std::unordered_map<void*, std::unique_ptr<LayoutNode>> layout_cache;
    std::unordered_map<const void*, CachedShapedParagraph> shaped_paragraphs_;
    DirtyRect dirty_rect_;  // Accumulates all regions that changed this frame

    // Persistent incremental Yoga tree tracking
    float last_layout_width_ = -1.0f;
    float last_layout_height_ = -1.0f;
    float last_root_font_size_ = -1.0f;
    bool force_full_sync_ = false;
    std::weak_ptr<dom::DOMNode> last_root_dom_;

    // Anonymous block wrappers: maps an anonymous YGNode* to its inline-level DOM children.
    // Created when a block container has mixed block + inline-level children (CSS anonymous
    // block box generation). The anonymous wrapper uses row + wrap direction so that
    // consecutive inline-level elements are laid out horizontally.
    struct AnonBlockInfo {
        YGNode* yoga_node = nullptr;
        dom::DOMNodePtr parent;  // The DOM parent that owns this anonymous wrapper
        std::vector<dom::DOMNodePtr> children;
    };
    std::vector<AnonBlockInfo> anon_blocks_;

    // Phantom Yoga nodes injected for inline ::before pseudo-elements in block containers.
    // Maps phantom YGNode* -> owning parent DOMNode* so they can be cleaned up per-owner.
    std::unordered_map<YGNode*, void*> pseudo_before_phantom_owners_;

    // Viewport size for resolving vw/vh units during Yoga style mapping
    float viewport_width_ = 0.0f;
    float viewport_height_ = 0.0f;
    float root_font_size_ = 16.0f;

    // Persistent Yoga tree synchronization and style mapping
    YGNode* syncYogaSubtree(const dom::DOMNodePtr& dom_node,
                            const dom::DOMNodePtr& layout_root_dom,
                            float root_width, float root_height,
                            bool full_sync,
                            std::unordered_map<void*, dom::DOMNodePtr>& live_nodes,
                            std::unordered_set<void*>& live_cache_keys);
    void syncChildYogaNodes(const dom::DOMNodePtr& dom_node,
                            YGNode* yoga_node,
                            const dom::DOMNodePtr& layout_root_dom,
                            float root_width, float root_height,
                            bool full_sync,
                            std::unordered_map<void*, dom::DOMNodePtr>& live_nodes,
                            std::unordered_set<void*>& live_cache_keys);
    void collectDesiredChildYogaNodes(const dom::DOMNodePtr& dom_node,
                                      const dom::DOMNodePtr& aux_owner_dom,
                                      const dom::DOMNodePtr& layout_root_dom,
                                      float root_width, float root_height,
                                      bool full_sync,
                                      std::unordered_map<void*, dom::DOMNodePtr>& live_nodes,
                                      std::unordered_set<void*>& live_cache_keys,
                                      std::vector<YGNode*>& desired_children);
    void markSubtreeLive(const dom::DOMNodePtr& dom_node,
                         std::unordered_map<void*, dom::DOMNodePtr>& live_nodes,
                         std::unordered_set<void*>& live_cache_keys) const;
    void freeOwnedAuxYogaNodes(void* owner_dom_ptr);

    void applyDOMStylesToYoga(dom::DOMNodePtr dom_node, YGNode* yoga_node, bool uses_text_measure = false);
    void mapComputedStylesToYoga(const dom::ComputedStyle& style, YGNode* yoga_node,
                                float parent_content_width_px, float parent_content_height_px);


    // CSS unit conversion
    float parsePixelValue(const dom::CSSValue& value, float parent_size = 0);
    float parsePercentValue(const dom::CSSValue& value, float parent_size);

    // Cleanup & ABA-safe layout_cache entry management
    static bool layoutEntryMatchesOwner(const LayoutNode* ln, const dom::DOMNodePtr& dom_node) noexcept;
    void releaseLayoutNodeResources(LayoutNode* ln);
    LayoutNode* ensureLayoutEntry(const dom::DOMNodePtr& dom_node);
    void evictStaleLayoutEntry(const dom::DOMNodePtr& dom_node);
    void destroyYogaNode(YGNode* node);

    // Block formatting context layout (margin: auto centering, etc.)
    void layoutBlockFormattingContext(dom::DOMNodePtr root);

    // Inline formatting context layout
    void layoutInlineFormattingContexts(dom::DOMNodePtr root);

    // Positioned layout (position: absolute)
    void layoutPositionedElements(dom::DOMNodePtr root);

    // Sticky positioning layout (position: sticky)
    void layoutStickyElements(dom::DOMNodePtr root);

    // Grid layout post-pass
    void layoutGridElements(dom::DOMNodePtr root);
    void layoutSingleGrid(const dom::DOMNodePtr& grid_container);

    // Table layout post-pass
    void layoutTableElements(dom::DOMNodePtr root);
    void layoutSingleTable(const dom::DOMNodePtr& table_node);
    void computeColumnWidths(const dom::DOMNodePtr& table_node,
                            const std::vector<dom::DOMNodePtr>& rows,
                            size_t num_cols, bool is_fixed, float spacing_x,
                            std::vector<float>& col_widths);
    void positionTableCells(const dom::DOMNodePtr& table_node,
                           const std::vector<dom::DOMNodePtr>& rows,
                           const std::vector<float>& col_widths,
                           float spacing_x, float spacing_y, bool is_collapse);
    void updateRowGroupLayouts(const dom::DOMNodePtr& table_node);

    // Third-pass sibling Y adjustment helpers
    void shiftSubtreeY(const dom::DOMNodePtr& n, float dy);
    void shiftSubtreeXY(const dom::DOMNodePtr& n, float dx, float dy, bool skip_fixed_descendants);
    void shiftAnonWrapperY(const AnonBlockInfo& ab, float dy);
    void adjustSiblingYPositions(const dom::DOMNodePtr& node,
                                 LayoutNode* layout,
                                 const dom::ComputedStyle& style);

    // When a post-pass changes a block's height (e.g. table layout), Yoga's sibling positions
    // can leave large gaps. Compact subsequent normal-flow siblings back to the minimal
    // non-overlapping positions.
    void compactNormalFlowSiblingsAfter(const dom::DOMNodePtr& start_node);
};

} // namespace dong::layout
