/**
 * Standalone C++20 Unit Test Suite for Dong CSS Cascade, Selector AST, CoW ComputedStyle & AnimationController.
 *
 * Links `dong` directly (headless, no GPU/window required).
 * Exit code: 0 on full pass, non-zero on any failure.
 */

#include "dom/css/computed_style.hpp"
#include "dom/css/css_parser.hpp"
#include "dom/css/selector_matcher.hpp"
#include "dom/css/style_engine.hpp"
#include "dom/dom/dom_node.hpp"
#include "dom/html/html_parser.hpp"
#include "animation/animation_controller.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace dong::dom;
using namespace dong::animation;

namespace {

int g_passed = 0;
int g_failed = 0;

bool approxEq(float a, float b, float eps = 0.02f) {
    return std::fabs(a - b) <= eps;
}

std::string toLower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool check(bool cond, const char* expr, const char* test_name, const std::string& detail = {}) {
    if (!cond) {
        std::fprintf(stderr, "  [ASSERT FAIL] %s: %s%s%s\n",
                     test_name, expr,
                     detail.empty() ? "" : " -- ",
                     detail.c_str());
        return false;
    }
    return true;
}

#define CHECK(cond) do { if (!check((cond), #cond, kTestName)) return false; } while (0)
#define CHECK_MSG(cond, msg) do { if (!check((cond), #cond, kTestName, (msg))) return false; } while (0)

struct ParsedDoc {
    DOMNodePtr root;
    StyleEngine engine;
};

ParsedDoc buildStyledDoc(const std::string& html, const std::string& css,
                         float vw = 800.0f, float vh = 600.0f) {
    ParsedDoc doc;
    HTMLParser parser;
    doc.root = parser.parse(html);
    doc.engine.setViewportSize(vw, vh);
    if (!css.empty()) {
        doc.engine.addStylesheet(css);
    }
    if (doc.root) {
        doc.engine.computeStyles(doc.root);
    }
    return doc;
}

DOMNodePtr findById(const DOMNodePtr& root, const std::string& id) {
    if (!root) return nullptr;
    if (root->getType() == DOMNode::NodeType::ELEMENT && root->getAttribute("id") == id) {
        return root;
    }
    for (const auto& child : root->getChildren()) {
        if (auto found = findById(child, id)) return found;
    }
    return nullptr;
}

// ============================================================================
// 1. Compactness, sizeof invariants & Copy-on-Write StyleRareData
// ============================================================================
bool testCompactTypesAndCow() {
    static const char* kTestName = "CompactTypesAndCoW";

    std::printf("  [INFO] sizeof(CSSValue)=%zu, sizeof(CSSRule)=%zu, sizeof(ComputedStyle)=%zu, sizeof(StyleRareData)=%zu\n",
                sizeof(CSSValue), sizeof(CSSRule), sizeof(ComputedStyle), sizeof(StyleRareData));

    CHECK_MSG(sizeof(CSSValue) <= 32, "sizeof(CSSValue)=" + std::to_string(sizeof(CSSValue)));
    CHECK_MSG(sizeof(CSSRule) <= 160, "sizeof(CSSRule)=" + std::to_string(sizeof(CSSRule)));
    CHECK_MSG(sizeof(ComputedStyle) <= 1600, "sizeof(ComputedStyle)=" + std::to_string(sizeof(ComputedStyle)));

    // Default ComputedStyle must NOT allocate StyleRareData
    ComputedStyle def_style;
    CHECK(!def_style.hasRare());
    CHECK(&def_style.rare() == &ComputedStyle::defaultRare());
    CHECK(def_style.effectiveQuotes().size() == 4);
    CHECK(!def_style.hasRare());

    // Copy-on-Write sharing & detach on mutation
    ComputedStyle a;
    a.mutRare().grid_template_columns = "1fr 2fr";
    CHECK(a.hasRare());
    ComputedStyle b = a;
    CHECK(b.hasRare());
    CHECK(&a.rare() == &b.rare()); // Shared CoW pointer before write

    b.mutRare().grid_template_columns = "100px auto";
    CHECK(&a.rare() != &b.rare()); // Detached on write
    CHECK(a.rare().grid_template_columns == "1fr 2fr");
    CHECK(b.rare().grid_template_columns == "100px auto");

    // Compact CSSValue complex storage for calc() & env()
    CSSValue px(24.0f, CSSValue::Unit::PIXEL);
    CHECK(px.isPixel() && approxEq(px.value, 24.0f));
    CHECK(px.calcExpr() == nullptr);
    CHECK(px.envFallback() == nullptr);

    CSSValue calc_v = CSSParser::parseValue("calc(100% - 20px)");
    CHECK(calc_v.isCalc());
    CHECK(calc_v.calcExpr() != nullptr);

    CSSValue env_v = CSSParser::parseValue("env(safe-area-inset-top, 16px)");
    CHECK(env_v.isEnv());
    CHECK(env_v.envName() == "safe-area-inset-top");
    CHECK(env_v.envFallback() != nullptr);
    CHECK(env_v.envFallback()->isPixel() && approxEq(env_v.envFallback()->value, 16.0f));

    return true;
}

// ============================================================================
// 2. z-index cascade (positive, negative, explicit 0, explicit auto, no wipeout)
// ============================================================================
bool testZIndexCascade() {
    static const char* kTestName = "ZIndexCascade";

    const std::string html = R"(
        <div id="base" class="z10 other"></div>
        <div id="zero" class="z10 z0"></div>
        <div id="neg" class="z10 zneg"></div>
        <div id="reset" class="z10 zauto"></div>
        <div id="unset" class="other"></div>
    )";
    const std::string css = R"(
        .z10 { z-index: 10; }
        .other { color: #ff0000; }
        .z0 { z-index: 0; }
        .zneg { z-index: -5; }
        .zauto { z-index: auto; }
    )";

