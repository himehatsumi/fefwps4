// Every host C++ throw, with its call stack, to /data/fefwps4/throw.log (the link wraps __cxa_throw: --wrap=__cxa_throw).
// The runtime catches many exceptions and turns them into error results or aborts, so the throw site is otherwise lost.
// Addresses are written as offsets from __text_start; llvm-symbolizer --obj=out/ps4build/fefwps4.elf (with __text_start added) names them.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <atomic>
#include <exception>
#include <typeinfo>
#include <unwind.h>

extern "C" char __text_start[];
extern "C" [[noreturn]] void __real___cxa_throw(void* obj, std::type_info* ti, void (*dtor)(void*));

namespace {
constexpr int kMaxThrows = 64;      // the log stays small if something throws in a loop
constexpr int kMaxFrames = 32;
std::atomic<int> g_throws{0};

struct Trace {
    uintptr_t pc[kMaxFrames];
    int n = 0;
};
_Unwind_Reason_Code collect(struct _Unwind_Context* ctx, void* arg) {
    Trace* t = static_cast<Trace*>(arg);
    if (t->n >= kMaxFrames) return _URC_END_OF_STACK;
    t->pc[t->n++] = _Unwind_GetIP(ctx);
    return _URC_NO_REASON;
}

// std exception classes derive from std::exception alone, at offset 0: what() is safe to call for them.
bool is_std_exception(const char* mangled) {
    if (strncmp(mangled, "NSt3__1", 7) != 0 && strncmp(mangled, "St", 2) != 0) return false;
    return strstr(mangled, "error") || strstr(mangled, "exception") || strstr(mangled, "bad_");
}
}  // namespace

extern "C" [[noreturn]] void __wrap___cxa_throw(void* obj, std::type_info* ti, void (*dtor)(void*)) {
    const int k = g_throws.fetch_add(1, std::memory_order_relaxed);
    if (k < kMaxThrows) {
        Trace t;
        _Unwind_Backtrace(collect, &t);
        if (FILE* f = fopen("/data/fefwps4/throw.log", k == 0 ? "w" : "a")) {
            const char* name = ti ? ti->name() : "?";
            fprintf(f, "throw #%d: type %s", k, name);
            if (ti && is_std_exception(name)) fprintf(f, ": %s", static_cast<const std::exception*>(obj)->what());
            fprintf(f, "\n  text_start %p\n", (void*)__text_start);
            for (int i = 0; i < t.n; i++)
                fprintf(f, "  #%d 0x%llx\n", i, (unsigned long long)(t.pc[i] - (uintptr_t)__text_start));
            fclose(f);
        }
    }
    __real___cxa_throw(obj, ti, dtor);
}
