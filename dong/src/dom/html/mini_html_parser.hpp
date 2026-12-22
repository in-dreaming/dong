#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dong::dom {

using NodeId = uint32_t;
inline constexpr NodeId kInvalidNodeId = UINT32_MAX;

enum class ParseErrorCode : uint8_t {
    None = 0,
    UnexpectedEof,
    InvalidTagName,
    InvalidAttributeName,
    UnexpectedCharacter,
    UnclosedComment,
    UnclosedRawText,
    DuplicateAttribute,
    MismatchedEndTag,
    UnexpectedStartTag,
    UnexpectedEndTag,
    InvalidNumericEntity,
    NullByte,
    MaxDepthExceeded,
};

const char* parseErrorCodeName(ParseErrorCode code);

struct ParseResult {
    NodeId root = kInvalidNodeId; // Document (parse) or DocumentFragment (parseFragment).
    bool ok = true;               // False only if sink returned kInvalidNodeId for root.
    ParseErrorCode first_error = ParseErrorCode::None;
    size_t first_error_offset = 0;
    size_t error_count = 0;
    size_t element_count = 0;
    size_t text_count = 0;
    size_t comment_count = 0;
    size_t attribute_count = 0;
};

// Decoupled tree-construction sink. Zero std::shared_ptr, zero Lexbor,
// zero exceptions/RTTI. All std::string_view arguments are valid only for the
// duration of the callback call; sinks should copy into their own arena/pool.
class HtmlTreeSink {
public:
    virtual ~HtmlTreeSink() = default;

    // Root container factories.
    virtual NodeId createDocument() = 0;
    virtual NodeId createDocumentFragment() = 0;

    // Create an element node. |tag_name| is ASCII-lowercased.
    virtual NodeId createElement(std::string_view tag_name) = 0;

    // Set an attribute on |element|. |name| is ASCII-lowercased and |value| is
    // entity-decoded UTF-8. Per HTML5, if the attribute already exists (e.g.
    // merged onto duplicate <html>/<body>), the sink should keep the first value.
    virtual void setAttribute(NodeId element, std::string_view name, std::string_view value) = 0;

    // Optional lookup used when merging duplicate <html>/<body> attributes.
    virtual bool hasAttribute(NodeId element, std::string_view name) const {
        (void)element;
        (void)name;
        return false;
    }

    // Append an element or comment node as the last child of |parent|.
    virtual void appendChild(NodeId parent, NodeId child) = 0;

    // Append decoded UTF-8 text to |parent|. Sinks should coalesce consecutive
    // appendText() calls on the same parent into a single text node (HTML5).
    virtual void appendText(NodeId parent, std::string_view text) = 0;

    // Optional comment factory; return kInvalidNodeId to skip storing comments.
    virtual NodeId createComment(std::string_view text) {
        (void)text;
        return kInvalidNodeId;
    }

    // Optional DOCTYPE metadata callback.
    virtual void setDoctype(NodeId document,
                            std::string_view name,
                            std::string_view public_id,
                            std::string_view system_id) {
        (void)document;
        (void)name;
        (void)public_id;
        (void)system_id;
    }

    // Optional non-fatal parse error hook (HTML5 error recovery continues).
    virtual void onParseError(ParseErrorCode code, size_t offset, std::string_view detail) {
        (void)code;
        (void)offset;
        (void)detail;
    }
};

struct HtmlParserOptions {
    size_t max_depth = 512;
    bool emit_comments = true;
    bool emit_doctype = true;
    // When false, drops whitespace-only text in structural insertion modes
    // (Initial, BeforeHtml, BeforeHead, AfterHead, AfterBody, InTable,
    // InTableBody, InRow, InColumnGroup). Text inside InBody, <pre>,
    // <textarea>, <title>, <script>, <style>, and <inhead> whitespace is preserved.
    bool preserve_structural_whitespace = false;
};

// Streaming, zero-dependency, UTF-8 HTML5 subset tokenizer + tree builder.
// Safe under -fno-exceptions -fno-rtti. Reuses scratch buffers across calls
// (not thread-safe across concurrent calls on the same instance).
class MiniHtmlParser {
public:
    MiniHtmlParser() = default;
    explicit MiniHtmlParser(const HtmlParserOptions& options);

    ParseResult parse(std::string_view html, HtmlTreeSink& sink);
    ParseResult parseFragment(std::string_view html,
                              std::string_view context_tag,
                              HtmlTreeSink& sink);

    static bool isVoidElement(std::string_view lower_tag);
    static void encodeUtf8(uint32_t codepoint, std::string& out);
    // Decodes a character reference starting immediately after '&'.
    // On success appends UTF-8 bytes to |out_utf8|, sets |consumed| to the
    // number of bytes consumed after '&', and returns true.
    static bool decodeEntity(std::string_view after_amp,
                             std::string& out_utf8,
                             bool in_attribute,
                             size_t& consumed,
                             bool* invalid_numeric = nullptr);

private:
    enum class InsertionMode : uint8_t {
        Initial,
        BeforeHtml,
        BeforeHead,
        InHead,
        AfterHead,
        InBody,
        InTable,
        InTableBody,
        InRow,
        InCell,
        InCaption,
        InColumnGroup,
        InSelect,
        AfterBody,
    };

    enum class RawMode : uint8_t {
        None,
        RawText,    // style, iframe, noembed, noframes, xmp
        RcData,     // textarea, title
        ScriptData, // script
    };

    enum class Scope : uint8_t {
        Default,
        Button,
        ListItem,
        Table,
        Select,
    };

    struct Attribute {
        std::string_view name;
        std::string_view value;
    };

    struct OpenElement {
        NodeId id = kInvalidNodeId;
        std::string tag;
        bool is_context = false;
        bool in_foreign = false;
        bool last_child_is_text = false;
    };

