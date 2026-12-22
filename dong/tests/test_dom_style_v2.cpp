#include "../src/dom/atom_table.hpp"
#include "../src/dom/css/style_v2.hpp"
#include "../src/dom/dom_arena.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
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

int main() {
    if (test_sizeof_invariants() != 0) return 1;
    if (test_atom_table() != 0) return 1;
    if (test_dom_arena_handles_and_tree() != 0) return 1;
    if (test_1000_element_memory() != 0) return 1;
    if (test_cow_rare_data_and_bitset() != 0) return 1;
    if (test_tokenizer_url_quotes_comments() != 0) return 1;
    if (test_selector_bloom_and_cascade() != 0) return 1;
    std::printf("ALL test_dom_style_v2 CHECKS PASSED\n");
    return 0;
}
