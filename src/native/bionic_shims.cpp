#include "opengesher/native_bridge.h"
#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace og {

// ============================================================================
// Android NDK & Bionic POSIX-to-Win32 Shims (Expanded for v0.2.0)
// ============================================================================
static int shim_android_log_write(int prio, const char* tag, const char* text) {
    LogLevel lvl = LogLevel::Info;
    if (prio <= 2) lvl = LogLevel::Verbose;
    else if (prio == 3) lvl = LogLevel::Debug;
    else if (prio == 4) lvl = LogLevel::Info;
    else if (prio == 5) lvl = LogLevel::Warn;
    else lvl = LogLevel::Error;
    Logger::instance().log(lvl, tag ? tag : "Native", text ? text : "");
    return 0;
}

static int shim_android_log_print(int prio, const char* tag, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt ? fmt : "", ap);
    va_end(ap);
    return shim_android_log_write(prio, tag, buf);
}

static int shim_android_get_device_api_level() { return 33; } // Android 13

// POSIX mmap / munmap backed directly by Win32 VirtualAlloc / VirtualFree
static void* shim_mmap(void* addr, size_t length, int prot, int /*flags*/, int /*fd*/, int64_t /*offset*/) {
    DWORD win_prot = PAGE_READWRITE;
    if (prot & 4) win_prot = PAGE_EXECUTE_READWRITE; // PROT_EXEC
    else if (prot == 1) win_prot = PAGE_READONLY;
    void* p = VirtualAlloc(addr, length ? length : 4096, MEM_COMMIT | MEM_RESERVE, win_prot);
    return p ? p : reinterpret_cast<void*>(static_cast<intptr_t>(-1));
}

static int shim_munmap(void* addr, size_t /*length*/) {
    return (addr && VirtualFree(addr, 0, MEM_RELEASE)) ? 0 : -1;
}

// POSIX clock_gettime / gettimeofday
struct PosixTimespec { int64_t tv_sec; int64_t tv_nsec; };
static int shim_clock_gettime(int clk_id, PosixTimespec* ts) {
    if (!ts) return -1;
    if (clk_id == 1) { // CLOCK_MONOTONIC
        auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        ts->tv_sec = ns / 1'000'000'000LL;
        ts->tv_nsec = ns % 1'000'000'000LL;
    } else {
        auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        ts->tv_sec = ns / 1'000'000'000LL;
        ts->tv_nsec = ns % 1'000'000'000LL;
    }
    return 0;
}

static int shim_getpid() { return static_cast<int>(GetCurrentProcessId()); }
static int shim_gettid() { return static_cast<int>(GetCurrentThreadId()); }

static long shim_sysconf(int name) {
    if (name == 30 || name == 39) return 4096; // _SC_PAGESIZE
    if (name == 84 || name == 97) {            // _SC_NPROCESSORS_ONLN
        SYSTEM_INFO si{}; GetSystemInfo(&si);
        return static_cast<long>(si.dwNumberOfProcessors);
    }
    return 4096;
}

// POSIX pthread TLS backed by real Windows TlsAlloc/TlsGetValue/TlsSetValue
static int shim_pthread_key_create(uint32_t* key, void (*)(void*)) {
    if (!key) return -1;
    DWORD idx = TlsAlloc();
    if (idx == TLS_OUT_OF_INDEXES) return -1;
    *key = static_cast<uint32_t>(idx);
    return 0;
}
static int shim_pthread_key_delete(uint32_t key) { return TlsFree(key) ? 0 : -1; }
static void* shim_pthread_getspecific(uint32_t key) { return TlsGetValue(key); }
static int shim_pthread_setspecific(uint32_t key, const void* val) {
    return TlsSetValue(key, const_cast<void*>(val)) ? 0 : -1;
}
static int shim_pthread_once(int* once_ctrl, void (*init_fn)()) {
    if (once_ctrl && *once_ctrl == 0) {
        *once_ctrl = 1;
        if (init_fn) init_fn();
    }
    return 0;
}
static int shim_pthread_mutex_noop(void*) { return 0; }

static void* shim_dlopen(const char* filename, int /*flag*/) {
    OG_LOGD("BionicShims", std::string("dlopen(") + (filename ? filename : "null") + ")");
    return reinterpret_cast<void*>(0x1);
}
static void* shim_dlsym(void* /*handle*/, const char* symbol) {
    return symbol ? BionicShims::resolve_symbol(symbol) : nullptr;
}
static int shim_dlclose(void*) { return 0; }
static void shim_cxa_finalize(void*) {}
static int shim_cxa_atexit(void (*)(void*), void*, void*) { return 0; }

