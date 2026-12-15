#pragma once

// Portable threading primitives for Dong Core.
// - Native multithreaded targets: aliases std::mutex / std::recursive_mutex / std::lock_guard /
//   std::once_flag / std::call_once.
// - Shared-memory WebAssembly (`__wasm__ && __wasm_atomics__`, where Zig's wasm32-wasi libc++
//   still sets `_LIBCPP_HAS_THREADS == 0`): uses lock-free atomic spinlocks (`std::atomic_flag`,
//   `std::atomic<uintptr_t>`, `std::atomic<uint8_t>`) safe on both browser main thread and workers.
// - Single-threaded WebAssembly (`__wasm__ && !__wasm_atomics__`): zero-cost no-op stubs.

#include <cstddef>
#include <cstdint>

#if defined(__wasm__) && defined(__wasm_atomics__)
#define DONG_SINGLE_THREADED_WASM 0
#define DONG_WASM_ATOMIC_SPINLOCKS 1
#elif defined(__wasm__) || defined(_LIBCPP_HAS_NO_THREADS) || (defined(_LIBCPP_HAS_THREADS) && _LIBCPP_HAS_THREADS == 0)
#define DONG_SINGLE_THREADED_WASM 1
#define DONG_WASM_ATOMIC_SPINLOCKS 0
#else
#define DONG_SINGLE_THREADED_WASM 0
#define DONG_WASM_ATOMIC_SPINLOCKS 0
#endif

#if DONG_WASM_ATOMIC_SPINLOCKS
#include <atomic>
#elif !DONG_SINGLE_THREADED_WASM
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

#elif DONG_WASM_ATOMIC_SPINLOCKS

namespace detail {

inline uintptr_t currentWasmThreadToken() noexcept {
    // Trivially-destructible TLS variable: unique non-zero address per Wasm worker thread,
    // without emitting __cxa_thread_atexit.
    static thread_local uint8_t s_tls_anchor = 0u;
    return reinterpret_cast<uintptr_t>(&s_tls_anchor);
}

} // namespace detail

class Mutex {
public:
    Mutex() noexcept = default;
    Mutex(const Mutex&) = delete;
    Mutex& operator=(const Mutex&) = delete;

    void lock() noexcept {
        // Spin on atomic_flag (browser main thread traps on Atomics.wait).
        while (flag_.test_and_set(std::memory_order_acquire)) {
        }
    }

    bool try_lock() noexcept {
        return !flag_.test_and_set(std::memory_order_acquire);
    }

    void unlock() noexcept {
        flag_.clear(std::memory_order_release);
    }

private:
    std::atomic_flag flag_ = ATOMIC_FLAG_INIT;
};

class RecursiveMutex {
public:
    RecursiveMutex() noexcept = default;
    RecursiveMutex(const RecursiveMutex&) = delete;
    RecursiveMutex& operator=(const RecursiveMutex&) = delete;

    void lock() noexcept {
        const uintptr_t self = detail::currentWasmThreadToken();
        if (owner_.load(std::memory_order_relaxed) == self) {
            ++depth_;
            return;
        }
        uintptr_t expected = 0u;
        while (!owner_.compare_exchange_weak(
            expected, self, std::memory_order_acquire, std::memory_order_relaxed)) {
            expected = 0u;
        }
        depth_ = 1u;
    }

    bool try_lock() noexcept {
        const uintptr_t self = detail::currentWasmThreadToken();
        if (owner_.load(std::memory_order_relaxed) == self) {
            ++depth_;
            return true;
        }
        uintptr_t expected = 0u;
        if (owner_.compare_exchange_strong(
                expected, self, std::memory_order_acquire, std::memory_order_relaxed)) {
            depth_ = 1u;
            return true;
        }
        return false;
    }

    void unlock() noexcept {
        if (depth_ > 1u) {
            --depth_;
            return;
        }
        depth_ = 0u;
        owner_.store(0u, std::memory_order_release);
    }

private:
    std::atomic<uintptr_t> owner_{0u};
    uint32_t depth_ = 0u;
};

template <typename MutexT>
class LockGuard {
public:
    explicit LockGuard(MutexT& m) noexcept : mutex_(m) { mutex_.lock(); }
    ~LockGuard() { mutex_.unlock(); }
    LockGuard(const LockGuard&) = delete;
    LockGuard& operator=(const LockGuard&) = delete;

private:
    MutexT& mutex_;
};

struct OnceFlag {
    // 0 = uncalled, 1 = executing, 2 = completed
    std::atomic<uint8_t> state{0u};
};

template <typename Callable, typename... Args>
inline void callOnce(OnceFlag& flag, Callable&& fn, Args&&... args) {
    if (flag.state.load(std::memory_order_acquire) == 2u) {
        return;
    }
    uint8_t expected = 0u;
    if (flag.state.compare_exchange_strong(
            expected, 1u, std::memory_order_acquire, std::memory_order_relaxed)) {
        std::forward<Callable>(fn)(std::forward<Args>(args)...);
        flag.state.store(2u, std::memory_order_release);
        return;
    }
    while (flag.state.load(std::memory_order_acquire) != 2u) {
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
