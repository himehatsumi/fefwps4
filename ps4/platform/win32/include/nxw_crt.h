// Force-included (-include) into every runtime C++ TU: the MSVC CRT and language names the runtime uses that FreeBSD's libc lacks.
// Plain inline functions and macros only (the Win32 API itself is in windows.h).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wchar.h>
#include <wctype.h>
#include <time.h>
#include <errno.h>
#include <stdarg.h>

// __try/__except: no structured exceptions here. The guarded body simply runs (a fault is not caught); see the manifest note on the
// three upstream files that use it. __except(filter) { handler } becomes `else { handler }`.
#define __try if (true)
#define __except(x) else
#define __finally if (true)

typedef int errno_t;
static inline int _stricmp(const char* a, const char* b) { return strcasecmp(a, b); }
static inline int _strnicmp(const char* a, const char* b, size_t n) { return strncasecmp(a, b, n); }
static inline int _wcsicmp(const wchar_t* a, const wchar_t* b) {
    for (;; a++, b++) {
        const wint_t x = towlower((wint_t)*a), y = towlower((wint_t)*b);
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
}
#ifdef __cplusplus
// std::filesystem::path::c_str() is a char* (UTF-8) on POSIX: ASCII-only comparison against a wide literal
static inline int _wcsicmp(const char* a, const wchar_t* b) {
    for (;; a++, b++) {
        const wint_t x = towlower((wint_t)(unsigned char)*a), y = towlower((wint_t)*b);
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
}
#endif
static inline unsigned long long _strtoui64(const char* s, char** e, int base) { return strtoull(s, e, base); }
static inline long long _strtoi64(const char* s, char** e, int base) { return strtoll(s, e, base); }
static inline char* _strdup(const char* s) { return strdup(s); }
static inline int _fseeki64(FILE* f, long long off, int whence) { return fseeko(f, (off_t)off, whence); }
static inline long long _ftelli64(FILE* f) { return ftello(f); }
static inline errno_t strcpy_s(char* d, size_t n, const char* s) {
    if (!d || !n) return EINVAL;
    if (!s) { d[0] = 0; return EINVAL; }
    const size_t l = strlen(s);
    if (l >= n) { d[0] = 0; return ERANGE; }
    memcpy(d, s, l + 1);
    return 0;
}
static inline errno_t strncpy_s(char* d, size_t n, const char* s, size_t cnt) {
    if (!d || !n) return EINVAL;
    size_t l = s ? strnlen(s, cnt) : 0;
    if (l >= n) { d[0] = 0; return ERANGE; }
    if (l) memcpy(d, s, l);
    d[l] = 0;
    return 0;
}
static inline errno_t strcat_s(char* d, size_t n, const char* s) {
    const size_t dl = strnlen(d, n);
    return dl >= n ? EINVAL : strcpy_s(d + dl, n - dl, s);
}
static inline int sprintf_s(char* d, size_t n, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int r = vsnprintf(d, n, fmt, ap);
    va_end(ap);
    return r;
}
static inline int vsprintf_s(char* d, size_t n, const char* fmt, va_list ap) { return vsnprintf(d, n, fmt, ap); }
static inline int _snprintf(char* d, size_t n, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int r = vsnprintf(d, n, fmt, ap);
    va_end(ap);
    return r;
}
static inline int _vsnprintf(char* d, size_t n, const char* fmt, va_list ap) { return vsnprintf(d, n, fmt, ap); }
static inline errno_t localtime_s(struct tm* out, const time_t* t) { return localtime_r(t, out) ? 0 : EINVAL; }
static inline errno_t gmtime_s(struct tm* out, const time_t* t) { return gmtime_r(t, out) ? 0 : EINVAL; }
static inline void* _aligned_malloc(size_t n, size_t al) {
    void* p = nullptr;
    return posix_memalign(&p, al < sizeof(void*) ? sizeof(void*) : al, n) == 0 ? p : nullptr;
}
static inline void _aligned_free(void* p) { free(p); }
// _wfopen: wide path/mode to UTF-8 (wchar_t is 32 bit here)
FILE* nxw_wfopen(const wchar_t* path, const wchar_t* mode);
static inline FILE* _wfopen(const wchar_t* path, const wchar_t* mode) { return nxw_wfopen(path, mode); }
#ifdef __cplusplus
// path.c_str() is UTF-8 char* here; the mode is still a wide literal (ASCII)
static inline FILE* _wfopen(const char* path, const wchar_t* mode) {
    char m[16];
    size_t i = 0;
    for (; mode[i] && i < sizeof m - 1; i++) m[i] = (char)mode[i];
    m[i] = 0;
    return fopen(path, m);
}
#endif
static inline errno_t _wfopen_s(FILE** f, const wchar_t* path, const wchar_t* mode) {
    *f = nxw_wfopen(path, mode);
    return *f ? 0 : errno;
}
static inline errno_t fopen_s(FILE** f, const char* path, const char* mode) {
    *f = fopen(path, mode);
    return *f ? 0 : errno;
}
typedef void (*_purecall_handler)(void);
typedef void (*_invalid_parameter_handler)(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t);
static inline _purecall_handler _set_purecall_handler(_purecall_handler h) { (void)h; return nullptr; }
static inline _invalid_parameter_handler _set_invalid_parameter_handler(_invalid_parameter_handler h) { (void)h; return nullptr; }
