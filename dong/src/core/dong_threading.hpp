#pragma once

// Portable threading primitives for Dong Core.
// On native multithreaded targets, aliases standard library std::mutex / std::recursive_mutex /
// std::lock_guard / std::once_flag / std::call_once.
// On single-threaded WebAssembly (where Zig's wasm32-wasi libc++ has _LIBCPP_HAS_THREADS == 0),
// compiles down to zero-cost no-op stubs without requiring <mutex>.

#include <cstddef>

#if defined(__wasm__) && !defined(__wasm_atomics__)
#define DONG_SINGLE_THREADED_WASM 1
#elif defined(_LIBCPP_HAS_NO_THREADS) || (defined(_LIBCPP_HAS_THREADS) && _LIBCPP_HAS_THREADS == 0)
#define DONG_SINGLE_THREADED_WASM 1
#else
#define DONG_SINGLE_THREADED_WASM 0
#endif

#if !DONG_SINGLE_THREADED_WASM
#include <mutex>
#endif

#include <utility>

namespace dong {

#if DONG_SINGLE_THREADED_WASM

struct Mutex {
    void lock() noexcept {}
    void unlock() noexcept {}
    bool try_lock() noexcept { return true; }
};

struct RecursiveMutex {
    void lock() noexcept {}
    void unlock() noexcept {}
    bool try_lock() noexcept { return true; }
};

template <typename MutexT>
class LockGuard {
public:
    explicit LockGuard(MutexT&) noexcept {}
    ~LockGuard() = default;
    LockGuard(const LockGuard&) = delete;
    LockGuard& operator=(const LockGuard&) = delete;
};

struct OnceFlag {
    bool called = false;
};

template <typename Callable, typename... Args>
inline void callOnce(OnceFlag& flag, Callable&& fn, Args&&... args) {
    if (!flag.called) {
        flag.called = true;
        std::forward<Callable>(fn)(std::forward<Args>(args)...);
    }
}

#else

using Mutex = std::mutex;
using RecursiveMutex = std::recursive_mutex;

template <typename MutexT>
using LockGuard = std::lock_guard<MutexT>;

using OnceFlag = std::once_flag;

template <typename Callable, typename... Args>
inline void callOnce(OnceFlag& flag, Callable&& fn, Args&&... args) {
    std::call_once(flag, std::forward<Callable>(fn), std::forward<Args>(args)...);
}

#endif

} // namespace dong
