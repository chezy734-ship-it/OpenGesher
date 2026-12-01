#include "opengesher/native_bridge.h"
#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#if defined(__x86_64__) || defined(_M_X64)
#define OG_SYSV __attribute__((sysv_abi))
#else
#define OG_SYSV
#endif

namespace og {

// ============================================================================
// Android NDK & Bionic POSIX-to-Win32 Shims (Expanded for v0.5.0 SysV ABI)
// ============================================================================
static __attribute__((noinline)) int shim_android_log_write_impl(int prio, const char* tag, const char* text) {
    LogLevel lvl = LogLevel::Info;
    if (prio <= 2) lvl = LogLevel::Verbose;
    else if (prio == 3) lvl = LogLevel::Debug;
    else if (prio == 4) lvl = LogLevel::Info;
    else if (prio == 5) lvl = LogLevel::Warn;
    else lvl = LogLevel::Error;
    Logger::instance().log(lvl, tag ? tag : "Native", text ? text : "");
    return 0;
}

static __attribute__((noinline)) void* shim_dlopen_impl(const char* filename) {
    OG_LOGD("BionicShims", std::string("dlopen(") + (filename ? filename : "null") + ")");
    return reinterpret_cast<void*>(0x1);
}

static __attribute__((noinline)) void* shim_dlsym_impl(const char* symbol) {
    return symbol ? BionicShims::resolve_symbol(symbol) : nullptr;
}

static __attribute__((noinline)) void shim_stack_chk_fail_impl() {
    OG_LOGE("BionicShims", "__stack_chk_fail triggered");
}

static int OG_SYSV shim_android_log_write(int prio, const char* tag, const char* text) {
    return shim_android_log_write_impl(prio, tag, text);
}

static int OG_SYSV shim_android_log_print(int prio, const char* tag, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt ? fmt : "", ap);
    va_end(ap);
    return shim_android_log_write_impl(prio, tag, buf);
}

static int OG_SYSV shim_android_get_device_api_level() { return 33; } // Android 13

// POSIX mmap / munmap backed directly by Win32 VirtualAlloc / VirtualFree
static void* OG_SYSV shim_mmap(void* addr, size_t length, int prot, int /*flags*/, int /*fd*/, int64_t /*offset*/) {
    DWORD win_prot = PAGE_READWRITE;
    if (prot & 4) win_prot = PAGE_EXECUTE_READWRITE; // PROT_EXEC
    else if (prot == 1) win_prot = PAGE_READONLY;
    void* p = VirtualAlloc(addr, length ? length : 4096, MEM_COMMIT | MEM_RESERVE, win_prot);
    return p ? p : reinterpret_cast<void*>(static_cast<intptr_t>(-1));
}

static int OG_SYSV shim_munmap(void* addr, size_t /*length*/) {
    return (addr && VirtualFree(addr, 0, MEM_RELEASE)) ? 0 : -1;
}