    auto doc = buildStyledDoc(html, css);

    auto base = findById(doc.root, "base");
    auto zero = findById(doc.root, "zero");
    auto neg = findById(doc.root, "neg");
    auto reset = findById(doc.root, "reset");
    auto unset = findById(doc.root, "unset");
    CHECK(base && zero && neg && reset && unset);

    CHECK(base->getComputedStyle().z_index.has_value());
    CHECK(*base->getComputedStyle().z_index == 10);

    CHECK(zero->getComputedStyle().z_index.has_value());
    CHECK(*zero->getComputedStyle().z_index == 0);

    CHECK(neg->getComputedStyle().z_index.has_value());
    CHECK(*neg->getComputedStyle().z_index == -5);

    CHECK(!reset->getComputedStyle().z_index.has_value());
    CHECK(!unset->getComputedStyle().z_index.has_value());

    return true;
}

// ============================================================================
// 3. Default-value overrides (no sentinel comparison bugs)
// ============================================================================
bool testDefaultValueOverrides() {
    static const char* kTestName = "DefaultValueOverrides";

    const std::string html = R"(
        <div id="parent">
            <div id="box" class="styled reset"></div>
        </div>
    )";
    const std::string css = R"(
        #parent {
            color: #ff0000;
            font-weight: bold;
        }
        .styled {
            color: #00ff00;
            background-color: #ff0000;
            opacity: 0.4;
            width: 240px;
            display: flex;
            position: absolute;
            font-weight: bold;
            border: 2px solid #0000ff;
        }
        .reset {
            color: black;
            background-color: transparent;
            opacity: 1;
            width: auto;
            display: block;
            position: static;
            font-weight: normal;
            border-style: none;
        }
    )";

    auto doc = buildStyledDoc(html, css);
    auto box = findById(doc.root, "box");
    CHECK(box != nullptr);
    const auto& s = box->getComputedStyle();

    CHECK_MSG(toLower(s.color) == "#000000", "color=" + s.color);
    CHECK_MSG(toLower(s.background_color) == "transparent", "bg=" + s.background_color);
    CHECK(approxEq(s.opacity, 1.0f));
    CHECK(s.width.isAuto());
    CHECK(s.display == CSSDisplay::Block);
    CHECK(s.position == CSSPosition::Static);
    CHECK(s.font_weight == CSSFontWeight::Normal);
    CHECK(s.border_style == CSSBorderStyle::None);

    return true;
}

