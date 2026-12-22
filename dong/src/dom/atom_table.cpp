#include "atom_table.hpp"

#include <cstdlib>
#include <cstring>
#include <utility>

namespace dong::dom {

namespace {

constexpr uint64_t fnv1a64(std::string_view s) noexcept {
    uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned char c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 0x100000001b3ull;
    }
    return h;
}

inline char asciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

struct BuiltinEntry {
    std::string_view text;
    DongAtomId id;
};

constexpr BuiltinEntry kBuiltins[] = {
    {"", DONG_ATOM_INVALID},
    {"html", static_cast<DongAtomId>(BuiltinAtom::Html)},
    {"head", static_cast<DongAtomId>(BuiltinAtom::Head)},
    {"body", static_cast<DongAtomId>(BuiltinAtom::Body)},
    {"div", static_cast<DongAtomId>(BuiltinAtom::Div)},
    {"span", static_cast<DongAtomId>(BuiltinAtom::Span)},
    {"p", static_cast<DongAtomId>(BuiltinAtom::P)},
    {"a", static_cast<DongAtomId>(BuiltinAtom::A)},
    {"img", static_cast<DongAtomId>(BuiltinAtom::Img)},
    {"input", static_cast<DongAtomId>(BuiltinAtom::Input)},
    {"button", static_cast<DongAtomId>(BuiltinAtom::Button)},
    {"label", static_cast<DongAtomId>(BuiltinAtom::Label)},
    {"select", static_cast<DongAtomId>(BuiltinAtom::Select)},
    {"option", static_cast<DongAtomId>(BuiltinAtom::Option)},
    {"optgroup", static_cast<DongAtomId>(BuiltinAtom::Optgroup)},
    {"textarea", static_cast<DongAtomId>(BuiltinAtom::Textarea)},
    {"form", static_cast<DongAtomId>(BuiltinAtom::Form)},
    {"ul", static_cast<DongAtomId>(BuiltinAtom::Ul)},
    {"ol", static_cast<DongAtomId>(BuiltinAtom::Ol)},
    {"li", static_cast<DongAtomId>(BuiltinAtom::Li)},
    {"dl", static_cast<DongAtomId>(BuiltinAtom::Dl)},
    {"dt", static_cast<DongAtomId>(BuiltinAtom::Dt)},
    {"dd", static_cast<DongAtomId>(BuiltinAtom::Dd)},
    {"h1", static_cast<DongAtomId>(BuiltinAtom::H1)},
    {"h2", static_cast<DongAtomId>(BuiltinAtom::H2)},
    {"h3", static_cast<DongAtomId>(BuiltinAtom::H3)},
    {"h4", static_cast<DongAtomId>(BuiltinAtom::H4)},
    {"h5", static_cast<DongAtomId>(BuiltinAtom::H5)},
    {"h6", static_cast<DongAtomId>(BuiltinAtom::H6)},
    {"table", static_cast<DongAtomId>(BuiltinAtom::Table)},
    {"thead", static_cast<DongAtomId>(BuiltinAtom::Thead)},
    {"tbody", static_cast<DongAtomId>(BuiltinAtom::Tbody)},
    {"tfoot", static_cast<DongAtomId>(BuiltinAtom::Tfoot)},
    {"tr", static_cast<DongAtomId>(BuiltinAtom::Tr)},
    {"th", static_cast<DongAtomId>(BuiltinAtom::Th)},
    {"td", static_cast<DongAtomId>(BuiltinAtom::Td)},
    {"caption", static_cast<DongAtomId>(BuiltinAtom::Caption)},
    {"colgroup", static_cast<DongAtomId>(BuiltinAtom::Colgroup)},
    {"col", static_cast<DongAtomId>(BuiltinAtom::Col)},
    {"br", static_cast<DongAtomId>(BuiltinAtom::Br)},
    {"hr", static_cast<DongAtomId>(BuiltinAtom::Hr)},
    {"pre", static_cast<DongAtomId>(BuiltinAtom::Pre)},
    {"code", static_cast<DongAtomId>(BuiltinAtom::Code)},
    {"strong", static_cast<DongAtomId>(BuiltinAtom::Strong)},
    {"b", static_cast<DongAtomId>(BuiltinAtom::B)},
    {"em", static_cast<DongAtomId>(BuiltinAtom::Em)},
    {"i", static_cast<DongAtomId>(BuiltinAtom::I)},
    {"small", static_cast<DongAtomId>(BuiltinAtom::Small)},
    {"sub", static_cast<DongAtomId>(BuiltinAtom::Sub)},
    {"sup", static_cast<DongAtomId>(BuiltinAtom::Sup)},
    {"section", static_cast<DongAtomId>(BuiltinAtom::Section)},
    {"article", static_cast<DongAtomId>(BuiltinAtom::Article)},
    {"aside", static_cast<DongAtomId>(BuiltinAtom::Aside)},
    {"nav", static_cast<DongAtomId>(BuiltinAtom::Nav)},
    {"header", static_cast<DongAtomId>(BuiltinAtom::Header)},
    {"footer", static_cast<DongAtomId>(BuiltinAtom::Footer)},
    {"main", static_cast<DongAtomId>(BuiltinAtom::Main)},
    {"figure", static_cast<DongAtomId>(BuiltinAtom::Figure)},
    {"figcaption", static_cast<DongAtomId>(BuiltinAtom::Figcaption)},
    {"dialog", static_cast<DongAtomId>(BuiltinAtom::Dialog)},
    {"details", static_cast<DongAtomId>(BuiltinAtom::Details)},
    {"summary", static_cast<DongAtomId>(BuiltinAtom::Summary)},
    {"canvas", static_cast<DongAtomId>(BuiltinAtom::Canvas)},
    {"svg", static_cast<DongAtomId>(BuiltinAtom::Svg)},
    {"path", static_cast<DongAtomId>(BuiltinAtom::Path)},
    {"video", static_cast<DongAtomId>(BuiltinAtom::Video)},
    {"audio", static_cast<DongAtomId>(BuiltinAtom::Audio)},
    {"source", static_cast<DongAtomId>(BuiltinAtom::Source)},
    {"script", static_cast<DongAtomId>(BuiltinAtom::Script)},
    {"style", static_cast<DongAtomId>(BuiltinAtom::Style)},
    {"link", static_cast<DongAtomId>(BuiltinAtom::Link)},
    {"meta", static_cast<DongAtomId>(BuiltinAtom::Meta)},
    {"title", static_cast<DongAtomId>(BuiltinAtom::Title)},
    {"template", static_cast<DongAtomId>(BuiltinAtom::Template)},
    {"iframe", static_cast<DongAtomId>(BuiltinAtom::Iframe)},
    {"slot", static_cast<DongAtomId>(BuiltinAtom::Slot)},
    {"dong-lottie", static_cast<DongAtomId>(BuiltinAtom::DongLottie)},
    {"dong-rive", static_cast<DongAtomId>(BuiltinAtom::DongRive)},
    {"id", static_cast<DongAtomId>(BuiltinAtom::Id)},
    {"class", static_cast<DongAtomId>(BuiltinAtom::Class)},
    {"src", static_cast<DongAtomId>(BuiltinAtom::Src)},
    {"href", static_cast<DongAtomId>(BuiltinAtom::Href)},
    {"type", static_cast<DongAtomId>(BuiltinAtom::Type)},
    {"value", static_cast<DongAtomId>(BuiltinAtom::Value)},
    {"name", static_cast<DongAtomId>(BuiltinAtom::Name)},
    {"placeholder", static_cast<DongAtomId>(BuiltinAtom::Placeholder)},
    {"disabled", static_cast<DongAtomId>(BuiltinAtom::Disabled)},
    {"readonly", static_cast<DongAtomId>(BuiltinAtom::Readonly)},
    {"checked", static_cast<DongAtomId>(BuiltinAtom::Checked)},
    {"selected", static_cast<DongAtomId>(BuiltinAtom::Selected)},
    {"multiple", static_cast<DongAtomId>(BuiltinAtom::Multiple)},
    {"rows", static_cast<DongAtomId>(BuiltinAtom::Rows)},
    {"cols", static_cast<DongAtomId>(BuiltinAtom::Cols)},
    {"maxlength", static_cast<DongAtomId>(BuiltinAtom::Maxlength)},
    {"min", static_cast<DongAtomId>(BuiltinAtom::Min)},
    {"max", static_cast<DongAtomId>(BuiltinAtom::Max)},
    {"step", static_cast<DongAtomId>(BuiltinAtom::Step)},
    {"for", static_cast<DongAtomId>(BuiltinAtom::For)},
    {"alt", static_cast<DongAtomId>(BuiltinAtom::Alt)},
    {"width", static_cast<DongAtomId>(BuiltinAtom::Width)},
    {"height", static_cast<DongAtomId>(BuiltinAtom::Height)},
    {"tabindex", static_cast<DongAtomId>(BuiltinAtom::Tabindex)},
    {"role", static_cast<DongAtomId>(BuiltinAtom::Role)},
    {"open", static_cast<DongAtomId>(BuiltinAtom::Open)},
    {"hidden", static_cast<DongAtomId>(BuiltinAtom::Hidden)},
    {"autoplay", static_cast<DongAtomId>(BuiltinAtom::Autoplay)},
    {"loop", static_cast<DongAtomId>(BuiltinAtom::Loop)},
    {"controls", static_cast<DongAtomId>(BuiltinAtom::Controls)},
    {"state-machine", static_cast<DongAtomId>(BuiltinAtom::StateMachine)},
    {"colspan", static_cast<DongAtomId>(BuiltinAtom::Colspan)},
    {"rowspan", static_cast<DongAtomId>(BuiltinAtom::Rowspan)},
    {"start", static_cast<DongAtomId>(BuiltinAtom::Start)},
    {"reversed", static_cast<DongAtomId>(BuiltinAtom::Reversed)},
    {"target", static_cast<DongAtomId>(BuiltinAtom::Target)},
    {"rel", static_cast<DongAtomId>(BuiltinAtom::Rel)},
    {"media", static_cast<DongAtomId>(BuiltinAtom::Media)},
    {"charset", static_cast<DongAtomId>(BuiltinAtom::Charset)},
    {"content", static_cast<DongAtomId>(BuiltinAtom::Content)},
    {"lang", static_cast<DongAtomId>(BuiltinAtom::Lang)},
    {"dir", static_cast<DongAtomId>(BuiltinAtom::Dir)},
    {"draggable", static_cast<DongAtomId>(BuiltinAtom::Draggable)},
    {"contenteditable", static_cast<DongAtomId>(BuiltinAtom::Contenteditable)},
    {"data-id", static_cast<DongAtomId>(BuiltinAtom::DataId)},
    {"data-index", static_cast<DongAtomId>(BuiltinAtom::DataIndex)},
    {"data-value", static_cast<DongAtomId>(BuiltinAtom::DataValue)},
    {"aria-label", static_cast<DongAtomId>(BuiltinAtom::AriaLabel)},
    {"aria-hidden", static_cast<DongAtomId>(BuiltinAtom::AriaHidden)},
    {"aria-selected", static_cast<DongAtomId>(BuiltinAtom::AriaSelected)},
    {"aria-expanded", static_cast<DongAtomId>(BuiltinAtom::AriaExpanded)},
    {"aria-checked", static_cast<DongAtomId>(BuiltinAtom::AriaChecked)},
    {"aria-disabled", static_cast<DongAtomId>(BuiltinAtom::AriaDisabled)},
};

constexpr size_t kBuiltinCount = sizeof(kBuiltins) / sizeof(kBuiltins[0]);
static_assert(kBuiltinCount == static_cast<size_t>(BuiltinAtom::Count),
              "kBuiltins table must match BuiltinAtom enum 1:1");

// Static open-addressing table for built-in atoms (power of 2 >= 2 * kBuiltinCount).
struct BuiltinHashTable {
    static constexpr size_t kCap = 512;
    DongAtomId slots[kCap]{};
    uint64_t hashes[kCap]{};

