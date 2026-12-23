#pragma once

#include "../../include/dong_dom_abi.h"
#include "atom_table.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace dong::dom {

// Per-node dirty / membership flags stored in NodeHeader::flags.
enum NodeHeaderFlags : uint8_t {
    kNodeFlagNone        = 0,
    kNodeFlagDirtyStyle  = 1u << 0,
    kNodeFlagDirtyLayout = 1u << 1,
    kNodeFlagDirtyPaint  = 1u << 2,
    kNodeFlagInDocument  = 1u << 3,
    kNodeFlagHasPseudo   = 1u << 4,
};

// Dynamic interaction / structural state flags stored in ElementData::state_flags.
enum ElementStateFlags : uint32_t {
    kElemStateNone     = 0,
    kElemStateHover    = 1u << 0,
    kElemStateFocus    = 1u << 1,
    kElemStateActive   = 1u << 2,
    kElemStateDisabled = 1u << 3,
    kElemStateChecked  = 1u << 4,
    kElemStateSelected = 1u << 5,
    kElemStateOpen     = 1u << 6,
    kElemStateReadonly = 1u << 7,
};

// Compact 32-byte intrusive tree header shared by every DOM node kind.
// Slot 0 is reserved as the null sentinel (generation 0, kind Invalid).
struct NodeHeader {
    uint32_t generation = 0;    // 0 = free/never allocated; 0xFFFFFFFF reserved for temp handles
    uint32_t data_index = 0;    // Pool index for Element/Text/Comment; next free slot when dead
    uint32_t parent = 0;        // Slot index (0 = none)
    uint32_t first_child = 0;   // Slot index (0 = none)
    uint32_t last_child = 0;    // Slot index (0 = none)
    uint32_t prev_sibling = 0;  // Slot index (0 = none)
    uint32_t next_sibling = 0;  // Slot index (0 = none)
    DongNodeKind kind = DONG_NODE_INVALID;
    uint8_t flags = kNodeFlagNone;
    uint16_t reserved = 0;
};
static_assert(sizeof(NodeHeader) == 32, "NodeHeader must be <= 32 bytes");
static_assert(alignof(NodeHeader) == 4, "NodeHeader align must be 4");

// Arena-pooled attribute record (16 bytes; value bytes stored in string_storage_).
struct AttrEntry {
    DongAtomId name = DONG_ATOM_INVALID;
    uint32_t val_offset = 0;
    uint32_t val_len = 0;
    uint32_t val_cap = 0;
};
static_assert(sizeof(AttrEntry) == 16, "AttrEntry must be 16 bytes");

// Polymorphic payload for Element and PseudoElement nodes (48 bytes).
// Variable-length class atoms, attributes, and value strings live in contiguous
// arena pools with power-of-two free-list recycling (zero heap alloc per node).
struct ElementData {
    DongAtomId tag = DONG_ATOM_INVALID;
    DongAtomId id_atom = DONG_ATOM_INVALID;
    uint32_t style_index = 0;          // External ComputedStyleCore pool index (0 = unassigned)
    uint32_t pseudo_before = 0;        // Node slot index (0 = none)
    uint32_t pseudo_after = 0;         // Node slot index (0 = none)
    uint32_t pseudo_marker = 0;        // Node slot index (0 = none)
    uint32_t class_offset = 0;         // Offset into class_pool_
    uint32_t attr_offset = 0;          // Offset into attr_pool_
    uint16_t class_count = 0;
    uint16_t class_cap = 0;
    uint16_t attr_count = 0;
    uint16_t attr_cap = 0;
    uint32_t state_flags = kElemStateNone;
    uint32_t inline_style_offset = 0;  // Optional inline declaration slice (0 = none)
};
static_assert(sizeof(ElementData) == 48, "ElementData must be 48 bytes");

// Polymorphic payload for Text nodes (16 bytes: NO ComputedStyle, NO attributes).
struct TextData {
    uint32_t text_offset = 0;
    uint32_t text_len = 0;
    uint32_t text_cap = 0;
    uint32_t layout_cache_id = 0;
};
static_assert(sizeof(TextData) == 16, "TextData must be 16 bytes");

// Polymorphic payload for Comment nodes (12 bytes).
struct CommentData {
    uint32_t text_offset = 0;
    uint32_t text_len = 0;
    uint32_t text_cap = 0;
};
static_assert(sizeof(CommentData) == 12, "CommentData must be 12 bytes");

