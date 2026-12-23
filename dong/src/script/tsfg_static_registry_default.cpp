#include "tsfg_static_registry.h"

#include <atomic>

namespace {

std::atomic<const DongStaticTsfgModuleEntry*> g_static_modules{nullptr};
std::atomic<size_t> g_static_module_count{0u};

} // namespace

extern "C" void dong_tsfg_set_static_modules(const DongStaticTsfgModuleEntry* entries, size_t count) {
    if (!entries || count == 0u) {
        g_static_module_count.store(0u, std::memory_order_release);
        g_static_modules.store(nullptr, std::memory_order_release);
        return;
    }
    g_static_modules.store(entries, std::memory_order_release);
    g_static_module_count.store(count, std::memory_order_release);
}

extern "C" const DongStaticTsfgModuleEntry* dong_tsfg_get_static_modules(size_t* out_count) {
    const size_t count = g_static_module_count.load(std::memory_order_acquire);
    const DongStaticTsfgModuleEntry* entries = g_static_modules.load(std::memory_order_acquire);
    if (!entries || count == 0u) {
        if (out_count) *out_count = 0u;
        return nullptr;
    }
    if (out_count) *out_count = count;
    return entries;
}