    constexpr BuiltinHashTable() {
        for (size_t i = 1; i < kBuiltinCount; ++i) {
            const uint64_t h = fnv1a64(kBuiltins[i].text);
            size_t idx = static_cast<size_t>(h) & (kCap - 1);
            while (slots[idx] != DONG_ATOM_INVALID) {
                idx = (idx + 1) & (kCap - 1);
            }
            slots[idx] = kBuiltins[i].id;
            hashes[idx] = h;
        }
    }
};

constexpr BuiltinHashTable kBuiltinTable{};

} // namespace

AtomTable::Chunk::Chunk(size_t capacity)
    : data(static_cast<char*>(std::malloc(capacity))), used(0), cap(data ? capacity : 0) {}

AtomTable::Chunk::~Chunk() {
    std::free(data);
}

AtomTable::Chunk::Chunk(Chunk&& other) noexcept
    : data(other.data), used(other.used), cap(other.cap) {
    other.data = nullptr;
    other.used = 0;
    other.cap = 0;
}

AtomTable::Chunk& AtomTable::Chunk::operator=(Chunk&& other) noexcept {
    if (this != &other) {
        std::free(data);
        data = other.data;
        used = other.used;
        cap = other.cap;
        other.data = nullptr;
        other.used = 0;
        other.cap = 0;
    }
    return *this;
}

