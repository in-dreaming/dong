#include "../include/dong_platform.h"
#include "../src/core/dong_parse_utils.hpp"
#include "../src/core/profiler.h"
#include "../src/dom/atom_table.hpp"
#include "../src/dom/css/style_v2.hpp"
#include "../src/dom/dom_arena.hpp"
#include "../src/dom/html/mini_html_sink.hpp"

#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace dong::dom;

#define CHECK(expr)                                                               \
    do {                                                                          \
        if (!(expr)) {                                                            \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #expr);\
            return 1;                                                             \
        }                                                                         \
    } while (0)

static int test_sizeof_invariants() {
    static_assert(sizeof(NodeHeader) <= 32, "NodeHeader <= 32");
    static_assert(sizeof(ElementData) == 48, "ElementData == 48");
    static_assert(sizeof(TextData) == 16, "TextData == 16");
    static_assert(sizeof(PropertyBitset) == 32, "PropertyBitset == 32");
    static_assert(sizeof(StyleColor) == 4, "StyleColor == 4");
    static_assert(sizeof(CompactLength) == 4, "CompactLength == 4");
    static_assert(sizeof(ComputedStyleCore) <= 160, "ComputedStyleCore <= 160");
    static_assert(sizeof(CSSDeclaration) == 12, "CSSDeclaration == 12");

    std::printf("sizeof invariants:\n");
    std::printf("  NodeHeader        = %zu B\n", sizeof(NodeHeader));
    std::printf("  ElementData       = %zu B\n", sizeof(ElementData));
    std::printf("  TextData          = %zu B\n", sizeof(TextData));
    std::printf("  CommentData       = %zu B\n", sizeof(CommentData));
    std::printf("  AttrEntry         = %zu B\n", sizeof(AttrEntry));
    std::printf("  PropertyBitset    = %zu B\n", sizeof(PropertyBitset));
    std::printf("  StyleColor        = %zu B\n", sizeof(StyleColor));
    std::printf("  CompactLength     = %zu B\n", sizeof(CompactLength));
    std::printf("  ComputedStyleCore = %zu B\n", sizeof(ComputedStyleCore));
    std::printf("  StyleRareData     = %zu B\n", sizeof(StyleRareData));
    std::printf("  CSSDeclaration    = %zu B\n", sizeof(CSSDeclaration));
    return 0;
}

static int test_atom_table() {
    AtomTable atoms;
    CHECK(atoms.find("div") == static_cast<DongAtomId>(BuiltinAtom::Div));
    CHECK(atoms.find("class") == static_cast<DongAtomId>(BuiltinAtom::Class));
    CHECK(atoms.find("style") == static_cast<DongAtomId>(BuiltinAtom::Style));
    CHECK(atoms.resolve(static_cast<DongAtomId>(BuiltinAtom::Button)) == "button");
    CHECK(atoms.allocatedBytes() == 0); // Built-ins allocate zero heap memory!

    const DongAtomId d1 = atoms.internAsciiLower("DiV");
    CHECK(d1 == static_cast<DongAtomId>(BuiltinAtom::Div));

    // Intern 400 dynamic atoms to force chunk growth and table rehashing; verify view stability.
    std::vector<DongAtomId> ids;
    std::vector<std::string_view> views;
    std::vector<std::string> expected;
    for (int i = 0; i < 400; ++i) {
        std::string s = "custom-atom-" + std::to_string(i);
        expected.push_back(s);
        const DongAtomId id = atoms.intern(s);
        CHECK(id != DONG_ATOM_INVALID);
        CHECK(atoms.intern(s) == id);
        ids.push_back(id);
        views.push_back(atoms.resolve(id));
    }
    for (size_t i = 0; i < ids.size(); ++i) {
        CHECK(atoms.find(expected[i]) == ids[i]);
        CHECK(atoms.resolve(ids[i]) == expected[i]);
        CHECK(views[i] == expected[i]); // Earlier string_views stayed valid across chunk allocs!
    }
    CHECK(atoms.resolve(DONG_ATOM_INVALID).empty());
    CHECK(atoms.resolve(999999u).empty());
    return 0;
}

static int test_dom_arena_handles_and_tree() {
    DOMArena arena;
    const DongNodeHandle doc = arena.createDocument();
    const DongNodeHandle root = arena.createElement("div");
    CHECK(arena.appendChild(doc, root) == DONG_RESULT_OK);

    const DongNodeHandle a = arena.createElement("span");
    const DongNodeHandle b = arena.createElement("p");
    const DongNodeHandle c = arena.createElement("button");
    CHECK(arena.appendChild(root, a) == DONG_RESULT_OK);
    CHECK(arena.appendChild(root, c) == DONG_RESULT_OK);
    CHECK(arena.insertBefore(root, b, c) == DONG_RESULT_OK); // root -> [a, b, c]

    CHECK(arena.childCount(root) == 3);
    CHECK(arena.firstChild(root).index == a.index);
    CHECK(arena.nextSibling(a).index == b.index);
    CHECK(arena.nextSibling(b).index == c.index);
    CHECK(arena.prevSibling(c).index == b.index);
    CHECK(arena.lastChild(root).index == c.index);

    // Cycle detection
    CHECK(arena.appendChild(a, a) == DONG_RESULT_ERR_CYCLE_DETECTED);
    CHECK(arena.appendChild(b, root) == DONG_RESULT_ERR_CYCLE_DETECTED);

    // Reparenting b under a
    CHECK(arena.appendChild(a, b) == DONG_RESULT_OK);
    CHECK(arena.childCount(root) == 2);
    CHECK(arena.nextSibling(a).index == c.index);
    CHECK(arena.parent(b).index == a.index);
    CHECK(arena.firstChild(a).index == b.index);

    // Text node has no attributes
    const DongNodeHandle txt = arena.createText("hello world");
    std::string_view tv;
    CHECK(arena.getText(txt, &tv) == DONG_RESULT_OK && tv == "hello world");
    CHECK(arena.setAttr(txt, static_cast<DongAtomId>(BuiltinAtom::Id), "x") == DONG_RESULT_ERR_TYPE_MISMATCH);
    CHECK(arena.setText(txt, "updated text content longer than sixteen bytes!") == DONG_RESULT_OK);
    CHECK(arena.getText(txt, &tv) == DONG_RESULT_OK &&
          tv == "updated text content longer than sixteen bytes!");

    // Attributes & ID lookup
    const DongAtomId id_attr = static_cast<DongAtomId>(BuiltinAtom::Id);
    const DongAtomId data_id = static_cast<DongAtomId>(BuiltinAtom::DataId);
    CHECK(arena.setAttr(c, id_attr, "submit-btn") == DONG_RESULT_OK);
    CHECK(arena.setAttr(c, data_id, "42") == DONG_RESULT_OK);
    CHECK(arena.queryId("submit-btn").index == c.index);
    std::string_view av;
    CHECK(arena.getAttr(c, data_id, &av) == DONG_RESULT_OK && av == "42");
    CHECK(arena.removeAttr(c, data_id) == DONG_RESULT_OK);
    CHECK(arena.getAttr(c, data_id, &av) == DONG_RESULT_ERR_NOT_FOUND);

    // Class atoms
    const DongAtomId cls_primary = arena.atoms().intern("primary");
    const DongAtomId cls_active = arena.atoms().intern("active");
    CHECK(arena.addClass(c, cls_primary) == DONG_RESULT_OK);
    CHECK(arena.addClass(c, cls_active) == DONG_RESULT_OK);
    CHECK(arena.hasClass(c, cls_primary));
    CHECK(arena.hasClass(c, cls_active));
    CHECK(arena.removeClass(c, cls_primary) == DONG_RESULT_OK);
    CHECK(!arena.hasClass(c, cls_primary));
    CHECK(arena.hasClass(c, cls_active));

    // Stale handle rejection + slot reuse
    const DongNodeHandle old_c = c;
    CHECK(arena.destroyNode(c) == DONG_RESULT_OK);
    CHECK(!arena.isAlive(old_c));
    CHECK(arena.validateHandle(old_c) == DONG_RESULT_ERR_STALE_HANDLE);
    CHECK(arena.queryId("submit-btn").index == 0);
    CHECK(arena.appendChild(root, old_c) == DONG_RESULT_ERR_STALE_HANDLE);

    const DongNodeHandle reused = arena.createElement("button");
    CHECK(reused.index == old_c.index);          // Slot recycled
    CHECK(reused.generation != old_c.generation); // Generation bumped!
    CHECK(arena.isAlive(reused));
    CHECK(!arena.isAlive(old_c));
    CHECK(arena.validateHandle(old_c) == DONG_RESULT_ERR_STALE_HANDLE);

    // Deep chain iterative destroy (2,000 nodes; no recursion overflow)
    DongNodeHandle cur = root;
    for (int i = 0; i < 2000; ++i) {
        DongNodeHandle child = arena.createElement("div");
        CHECK(arena.appendChild(cur, child) == DONG_RESULT_OK);
        cur = child;
    }
    CHECK(arena.destroyNode(doc) == DONG_RESULT_OK);
    CHECK(arena.memoryStats().alive_nodes == 0 ||
          arena.memoryStats().alive_nodes == 2); // txt and reused remain unattached
    CHECK(arena.destroyNode(txt) == DONG_RESULT_OK);
    CHECK(arena.destroyNode(reused) == DONG_RESULT_OK);
    CHECK(arena.memoryStats().alive_nodes == 0);
    return 0;
}

