#pragma once

#include "dong.h"
#include "../dom/dom.hpp"
#include "../dom/css/computed_style.hpp"

#include <cstdint>
#include <string>

namespace dong::dom {
class Manager;
}

namespace dong::layout {
class Engine;
}

namespace dong {

DONG_API void mapPointThroughInverseTransform(const dom::ComputedStyle& style,
                                              float lx, float ly, float w, float h,
                                              float& x, float& y);

DONG_API float effectiveBorderWidth(const dom::ComputedStyle& style,
                                    float side_width,
                                    dom::CSSBorderStyle side_style);

DONG_API bool computeTextareaResizeHandleRect(layout::Engine* layout_engine,
                                              const dom::DOMNodePtr& textarea,
                                              float& out_x, float& out_y,
                                              float& out_w, float& out_h);

DONG_API bool computeSelectGeometry(layout::Engine* layout_engine,
                                    const dom::DOMNodePtr& select,
                                    float& select_x, float& select_y,
                                    float& select_w, float& select_h,
                                    float& dropdown_x, float& dropdown_y,
                                    float& dropdown_w, float& dropdown_h);

DONG_API dom::DOMNodePtr normalizeSelectHit(const dom::DOMNodePtr& hit);

DONG_API bool isPointInside(float px, float py, float rx, float ry, float rw, float rh);

DONG_API std::string toLowerTrim(std::string s);

DONG_API std::string toPx(float v);

DONG_API bool isAbsolutePath(const std::string& p);

DONG_API dom::DOMNodePtr hitTestElementAt(dom::Manager* dom_mgr,
                                          layout::Engine* layout_engine,
                                          int32_t x, int32_t y);

DONG_API dom::DOMNodePtr findScrollContainerAt(dom::Manager* dom_mgr,
                                               layout::Engine* layout_engine,
                                               int32_t x, int32_t y);

/// Static facade over hit-testing & geometry helpers (Painter-parity hit testing).
class HitTester {
public:
    static dom::DOMNodePtr hitTestElementAt(dom::Manager* dom_mgr,
                                            layout::Engine* layout_engine,
                                            int32_t x, int32_t y) {
        return ::dong::hitTestElementAt(dom_mgr, layout_engine, x, y);
    }

    static dom::DOMNodePtr findScrollContainerAt(dom::Manager* dom_mgr,
                                                 layout::Engine* layout_engine,
                                                 int32_t x, int32_t y) {
        return ::dong::findScrollContainerAt(dom_mgr, layout_engine, x, y);
    }

    static bool computeSelectGeometry(layout::Engine* layout_engine,
                                      const dom::DOMNodePtr& select,
                                      float& select_x, float& select_y,
                                      float& select_w, float& select_h,
                                      float& dropdown_x, float& dropdown_y,
                                      float& dropdown_w, float& dropdown_h) {
        return ::dong::computeSelectGeometry(
            layout_engine, select,
            select_x, select_y, select_w, select_h,
            dropdown_x, dropdown_y, dropdown_w, dropdown_h);
    }

    static bool computeTextareaResizeHandleRect(layout::Engine* layout_engine,
                                                const dom::DOMNodePtr& textarea,
                                                float& out_x, float& out_y,
                                                float& out_w, float& out_h) {
        return ::dong::computeTextareaResizeHandleRect(
            layout_engine, textarea, out_x, out_y, out_w, out_h);
    }

    static dom::DOMNodePtr normalizeSelectHit(const dom::DOMNodePtr& hit) {
        return ::dong::normalizeSelectHit(hit);
    }

    static void mapPointThroughInverseTransform(const dom::ComputedStyle& style,
                                                float lx, float ly, float w, float h,
                                                float& x, float& y) {
        ::dong::mapPointThroughInverseTransform(style, lx, ly, w, h, x, y);
    }
};

} // namespace dong