AtomTable::AtomTable() = default;
AtomTable::~AtomTable() = default;

uint64_t AtomTable::hashString(std::string_view str) noexcept {
    return fnv1a64(str);
}

DongAtomId AtomTable::findBuiltin(std::string_view str) noexcept {
    if (str.empty()) return DONG_ATOM_INVALID;
    const uint64_t h = fnv1a64(str);
    size_t idx = static_cast<size_t>(h) & (BuiltinHashTable::kCap - 1);
    while (true) {
        const DongAtomId id = kBuiltinTable.slots[idx];
        if (id == DONG_ATOM_INVALID) return DONG_ATOM_INVALID;
        if (kBuiltinTable.hashes[idx] == h && kBuiltins[id].text == str) {
            return id;
        }
        idx = (idx + 1) & (BuiltinHashTable::kCap - 1);
    }
}

std::string_view AtomTable::resolveBuiltin(DongAtomId id) noexcept {
    if (id == DONG_ATOM_INVALID || id >= kBuiltinCount) return {};
    return kBuiltins[id].text;
}

DongAtomId AtomTable::find(std::string_view str) const noexcept {
    if (str.empty()) return DONG_ATOM_INVALID;
    if (const DongAtomId builtin = findBuiltin(str); builtin != DONG_ATOM_INVALID) {
        return builtin;
    }
    if (slots_.empty()) return DONG_ATOM_INVALID;
    const uint64_t h = fnv1a64(str);
    const size_t mask = slots_.size() - 1;
    size_t idx = static_cast<size_t>(h) & mask;
    while (true) {
        const HashSlot& s = slots_[idx];
        if (s.id == DONG_ATOM_INVALID) return DONG_ATOM_INVALID;
        if (s.hash == h) {
            const DynamicEntry& e = dynamic_entries_[s.id - kFirstDynamicId];
            if (e.len == str.size() && std::memcmp(e.ptr, str.data(), e.len) == 0) {
                return s.id;
            }
        }
        idx = (idx + 1) & mask;
    }
}

