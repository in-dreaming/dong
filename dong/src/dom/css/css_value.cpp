#include "css_value.hpp"
#include <algorithm>
#include <cmath>
#include <sstream>

namespace dong::dom {

float CSSValue::resolvePixels(float parent_size, float root_font_size, 
                               float viewport_width, float viewport_height) const {
    switch (unit) {
        case Unit::PIXEL:
            return value;
        case Unit::PERCENT:
            return value * parent_size / 100.0f;
        case Unit::EM:
            return value * parent_size;  // parent_size is parent font size for em
        case Unit::REM:
            return value * root_font_size;
        case Unit::VW:
            return value * viewport_width / 100.0f;
        case Unit::VH:
            return value * viewport_height / 100.0f;
        case Unit::VMIN:
            return value * std::min(viewport_width, viewport_height) / 100.0f;
        case Unit::VMAX:
            return value * std::max(viewport_width, viewport_height) / 100.0f;
        case Unit::CH:
            return value * root_font_size * 0.5f;  // Approximate ch as 0.5em
        case Unit::CALC:
            if (auto& expr = calcExpr()) {
                return expr->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
            }
            return 0.0f;
        case Unit::ENV:
            // Resolve via fallback (safe-area-inset vars are 0 on desktop when no fallback)
            if (const CSSValue* fb = envFallback()) {
                return fb->resolvePixels(parent_size, root_font_size, viewport_width, viewport_height);
            }
            return 0.0f;
        case Unit::AUTO:
        case Unit::INHERIT:
        case Unit::UNSET:
        default:
            return 0.0f;
    }
}

// CSSCalcExpression implementation
float CSSCalcExpression::evaluate(float parent_size, float root_font_size,
                                   float viewport_width, float viewport_height) const {
    switch (op) {
        case Op::VALUE:
            return value.resolvePixels(parent_size, root_font_size, viewport_width, viewport_height);
            
        case Op::ADD: {
            if (children.size() < 2) return 0.0f;
            float result = children[0]->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
            for (size_t i = 1; i < children.size(); ++i) {
                result += children[i]->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
            }
            return result;
        }
        
        case Op::SUBTRACT: {
            if (children.size() < 2) return 0.0f;
            float result = children[0]->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
            for (size_t i = 1; i < children.size(); ++i) {
                result -= children[i]->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
            }
            return result;
        }
        
        case Op::MULTIPLY: {
            if (children.size() < 2) return 0.0f;
            float result = children[0]->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
            for (size_t i = 1; i < children.size(); ++i) {
                result *= children[i]->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
            }
            return result;
        }
        
        case Op::DIVIDE: {
            if (children.size() < 2) return 0.0f;
            float result = children[0]->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
            for (size_t i = 1; i < children.size(); ++i) {
                float divisor = children[i]->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
                if (std::abs(divisor) > 1e-6f) {
                    result /= divisor;
                }
            }
            return result;
        }
        
        case Op::MIN: {
            if (children.empty()) return 0.0f;
            float result = children[0]->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
            for (size_t i = 1; i < children.size(); ++i) {
                result = std::min(result, children[i]->evaluate(parent_size, root_font_size, viewport_width, viewport_height));
            }
            return result;
        }
        
        case Op::MAX: {
            if (children.empty()) return 0.0f;
            float result = children[0]->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
            for (size_t i = 1; i < children.size(); ++i) {
                result = std::max(result, children[i]->evaluate(parent_size, root_font_size, viewport_width, viewport_height));
            }
            return result;
        }
        
        case Op::CLAMP: {
            if (children.size() < 3) return 0.0f;
            float min_val = children[0]->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
            float val = children[1]->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
            float max_val = children[2]->evaluate(parent_size, root_font_size, viewport_width, viewport_height);
            return std::clamp(val, min_val, max_val);
        }
    }
    return 0.0f;
}

// CSSVariables implementation
void CSSVariables::set(const std::string& name, const std::string& value) {
    variables_[name] = value;
}

std::string CSSVariables::get(const std::string& name, const std::string& fallback) const {
    auto it = variables_.find(name);
    if (it != variables_.end()) {
        return it->second;
    }
    return fallback;
}

bool CSSVariables::has(const std::string& name) const {
    return variables_.find(name) != variables_.end();
}

void CSSVariables::remove(const std::string& name) {
    variables_.erase(name);
}

void CSSVariables::clear() {
    variables_.clear();
}

void CSSVariables::mergeFrom(const CSSVariables& other) {
    for (const auto& [k, v] : other.variables_) {
        variables_[k] = v;
    }
}

std::string CSSVariables::resolveVarReferences(const std::string& value) const {
    return resolveVarReferencesImpl(value, 0);
}

std::string CSSVariables::resolveVarReferencesImpl(const std::string& value, int depth) const {
    constexpr int kMaxVarDepth = 16;
    if (depth >= kMaxVarDepth || value.find("var(") == std::string::npos) {
        return value;
    }

    auto trimSpaces = [](std::string& s) {
        size_t first = s.find_first_not_of(" \t\n\r");
        if (first == std::string::npos) {
            s.clear();
            return;
        }
        size_t last = s.find_last_not_of(" \t\n\r");
        s = s.substr(first, last - first + 1);
    };

    std::string result = value;
    size_t pos = 0;

    while ((pos = result.find("var(", pos)) != std::string::npos) {
        // Find matching closing parenthesis (respecting quotes)
        int paren_depth = 1;
        size_t start = pos + 4;
        size_t end = start;
        char quote = '\0';

        while (end < result.size() && paren_depth > 0) {
            char c = result[end];
            if (quote != '\0') {
                if (c == '\\' && end + 1 < result.size()) {
                    end += 2;
                    continue;
                }
                if (c == quote) quote = '\0';
            } else {
                if (c == '\'' || c == '"') quote = c;
                else if (c == '(') ++paren_depth;
                else if (c == ')') --paren_depth;
            }
            ++end;
        }

        if (paren_depth != 0) {
            // Malformed var(), skip
            pos += 4;
            continue;
        }

        // Extract var() content
        std::string var_content = result.substr(start, end - start - 1);

        // Parse variable name and optional fallback (first top-level comma)
        std::string var_name;
        std::string fallback;

        size_t comma = std::string::npos;
        int inner_depth = 0;
        char inner_quote = '\0';
        for (size_t i = 0; i < var_content.size(); ++i) {
            char c = var_content[i];
            if (inner_quote != '\0') {
                if (c == '\\' && i + 1 < var_content.size()) {
                    ++i;
                    continue;
                }
                if (c == inner_quote) inner_quote = '\0';
            } else {
                if (c == '\'' || c == '"') inner_quote = c;
                else if (c == '(') ++inner_depth;
                else if (c == ')') --inner_depth;
                else if (c == ',' && inner_depth == 0) {
                    comma = i;
                    break;
                }
            }
        }

        if (comma != std::string::npos) {
            var_name = var_content.substr(0, comma);
            fallback = var_content.substr(comma + 1);
            trimSpaces(var_name);
            trimSpaces(fallback);
        } else {
            var_name = var_content;
            trimSpaces(var_name);
        }

        // Lookup variable or use fallback
        std::string resolved;
        auto it = variables_.find(var_name);
        if (it != variables_.end()) {
            resolved = it->second;
        } else {
            resolved = fallback;
        }

        // Recursively resolve nested var() references with depth limit
        if (resolved.find("var(") != std::string::npos) {
            resolved = resolveVarReferencesImpl(resolved, depth + 1);
        }

        // Replace var() with resolved value and advance past replacement to prevent self-loop
        result.replace(pos, end - pos, resolved);
        pos += resolved.size();
    }

    return result;
}

} // namespace dong::dom
