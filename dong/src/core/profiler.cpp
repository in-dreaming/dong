#include "profiler.h"

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>
#include <unordered_map>
#include "dong_threading.hpp"

#if DONG_PROFILER_ENABLED

// ============================================================================
// 内部数据结构
// ============================================================================

namespace {

// Chrome Trace 事件类型
enum class EventType : uint8_t {
    Begin = 'B',      // Duration event begin
    End = 'E',        // Duration event end
    Instant = 'i',    // Instant event
    SampleI64 = 'N',  // Instant + 标量 args.value（Chrome Trace）
    FrameBegin = 's', // 内部用：帧开始
    FrameEnd = 'f',   // 内部用：帧结束
};

// 单个事件记录
struct ProfileEvent {
    const char* name;        // 事件名（会被 profiler 内部做字符串驻留，保证指针长期有效）
    const char* category;    // 分类（同上）
    int64_t timestamp_us;    // 微秒时间戳（相对于 profiler 启动）
    uint32_t thread_id;      // 线程 ID
    EventType type;          // 事件类型
    uint8_t padding[3];
    int64_t value = 0;       // SampleI64：标量负载
};


// 每线程缓冲区（永不在 shutdown 时释放，避免跨线程 tls_buffer 悬垂 UAF）
struct ThreadBuffer {
    dong::Mutex mutex;
    std::vector<ProfileEvent> events;
    uint32_t thread_id = 0;
    uint64_t generation = 0;
    bool active = false;

    ThreadBuffer() {
        events.reserve(16384);  // 预分配避免频繁扩容
    }
};

// 单调时钟微秒数
int64_t nowSteadyUs() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::microseconds>(now).count();
}

// 全局状态
struct ProfilerState {
    std::atomic<bool> initialized{false};
    std::atomic<bool> enabled{false};
    std::atomic<uint64_t> frame_count{0};
    std::atomic<uint64_t> generation{1};
    std::atomic<int64_t> start_time_us{0};

    // 线程缓冲区管理（锁顺序：buffers_mutex -> buf->mutex）
    dong::Mutex buffers_mutex;
    std::vector<ThreadBuffer*> all_buffers;

    // 线程局部缓冲区（指向由 all_buffers 长期持有的对象）
    static thread_local ThreadBuffer* tls_buffer;

    ProfilerState() {
        // 默认关闭：避免无意采集导致帧率大幅下降。
        // 需要启用时设置：DONG_PROFILER=1 或运行时调用 dong_profiler_set_enabled(1)。
        const char* v = std::getenv("DONG_PROFILER");
        const bool on = (v && v[0] && v[0] != '0');
        enabled.store(on, std::memory_order_relaxed);
    }

    ~ProfilerState() {
        // Auto-dump to DONG_PROFILER_OUTPUT if set (P0-7 bench support)
        if (initialized.load(std::memory_order_acquire)) {
            const char* auto_output = std::getenv("DONG_PROFILER_OUTPUT");
            if (auto_output && auto_output[0]) {
                dong_profiler_dump(auto_output);
            }
        }
        // 清理所有缓冲区（静态析构阶段，工作线程已退出）
        dong::LockGuard<dong::Mutex> lock(buffers_mutex);
        for (auto* buf : all_buffers) {
            delete buf;
        }
        all_buffers.clear();
        tls_buffer = nullptr;
    }
};

thread_local ThreadBuffer* ProfilerState::tls_buffer = nullptr;

// 全局单例
ProfilerState& getState() {
    static ProfilerState state;
    return state;
}

// 获取当前线程 ID（简化版）
uint32_t getCurrentThreadId() {
    static std::atomic<uint32_t> next_id{1};
    static thread_local uint32_t tls_id = 0;
    if (tls_id == 0) {
        tls_id = next_id.fetch_add(1, std::memory_order_relaxed);
    }
    return tls_id;
}

// 获取当前时间戳（微秒）
int64_t getTimestampUs() {
    auto& state = getState();
    return nowSteadyUs() - state.start_time_us.load(std::memory_order_acquire);
}

