#include "../../include/dong_world_text.h"
#include "world_text.hpp"
#include "../core/engine_view.hpp"

#include <memory>

struct dong_world_text {
    std::weak_ptr<dong::world::WorldTextManager> mgr;
    uint32_t id = 0;
};

dong_world_text_t* dong_world_text_create(dong_engine_t* engine) {
    auto* view = dong::getEngineView(engine);
    if (!view) return nullptr;
    auto mgr = view->getWorldTextManager();
    if (!mgr) return nullptr;

    auto* wt = new dong_world_text();
    wt->mgr = mgr;
    wt->id = mgr->addText();
    return wt;
}

void dong_world_text_destroy(dong_world_text_t* wt) {
    if (!wt) return;
    if (auto mgr = wt->mgr.lock()) {
        mgr->removeText(wt->id);
    }
    delete wt;
}

void dong_world_text_set_text(dong_world_text_t* wt, const char* text) {
    if (!wt || !text) return;
    if (auto mgr = wt->mgr.lock()) {
        if (auto* inst = mgr->getText(wt->id)) {
            inst->text = text;
        }
    }
}

void dong_world_text_set_position(dong_world_text_t* wt, float x, float y, float z) {
    if (!wt) return;
    if (auto mgr = wt->mgr.lock()) {
        if (auto* inst = mgr->getText(wt->id)) {
            inst->world_x = x;
            inst->world_y = y;
            inst->world_z = z;
        }
    }
}

void dong_world_text_set_color(dong_world_text_t* wt, float r, float g, float b, float a) {
    if (!wt) return;
    if (auto mgr = wt->mgr.lock()) {
        if (auto* inst = mgr->getText(wt->id)) {
            inst->color_r = r;
            inst->color_g = g;
            inst->color_b = b;
            inst->color_a = a;
        }
    }
}

void dong_world_text_set_font_size(dong_world_text_t* wt, float size) {
    if (!wt) return;
    if (auto mgr = wt->mgr.lock()) {
        if (auto* inst = mgr->getText(wt->id)) {
            inst->font_size = size;
        }
    }
}

void dong_world_text_set_font_family(dong_world_text_t* wt, const char* family) {
    if (!wt || !family) return;
    if (auto mgr = wt->mgr.lock()) {
        if (auto* inst = mgr->getText(wt->id)) {
            inst->font_family = family;
        }
    }
}

void dong_world_text_set_visible(dong_world_text_t* wt, int visible) {
    if (!wt) return;
    if (auto mgr = wt->mgr.lock()) {
        if (auto* inst = mgr->getText(wt->id)) {
            inst->visible = (visible != 0);
        }
    }
}

void dong_engine_set_world_text_vp(dong_engine_t* engine, const float* vp_matrix_4x4) {
    auto* view = dong::getEngineView(engine);
    if (!view || !vp_matrix_4x4) return;
    if (auto mgr = view->getWorldTextManager()) {
        mgr->setViewProjection(vp_matrix_4x4);
    }
}

void dong_engine_set_world_text_config(dong_engine_t* engine, const dong_world_text_config_t* config) {
    auto* view = dong::getEngineView(engine);
    if (!view || !config) return;
    if (auto mgr = view->getWorldTextManager()) {
        dong::world::WorldTextConfig cfg;
        cfg.fade_start = config->fade_start_distance;
        cfg.fade_end = config->fade_end_distance;
        cfg.min_scale = config->min_scale;
        cfg.max_scale = config->max_scale;
        mgr->setConfig(cfg);
    }
}