static int test_1000_element_memory() {
    DOMArena arena;
    arena.reserveNodes(1001, 0);
    const DongNodeHandle root = arena.createElement("div");
    const DongAtomId cls_item = arena.atoms().intern("hud-item");
    const DongAtomId attr_role = static_cast<DongAtomId>(BuiltinAtom::Role);

    std::vector<ComputedStyleCore> styles(1000);
    for (int i = 0; i < 1000; ++i) {
        const DongNodeHandle el = arena.createElement("div");
        CHECK(arena.addClass(el, cls_item) == DONG_RESULT_OK);
        CHECK(arena.setAttr(el, attr_role, "cell") == DONG_RESULT_OK);
        CHECK(arena.setStyleIndex(el, static_cast<uint32_t>(i)) == DONG_RESULT_OK);
        CHECK(arena.appendChild(root, el) == DONG_RESULT_OK);
        styles[static_cast<size_t>(i)].display = DONG_DISPLAY_FLEX;
        styles[static_cast<size_t>(i)].background_color = StyleColor::fromRgba(20, 30, 40, 255);
    }

    const ArenaMemoryStats st = arena.memoryStats();
    const size_t style_bytes = styles.size() * sizeof(ComputedStyleCore);
    const size_t total_with_styles_used = st.total_used_bytes + style_bytes;
    const size_t total_with_styles_cap = st.total_capacity_bytes + style_bytes;

    std::printf("1,000-element DOM + Style memory:\n");
    std::printf("  DOM used     = %zu B (headers=%zu, elems=%zu, pools=%zu, atoms=%zu)\n",
                st.total_used_bytes, st.header_bytes, st.element_bytes, st.pool_bytes, st.atom_bytes);
    std::printf("  DOM capacity = %zu B\n", st.total_capacity_bytes);
    std::printf("  Styles (1000 x %zu B) = %zu B (all share kDefaultRareData!)\n",
                sizeof(ComputedStyleCore), style_bytes);
    std::printf("  Total (used + styles) = %zu B (%.1f KB)\n",
                total_with_styles_used, static_cast<double>(total_with_styles_used) / 1024.0);
    std::printf("  Total (cap  + styles) = %zu B (%.1f KB)\n",
                total_with_styles_cap, static_cast<double>(total_with_styles_cap) / 1024.0);

    CHECK(total_with_styles_used < 300u * 1024u);
    CHECK(total_with_styles_cap < 300u * 1024u);
    CHECK(styles[0].hasDefaultRare());
    CHECK(&styles[0].rare() == &styles[999].rare());
    return 0;
}

static int test_cow_rare_data_and_bitset() {
    ComputedStyleCore a;
    ComputedStyleCore b;
    CHECK(a.hasDefaultRare());
    CHECK(b.hasDefaultRare());
    CHECK(&a.rare() == &b.rare());

    // Mutating rare field on a detaches a only
    a.rareMut().aspect_ratio = 16.0f / 9.0f;
    CHECK(!a.hasDefaultRare());
    CHECK(b.hasDefaultRare());
    CHECK(a.rareRefCount() == 1);
    CHECK(std::fabs(a.rare().aspect_ratio - (16.0f / 9.0f)) < 1e-4f);
    CHECK(b.rare().aspect_ratio == 0.0f);

    // Copying a shares the heap StyleRareData (refcount == 2)
    ComputedStyleCore c = a;
    CHECK(&c.rare() == &a.rare());
    CHECK(a.rareRefCount() == 2);

    // Mutating c triggers CoW detach
    c.rareMut().order = 7;
    CHECK(&c.rare() != &a.rare());
    CHECK(a.rareRefCount() == 1);
    CHECK(c.rareRefCount() == 1);
    CHECK(a.rare().order == 0);
    CHECK(c.rare().order == 7);

    // Move resets source to default rare
    ComputedStyleCore d = std::move(c);
    CHECK(c.hasDefaultRare());
    CHECK(d.rare().order == 7);
    CHECK(d.rareRefCount() == 1);

    // PropertyBitset across all 251 properties
    PropertyBitset bs;
    CHECK(!bs.any());
    for (DongPropertyId id = 1; id < DONG_PROP_COUNT; ++id) {
        CHECK(!bs.test(id));
        bs.set(id);
        CHECK(bs.test(id));
    }
    bs.clear(DONG_PROP_DISPLAY);
    CHECK(!bs.test(DONG_PROP_DISPLAY));
    CHECK(bs.test(DONG_PROP_CONTENT));
    bs.reset();
    CHECK(!bs.any());

    CHECK(parsePropertyId("display") == DONG_PROP_DISPLAY);
    CHECK(parsePropertyId("BACKGROUND-COLOR") == DONG_PROP_BACKGROUND_COLOR);
    CHECK(parsePropertyId("-webkit-line-clamp") == DONG_PROP_WEBKIT_LINE_CLAMP);
    CHECK(parsePropertyId("content") == DONG_PROP_CONTENT);
    CHECK(parsePropertyId("does-not-exist") == DONG_PROP_NONE);
    return 0;
}

