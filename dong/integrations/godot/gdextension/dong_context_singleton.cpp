// SPDX-License-Identifier: MIT
#include "dong_context_singleton.hpp"

#include <godot_cpp/variant/utility_functions.hpp>

namespace dong::godot_ext {

std::mutex DongContextSingleton::mutex_{};
DongHostContextV2* DongContextSingleton::context_ = nullptr;
uint32_t DongContextSingleton::ref_count_ = 0u;
bool DongContextSingleton::initialized_ = false;

bool DongContextSingleton::initialize() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_ && context_ != nullptr) {
        return true;
    }

    DongHostContextV2* ctx = dong_host_ctx_v2_create();
    if (ctx == nullptr) {
        godot::UtilityFunctions::push_error("[DongGodot] Failed to create shared DongHostContextV2");
        return false;
    }

    context_ = ctx;
    initialized_ = true;
    return true;
}

void DongContextSingleton::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (context_ != nullptr) {
        dong_host_ctx_v2_destroy(context_);
        context_ = nullptr;
    }
    ref_count_ = 0u;
    initialized_ = false;
}

DongHostContextV2* DongContextSingleton::acquire() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_ || context_ == nullptr) {
        DongHostContextV2* ctx = dong_host_ctx_v2_create();
        if (ctx != nullptr) {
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

DongHostContextV2* DongContextSingleton::get_context() {
    std::lock_guard<std::mutex> lock(mutex_);
    return context_;
}

bool DongContextSingleton::get_stats(DongHostContextStatsV2& out_stats) {
    std::lock_guard<std::mutex> lock(mutex_);
    out_stats = {};
    if (context_ == nullptr) {
        return false;
    }
    return dong_host_ctx_v2_get_stats(context_, &out_stats) == DONG_RESULT_OK;
}

bool DongContextSingleton::register_memory_font(const char* family,
                                                int32_t weight,
                                                int32_t italic,
                                                const uint8_t* data,
                                                size_t len) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!context_ || !data || len == 0u) {
        return false;
    }
    return dong_host_ctx_v2_register_memory_font(context_, family, weight, italic, data, len) == DONG_RESULT_OK;
}

} // namespace dong::godot_ext
