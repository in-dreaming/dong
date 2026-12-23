#include "dom_arena.hpp"

#include <algorithm>
#include <cstring>
#include <string>

namespace dong::dom {

namespace {

constexpr uint32_t kMinClassCap = 1;
constexpr uint32_t kMinAttrCap = 1;
constexpr uint32_t kMinStrCap = 4;
constexpr uint32_t kMaxLargeStrPow2Cap = 1u << 20; // 1 MiB power-of-two rounding cap
constexpr uint32_t kMaxStrSlack = 4096u;
constexpr uint32_t kMaxEntrySlack = 64u;

constexpr uint32_t kIdDeletedSentinel = 0xFFFFFFFFu;

inline uint32_t nextPow2Cap(uint32_t need, uint32_t max_pow2) noexcept {
    uint32_t cap = 1u;
    while (cap < need && cap < max_pow2) {
        cap <<= 1;
    }
    return (cap < need) ? need : cap;
}

inline uint32_t nextGeneration(uint32_t gen) noexcept {
    gen += 1u;
    if (gen == 0u || gen == DONG_NODE_HANDLE_TEMP_GEN) {
        gen = 1u;
    }
    return gen;
}

inline uint32_t hashAtom(DongAtomId id) noexcept {
    uint32_t x = id;
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

} // namespace

DOMArena::DOMArena() {
    // Reserve index 0 as the invalid/null sentinel in every pool.
    nodes_.emplace_back();
    elements_.emplace_back();
    texts_.emplace_back();
    comments_.emplace_back();
    class_pool_.push_back(DONG_ATOM_INVALID);
    attr_pool_.emplace_back();
    string_storage_.push_back('\0');
}

DOMArena::~DOMArena() = default;

void DOMArena::reserveNodes(size_t elements, size_t texts) {
    nodes_.reserve(nodes_.size() + elements + texts + 1);
    elements_.reserve(elements_.size() + elements + 1);
    texts_.reserve(texts_.size() + texts + 1);
}

uint32_t DOMArena::roundCap(uint32_t need, uint32_t min_cap) noexcept {
    uint32_t cap = min_cap;
    while (cap < need && cap < (min_cap << (kNumBuckets - 1))) {
        cap <<= 1;
    }
    if (cap < need) return need;
    return cap;
}

int DOMArena::bucketIndex(uint32_t cap) noexcept {
    if (cap == 0) return -1;
    for (uint32_t i = 0; i < kNumBuckets; ++i) {
        if (cap == (1u << i)) return static_cast<int>(i);
    }
    return -1;
}

bool DOMArena::popLargeBlock(std::vector<FreeBlock>& list,
                             uint32_t need,
                             uint32_t max_slack,
                             FreeBlock* out) noexcept {
    size_t best_idx = list.size();
    uint32_t best_cap = UINT32_MAX;
    for (size_t i = 0; i < list.size(); ++i) {
        const FreeBlock& b = list[i];
        if (b.cap >= need && (b.cap / 2u <= need || (b.cap - need) <= max_slack)) {
            if (b.cap < best_cap) {
                best_cap = b.cap;
                best_idx = i;
                if (b.cap == need) break;
            }
        }
    }
    if (best_idx == list.size()) return false;
    *out = list[best_idx];
    list[best_idx] = list.back();
    list.pop_back();
    return true;
}

// ============================================================================
// Pool allocation (offset 0 = empty sentinel; free-list link stored in first u32)
// ============================================================================

uint32_t DOMArena::allocString(std::string_view sv, uint32_t* out_cap) {
    if (sv.empty() || sv.size() > static_cast<size_t>(UINT32_MAX - kMinStrCap)) {
        *out_cap = 0;
        return 0;
    }
    const uint32_t need = static_cast<uint32_t>(sv.size());
    constexpr uint32_t kMaxBucketStrCap = kMinStrCap << (kNumBuckets - 1);
    uint32_t cap = roundCap(need, kMinStrCap);
    // String buckets start at kMinStrCap (4 << i).
    int bucket = -1;
    if (need <= kMaxBucketStrCap) {
        for (uint32_t i = 0; i < kNumBuckets; ++i) {
            if (cap == (kMinStrCap << i)) {
                bucket = static_cast<int>(i);
                break;
            }
        }
    } else {
        cap = (need <= kMaxLargeStrPow2Cap) ? nextPow2Cap(need, kMaxLargeStrPow2Cap) : need;
    }

    // If sv aliases into string_storage_, save the offset so reallocation cannot dangle it.
    const bool aliases_storage =
        !string_storage_.empty() &&
        sv.data() >= string_storage_.data() &&
        sv.data() < string_storage_.data() + string_storage_.size();
    const size_t alias_offset = aliases_storage ? static_cast<size_t>(sv.data() - string_storage_.data()) : 0u;
    std::string temp_copy;
    const char* src_ptr = sv.data();

    uint32_t offset = 0;
    uint32_t actual_cap = cap;
    FreeBlock large{};
    if (bucket >= 0 && free_str_buckets_[bucket] != 0) {
        offset = free_str_buckets_[bucket];
        if (aliases_storage) {
            temp_copy.assign(sv.data(), need);
            src_ptr = temp_copy.data();
        }
        uint32_t next = 0;
        std::memcpy(&next, string_storage_.data() + offset, sizeof(next));
        free_str_buckets_[bucket] = next;
    } else if (bucket < 0 && popLargeBlock(free_large_strings_, need, kMaxStrSlack, &large)) {
        offset = large.offset;
        actual_cap = large.cap;
        if (aliases_storage) {
            temp_copy.assign(sv.data(), need);
            src_ptr = temp_copy.data();
        }
    } else {
        const size_t cur_size = string_storage_.size();
        if (cur_size > static_cast<size_t>(UINT32_MAX) - cap) {
            *out_cap = 0;
            return 0;
        }
        offset = static_cast<uint32_t>(cur_size);
        string_storage_.resize(cur_size + cap);
        if (aliases_storage) {
            src_ptr = string_storage_.data() + alias_offset;
        }
    }
    std::memmove(string_storage_.data() + offset, src_ptr, need);
    *out_cap = actual_cap;
    return offset;
}

void DOMArena::freeString(uint32_t offset, uint32_t cap) {
    if (offset == 0 || cap == 0) return;
    for (uint32_t i = 0; i < kNumBuckets; ++i) {
        if (cap == (kMinStrCap << i)) {
            const uint32_t next = free_str_buckets_[i];
            std::memcpy(string_storage_.data() + offset, &next, sizeof(next));
            free_str_buckets_[i] = offset;
            return;
        }
    }
    free_large_strings_.push_back(FreeBlock{offset, cap});
}

uint32_t DOMArena::allocClasses(uint32_t need, uint16_t* out_cap) {
    if (need == 0 || need > UINT16_MAX) {
        *out_cap = 0;
        return 0;
    }
    constexpr uint32_t kMaxBucketCap = 1u << (kNumBuckets - 1);
    const uint32_t cap = (need <= kMaxBucketCap)
        ? roundCap(need, kMinClassCap)
        : std::min<uint32_t>(nextPow2Cap(need, 1u << 15), UINT16_MAX);
    const int bucket = bucketIndex(cap);
    uint32_t offset = 0;
    uint32_t actual_cap = cap;
    FreeBlock large{};
    if (bucket >= 0 && free_class_buckets_[bucket] != 0) {
        offset = free_class_buckets_[bucket];
        free_class_buckets_[bucket] = class_pool_[offset];
    } else if (bucket < 0 && popLargeBlock(free_large_classes_, need, kMaxEntrySlack, &large)) {
        offset = large.offset;
        actual_cap = large.cap;
    } else {
        const size_t cur_size = class_pool_.size();
        if (cur_size > static_cast<size_t>(UINT32_MAX) - cap) {
            *out_cap = 0;
            return 0;
        }
        offset = static_cast<uint32_t>(cur_size);
        class_pool_.resize(cur_size + cap, DONG_ATOM_INVALID);
    }
    *out_cap = static_cast<uint16_t>(actual_cap);
    return offset;
}

void DOMArena::freeClasses(uint32_t offset, uint16_t cap) {
    if (offset == 0 || cap == 0) return;
    const int bucket = bucketIndex(cap);
    if (bucket >= 0) {
        class_pool_[offset] = free_class_buckets_[bucket];
        free_class_buckets_[bucket] = offset;
    } else {
        free_large_classes_.push_back(FreeBlock{offset, cap});
    }
}

uint32_t DOMArena::allocAttrs(uint32_t need, uint16_t* out_cap) {
    if (need == 0 || need > UINT16_MAX) {
        *out_cap = 0;
        return 0;
    }
    constexpr uint32_t kMaxBucketCap = 1u << (kNumBuckets - 1);
    const uint32_t cap = (need <= kMaxBucketCap)
        ? roundCap(need, kMinAttrCap)
        : std::min<uint32_t>(nextPow2Cap(need, 1u << 15), UINT16_MAX);
    const int bucket = bucketIndex(cap);
    uint32_t offset = 0;
    uint32_t actual_cap = cap;
    FreeBlock large{};
    if (bucket >= 0 && free_attr_buckets_[bucket] != 0) {
        offset = free_attr_buckets_[bucket];
        free_attr_buckets_[bucket] = attr_pool_[offset].val_offset;
    } else if (bucket < 0 && popLargeBlock(free_large_attrs_, need, kMaxEntrySlack, &large)) {
        offset = large.offset;
        actual_cap = large.cap;
    } else {
        const size_t cur_size = attr_pool_.size();
        if (cur_size > static_cast<size_t>(UINT32_MAX) - cap) {
            *out_cap = 0;
            return 0;
        }
        offset = static_cast<uint32_t>(cur_size);
        attr_pool_.resize(cur_size + cap);
    }
    *out_cap = static_cast<uint16_t>(actual_cap);
    return offset;
}

void DOMArena::freeAttrs(uint32_t offset, uint16_t cap) {
    if (offset == 0 || cap == 0) return;
    const int bucket = bucketIndex(cap);
    if (bucket >= 0) {
        attr_pool_[offset].val_offset = free_attr_buckets_[bucket];
        free_attr_buckets_[bucket] = offset;
    } else {
        free_large_attrs_.push_back(FreeBlock{offset, cap});
    }
}

// ============================================================================
// Flat open-addressing ID map
// ============================================================================

void DOMArena::idMapRehash(size_t new_cap) {
    std::vector<IdSlot> next(new_cap);
    const size_t mask = new_cap - 1;
    uint32_t live = 0;
    for (const IdSlot& s : id_map_) {
        if (s.id_atom == DONG_ATOM_INVALID || s.id_atom == kIdDeletedSentinel) continue;
        size_t idx = hashAtom(s.id_atom) & mask;
        while (next[idx].id_atom != DONG_ATOM_INVALID) {
            idx = (idx + 1) & mask;
        }
        next[idx] = s;
        ++live;
    }
    id_map_.swap(next);
    id_map_count_ = live;
    id_map_tombstones_ = 0;
}

void DOMArena::idMapSet(DongAtomId id_atom, uint32_t node_slot) {
    if (id_atom == DONG_ATOM_INVALID) return;
    if (id_map_.empty() ||
        (static_cast<size_t>(id_map_count_) + id_map_tombstones_ + 1u) * 10u > id_map_.size() * 7u) {
        const size_t new_cap = id_map_.empty()
            ? 32u
            : (((static_cast<size_t>(id_map_count_) + 1u) * 10u > id_map_.size() * 7u)
                   ? id_map_.size() * 2u
                   : id_map_.size());
        idMapRehash(new_cap);
    }
    const size_t mask = id_map_.size() - 1;
    size_t idx = hashAtom(id_atom) & mask;
    size_t tombstone = id_map_.size();
    while (true) {
        IdSlot& s = id_map_[idx];
        if (s.id_atom == id_atom) {
            s.node_slot = node_slot;
            return;
        }
        if (s.id_atom == kIdDeletedSentinel && tombstone == id_map_.size()) {
            tombstone = idx;
        } else if (s.id_atom == DONG_ATOM_INVALID) {
            if (tombstone != id_map_.size()) {
                id_map_[tombstone] = IdSlot{id_atom, node_slot};
                if (id_map_tombstones_ > 0) --id_map_tombstones_;
            } else {
                id_map_[idx] = IdSlot{id_atom, node_slot};
            }
            ++id_map_count_;
            return;
        }
        idx = (idx + 1) & mask;
    }
}

void DOMArena::idMapErase(DongAtomId id_atom, uint32_t node_slot) {
    if (id_atom == DONG_ATOM_INVALID || id_map_.empty()) return;
    const size_t mask = id_map_.size() - 1;
    size_t idx = hashAtom(id_atom) & mask;
    while (true) {
        IdSlot& s = id_map_[idx];
        if (s.id_atom == DONG_ATOM_INVALID) return;
        if (s.id_atom == id_atom && s.node_slot == node_slot) {
            s.id_atom = kIdDeletedSentinel;
            s.node_slot = 0;
            if (id_map_count_ > 0) --id_map_count_;
            ++id_map_tombstones_;
            return;
        }
        idx = (idx + 1) & mask;
    }
}

// ============================================================================
// Slot / polymorphic payload allocation
// ============================================================================

uint32_t DOMArena::allocNodeSlot(DongNodeKind kind, uint32_t data_index) {
    uint32_t slot = 0;
    if (free_node_head_ != 0) {
        slot = free_node_head_;
        free_node_head_ = nodes_[slot].data_index;
    } else {
        slot = static_cast<uint32_t>(nodes_.size());
        nodes_.emplace_back();
    }
    NodeHeader& h = nodes_[slot];
    h.generation = nextGeneration(h.generation);
    h.data_index = data_index;
    h.parent = 0;
    h.first_child = 0;
    h.last_child = 0;
    h.prev_sibling = 0;
    h.next_sibling = 0;
    h.kind = kind;
    h.flags = (kind == DONG_NODE_DOCUMENT) ? kNodeFlagInDocument : kNodeFlagNone;
    h.reserved = 0;
    return slot;
}

void DOMArena::freeNodeSlot(uint32_t slot) {
    NodeHeader& h = nodes_[slot];
    h.generation = nextGeneration(h.generation);
    h.kind = DONG_NODE_INVALID;
    h.flags = kNodeFlagNone;
    h.parent = 0;
    h.first_child = 0;
    h.last_child = 0;
    h.prev_sibling = 0;
    h.next_sibling = 0;
    h.data_index = free_node_head_;
    free_node_head_ = slot;
}

uint32_t DOMArena::allocElementData(DongAtomId tag_atom) {
    uint32_t idx = 0;
    if (free_elem_head_ != 0) {
        idx = free_elem_head_;
        free_elem_head_ = elements_[idx].style_index;
    } else {
        idx = static_cast<uint32_t>(elements_.size());
        elements_.emplace_back();
    }
    ElementData& e = elements_[idx];
    e = ElementData{};
    e.tag = tag_atom;
    ++alive_elements_;
    return idx;
}

void DOMArena::freeElementData(uint32_t data_index) {
    if (data_index == 0 || data_index >= elements_.size()) return;
    ElementData& e = elements_[data_index];
    freeClasses(e.class_offset, e.class_cap);
    for (uint16_t i = 0; i < e.attr_count; ++i) {
        const AttrEntry& a = attr_pool_[e.attr_offset + i];
        freeString(a.val_offset, a.val_cap);
    }
    freeAttrs(e.attr_offset, e.attr_cap);
    e = ElementData{};
    e.style_index = free_elem_head_;
    free_elem_head_ = data_index;
    if (alive_elements_ > 0) --alive_elements_;
}

uint32_t DOMArena::allocTextData(std::string_view utf8) {
    uint32_t idx = 0;
    if (free_text_head_ != 0) {
        idx = free_text_head_;
        free_text_head_ = texts_[idx].layout_cache_id;
    } else {
        idx = static_cast<uint32_t>(texts_.size());
        texts_.emplace_back();
    }
    TextData& t = texts_[idx];
    t = TextData{};
    t.text_offset = allocString(utf8, &t.text_cap);
    t.text_len = static_cast<uint32_t>(utf8.size());
    ++alive_texts_;
    return idx;
}

void DOMArena::freeTextData(uint32_t data_index) {
    if (data_index == 0 || data_index >= texts_.size()) return;
    TextData& t = texts_[data_index];
    freeString(t.text_offset, t.text_cap);
    t = TextData{};
    t.layout_cache_id = free_text_head_;
    free_text_head_ = data_index;
    if (alive_texts_ > 0) --alive_texts_;
}

uint32_t DOMArena::allocCommentData(std::string_view utf8) {
    uint32_t idx = 0;
    if (free_comment_head_ != 0) {
        idx = free_comment_head_;
        free_comment_head_ = comments_[idx].text_len;
    } else {
        idx = static_cast<uint32_t>(comments_.size());
        comments_.emplace_back();
    }
    CommentData& c = comments_[idx];
    c = CommentData{};
    c.text_offset = allocString(utf8, &c.text_cap);
    c.text_len = static_cast<uint32_t>(utf8.size());
    ++alive_comments_;
    return idx;
}

void DOMArena::freeCommentData(uint32_t data_index) {
    if (data_index == 0 || data_index >= comments_.size()) return;
    CommentData& c = comments_[data_index];
    freeString(c.text_offset, c.text_cap);
    c = CommentData{};
    c.text_len = free_comment_head_;
    free_comment_head_ = data_index;
    if (alive_comments_ > 0) --alive_comments_;
}

// ============================================================================
// Public node lifecycle
// ============================================================================

DongNodeHandle DOMArena::createDocument() {
    const uint32_t slot = allocNodeSlot(DONG_NODE_DOCUMENT, 0);
    ++alive_other_;
    return DongNodeHandle{slot, nodes_[slot].generation};
}

DongNodeHandle DOMArena::createDocumentFragment() {
    const uint32_t slot = allocNodeSlot(DONG_NODE_DOCUMENT_FRAGMENT, 0);
    ++alive_other_;
    return DongNodeHandle{slot, nodes_[slot].generation};
}

DongNodeHandle DOMArena::createElement(DongAtomId tag_atom) {
    const uint32_t elem_idx = allocElementData(tag_atom);
    const uint32_t slot = allocNodeSlot(DONG_NODE_ELEMENT, elem_idx);
    return DongNodeHandle{slot, nodes_[slot].generation};
}

DongNodeHandle DOMArena::createElement(std::string_view tag_name) {
    return createElement(atoms_.internAsciiLower(tag_name));
}

DongNodeHandle DOMArena::createPseudoElement(DongAtomId tag_atom) {
    const uint32_t elem_idx = allocElementData(tag_atom);
    const uint32_t slot = allocNodeSlot(DONG_NODE_PSEUDO_ELEMENT, elem_idx);
    return DongNodeHandle{slot, nodes_[slot].generation};
}

DongNodeHandle DOMArena::createText(std::string_view utf8) {
    const uint32_t txt_idx = allocTextData(utf8);
    const uint32_t slot = allocNodeSlot(DONG_NODE_TEXT, txt_idx);
    return DongNodeHandle{slot, nodes_[slot].generation};
}

DongNodeHandle DOMArena::createComment(std::string_view utf8) {
    const uint32_t cmt_idx = allocCommentData(utf8);
    const uint32_t slot = allocNodeSlot(DONG_NODE_COMMENT, cmt_idx);
    return DongNodeHandle{slot, nodes_[slot].generation};
}

DongResult DOMArena::destroyNode(DongNodeHandle handle) {
    const DongResult vr = validateHandle(handle);
    if (vr != DONG_RESULT_OK) return vr;

    unlinkSlot(handle.index);

    // Iterative post-order destruction (safe on arbitrarily deep trees).
    std::vector<uint32_t> stack;
    stack.push_back(handle.index);
    while (!stack.empty()) {
        const uint32_t slot = stack.back();
        stack.pop_back();
        const NodeHeader& h = nodes_[slot];
        if (h.kind == DONG_NODE_INVALID) continue;

        uint32_t child = h.first_child;
        while (child != 0) {
            const uint32_t next = nodes_[child].next_sibling;
            stack.push_back(child);
            child = next;
        }

        if (h.kind == DONG_NODE_PSEUDO_ELEMENT && h.parent != 0 && h.parent < nodes_.size()) {
            const NodeHeader& ph = nodes_[h.parent];
            if (ph.kind == DONG_NODE_ELEMENT && ph.data_index != 0) {
                ElementData& pe = elements_[ph.data_index];
                if (pe.pseudo_before == slot) pe.pseudo_before = 0;
                if (pe.pseudo_after == slot) pe.pseudo_after = 0;
                if (pe.pseudo_marker == slot) pe.pseudo_marker = 0;
            }
        }
        if (h.kind == DONG_NODE_ELEMENT || h.kind == DONG_NODE_PSEUDO_ELEMENT) {
            const ElementData& e = elements_[h.data_index];
            if (e.pseudo_before != 0) stack.push_back(e.pseudo_before);
            if (e.pseudo_after != 0) stack.push_back(e.pseudo_after);
            if (e.pseudo_marker != 0) stack.push_back(e.pseudo_marker);
            if (e.id_atom != DONG_ATOM_INVALID && (h.flags & kNodeFlagInDocument) != 0) {
                idMapErase(e.id_atom, slot);
            }
            freeElementData(h.data_index);
        } else if (h.kind == DONG_NODE_TEXT) {
            freeTextData(h.data_index);
        } else if (h.kind == DONG_NODE_COMMENT) {
            freeCommentData(h.data_index);
        } else if (alive_other_ > 0) {
            --alive_other_;
        }
        freeNodeSlot(slot);
    }
    return DONG_RESULT_OK;
}

// ============================================================================
// Validation & accessors
// ============================================================================

DongResult DOMArena::validateHandle(DongNodeHandle handle) const noexcept {
    if (handle.index == 0 || handle.generation == 0 ||
        handle.generation == DONG_NODE_HANDLE_TEMP_GEN ||
        handle.index >= nodes_.size()) {
        return DONG_RESULT_ERR_INVALID_HANDLE;
    }
    const NodeHeader& h = nodes_[handle.index];
    if (h.generation != handle.generation || h.kind == DONG_NODE_INVALID) {
        return DONG_RESULT_ERR_STALE_HANDLE;
    }
    return DONG_RESULT_OK;
}

bool DOMArena::isAlive(DongNodeHandle handle) const noexcept {
    return validateHandle(handle) == DONG_RESULT_OK;
}

DongNodeKind DOMArena::nodeKind(DongNodeHandle handle) const noexcept {
    if (!isAlive(handle)) return DONG_NODE_INVALID;
    return nodes_[handle.index].kind;
}

NodeHeader* DOMArena::getHeader(DongNodeHandle handle) noexcept {
    return isAlive(handle) ? &nodes_[handle.index] : nullptr;
}

const NodeHeader* DOMArena::getHeader(DongNodeHandle handle) const noexcept {
    return isAlive(handle) ? &nodes_[handle.index] : nullptr;
}

ElementData* DOMArena::getElement(DongNodeHandle handle) noexcept {
    NodeHeader* h = getHeader(handle);
    if (!h || (h->kind != DONG_NODE_ELEMENT && h->kind != DONG_NODE_PSEUDO_ELEMENT)) {
        return nullptr;
    }
    return &elements_[h->data_index];
}

const ElementData* DOMArena::getElement(DongNodeHandle handle) const noexcept {
    const NodeHeader* h = getHeader(handle);
    if (!h || (h->kind != DONG_NODE_ELEMENT && h->kind != DONG_NODE_PSEUDO_ELEMENT)) {
        return nullptr;
    }
    return &elements_[h->data_index];
}

TextData* DOMArena::getTextData(DongNodeHandle handle) noexcept {
    NodeHeader* h = getHeader(handle);
    if (!h || h->kind != DONG_NODE_TEXT) return nullptr;
    return &texts_[h->data_index];
}

const TextData* DOMArena::getTextData(DongNodeHandle handle) const noexcept {
    const NodeHeader* h = getHeader(handle);
    if (!h || h->kind != DONG_NODE_TEXT) return nullptr;
    return &texts_[h->data_index];
}

const NodeHeader* DOMArena::headerBySlot(uint32_t slot) const noexcept {
    if (slot == 0 || slot >= nodes_.size() || nodes_[slot].kind == DONG_NODE_INVALID) {
        return nullptr;
    }
    return &nodes_[slot];
}

const ElementData* DOMArena::elementBySlot(uint32_t slot) const noexcept {
    const NodeHeader* h = headerBySlot(slot);
    if (!h || (h->kind != DONG_NODE_ELEMENT && h->kind != DONG_NODE_PSEUDO_ELEMENT)) {
        return nullptr;
    }
    return &elements_[h->data_index];
}

DongNodeHandle DOMArena::handleBySlot(uint32_t slot) const noexcept {
    const NodeHeader* h = headerBySlot(slot);
    if (!h) return DONG_NODE_HANDLE_INVALID;
    return DongNodeHandle{slot, h->generation};
}

// ============================================================================
// O(1) tree operations
// ============================================================================

void DOMArena::unlinkSlot(uint32_t child_slot) {
    NodeHeader& ch = nodes_[child_slot];
    const uint32_t par = ch.parent;
    if (par == 0) return;

    NodeHeader& ph = nodes_[par];
    if (ch.prev_sibling != 0) {
        nodes_[ch.prev_sibling].next_sibling = ch.next_sibling;
    } else if (ph.first_child == child_slot) {
        ph.first_child = ch.next_sibling;
    }
    if (ch.next_sibling != 0) {
        nodes_[ch.next_sibling].prev_sibling = ch.prev_sibling;
    } else if (ph.last_child == child_slot) {
        ph.last_child = ch.prev_sibling;
    }
    ch.parent = 0;
    ch.prev_sibling = 0;
    ch.next_sibling = 0;
    propagateInDocument(child_slot, false);
}

bool DOMArena::isAncestorOrSelf(uint32_t maybe_ancestor, uint32_t node) const noexcept {
    uint32_t cur = node;
    while (cur != 0) {
        if (cur == maybe_ancestor) return true;
        cur = nodes_[cur].parent;
    }
    return false;
}

void DOMArena::unregisterSubtreeIds(uint32_t root_slot) {
    if (root_slot == 0 || root_slot >= nodes_.size()) return;
    std::vector<uint32_t> stack;
    stack.push_back(root_slot);
    while (!stack.empty()) {
        const uint32_t slot = stack.back();
        stack.pop_back();
        const NodeHeader& h = nodes_[slot];
        if (h.kind == DONG_NODE_INVALID) continue;
        if (h.kind == DONG_NODE_ELEMENT || h.kind == DONG_NODE_PSEUDO_ELEMENT) {
            const ElementData& e = elements_[h.data_index];
            if (e.id_atom != DONG_ATOM_INVALID) idMapErase(e.id_atom, slot);
            if (e.pseudo_before != 0) stack.push_back(e.pseudo_before);
            if (e.pseudo_after != 0) stack.push_back(e.pseudo_after);
            if (e.pseudo_marker != 0) stack.push_back(e.pseudo_marker);
        }
        for (uint32_t c = h.first_child; c != 0; c = nodes_[c].next_sibling) {
            stack.push_back(c);
        }
    }
}

void DOMArena::propagateInDocument(uint32_t root_slot, bool in_doc) {
    if (((nodes_[root_slot].flags & kNodeFlagInDocument) != 0) == in_doc) return;
    std::vector<uint32_t> stack;
    stack.push_back(root_slot);
    while (!stack.empty()) {
        const uint32_t slot = stack.back();
        stack.pop_back();
        NodeHeader& h = nodes_[slot];
        if (h.kind == DONG_NODE_INVALID) continue;
        if (in_doc) h.flags |= kNodeFlagInDocument;
        else h.flags &= static_cast<uint8_t>(~kNodeFlagInDocument);
        if (h.kind == DONG_NODE_ELEMENT || h.kind == DONG_NODE_PSEUDO_ELEMENT) {
            const ElementData& e = elements_[h.data_index];
            if (e.id_atom != DONG_ATOM_INVALID) {
                if (in_doc) idMapSet(e.id_atom, slot);
                else idMapErase(e.id_atom, slot);
            }
            if (e.pseudo_before != 0) stack.push_back(e.pseudo_before);
            if (e.pseudo_after != 0) stack.push_back(e.pseudo_after);
            if (e.pseudo_marker != 0) stack.push_back(e.pseudo_marker);
        }
        for (uint32_t c = h.first_child; c != 0; c = nodes_[c].next_sibling) {
            stack.push_back(c);
        }
    }
}

DongResult DOMArena::appendChild(DongNodeHandle parent, DongNodeHandle child) {
    return insertBefore(parent, child, DONG_NODE_HANDLE_INVALID);
}

DongResult DOMArena::insertBefore(DongNodeHandle parent, DongNodeHandle child, DongNodeHandle ref_child) {
    DongResult vr = validateHandle(parent);
    if (vr != DONG_RESULT_OK) return vr;
    vr = validateHandle(child);
    if (vr != DONG_RESULT_OK) return vr;

    const NodeHeader& ph_check = nodes_[parent.index];
    if (ph_check.kind != DONG_NODE_DOCUMENT &&
        ph_check.kind != DONG_NODE_DOCUMENT_FRAGMENT &&
        ph_check.kind != DONG_NODE_ELEMENT &&
        ph_check.kind != DONG_NODE_PSEUDO_ELEMENT) {
        return DONG_RESULT_ERR_TYPE_MISMATCH;
    }
    const NodeHeader& ch_check = nodes_[child.index];
    if (ch_check.kind == DONG_NODE_DOCUMENT ||
        ch_check.kind == DONG_NODE_DOCUMENT_FRAGMENT) {
        return DONG_RESULT_ERR_TYPE_MISMATCH;
    }
    if (isAncestorOrSelf(child.index, parent.index)) {
        return DONG_RESULT_ERR_CYCLE_DETECTED;
    }

    const bool has_ref = (ref_child.index != 0 || ref_child.generation != 0);
    if (has_ref) {
        vr = validateHandle(ref_child);
        if (vr != DONG_RESULT_OK) return vr;
        if (nodes_[ref_child.index].parent != parent.index) {
            return DONG_RESULT_ERR_INVALID_ARG;
        }
        if (ref_child.index == child.index) return DONG_RESULT_OK;
    }

    unlinkSlot(child.index);

    NodeHeader& ph = nodes_[parent.index];
    NodeHeader& ch = nodes_[child.index];
    ch.parent = parent.index;

    if (!has_ref) {
        ch.prev_sibling = ph.last_child;
        ch.next_sibling = 0;
        if (ph.last_child != 0) {
            nodes_[ph.last_child].next_sibling = child.index;
        } else {
            ph.first_child = child.index;
        }
        ph.last_child = child.index;
    } else {
        NodeHeader& rh = nodes_[ref_child.index];
        const uint32_t prev = rh.prev_sibling;
        ch.prev_sibling = prev;
        ch.next_sibling = ref_child.index;
        rh.prev_sibling = child.index;
        if (prev != 0) {
            nodes_[prev].next_sibling = child.index;
        } else {
            ph.first_child = child.index;
        }
    }

    if ((ph.flags & kNodeFlagInDocument) != 0) {
        propagateInDocument(child.index, true);
    }
    ph.flags |= (kNodeFlagDirtyLayout | kNodeFlagDirtyPaint);
    ch.flags |= (kNodeFlagDirtyStyle | kNodeFlagDirtyLayout | kNodeFlagDirtyPaint);
    return DONG_RESULT_OK;
}

DongResult DOMArena::remove(DongNodeHandle node) {
    const DongResult vr = validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    const uint32_t par = nodes_[node.index].parent;
    const bool was_in_doc = (nodes_[node.index].flags & kNodeFlagInDocument) != 0;
    if (par != 0) {
        nodes_[par].flags |= (kNodeFlagDirtyLayout | kNodeFlagDirtyPaint);
    }
    unlinkSlot(node.index);
    if (par == 0 || !was_in_doc) {
        unregisterSubtreeIds(node.index);
    }
    return DONG_RESULT_OK;
}

DongResult DOMArena::clearChildren(DongNodeHandle parent) {
    const DongResult vr = validateHandle(parent);
    if (vr != DONG_RESULT_OK) return vr;
    uint32_t child = nodes_[parent.index].first_child;
    while (child != 0) {
        const uint32_t next = nodes_[child].next_sibling;
        const DongNodeHandle ch = handleBySlot(child);
        destroyNode(ch);
        child = next;
    }
    nodes_[parent.index].flags |= (kNodeFlagDirtyLayout | kNodeFlagDirtyPaint);
    return DONG_RESULT_OK;
}

DongNodeHandle DOMArena::parent(DongNodeHandle node) const noexcept {
    const NodeHeader* h = getHeader(node);
    return h ? handleBySlot(h->parent) : DONG_NODE_HANDLE_INVALID;
}

DongNodeHandle DOMArena::firstChild(DongNodeHandle node) const noexcept {
    const NodeHeader* h = getHeader(node);
    return h ? handleBySlot(h->first_child) : DONG_NODE_HANDLE_INVALID;
}

DongNodeHandle DOMArena::lastChild(DongNodeHandle node) const noexcept {
    const NodeHeader* h = getHeader(node);
    return h ? handleBySlot(h->last_child) : DONG_NODE_HANDLE_INVALID;
}

DongNodeHandle DOMArena::prevSibling(DongNodeHandle node) const noexcept {
    const NodeHeader* h = getHeader(node);
    return h ? handleBySlot(h->prev_sibling) : DONG_NODE_HANDLE_INVALID;
}

DongNodeHandle DOMArena::nextSibling(DongNodeHandle node) const noexcept {
    const NodeHeader* h = getHeader(node);
    return h ? handleBySlot(h->next_sibling) : DONG_NODE_HANDLE_INVALID;
}

size_t DOMArena::childCount(DongNodeHandle node) const noexcept {
    const NodeHeader* h = getHeader(node);
    if (!h) return 0;
    size_t count = 0;
    for (uint32_t c = h->first_child; c != 0; c = nodes_[c].next_sibling) {
        ++count;
    }
    return count;
}

// ============================================================================
// Text & comments
// ============================================================================

DongResult DOMArena::setText(DongNodeHandle node, std::string_view utf8) {
    const DongResult vr = validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    if (utf8.size() > static_cast<size_t>(UINT32_MAX - kMinStrCap)) {
        return DONG_RESULT_ERR_OUT_OF_MEMORY;
    }
    NodeHeader& h = nodes_[node.index];
    if (h.kind == DONG_NODE_TEXT) {
        TextData& t = texts_[h.data_index];
        if (utf8.size() <= t.text_cap && t.text_offset != 0) {
            if (!utf8.empty()) {
                std::memmove(string_storage_.data() + t.text_offset, utf8.data(), utf8.size());
            }
            t.text_len = static_cast<uint32_t>(utf8.size());
        } else {
            uint32_t new_cap = 0;
            const uint32_t new_off = allocString(utf8, &new_cap);
            if (!utf8.empty() && new_off == 0) return DONG_RESULT_ERR_OUT_OF_MEMORY;
            freeString(t.text_offset, t.text_cap);
            t.text_offset = new_off;
            t.text_cap = new_cap;
            t.text_len = static_cast<uint32_t>(utf8.size());
        }
        h.flags |= (kNodeFlagDirtyLayout | kNodeFlagDirtyPaint);
        return DONG_RESULT_OK;
    }
    if (h.kind == DONG_NODE_COMMENT) {
        CommentData& c = comments_[h.data_index];
        if (utf8.size() <= c.text_cap && c.text_offset != 0) {
            if (!utf8.empty()) {
                std::memmove(string_storage_.data() + c.text_offset, utf8.data(), utf8.size());
            }
            c.text_len = static_cast<uint32_t>(utf8.size());
        } else {
            uint32_t new_cap = 0;
            const uint32_t new_off = allocString(utf8, &new_cap);
            if (!utf8.empty() && new_off == 0) return DONG_RESULT_ERR_OUT_OF_MEMORY;
            freeString(c.text_offset, c.text_cap);
            c.text_offset = new_off;
            c.text_cap = new_cap;
            c.text_len = static_cast<uint32_t>(utf8.size());
        }
        return DONG_RESULT_OK;
    }
    return DONG_RESULT_ERR_TYPE_MISMATCH;
}

DongResult DOMArena::getText(DongNodeHandle node, std::string_view* out_utf8) const noexcept {
    if (!out_utf8) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult vr = validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    const NodeHeader& h = nodes_[node.index];
    if (h.kind == DONG_NODE_TEXT) {
        const TextData& t = texts_[h.data_index];
        *out_utf8 = (t.text_len == 0) ? std::string_view{}
                                      : std::string_view(string_storage_.data() + t.text_offset, t.text_len);
        return DONG_RESULT_OK;
    }
    if (h.kind == DONG_NODE_COMMENT) {
        const CommentData& c = comments_[h.data_index];
        *out_utf8 = (c.text_len == 0) ? std::string_view{}
                                      : std::string_view(string_storage_.data() + c.text_offset, c.text_len);
        return DONG_RESULT_OK;
    }
    return DONG_RESULT_ERR_TYPE_MISMATCH;
}

// ============================================================================
// Element attributes
// ============================================================================

DongResult DOMArena::setAttr(DongNodeHandle node, DongAtomId name_atom, std::string_view value) {
    if (name_atom == DONG_ATOM_INVALID) return DONG_RESULT_ERR_INVALID_ARG;
    if (value.size() > static_cast<size_t>(UINT32_MAX - kMinStrCap)) {
        return DONG_RESULT_ERR_OUT_OF_MEMORY;
    }
    const DongResult vr = validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    NodeHeader& h = nodes_[node.index];
    if (h.kind != DONG_NODE_ELEMENT && h.kind != DONG_NODE_PSEUDO_ELEMENT) {
        return DONG_RESULT_ERR_TYPE_MISMATCH;
    }
    ElementData& e = elements_[h.data_index];

    if (name_atom == static_cast<DongAtomId>(BuiltinAtom::Id)) {
        const bool in_doc = (h.flags & kNodeFlagInDocument) != 0;
        if (in_doc && e.id_atom != DONG_ATOM_INVALID) {
            idMapErase(e.id_atom, node.index);
        }
        e.id_atom = value.empty() ? DONG_ATOM_INVALID : atoms_.intern(value);
        if (in_doc && e.id_atom != DONG_ATOM_INVALID) {
            idMapSet(e.id_atom, node.index);
        }
    }

    for (uint16_t i = 0; i < e.attr_count; ++i) {
        AttrEntry& a = attr_pool_[e.attr_offset + i];
        if (a.name == name_atom) {
            if (value.size() <= a.val_cap && a.val_offset != 0) {
                if (!value.empty()) {
                    std::memmove(string_storage_.data() + a.val_offset, value.data(), value.size());
                }
                a.val_len = static_cast<uint32_t>(value.size());
            } else {
                uint32_t new_cap = 0;
                const uint32_t new_off = allocString(value, &new_cap);
                if (!value.empty() && new_off == 0) return DONG_RESULT_ERR_OUT_OF_MEMORY;
                freeString(a.val_offset, a.val_cap);
                a.val_offset = new_off;
                a.val_cap = new_cap;
                a.val_len = static_cast<uint32_t>(value.size());
            }
            h.flags |= kNodeFlagDirtyStyle;
            return DONG_RESULT_OK;
        }
    }

    if (e.attr_count == e.attr_cap) {
        if (e.attr_count == UINT16_MAX) return DONG_RESULT_ERR_OUT_OF_MEMORY;
        uint16_t new_cap = 0;
        const uint32_t new_off = allocAttrs(static_cast<uint32_t>(e.attr_count) + 1u, &new_cap);
        if (new_off == 0) return DONG_RESULT_ERR_OUT_OF_MEMORY;
        for (uint16_t i = 0; i < e.attr_count; ++i) {
            attr_pool_[new_off + i] = attr_pool_[e.attr_offset + i];
        }
        freeAttrs(e.attr_offset, e.attr_cap);
        e.attr_offset = new_off;
        e.attr_cap = new_cap;
    }

    uint32_t str_cap = 0;
    const uint32_t str_off = allocString(value, &str_cap);
    if (!value.empty() && str_off == 0) return DONG_RESULT_ERR_OUT_OF_MEMORY;
    attr_pool_[e.attr_offset + e.attr_count] =
        AttrEntry{name_atom, str_off, static_cast<uint32_t>(value.size()), str_cap};
    ++e.attr_count;
    h.flags |= kNodeFlagDirtyStyle;
    return DONG_RESULT_OK;
}

DongResult DOMArena::getAttr(DongNodeHandle node, DongAtomId name_atom,
                             std::string_view* out_value) const noexcept {
    if (!out_value || name_atom == DONG_ATOM_INVALID) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult vr = validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    const ElementData* e = getElement(node);
    if (!e) return DONG_RESULT_ERR_TYPE_MISMATCH;
    for (uint16_t i = 0; i < e->attr_count; ++i) {
        const AttrEntry& a = attr_pool_[e->attr_offset + i];
        if (a.name == name_atom) {
            *out_value = (a.val_len == 0)
                             ? std::string_view{}
                             : std::string_view(string_storage_.data() + a.val_offset, a.val_len);
            return DONG_RESULT_OK;
        }
    }
    return DONG_RESULT_ERR_NOT_FOUND;
}

DongResult DOMArena::removeAttr(DongNodeHandle node, DongAtomId name_atom) {
    if (name_atom == DONG_ATOM_INVALID) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult vr = validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    NodeHeader& h = nodes_[node.index];
    if (h.kind != DONG_NODE_ELEMENT && h.kind != DONG_NODE_PSEUDO_ELEMENT) {
        return DONG_RESULT_ERR_TYPE_MISMATCH;
    }
    ElementData& e = elements_[h.data_index];
    if (name_atom == static_cast<DongAtomId>(BuiltinAtom::Id) && e.id_atom != DONG_ATOM_INVALID) {
        if ((h.flags & kNodeFlagInDocument) != 0) {
            idMapErase(e.id_atom, node.index);
        }
        e.id_atom = DONG_ATOM_INVALID;
    }
    for (uint16_t i = 0; i < e.attr_count; ++i) {
        AttrEntry& a = attr_pool_[e.attr_offset + i];
        if (a.name == name_atom) {
            freeString(a.val_offset, a.val_cap);
            if (i + 1 < e.attr_count) {
                a = attr_pool_[e.attr_offset + e.attr_count - 1];
            }
            --e.attr_count;
            h.flags |= kNodeFlagDirtyStyle;
            return DONG_RESULT_OK;
        }
    }
    return DONG_RESULT_ERR_NOT_FOUND;
}

std::span<const AttrEntry> DOMArena::attrs(DongNodeHandle node) const noexcept {
    const ElementData* e = getElement(node);
    if (!e || e->attr_count == 0) return {};
    return {attr_pool_.data() + e->attr_offset, e->attr_count};
}

// ============================================================================
// Element classes
// ============================================================================

DongResult DOMArena::setClasses(DongNodeHandle node, std::span<const DongAtomId> class_atoms) {
    if (class_atoms.size() > UINT16_MAX) return DONG_RESULT_ERR_OUT_OF_MEMORY;
    const DongResult vr = validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    NodeHeader& h = nodes_[node.index];
    if (h.kind != DONG_NODE_ELEMENT && h.kind != DONG_NODE_PSEUDO_ELEMENT) {
        return DONG_RESULT_ERR_TYPE_MISMATCH;
    }
    // Snapshot class_atoms if it aliases into class_pool_ before allocClasses/resize.
    std::vector<DongAtomId> temp_copy;
    const DongAtomId* src = class_atoms.data();
    const size_t count = class_atoms.size();
    const bool aliases_pool =
        !class_pool_.empty() &&
        src >= class_pool_.data() &&
        src < class_pool_.data() + class_pool_.size();
    if (aliases_pool) {
        temp_copy.assign(class_atoms.begin(), class_atoms.end());
        src = temp_copy.data();
    }

    ElementData& e = elements_[h.data_index];
    if (count > e.class_cap) {
        uint16_t new_cap = 0;
        const uint32_t new_off = allocClasses(static_cast<uint32_t>(count), &new_cap);
        if (count > 0 && new_off == 0) return DONG_RESULT_ERR_OUT_OF_MEMORY;
        freeClasses(e.class_offset, e.class_cap);
        e.class_offset = new_off;
        e.class_cap = new_cap;
    }
    e.class_count = 0;
    for (size_t i = 0; i < count; ++i) {
        const DongAtomId atom = src[i];
        if (atom == DONG_ATOM_INVALID) continue;
        class_pool_[e.class_offset + e.class_count++] = atom;
    }
    h.flags |= kNodeFlagDirtyStyle;
    return DONG_RESULT_OK;
}

DongResult DOMArena::addClass(DongNodeHandle node, DongAtomId class_atom) {
    if (class_atom == DONG_ATOM_INVALID) return DONG_RESULT_ERR_INVALID_ARG;
    const DongResult vr = validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    NodeHeader& h = nodes_[node.index];
    if (h.kind != DONG_NODE_ELEMENT && h.kind != DONG_NODE_PSEUDO_ELEMENT) {
        return DONG_RESULT_ERR_TYPE_MISMATCH;
    }
    ElementData& e = elements_[h.data_index];
    for (uint16_t i = 0; i < e.class_count; ++i) {
        if (class_pool_[e.class_offset + i] == class_atom) return DONG_RESULT_OK;
    }
    if (e.class_count == e.class_cap) {
        if (e.class_count == UINT16_MAX) return DONG_RESULT_ERR_OUT_OF_MEMORY;
        uint16_t new_cap = 0;
        const uint32_t new_off = allocClasses(static_cast<uint32_t>(e.class_count) + 1u, &new_cap);
        if (new_off == 0) return DONG_RESULT_ERR_OUT_OF_MEMORY;
        for (uint16_t i = 0; i < e.class_count; ++i) {
            class_pool_[new_off + i] = class_pool_[e.class_offset + i];
        }
        freeClasses(e.class_offset, e.class_cap);
        e.class_offset = new_off;
        e.class_cap = new_cap;
    }
    class_pool_[e.class_offset + e.class_count++] = class_atom;
    h.flags |= kNodeFlagDirtyStyle;
    return DONG_RESULT_OK;
}

DongResult DOMArena::removeClass(DongNodeHandle node, DongAtomId class_atom) {
    const DongResult vr = validateHandle(node);
    if (vr != DONG_RESULT_OK) return vr;
    NodeHeader& h = nodes_[node.index];
    if (h.kind != DONG_NODE_ELEMENT && h.kind != DONG_NODE_PSEUDO_ELEMENT) {
        return DONG_RESULT_ERR_TYPE_MISMATCH;
    }
    ElementData& e = elements_[h.data_index];
    for (uint16_t i = 0; i < e.class_count; ++i) {
        if (class_pool_[e.class_offset + i] == class_atom) {
            if (i + 1 < e.class_count) {
                class_pool_[e.class_offset + i] = class_pool_[e.class_offset + e.class_count - 1];
            }
            --e.class_count;
            h.flags |= kNodeFlagDirtyStyle;
            return DONG_RESULT_OK;
        }
    }
    return DONG_RESULT_OK;
}

bool DOMArena::hasClass(DongNodeHandle node, DongAtomId class_atom) const noexcept {
    const ElementData* e = getElement(node);
    if (!e || class_atom == DONG_ATOM_INVALID) return false;
    for (uint16_t i = 0; i < e->class_count; ++i) {
        if (class_pool_[e->class_offset + i] == class_atom) return true;
    }
    return false;
}

std::span<const DongAtomId> DOMArena::classes(DongNodeHandle node) const noexcept {
    const ElementData* e = getElement(node);
    if (!e || e->class_count == 0) return {};
    return {class_pool_.data() + e->class_offset, e->class_count};
}

// ============================================================================
// State flags, style index, ID query, dirty bits, memory stats
// ============================================================================

DongResult DOMArena::setStateFlag(DongNodeHandle node, ElementStateFlags flag, bool enabled) {
    ElementData* e = getElement(node);
    if (!e) return validateHandle(node) != DONG_RESULT_OK ? validateHandle(node)
                                                           : DONG_RESULT_ERR_TYPE_MISMATCH;
    if (enabled) e->state_flags |= static_cast<uint32_t>(flag);
    else e->state_flags &= ~static_cast<uint32_t>(flag);
    nodes_[node.index].flags |= kNodeFlagDirtyStyle;
    return DONG_RESULT_OK;
}

bool DOMArena::hasStateFlag(DongNodeHandle node, ElementStateFlags flag) const noexcept {
    const ElementData* e = getElement(node);
    return e && (e->state_flags & static_cast<uint32_t>(flag)) != 0;
}

DongResult DOMArena::setStyleIndex(DongNodeHandle node, uint32_t style_index) {
    ElementData* e = getElement(node);
    if (!e) return validateHandle(node) != DONG_RESULT_OK ? validateHandle(node)
                                                           : DONG_RESULT_ERR_TYPE_MISMATCH;
    e->style_index = style_index;
    return DONG_RESULT_OK;
}

uint32_t DOMArena::styleIndex(DongNodeHandle node) const noexcept {
    const ElementData* e = getElement(node);
    return e ? e->style_index : 0u;
}

DongNodeHandle DOMArena::queryId(DongAtomId id_atom) const noexcept {
    if (id_atom == DONG_ATOM_INVALID || id_map_.empty()) return DONG_NODE_HANDLE_INVALID;
    const size_t mask = id_map_.size() - 1;
    size_t idx = hashAtom(id_atom) & mask;
    while (true) {
        const IdSlot& s = id_map_[idx];
        if (s.id_atom == DONG_ATOM_INVALID) return DONG_NODE_HANDLE_INVALID;
        if (s.id_atom == id_atom) return handleBySlot(s.node_slot);
        idx = (idx + 1) & mask;
    }
}

DongNodeHandle DOMArena::queryId(std::string_view id_utf8) const noexcept {
    return queryId(atoms_.find(id_utf8));
}

DongResult DOMArena::markDirty(DongNodeHandle node, uint8_t dirty_mask) {
    NodeHeader* h = getHeader(node);
    if (!h) return validateHandle(node);
    h->flags |= dirty_mask;
    return DONG_RESULT_OK;
}

DongResult DOMArena::clearDirty(DongNodeHandle node, uint8_t dirty_mask) {
    NodeHeader* h = getHeader(node);
    if (!h) return validateHandle(node);
    h->flags &= static_cast<uint8_t>(~dirty_mask);
    return DONG_RESULT_OK;
}

ArenaMemoryStats DOMArena::memoryStats() const noexcept {
    ArenaMemoryStats st{};
    st.alive_elements = alive_elements_;
    st.alive_texts = alive_texts_;
    st.alive_comments = alive_comments_;
    st.alive_nodes = alive_elements_ + alive_texts_ + alive_comments_ + alive_other_;

    st.header_bytes = nodes_.size() * sizeof(NodeHeader);
    st.element_bytes = elements_.size() * sizeof(ElementData);
    st.text_bytes = texts_.size() * sizeof(TextData);
    st.comment_bytes = comments_.size() * sizeof(CommentData);
    st.pool_bytes = class_pool_.size() * sizeof(DongAtomId) +
                    attr_pool_.size() * sizeof(AttrEntry) +
                    string_storage_.size() +
                    id_map_.size() * sizeof(IdSlot);
    st.atom_bytes = atoms_.allocatedBytes();

    st.total_used_bytes = st.header_bytes + st.element_bytes + st.text_bytes +
                          st.comment_bytes + st.pool_bytes + st.atom_bytes;
    st.total_capacity_bytes =
        nodes_.capacity() * sizeof(NodeHeader) +
        elements_.capacity() * sizeof(ElementData) +
        texts_.capacity() * sizeof(TextData) +
        comments_.capacity() * sizeof(CommentData) +
        class_pool_.capacity() * sizeof(DongAtomId) +
        attr_pool_.capacity() * sizeof(AttrEntry) +
        string_storage_.capacity() +
        id_map_.capacity() * sizeof(IdSlot) +
        st.atom_bytes;
    return st;
}

} // namespace dong::dom