static int test_tokenizer_url_quotes_comments() {
    const std::string_view decls =
        "content: \"a; b: c \\\"d; e\\\"\"; "
        "background-image: url(data:image/svg+xml;utf8,<svg xmlns='http://example.com;x'><rect/></svg>); "
        "/* color: red; display: none; */ "
        "color: #ff0088 !important; "
        "padding: 4px 8px; "
        "opacity: 0.5;";

    std::vector<RawDeclaration> out;
    tokenizeDeclarations(decls, out);
    CHECK(out.size() == 5);
    CHECK(out[0].name == "content");
    CHECK(out[0].value == "\"a; b: c \\\"d; e\\\"\"");
    CHECK(!out[0].important);

    CHECK(out[1].name == "background-image");
    CHECK(out[1].value.find("data:image/svg+xml;utf8,") != std::string_view::npos);
    CHECK(!out[1].important);

    CHECK(out[2].name == "color");
    CHECK(out[2].value == "#ff0088");
    CHECK(out[2].important);

    CHECK(out[3].name == "padding");
    CHECK(out[3].value == "4px 8px");

    CHECK(out[4].name == "opacity");
    CHECK(out[4].value == "0.5");

    // Color & compact length parsing
    StyleColor col;
    CHECK(parseColorRgba8("#f08", &col) && col.rgba8 == DONG_RGBA8(0xFF, 0x00, 0x88, 0xFF));
    CHECK(parseColorRgba8("rgba(10, 20, 30, 0.5)", &col) &&
          col.r() == 10 && col.g() == 20 && col.b() == 30 && col.a() == 128);
    CHECK(parseColorRgba8("transparent", &col) && col.isTransparent());

    CompactLength len;
    CHECK(parseCompactLength("12.25px", &len) && len.isPx() && std::fabs(len.value() - 12.25f) < 0.02f);
    CHECK(parseCompactLength("50%", &len) && len.isPercent() && std::fabs(len.value() - 50.0f) < 0.02f);
    CHECK(parseCompactLength("auto", &len) && len.isAuto());
    CHECK(parseCompactLength("1.5fr", &len) && len.unit() == LengthUnit::Fr &&
          std::fabs(len.value() - 1.5f) < 0.02f);
    return 0;
}