static const std::unordered_map<std::string, void*>& get_shim_table() {
    static const std::unordered_map<std::string, void*> table = {
        // Android NDK
        {"__android_log_write",          reinterpret_cast<void*>(&shim_android_log_write)},
        {"__android_log_print",          reinterpret_cast<void*>(&shim_android_log_print)},
        {"android_get_device_api_level", reinterpret_cast<void*>(&shim_android_get_device_api_level)},
        // Memory & POSIX Virtual Memory
        {"malloc",  reinterpret_cast<void*>(&std::malloc)},
        {"calloc",  reinterpret_cast<void*>(&std::calloc)},
        {"realloc", reinterpret_cast<void*>(&std::realloc)},
        {"free",    reinterpret_cast<void*>(&std::free)},
        {"mmap",    reinterpret_cast<void*>(&shim_mmap)},
        {"munmap",  reinterpret_cast<void*>(&shim_munmap)},
        // String & Memory Ops
        {"memcpy",   reinterpret_cast<void*>(&std::memcpy)},
        {"memmove",  reinterpret_cast<void*>(&std::memmove)},
        {"memset",   reinterpret_cast<void*>(&std::memset)},
        {"memcmp",   reinterpret_cast<void*>(&std::memcmp)},
        {"strlen",   reinterpret_cast<void*>(&std::strlen)},
        {"strcmp",   reinterpret_cast<void*>(&std::strcmp)},
        {"strncmp",  reinterpret_cast<void*>(&std::strncmp)},
        {"strcpy",   reinterpret_cast<void*>(&std::strcpy)},
        {"strncpy",  reinterpret_cast<void*>(&std::strncpy)},
        {"snprintf", reinterpret_cast<void*>(&std::snprintf)},
        {"puts",     reinterpret_cast<void*>(&std::puts)},
        {"getenv",   reinterpret_cast<void*>(&std::getenv)},
        {"strtol",   reinterpret_cast<void*>(&std::strtol)},
        {"strtod",   reinterpret_cast<void*>(&std::strtod)},
        {"qsort",    reinterpret_cast<void*>(&std::qsort)},
        {"bsearch",  reinterpret_cast<void*>(&std::bsearch)},
        // File I/O
        {"fopen",  reinterpret_cast<void*>(&std::fopen)},
        {"fclose", reinterpret_cast<void*>(&std::fclose)},
        {"fread",  reinterpret_cast<void*>(&std::fread)},
        {"fwrite", reinterpret_cast<void*>(&std::fwrite)},
        {"fseek",  reinterpret_cast<void*>(&std::fseek)},
        {"ftell",  reinterpret_cast<void*>(&std::ftell)},
        // Math
        {"sin",   reinterpret_cast<void*>(static_cast<double(*)(double)>(&std::sin))},
        {"cos",   reinterpret_cast<void*>(static_cast<double(*)(double)>(&std::cos))},
        {"tan",   reinterpret_cast<void*>(static_cast<double(*)(double)>(&std::tan))},
        {"sqrt",  reinterpret_cast<void*>(static_cast<double(*)(double)>(&std::sqrt))},
        {"pow",   reinterpret_cast<void*>(static_cast<double(*)(double,double)>(&std::pow))},
        {"floor", reinterpret_cast<void*>(static_cast<double(*)(double)>(&std::floor))},
        {"ceil",  reinterpret_cast<void*>(static_cast<double(*)(double)>(&std::ceil))},
        // Time & Process/System
        {"clock_gettime", reinterpret_cast<void*>(&shim_clock_gettime)},
        {"getpid",        reinterpret_cast<void*>(&shim_getpid)},
        {"gettid",        reinterpret_cast<void*>(&shim_gettid)},
        {"sysconf",       reinterpret_cast<void*>(&shim_sysconf)},
        // Dynamic linker
        {"dlopen",  reinterpret_cast<void*>(&shim_dlopen)},
        {"dlsym",   reinterpret_cast<void*>(&shim_dlsym)},
        {"dlclose", reinterpret_cast<void*>(&shim_dlclose)},
        // Pthreads & TLS
        {"pthread_mutex_init",    reinterpret_cast<void*>(&shim_pthread_mutex_noop)},
        {"pthread_mutex_lock",    reinterpret_cast<void*>(&shim_pthread_mutex_noop)},
        {"pthread_mutex_unlock",  reinterpret_cast<void*>(&shim_pthread_mutex_noop)},
        {"pthread_mutex_destroy", reinterpret_cast<void*>(&shim_pthread_mutex_noop)},
        {"pthread_key_create",    reinterpret_cast<void*>(&shim_pthread_key_create)},
        {"pthread_key_delete",    reinterpret_cast<void*>(&shim_pthread_key_delete)},
        {"pthread_getspecific",   reinterpret_cast<void*>(&shim_pthread_getspecific)},
        {"pthread_setspecific",   reinterpret_cast<void*>(&shim_pthread_setspecific)},
        {"pthread_once",          reinterpret_cast<void*>(&shim_pthread_once)},
        // C++ ABI
        {"__cxa_finalize", reinterpret_cast<void*>(&shim_cxa_finalize)},
        {"__cxa_atexit",   reinterpret_cast<void*>(&shim_cxa_atexit)}
    };
    return table;
}

void* BionicShims::resolve_symbol(const std::string& name) {
    const auto& tbl = get_shim_table();
    auto it = tbl.find(name);
    return it != tbl.end() ? it->second : nullptr;
}

std::vector<std::string> BionicShims::exported_symbols() {
    std::vector<std::string> out;
    for (const auto& [k, _] : get_shim_table()) out.push_back(k);
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace og