// ============================================================================
// 4. !important and @layer cascade (author vs inline, shorthand vs longhand, reverse layer)
// ============================================================================
bool testImportantAndLayers() {
    static const char* kTestName = "ImportantAndLayers";

    const std::string html = R"(
        <div id="a" class="imp" style="color: #00ff00; margin-top: 4px;"></div>
        <div id="b" class="imp" style="color: #800080 !important;"></div>
        <div id="c" class="layered"></div>
        <div id="d" class="layered-imp"></div>
    )";
    const std::string css = R"(
        @layer base, theme;

        .imp {
            color: #ff0000 !important;
            background-color: #112233 !important;
            margin: 20px !important;
        }
        #a {
            color: #0000ff;
            background: #abcdef;
        }

        @layer theme {
            .layered { color: #00aa00; }
            .layered-imp { color: #00aa00 !important; }
        }
        @layer base {
            .layered { color: #aa0000; }
            .layered-imp { color: #aa0000 !important; }
        }
        .layered-imp { color: #0000aa !important; }
    )";

    auto doc = buildStyledDoc(html, css);
    auto a = findById(doc.root, "a");
    auto b = findById(doc.root, "b");
    auto c = findById(doc.root, "c");
    auto d = findById(doc.root, "d");
    CHECK(a && b && c && d);

    // Author !important beats normal inline & higher-specificity normal author rule
    CHECK_MSG(toLower(a->getComputedStyle().color) == "#ff0000", "a.color=" + a->getComputedStyle().color);
    // Longhand !important beats later normal shorthand
    CHECK_MSG(toLower(a->getComputedStyle().background_color) == "#112233", "a.bg=" + a->getComputedStyle().background_color);
    // Shorthand !important beats normal inline longhand
    CHECK(a->getComputedStyle().margin_top.isPixel() && approxEq(a->getComputedStyle().margin_top.value, 20.0f));

    // Inline !important beats author !important
    CHECK_MSG(toLower(b->getComputedStyle().color) == "#800080", "b.color=" + b->getComputedStyle().color);

    // Normal @layer: theme (order 1) beats base (order 0) even when base appears later in CSS
    CHECK_MSG(toLower(c->getComputedStyle().color) == "#00aa00", "c.color=" + c->getComputedStyle().color);

    // !important @layer (CSS Cascade L5): earlier layer (base) beats later layer (theme) and unlayered!
    CHECK_MSG(toLower(d->getComputedStyle().color) == "#aa0000", "d.color=" + d->getComputedStyle().color);

    return true;
}

// ============================================================================
// 5. Selectors Level 4 (:is, :where, :not, ::pseudo, [attr]) & Precompiled AST
// ============================================================================
bool testSelectorsAndPrecompiledAst() {
    static const char* kTestName = "SelectorsAndPrecompiledAst";

    // Specificity rules
    CHECK(CSSParser::calculateSpecificity("#main") == 10000);
    CHECK(CSSParser::calculateSpecificity(".btn") == 100);
    CHECK(CSSParser::calculateSpecificity("div") == 1);
    CHECK(CSSParser::calculateSpecificity("div::before") == 2); // ::before = +1, not +100
    CHECK(CSSParser::calculateSpecificity(":where(#main.btn)") == 0);
    CHECK(CSSParser::calculateSpecificity(":is(#main, .btn)") == 10000);
    CHECK(CSSParser::calculateSpecificity(":not(.a, .b)") == 100); // :not itself adds 0
    CHECK(CSSParser::calculateSpecificity("[data-id=\"#fake.cls\"]") == 100);

    // Precompiled AST attached directly to CSSRule
    CSSParser parser;
    auto parsed = parser.parse(":is(.a, .b) { color: #123456; }");
    CHECK(parsed.size() == 1); // Comma inside :is(...) must NOT split the rule
    CHECK(parsed[0].compiled_selector != nullptr);
    CHECK(parsed[0].compiled_selector->valid);

    const std::string html = R"(
        <div id="wrap" class="card">
            <span id="s1" class="a"></span>
            <em id="s2" class="b"></em>
            <div id="d1"></div>
            <div id="d2" class="skip"></div>
            <div id="d3" data-list="x,y"></div>
        </div>
    )";
    const std::string css = R"(
        :is(.a, .b) { color: #123456; }
        :where(#wrap) > span + em { background-color: #224466; }
        #wrap > div:not(.skip, .muted) { opacity: 0.25; }
        [data-list="x,y"] { width: 42px; }
    )";

    auto doc = buildStyledDoc(html, css);
    auto s1 = findById(doc.root, "s1");
    auto s2 = findById(doc.root, "s2");
    auto d1 = findById(doc.root, "d1");
    auto d2 = findById(doc.root, "d2");
    auto d3 = findById(doc.root, "d3");
    CHECK(s1 && s2 && d1 && d2 && d3);

    CHECK(toLower(s1->getComputedStyle().color) == "#123456");
    CHECK(toLower(s2->getComputedStyle().color) == "#123456");
    CHECK(toLower(s2->getComputedStyle().background_color) == "#224466");
    CHECK(approxEq(d1->getComputedStyle().opacity, 0.25f));
    CHECK(approxEq(d2->getComputedStyle().opacity, 1.0f)); // excluded by :not(.skip, .muted)
    CHECK(d3->getComputedStyle().width.isPixel() && approxEq(d3->getComputedStyle().width.value, 42.0f));

    return true;
}

// ============================================================================
// 6. CSS Custom Properties (--* / var(), fallback, inheritance, CoW, cycle guard)
// ============================================================================
bool testCustomPropertiesAndVar() {
    static const char* kTestName = "CustomPropertiesAndVar";

    const std::string html = R"(
        <div id="root-box">
            <div id="child1"></div>
            <div id="child2"></div>
            <div id="cycle"></div>
            <div id="inline-var" style="width: var(--pad, 30px);"></div>
        </div>
    )";
    const std::string css = R"(
        #root-box {
            --accent: #ff5500;
            --Accent: #0055ff;
            --pad: 18px;
        }
        #child1 {
            color: var(--accent);
            background-color: var(--missing, #00ff00);
            border-color: var(--Accent);
        }
        #child2 {
            --accent: #336699;
            color: var(--accent);
            width: var(--nope, var(--also-nope, 77px));
        }
        #cycle {
            --a: var(--b);
            --b: var(--a);
            color: var(--a, #abcdef);
        }
    )";

    auto doc = buildStyledDoc(html, css);
    auto root_box = findById(doc.root, "root-box");
    auto c1 = findById(doc.root, "child1");
    auto c2 = findById(doc.root, "child2");
    auto cyc = findById(doc.root, "cycle");
    auto inl = findById(doc.root, "inline-var");
    CHECK(root_box && c1 && c2 && cyc && inl);

    CHECK(toLower(c1->getComputedStyle().color) == "#ff5500");
    CHECK(toLower(c1->getComputedStyle().background_color) == "#00ff00");
    // Case sensitivity: --Accent != --accent
    CHECK(toLower(c1->getComputedStyle().border_color) == "#0055ff");

    // Child override must NOT mutate parent's custom property map
    CHECK(toLower(c2->getComputedStyle().color) == "#336699");
    CHECK(root_box->getComputedStyle().getVariablesIfAny() != nullptr);
    CHECK(root_box->getComputedStyle().getVariablesIfAny()->get("--accent") == "#ff5500");

    // Nested var() fallback
    CHECK(c2->getComputedStyle().width.isPixel() && approxEq(c2->getComputedStyle().width.value, 77.0f));

    // Inline style var() using inherited custom property
    CHECK(inl->getComputedStyle().width.isPixel() && approxEq(inl->getComputedStyle().width.value, 18.0f));

    // Cycle terminates cleanly without crash
    CHECK(cyc->hasComputedStyle());

    return true;
}