std::string_view AtomTable::copyToChunk(std::string_view str) {
    const size_t need = str.size() + 1; // null-terminate for C interop convenience
    if (chunks_.empty() || chunks_.back().cap - chunks_.back().used < need) {
        const size_t alloc_sz = need > Chunk::kDefaultSize ? need : Chunk::kDefaultSize;
        chunks_.emplace_back(alloc_sz);
        if (!chunks_.back().data) return {};
    }
    Chunk& c = chunks_.back();
    char* dst = c.data + c.used;
    if (!str.empty()) {
        std::memcpy(dst, str.data(), str.size());
    }
    dst[str.size()] = '\0';
    c.used += need;
    return std::string_view(dst, str.size());
}

void AtomTable::insertSlot(uint64_t hash, DongAtomId id) {
    const size_t mask = slots_.size() - 1;
    size_t idx = static_cast<size_t>(hash) & mask;
    while (slots_[idx].id != DONG_ATOM_INVALID) {
        idx = (idx + 1) & mask;
    }
    slots_[idx] = HashSlot{hash, id};
}

void AtomTable::rehash(size_t new_cap) {
    std::vector<HashSlot> next(new_cap);
    slots_.swap(next);
    for (size_t i = 0; i < dynamic_entries_.size(); ++i) {
        insertSlot(dynamic_entries_[i].hash,
                   static_cast<DongAtomId>(kFirstDynamicId + i));
    }
}