    // Tokenizer helpers.
    void resetState(std::string_view input, HtmlTreeSink& sink, bool fragment_mode);
    void runTokenizer();
    void scanText();
    void scanRawOrRcData();
    void scanMarkup();
    void scanComment(size_t content_start);
    void scanBogusComment(size_t content_start);
    void scanDoctype(size_t start_after_doctype);
    void scanStartTag(size_t tag_name_start);
    void scanEndTag(size_t tag_name_start);
    std::string_view copyLowered(std::string_view raw, std::string& storage);
    std::string_view decodeTextOrAttr(size_t start,
                                      size_t end,
                                      bool in_attribute,
                                      bool strip_leading_lf,
                                      std::string& storage);
    struct AttrSpan {
        size_t name_off = 0;
        size_t name_len = 0;
        size_t val_off = 0;
        size_t val_len = 0;
        bool name_in_arena = false;
        bool val_in_arena = false;
    };

    AttrSpan makeAttrSpan(std::string_view raw_name, size_t val_start, size_t val_end);
    void materializeAttrs();

    // Tree builder dispatch.
    void processDoctype(std::string_view name,
                        std::string_view public_id,
                        std::string_view system_id);
    void processComment(std::string_view text);
    void processText(std::string_view text, bool is_all_whitespace);
    void processStartTag(std::string_view tag,
                         const std::vector<Attribute>& attrs,
                         bool self_closing);
    void processEndTag(std::string_view tag);

    void handleStartInInitial(std::string_view tag, const std::vector<Attribute>& attrs, bool self_closing);
    void handleStartInBeforeHtml(std::string_view tag, const std::vector<Attribute>& attrs, bool self_closing);
    void handleStartInBeforeHead(std::string_view tag, const std::vector<Attribute>& attrs, bool self_closing);
    void handleStartInHead(std::string_view tag, const std::vector<Attribute>& attrs, bool self_closing);
    void handleStartInAfterHead(std::string_view tag, const std::vector<Attribute>& attrs, bool self_closing);
    void handleStartInBody(std::string_view tag, const std::vector<Attribute>& attrs, bool self_closing);
    void handleStartInTable(std::string_view tag, const std::vector<Attribute>& attrs, bool self_closing);
    void handleStartInTableBody(std::string_view tag, const std::vector<Attribute>& attrs, bool self_closing);
    void handleStartInRow(std::string_view tag, const std::vector<Attribute>& attrs, bool self_closing);
    void handleStartInCell(std::string_view tag, const std::vector<Attribute>& attrs, bool self_closing);
    void handleStartInCaption(std::string_view tag, const std::vector<Attribute>& attrs, bool self_closing);
    void handleStartInColumnGroup(std::string_view tag, const std::vector<Attribute>& attrs, bool self_closing);
    void handleStartInSelect(std::string_view tag, const std::vector<Attribute>& attrs, bool self_closing);

    void handleEndInBody(std::string_view tag);
    void handleEndInTable(std::string_view tag);
    void handleEndInTableBody(std::string_view tag);
    void handleEndInRow(std::string_view tag);
    void handleEndInCell(std::string_view tag);
    void handleEndInCaption(std::string_view tag);
    void handleEndInColumnGroup(std::string_view tag);
    void handleEndInSelect(std::string_view tag);

    // Stack & node manipulation helpers.
    NodeId currentNodeId() const;
    const OpenElement* currentElement() const;
    bool currentIsContext() const;
    bool inForeignContent() const;
    NodeId insertElement(std::string_view tag,
                         const std::vector<Attribute>& attrs,
                         bool push_to_stack,
                         bool enters_foreign = false);
    NodeId insertImplicitElement(std::string_view tag);
    void mergeAttributes(NodeId target, const std::vector<Attribute>& attrs);
    void appendTextToCurrent(std::string_view text);
    void appendCommentToCurrent(std::string_view text);
    void popOne();
    void popToTag(std::string_view tag);
    void popToTableContext();
    void popToTableBodyContext();
    void popToRowContext();
    bool hasElementInScope(std::string_view tag, Scope scope) const;
    bool hasAnyHeadingInScope() const;
    void closePElementIfInButtonScope();
    void closeListItemIfInScope(std::string_view tag);
    void closeCell();
    void closeHeadingIfInScope();
    void resetInsertionMode();
    void enterRawModeIfNeeded(std::string_view tag, bool self_closing);
    void recordError(ParseErrorCode code, size_t offset, std::string_view detail);

    HtmlParserOptions options_{};
    HtmlTreeSink* sink_ = nullptr;
    std::string_view input_{};
    size_t pos_ = 0;
    size_t tag_start_offset_ = 0;
    bool fragment_mode_ = false;
    bool doctype_seen_ = false;
    bool skip_next_leading_lf_ = false;

    InsertionMode mode_ = InsertionMode::Initial;
    RawMode raw_mode_ = RawMode::None;
    std::string raw_end_tag_{};

    NodeId root_id_ = kInvalidNodeId;
    NodeId html_id_ = kInvalidNodeId;
    NodeId head_id_ = kInvalidNodeId;
    NodeId body_id_ = kInvalidNodeId;
    ParseResult result_{};

    std::vector<OpenElement> stack_{};
    std::vector<AttrSpan> attr_spans_{};
    std::vector<Attribute> attrs_{};
    // Stores decoded/lowercased attribute strings for the current start tag.
    std::string attr_arena_{};
    std::string tag_buf_{};
    std::string text_buf_{};
    std::string comment_buf_{};
    std::string doctype_name_buf_{};
    std::string doctype_pub_buf_{};
    std::string doctype_sys_buf_{};
};

} // namespace dong::dom
