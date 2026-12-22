#pragma once

#include "../../include/dong_dom_abi.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace dong::dom {

// Pre-interned built-in atoms (1..kBuiltinAtomCount-1).
// Guarantees O(1) integer comparison for common HTML tags and attributes
// with zero per-View heap allocation.
enum class BuiltinAtom : DongAtomId {
    Invalid = DONG_ATOM_INVALID,

    // HTML tags
    Html = 1,
    Head,
    Body,
    Div,
    Span,
    P,
    A,
    Img,
    Input,
    Button,
    Label,
    Select,
    Option,
    Optgroup,
    Textarea,
    Form,
    Ul,
    Ol,
    Li,
    Dl,
    Dt,
    Dd,
    H1,
    H2,
    H3,
    H4,
    H5,
    H6,
    Table,
    Thead,
    Tbody,
    Tfoot,
    Tr,
    Th,
    Td,
    Caption,
    Colgroup,
    Col,
    Br,
    Hr,
    Pre,
    Code,
    Strong,
    B,
    Em,
    I,
    Small,
    Sub,
    Sup,
    Section,
    Article,
    Aside,
    Nav,
    Header,
    Footer,
    Main,
    Figure,
    Figcaption,
    Dialog,
    Details,
    Summary,
    Canvas,
    Svg,
    Path,
    Video,
    Audio,
    Source,
    Script,
    Style,
    Link,
    Meta,
    Title,
    Template,
    Iframe,
    Slot,
    DongLottie,
    DongRive,

    // Common HTML / ARIA / data attributes
    Id,
    Class,
    // Note: "style" reuses BuiltinAtom::Style so tag/attr share one atom id.
    Src,
    Href,
    Type,
    Value,
    Name,
    Placeholder,
    Disabled,
    Readonly,
    Checked,
    Selected,
    Multiple,
    Rows,
    Cols,
    Maxlength,
    Min,
    Max,
    Step,
    For,
    Alt,
    Width,
    Height,
    Tabindex,
    Role,
    Open,
    Hidden,
    Autoplay,
    Loop,
    Controls,
    StateMachine,
    Colspan,
    Rowspan,
    Start,
    Reversed,
    Target,
    Rel,
    Media,
    Charset,
    Content,
    Lang,
    Dir,
    Draggable,
    Contenteditable,
    DataId,
    DataIndex,
    DataValue,
    AriaLabel,
    AriaHidden,
    AriaSelected,
    AriaExpanded,
    AriaChecked,
    AriaDisabled,

    Count
};

// Per-View UTF-8 string interning table mapping string_view <-> DongAtomId.
// Zero-copy lookup; dynamic string storage uses stable paged chunks so
// returned std::string_view slices remain valid for the lifetime of AtomTable.
// No exceptions, no RTTI, no shared_ptr.
class AtomTable {
public:
    AtomTable();
    ~AtomTable();

    AtomTable(const AtomTable&) = delete;
    AtomTable& operator=(const AtomTable&) = delete;
    AtomTable(AtomTable&&) noexcept = default;
    AtomTable& operator=(AtomTable&&) noexcept = default;

    // Look up an existing atom without allocating or inserting.
    DongAtomId find(std::string_view str) const noexcept;

    // Intern an exact UTF-8 string; returns existing id if already present.
    DongAtomId intern(std::string_view str);

    // Intern an ASCII-lowercased copy (stack fast-path for len <= 64).
    DongAtomId internAsciiLower(std::string_view str);

    // Resolve an atom id to its UTF-8 string_view (empty if invalid).
    std::string_view resolve(DongAtomId id) const noexcept;

    // Total number of interned atoms (built-in + dynamic, excluding Invalid).
    size_t size() const noexcept;
    size_t dynamicCount() const noexcept { return dynamic_entries_.size(); }

    // Heap bytes currently owned by this AtomTable (excluding static built-ins).
    size_t allocatedBytes() const noexcept;

    // Fast non-cryptographic 64-bit hash (FNV-1a).
    static uint64_t hashString(std::string_view str) noexcept;

    // Pre-interned built-in lookup (static, zero instance state).
    static DongAtomId findBuiltin(std::string_view str) noexcept;
    static std::string_view resolveBuiltin(DongAtomId id) noexcept;

private:
    struct Chunk {
        static constexpr size_t kDefaultSize = 4096;
        char* data = nullptr;
        size_t used = 0;
        size_t cap = 0;

        Chunk() = default;
        explicit Chunk(size_t capacity);
        ~Chunk();
        Chunk(const Chunk&) = delete;
        Chunk& operator=(const Chunk&) = delete;
        Chunk(Chunk&& other) noexcept;
        Chunk& operator=(Chunk&& other) noexcept;
    };

    struct DynamicEntry {
        const char* ptr = nullptr;
        uint32_t len = 0;
        uint64_t hash = 0;
    };

    struct HashSlot {
        uint64_t hash = 0;
        DongAtomId id = DONG_ATOM_INVALID;
    };

    static constexpr DongAtomId kFirstDynamicId =
        static_cast<DongAtomId>(BuiltinAtom::Count);

    std::string_view copyToChunk(std::string_view str);
    void rehash(size_t new_cap);
    void insertSlot(uint64_t hash, DongAtomId id);

    std::vector<Chunk> chunks_;
    std::vector<DynamicEntry> dynamic_entries_;
    std::vector<HashSlot> slots_;
};

} // namespace dong::dom
