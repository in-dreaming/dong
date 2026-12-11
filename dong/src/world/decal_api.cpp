#include "../../include/dong_decal.h"
#include "decal.hpp"
#include "../core/engine_view.hpp"

#include <memory>

struct dong_decal {
    std::weak_ptr<dong::world::DecalManager> mgr;
    uint32_t id = 0;
};

dong_decal_t* dong_decal_create(dong_engine_t* engine) {
    auto* view = dong::getEngineView(engine);
    if (!view) return nullptr;
    auto mgr = view->getDecalManager();
    if (!mgr) return nullptr;

    auto* d = new dong_decal();
    d->mgr = mgr;
    d->id = mgr->addDecal();
    return d;
}

void dong_decal_destroy(dong_decal_t* decal) {
    if (!decal) return;
    if (auto mgr = decal->mgr.lock()) {
        mgr->removeDecal(decal->id);
    }
    delete decal;
}

void dong_decal_set_position(dong_decal_t* decal, float x, float y, float z) {
    if (!decal) return;
    if (auto mgr = decal->mgr.lock()) {
        if (auto* inst = mgr->getDecal(decal->id)) {
            inst->world_x = x;
            inst->world_y = y;
            inst->world_z = z;
        }
    }
}

void dong_decal_set_direction(dong_decal_t* decal, float dx, float dy, float dz) {
    if (!decal) return;
    if (auto mgr = decal->mgr.lock()) {
        if (auto* inst = mgr->getDecal(decal->id)) {
            inst->dir_x = dx;
            inst->dir_y = dy;
            inst->dir_z = dz;
        }
    }
}

void dong_decal_set_size(dong_decal_t* decal, float width, float height) {
    if (!decal) return;
    if (auto mgr = decal->mgr.lock()) {
        if (auto* inst = mgr->getDecal(decal->id)) {
            inst->width = width;
            inst->height = height;
        }
    }
}

void dong_decal_set_depth(dong_decal_t* decal, float depth) {
    if (!decal) return;
    if (auto mgr = decal->mgr.lock()) {
        if (auto* inst = mgr->getDecal(decal->id)) {
            inst->depth = depth;
        }
    }
}

void dong_decal_set_color(dong_decal_t* decal, float r, float g, float b, float a) {
    if (!decal) return;
    if (auto mgr = decal->mgr.lock()) {
        if (auto* inst = mgr->getDecal(decal->id)) {
            inst->color_r = r;
            inst->color_g = g;
            inst->color_b = b;
            inst->color_a = a;
        }
    }
}

void dong_decal_set_texture(dong_decal_t* decal, const char* texture_path) {
    if (!decal) return;
    if (auto mgr = decal->mgr.lock()) {
        if (auto* inst = mgr->getDecal(decal->id)) {
            inst->texture_path = texture_path ? texture_path : "";
        }
    }
}

void dong_decal_set_normal_threshold(dong_decal_t* decal, float threshold) {
    if (!decal) return;
    if (auto mgr = decal->mgr.lock()) {
        if (auto* inst = mgr->getDecal(decal->id)) {
            inst->normal_threshold = threshold;
        }
    }
}

void dong_decal_set_visible(dong_decal_t* decal, int visible) {
    if (!decal) return;
    if (auto mgr = decal->mgr.lock()) {
        if (auto* inst = mgr->getDecal(decal->id)) {
            inst->visible = (visible != 0);
        }
    }
}

void dong_decal_set_rotation(dong_decal_t* decal, float radians) {
    if (!decal) return;
    if (auto mgr = decal->mgr.lock()) {
        if (auto* inst = mgr->getDecal(decal->id)) {
            inst->rotation = radians;
        }
    }
}
