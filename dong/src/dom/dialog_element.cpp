// Dialog element state implementation

#include "dialog_element.hpp"
#include <memory>

namespace dong::dom {

DialogElementState::DialogElementState() = default;

void DialogElementState::show() {
    if (is_open_) return;
    is_open_ = true;
    is_modal_ = false;
}

void DialogElementState::showModal() {
    if (is_open_) return;
    is_open_ = true;
    is_modal_ = true;
}

void DialogElementState::close(const std::string& return_value) {
    if (!is_open_) return;
    is_open_ = false;
    is_modal_ = false;
    return_value_ = return_value;
}

DialogElementState* getDialogState(DOMNodePtr node) {
    if (!node) return nullptr;
    if (auto* existing = node->getDialogStatePtr()) {
        return existing;
    }
    auto state = std::make_unique<DialogElementState>();
    auto* ptr = state.get();
    node->setDialogStatePtr(std::move(state));
    return ptr;
}

void removeDialogState(DOMNodePtr node) {
    if (!node) return;
    node->setDialogStatePtr(nullptr);
}

void clearAllDialogStates() {
    // No-op: DialogElementState is owned per-DOMNode and freed automatically in ~DOMNode().
}

} // namespace dong::dom