static int test_selector_bloom_and_cascade() {
    DOMArena arena;
    AtomTable& atoms = arena.atoms();

    const DongAtomId cls_panel = atoms.intern("panel");
    const DongAtomId cls_list = atoms.intern("list");
    const DongAtomId cls_item = atoms.intern("item");
    const DongAtomId cls_active = atoms.intern("active");
    const DongAtomId cls_unrelated = atoms.intern("unrelated");

    // Tree:
    //   div.panel > ul.list > [li.item#first[data-kind="hud"], li.item.active]
    //   div.unrelated > span.item
    const DongNodeHandle doc = arena.createDocument();
    const DongNodeHandle panel = arena.createElement("div");
    arena.addClass(panel, cls_panel);
    const DongNodeHandle ul = arena.createElement("ul");
    arena.addClass(ul, cls_list);
    const DongNodeHandle li1 = arena.createElement("li");
    arena.addClass(li1, cls_item);
    arena.setAttr(li1, static_cast<DongAtomId>(BuiltinAtom::Id), "first");
    arena.setAttr(li1, atoms.intern("data-kind"), "hud");
    arena.setAttr(li1, static_cast<DongAtomId>(BuiltinAtom::Href), "https://example.com/icon.png");
    const DongNodeHandle li2 = arena.createElement("li");
    arena.addClass(li2, cls_item);
    arena.addClass(li2, cls_active);
    arena.setStateFlag(li2, kElemStateHover, true);

    const DongNodeHandle other = arena.createElement("div");
    arena.addClass(other, cls_unrelated);
    const DongNodeHandle span_item = arena.createElement("span");
    arena.addClass(span_item, cls_item);

    const DongNodeHandle h1 = arena.createElement("h1");
    const DongNodeHandle p1 = arena.createElement("p");

    CHECK(arena.appendChild(doc, panel) == DONG_RESULT_OK);
    CHECK(arena.appendChild(panel, ul) == DONG_RESULT_OK);
    CHECK(arena.appendChild(ul, li1) == DONG_RESULT_OK);
    CHECK(arena.appendChild(ul, li2) == DONG_RESULT_OK);
    CHECK(arena.appendChild(doc, other) == DONG_RESULT_OK);
    CHECK(arena.appendChild(other, span_item) == DONG_RESULT_OK);
    CHECK(arena.appendChild(doc, h1) == DONG_RESULT_OK);
    CHECK(arena.appendChild(doc, p1) == DONG_RESULT_OK);

    StyleSheetV2 sheet;
    sheet.parse(R"(
        /* Comment ignored */
        @media screen { .ignored { color: black; } }
        .item { color: #111111; padding: 2px 6px; font-size: 14px; }
        div.panel > ul.list li.item { background-color: #223344; border-radius: 4px; }
        div.panel .item.active:hover { color: #00ff00; display: flex; }
        #first { color: #ff0000; }
        .item[data-kind="hud"][href^="https://"][href$=".png"][href*="example"] { opacity: 0.75; }
        .item { font-size: 18px !important; }
        div.panel #first { font-size: 12px; }
        h1 + p { color: #0000ff; }
    )", atoms);

    CHECK(sheet.ruleCount() == 9);

    // Bloom filter for li1: panel, ul.list
    AncestorBloomFilter bloom_li1;
    bloom_li1.addElement(arena, panel);
    bloom_li1.addElement(arena, ul);

    ComputedStyleCore st_li1;
    PropertyBitset set_mask, imp_mask;
    MatchStats stats_li1;
    sheet.computeCascade(arena, li1, bloom_li1, atoms, st_li1, &set_mask, &imp_mask, &stats_li1);

    CHECK(st_li1.color.rgba8 == DONG_RGBA8(0xFF, 0x00, 0x00, 0xFF));          // #first beats .item
    CHECK(st_li1.background_color.rgba8 == DONG_RGBA8(0x22, 0x33, 0x44, 0xFF)); // descendant matched
    CHECK(std::fabs(st_li1.borderRadiusPx(0) - 4.0f) < 0.07f);
    CHECK(std::fabs(st_li1.padding[0].value() - 2.0f) < 0.02f);
    CHECK(std::fabs(st_li1.padding[1].value() - 6.0f) < 0.02f);
    CHECK(std::fabs(st_li1.font_size - 18.0f) < 0.02f);                       // !important beats #first
    CHECK(imp_mask.test(DONG_PROP_FONT_SIZE));
    CHECK(set_mask.test(DONG_PROP_BACKGROUND_COLOR));
    CHECK(std::fabs(st_li1.opacityFloat() - 0.75f) < 0.01f);                  // attr selectors matched

    // Bloom filter pruning on span.item under div.unrelated (missing .panel / ul.list!)
    AncestorBloomFilter bloom_other;
    bloom_other.addElement(arena, other);
    ComputedStyleCore st_other;
    MatchStats stats_other;
    sheet.computeCascade(arena, span_item, bloom_other, atoms, st_other, nullptr, nullptr, &stats_other);
    std::printf("Bloom stats (span.item): candidates=%zu, bloom_pruned=%zu, matched=%zu\n",
                stats_other.candidates_checked, stats_other.bloom_pruned, stats_other.matched);
    CHECK(stats_other.bloom_pruned >= 1);
    CHECK(st_other.background_color.isTransparent());

    // Hover + descendant match on li2
    ComputedStyleCore st_li2;
    sheet.computeCascade(arena, li2, bloom_li1, atoms, st_li2);
    CHECK(st_li2.display == DONG_DISPLAY_FLEX);
    CHECK(st_li2.color.rgba8 == DONG_RGBA8(0x00, 0xFF, 0x00, 0xFF));

    // Sibling combinator (h1 + p)
    AncestorBloomFilter bloom_root;
    ComputedStyleCore st_p1;
    sheet.computeCascade(arena, p1, bloom_root, atoms, st_p1);
    CHECK(st_p1.color.rgba8 == DONG_RGBA8(0x00, 0x00, 0xFF, 0xFF));

    // Pseudo-element selector parsing & Phase 2 CSS extensions (@font-face, @media, calc(), var() fallback, text-shadow, typography)
    std::vector<CompiledSelector> psels;
    CHECK(parseSelectorList("li.item::before", atoms, psels));
    CHECK(psels.size() == 1 && psels[0].pseudo_element == DONG_PSEUDO_BEFORE);

    StyleSheetV2 ext_sheet;
    ext_sheet.parse(R"(
        @font-face {
            font-family: "Font Awesome 6 Free";
            font-weight: 900;
            src: url(../webfonts/fa-solid-900.woff2) format("woff2"), url(../webfonts/fa-solid-900.ttf) format("truetype");
        }
        @media (min-width: 700px) {
            #first { width: calc(100% - 40px); }
        }
        #first {
            color: var(--missing-color, #123456);
            letter-spacing: 2px;
            text-transform: uppercase;
            text-shadow: 0 0 10px rgba(0, 240, 255, 0.8), 2px 2px 4px #000000;
        }
        #first::before { content: "\f132"; }
    )", atoms, "local_resources/font-awesome/css");

    CHECK(ext_sheet.fontFaces().size() == 1);
    CHECK(ext_sheet.fontFaces()[0].family == "Font Awesome 6 Free");
    CHECK(ext_sheet.fontFaces()[0].src_url == "local_resources/font-awesome/webfonts/fa-solid-900.ttf");

    std::vector<MatchedRule> m_small, m_wide, m_before;
    ext_sheet.collectMatchingRules(arena, li1, bloom_li1, m_small, nullptr, 500.0f, 600.0f);
    ext_sheet.collectMatchingRules(arena, li1, bloom_li1, m_wide, nullptr, 800.0f, 600.0f);
    ext_sheet.collectMatchingPseudoRules(arena, li1, DONG_PSEUDO_BEFORE, bloom_li1, m_before, 800.0f, 600.0f);
    CHECK(m_small.size() == 1);
    CHECK(m_wide.size() == 2);
    CHECK(m_before.size() == 1);

    ComputedStyleCore ext_st;
    StyleResolveContext rctx{};
    rctx.viewport_w = 800.0f;
    rctx.viewport_h = 600.0f;
    rctx.percent_basis_w = 500.0f;
    for (const auto& mr : m_wide) {
        const auto& rule = ext_sheet.rules()[mr.rule_index];
        for (uint32_t d = 0; d < rule.decl_count; ++d) {
            applyDeclaration(ext_sheet.declarations()[rule.decl_offset + d],
                             ext_sheet.stringArena(), atoms, ext_st, &rctx);
        }
    }
    CHECK(ext_st.color.rgba8 == DONG_RGBA8(0x12, 0x34, 0x56, 0xFF));
    CHECK(ext_st.width.isPx() && std::fabs(ext_st.width.value() - 460.0f) < 0.1f);
    CHECK(std::fabs(ext_st.rare().letter_spacing - 2.0f) < 0.01f);
    CHECK(ext_st.rare().text_transform == DONG_TEXT_TRANSFORM_UPPERCASE);
    CHECK(ext_st.rare().text_shadows.size() == 2);

    bool gen_box = false;
    std::string decoded_utf8;
    CHECK(decodeCssContentString("\"\\f132\"", gen_box, decoded_utf8));
    CHECK(gen_box && decoded_utf8 == "\xEF\x84\xB2");
    return 0;
}

static int test_id_map_tombstones_and_detach() {
    DOMArena arena;
    const DongNodeHandle doc = arena.createDocument();
    const DongAtomId id_attr = static_cast<DongAtomId>(BuiltinAtom::Id);

    // 256-cycle create/destroy id stress (exceeds initial 32-slot id_map_ many times).
    const DongNodeHandle anchor = arena.createElement("div");
    CHECK(arena.appendChild(doc, anchor) == DONG_RESULT_OK);
    CHECK(arena.setAttr(anchor, id_attr, "anchor-node") == DONG_RESULT_OK);

    size_t pool_after_warmup = 0;
    for (int i = 0; i < 256; ++i) {
        const std::string id_str = "churn-id-" + std::to_string(i);
        const DongNodeHandle el = arena.createElement("div");
        CHECK(arena.setAttr(el, id_attr, id_str) == DONG_RESULT_OK);
        CHECK(arena.appendChild(doc, el) == DONG_RESULT_OK);
        CHECK(arena.queryId(id_str).index == el.index);
        CHECK(arena.destroyNode(el) == DONG_RESULT_OK);
        CHECK(arena.queryId(id_str).index == 0);
        CHECK(arena.queryId("anchor-node").index == anchor.index);
        if (i == 4) {
            pool_after_warmup = arena.memoryStats().pool_bytes;
        }
    }
    CHECK(arena.memoryStats().pool_bytes <= pool_after_warmup + 4096u);

    // remove() must detach subtree IDs from queryId; re-attaching restores them.
    const DongNodeHandle parent = arena.createElement("section");
    const DongNodeHandle child = arena.createElement("span");
    CHECK(arena.setAttr(parent, id_attr, "sec-root") == DONG_RESULT_OK);
    CHECK(arena.setAttr(child, id_attr, "sec-child") == DONG_RESULT_OK);
    CHECK(arena.appendChild(parent, child) == DONG_RESULT_OK);
    CHECK(arena.appendChild(doc, parent) == DONG_RESULT_OK);
    CHECK(arena.queryId("sec-root").index == parent.index);
    CHECK(arena.queryId("sec-child").index == child.index);

    CHECK(arena.remove(parent) == DONG_RESULT_OK);
    CHECK(arena.queryId("sec-root").index == 0);
    CHECK(arena.queryId("sec-child").index == 0);

    CHECK(arena.appendChild(doc, parent) == DONG_RESULT_OK);
    CHECK(arena.queryId("sec-root").index == parent.index);
    CHECK(arena.queryId("sec-child").index == child.index);

    // insertBefore re-attach also restores subtree IDs.
    CHECK(arena.remove(parent) == DONG_RESULT_OK);
    CHECK(arena.queryId("sec-root").index == 0);
    CHECK(arena.queryId("sec-child").index == 0);
    CHECK(arena.insertBefore(doc, parent, anchor) == DONG_RESULT_OK);
    CHECK(arena.queryId("sec-root").index == parent.index);
    CHECK(arena.queryId("sec-child").index == child.index);

    // Detached DocumentFragment child with id must NOT be indexed until attached to doc.
    const DongNodeHandle frag = arena.createDocumentFragment();
    const DongNodeHandle fchild = arena.createElement("div");
    CHECK(arena.setAttr(fchild, id_attr, "frag-child") == DONG_RESULT_OK);
    CHECK(arena.queryId("frag-child").index == 0);
    CHECK(arena.appendChild(frag, fchild) == DONG_RESULT_OK);
    CHECK(arena.queryId("frag-child").index == 0);
    CHECK(arena.appendChild(doc, fchild) == DONG_RESULT_OK);
    CHECK(arena.queryId("frag-child").index == fchild.index);
    CHECK(arena.remove(fchild) == DONG_RESULT_OK);
    CHECK(arena.queryId("frag-child").index == 0);
    CHECK(arena.destroyNode(fchild) == DONG_RESULT_OK);
    CHECK(arena.destroyNode(frag) == DONG_RESULT_OK);

    // Detached element with same id as live in-document element must NOT clobber or erase it.
    const DongNodeHandle clone = arena.createElement("div");
    CHECK(arena.setAttr(clone, id_attr, "anchor-node") == DONG_RESULT_OK);
    CHECK(arena.queryId("anchor-node").index == anchor.index);
    CHECK(arena.setAttr(clone, id_attr, "other-detached-id") == DONG_RESULT_OK);
    CHECK(arena.queryId("anchor-node").index == anchor.index);
    CHECK(arena.queryId("other-detached-id").index == 0);
    CHECK(arena.setAttr(clone, id_attr, "anchor-node") == DONG_RESULT_OK);
    CHECK(arena.removeAttr(clone, id_attr) == DONG_RESULT_OK);
    CHECK(arena.queryId("anchor-node").index == anchor.index);
    CHECK(arena.setAttr(clone, id_attr, "anchor-node") == DONG_RESULT_OK);
    CHECK(arena.destroyNode(clone) == DONG_RESULT_OK);
    CHECK(arena.queryId("anchor-node").index == anchor.index);

    // clearChildren() removes subtree IDs.
    CHECK(arena.clearChildren(doc) == DONG_RESULT_OK);
    CHECK(arena.queryId("anchor-node").index == 0);
    CHECK(arena.queryId("sec-root").index == 0);
    CHECK(arena.queryId("sec-child").index == 0);
    CHECK(arena.destroyNode(doc) == DONG_RESULT_OK);
    return 0;
}

static int test_large_pool_reuse() {
    DOMArena arena;
    const std::string big_str_a(700, 'A');
    const std::string big_str_b(680, 'B');
    std::string_view sv;

    // >512B string pool reuse.
    size_t baseline_pool = 0;
    for (int i = 0; i < 64; ++i) {
        const std::string& payload = (i % 2 == 0) ? big_str_a : big_str_b;
        const DongNodeHandle t = arena.createText(payload);
        CHECK(arena.getText(t, &sv) == DONG_RESULT_OK && sv == payload);
        if (i == 0) {
            baseline_pool = arena.memoryStats().pool_bytes;
        } else {
            CHECK(arena.memoryStats().pool_bytes == baseline_pool);
        }
        CHECK(arena.destroyNode(t) == DONG_RESULT_OK);
    }

    // >128 class list and attr list reuse.
    std::vector<DongAtomId> many_classes;
    many_classes.reserve(200);
    for (int i = 0; i < 200; ++i) {
        many_classes.push_back(arena.atoms().intern("c" + std::to_string(i)));
    }
    std::vector<DongAtomId> attr_names;
    attr_names.reserve(200);
    for (int i = 0; i < 200; ++i) {
        attr_names.push_back(arena.atoms().intern("data-k" + std::to_string(i)));
    }

    size_t after_first_large_elem = 0;
    for (int cycle = 0; cycle < 16; ++cycle) {
        const DongNodeHandle el = arena.createElement("div");
        CHECK(arena.setClasses(el, many_classes) == DONG_RESULT_OK);
        for (int i = 0; i < 200; ++i) {
            CHECK(arena.setAttr(el, attr_names[static_cast<size_t>(i)], "v") == DONG_RESULT_OK);
        }
        CHECK(arena.classes(el).size() == 200);
        CHECK(arena.attrs(el).size() == 200);
        if (cycle == 0) {
            after_first_large_elem = arena.memoryStats().pool_bytes;
        } else {
            CHECK(arena.memoryStats().pool_bytes == after_first_large_elem);
        }
        CHECK(arena.destroyNode(el) == DONG_RESULT_OK);
    }
    return 0;
}

static int test_inline_style_store_reuse() {
    AtomTable atoms;
    InlineStyleStore store;

    CSSDeclaration raw_decl{};
    raw_decl.value_kind = DeclValueKind::RawString;
    const std::string val1 = "url(https://example.com/assets/bg-panel-v1.png)";
    const std::string val2 = "url(https://example.com/assets/bg-panel-v2.png)";

    for (int i = 0; i < 64; ++i) {
        uint32_t slot = 0;
        store.setOrReplaceInline(slot, DONG_PROP_BACKGROUND_IMAGE, raw_decl, val1);
        CHECK(slot == 1u);
        store.setOrReplaceInline(slot, DONG_PROP_BACKGROUND_IMAGE, raw_decl, val2);
        const InlineDeclRange r = store.range(slot);
        CHECK(r.count == 1u);
        const CSSDeclaration& d = store.decls[r.offset];
        CHECK(std::string_view(store.string_arena.data() + d.raw_offset, d.v.raw_len) == val2);

        CHECK(store.unsetProperty(slot, DONG_PROP_BACKGROUND_IMAGE));
        CHECK(slot == 0u);
        CHECK(store.decls.empty());
        CHECK(store.string_arena.empty());
    }

    // Overwrite via replaceDeclarations + freeRange + tombstone reclamation.
    uint32_t s1 = store.addDeclarations("color: #ff0000; background-image: url(a.png);", atoms);
    uint32_t s2 = store.addDeclarations("content: \"hello-world-slice\";", atoms);
    CHECK(s1 != 0 && s2 != 0);
    const size_t peak_decls = store.decls.size();
    const size_t peak_str = store.string_arena.size();
    for (int i = 0; i < 32; ++i) {
        store.replaceDeclarations(s1, "color: #00ff00; background-image: url(b.png);", atoms);
        CHECK(store.decls.size() <= peak_decls);
        CHECK(store.string_arena.size() <= peak_str);
    }
    // Simulate legacy prop_id = DONG_PROP_NONE tombstone left by external caller.
    InlineDeclRange r2 = store.range(s2);
    CHECK(r2.count == 1u);
    store.decls[r2.offset].prop_id = DONG_PROP_NONE;
    store.setOrReplaceInline(s2, DONG_PROP_CONTENT, raw_decl, "\"reclaimed\"");
    store.freeRange(s1);
    store.freeRange(s2);
    CHECK(store.decls.empty());
    CHECK(store.string_arena.empty());
    CHECK(store.freeRangeSlotCount() == 2u);
    return 0;
}

static int test_parse_utils_locale_independent() {
    float f = 0.0f;
    size_t pos = 0;
    CHECK(dong::parse::tryParseFloat("12.25", f) && std::fabs(f - 12.25f) < 1e-5f);
    CHECK(!dong::parse::tryParseFloat("12.25px", f));
    CHECK(dong::parse::tryParseFloat("12.25px", f, &pos) && std::fabs(f - 12.25f) < 1e-5f && pos == 5u);
    CHECK(dong::parse::parseFloatOr("bad", -3.5f) == -3.5f);

    double d = 0.0;
    CHECK(dong::parse::tryParseDouble("-42.75", d) && std::fabs(d + 42.75) < 1e-9);
    CHECK(dong::parse::tryParseDouble("3.5em", d, &pos) && std::fabs(d - 3.5) < 1e-9 && pos == 3u);
    return 0;
}

static int test_platform_utf8_fs() {
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() /
        fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(
            "dong_utf8_\xE6\xB5\x8B\xE8\xAF\x95_dir")));
    std::error_code ec;
    fs::create_directories(tmp_dir, ec);
    CHECK(!ec);

    const fs::path data_file = tmp_dir /
        fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(
            "\xE6\x96\x87\xE4\xBB\xB6_\xE8\xB7\xAF\xE5\xBE\x84.txt")));
    const fs::path empty_file = tmp_dir /
        fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(
            "\xE7\xA9\xBA\xE6\x96\x87\xE4\xBB\xB6.txt")));

    const std::string payload = "hello \xE4\xB8\xAD\xE6\x96\x87 UTF-8!";
    {
        std::ofstream ofs(data_file, std::ios::binary);
        CHECK(static_cast<bool>(ofs));
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }
    {
        std::ofstream ofs(empty_file, std::ios::binary);
        CHECK(static_cast<bool>(ofs));
    }

    const std::u8string data_u8 = data_file.u8string();
    const std::string data_utf8(reinterpret_cast<const char*>(data_u8.data()), data_u8.size());
    const std::u8string empty_u8 = empty_file.u8string();
    const std::string empty_utf8(reinterpret_cast<const char*>(empty_u8.data()), empty_u8.size());

    DongPlatform* plat = dong_platform_get();
    DongFileSystem* fs_api = dong_platform_get_file_system(plat);
    CHECK(fs_api != nullptr);
    CHECK(dong_fs_exists(fs_api, data_utf8.c_str()) == 1);
    CHECK(dong_fs_exists(fs_api, empty_utf8.c_str()) == 1);

    DongFileData fd{};
    CHECK(dong_fs_read_all(fs_api, data_utf8.c_str(), &fd) == DONG_FS_OK);
    CHECK(fd.size == payload.size());
    CHECK(fd.data != nullptr);
    CHECK(std::memcmp(fd.data, payload.data(), payload.size()) == 0);
    dong_fs_free_data(fs_api, &fd);
    CHECK(fd.data == nullptr && fd.size == 0);

    CHECK(dong_fs_read_all(fs_api, empty_utf8.c_str(), &fd) == DONG_FS_OK);
    CHECK(fd.size == 0 && fd.data == nullptr);
    dong_fs_free_data(fs_api, &fd);
    CHECK(fd.data == nullptr && fd.size == 0);

    fs::remove_all(tmp_dir, ec);
    return 0;
}