struct ArenaMemoryStats {
    size_t alive_nodes = 0;
    size_t alive_elements = 0;
    size_t alive_texts = 0;
    size_t alive_comments = 0;
    size_t header_bytes = 0;
    size_t element_bytes = 0;
    size_t text_bytes = 0;
    size_t comment_bytes = 0;
    size_t pool_bytes = 0;     // class_pool_ + attr_pool_ + string_storage_ + id_map_
    size_t atom_bytes = 0;
    size_t total_used_bytes = 0;
    size_t total_capacity_bytes = 0;
};

// Per-EngineView generational DOM arena (zero std::shared_ptr, zero globals).
// All handles validate in O(1) against slot bounds and generation counter.
class DOMArena {
public:
    static constexpr uint32_t kNullIndex = 0u;

    DOMArena();
    ~DOMArena();

    DOMArena(const DOMArena&) = delete;
    DOMArena& operator=(const DOMArena&) = delete;
    DOMArena(DOMArena&&) noexcept = default;
    DOMArena& operator=(DOMArena&&) noexcept = default;

    AtomTable& atoms() noexcept { return atoms_; }
    const AtomTable& atoms() const noexcept { return atoms_; }

    // Node creation / destruction
    DongNodeHandle createDocument();
    DongNodeHandle createDocumentFragment();
    DongNodeHandle createElement(DongAtomId tag_atom);
    DongNodeHandle createElement(std::string_view tag_name);
    DongNodeHandle createPseudoElement(DongAtomId tag_atom);
    DongNodeHandle createText(std::string_view utf8);
    DongNodeHandle createComment(std::string_view utf8);

    // Recursively unlinks and destroys node + descendants (iterative; bumps generation).
    DongResult destroyNode(DongNodeHandle handle);

    // O(1) generational validation
    bool isAlive(DongNodeHandle handle) const noexcept;
    DongResult validateHandle(DongNodeHandle handle) const noexcept;
    DongNodeKind nodeKind(DongNodeHandle handle) const noexcept;

    // Header / polymorphic data accessors (returns nullptr if stale/invalid/wrong kind)
    NodeHeader* getHeader(DongNodeHandle handle) noexcept;
    const NodeHeader* getHeader(DongNodeHandle handle) const noexcept;
    ElementData* getElement(DongNodeHandle handle) noexcept;
    const ElementData* getElement(DongNodeHandle handle) const noexcept;
    TextData* getTextData(DongNodeHandle handle) noexcept;
    const TextData* getTextData(DongNodeHandle handle) const noexcept;

    // Direct slot helpers for internal tree/style walkers
    uint32_t slotBound() const noexcept { return static_cast<uint32_t>(nodes_.size()); }
    const NodeHeader* headerBySlot(uint32_t slot) const noexcept;
    const ElementData* elementBySlot(uint32_t slot) const noexcept;
    DongNodeHandle handleBySlot(uint32_t slot) const noexcept;

    // O(1) intrusive doubly-linked tree operations
    DongResult appendChild(DongNodeHandle parent, DongNodeHandle child);
    DongResult insertBefore(DongNodeHandle parent, DongNodeHandle child, DongNodeHandle ref_child);
    DongResult remove(DongNodeHandle node);
    DongResult clearChildren(DongNodeHandle parent);

    DongNodeHandle parent(DongNodeHandle node) const noexcept;
    DongNodeHandle firstChild(DongNodeHandle node) const noexcept;
    DongNodeHandle lastChild(DongNodeHandle node) const noexcept;
    DongNodeHandle prevSibling(DongNodeHandle node) const noexcept;
    DongNodeHandle nextSibling(DongNodeHandle node) const noexcept;
    size_t childCount(DongNodeHandle node) const noexcept;

    // Text / comment content
    DongResult setText(DongNodeHandle node, std::string_view utf8);
    DongResult getText(DongNodeHandle node, std::string_view* out_utf8) const noexcept;

    // Element attributes (setting BuiltinAtom::Id updates id_atom & O(1) id index)
    DongResult setAttr(DongNodeHandle node, DongAtomId name_atom, std::string_view value);
    DongResult getAttr(DongNodeHandle node, DongAtomId name_atom, std::string_view* out_value) const noexcept;
    DongResult removeAttr(DongNodeHandle node, DongAtomId name_atom);
    std::span<const AttrEntry> attrs(DongNodeHandle node) const noexcept;

    // Element class atoms
    DongResult setClasses(DongNodeHandle node, std::span<const DongAtomId> class_atoms);
    DongResult addClass(DongNodeHandle node, DongAtomId class_atom);
    DongResult removeClass(DongNodeHandle node, DongAtomId class_atom);
    bool hasClass(DongNodeHandle node, DongAtomId class_atom) const noexcept;
    std::span<const DongAtomId> classes(DongNodeHandle node) const noexcept;

