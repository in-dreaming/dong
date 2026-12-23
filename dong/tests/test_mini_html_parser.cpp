#include "../src/dom/html/mini_html_parser.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using dong::dom::HtmlParserOptions;
using dong::dom::HtmlTreeSink;
using dong::dom::kInvalidNodeId;
using dong::dom::MiniHtmlParser;
using dong::dom::NodeId;
using dong::dom::ParseErrorCode;
using dong::dom::ParseResult;

enum class NodeKind : uint8_t {
    Document,
    Fragment,
    Element,
    Text,
    Comment,
};

struct TestNode {
    NodeKind kind = NodeKind::Element;
    std::string tag_or_data;
    std::vector<std::pair<std::string, std::string>> attrs;
    std::vector<NodeId> children;
    NodeId parent = kInvalidNodeId;
};

struct TestDoctype {
    bool present = false;
    std::string name;
    std::string public_id;
    std::string system_id;
};

struct RecordedError {
    ParseErrorCode code = ParseErrorCode::None;
    size_t offset = 0;
    std::string detail;
};

class ArenaSink final : public HtmlTreeSink {
public:
    std::vector<TestNode> nodes;
    TestDoctype doctype;
    std::vector<RecordedError> errors;
    bool fail_root = false;
    bool record_errors = true;

    void clear() {
        nodes.clear();
        doctype = TestDoctype{};
        errors.clear();
    }

    NodeId createDocument() override {
        if (fail_root) return kInvalidNodeId;
        return alloc(NodeKind::Document, {});
    }

    NodeId createDocumentFragment() override {
        if (fail_root) return kInvalidNodeId;
        return alloc(NodeKind::Fragment, {});
    }

    NodeId createElement(std::string_view tag_name) override {
        return alloc(NodeKind::Element, tag_name);
    }

    void setAttribute(NodeId element, std::string_view name, std::string_view value) override {
        auto& attrs = nodes[element].attrs;
        for (const auto& [k, v] : attrs) {
            if (k == name) return; // HTML5: keep first value.
        }
        attrs.emplace_back(std::string(name), std::string(value));
    }

    bool hasAttribute(NodeId element, std::string_view name) const override {
        for (const auto& [k, v] : nodes[element].attrs) {
            if (k == name) return true;
        }
        return false;
    }

    void appendChild(NodeId parent, NodeId child) override {
        nodes[child].parent = parent;
        nodes[parent].children.push_back(child);
    }

    void appendText(NodeId parent, std::string_view text) override {
        auto& existing = nodes[parent].children;
        if (!existing.empty() && nodes[existing.back()].kind == NodeKind::Text) {
            nodes[existing.back()].tag_or_data.append(text);
            return;
        }
        NodeId id = alloc(NodeKind::Text, text);
        nodes[id].parent = parent;
        nodes[parent].children.push_back(id);
    }

    NodeId createComment(std::string_view text) override {
        return alloc(NodeKind::Comment, text);
    }

    void setDoctype(NodeId, std::string_view name, std::string_view pub, std::string_view sys) override {
        doctype.present = true;
        doctype.name.assign(name);
        doctype.public_id.assign(pub);
        doctype.system_id.assign(sys);
    }

    void onParseError(ParseErrorCode code, size_t offset, std::string_view detail) override {
        if (record_errors) {
            errors.push_back(RecordedError{code, offset, std::string(detail)});
        }
    }

    const std::string* getAttr(NodeId el, std::string_view name) const {
        for (const auto& [k, v] : nodes[el].attrs) {
            if (k == name) return &v;
        }
        return nullptr;
    }

    NodeId findFirst(NodeId root, std::string_view tag) const {
        const auto& n = nodes[root];
        if (n.kind == NodeKind::Element && n.tag_or_data == tag) return root;
        for (NodeId c : n.children) {
            NodeId hit = findFirst(c, tag);
            if (hit != kInvalidNodeId) return hit;
        }
        return kInvalidNodeId;
    }

    std::string textContent(NodeId node) const {
        const auto& n = nodes[node];
        if (n.kind == NodeKind::Text) return n.tag_or_data;
        if (n.kind == NodeKind::Comment) return {};
        std::string out;
        for (NodeId c : n.children) out.append(textContent(c));
        return out;
    }