// ============================================================================
// 7. @media queries (screen + max-width/min-width, no screen short-circuit, resize)
// ============================================================================
bool testMediaQueries() {
    static const char* kTestName = "MediaQueries";

    const std::string html = R"(<div id="panel" class="panel"></div>)";
    const std::string css = R"(
        .panel { width: 50px; }
        @media screen and (max-width: 600px) {
            .panel { width: 100px; }
        }
        @media screen and (min-width: 601px) {
            .panel { width: 300px; }
        }
        @media print {
            .panel { width: 999px; }
        }
    )";

    // Desktop viewport: 800x600 -> must NOT match max-width: 600px (no "screen" short-circuit!)
    auto doc = buildStyledDoc(html, css, 800.0f, 600.0f);
    auto panel = findById(doc.root, "panel");
    CHECK(panel != nullptr);
    CHECK(panel->getComputedStyle().width.isPixel());
    CHECK_MSG(approxEq(panel->getComputedStyle().width.value, 300.0f),
              "desktop width=" + std::to_string(panel->getComputedStyle().width.value));

    CHECK(!doc.engine.evaluateMediaQuery("screen and (max-width: 600px)"));
    CHECK(doc.engine.evaluateMediaQuery("screen and (min-width: 601px)"));
    CHECK(!doc.engine.evaluateMediaQuery("print"));
    CHECK(doc.engine.evaluateMediaQuery("not print"));

    // Narrow viewport: 500x600 -> switches to 100px
    doc.engine.setViewportSize(500.0f, 600.0f);
    doc.engine.computeStyles(doc.root);
    CHECK(panel->getComputedStyle().width.isPixel());
    CHECK_MSG(approxEq(panel->getComputedStyle().width.value, 100.0f),
              "mobile width=" + std::to_string(panel->getComputedStyle().width.value));

    return true;
}