static int test_profiler_multithreaded_stress() {
    namespace fs = std::filesystem;
    const fs::path dump_path = fs::temp_directory_path() / "dong_profiler_stress_test.json";
    const std::string dump_str = dump_path.string();

    dong_profiler_set_enabled(1);
    dong_profiler_init();

    std::atomic<bool> stop{false};
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t) {
        workers.emplace_back([&stop, t]() {
            const std::string label = "worker_" + std::to_string(t);
            int iter = 0;
            while (!stop.load(std::memory_order_acquire) || iter < 200) {
                dong_profiler_begin(label.c_str(), "stress");
                dong_profiler_instant("tick", "stress");
                dong_profiler_sample_i64("iter", "stress", iter);
                dong_profiler_end();
                ++iter;
                if (iter >= 2000) break;
            }
        });
    }

    int dump_ok = 0;
    for (int i = 0; i < 8; ++i) {
        if (dong_profiler_dump(dump_str.c_str()) == 0) ++dump_ok;
        if (i == 3) {
            dong_profiler_clear();
        }
        if (i == 5) {
            dong_profiler_shutdown();
            dong_profiler_init();
        }
    }
    stop.store(true, std::memory_order_release);
    for (auto& w : workers) w.join();

    // Ensure final dump succeeds after concurrent shutdown/re-init cycles.
    dong_profiler_begin("final", "stress");
    dong_profiler_end();
    CHECK(dong_profiler_dump(dump_str.c_str()) == 0);
    CHECK(dump_ok >= 1);

    {
        std::ifstream ifs(dump_path, std::ios::binary);
        CHECK(static_cast<bool>(ifs));
        std::string json((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        CHECK(json.find("\"traceEvents\"") != std::string::npos);
        CHECK(json.find("\"final\"") != std::string::npos);
    }

    dong_profiler_shutdown();
    dong_profiler_set_enabled(0);
    std::error_code ec;
    fs::remove(dump_path, ec);
    return 0;
}

static int test_w2_css_keywords_border_image_radius_transforms_selectors() {
    DOMArena arena;
    AtomTable& atoms = arena.atoms();
    const DongNodeHandle doc = arena.createDocument();

    // 1. Global keywords: initial, inherit, unset, revert
    ComputedStyleCore parent_st{};
    parent_st.color = StyleColor::fromRgba(0x11, 0xAA, 0x55, 0xFF);
    parent_st.font_size = 24.0f;
    parent_st.display = DONG_DISPLAY_FLEX;
    parent_st.background_color = StyleColor::fromRgba(0x33, 0x44, 0x55, 0xFF);
    parent_st.padding[0] = CompactLength::px(18.0f);

    ComputedStyleCore ua_h1{};
    ua_h1.display = DONG_DISPLAY_BLOCK;
    ua_h1.font_size = 32.0f;
    ua_h1.font_weight = DONG_FONT_WEIGHT_700;

    StyleResolveContext rctx{};
    rctx.parent_font_size = parent_st.font_size;
    rctx.root_font_size = 16.0f;
    rctx.viewport_w = 1280.0f;
    rctx.viewport_h = 720.0f;
    rctx.percent_basis_w = 400.0f;
    rctx.percent_basis_h = 200.0f;
    rctx.parent_style = &parent_st;
    rctx.ua_style = &ua_h1;

    auto applyCssBlock = [&](std::string_view css_block, ComputedStyleCore& target) {
        std::vector<CSSDeclaration> decls;
        std::string str_arena;
        compileDeclarations(css_block, atoms, str_arena, decls);
        for (const auto& d : decls) {
            applyDeclaration(d, str_arena, atoms, target, &rctx);
        }
    };

    ComputedStyleCore kw_st = ua_h1;
    kw_st.color = StyleColor::fromRgba(0xFF, 0, 0, 0xFF);
    kw_st.background_color = StyleColor::fromRgba(0xAA, 0xBB, 0xCC, 0xFF);
    kw_st.display = DONG_DISPLAY_INLINE;
    kw_st.padding[0] = CompactLength::px(10.0f);

    // unset on inherited (color) -> parent_st.color; unset on non-inherited (background-color) -> initial transparent
    // inherit on non-inherited (padding-top) -> parent_st.padding[0] (18px)
    // revert on font-size & display -> ua_h1 (32px, block); initial on font-weight -> normal (400)
    applyCssBlock("color: unset; background-color: unset; padding-top: inherit; "
                  "font-size: revert; display: revert; font-weight: initial;",
                  kw_st);
    CHECK(kw_st.color.rgba8 == parent_st.color.rgba8);
    CHECK(kw_st.background_color.isTransparent());
    CHECK(kw_st.padding[0].isPx() && std::fabs(kw_st.padding[0].value() - 18.0f) < 0.05f);
    CHECK(std::fabs(kw_st.font_size - 32.0f) < 0.05f);
    CHECK(kw_st.display == DONG_DISPLAY_BLOCK);
    CHECK(kw_st.font_weight == DONG_FONT_WEIGHT_NORMAL);

    // 2. Pill border-radius: 9999px (> 4095.9px uint16_t 1/16px cap) + calc() in shorthands
    ComputedStyleCore pill_st{};
    CHECK(pill_st.hasDefaultRare());
    applyCssBlock("border-radius: 9999px; padding: calc(10% + 4px) calc(2rem - 6px);", pill_st);
    for (int c = 0; c < 4; ++c) {
        CHECK(!pill_st.isBorderRadiusPercent(c));
        CHECK(std::fabs(pill_st.borderRadiusPx(c) - 9999.0f) < 0.5f);
    }
    // 10% of 400 + 4 = 44px; 2 * 16 - 6 = 26px
    CHECK(pill_st.padding[0].isPx() && std::fabs(pill_st.padding[0].value() - 44.0f) < 0.1f);
    CHECK(pill_st.padding[1].isPx() && std::fabs(pill_st.padding[1].value() - 26.0f) < 0.1f);

    // 3. 9-slice border-image shorthand & longhands
    ComputedStyleCore bi_st{};
    applyCssBlock("border-image: url(panel_9slice.png) 12 16 20 24 fill / 8px 12px / 0 round space;", bi_st);
    CHECK(!bi_st.hasDefaultRare());
    CHECK(atoms.resolve(bi_st.rare().border_image_source) == "url(panel_9slice.png)");
    CHECK(std::fabs(bi_st.rare().border_image_slice[0] - 12.0f) < 0.01f && bi_st.rare().border_image_slice_pct[0] == 0);
    CHECK(std::fabs(bi_st.rare().border_image_slice[1] - 16.0f) < 0.01f);
    CHECK(std::fabs(bi_st.rare().border_image_slice[2] - 20.0f) < 0.01f);
    CHECK(std::fabs(bi_st.rare().border_image_slice[3] - 24.0f) < 0.01f);
    CHECK(bi_st.rare().border_image_fill == 1);
    CHECK(std::fabs(bi_st.rare().border_image_width[0] - 8.0f) < 0.01f && bi_st.rare().border_image_width_unit[0] == 1);
    CHECK(std::fabs(bi_st.rare().border_image_width[1] - 12.0f) < 0.01f && bi_st.rare().border_image_width_unit[1] == 1);
    CHECK(bi_st.rare().border_image_repeat_h == DONG_BORDER_IMAGE_REPEAT_ROUND);
    CHECK(bi_st.rare().border_image_repeat_v == DONG_BORDER_IMAGE_REPEAT_SPACE);

    // 4. True 2D 3x2 affine transform order & repeated transforms + matrix()
    ComputedStyleCore tr_rot_then_trans{};
    applyCssBlock("transform: rotate(90deg) translate(100px, 0px);", tr_rot_then_trans);
    float m1[6]{};
    tr_rot_then_trans.rare().evalTransformMatrix(200.0f, 100.0f, m1);
    // R(90deg) * T(100, 0): local +X maps to +Y -> translation becomes (0, +100)!
    CHECK(std::fabs(m1[4] - 0.0f) < 0.05f && std::fabs(m1[5] - 100.0f) < 0.05f);

    ComputedStyleCore tr_trans_then_rot{};
    applyCssBlock("transform: translate(100px, 0px) rotate(90deg);", tr_trans_then_rot);
    float m2[6]{};
    tr_trans_then_rot.rare().evalTransformMatrix(200.0f, 100.0f, m2);
    // T(100, 0) * R(90deg): translation stays (100, 0)!
    CHECK(std::fabs(m2[4] - 100.0f) < 0.05f && std::fabs(m2[5] - 0.0f) < 0.05f);

    ComputedStyleCore tr_repeat{};
    applyCssBlock("transform: translateX(15px) translateX(25px) translateY(50%);", tr_repeat);
    float m3[6]{};
    tr_repeat.rare().evalTransformMatrix(200.0f, 80.0f, m3);
    CHECK(std::fabs(m3[4] - 40.0f) < 0.05f && std::fabs(m3[5] - 40.0f) < 0.05f);

    // 5. Newly wired 65+ properties & enum keywords
    ComputedStyleCore ext_props{};
    applyCssBlock(
        "isolation: isolate; place-items: center end; place-self: stretch start; "
        "object-position: 25% 12px; overscroll-behavior: contain none; tab-size: 4; "
        "-webkit-line-clamp: 3; border-inline: 2px dashed #ff0000; border-block-start-width: 5px; "
        "caret-color: #00ffcc; accent-color: #ff4488; appearance: none; "
        "cursor: e-resize; mix-blend-mode: luminosity; "
        "nav-up: #btn-up; nav-right: #btn-right; nav-down: #btn-down; nav-left: #btn-left;",
        ext_props);
    CHECK((ext_props.flags & kStyleFlagIsolation) != 0);
    CHECK(ext_props.align_items == DONG_ALIGN_ITEMS_CENTER);
    CHECK(ext_props.rare().has_justify_items == 1 && ext_props.rare().justify_items == DONG_ALIGN_ITEMS_END);
    CHECK(ext_props.align_self == DONG_ALIGN_SELF_STRETCH);
    CHECK(ext_props.rare().has_justify_self == 1 && ext_props.rare().justify_self == DONG_ALIGN_SELF_START);
    CHECK(ext_props.rare().object_pos_x_pct == 1 && std::fabs(ext_props.rare().object_pos_x - 25.0f) < 0.05f);
    CHECK(ext_props.rare().object_pos_y_pct == 0 && std::fabs(ext_props.rare().object_pos_y - 12.0f) < 0.05f);
    CHECK(ext_props.rare().overscroll_behavior_x == DONG_OVERSCROLL_CONTAIN);
    CHECK(ext_props.rare().overscroll_behavior_y == DONG_OVERSCROLL_NONE);
    CHECK(std::fabs(ext_props.rare().tab_size - 4.0f) < 0.01f && ext_props.rare().tab_size_is_px == 0);
    CHECK(ext_props.rare().line_clamp == 3);
    CHECK(std::fabs(ext_props.borderWidthPx(3) - 2.0f) < 0.05f && ext_props.borderStyle(3) == DONG_BORDER_STYLE_DASHED);
    CHECK(std::fabs(ext_props.borderWidthPx(1) - 2.0f) < 0.05f && ext_props.borderStyle(1) == DONG_BORDER_STYLE_DASHED);
    CHECK(std::fabs(ext_props.borderWidthPx(0) - 5.0f) < 0.05f);
    CHECK(ext_props.rare().has_caret_color == 1 && ext_props.rare().caret_color.rgba8 == DONG_RGBA8(0x00, 0xFF, 0xCC, 0xFF));
    CHECK(ext_props.rare().has_accent_color == 1 && ext_props.rare().accent_color.rgba8 == DONG_RGBA8(0xFF, 0x44, 0x88, 0xFF));
    CHECK(ext_props.rare().appearance == DONG_APPEARANCE_NONE);
    CHECK(ext_props.cursor == DONG_CURSOR_E_RESIZE);
    CHECK(ext_props.rare().mix_blend_mode == DONG_BLEND_LUMINOSITY);
    CHECK(atoms.resolve(ext_props.rare().nav_target[0]) == "#btn-up");
    CHECK(atoms.resolve(ext_props.rare().nav_target[1]) == "#btn-down");
    CHECK(atoms.resolve(ext_props.rare().nav_target[2]) == "#btn-left");
    CHECK(atoms.resolve(ext_props.rare().nav_target[3]) == "#btn-right");

    // 6. Selectors: :not(), :is(), :where(), :nth-child(), :nth-of-type(), :first/last-of-type,
    //    :focus-visible, [attr~=val], :empty with comment node, @media not & prefers-color-scheme
    const DongNodeHandle list = arena.createElement("div");
    CHECK(arena.appendChild(doc, list) == DONG_RESULT_OK);

    const DongNodeHandle h2 = arena.createElement("h2");
    CHECK(arena.appendChild(list, h2) == DONG_RESULT_OK);
    // Put a comment inside h2 -> h2 MUST still match :empty!
    const DongNodeHandle cmt = arena.createComment("ignored comment");
    CHECK(arena.appendChild(h2, cmt) == DONG_RESULT_OK);

    DongNodeHandle spans[4]{};
    for (int i = 0; i < 4; ++i) {
        spans[i] = arena.createElement("span");
        arena.addClass(spans[i], atoms.intern("tag"));
        if (i == 1) arena.addClass(spans[i], atoms.intern("skip"));
        if (i == 2) {
            arena.setAttr(spans[i], atoms.intern("data-words"), "alpha urgent beta");
            arena.setStateFlag(spans[i], static_cast<ElementStateFlags>(kElemStateFocusVisible), true);
        }
        CHECK(arena.appendChild(list, spans[i]) == DONG_RESULT_OK);
    }

    StyleSheetV2 s2;
    s2.parse(R"(
        h2:empty { color: #112233; }
        span.tag:not(.skip, .absent), div.never:is(.x, .y) { background-color: #203040; }
        :where(div > span.tag) { opacity: 0.25; }
        span.tag { opacity: 0.9; }
        span:nth-of-type(2) { border-top-width: 6px; border-top-style: solid; }
        span:first-of-type { padding-left: 7px; }
        span:last-of-type { padding-right: 9px; }
        div > :nth-child(2n+1) { margin-top: 5px; }
        span[data-words~="urgent"]:focus-visible { outline-width: 3px; outline-style: solid; }
        span::selection { background-color: #ff00aa; }
        @media not (max-width: 600px) {
            span.tag { width: 120px; }
        }
        @media (prefers-color-scheme: dark) {
            h2:empty { background-color: #050607; }
        }
    )", atoms);

    AncestorBloomFilter bloom;
    bloom.addElement(arena, list);

    auto evalNode = [&](DongNodeHandle n, float vw, bool dark) {
        ComputedStyleCore st{};
        std::vector<MatchedRule> matched;
        s2.collectMatchingRules(arena, n, bloom, matched, nullptr, vw, 720.0f, dark);
        for (const auto& mr : matched) {
            const auto& r = s2.rules()[mr.rule_index];
            for (uint32_t k = 0; k < r.decl_count; ++k) {
                applyDeclaration(s2.declarations()[r.decl_offset + k], s2.stringArena(), atoms, st, &rctx);
            }
        }
        return st;
    };

    const ComputedStyleCore st_h2_light = evalNode(h2, 800.0f, false);
    const ComputedStyleCore st_h2_dark = evalNode(h2, 800.0f, true);
    CHECK(st_h2_light.color.rgba8 == DONG_RGBA8(0x11, 0x22, 0x33, 0xFF)); // :empty ignored comment!
    CHECK(st_h2_light.margin[0].isPx() && std::fabs(st_h2_light.margin[0].value() - 5.0f) < 0.05f); // child #1 (2*0+1)
    CHECK(st_h2_light.background_color.isTransparent());
    CHECK(st_h2_dark.background_color.rgba8 == DONG_RGBA8(0x05, 0x06, 0x07, 0xFF)); // prefers-color-scheme: dark

    const ComputedStyleCore st_s0 = evalNode(spans[0], 800.0f, false);
    const ComputedStyleCore st_s0_narrow = evalNode(spans[0], 500.0f, false);
    const ComputedStyleCore st_s1 = evalNode(spans[1], 800.0f, false);
    const ComputedStyleCore st_s2 = evalNode(spans[2], 800.0f, false);
    const ComputedStyleCore st_s3 = evalNode(spans[3], 800.0f, false);

    CHECK(st_s0.background_color.rgba8 == DONG_RGBA8(0x20, 0x30, 0x40, 0xFF));
    CHECK(st_s1.background_color.isTransparent()); // excluded by :not(.skip, .absent)
    // :where() has 0 specificity, so span.tag { opacity: 0.9 } wins even though declared later/same!
    CHECK(std::fabs(st_s0.opacityFloat() - 0.9f) < 0.02f);
    CHECK(st_s0.padding[3].isPx() && std::fabs(st_s0.padding[3].value() - 7.0f) < 0.05f); // :first-of-type
    CHECK(std::fabs(st_s1.borderWidthPx(0) - 6.0f) < 0.05f); // 2nd <span> (:nth-of-type(2)), even though 3rd child!
    CHECK(st_s1.margin[0].isPx() && std::fabs(st_s1.margin[0].value() - 5.0f) < 0.05f); // 3rd child (:nth-child(2n+1))
    CHECK(std::fabs(st_s2.rare().outline_width - 3.0f) < 0.05f); // [data-words~="urgent"]:focus-visible
    CHECK(st_s3.padding[1].isPx() && std::fabs(st_s3.padding[1].value() - 9.0f) < 0.05f); // :last-of-type
    CHECK(st_s0.width.isPx() && std::fabs(st_s0.width.value() - 120.0f) < 0.05f); // @media not (max-width: 600px)
    CHECK(st_s0_narrow.width.isAuto());

    std::vector<MatchedRule> sel_pseudo;
    s2.collectMatchingPseudoRules(arena, spans[0], DONG_PSEUDO_SELECTION, bloom, sel_pseudo, 800.0f, 720.0f);
    CHECK(sel_pseudo.size() == 1);

    return 0;
}

static int test_w5_slot_bound_and_rare_defaults() {
    DOMArena arena;
    CHECK(arena.slotBound() == 1u);
    CHECK(arena.headerBySlot(0u) == nullptr);
    CHECK(arena.headerBySlot(1u) == nullptr);

    const DongNodeHandle doc = arena.createDocument();
    const DongNodeHandle a = arena.createElement("div");
    const DongNodeHandle b = arena.createElement("span");
    CHECK(arena.appendChild(doc, a) == DONG_RESULT_OK);
    CHECK(arena.appendChild(a, b) == DONG_RESULT_OK);
    CHECK(arena.slotBound() == 4u);
    CHECK(arena.headerBySlot(3u) != nullptr);
    CHECK(arena.headerBySlot(arena.slotBound()) == nullptr);

    const uint32_t bound_before_recycle = arena.slotBound();
    CHECK(arena.destroyNode(b) == DONG_RESULT_OK);
    const DongNodeHandle b_reused = arena.createElement("p");
    CHECK(b_reused.index == b.index);
    CHECK(arena.slotBound() == bound_before_recycle);

    ComputedStyleCore def_style;
    CHECK(def_style.hasDefaultRare());
    CHECK(std::fabs(def_style.rare().border_spacing_x - 2.0f) < 1e-5f);
    CHECK(std::fabs(def_style.rare().border_spacing_y - 2.0f) < 1e-5f);
    return 0;
}

int main() {
    if (test_sizeof_invariants() != 0) return 1;
    if (test_atom_table() != 0) return 1;
    if (test_dom_arena_handles_and_tree() != 0) return 1;
    if (test_id_map_tombstones_and_detach() != 0) return 1;
    if (test_large_pool_reuse() != 0) return 1;
    if (test_inline_style_store_reuse() != 0) return 1;
    if (test_parse_utils_locale_independent() != 0) return 1;
    if (test_platform_utf8_fs() != 0) return 1;
    if (test_profiler_multithreaded_stress() != 0) return 1;
    if (test_1000_element_memory() != 0) return 1;
    if (test_cow_rare_data_and_bitset() != 0) return 1;
    if (test_tokenizer_url_quotes_comments() != 0) return 1;
    if (test_selector_bloom_and_cascade() != 0) return 1;
    if (test_w2_css_keywords_border_image_radius_transforms_selectors() != 0) return 1;
    if (test_w5_slot_bound_and_rare_defaults() != 0) return 1;
    std::printf("ALL test_dom_style_v2 CHECKS PASSED\n");
    return 0;
}
