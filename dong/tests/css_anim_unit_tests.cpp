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
#include "dom/event_system.hpp"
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

// ============================================================================
// 9. Inheritance & Global Keywords (line-height: initial, list-style-*, table, color-scheme)
// ============================================================================
bool testInheritanceAndGlobalKeywords() {
    static const char* kTestName = "InheritanceAndGlobalKeywords";

    const std::string html = R"(
        <div id="parent">
            <div id="lh-default"></div>
            <div id="lh-initial"></div>
            <div id="lh-inherit"></div>
            <div id="reset-all"></div>
            <div id="ls-inherit" class="override-ls inherit-ls"></div>
            <div id="ls-unset"></div>
        </div>
    )";
    const std::string css = R"(
        #parent {
            line-height: 2;
            list-style-type: square;
            list-style-position: inside;
            border-collapse: collapse;
            border-spacing: 8px 12px;
            color-scheme: dark;
        }
        #lh-initial {
            line-height: initial;
        }
        #lh-inherit {
            line-height: 3;
        }
        #parent #lh-inherit {
            line-height: inherit;
        }
        #reset-all {
            list-style-type: initial;
            list-style-position: initial;
            border-collapse: initial;
            border-spacing: initial;
            color-scheme: initial;
        }
        .override-ls {
            list-style-type: disc;
            list-style-position: outside;
        }
        .inherit-ls {
            list-style-type: inherit;
            list-style-position: inherit;
        }
        #ls-unset {
            list-style-type: unset;
            list-style-position: unset;
        }
    )";

    auto doc = buildStyledDoc(html, css);
    auto lh_default = findById(doc.root, "lh-default");
    auto lh_initial = findById(doc.root, "lh-initial");
    auto lh_inherit = findById(doc.root, "lh-inherit");
    auto reset_all = findById(doc.root, "reset-all");
    auto ls_inherit = findById(doc.root, "ls-inherit");
    auto ls_unset = findById(doc.root, "ls-unset");
    CHECK(lh_default && lh_initial && lh_inherit && reset_all && ls_inherit && ls_unset);

    // Default child inherits parent's line-height: 2
    CHECK_MSG(approxEq(lh_default->getComputedStyle().line_height, 2.0f),
              "lh_default=" + std::to_string(lh_default->getComputedStyle().line_height));

    // line-height: initial must NOT be undone by parent inheritance
    CHECK(!lh_initial->getComputedStyle().has_line_height);
    CHECK_MSG(approxEq(lh_initial->getComputedStyle().line_height, -1.0f),
              "lh_initial=" + std::to_string(lh_initial->getComputedStyle().line_height));

    // line-height: inherit explicitly copies parent's 2.0 over earlier 3.0
    CHECK(lh_inherit->getComputedStyle().has_line_height);
    CHECK_MSG(approxEq(lh_inherit->getComputedStyle().line_height, 2.0f),
              "lh_inherit=" + std::to_string(lh_inherit->getComputedStyle().line_height));

    // initial resets list-style-type, list-style-position, border-collapse, border-spacing, color-scheme
    const auto& rs = reset_all->getComputedStyle();
    CHECK(rs.list_style_type == CSSListStyleType::None);
    CHECK(rs.list_style_position == CSSListStylePosition::Outside);
    CHECK(rs.border_collapse == CSSBorderCollapse::Separate);
    CHECK(approxEq(rs.border_spacing_x, 2.0f) && approxEq(rs.border_spacing_y, 2.0f));
    CHECK(rs.color_scheme == CSSColorScheme::Normal);

    // list-style-type / list-style-position: inherit & unset copy parent values
    CHECK(ls_inherit->getComputedStyle().list_style_type == CSSListStyleType::Square);
    CHECK(ls_inherit->getComputedStyle().list_style_position == CSSListStylePosition::Inside);
    CHECK(ls_unset->getComputedStyle().list_style_type == CSSListStyleType::Square);
    CHECK(ls_unset->getComputedStyle().list_style_position == CSSListStylePosition::Inside);

    return true;
}

