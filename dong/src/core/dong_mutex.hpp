#pragma once

#if defined(__wasm__) && !defined(__EMSCRIPTEN_PTHREADS__) && !defined(_REENTRANT)

namespace dong {

class SharedMutex {
public:
    void lock() noexcept {}
    void unlock() noexcept {}
    void lock_shared() noexcept {}
    void unlock_shared() noexcept {}
};

template <typename Mutex>
class SharedLock {
public:
    explicit SharedLock(Mutex&) noexcept {}
    void unlock() noexcept {}
};

template <typename Mutex>
class UniqueLock {
public:
    explicit UniqueLock(Mutex&) noexcept {}
    void unlock() noexcept {}
};

} // namespace dong

#else

#include <mutex>
#include <shared_mutex>

namespace dong {

using SharedMutex = std::shared_mutex;

template <typename Mutex>
using SharedLock = std::shared_lock<Mutex>;

template <typename Mutex>
using UniqueLock = std::unique_lock<Mutex>;

} // namespace dong

#endif