DongAtomId AtomTable::intern(std::string_view str) {
    if (str.empty()) return DONG_ATOM_INVALID;
    if (const DongAtomId builtin = findBuiltin(str); builtin != DONG_ATOM_INVALID) {
        return builtin;
    }
    const uint64_t h = fnv1a64(str);
    if (!slots_.empty()) {
        const size_t mask = slots_.size() - 1;
        size_t idx = static_cast<size_t>(h) & mask;
        while (true) {
            const HashSlot& s = slots_[idx];
            if (s.id == DONG_ATOM_INVALID) break;
            if (s.hash == h) {
                const DynamicEntry& e = dynamic_entries_[s.id - kFirstDynamicId];
                if (e.len == str.size() && std::memcmp(e.ptr, str.data(), e.len) == 0) {
                    return s.id;
                }
            }
            idx = (idx + 1) & mask;
        }
    }

    if (dynamic_entries_.size() + 1 > (slots_.size() * 7) / 10) {
        rehash(slots_.empty() ? 64 : slots_.size() * 2);
    }

    const std::string_view copied = copyToChunk(str);
    if (copied.empty() && !str.empty()) return DONG_ATOM_INVALID;

    const DongAtomId id = static_cast<DongAtomId>(kFirstDynamicId + dynamic_entries_.size());
    dynamic_entries_.push_back(DynamicEntry{
        copied.data(),
        static_cast<uint32_t>(copied.size()),
        h,
    });
    insertSlot(h, id);
    return id;
}

DongAtomId AtomTable::internAsciiLower(std::string_view str) {
    if (str.empty()) return DONG_ATOM_INVALID;
    bool has_upper = false;
    for (char c : str) {
        if (c >= 'A' && c <= 'Z') {
            has_upper = true;
            break;
        }
    }
    if (!has_upper) return intern(str);

    if (str.size() <= 64) {
        char buf[64];
        for (size_t i = 0; i < str.size(); ++i) {
            buf[i] = asciiLower(str[i]);
        }
        return intern(std::string_view(buf, str.size()));
    }

    std::vector<char> buf(str.size());
    for (size_t i = 0; i < str.size(); ++i) {
        buf[i] = asciiLower(str[i]);
    }
    return intern(std::string_view(buf.data(), buf.size()));
}

std::string_view AtomTable::resolve(DongAtomId id) const noexcept {
    if (id == DONG_ATOM_INVALID) return {};
    if (id < kFirstDynamicId) return resolveBuiltin(id);
    const size_t idx = static_cast<size_t>(id - kFirstDynamicId);
    if (idx >= dynamic_entries_.size()) return {};
    const DynamicEntry& e = dynamic_entries_[idx];
    return std::string_view(e.ptr, e.len);
}

size_t AtomTable::size() const noexcept {
    return (kBuiltinCount - 1) + dynamic_entries_.size();
}

size_t AtomTable::allocatedBytes() const noexcept {
    size_t bytes = dynamic_entries_.capacity() * sizeof(DynamicEntry) +
                   slots_.capacity() * sizeof(HashSlot) +
                   chunks_.capacity() * sizeof(Chunk);
    for (const Chunk& c : chunks_) {
        bytes += c.cap;
    }
    return bytes;
}

} // namespace dong::dom