// ============================================================================
// 10. Shorthand !important Flag Expansion & background Gradient Override
// ============================================================================
bool testShorthandFlagsAndGradientOverride() {
    static const char* kTestName = "ShorthandFlagsAndGradientOverride";

    const std::string html = R"(
        <div id="flags-css" class="shorthands"></div>
        <div id="grad-override" class="grad-base"></div>
        <div id="grad-inline" class="grad-base" style="background: linear-gradient(45deg, #111111, #eeeeee);"></div>
        <div id="grad-over-img" class="img-base" style="background: linear-gradient(60deg, #222222, #dddddd);"></div>
    )";
    const std::string css = R"(
        .shorthands {
            border-width: 4px !important;
            border-style: dashed !important;
            border-color: #112233 !important;
            background: #445566 !important;
            margin-inline: 10px !important;
            margin-block: 12px !important;
            padding-inline: 6px !important;
            padding-block: 8px !important;
            inset-inline: 4px !important;
            inset-block: 5px !important;
            border-inline: 2px solid #abcdef !important;
            border-block: 3px dotted #fedcba !important;
            flex-flow: column wrap !important;
            place-items: center start !important;
            place-content: space-between center !important;
            place-self: end stretch !important;
        }
        .grad-base {
            background: linear-gradient(90deg, #ff0000, #00ff00);
        }
        #grad-override {
            background: linear-gradient(180deg, #0000ff, #ffff00);
        }
        .img-base {
            background-image: url(bg.png);
        }
    )";

    auto doc = buildStyledDoc(html, css);
    auto flags_css = findById(doc.root, "flags-css");
    auto grad_override = findById(doc.root, "grad-override");
    auto grad_inline = findById(doc.root, "grad-inline");
    auto grad_over_img = findById(doc.root, "grad-over-img");
    CHECK(flags_css && grad_override && grad_inline && grad_over_img);

    auto verifyShorthandFlags = [&](const ComputedStyle& s) -> bool {
        const CSSPropertyId expected_longhands[] = {
            CSSPropertyId::BorderTopWidth, CSSPropertyId::BorderRightWidth,
            CSSPropertyId::BorderBottomWidth, CSSPropertyId::BorderLeftWidth,
            CSSPropertyId::BorderTopStyle, CSSPropertyId::BorderRightStyle,
            CSSPropertyId::BorderBottomStyle, CSSPropertyId::BorderLeftStyle,
            CSSPropertyId::BorderTopColor, CSSPropertyId::BorderRightColor,
            CSSPropertyId::BorderBottomColor, CSSPropertyId::BorderLeftColor,
            CSSPropertyId::BackgroundColor, CSSPropertyId::BackgroundImage,
            CSSPropertyId::BackgroundSize, CSSPropertyId::BackgroundRepeat,
            CSSPropertyId::BackgroundPosition, CSSPropertyId::BackgroundAttachment,
            CSSPropertyId::BackgroundClip, CSSPropertyId::BackgroundOrigin,
            CSSPropertyId::MarginInlineStart, CSSPropertyId::MarginInlineEnd,
            CSSPropertyId::MarginBlockStart, CSSPropertyId::MarginBlockEnd,
            CSSPropertyId::PaddingInlineStart, CSSPropertyId::PaddingInlineEnd,
            CSSPropertyId::PaddingBlockStart, CSSPropertyId::PaddingBlockEnd,
            CSSPropertyId::Left, CSSPropertyId::Right, CSSPropertyId::Top, CSSPropertyId::Bottom,
            CSSPropertyId::BorderInlineStartWidth, CSSPropertyId::BorderInlineEndColor,
            CSSPropertyId::BorderBlockStartStyle, CSSPropertyId::BorderBlockEndWidth,
            CSSPropertyId::FlexDirection, CSSPropertyId::FlexWrap,
            CSSPropertyId::AlignItems, CSSPropertyId::JustifyItems,
            CSSPropertyId::AlignContent, CSSPropertyId::JustifyContent,
            CSSPropertyId::AlignSelf, CSSPropertyId::JustifySelf,
        };
        for (CSSPropertyId pid : expected_longhands) {
            CHECK_MSG(s.isExplicitlySet(pid), "missing explicitly_set for " + std::string(cssPropertyNameFromId(pid)));
            CHECK_MSG(s.isImportant(pid), "missing important for " + std::string(cssPropertyNameFromId(pid)));
        }
        return true;
    };

    // Stylesheet cascade expansion
    CHECK(verifyShorthandFlags(flags_css->getComputedStyle()));

    // CSSParser::parseInlineStyle must ALSO expand shorthand flags
    ComputedStyle inline_style;
    CSSParser::parseInlineStyle(
        "border-width: 4px !important; border-style: solid !important; border-color: #112233 !important; "
        "background: #445566 !important; margin-inline: 10px !important; margin-block: 12px !important; "
        "padding-inline: 6px !important; padding-block: 8px !important; inset-inline: 4px !important; "
        "inset-block: 5px !important; border-inline: 2px solid #abcdef !important; "
        "border-block: 3px dotted #fedcba !important; flex-flow: column wrap !important; "
        "place-items: center !important; place-content: center !important; place-self: center !important;",
        inline_style);
    CHECK(verifyShorthandFlags(inline_style));

    // Higher-specificity gradient replaces earlier gradient (no stacking!)
    CHECK(grad_override->getComputedStyle().hasRare());
    const auto& go_grads = grad_override->getComputedStyle().rare().background_gradients;
    CHECK_MSG(go_grads.size() == 1, "expected 1 gradient, got " + std::to_string(go_grads.size()));
    CHECK_MSG(approxEq(go_grads[0].angle, 180.0f, 0.5f), "angle=" + std::to_string(go_grads[0].angle));

    // Inline gradient replaces stylesheet gradient (no stacking!)
    CHECK(grad_inline->getComputedStyle().hasRare());
    const auto& gi_grads = grad_inline->getComputedStyle().rare().background_gradients;
    CHECK_MSG(gi_grads.size() == 1, "expected 1 inline gradient, got " + std::to_string(gi_grads.size()));
    CHECK_MSG(approxEq(gi_grads[0].angle, 45.0f, 0.5f), "angle=" + std::to_string(gi_grads[0].angle));

    // Gradient shorthand clears earlier background-image
    CHECK(grad_over_img->getComputedStyle().hasRare());
    CHECK(grad_over_img->getComputedStyle().rare().background_image.empty());
    CHECK(grad_over_img->getComputedStyle().rare().background_gradients.size() == 1);

    return true;
}

