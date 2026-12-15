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


// 每线程缓冲区
struct ThreadBuffer {
    std::vector<ProfileEvent> events;
    uint32_t thread_id = 0;
    
    ThreadBuffer() {
        events.reserve(16384);  // 预分配避免频繁扩容
    }
};

// 全局状态
struct ProfilerState {
    std::atomic<bool> initialized{false};
    std::atomic<bool> enabled{false};
    std::atomic<uint64_t> frame_count{0};

    // 起始时间点
    std::chrono::high_resolution_clock::time_point start_time;

    // 线程缓冲区管理
    dong::Mutex buffers_mutex;
    std::vector<ThreadBuffer*> all_buffers;

    // 线程局部缓冲区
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
                // Temporarily ensure initialized so dump works
                dong_profiler_dump(auto_output);
            }
        }
        // 清理所有缓冲区
        dong::LockGuard<dong::Mutex> lock(buffers_mutex);
        for (auto* buf : all_buffers) {
            delete buf;
        }
        all_buffers.clear();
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
    auto now = std::chrono::high_resolution_clock::now();
    return std::chrono::duration_cast<std::chrono::microseconds>(
        now - state.start_time
    ).count();
}

// 获取或创建当前线程的缓冲区
ThreadBuffer* getThreadBuffer() {
    auto& state = getState();
    
    if (!ProfilerState::tls_buffer) {
        auto* buf = new ThreadBuffer();
        buf->thread_id = getCurrentThreadId();
        
        dong::LockGuard<dong::Mutex> lock(state.buffers_mutex);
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
void recordEvent(const char* name, const char* category, EventType type) {
    auto& state = getState();
    
    if (!state.enabled.load(std::memory_order_relaxed)) {
        return;
    }
    
    // 确保已初始化
    if (!state.initialized.load(std::memory_order_acquire)) {
        dong_profiler_init();
    }
    
    ThreadBuffer* buf = getThreadBuffer();
    
    ProfileEvent event;
    event.name = internString(name);
    event.category = internString(category);
    event.timestamp_us = getTimestampUs();
    event.thread_id = buf->thread_id;
    event.type = type;
    event.value = 0;
    
    buf->events.push_back(event);
}

static void recordSampleI64(const char* name, const char* category, int64_t value) {
    auto& state = getState();

    if (!state.enabled.load(std::memory_order_relaxed)) {
        return;
    }

    if (!state.initialized.load(std::memory_order_acquire)) {
        dong_profiler_init();
    }

    ThreadBuffer* buf = getThreadBuffer();

    ProfileEvent event;
    event.name = internString(name);
    event.category = internString(category);
    event.timestamp_us = getTimestampUs();
    event.thread_id = buf->thread_id;
    event.type = EventType::SampleI64;
    event.value = value;

    buf->events.push_back(event);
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

} // anonymous namespace

// ============================================================================
// C API 实现
// ============================================================================

extern "C" {

void dong_profiler_init(void) {
    auto& state = getState();

    // 无论是否已初始化，都重置时间戳并清空已有事件，避免“自动初始化”把早期噪声写进 trace
    state.start_time = std::chrono::high_resolution_clock::now();
    state.frame_count.store(0, std::memory_order_relaxed);

    {
        dong::LockGuard<dong::Mutex> lock(state.buffers_mutex);
        for (auto* buf : state.all_buffers) {
            buf->events.clear();
        }
    }

    state.initialized.store(true, std::memory_order_release);
}

void dong_profiler_shutdown(void) {
    auto& state = getState();

    if (state.initialized.exchange(false, std::memory_order_acq_rel)) {
        // Auto-dump if DONG_PROFILER_OUTPUT is set (P0-7 bench autostop support)
        const char* auto_output = std::getenv("DONG_PROFILER_OUTPUT");
        if (auto_output && auto_output[0]) {
            // Re-mark as initialized briefly so dump works
            state.initialized.store(true, std::memory_order_release);
            dong_profiler_dump(auto_output);
            state.initialized.store(false, std::memory_order_release);
        }

        dong::LockGuard<dong::Mutex> lock(state.buffers_mutex);
        for (auto* buf : state.all_buffers) {
            delete buf;
        }
        state.all_buffers.clear();
        ProfilerState::tls_buffer = nullptr;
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
#if defined(__wasm__)
    (void)filepath;
    return -1;
#else
    auto& state = getState();
    
    if (!state.initialized.load(std::memory_order_acquire)) {
        return -1;
    }
    
    FILE* fp = fopen(filepath, "w");
    if (!fp) {
        return -1;
    }
    
    // Chrome Trace JSON 格式
    fputs("{\"traceEvents\":[\n", fp);
    
    bool first = true;
    
    // 收集所有线程的事件
    dong::LockGuard<dong::Mutex> lock(state.buffers_mutex);
    
    for (const auto* buf : state.all_buffers) {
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
    for (const auto* buf : state.all_buffers) {
        fprintf(fp, ",\n{\"name\":\"thread_name\",\"ph\":\"M\",\"pid\":1,\"tid\":%u,\"args\":{\"name\":\"Thread %u\"}}",
                buf->thread_id, buf->thread_id);
    }
    
    fputs("\n]}\n", fp);
    fclose(fp);
    
    return 0;
#endif
}

void dong_profiler_clear(void) {
    auto& state = getState();
    
    dong::LockGuard<dong::Mutex> lock(state.buffers_mutex);
    for (auto* buf : state.all_buffers) {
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