    std::string dumpCompact(NodeId node) const {
        const auto& n = nodes[node];
        switch (n.kind) {
            case NodeKind::Document: {
                std::string s = "#doc(";
                for (size_t i = 0; i < n.children.size(); ++i) {
                    if (i) s += ',';
                    s += dumpCompact(n.children[i]);
                }
                return s + ')';
            }
            case NodeKind::Fragment: {
                std::string s = "#frag(";
                for (size_t i = 0; i < n.children.size(); ++i) {
                    if (i) s += ',';
                    s += dumpCompact(n.children[i]);
                }
                return s + ')';
            }
            case NodeKind::Comment:
                return "<!--" + n.tag_or_data + "-->";
            case NodeKind::Text:
                return "\"" + n.tag_or_data + "\"";
            case NodeKind::Element: {
                std::string s = "<" + n.tag_or_data;
                for (const auto& [k, v] : n.attrs) {
                    s += " " + k + "=\"" + v + "\"";
                }
                s += ">";
                if (!n.children.empty()) {
                    s += "(";
                    for (size_t i = 0; i < n.children.size(); ++i) {
                        if (i) s += ',';
                        s += dumpCompact(n.children[i]);
                    }
                    s += ")";
                }
                return s;
            }
        }
        return {};
    }

    size_t maxDepth(NodeId node, size_t d = 0) const {
        size_t best = d;
        for (NodeId c : nodes[node].children) {
            size_t cd = maxDepth(c, d + 1);
            if (cd > best) best = cd;
        }
        return best;
    }

private:
    NodeId alloc(NodeKind kind, std::string_view data) {
        NodeId id = static_cast<NodeId>(nodes.size());
        TestNode n;
        n.kind = kind;
        n.tag_or_data.assign(data);
        nodes.push_back(std::move(n));
        return id;
    }
};

int g_failures = 0;
int g_checks = 0;

void check(bool cond, const char* expr, int line, const std::string& extra = {}) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::fprintf(stderr, "FAIL line %d: %s", line, expr);
        if (!extra.empty()) std::fprintf(stderr, " | %s", extra.c_str());
        std::fprintf(stderr, "\n");
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)
#define CHECK_EQ_STR(actual, expected)                                                      \
    do {                                                                                    \
        std::string _a = (actual);                                                          \
        std::string _e = (expected);                                                        \
        if (_a != _e) {                                                                     \
            check(false, #actual " == " #expected, __LINE__,                                \
                  "actual=[" + _a + "] expected=[" + _e + "]");                             \
        } else {                                                                            \
            ++g_checks;                                                                     \
        }                                                                                   \
    } while (0)

bool isAllLowerAscii(std::string_view s) {
    for (char c : s) {
        if (c >= 'A' && c <= 'Z') return false;
    }
    return true;
}

void testDoctypeAndComments() {
    MiniHtmlParser parser;
    ArenaSink sink;

    ParseResult r = parser.parse("<!DOCTYPE HTML><!-- hi\r\nthere --><html><body></body></html>", sink);
    CHECK(r.ok);
    CHECK(r.error_count == 0);
    CHECK(sink.doctype.present);
    CHECK_EQ_STR(sink.doctype.name, "html");
    CHECK(sink.doctype.public_id.empty());
    CHECK(sink.doctype.system_id.empty());
    CHECK(r.comment_count == 1);
    CHECK_EQ_STR(sink.nodes[sink.nodes[r.root].children[0]].tag_or_data, " hi\nthere ");

    sink.clear();
    r = parser.parse("<!doctype html PUBLIC \"-//W3C//DTD HTML 4.01//EN\" 'http://www.w3.org/TR/html4/strict.dtd'>", sink);
    CHECK(r.ok);
    CHECK(sink.doctype.present);
    CHECK_EQ_STR(sink.doctype.name, "html");
    CHECK_EQ_STR(sink.doctype.public_id, "-//W3C//DTD HTML 4.01//EN");
    CHECK_EQ_STR(sink.doctype.system_id, "http://www.w3.org/TR/html4/strict.dtd");

    sink.clear();
    r = parser.parse("<!DOCTYPE html SYSTEM 'about:legacy-compat'><!--> <!---><!-- a --!><!bogus><?pi x?><!--eof", sink);
    CHECK(r.ok);
    CHECK_EQ_STR(sink.doctype.system_id, "about:legacy-compat");
    CHECK(r.error_count >= 5);
    CHECK(r.comment_count == 6);
}