// ============================================================================
// 11. AnimationController & EventSystem Fixes:
//     - EventType::ANIMATION_*/TRANSITION_END/CONTEXT_MENU & bubbling
//     - transition: none / property removal / revert-to-old_val cancellation
//     - Restarted transition isolation across multiple nodes
//     - Concurrent @keyframes override preservation & DomEventCallback delivery
//     - Re-entrant callback vector reallocation safety
// ============================================================================
bool testAnimationAndTransitionFixes() {
    static const char* kTestName = "AnimationAndTransitionFixes";

    // 11a. EventSystem types, round-trip strings, and bubbling
    {
        const std::pair<EventType, const char*> kEvents[] = {
            {EventType::ANIMATION_START, "animationstart"},
            {EventType::ANIMATION_END, "animationend"},
            {EventType::ANIMATION_ITERATION, "animationiteration"},
            {EventType::TRANSITION_END, "transitionend"},
            {EventType::CONTEXT_MENU, "contextmenu"},
        };
        for (const auto& [et, name] : kEvents) {
            CHECK(std::string(EventDispatcher::eventTypeToString(et)) == name);
            CHECK(EventDispatcher::stringToEventType(name) == et);
            CHECK(EventDispatcher::eventTypeBubbles(et));
        }

        auto parent = std::make_shared<DOMNode>(DOMNode::NodeType::ELEMENT, "div");
        auto child = std::make_shared<DOMNode>(DOMNode::NodeType::ELEMENT, "div");
        parent->appendChild(child);

        EventDispatcher dispatcher;
        int bubbled_count = 0;
        dispatcher.addEventListener(parent, "transitionend", [&](Event& ev) {
            if (ev.target == child && ev.type == EventType::TRANSITION_END && ev.type_name == "transitionend") {
                ++bubbled_count;
            }
        });
        Event ev = dispatcher.createEvent(EventType::TRANSITION_END);
        ev.target = child;
        CHECK(ev.bubbles);
        dispatcher.dispatch(ev);
        CHECK(bubbled_count == 1);
    }

    // 11b. transition: none, property removal from transition-property, and revert-to-*old_val cancellation
    {
        const std::string html = R"(<div id="tbox" class="t-op"></div>)";
        const std::string css = R"(
            .t-op { opacity: 1; transition: opacity 1s linear; }
            .t-op.dim { opacity: 0.2; }
            .t-none { opacity: 0.9; transition: none; }
            .t-width-only { opacity: 0.1; transition: width 1s linear; }
        )";
        auto doc = buildStyledDoc(html, css);
        auto tbox = findById(doc.root, "tbox");
        CHECK(tbox != nullptr);

        AnimationController ctrl;
        double clock_sec = 0.0;
        doc.engine.setRestyleObserver([&](const DOMNodePtr& node,
                                          const ComputedStyle& prev_s,
                                          const ComputedStyle& new_s,
                                          bool had_prior) {
            ctrl.syncNodeAnimations(node, &doc.engine, prev_s, new_s, clock_sec, had_prior);
        });

        // Start opacity transition 1.0 -> 0.2
        tbox->setAttribute("class", "t-op dim");
        doc.engine.recomputeNodeStyleFull(tbox);
        CHECK(ctrl.getTransitionCount() == 1);

        clock_sec = 0.5;
        ctrl.update(clock_sec);
        CHECK(approxEq(tbox->getComputedStyle().opacity, 0.6f, 0.05f));

        // Applying transition: none cancels in-flight transition & releases override immediately
        tbox->setAttribute("class", "t-none");
        doc.engine.recomputeNodeStyleFull(tbox);
        CHECK(ctrl.getTransitionCount() == 0);
        CHECK(!tbox->hasAnimatedStyleOverrides());
        CHECK_MSG(approxEq(tbox->getComputedStyle().opacity, 0.9f, 0.05f),
                  "after transition:none opacity=" + std::to_string(tbox->getComputedStyle().opacity));

        // Start a fresh opacity transition, then remove opacity from transition-property
        tbox->setAttribute("class", "t-op");
        doc.engine.recomputeNodeStyleFull(tbox); // 0.9 -> 1.0
        CHECK(ctrl.getTransitionCount() == 1);
        tbox->setAttribute("class", "t-width-only");
        doc.engine.recomputeNodeStyleFull(tbox);
        CHECK(ctrl.getTransitionCount() == 0);
        CHECK_MSG(approxEq(tbox->getComputedStyle().opacity, 0.1f, 0.05f),
                  "after transition-property removal opacity=" + std::to_string(tbox->getComputedStyle().opacity));

        // Revert to *old_val before transition advances -> cancels in-flight transition
        clock_sec = 1.0;
        tbox->setAttribute("class", "t-op");
        doc.engine.recomputeNodeStyleFull(tbox);
        ctrl.update(2.5); // finish transition to 1.0
        CHECK(ctrl.getTransitionCount() == 0);

        clock_sec = 3.0;
        tbox->setAttribute("class", "t-op dim"); // starts 1.0 -> 0.2; rendered value is still 1.0
        doc.engine.recomputeNodeStyleFull(tbox);
        CHECK(ctrl.getTransitionCount() == 1);
        // Immediately revert back to 1.0 while rendered value is still 1.0 (*old_val == *new_val)
        tbox->setAttribute("class", "t-op");
        doc.engine.recomputeNodeStyleFull(tbox);
        CHECK(ctrl.getTransitionCount() == 0);
        ctrl.update(3.5);
        CHECK_MSG(approxEq(tbox->getComputedStyle().opacity, 1.0f, 0.05f),
                  "reverted transition kept running, opacity=" + std::to_string(tbox->getComputedStyle().opacity));

        // setInlineStyleProperty on an already-styled node must preserve prev_style so transitions fire
        int inline_trans_end = 0;
        ctrl.setDomEventCallback([&](const DOMNodePtr& n, const std::string& ev) {
            if (n == tbox && ev == "transitionend") ++inline_trans_end;
        });
        clock_sec = 4.0;
        tbox->setInlineStyleProperty("opacity", "0.2");
        doc.engine.computeStylesIncremental(doc.root);
        doc.root->clearStyleDirtyRecursive();
        CHECK_MSG(ctrl.getTransitionCount() == 1, "setInlineStyleProperty failed to trigger CSS transition");
        ctrl.update(4.5);
        CHECK_MSG(approxEq(tbox->getComputedStyle().opacity, 0.6f, 0.05f),
                  "inline transition midpoint opacity=" + std::to_string(tbox->getComputedStyle().opacity));
        ctrl.update(5.1);
        CHECK(inline_trans_end == 1);
        CHECK_MSG(approxEq(tbox->getComputedStyle().opacity, 0.2f, 0.05f),
                  "inline transition end opacity=" + std::to_string(tbox->getComputedStyle().opacity));

        doc.engine.setRestyleObserver(nullptr);
    }

    // 11c. Restarted transition isolation across multiple nodes (no active_transitions_.back() corruption)
    {
        const std::string html = R"(
            <div id="node-a" class="box"></div>
            <div id="node-b" class="box"></div>
        )";
        const std::string css = R"(
            .box { opacity: 1; transition: opacity 1s linear; }
            .box.dim { opacity: 0.2; }
            .box.gone { opacity: 0; }
        )";
        auto doc = buildStyledDoc(html, css);
        auto node_a = findById(doc.root, "node-a");
        auto node_b = findById(doc.root, "node-b");
        CHECK(node_a && node_b);

        AnimationController ctrl;
        double clock_sec = 0.0;
        doc.engine.setRestyleObserver([&](const DOMNodePtr& node,
                                          const ComputedStyle& prev_s,
                                          const ComputedStyle& new_s,
                                          bool had_prior) {
            ctrl.syncNodeAnimations(node, &doc.engine, prev_s, new_s, clock_sec, had_prior);
        });

        // Node A at index 0, Node B at index 1 (.back())
        node_a->setAttribute("class", "box dim");
        doc.engine.recomputeNodeStyleFull(node_a);
        node_b->setAttribute("class", "box gone");
        doc.engine.recomputeNodeStyleFull(node_b);
        CHECK(ctrl.getTransitionCount() == 2);

        clock_sec = 0.5;
        ctrl.update(clock_sec);
        CHECK(approxEq(node_a->getComputedStyle().opacity, 0.6f, 0.05f));
        CHECK(approxEq(node_b->getComputedStyle().opacity, 0.5f, 0.05f));

        // Mark Node A's slot finished without pruning yet, then restart Node A's transition (reuses slot 0, NOT .back()!)
        ctrl.stopAllTransitions(node_a);
        node_a->setAttribute("class", "box gone");
        doc.engine.recomputeNodeStyleFull(node_a);

        // Node B MUST remain undisturbed at midpoint 0.5 (NOT reset to start_time=0.5 / opacity=1.0!)
        CHECK_MSG(approxEq(node_b->getComputedStyle().opacity, 0.5f, 0.05f),
                  "node_b corrupted right after node_a restart: " + std::to_string(node_b->getComputedStyle().opacity));

        // At t=1.0, Node B completes at 0.0 while Node A is at midpoint (0.6 -> 0.0 => 0.3)
        clock_sec = 1.0;
        ctrl.update(clock_sec);
        CHECK_MSG(approxEq(node_b->getComputedStyle().opacity, 0.0f, 0.05f),
                  "node_b at t=1.0: " + std::to_string(node_b->getComputedStyle().opacity));
        CHECK_MSG(approxEq(node_a->getComputedStyle().opacity, 0.3f, 0.05f),
                  "node_a at t=1.0: " + std::to_string(node_a->getComputedStyle().opacity));

        doc.engine.setRestyleObserver(nullptr);
    }

    // 11d. Concurrent @keyframes override preservation & DomEventCallback delivery
    {
        const std::string html = R"(<div id="combo" class="anim-box"></div>)";
        const std::string css = R"(
            @keyframes pulseOp {
                0% { opacity: 0.2; }
                100% { opacity: 0.8; }
            }
            .anim-box {
                opacity: 1;
                animation: pulseOp 1s linear 2;
            }
        )";
        auto doc = buildStyledDoc(html, css);
        auto combo = findById(doc.root, "combo");
        CHECK(combo != nullptr);

        AnimationController ctrl;
        std::vector<std::string> legacy_events;
        std::vector<std::pair<DOMNodePtr, std::string>> dom_events;
        ctrl.setAnimationCallback([&](uint64_t, const std::string& ev) {
            legacy_events.push_back(ev);
        });
        ctrl.setDomEventCallback([&](const DOMNodePtr& node, const std::string& ev) {
            dom_events.emplace_back(node, ev);
        });

        ctrl.syncNodeAnimations(combo, &doc.engine,
                                combo->getComputedStyle(), combo->getComputedStyle(),
                                /*now_sec=*/0.0, /*allow_transitions=*/false);

        // Start a shorter concurrent 0.4s transition on the same property ("opacity")
        CSSTransition short_trans;
        short_trans.property = "opacity";
        short_trans.duration = 0.4f;
        short_trans.timing_function = "linear";
        ctrl.startTransition(combo, "opacity", "1", "0.1", short_trans);

        ctrl.update(0.0);
        // At t=0.5, transition ends while @keyframes is still mid-flight at opacity=0.5
        ctrl.update(0.5);
        CHECK_MSG(combo->hasAnimatedStyleOverrides(),
                  "finishing transition wiped concurrent @keyframes override!");
        CHECK_MSG(approxEq(combo->getComputedStyle().opacity, 0.5f, 0.05f),
                  "concurrent @keyframes opacity clobbered: " + std::to_string(combo->getComputedStyle().opacity));

        // Advance into second iteration (animationiteration) and then completion (animationend)
        ctrl.update(1.2);
        ctrl.update(2.1);

        auto hasDomEvent = [&](const std::string& name) {
            for (const auto& [n, ev] : dom_events) {
                if (n == combo && ev == name) return true;
            }
            return false;
        };
        CHECK(hasDomEvent("animationstart"));
        CHECK(hasDomEvent("transitionend"));
        CHECK(hasDomEvent("animationiteration"));
        CHECK(hasDomEvent("animationend"));
        CHECK(legacy_events.size() == dom_events.size());
    }

    // 11e. Re-entrant callback safety (spawning many animations/transitions during completion callbacks)
    {
        auto n1 = std::make_shared<DOMNode>(DOMNode::NodeType::ELEMENT, "div");
        auto n2 = std::make_shared<DOMNode>(DOMNode::NodeType::ELEMENT, "div");
        AnimationController ctrl;

        CSSAnimation anim_def;
        anim_def.name = "reentrantAnim";
        anim_def.duration = 0.5f;
        anim_def.timing_function = "linear";
        anim_def.iteration_count = 1;
        CSSKeyframe kf0; kf0.offset = 0.0f; kf0.properties["opacity"] = "0.2";
        CSSKeyframe kf1; kf1.offset = 1.0f; kf1.properties["opacity"] = "1.0";
        anim_def.keyframes = {kf0, kf1};

        CSSTransition trans_def;
        trans_def.property = "opacity";
        trans_def.duration = 0.5f;
        trans_def.timing_function = "linear";

        int end_events = 0;
        bool spawned = false;
        ctrl.setDomEventCallback([&](const DOMNodePtr&, const std::string& ev) {
            if (ev == "animationend" || ev == "transitionend") {
                ++end_events;
                if (!spawned) {
                    spawned = true;
                    // Force vector reallocations in both active_animations_ and active_transitions_
                    for (int i = 0; i < 32; ++i) {
                        auto tmp = std::make_shared<DOMNode>(DOMNode::NodeType::ELEMENT, "div");
                        ctrl.startAnimation(tmp, anim_def);
                        ctrl.startTransition(tmp, "opacity", "0", "1", trans_def);
                    }
                }
            }
        });

        ctrl.startAnimation(n1, anim_def);
        ctrl.startAnimation(n2, anim_def);
        ctrl.startTransition(n1, "opacity", "0", "1", trans_def);
        ctrl.startTransition(n2, "opacity", "0", "1", trans_def);

        ctrl.update(0.0);
        ctrl.update(1.0); // All 4 finish in one update; first callback forces reallocations
        CHECK_MSG(end_events == 4, "expected 4 end events, got " + std::to_string(end_events));
        CHECK(ctrl.getAnimationCount() == 32);
        CHECK(ctrl.getTransitionCount() == 32);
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
        {"InheritanceAndGlobalKeywords", testInheritanceAndGlobalKeywords},
        {"ShorthandFlagsAndGradientOverride", testShorthandFlagsAndGradientOverride},
        {"AnimationAndTransitionFixes", testAnimationAndTransitionFixes},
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