// 仅在尚未初始化时加锁初始化（避免多线程并发自动初始化相互清空事件）
void ensureInitialized(ProfilerState& state) {
    if (state.initialized.load(std::memory_order_acquire)) return;
    dong::LockGuard<dong::Mutex> lock(state.buffers_mutex);
    if (state.initialized.load(std::memory_order_relaxed)) return;
    const uint64_t cur_gen = state.generation.load(std::memory_order_acquire);
    state.start_time_us.store(nowSteadyUs(), std::memory_order_release);
    state.frame_count.store(0, std::memory_order_relaxed);
    for (auto* buf : state.all_buffers) {
        dong::LockGuard<dong::Mutex> bl(buf->mutex);
        buf->events.clear();
        buf->generation = cur_gen;
        buf->active = true;
    }
    state.initialized.store(true, std::memory_order_release);
}

// 获取或创建当前线程的缓冲区
ThreadBuffer* getThreadBuffer() {
    auto& state = getState();

    if (!ProfilerState::tls_buffer) {
        auto* buf = new ThreadBuffer();
        buf->thread_id = getCurrentThreadId();

        dong::LockGuard<dong::Mutex> lock(state.buffers_mutex);
        buf->generation = state.generation.load(std::memory_order_acquire);
        buf->active = true;
        state.all_buffers.push_back(buf);
        ProfilerState::tls_buffer = buf;
    }

    return ProfilerState::tls_buffer;
}

// String interning: profiler 事件会在 dump 时访问 name/category，因此必须保证指针长期有效。
// 这里做一个轻量的驻留池，允许调用方传入临时字符串（便于按 view/用例打点）。
const char* internString(const char* s) {
    if (!s) return nullptr;

    struct Pool {
        dong::Mutex m;
        std::unordered_map<std::string, const char*> map;
        std::vector<const char*> owned;

        ~Pool() {
            for (const char* p : owned) {
                delete[] p;
            }
        }
    };

    static Pool pool;

    dong::LockGuard<dong::Mutex> lock(pool.m);
    auto it = pool.map.find(s);
    if (it != pool.map.end()) {
        return it->second;
    }

    const size_t n = std::strlen(s);
    char* mem = new char[n + 1];
    std::memcpy(mem, s, n);
    mem[n] = '\0';

    pool.owned.push_back(mem);
    pool.map.emplace(std::string(mem), mem);
    return mem;
}

// 记录事件
void recordEventWithValue(const char* name, const char* category, EventType type, int64_t value) {
    auto& state = getState();

    if (!state.enabled.load(std::memory_order_relaxed)) {
        return;
    }

    ensureInitialized(state);

    // 先完成字符串驻留，避免与 buffers_mutex / buf->mutex 嵌套持锁
    const char* interned_name = internString(name);
    const char* interned_cat = internString(category);
    ThreadBuffer* buf = getThreadBuffer();

    ProfileEvent event;
    event.name = interned_name;
    event.category = interned_cat;
    event.timestamp_us = getTimestampUs();
    event.thread_id = buf->thread_id;
    event.type = type;
    event.value = value;

    dong::LockGuard<dong::Mutex> lock(buf->mutex);
    if (!state.initialized.load(std::memory_order_acquire)) {
        return;
    }
    const uint64_t cur_gen = state.generation.load(std::memory_order_acquire);
    if (!buf->active || buf->generation != cur_gen) {
        buf->events.clear();
        buf->generation = cur_gen;
        buf->active = true;
    }
    buf->events.push_back(event);
}

void recordEvent(const char* name, const char* category, EventType type) {
    recordEventWithValue(name, category, type, 0);
}

static void recordSampleI64(const char* name, const char* category, int64_t value) {
    recordEventWithValue(name, category, EventType::SampleI64, value);
}


// 转义 JSON 字符串
void writeJsonString(FILE* fp, const char* str) {
    fputc('"', fp);
    if (str) {
        for (const char* p = str; *p; ++p) {
            switch (*p) {
                case '"':  fputs("\\\"", fp); break;
                case '\\': fputs("\\\\", fp); break;
                case '\n': fputs("\\n", fp); break;
                case '\r': fputs("\\r", fp); break;
                case '\t': fputs("\\t", fp); break;
                default:   fputc(*p, fp); break;
            }
        }
    }
    fputc('"', fp);
}