void testTagsAttrsAndVoidElements() {
    MiniHtmlParser parser;
    ArenaSink sink;

    ParseResult r = parser.parse(
        "<DIV ID=\"Main\" CLASS='Hero Panel' DATA-VAL=123/456 DISABLED id=\"Second\" "
        "a=\"1\"b=\"2\" =weird><IMG SRC=\"x.png\"/><BR><HR/><INPUT TYPE=text CHECKED empty=></DIV>"
        "<span empty= id=\"x\"></span>",
        sink);
    CHECK(r.ok);
    NodeId div = sink.findFirst(r.root, "div");
    CHECK(div != kInvalidNodeId);
    CHECK_EQ_STR(*sink.getAttr(div, "id"), "Main"); // first attribute wins
    CHECK_EQ_STR(*sink.getAttr(div, "class"), "Hero Panel");
    CHECK_EQ_STR(*sink.getAttr(div, "data-val"), "123/456");
    CHECK_EQ_STR(*sink.getAttr(div, "disabled"), "");
    CHECK_EQ_STR(*sink.getAttr(div, "a"), "1");
    CHECK_EQ_STR(*sink.getAttr(div, "b"), "2");
    CHECK(sink.hasAttribute(div, "=weird"));
    // All 4 void elements must be direct children of <div>, never nested.
    CHECK(sink.nodes[div].children.size() == 4);
    CHECK_EQ_STR(sink.nodes[sink.nodes[div].children[0]].tag_or_data, "img");
    CHECK_EQ_STR(sink.nodes[sink.nodes[div].children[1]].tag_or_data, "br");
    CHECK_EQ_STR(sink.nodes[sink.nodes[div].children[2]].tag_or_data, "hr");
    CHECK_EQ_STR(sink.nodes[sink.nodes[div].children[3]].tag_or_data, "input");
    CHECK_EQ_STR(*sink.getAttr(sink.nodes[div].children[3], "empty"), "");
    NodeId empty_span = sink.findFirst(r.root, "span");
    CHECK(empty_span != kInvalidNodeId);
    CHECK_EQ_STR(*sink.getAttr(empty_span, "empty"), "id=\"x\"");

    // Verify all 14 required void elements.
    const char* voids[] = {"area", "base", "br", "col", "embed", "hr", "img",
                           "input", "link", "meta", "param", "source", "track", "wbr"};
    for (const char* v : voids) {
        CHECK(MiniHtmlParser::isVoidElement(v));
    }
    CHECK(!MiniHtmlParser::isVoidElement("div"));
    CHECK(!MiniHtmlParser::isVoidElement("span"));

    // Non-void HTML <div/> emits error and does not self-close per HTML5.
    sink.clear();
    r = parser.parse("<body><div/><span>inside</span></body>", sink);
    CHECK(r.error_count >= 1);
    div = sink.findFirst(r.root, "div");
    NodeId span = sink.findFirst(r.root, "span");
    CHECK(div != kInvalidNodeId && span != kInvalidNodeId);
    CHECK(sink.nodes[span].parent == div);

    // Foreign SVG self-closing works.
    sink.clear();
    r = parser.parse("<svg><path d=\"M0 0\"/><circle r=\"5\"></circle></svg>", sink);
    CHECK(r.error_count == 0);
    NodeId svg = sink.findFirst(r.root, "svg");
    CHECK(svg != kInvalidNodeId);
    CHECK(sink.nodes[svg].children.size() == 2);
}