    // Element state flags & style pool index
    DongResult setStateFlag(DongNodeHandle node, ElementStateFlags flag, bool enabled);
    bool hasStateFlag(DongNodeHandle node, ElementStateFlags flag) const noexcept;
    DongResult setStyleIndex(DongNodeHandle node, uint32_t style_index);
    uint32_t styleIndex(DongNodeHandle node) const noexcept;

    // Fast ID lookup
    DongNodeHandle queryId(DongAtomId id_atom) const noexcept;
    DongNodeHandle queryId(std::string_view id_utf8) const noexcept;

    // Dirty flags
    DongResult markDirty(DongNodeHandle node, uint8_t dirty_mask);
    DongResult clearDirty(DongNodeHandle node, uint8_t dirty_mask);

    // Memory telemetry
    ArenaMemoryStats memoryStats() const noexcept;

    // Reserve capacity ahead of bulk HTML parsing
    void reserveNodes(size_t elements, size_t texts);

private:
    static constexpr uint32_t kNumBuckets = 8; // class/attr: 1..128, string: 4..512

    struct IdSlot {
        DongAtomId id_atom = DONG_ATOM_INVALID;
        uint32_t node_slot = 0;
    };

    uint32_t allocNodeSlot(DongNodeKind kind, uint32_t data_index);
    void freeNodeSlot(uint32_t slot);
    uint32_t allocElementData(DongAtomId tag_atom);
    void freeElementData(uint32_t data_index);
    uint32_t allocTextData(std::string_view utf8);
    void freeTextData(uint32_t data_index);
    uint32_t allocCommentData(std::string_view utf8);
    void freeCommentData(uint32_t data_index);

    void unlinkSlot(uint32_t child_slot);
    bool isAncestorOrSelf(uint32_t maybe_ancestor, uint32_t node) const noexcept;
    void propagateInDocument(uint32_t root_slot, bool in_doc);
    void unregisterSubtreeIds(uint32_t root_slot);

    struct FreeBlock {
        uint32_t offset = 0;
        uint32_t cap = 0;
    };

    // Pooled string / class / attr allocation with power-of-two bucket + large-block reuse
    static uint32_t roundCap(uint32_t need, uint32_t min_cap) noexcept;
    static int bucketIndex(uint32_t cap) noexcept;
    static bool popLargeBlock(std::vector<FreeBlock>& list, uint32_t need, uint32_t max_slack, FreeBlock* out) noexcept;

    uint32_t allocString(std::string_view sv, uint32_t* out_cap);
    void freeString(uint32_t offset, uint32_t cap);

    uint32_t allocClasses(uint32_t need, uint16_t* out_cap);
    void freeClasses(uint32_t offset, uint16_t cap);

    uint32_t allocAttrs(uint32_t need, uint16_t* out_cap);
    void freeAttrs(uint32_t offset, uint16_t cap);

    // Flat open-addressing ID index (avoids std::unordered_map per-node heap overhead)
    void idMapSet(DongAtomId id_atom, uint32_t node_slot);
    void idMapErase(DongAtomId id_atom, uint32_t node_slot);
    void idMapRehash(size_t new_cap);

    // Helper for internal class mutation when BuiltinAtom::Class attr is set? Keep explicit API.
    uint32_t alive_elements_ = 0;
    uint32_t alive_texts_ = 0;
    uint32_t alive_comments_ = 0;
    uint32_t alive_other_ = 0;

    uint32_t free_node_head_ = 0;
    uint32_t free_elem_head_ = 0;
    uint32_t free_text_head_ = 0;
    uint32_t free_comment_head_ = 0;

    std::vector<NodeHeader> nodes_;
    std::vector<ElementData> elements_;
    std::vector<TextData> texts_;
    std::vector<CommentData> comments_;

    // Contiguous backing pools (slot 0..3 unused / sentinel offset 0 means empty)
    std::vector<DongAtomId> class_pool_;
    std::vector<AttrEntry> attr_pool_;
    std::vector<char> string_storage_;

    // Power-of-two free lists storing offsets into respective pools (0 = empty list)
    uint32_t free_class_buckets_[kNumBuckets]{};
    uint32_t free_attr_buckets_[kNumBuckets]{};
    uint32_t free_str_buckets_[kNumBuckets]{};

    // Dynamic free lists for oversized blocks (> 128 classes/attrs, > 512 string bytes)
    std::vector<FreeBlock> free_large_classes_;
    std::vector<FreeBlock> free_large_attrs_;
    std::vector<FreeBlock> free_large_strings_;

    std::vector<IdSlot> id_map_;
    uint32_t id_map_count_ = 0;
    uint32_t id_map_tombstones_ = 0;

    AtomTable atoms_;
};

} // namespace dong::dom