int dumpImpl(ProfilerState& state, const char* filepath, bool require_initialized) {
#if defined(__wasm__)
    (void)state;
    (void)filepath;
    (void)require_initialized;
    return -1;
#else
    if (!filepath || !filepath[0]) {
        return -1;
    }
    if (require_initialized && !state.initialized.load(std::memory_order_acquire)) {
        return -1;
    }

    FILE* fp = fopen(filepath, "w");
    if (!fp) {
        return -1;
    }

    // Chrome Trace JSON 格式
    fputs("{\"traceEvents\":[\n", fp);

    bool first = true;
    std::vector<uint32_t> active_tids;

    // 收集所有活跃线程的事件（锁顺序：buffers_mutex -> buf->mutex）
    dong::LockGuard<dong::Mutex> lock(state.buffers_mutex);
    const uint64_t cur_gen = state.generation.load(std::memory_order_acquire);

    for (auto* buf : state.all_buffers) {
        dong::LockGuard<dong::Mutex> bl(buf->mutex);
        if (!buf->active || buf->generation != cur_gen) {
            continue;
        }
        active_tids.push_back(buf->thread_id);

        struct StackEntry {
            const char* name;
            const char* category;
        };

        // 用于匹配 begin/end 的栈（同时恢复 name + category，保证 Chrome Trace 能配对统计）
        std::vector<StackEntry> stack;

        for (const auto& event : buf->events) {
            if (!first) {
                fputs(",\n", fp);
            }
            first = false;

            const char* name = event.name;
            const char* category = event.category;
            char ph = static_cast<char>(event.type);

            if (event.type == EventType::Begin) {
                stack.push_back({event.name, event.category ? event.category : "default"});
                ph = 'B';
                category = event.category ? event.category : "default";
            } else if (event.type == EventType::End) {
                if (!stack.empty()) {
                    const auto top = stack.back();
                    stack.pop_back();
                    name = top.name ? top.name : "";
                    category = top.category ? top.category : "default";
                } else {
                    name = "unknown";
                    category = "default";
                }
                ph = 'E';
            } else if (event.type == EventType::Instant) {
                ph = 'i';
                category = event.category ? event.category : "default";
            } else if (event.type == EventType::SampleI64) {
                ph = 'i';
                category = event.category ? event.category : "default";
            }

            // 写入事件
            fputs("{", fp);
            fputs("\"name\":", fp);
            writeJsonString(fp, name ? name : "");
            fputs(",\"cat\":", fp);
            writeJsonString(fp, category ? category : "default");
            fprintf(fp, ",\"ph\":\"%c\"", ph);
            fprintf(fp, ",\"ts\":%" PRId64, event.timestamp_us);
            fprintf(fp, ",\"pid\":1");
            fprintf(fp, ",\"tid\":%u", event.thread_id);

            // Instant 事件需要 scope
            if (event.type == EventType::Instant) {
                fputs(",\"s\":\"g\"", fp);  // global scope
            } else if (event.type == EventType::SampleI64) {
                fputs(",\"s\":\"g\"", fp);
                fprintf(fp, ",\"args\":{\"value\":%" PRId64 "}", event.value);
            }

            fputs("}", fp);
        }
    }

    // 添加元数据事件
    if (!first) {
        fputs(",\n", fp);
    }

    // 进程名
    fputs("{\"name\":\"process_name\",\"ph\":\"M\",\"pid\":1,\"args\":{\"name\":\"Dong Engine\"}}", fp);

    // 线程名
    for (uint32_t tid : active_tids) {
        fprintf(fp, ",\n{\"name\":\"thread_name\",\"ph\":\"M\",\"pid\":1,\"tid\":%u,\"args\":{\"name\":\"Thread %u\"}}",
                tid, tid);
    }

    fputs("\n]}\n", fp);
    fclose(fp);

    return 0;
#endif
}

} // anonymous namespace

// ============================================================================
// C API 实现
// ============================================================================