void testEntitiesAndUtf8() {
    MiniHtmlParser parser;
    ArenaSink sink;

    ParseResult r = parser.parse(
        "<p title=\"?a=1&copy=2&amp;b=&copy;=3\">"
        "&amp;&lt;&gt;&quot;&apos;&nbsp;&copy;&mdash;&ndash;&hellip;&times;&divide;&shy;"
        "&euro;&larr;&rarr;&alpha;&Omega;&hearts;&frac12;&deg;&plusmn;"
        "&#34;&#x2B50;&#x1F600;&#X41;&#128;&#147;&#151;"
        "&copy &notreal; 中文🎮"
        "</p>",
        sink);
    CHECK(r.ok);
    CHECK(r.error_count == 0);
    NodeId p = sink.findFirst(r.root, "p");
    CHECK(p != kInvalidNodeId);
    CHECK_EQ_STR(*sink.getAttr(p, "title"), "?a=1&copy=2&b=\xC2\xA9=3");
    CHECK_EQ_STR(
        sink.textContent(p),
        "&<>\"'\xC2\xA0\xC2\xA9\xE2\x80\x94\xE2\x80\x93\xE2\x80\xA6\xC3\x97\xC3\xB7\xC2\xAD"
        "\xE2\x82\xAC\xE2\x86\x90\xE2\x86\x92\xCE\xB1\xCE\xA9\xE2\x99\xA5\xC2\xBD\xC2\xB0\xC2\xB1"
        "\"\xE2\xAD\x90\xF0\x9F\x98\x80" "A"
        "\xE2\x82\xAC\xE2\x80\x9C\xE2\x80\x94"
        "\xC2\xA9 &notreal; 中文🎮");

    // Invalid numeric entities & null bytes.
    sink.clear();
    std::string with_null = "<p>&#0;&#xD800;&#x110000;&#999999999999999999999;&#;&#x;a";
    with_null.push_back('\0');
    with_null.append("b</p>");
    r = parser.parse(with_null, sink);
    CHECK(r.error_count >= 7);
    p = sink.findFirst(r.root, "p");
    CHECK_EQ_STR(sink.textContent(p),
                 "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD&#;&#x;a\xEF\xBF\xBD" "b");

    // CRLF / CR normalization.
    sink.clear();
    r = parser.parse("<p a=\"x\r\ny\rz\">1\r\n2\r3</p>", sink);
    p = sink.findFirst(r.root, "p");
    CHECK_EQ_STR(*sink.getAttr(p, "a"), "x\ny\nz");
    CHECK_EQ_STR(sink.textContent(p), "1\n2\n3");
}

void testExpandedNamedEntities() {
    MiniHtmlParser parser;
    ArenaSink sink;

    struct EntityCase {
        const char* html;
        const char* utf8;
    };
    const EntityCase cases[] = {
        {"&euro;", "\xE2\x82\xAC"},   {"&pound;", "\xC2\xA3"},    {"&yen;", "\xC2\xA5"},
        {"&cent;", "\xC2\xA2"},       {"&sect;", "\xC2\xA7"},     {"&para;", "\xC2\xB6"},
        {"&bull;", "\xE2\x80\xA2"},   {"&middot;", "\xC2\xB7"},   {"&hellip;", "\xE2\x80\xA6"},
        {"&ndash;", "\xE2\x80\x93"},  {"&mdash;", "\xE2\x80\x94"},{"&lsquo;", "\xE2\x80\x98"},
        {"&rsquo;", "\xE2\x80\x99"},  {"&ldquo;", "\xE2\x80\x9C"},{"&rdquo;", "\xE2\x80\x9D"},
        {"&laquo;", "\xC2\xAB"},      {"&raquo;", "\xC2\xBB"},    {"&larr;", "\xE2\x86\x90"},
        {"&uarr;", "\xE2\x86\x91"},   {"&rarr;", "\xE2\x86\x92"}, {"&darr;", "\xE2\x86\x93"},
        {"&harr;", "\xE2\x86\x94"},   {"&ensp;", "\xE2\x80\x82"}, {"&emsp;", "\xE2\x80\x83"},
        {"&thinsp;", "\xE2\x80\x89"}, {"&nbsp;", "\xC2\xA0"},     {"&times;", "\xC3\x97"},
        {"&divide;", "\xC3\xB7"},     {"&plusmn;", "\xC2\xB1"},   {"&minus;", "\xE2\x88\x92"},
        {"&deg;", "\xC2\xB0"},        {"&micro;", "\xC2\xB5"},    {"&trade;", "\xE2\x84\xA2"},
        {"&reg;", "\xC2\xAE"},        {"&copy;", "\xC2\xA9"},     {"&hearts;", "\xE2\x99\xA5"},
        {"&diams;", "\xE2\x99\xA6"},  {"&clubs;", "\xE2\x99\xA3"},{"&spades;", "\xE2\x99\xA0"},
        {"&check;", "\xE2\x9C\x93"},  {"&cross;", "\xE2\x9C\x97"},
    };
    std::string html = "<p>";
    std::string expected;
    for (const auto& c : cases) {
        html.append(c.html);
        expected.append(c.utf8);
    }
    html.append("</p>");
    const ParseResult r = parser.parse(html, sink);
    CHECK(r.ok);
    CHECK(r.error_count == 0);
    const NodeId p = sink.findFirst(r.root, "p");
    CHECK(p != kInvalidNodeId);
    CHECK_EQ_STR(sink.textContent(p), expected);
}