// ============================================================================
// 8. AnimationController: non-destructive overrides, Paint vs Layout dirty,
//    color interpolation (rgb/rgba/#hex/named), camelCase @keyframes, transitions
// ============================================================================
bool testAnimationController() {
    static const char* kTestName = "AnimationController";

    const std::string html = R"(
        <div id="paint-node" class="pulse-box" style="opacity: 1; color: #ff0000;"></div>
        <div id="layout-node" class="grow-box"></div>
        <div id="trans-node" class="fade-box"></div>
    )";
    const std::string css = R"(
        @keyframes fadeInPulse {
            0% { opacity: 0.2; background-color: rgb(255, 0, 0); }
            100% { opacity: 1; background-color: rgb(0, 0, 255); }
        }
        @keyframes growWidth {
            from { width: 100px; }
            to { width: 200px; }
        }
        .pulse-box {
            animation: fadeInPulse 1s linear;
        }
        .grow-box {
            width: 100px;
            animation: growWidth 1s linear;
        }
        .fade-box {
            opacity: 1;
            transition: opacity 1s linear;
        }
        .fade-box.dim {
            opacity: 0.2;
        }
    )";

    auto doc = buildStyledDoc(html, css);
    auto paint_node = findById(doc.root, "paint-node");
    auto layout_node = findById(doc.root, "layout-node");
    auto trans_node = findById(doc.root, "trans-node");
    CHECK(paint_node && layout_node && trans_node);

    // Check camelCase @keyframes name preserved by CSSParser
    CHECK(doc.engine.getKeyframes("fadeInPulse") != nullptr);
    CHECK(paint_node->getComputedStyle().hasRare());
    CHECK(!paint_node->getComputedStyle().rare().animations.empty());
    CHECK(paint_node->getComputedStyle().rare().animations[0].name == "fadeInPulse");

    // 8a. Paint-only animation: non-destructive override + paint-only dirty flag
    {
        const std::string initial_inline_style = paint_node->getAttribute("style");
        CHECK(!initial_inline_style.empty());

        AnimationController ctrl;
        ctrl.syncNodeAnimations(paint_node, &doc.engine,
                                paint_node->getComputedStyle(),
                                paint_node->getComputedStyle(),
                                /*now_sec=*/0.0, /*allow_transitions=*/false);
        CHECK(ctrl.hasActiveAnimations());

        auto res = ctrl.update(0.5);
        CHECK(res.any_paint_dirty);
        CHECK(!res.any_layout_dirty); // Paint-only properties must NOT trigger layout!

        // Author inline style attribute must remain untouched (non-destructive)
        CHECK_MSG(paint_node->getAttribute("style") == initial_inline_style,
                  "inline style clobbered: " + paint_node->getAttribute("style"));
        CHECK(toLower(paint_node->getComputedStyle().color) == "#ff0000");

        // Midpoint opacity ~= 0.6 and rgb() background-color interpolated (NOT black!)
        CHECK_MSG(approxEq(paint_node->getComputedStyle().opacity, 0.6f, 0.05f),
                  "opacity=" + std::to_string(paint_node->getComputedStyle().opacity));
        const std::string bg = toLower(paint_node->getComputedStyle().background_color);
        CHECK_MSG(!bg.empty() && bg != "#000000" && bg != "transparent",
                  "rgb() color interpolation turned black/empty: " + bg);
    }

    // 8b. Layout-affecting animation sets any_layout_dirty = true
    {
        AnimationController ctrl;
        ctrl.syncNodeAnimations(layout_node, &doc.engine,
                                layout_node->getComputedStyle(),
                                layout_node->getComputedStyle(),
                                /*now_sec=*/0.0, /*allow_transitions=*/false);
        auto res = ctrl.update(0.5);
        CHECK(res.any_paint_dirty);
        CHECK(res.any_layout_dirty);
        CHECK(layout_node->getComputedStyle().width.isPixel());
        CHECK_MSG(approxEq(layout_node->getComputedStyle().width.value, 150.0f, 1.0f),
                  "width=" + std::to_string(layout_node->getComputedStyle().width.value));
    }

    // 8c. Color interpolation across rgb(), rgba(), #hex, and named colors
    {
        const std::string c_rgb = toLower(AnimationController::interpolateColor("rgb(255, 0, 0)", "rgb(0, 0, 255)", 0.5f));
        const std::string c_rgba = toLower(AnimationController::interpolateColor("rgba(255, 0, 0, 0.2)", "rgba(0, 255, 0, 1.0)", 0.5f));
        const std::string c_hex = toLower(AnimationController::interpolateColor("#ff0000", "#0000ff", 0.5f));
        const std::string c_named = toLower(AnimationController::interpolateColor("red", "blue", 0.5f));

        CHECK_MSG(c_rgb == "#800080", "rgb lerp=" + c_rgb);
        CHECK_MSG(c_hex == "#800080", "hex lerp=" + c_hex);
        CHECK_MSG(c_named == "#800080", "named lerp=" + c_named);
        CHECK_MSG(c_rgba.find("rgba(") == 0 && c_rgba != "rgba(0, 0, 0, 0)", "rgba lerp=" + c_rgba);
    }

    // 8d. CSS transition via restyle observer
    {
        AnimationController ctrl;
        double clock_sec = 0.0;
        doc.engine.setRestyleObserver([&](const DOMNodePtr& node,
                                          const ComputedStyle& prev_s,
                                          const ComputedStyle& new_s,
                                          bool had_prior) {
            ctrl.syncNodeAnimations(node, &doc.engine, prev_s, new_s, clock_sec, had_prior);
        });

        trans_node->setAttribute("class", "fade-box dim");
        doc.engine.recomputeNodeStyleFull(trans_node);
        CHECK(ctrl.hasActiveAnimations());
        // At t=0, transition holds starting value (opacity=1.0)
        CHECK_MSG(approxEq(trans_node->getComputedStyle().opacity, 1.0f, 0.05f),
                  "t=0 opacity=" + std::to_string(trans_node->getComputedStyle().opacity));

        // At t=0.5, transition reaches midpoint (opacity=0.6) with paint-only dirty
        auto mid = ctrl.update(0.5);
        CHECK(mid.any_paint_dirty);
        CHECK(!mid.any_layout_dirty);
        CHECK_MSG(approxEq(trans_node->getComputedStyle().opacity, 0.6f, 0.05f),
                  "t=0.5 opacity=" + std::to_string(trans_node->getComputedStyle().opacity));

        // At t=1.0, transition completes and reaches target (opacity=0.2)
        auto end = ctrl.update(1.0);
        CHECK(end.any_paint_dirty);
        CHECK(!ctrl.hasActiveAnimations());
        CHECK_MSG(approxEq(trans_node->getComputedStyle().opacity, 0.2f, 0.05f),
                  "t=1.0 opacity=" + std::to_string(trans_node->getComputedStyle().opacity));

        doc.engine.setRestyleObserver(nullptr);
    }

    return true;
}

using TestFn = bool (*)();

struct TestCase {
    const char* name;
    TestFn fn;
};

} // namespace

int main() {
    const TestCase tests[] = {
        {"CompactTypesAndCoW", testCompactTypesAndCow},
        {"ZIndexCascade", testZIndexCascade},
        {"DefaultValueOverrides", testDefaultValueOverrides},
        {"ImportantAndLayers", testImportantAndLayers},
        {"SelectorsAndPrecompiledAst", testSelectorsAndPrecompiledAst},
        {"CustomPropertiesAndVar", testCustomPropertiesAndVar},
        {"MediaQueries", testMediaQueries},
        {"AnimationController", testAnimationController},
    };

    for (const auto& t : tests) {
        std::printf("[RUN ] %s\n", t.name);
        if (t.fn()) {
            std::printf("[PASS] %s\n", t.name);
            ++g_passed;
        } else {
            std::printf("[FAIL] %s\n", t.name);
            ++g_failed;
        }
    }

    std::printf("\nSummary: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