extern "C" {

void dong_profiler_init(void) {
    auto& state = getState();

    // 无论是否已初始化，都重置时间戳并清空已有事件，避免“自动初始化”把早期噪声写进 trace
    dong::LockGuard<dong::Mutex> lock(state.buffers_mutex);
    const uint64_t cur_gen = state.generation.load(std::memory_order_acquire);
    state.start_time_us.store(nowSteadyUs(), std::memory_order_release);
    state.frame_count.store(0, std::memory_order_relaxed);

    for (auto* buf : state.all_buffers) {
        dong::LockGuard<dong::Mutex> bl(buf->mutex);
        buf->events.clear();
        buf->generation = cur_gen;
        buf->active = true;
    }

    state.initialized.store(true, std::memory_order_release);
}

void dong_profiler_shutdown(void) {
    auto& state = getState();

    if (state.initialized.exchange(false, std::memory_order_acq_rel)) {
        // Auto-dump if DONG_PROFILER_OUTPUT is set (P0-7 bench autostop support)
        const char* auto_output = std::getenv("DONG_PROFILER_OUTPUT");
        if (auto_output && auto_output[0]) {
            dumpImpl(state, auto_output, false);
        }

        // 保留 ThreadBuffer 实例仅标记失活并推进 generation，避免其他线程 tls_buffer 悬垂 UAF
        dong::LockGuard<dong::Mutex> lock(state.buffers_mutex);
        state.generation.fetch_add(1, std::memory_order_release);
        for (auto* buf : state.all_buffers) {
            dong::LockGuard<dong::Mutex> bl(buf->mutex);
            buf->events.clear();
            buf->active = false;
        }
    }
}

void dong_profiler_begin(const char* name, const char* category) {
    recordEvent(name, category, EventType::Begin);
}

void dong_profiler_end(void) {
    recordEvent(nullptr, nullptr, EventType::End);
}

void dong_profiler_instant(const char* name, const char* category) {
    recordEvent(name, category, EventType::Instant);
}

void dong_profiler_sample_i64(const char* name, const char* category, int64_t value) {
    recordSampleI64(name, category, value);
}

void dong_profiler_frame_begin(void) {
    auto& state = getState();
    state.frame_count.fetch_add(1, std::memory_order_relaxed);
    recordEvent("Frame", "frame", EventType::Begin);
}

void dong_profiler_frame_end(void) {
    recordEvent("Frame", "frame", EventType::End);
}

int dong_profiler_dump(const char* filepath) {
    return dumpImpl(getState(), filepath, true);
}

void dong_profiler_clear(void) {
    auto& state = getState();

    dong::LockGuard<dong::Mutex> lock(state.buffers_mutex);
    for (auto* buf : state.all_buffers) {
        dong::LockGuard<dong::Mutex> bl(buf->mutex);
        buf->events.clear();
    }
    state.frame_count.store(0, std::memory_order_relaxed);
}

uint64_t dong_profiler_get_frame(void) {
    return getState().frame_count.load(std::memory_order_relaxed);
}

void dong_profiler_set_enabled(int enabled) {
    getState().enabled.store(enabled != 0, std::memory_order_relaxed);
}

int dong_profiler_is_enabled(void) {
    return getState().enabled.load(std::memory_order_relaxed) ? 1 : 0;
}

} // extern "C"

#else // !DONG_PROFILER_ENABLED

// Stub implementations when profiler is disabled
extern "C" {
void dong_profiler_init(void) {}
void dong_profiler_shutdown(void) {}
void dong_profiler_begin(const char*, const char*) {}
void dong_profiler_end(void) {}
void dong_profiler_instant(const char*, const char*) {}
void dong_profiler_sample_i64(const char*, const char*, int64_t) {}
void dong_profiler_frame_begin(void) {}
void dong_profiler_frame_end(void) {}
int dong_profiler_dump(const char*) { return -1; }
void dong_profiler_clear(void) {}
uint64_t dong_profiler_get_frame(void) { return 0; }
void dong_profiler_set_enabled(int) {}
int dong_profiler_is_enabled(void) { return 0; }
}

#endif // DONG_PROFILER_ENABLED