void testRawTextRcDataAndPre() {
    MiniHtmlParser parser;
    ArenaSink sink;

    ParseResult r = parser.parse(
        "<!DOCTYPE html><html><head>"
        "<title>A &amp; B <b>lit</b></title>"
        "<style>div > p { content: \"<b>&amp;</b>\"; }</style>"
        "<script>const s = '<div></span></scriptfake>'; if (a < b && c > d) {}</SCRIPT>"
        "</head><body>"
        "<script><!-- var x = '<script></script>'; --></script>"
        "<textarea>\n\nline1 &lt;b&gt;&amp;\r\n  line2</textarea>"
        "<pre>\n  indented\n\tline2\n</pre>"
        "<p>3 < 5 && 7 > 4</p>"
        "</body></html>",
        sink);
    CHECK(r.ok);
    CHECK(r.error_count == 0);
    CHECK_EQ_STR(sink.textContent(sink.findFirst(r.root, "title")), "A & B <b>lit</b>");
    CHECK_EQ_STR(sink.textContent(sink.findFirst(r.root, "style")),
                 "div > p { content: \"<b>&amp;</b>\"; }");
    NodeId head = sink.findFirst(r.root, "head");
    NodeId head_script = sink.findFirst(head, "script");
    CHECK_EQ_STR(sink.textContent(head_script),
                 "const s = '<div></span></scriptfake>'; if (a < b && c > d) {}");
    NodeId body = sink.findFirst(r.root, "body");
    NodeId body_script = sink.findFirst(body, "script");
    CHECK_EQ_STR(sink.textContent(body_script),
                 "<!-- var x = '<script></script>'; -->");
    // Exactly one leading newline stripped in textarea and pre.
    CHECK_EQ_STR(sink.textContent(sink.findFirst(r.root, "textarea")),
                 "\nline1 <b>&\n  line2");
    CHECK_EQ_STR(sink.textContent(sink.findFirst(r.root, "pre")),
                 "  indented\n\tline2\n");
    CHECK_EQ_STR(sink.textContent(sink.findFirst(r.root, "p")), "3 < 5 && 7 > 4");

    // Lone '<' at EOF.
    sink.clear();
    r = parser.parse("hello<", sink);
    CHECK(r.ok);
    CHECK_EQ_STR(sink.textContent(sink.findFirst(r.root, "body")), "hello<");
}

