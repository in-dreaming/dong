#include "select_element.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <unordered_map>

namespace dong::dom {

namespace {

bool pointInRect(float px, float py, const Rect& r) {
    return px >= r.x && px <= r.x + r.width && py >= r.y && py <= r.y + r.height;
}

std::optional<size_t> findOptionIndexByValue(const std::vector<OptionData>& options, const std::string& value) {
    if (value.empty()) return std::nullopt;
    for (size_t i = 0; i < options.size(); ++i) {
        if (options[i].value == value) return i;
    }
    return std::nullopt;
}

size_t clampIndex(size_t i, size_t n) {
    if (n == 0) return 0;
    return std::min(i, n - 1);
}

std::optional<size_t> findFirstEnabled(const std::vector<OptionData>& options) {
    for (size_t i = 0; i < options.size(); ++i) {
        // 跳过 optgroup 标题和 disabled 的 option
        if (options[i].type == SelectItemType::Option && !options[i].disabled) return i;
    }
    return std::nullopt;
}

} // namespace

SelectElementState::SelectElementState() = default;

std::string SelectElementState::getSelectedValue() const {
    if (selected_index_ < options_.size()) {
        return options_[selected_index_].value;
    }
    return "";
}

void SelectElementState::toggle() {
    if (is_open_) {
        close();
    } else {
        open();
    }
}

void SelectElementState::open() {
    is_open_ = true;
    if (options_.empty()) {
        hover_index_ = -1;
        scroll_offset_ = 0.0f;
        return;
    }

    const size_t sel = clampIndex(selected_index_, options_.size());
    hover_index_ = static_cast<int>(sel);

    // 计算选中选项的 Y 位置（考虑不同项目类型的高度）
    float selected_y = 0.0f;
    float content_h = 0.0f;
    for (size_t i = 0; i < options_.size(); ++i) {
        const float item_h = (options_[i].type == SelectItemType::Optgroup) ? kSelectOptgroupHeight : kSelectOptionHeight;
        content_h += item_h;
        if (i < sel) {
            selected_y += item_h;
        }
    }

    const float(selected_h) = (options_[sel].type == SelectItemType::Optgroup) ? kSelectOptgroupHeight : kSelectOptionHeight;
    const float top = selected_y;
    const float bottom = selected_y + selected_h;

    const float viewport_h = std::min(content_h, kSelectDropdownMaxHeight);

    if (top < scroll_offset_) {
        scroll_offset_ = top;
    } else if (bottom > scroll_offset_ + viewport_h) {
        scroll_offset_ = std::max(0.0f, bottom - viewport_h);
    }

    scrollBy(0.0f, viewport_h);
}


void SelectElementState::close() {
    is_open_ = false;
    hover_index_ = -1;
}

void SelectElementState::selectOption(size_t index) {
    if (!isOptionSelectable(index)) return;
    selected_index_ = index;
    if (!is_open_) {
        hover_index_ = -1;
    }
}

void SelectElementState::selectByValue(const std::string& value) {
    auto idx = findOptionIndexByValue(options_, value);
    if (!idx) return;
    selectOption(*idx);
}

bool SelectElementState::isOptionDisabled(size_t index) const {
    if (index >= options_.size()) return true;
    return options_[index].disabled || options_[index].type != SelectItemType::Option;
}

bool SelectElementState::isOptionSelectable(size_t index) const {
    return index < options_.size() &&
           options_[index].type == SelectItemType::Option &&
           !options_[index].disabled;
}

float SelectElementState::computeContentHeight() const {
    float content_h = 0.0f;
    for (const auto& opt : options_) {
        content_h += getItemHeight(opt.type);
    }
    return content_h;
}

float SelectElementState::computeDropdownHeight() const {
    return std::min(computeContentHeight(), kSelectDropdownMaxHeight);
}

std::optional<size_t> SelectElementState::hitTestContentY(float y_in_content) const {
    if (y_in_content < 0.0f || options_.empty()) return std::nullopt;

    float acc_y = 0.0f;
    for (size_t i = 0; i < options_.size(); ++i) {
        const float item_h = getItemHeight(options_[i].type);
        if (y_in_content < acc_y + item_h) {
            return i;
        }
        acc_y += item_h;
    }
    return std::nullopt;
}

void SelectElementState::scrollBy(float dy_px, float viewport_height_px) {
    if (options_.empty()) {
        scroll_offset_ = 0.0f;
        return;
    }

    const float content_h = computeContentHeight();
    const float max_scroll = std::max(0.0f, content_h - std::max(0.0f, viewport_height_px));

    const float new_offset = scroll_offset_ + dy_px;
    scroll_offset_ = std::clamp(new_offset, 0.0f, max_scroll);
}

void SelectElementState::syncFromDOM(const DOMNodePtr& node) {
    if (!node) return;

    // 清空现有选项
    options_.clear();

    const std::string value_attr = node->getAttribute("value");
    std::optional<size_t> selected_by_value;
    std::optional<size_t> selected_by_attr;

    // 递归遍历子节点，提取 <option> 和 <optgroup> 元素
    // 使用 std::function 避免直接 lambda 递归导致的编译器问题（C++11 兼容性）
    std::function<void(const std::vector<DOMNodePtr>&, const std::string&)> traverseChildren =
        [&](const std::vector<DOMNodePtr>& children, const std::string& current_optgroup_label) {
            for (const auto& child : children) {
                if (!child) continue;
                if (child->getType() != DOMNode::NodeType::ELEMENT) continue;
                const std::string& tag_name = child->getTagName();

                if (tag_name == "optgroup") {
                    // 处理 optgroup - 先添加分组标题
                    const std::string optgroup_label = child->hasAttribute("label") ?
                        child->getAttribute("label") : "";
                    if (!optgroup_label.empty()) {
                        OptionData header;
                        header.type = SelectItemType::Optgroup;
                        header.display_text = optgroup_label;
                        header.disabled = child->hasAttribute("disabled");
                        header.optgroup_label = optgroup_label;
                        options_.push_back(std::move(header));
                    }
                    // 递归处理 optgroup 的子元素
                    traverseChildren(child->getChildren(), optgroup_label);
                } else if (tag_name == "option") {
                    // 处理 option
                    OptionData opt;
                    opt.type = SelectItemType::Option;
                    opt.optgroup_label = current_optgroup_label;

                    // 提取 value 属性，如果没有则使用显示文本
                    if (child->hasAttribute("value")) {
                        opt.value = child->getAttribute("value");
                    } else {
                        opt.value = child->getTextContent();
                    }

                    // 提取显示文本
                    opt.display_text = child->getTextContent();

                    // 提取 disabled 属性
                    opt.disabled = child->hasAttribute("disabled");

                    const size_t idx = options_.size();
                    if (!selected_by_attr && child->hasAttribute("selected")) {
                        selected_by_attr = idx;
                    }
                    if (!selected_by_value && !value_attr.empty() && opt.value == value_attr) {
                        selected_by_value = idx;
                    }

                    options_.push_back(std::move(opt));
                }
            }
        };

    traverseChildren(node->getChildren(), "");

    if (options_.empty()) {
        selected_index_ = 0;
        hover_index_ = -1;
        scroll_offset_ = 0.0f;
        return;
    }

    // 优先级：value 属性 -> option[selected] -> 维持旧 selected_index_ -> 默认 0
    size_t resolved = selected_index_;
    if (selected_by_value) {
        resolved = *selected_by_value;
    } else if (selected_by_attr) {
        resolved = *selected_by_attr;
    }
    resolved = clampIndex(resolved, options_.size());

    // 如果选中的 option 是 disabled 或是 optgroup 标题，回退到第一个可用项
    if (options_[resolved].disabled || options_[resolved].type != SelectItemType::Option) {
        if (auto first = findFirstEnabled(options_)) {
            resolved = *first;
        }
    }

    selected_index_ = resolved;

    // 保持滚动范围合法
    scrollBy(0.0f, kSelectDropdownMaxHeight);
}

void SelectElementState::applySelectionToDOM(const DOMNodePtr& select_node) const {
    if (!select_node) return;

    // 同步 select.value
    if (selected_index_ < options_.size() && options_[selected_index_].type == SelectItemType::Option) {
        select_node->setAttribute("value", options_[selected_index_].value);
    } else {
        select_node->removeAttribute("value");
    }

    // 同步 option[selected]（递归遍历 <optgroup> 子节点，与 syncFromDOM 索引严格对齐）
    size_t item_index = 0;
    std::function<void(const std::vector<DOMNodePtr>&)> syncChildren =
        [&](const std::vector<DOMNodePtr>& children) {
            for (const auto& child : children) {
                if (!child) continue;
                if (child->getType() != DOMNode::NodeType::ELEMENT) continue;
                const std::string& tag = child->getTagName();

                if (tag == "optgroup") {
                    const std::string optgroup_label = child->hasAttribute("label")
                        ? child->getAttribute("label") : "";
                    if (!optgroup_label.empty()) {
                        ++item_index; // matches Optgroup header entry inserted in syncFromDOM
                    }
                    syncChildren(child->getChildren());
                } else if (tag == "option") {
                    if (item_index == selected_index_) {
                        child->setAttribute("selected", "");
                    } else {
                        child->removeAttribute("selected");
                    }
                    ++item_index;
                }
            }
        };

    syncChildren(select_node->getChildren());
}

bool SelectElementState::handleClick(const Point& pos, const Rect& dropdown_bounds) {
    if (!is_open_) return false;

    const float px = static_cast<float>(pos.x);
    const float py = static_cast<float>(pos.y);

    if (!pointInRect(px, py, dropdown_bounds)) {
        close();
        return false;
    }

    const float local_y = py - dropdown_bounds.y;
    const float y_in_content = local_y + scroll_offset_;
    auto hit = hitTestContentY(y_in_content);
    if (!hit) return true;

    const size_t idx = *hit;
    // optgroup 标题不可选中，disabled 的 option 也不可选中
    if (isOptionSelectable(idx)) {
        selectOption(idx);
        close();
        return true;
    }

    return true;
}

bool SelectElementState::handleKeyDown(uint32_t key_code) {
    // Platform-neutral dong_key_code_t values (from dong.h) + legacy fallback
    constexpr uint32_t kKeyReturn = 13;
    constexpr uint32_t kKeyKpEnter = 0x109;
    constexpr uint32_t kKeyEscape = 27;
    constexpr uint32_t kKeyUp = 0x107;
    constexpr uint32_t kKeyDown = 0x108;
    constexpr uint32_t kLegacyUp = 0x40000052;
    constexpr uint32_t kLegacyDown = 0x40000051;

    if (options_.empty()) return false;

    if (key_code == kKeyEscape) {
        if (is_open_) {
            close();
            return true;
        }
        return false;
    }

    if (key_code == kKeyReturn || key_code == kKeyKpEnter) {
        toggle();
        return true;
    }

    const bool is_up = (key_code == kKeyUp || key_code == kLegacyUp);
    const bool is_down = (key_code == kKeyDown || key_code == kLegacyDown);
    if (!is_up && !is_down) return false;

    // closed: move selection; open: move hover
    const bool move_hover = is_open_;

    size_t idx = move_hover && hover_index_ >= 0 ? static_cast<size_t>(hover_index_) : selected_index_;
    const int dir = is_down ? 1 : -1;

    for (size_t step = 0; step < options_.size(); ++step) {
        const int next_i = static_cast<int>(idx) + dir;
        if (next_i < 0 || next_i >= static_cast<int>(options_.size())) break;
        idx = static_cast<size_t>(next_i);
        // 跳过 optgroup 标题和 disabled 的 option
        if (isOptionSelectable(idx)) {
            if (move_hover) {
                hover_index_ = static_cast<int>(idx);
            } else {
                selected_index_ = idx;
            }
            return true;
        }
    }

    return true;
}

// 辅助函数实现（状态存储在 DOMNode 稀有数据中，多视图完全隔离，节点销毁自动释放）

SelectElementState* getSelectState(DOMNodePtr node) {
    if (!node || !isSelectElement(node)) return nullptr;

    if (auto* existing = node->getSelectStatePtr()) {
        return existing;
    }

    auto state = std::make_unique<SelectElementState>();
    state->syncFromDOM(node);
    auto* ptr = state.get();
    node->setSelectStatePtr(std::move(state));
    return ptr;
}

bool isSelectElement(const DOMNodePtr& node) {
    if (!node) return false;
    if (node->getType() != DOMNode::NodeType::ELEMENT) return false;
    return node->getTagName() == "select";
}

void removeSelectState(DOMNodePtr node) {
    if (!node) return;
    node->setSelectStatePtr(nullptr);
}

void clearAllSelectStates() {
    // No-op: SelectElementState is owned per-DOMNode and freed automatically in ~DOMNode(),
    // so reloading one view never wipes sibling views.
}

} // namespace dong::dom

