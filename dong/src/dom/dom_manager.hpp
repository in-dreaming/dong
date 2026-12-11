#pragma once

#include "dom/dom_node.hpp"
#include "parser.hpp"
#include "css/style_engine.hpp"
#include <memory>

namespace dong::dom {

// Manages DOM tree and provides query/modification APIs
class Manager {
public:
    Manager();
    ~Manager();

    // Load and parse HTML
    bool loadHTML(const std::string& html);
    bool loadHTMLWithCSS(const std::string& html, const std::string& css);

    void setResourceRoot(const std::string& root) { resource_root_ = root; }
    const std::string& getResourceRoot() const { return resource_root_; }

    // Per-view DocumentContext (replaces process-wide DOMNode statics)
    DocumentContext* getDocumentContext() const { return document_context_.get(); }
    std::shared_ptr<DocumentContext> getDocumentContextShared() const { return document_context_; }

    // Persistent restyle observer (re-attached automatically across loadHTML reloads)
    void setRestyleObserver(StyleEngine::RestyleObserver observer);

    // DOM queries
    DOMNodePtr getRoot() const { return root; }
    DOMNodePtr getElementById(const std::string& id);
    std::vector<DOMNodePtr> getElementsByTagName(const std::string& tag);
    std::vector<DOMNodePtr> getElementsByClassName(const std::string& cls);

    // DOM manipulation
    void appendChild(DOMNodePtr parent, DOMNodePtr child);
    void removeChild(DOMNodePtr parent, DOMNodePtr child);

    // Style queries
    const ComputedStyle& getComputedStyle(DOMNodePtr node);

    // Runtime style recomputation (for class changes)
    void recomputeNodeStyle(DOMNodePtr node);
    StyleEngine* getStyleEngine() const { return style_engine.get(); }

    // Debug
    void printTree();

private:
    DOMNodePtr root;
    std::shared_ptr<DocumentContext> document_context_;
    std::unique_ptr<Parser> parser;
    std::unique_ptr<StyleEngine> style_engine;
    StyleEngine::RestyleObserver restyle_observer_;
    std::string resource_root_;

    // Helper function to handle autofocus attribute after HTML loading
    void handleAutofocus(DOMNodePtr root_node);
};

} // namespace dong::dom