void testSynthesisAndImplicitClosing() {
    MiniHtmlParser parser;
    ArenaSink sink;

    // Bare text synthesizes html/head/body.
    ParseResult r = parser.parse("Hello", sink);
    CHECK(r.ok && r.error_count == 0);
    CHECK_EQ_STR(sink.dumpCompact(r.root), "#doc(<html>(<head>,<body>(\"Hello\")))");

    // Metadata + body synthesis + duplicate html/body attribute merge.
    sink.clear();
    r = parser.parse(
        "<html lang=\"en\"><meta charset=\"utf-8\"><html lang=\"fr\" dir=\"ltr\">"
        "<body class=\"a\"><body class=\"b\" data-x=\"1\">hi</body></html>",
        sink);
    NodeId html = sink.findFirst(r.root, "html");
    NodeId head = sink.findFirst(r.root, "head");
    NodeId body = sink.findFirst(r.root, "body");
    CHECK(sink.findFirst(head, "meta") != kInvalidNodeId);
    CHECK_EQ_STR(*sink.getAttr(html, "lang"), "en");
    CHECK_EQ_STR(*sink.getAttr(html, "dir"), "ltr");
    CHECK_EQ_STR(*sink.getAttr(body, "class"), "a");
    CHECK_EQ_STR(*sink.getAttr(body, "data-x"), "1");

    // Late <style> in AfterHead followed by bare text.
    sink.clear();
    r = parser.parse("<head></head><style>a{}</style>hello", sink);
    head = sink.findFirst(r.root, "head");
    body = sink.findFirst(r.root, "body");
    CHECK(sink.findFirst(head, "style") != kInvalidNodeId);
    CHECK_EQ_STR(sink.textContent(body), "hello");

    // <p> auto-closing <p> and block tags, button scope.
    sink.clear();
    r = parser.parse("<p>one<p>two<div>three<p>four</div><p><button><p>inbtn</button>after", sink);
    body = sink.findFirst(r.root, "body");
    CHECK(sink.nodes[body].children.size() == 4); // p, p, div, p
    CHECK_EQ_STR(sink.textContent(sink.nodes[body].children[0]), "one");
    CHECK_EQ_STR(sink.textContent(sink.nodes[body].children[1]), "two");
    CHECK_EQ_STR(sink.textContent(sink.nodes[body].children[3]), "inbtnafter");

    // <li> auto-closing with nested <ul>.
    sink.clear();
    r = parser.parse("<ul><li>one<ul><li>a<li>b</ul><li>two</ul>", sink);
    NodeId ul = sink.findFirst(r.root, "ul");
    CHECK(sink.nodes[ul].children.size() == 2); // outer li("one" + ul), outer li("two")
    NodeId inner_ul = sink.findFirst(sink.nodes[ul].children[0], "ul");
    CHECK(sink.nodes[inner_ul].children.size() == 2);

    // Table rules: implicit tbody, td/th/tr/thead/tbody/tfoot closing, caption/col.
    sink.clear();
    r = parser.parse(
        "<table><caption>C<colgroup><col><col>"
        "<thead><tr><th>H1<th>H2"
        "<tbody><tr><td>1<td>2<tr><td>3<td>4"
        "<tfoot><tr><td>F</table>",
        sink);
    CHECK(r.error_count == 0);
    NodeId table = sink.findFirst(r.root, "table");
    CHECK(sink.nodes[table].children.size() == 5); // caption, colgroup, thead, tbody, tfoot
    NodeId tbody = sink.findFirst(table, "tbody");
    CHECK(sink.nodes[tbody].children.size() == 2);
    CHECK(sink.nodes[sink.nodes[tbody].children[0]].children.size() == 2);

    // Direct <tr> inside <table> synthesizes <tbody>.
    sink.clear();
    r = parser.parse("<table><tr><td><p>hello<td>world</table>", sink);
    CHECK(r.error_count == 0);
    table = sink.findFirst(r.root, "table");
    tbody = sink.findFirst(table, "tbody");
    CHECK(tbody != kInvalidNodeId);
    NodeId tr = sink.findFirst(tbody, "tr");
    CHECK(sink.nodes[tr].children.size() == 2);
    CHECK_EQ_STR(sink.textContent(sink.nodes[tr].children[0]), "hello");
    CHECK_EQ_STR(sink.textContent(sink.nodes[tr].children[1]), "world");

    // <option> and <optgroup> auto-closing.
    sink.clear();
    r = parser.parse("<select><option value=1>A<option value=2>B<optgroup label=G><option>C<option>D</select>", sink);
    CHECK(r.error_count == 0);
    NodeId sel = sink.findFirst(r.root, "select");
    CHECK(sink.nodes[sel].children.size() == 3); // option, option, optgroup
    NodeId og = sink.nodes[sel].children[2];
    CHECK_EQ_STR(sink.nodes[og].tag_or_data, "optgroup");
    CHECK(sink.nodes[og].children.size() == 2);

    // Mismatched end-tag recovery & text coalescing & </br>.
    sink.clear();
    r = parser.parse("<div>hello</span>world</br><b><i>x</div>", sink);
    CHECK(r.error_count >= 3);
    NodeId div = sink.findFirst(r.root, "div");
    CHECK(sink.nodes[div].children.size() == 3); // single text "helloworld", br, b
    CHECK_EQ_STR(sink.nodes[sink.nodes[div].children[0]].tag_or_data, "helloworld");
    CHECK_EQ_STR(sink.nodes[sink.nodes[div].children[1]].tag_or_data, "br");
    CHECK_EQ_STR(sink.nodes[sink.nodes[div].children[2]].tag_or_data, "b");

    // </div> must not escape <td>.
    sink.clear();
    r = parser.parse("<table><tr><td>hi</div>ok</td></tr></table>", sink);
    NodeId td = sink.findFirst(r.root, "td");
    CHECK_EQ_STR(sink.textContent(td), "hiok");

    // Max depth protection.
    HtmlParserOptions opts;
    opts.max_depth = 32;
    MiniHtmlParser shallow(opts);
    sink.clear();
    std::string deep;
    for (int i = 0; i < 200; ++i) deep += "<div>";
    deep += "leaf";
    r = shallow.parse(deep, sink);
    CHECK(r.ok);
    CHECK(r.error_count > 0);
    CHECK(sink.maxDepth(r.root) <= 34); // doc + limited stack + leaf

    // Sink failure on root.
    sink.clear();
    sink.fail_root = true;
    r = parser.parse("<div>x</div>", sink);
    CHECK(!r.ok);
    CHECK(r.root == kInvalidNodeId);
    sink.fail_root = false;
}

