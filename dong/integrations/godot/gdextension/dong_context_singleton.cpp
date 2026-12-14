// SPDX-License-Identifier: MIT
#include "dong_context_singleton.hpp"

#include <godot_cpp/variant/utility_functions.hpp>

namespace dong::godot_ext {

std::mutex DongContextSingleton::mutex_{};
dong_context_t* DongContextSingleton::context_ = nullptr;
uint32_t DongContextSingleton::ref_count_ = 0u;
bool DongContextSingleton::initialized_ = false;

bool DongContextSingleton::initialize() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_ && context_ != nullptr) {
        return true;
    }

    dong_context_desc_t desc{};
    desc.api_version = DONG_API_VERSION;
    desc.gpu_driver = nullptr; // Stage A uses DrawList -> Godot RenderingServer/CanvasItem

    dong_context_t* ctx = nullptr;
    const dong_result_t rc = dong_context_create(&desc, &ctx);
    if (rc != DONG_OK || ctx == nullptr) {
        godot::UtilityFunctions::push_error(
            "[DongGodot] Failed to create shared dong_context_t (rc=", static_cast<int32_t>(rc), ")");
        return false;
    }

    context_ = ctx;
    initialized_ = true;
    return true;
}

void DongContextSingleton::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (context_ != nullptr) {
        dong_context_destroy(context_);
        context_ = nullptr;
    }
    ref_count_ = 0u;
    initialized_ = false;
}

dong_context_t* DongContextSingleton::acquire() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_ || context_ == nullptr) {
        dong_context_desc_t desc{};
        desc.api_version = DONG_API_VERSION;
        desc.gpu_driver = nullptr;
        dong_context_t* ctx = nullptr;
        if (dong_context_create(&desc, &ctx) == DONG_OK && ctx != nullptr) {
            context_ = ctx;
            initialized_ = true;
        }
    }
    if (context_ != nullptr) {
        ++ref_count_;
    }
    return context_;
}

void DongContextSingleton::release() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ref_count_ > 0u) {
        --ref_count_;
    }
}

dong_context_t* DongContextSingleton::get_context() {
    std::lock_guard<std::mutex> lock(mutex_);
    return context_;
}

bool DongContextSingleton::get_stats(dong_context_stats_t& out_stats) {
    std::lock_guard<std::mutex> lock(mutex_);
    out_stats = {};
    if (context_ == nullptr) {
        return false;
    }
    return dong_context_get_stats(context_, &out_stats) == DONG_OK;
}

} // namespace dong::godot_ext