// POSIX clock_gettime / gettimeofday
struct PosixTimespec { int64_t tv_sec; int64_t tv_nsec; };
static int shim_clock_gettime_impl(int clk_id, PosixTimespec* ts) {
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
static int OG_SYSV shim_clock_gettime(int clk_id, PosixTimespec* ts) {
    return shim_clock_gettime_impl(clk_id, ts);
}

static int OG_SYSV shim_getpid() { return static_cast<int>(GetCurrentProcessId()); }
static int OG_SYSV shim_gettid() { return static_cast<int>(GetCurrentThreadId()); }

static long OG_SYSV shim_sysconf(int name) {
    if (name == 30 || name == 39) return 4096; // _SC_PAGESIZE
    if (name == 84 || name == 97) {            // _SC_NPROCESSORS_ONLN
        SYSTEM_INFO si{}; GetSystemInfo(&si);
        return static_cast<long>(si.dwNumberOfProcessors);
    }
    return 4096;
}

// POSIX pthread TLS backed by real Windows TlsAlloc/TlsGetValue/TlsSetValue
static int OG_SYSV shim_pthread_key_create(uint32_t* key, void (*)(void*)) {
    if (!key) return -1;
    DWORD idx = TlsAlloc();
    if (idx == TLS_OUT_OF_INDEXES) return -1;
    *key = static_cast<uint32_t>(idx);
    return 0;
}
static int OG_SYSV shim_pthread_key_delete(uint32_t key) { return TlsFree(key) ? 0 : -1; }
static void* OG_SYSV shim_pthread_getspecific(uint32_t key) { return TlsGetValue(key); }
static int OG_SYSV shim_pthread_setspecific(uint32_t key, const void* val) {
    return TlsSetValue(key, const_cast<void*>(val)) ? 0 : -1;
}
static int OG_SYSV shim_pthread_once(int* once_ctrl, void (OG_SYSV *init_fn)()) {
    if (once_ctrl && *once_ctrl == 0) {
        *once_ctrl = 1;
        if (init_fn) init_fn();
    }
    return 0;
}
static int OG_SYSV shim_pthread_mutex_noop(void*) { return 0; }

static void* OG_SYSV shim_dlopen(const char* filename, int /*flag*/) {
    return shim_dlopen_impl(filename);
}
static void* OG_SYSV shim_dlsym(void* /*handle*/, const char* symbol) {
    return shim_dlsym_impl(symbol);
}
static int OG_SYSV shim_dlclose(void*) { return 0; }
static void OG_SYSV shim_cxa_finalize(void*) {}
static int OG_SYSV shim_cxa_atexit(void (*)(void*), void*, void*) { return 0; }
static int OG_SYSV shim_register_atfork(void (*)(void), void (*)(void), void (*)(void), void*) { return 0; }
static void OG_SYSV shim_stack_chk_fail() { shim_stack_chk_fail_impl(); }
static uint64_t g_stack_chk_guard = 0x595A585756555400ULL;

// SysV ABI CRT wrappers (required so x86_64 Linux .so registers don't collide with Win64 ABI)
static void* OG_SYSV shim_malloc(size_t n) { return std::malloc(n); }
static void* OG_SYSV shim_calloc(size_t c, size_t s) { return std::calloc(c, s); }
static void* OG_SYSV shim_realloc(void* p, size_t n) { return std::realloc(p, n); }
static void OG_SYSV shim_free(void* p) { std::free(p); }
static void* OG_SYSV shim_memcpy(void* d, const void* s, size_t n) { return std::memcpy(d, s, n); }
static void* OG_SYSV shim_memcpy_chk(void* d, const void* s, size_t n, size_t) { return std::memcpy(d, s, n); }
static void* OG_SYSV shim_memmove(void* d, const void* s, size_t n) { return std::memmove(d, s, n); }
static void* OG_SYSV shim_memmove_chk(void* d, const void* s, size_t n, size_t) { return std::memmove(d, s, n); }
static void* OG_SYSV shim_memset(void* d, int v, size_t n) { return std::memset(d, v, n); }
static void* OG_SYSV shim_memset_chk(void* d, int v, size_t n, size_t) { return std::memset(d, v, n); }
static int OG_SYSV shim_memcmp(const void* a, const void* b, size_t n) { return std::memcmp(a, b, n); }
static size_t OG_SYSV shim_strlen(const char* s) { return s ? std::strlen(s) : 0; }
static size_t OG_SYSV shim_strlen_chk(const char* s, size_t) { return s ? std::strlen(s) : 0; }
static int OG_SYSV shim_strcmp(const char* a, const char* b) { return std::strcmp(a ? a : "", b ? b : ""); }
static int OG_SYSV shim_strncmp(const char* a, const char* b, size_t n) { return std::strncmp(a ? a : "", b ? b : "", n); }
static char* OG_SYSV shim_strcpy(char* d, const char* s) { return std::strcpy(d, s ? s : ""); }
static char* OG_SYSV shim_strcpy_chk(char* d, const char* s, size_t) { return std::strcpy(d, s ? s : ""); }
static char* OG_SYSV shim_strncpy(char* d, const char* s, size_t n) { return std::strncpy(d, s ? s : "", n); }
static int OG_SYSV shim_snprintf(char* d, size_t n, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = std::vsnprintf(d, n, fmt ? fmt : "", ap);
    va_end(ap); return r;
}
static int OG_SYSV shim_vsnprintf(char* d, size_t n, const char* fmt, va_list ap) { return std::vsnprintf(d, n, fmt ? fmt : "", ap); }
static int OG_SYSV shim_snprintf_chk(char* d, size_t n, int, size_t, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = std::vsnprintf(d, n, fmt ? fmt : "", ap);
    va_end(ap); return r;
}
static int OG_SYSV shim_puts(const char* s) { return std::puts(s ? s : ""); }
static char* OG_SYSV shim_getenv(const char* n) { return n ? std::getenv(n) : nullptr; }
static long OG_SYSV shim_strtol(const char* s, char** e, int b) { return std::strtol(s ? s : "", e, b); }
static double OG_SYSV shim_strtod(const char* s, char** e) { return std::strtod(s ? s : "", e); }
static int OG_SYSV shim_rand() { return std::rand(); }
static void OG_SYSV shim_srand(unsigned int seed) { std::srand(seed); }
static FILE* OG_SYSV shim_fopen(const char* p, const char* m) { return std::fopen(p, m); }
static int OG_SYSV shim_fclose(FILE* f) { return f ? std::fclose(f) : -1; }
static size_t OG_SYSV shim_fread(void* p, size_t s, size_t n, FILE* f) { return f ? std::fread(p, s, n, f) : 0; }
static size_t OG_SYSV shim_fwrite(const void* p, size_t s, size_t n, FILE* f) { return f ? std::fwrite(p, s, n, f) : 0; }
static int OG_SYSV shim_fseek(FILE* f, long o, int w) { return f ? std::fseek(f, o, w) : -1; }
static long OG_SYSV shim_ftell(FILE* f) { return f ? std::ftell(f) : -1; }
static double OG_SYSV shim_sin(double x) { return std::sin(x); }
static double OG_SYSV shim_cos(double x) { return std::cos(x); }
static double OG_SYSV shim_tan(double x) { return std::tan(x); }
static double OG_SYSV shim_sqrt(double x) { return std::sqrt(x); }
static double OG_SYSV shim_pow(double x, double y) { return std::pow(x, y); }
static double OG_SYSV shim_floor(double x) { return std::floor(x); }
static double OG_SYSV shim_ceil(double x) { return std::ceil(x); }

static const std::unordered_map<std::string, void*>& get_shim_table() {
    static const std::unordered_map<std::string, void*> table = {
        // Android NDK
        {"__android_log_write",          reinterpret_cast<void*>(&shim_android_log_write)},
        {"__android_log_print",          reinterpret_cast<void*>(&shim_android_log_print)},
        {"android_get_device_api_level", reinterpret_cast<void*>(&shim_android_get_device_api_level)},
        // Memory & POSIX Virtual Memory
        {"malloc",  reinterpret_cast<void*>(&shim_malloc)},
        {"calloc",  reinterpret_cast<void*>(&shim_calloc)},
        {"realloc", reinterpret_cast<void*>(&shim_realloc)},
        {"free",    reinterpret_cast<void*>(&shim_free)},
        {"mmap",    reinterpret_cast<void*>(&shim_mmap)},
        {"munmap",  reinterpret_cast<void*>(&shim_munmap)},
        // String, Memory & FORTIFY_SOURCE Ops
        {"memcpy",        reinterpret_cast<void*>(&shim_memcpy)},
        {"__memcpy_chk",  reinterpret_cast<void*>(&shim_memcpy_chk)},
        {"memmove",       reinterpret_cast<void*>(&shim_memmove)},
        {"__memmove_chk", reinterpret_cast<void*>(&shim_memmove_chk)},
        {"memset",        reinterpret_cast<void*>(&shim_memset)},
        {"__memset_chk",  reinterpret_cast<void*>(&shim_memset_chk)},
        {"memcmp",        reinterpret_cast<void*>(&shim_memcmp)},
        {"strlen",        reinterpret_cast<void*>(&shim_strlen)},
        {"__strlen_chk",  reinterpret_cast<void*>(&shim_strlen_chk)},
        {"strcmp",        reinterpret_cast<void*>(&shim_strcmp)},
        {"strncmp",       reinterpret_cast<void*>(&shim_strncmp)},
        {"strcpy",        reinterpret_cast<void*>(&shim_strcpy)},
        {"__strcpy_chk",  reinterpret_cast<void*>(&shim_strcpy_chk)},
        {"strncpy",       reinterpret_cast<void*>(&shim_strncpy)},
        {"snprintf",      reinterpret_cast<void*>(&shim_snprintf)},
        {"vsnprintf",     reinterpret_cast<void*>(&shim_vsnprintf)},
        {"__snprintf_chk",reinterpret_cast<void*>(&shim_snprintf_chk)},
        {"puts",          reinterpret_cast<void*>(&shim_puts)},
        {"getenv",        reinterpret_cast<void*>(&shim_getenv)},
        {"strtol",        reinterpret_cast<void*>(&shim_strtol)},
        {"strtod",        reinterpret_cast<void*>(&shim_strtod)},
        {"rand",          reinterpret_cast<void*>(&shim_rand)},
        {"srand",         reinterpret_cast<void*>(&shim_srand)},
        // File I/O
        {"fopen",  reinterpret_cast<void*>(&shim_fopen)},
        {"fclose", reinterpret_cast<void*>(&shim_fclose)},
        {"fread",  reinterpret_cast<void*>(&shim_fread)},
        {"fwrite", reinterpret_cast<void*>(&shim_fwrite)},
        {"fseek",  reinterpret_cast<void*>(&shim_fseek)},
        {"ftell",  reinterpret_cast<void*>(&shim_ftell)},
        // Math
        {"sin",   reinterpret_cast<void*>(&shim_sin)},
        {"cos",   reinterpret_cast<void*>(&shim_cos)},
        {"tan",   reinterpret_cast<void*>(&shim_tan)},
        {"sqrt",  reinterpret_cast<void*>(&shim_sqrt)},
        {"pow",   reinterpret_cast<void*>(&shim_pow)},
        {"floor", reinterpret_cast<void*>(&shim_floor)},
        {"ceil",  reinterpret_cast<void*>(&shim_ceil)},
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
        // C++ ABI & Stack Guard
        {"__cxa_finalize",    reinterpret_cast<void*>(&shim_cxa_finalize)},
        {"__cxa_atexit",      reinterpret_cast<void*>(&shim_cxa_atexit)},
        {"__register_atfork", reinterpret_cast<void*>(&shim_register_atfork)},
        {"__stack_chk_fail",  reinterpret_cast<void*>(&shim_stack_chk_fail)},
        {"__stack_chk_guard", reinterpret_cast<void*>(&g_stack_chk_guard)}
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