void testFragments() {
    MiniHtmlParser parser;
    ArenaSink sink;

    ParseResult r = parser.parseFragment("<td>A</td><td>B</td></tr>", "tr", sink);
    CHECK(r.ok);
    CHECK(sink.nodes[r.root].kind == NodeKind::Fragment);
    CHECK(sink.nodes[r.root].children.size() == 2);
    CHECK_EQ_STR(sink.nodes[sink.nodes[r.root].children[0]].tag_or_data, "td");
    CHECK_EQ_STR(sink.textContent(sink.nodes[r.root].children[1]), "B");
    CHECK(r.error_count >= 1); // stray </tr>

    sink.clear();
    r = parser.parseFragment("<tr><td>1</td></tr><tr><td>2</td></tr>", "tbody", sink);
    CHECK(r.ok && r.error_count == 0);
    CHECK(sink.nodes[r.root].children.size() == 2);
    CHECK_EQ_STR(sink.nodes[sink.nodes[r.root].children[0]].tag_or_data, "tr");

    sink.clear();
    r = parser.parseFragment("<tr><td>1</td></tr>", "thead", sink);
    CHECK(r.ok && r.error_count == 0);
    CHECK(sink.nodes[r.root].children.size() == 1);

    sink.clear();
    r = parser.parseFragment("<caption>T</caption><tr><td>1</td></tr>", "table", sink);
    CHECK(r.ok && r.error_count == 0);
    CHECK(sink.nodes[r.root].children.size() == 2);
    CHECK_EQ_STR(sink.nodes[sink.nodes[r.root].children[0]].tag_or_data, "caption");
    CHECK_EQ_STR(sink.nodes[sink.nodes[r.root].children[1]].tag_or_data, "tbody");

    sink.clear();
    r = parser.parseFragment("<td>cell</td>", "table", sink);
    CHECK(r.ok && r.error_count == 0);
    CHECK_EQ_STR(sink.dumpCompact(r.root), "#frag(<tbody>(<tr>(<td>(\"cell\"))))");

    sink.clear();
    r = parser.parseFragment("<div>1</div><p>2<p>3", "body", sink);
    CHECK(r.ok && r.error_count == 0);
    CHECK(sink.nodes[r.root].children.size() == 3);
    CHECK_EQ_STR(sink.nodes[sink.nodes[r.root].children[0]].tag_or_data, "div");

    sink.clear();
    r = parser.parseFragment("<option>1<option>2<optgroup label=g><option>3", "select", sink);
    CHECK(r.ok && r.error_count == 0);
    CHECK(sink.nodes[r.root].children.size() == 3);

    sink.clear();
    r = parser.parseFragment("a &amp; b <b>c</b>", "textarea", sink);
    CHECK(r.ok && r.error_count == 0);
    CHECK_EQ_STR(sink.textContent(r.root), "a & b <b>c</b>");

    sink.clear();
    r = parser.parseFragment("a < b && &amp;", "script", sink);
    CHECK(r.ok && r.error_count == 0);
    CHECK_EQ_STR(sink.textContent(r.root), "a < b && &amp;");

    sink.clear();
    r = parser.parseFragment("<path d=\"M0 0\"/><rect width=\"4\"/>", "svg", sink);
    CHECK(r.ok && r.error_count == 0);
    CHECK(sink.nodes[r.root].children.size() == 2);

    // Empty fragment + parser reuse.
    sink.clear();
    r = parser.parseFragment("", "", sink);
    CHECK(r.ok && r.error_count == 0);
    CHECK(sink.nodes[r.root].children.empty());
}

