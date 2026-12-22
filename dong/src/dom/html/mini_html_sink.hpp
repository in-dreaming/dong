#pragma once

#include "../atom_table.hpp"
#include "../css/style_v2.hpp"
#include "../dom_arena.hpp"
#include "mini_html_parser.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dong::dom {

// Per-element compact inline style=".." declaration storage referenced by
// ElementData::inline_style_offset (1-based index; 0 means no inline styles).
struct InlineDeclRange {
    uint32_t offset = 0;
    uint32_t count = 0;
};

struct InlineStyleStore {
    std::vector<InlineDeclRange> ranges; // slot 0 reserved empty
    std::vector<CSSDeclaration> decls;
    std::string string_arena;

    InlineStyleStore() { ranges.emplace_back(); }

    void clear() {
        ranges.resize(1);
        ranges[0] = InlineDeclRange{};
        decls.clear();
        string_arena.clear();
    }

    uint32_t addDeclarations(std::string_view css_decl_block, AtomTable& atoms);
    uint32_t addSingleDeclaration(const CSSDeclaration& decl, std::string_view raw_value = {});
    void setOrReplaceInline(uint32_t& slot_index,
                            DongPropertyId prop_id,
                            const CSSDeclaration& decl,
                            std::string_view raw_value = {});
    InlineDeclRange range(uint32_t one_based_index) const noexcept;
};

// Direct HtmlTreeSink -> DOMArena + AtomTable adapter (zero intermediate DOM tree).
// Collects <style> blocks for StyleSheetV2 and parses inline style="" attributes
// into compact CSSDeclaration slices.
class MiniHtmlToArenaSink final : public HtmlTreeSink {
public:
    MiniHtmlToArenaSink(DOMArena& arena,
                        StyleSheetV2* stylesheet = nullptr,
                        InlineStyleStore* inline_styles = nullptr);

    NodeId createDocument() override;
    NodeId createDocumentFragment() override;
    NodeId createElement(std::string_view tag_name) override;
    void setAttribute(NodeId element, std::string_view name, std::string_view value) override;
    bool hasAttribute(NodeId element, std::string_view name) const override;
    void appendChild(NodeId parent, NodeId child) override;
    void appendText(NodeId parent, std::string_view text) override;
    NodeId createComment(std::string_view text) override;

    // Parse all <style> elements encountered during the parse pass into stylesheet_.
    void flushStyleElements();

    DongNodeHandle handleFor(NodeId id) const noexcept;
    const std::vector<DongNodeHandle>& styleElements() const noexcept { return style_elements_; }

private:
    NodeId registerHandle(DongNodeHandle handle);
    void parseClassAttr(DongNodeHandle elem, std::string_view value);

    DOMArena& arena_;
    StyleSheetV2* stylesheet_ = nullptr;
    InlineStyleStore* inline_styles_ = nullptr;
    std::vector<DongNodeHandle> id_to_handle_;
    std::vector<DongNodeHandle> style_elements_;
    std::vector<DongAtomId> class_scratch_;
    std::string text_coalesce_buf_;
};

ParseResult parseHtmlIntoArena(std::string_view html,
                               DOMArena& arena,
                               StyleSheetV2* out_stylesheet,
                               InlineStyleStore* out_inline_styles,
                               DongNodeHandle* out_root = nullptr);

ParseResult parseHtmlFragmentIntoArena(std::string_view html,
                                       std::string_view context_tag,
                                       DOMArena& arena,
                                       StyleSheetV2* out_stylesheet,
                                       InlineStyleStore* out_inline_styles,
                                       DongNodeHandle* out_fragment = nullptr);

} // namespace dong::dom
