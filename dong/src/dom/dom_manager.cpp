#include "dom_manager.hpp"
#include "style_engine.hpp"

namespace dong::dom {

Manager::Manager()
    : document_context_(std::make_shared<DocumentContext>()),
      parser(std::make_unique<Parser>()),
      style_engine(std::make_unique<StyleEngine>()) {}

Manager::~Manager() = default;

void Manager::setRestyleObserver(StyleEngine::RestyleObserver observer) {
    restyle_observer_ = std::move(observer);
    if (style_engine) {
        style_engine->setRestyleObserver(restyle_observer_);
    }
}

bool Manager::loadHTML(const std::string& html) {
    const float prev_vw = style_engine ? style_engine->getViewportWidth() : 800.0f;
    const float prev_vh = style_engine ? style_engine->getViewportHeight() : 600.0f;

    root = parser->parse(html);
    if (root) {
        root->setDocumentContextRecursive(document_context_);
        style_engine = std::make_unique<StyleEngine>();
        style_engine->setViewportSize(prev_vw, prev_vh);
        if (restyle_observer_) {
            style_engine->setRestyleObserver(restyle_observer_);
        }
        parser->extractAndApplyStyles(root, style_engine.get(), resource_root_);
        style_engine->computeStyles(root);
        handleAutofocus(root);
    }
    return root != nullptr;
}

// Helper function to recursively find the first element with autofocus attribute
static DOMNodePtr findAutofocusElement(DOMNodePtr node) {
    if (!node) return nullptr;

    if (node->hasAttribute("autofocus")) {
        // Check if it's a focusable element (input, textarea, select, button, a with href)
        std::string tag = node->getTagName();
        if (tag == "input" || tag == "textarea" || tag == "select" ||
            tag == "button" || (tag == "a" && node->hasAttribute("href"))) {
            return node;
        }
    }

    // Search children
    for (const auto& child : node->getChildren()) {
        DOMNodePtr found = findAutofocusElement(child);
        if (found) return found;
    }

    return nullptr;
}

void Manager::handleAutofocus(DOMNodePtr root_node) {
    DOMNodePtr autofocus_element = findAutofocusElement(root_node);
    if (autofocus_element) {
        // TODO: Call focus() method on the element
        // For now, just mark it - actual focus implementation depends on the input system
        autofocus_element->setAttribute("__autofocused__", "1");
    }
}

bool Manager::loadHTMLWithCSS(const std::string& html, const std::string& css) {
    const float prev_vw = style_engine ? style_engine->getViewportWidth() : 800.0f;
    const float prev_vh = style_engine ? style_engine->getViewportHeight() : 600.0f;

    root = parser->parseWithCSS(html, css);
    if (root) {
        root->setDocumentContextRecursive(document_context_);
        style_engine = std::make_unique<StyleEngine>();
        style_engine->setViewportSize(prev_vw, prev_vh);
        if (restyle_observer_) {
            style_engine->setRestyleObserver(restyle_observer_);
        }
        parser->extractAndApplyStyles(root, style_engine.get(), resource_root_);
        style_engine->addStylesheet(css);
        style_engine->computeStyles(root);
    }
    return root != nullptr;
}

DOMNodePtr Manager::getElementById(const std::string& id) {
    if (!root) return nullptr;
    return root->getElementById(id);
}

std::vector<DOMNodePtr> Manager::getElementsByTagName(const std::string& tag) {
    if (!root) return {};
    return root->getElementsByTagName(tag);
}

std::vector<DOMNodePtr> Manager::getElementsByClassName(const std::string& cls) {
    if (!root) return {};
    return root->getElementsByClassName(cls);
}

void Manager::appendChild(DOMNodePtr parent, DOMNodePtr child) {
    if (parent && child) {
        parent->appendChild(child);
    }
}

void Manager::removeChild(DOMNodePtr parent, DOMNodePtr child) {
    if (parent && child) {
        parent->removeChild(child);
    }
}

const ComputedStyle& Manager::getComputedStyle(DOMNodePtr node) {
    static ComputedStyle empty;
    if (!node) return empty;
    return node->getComputedStyle();
}

void Manager::recomputeNodeStyle(DOMNodePtr node) {
    if (!node || !style_engine) return;

    // Recompute styles via unified StyleEngine cascade (handles inline styles, !important, vars, etc.)
    style_engine->computeStyles(node);
    node->markLayoutDirty();
}

void Manager::printTree() {
    if (root) {
        root->print();
    }
}

} // namespace dong::dom