void testCorpus(const std::filesystem::path& dir) {
    namespace fs = std::filesystem;
    if (!fs::exists(dir)) {
        std::fprintf(stderr, "Corpus directory not found: %s\n", dir.string().c_str());
        ++g_failures;
        return;
    }

    std::vector<fs::path> files;
    for (const auto& entry : fs::recursive_directory_iterator(dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".html") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());

    struct LoadedFile {
        fs::path path;
        std::string content;
    };
    std::vector<LoadedFile> loaded;
    loaded.reserve(files.size());
    size_t total_bytes = 0;
    for (const auto& p : files) {
        std::ifstream ifs(p, std::ios::binary);
        if (!ifs) {
            ++g_failures;
            std::fprintf(stderr, "Failed to open %s\n", p.string().c_str());
            continue;
        }
        std::ostringstream oss;
        oss << ifs.rdbuf();
        std::string content = oss.str();
        total_bytes += content.size();
        loaded.push_back(LoadedFile{p, std::move(content)});
    }

    MiniHtmlParser parser;
    ArenaSink sink;
    size_t files_with_errors = 0;
    size_t total_errors = 0;
    size_t total_elements = 0;
    size_t total_texts = 0;
    size_t total_comments = 0;
    size_t total_attrs = 0;

    auto t0 = std::chrono::steady_clock::now();
    for (const auto& lf : loaded) {
        sink.clear();
        ParseResult r = parser.parse(lf.content, sink);
        check(r.ok, "corpus r.ok", __LINE__, lf.path.filename().string());
        check(sink.findFirst(r.root, "html") != kInvalidNodeId, "has <html>", __LINE__, lf.path.filename().string());
        check(sink.findFirst(r.root, "head") != kInvalidNodeId, "has <head>", __LINE__, lf.path.filename().string());
        check(sink.findFirst(r.root, "body") != kInvalidNodeId, "has <body>", __LINE__, lf.path.filename().string());

        // Verify tree structural invariants on every node.
        for (NodeId id = 0; id < sink.nodes.size(); ++id) {
            const auto& n = sink.nodes[id];
            if (n.kind == NodeKind::Element) {
                CHECK(!n.tag_or_data.empty());
                CHECK(isAllLowerAscii(n.tag_or_data));
                for (const auto& [k, v] : n.attrs) {
                    (void)v;
                    CHECK(!k.empty());
                    CHECK(isAllLowerAscii(k));
                }
            }
            for (NodeId c : n.children) {
                CHECK(c < sink.nodes.size());
                CHECK(sink.nodes[c].parent == id);
            }
        }

        // Spot-check specific test files.
        const std::string fname = lf.path.filename().string();
        if (fname == "test_textarea_rows_cols_override.html") {
            NodeId ta = sink.findFirst(r.root, "textarea");
            CHECK(ta != kInvalidNodeId);
            CHECK_EQ_STR(sink.textContent(ta), "CSS width overrides cols");
        } else if (fname == "test_border_collapse.html") {
            NodeId tbl = sink.findFirst(r.root, "table");
            CHECK(tbl != kInvalidNodeId);
            CHECK(sink.findFirst(tbl, "tbody") != kInvalidNodeId);
        } else if (fname == "test_optgroup_basic.html") {
            NodeId og = sink.findFirst(r.root, "optgroup");
            CHECK(og != kInvalidNodeId);
            CHECK(sink.findFirst(og, "option") != kInvalidNodeId);
        }

        if (r.error_count > 0) {
            ++files_with_errors;
            total_errors += r.error_count;
            std::printf("  [warn] %s: %zu errors (first=%s@%zu detail='%s')\n",
                        fname.c_str(), r.error_count,
                        dong::dom::parseErrorCodeName(r.first_error),
                        r.first_error_offset,
                        sink.errors.empty() ? "" : sink.errors[0].detail.c_str());
        }
        total_elements += r.element_count;
        total_texts += r.text_count;
        total_comments += r.comment_count;
        total_attrs += r.attribute_count;
    }
    auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    const double mb_s = (ms > 0.0) ? ((static_cast<double>(total_bytes) / (1024.0 * 1024.0)) / (ms / 1000.0)) : 0.0;
    const double ns_byte = (total_bytes > 0) ? (ms * 1e6 / static_cast<double>(total_bytes)) : 0.0;

    std::printf("Corpus summary (%s):\n", dir.string().c_str());
    std::printf("  files_parsed=%zu total_bytes=%zu\n", loaded.size(), total_bytes);
    std::printf("  files_with_warnings=%zu total_parse_errors=%zu\n", files_with_errors, total_errors);
    std::printf("  elements=%zu texts=%zu comments=%zu attrs=%zu\n",
                total_elements, total_texts, total_comments, total_attrs);
    std::printf("  elapsed_ms=%.3f throughput=%.1f MB/s (%.2f ns/byte)\n", ms, mb_s, ns_byte);
}

} // namespace

int main(int argc, char** argv) {
    testDoctypeAndComments();
    testTagsAttrsAndVoidElements();
    testEntitiesAndUtf8();
    testExpandedNamedEntities();
    testRawTextRcDataAndPre();
    testSynthesisAndImplicitClosing();
    testFragments();

    std::filesystem::path corpus_dir = "examples/data/tests";
    if (argc > 1) {
        corpus_dir = argv[1];
    } else if (!std::filesystem::exists(corpus_dir) &&
               std::filesystem::exists("dong/examples/data/tests")) {
        corpus_dir = "dong/examples/data/tests";
    }
    testCorpus(corpus_dir);

    std::printf("Unit checks: %d total, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
