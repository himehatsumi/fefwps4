// 4-byte wchar_t versions of musl's wide-character functions.
//
// OpenOrbis built its musl libc with a 2-byte wchar_t (the PS4's own ABI; its C wchar.h says `typedef unsigned short wchar_t`), but
// C++ on our x86_64-pc-freebsd12 target, and OpenOrbis' prebuilt libc++.a, use the built-in 4-byte wchar_t. Every wide-string copy,
// fill, length or conversion that libc++ or the runtime did through musl moved half the data (seen on the console: std::wstring growth
// kept only half the old characters, libc++ path conversions then failed with "locale not supported").
//
// These definitions take the place of musl's for every wide function referenced from outside libc (llvm-nm over the runtime, the app
// and libc++.a), so the linker never pulls musl's 2-byte versions. Multibyte text is always UTF-8 (the console has no other locale).
// This file is C++ and includes no <wchar.h>/<cwchar>: in C that header would redefine wchar_t as 2 bytes.
#include <cerrno>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

static_assert(sizeof(wchar_t) == 4, "this file must be built with the 4-byte wchar_t");

typedef unsigned wint;
constexpr wint kWEOF = 0xffffffffu;

struct MbState {                  // musl's mbstate_t is two unsigned words; word 0 == 0 means the initial state (musl's mbsinit)
    unsigned w0, w1;
};
MbState g_mbrtowc_state, g_mbrlen_state, g_mbsrtowcs_state, g_wcsrtombs_state;

bool valid_cp(uint32_t c) { return c <= 0x10FFFF && (c & 0xFFFFF800u) != 0xD800u; }

// UTF-8 encode: bytes written (1..4), or 0 for a value that is not a Unicode scalar.
size_t put_utf8(char* o, uint32_t c) {
    if (!valid_cp(c)) return 0;
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | (c >> 6)); o[1] = (char)(0x80 | (c & 0x3F)); return 2; }
    if (c < 0x10000) {
        o[0] = (char)(0xE0 | (c >> 12)); o[1] = (char)(0x80 | ((c >> 6) & 0x3F)); o[2] = (char)(0x80 | (c & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | (c >> 18)); o[1] = (char)(0x80 | ((c >> 12) & 0x3F)); o[2] = (char)(0x80 | ((c >> 6) & 0x3F));
    o[3] = (char)(0x80 | (c & 0x3F));
    return 4;
}

// The pending part of a sequence lives in w0: bit 31 set, bits 21..22 bytes still needed, bits 24..25 total length, 0..20 the value.
size_t mbrtowc_impl(wchar_t* pwc, const char* s, size_t n, MbState* st) {
    if (!s) { st->w0 = st->w1 = 0; return 0; }
    if (n == 0) return (size_t)-2;
    uint32_t c;
    unsigned need, total;
    size_t i = 0;
    if (st->w0) {
        c = st->w0 & 0x1FFFFF;
        need = (st->w0 >> 21) & 3;
        total = (st->w0 >> 24) & 7;
    } else {
        const unsigned char b = (unsigned char)s[0];
        i = 1;
        if (b < 0x80) {
            if (pwc) *pwc = (wchar_t)b;
            return b ? 1 : 0;
        }
        if (b >= 0xC2 && b <= 0xDF) { c = b & 0x1F; need = 1; }
        else if (b >= 0xE0 && b <= 0xEF) { c = b & 0x0F; need = 2; }
        else if (b >= 0xF0 && b <= 0xF4) { c = b & 0x07; need = 3; }
        else { errno = EILSEQ; return (size_t)-1; }
        total = need + 1;
    }
    for (; need && i < n; i++, need--) {
        const unsigned char b = (unsigned char)s[i];
        if ((b & 0xC0) != 0x80) { st->w0 = st->w1 = 0; errno = EILSEQ; return (size_t)-1; }
        c = (c << 6) | (b & 0x3F);
    }
    if (need) {
        st->w0 = 0x80000000u | (total << 24) | (need << 21) | (c & 0x1FFFFF);
        return (size_t)-2;
    }
    st->w0 = st->w1 = 0;
    const uint32_t min = total == 2 ? 0x80 : total == 3 ? 0x800 : 0x10000;
    if (c < min || !valid_cp(c)) { errno = EILSEQ; return (size_t)-1; }
    if (pwc) *pwc = (wchar_t)c;
    return c ? i : 0;
}

// Wide -> narrow prefix of a number for the strto* functions: ASCII only (a number has no other characters). Returns the narrow copy.
char* narrow_number(const wchar_t* s, char* small, size_t small_n) {
    size_t n = 0;
    while (s[n] && (uint32_t)s[n] < 0x80) n++;
    char* b = n < small_n ? small : (char*)malloc(n + 1);
    if (!b) return nullptr;
    for (size_t i = 0; i < n; i++) b[i] = (char)s[i];
    b[n] = 0;
    return b;
}

template <class T, class F>
T wcsto_number(const wchar_t* s, wchar_t** end, F conv) {
    char small[128];
    char* b = narrow_number(s, small, sizeof small);
    if (!b) { if (end) *end = (wchar_t*)s; errno = ENOMEM; return 0; }
    char* e = b;
    const T v = conv(b, &e);
    if (end) *end = (wchar_t*)s + (e - b);
    if (b != small) free(b);
    return v;
}

}  // namespace

extern "C" {

// ---- memory and strings --------------------------------------------------------------------------------------------------------------
size_t wcslen(const wchar_t* s) {
    const wchar_t* p = s;
    while (*p) p++;
    return (size_t)(p - s);
}
size_t wcsnlen(const wchar_t* s, size_t n) {
    size_t i = 0;
    while (i < n && s[i]) i++;
    return i;
}
wchar_t* wmemcpy(wchar_t* d, const wchar_t* s, size_t n) { return (wchar_t*)memcpy(d, s, n * sizeof(wchar_t)); }
wchar_t* wmemmove(wchar_t* d, const wchar_t* s, size_t n) { return (wchar_t*)memmove(d, s, n * sizeof(wchar_t)); }
wchar_t* wmemset(wchar_t* d, wchar_t c, size_t n) {
    for (size_t i = 0; i < n; i++) d[i] = c;
    return d;
}
int wmemcmp(const wchar_t* a, const wchar_t* b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}
wchar_t* wmemchr(const wchar_t* s, wchar_t c, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (s[i] == c) return (wchar_t*)(s + i);
    return nullptr;
}
wchar_t* wcscpy(wchar_t* d, const wchar_t* s) {
    wchar_t* r = d;
    while ((*d++ = *s++)) {}
    return r;
}
wchar_t* wcsncpy(wchar_t* d, const wchar_t* s, size_t n) {
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}
wchar_t* wcschr(const wchar_t* s, wchar_t c) {
    for (;; s++) {
        if (*s == c) return (wchar_t*)s;
        if (!*s) return nullptr;
    }
}
wchar_t* wcsrchr(const wchar_t* s, wchar_t c) {
    const wchar_t* r = nullptr;
    for (;; s++) {
        if (*s == c) r = s;
        if (!*s) return (wchar_t*)r;
    }
}
int wcscmp(const wchar_t* a, const wchar_t* b) {
    for (; *a && *a == *b; a++, b++) {}
    return *a == *b ? 0 : (*a < *b ? -1 : 1);
}
int wcsncmp(const wchar_t* a, const wchar_t* b, size_t n) {
    for (; n && *a && *a == *b; a++, b++, n--) {}
    if (!n) return 0;
    return *a == *b ? 0 : (*a < *b ? -1 : 1);
}

// Collation: the console has only the C/UTF-8 locale, where collation is code-point order.
int wcscoll(const wchar_t* a, const wchar_t* b) { return wcscmp(a, b); }
int wcscoll_l(const wchar_t* a, const wchar_t* b, locale_t) { return wcscmp(a, b); }
size_t wcsxfrm(wchar_t* d, const wchar_t* s, size_t n) {
    const size_t len = wcslen(s);
    if (len < n) wmemcpy(d, s, len + 1);
    else if (n) { wmemcpy(d, s, n - 1); d[n - 1] = 0; }
    return len;
}
size_t wcsxfrm_l(wchar_t* d, const wchar_t* s, size_t n, locale_t) { return wcsxfrm(d, s, n); }

// ---- single characters ---------------------------------------------------------------------------------------------------------------
wint btowc(int c) { return c >= 0 && c < 0x80 ? (wint)c : kWEOF; }
int wctob(wint c) { return c < 0x80 ? (int)c : EOF; }

size_t mbrtowc(wchar_t* pwc, const char* s, size_t n, mbstate_t* st) {
    return mbrtowc_impl(pwc, s, n, st ? (MbState*)st : &g_mbrtowc_state);
}
size_t mbrlen(const char* s, size_t n, mbstate_t* st) { return mbrtowc_impl(nullptr, s, n, st ? (MbState*)st : &g_mbrlen_state); }
int mbtowc(wchar_t* pwc, const char* s, size_t n) {
    if (!s) return 0;
    MbState st{0, 0};
    const size_t r = mbrtowc_impl(pwc, s, n, &st);
    if (r == (size_t)-2) { errno = EILSEQ; return -1; }
    return (int)r;
}
size_t wcrtomb(char* s, wchar_t wc, mbstate_t*) {
    if (!s) return 1;
    const size_t n = put_utf8(s, (uint32_t)wc);
    if (!n) { errno = EILSEQ; return (size_t)-1; }
    return n;
}
int wctomb(char* s, wchar_t wc) {
    if (!s) return 0;
    const size_t n = wcrtomb(s, wc, nullptr);
    return n == (size_t)-1 ? -1 : (int)n;
}

// ---- strings: narrow <-> wide --------------------------------------------------------------------------------------------------------
size_t mbsnrtowcs(wchar_t* dst, const char** src, size_t nms, size_t len, mbstate_t* stp) {
    MbState* st = stp ? (MbState*)stp : &g_mbsrtowcs_state;
    const char* s = *src;
    size_t count = 0;
    while (nms > 0 && (!dst || count < len)) {
        wchar_t wc;
        const size_t r = mbrtowc_impl(&wc, s, nms, st);
        if (r == (size_t)-1) {
            if (dst) *src = s;
            return (size_t)-1;
        }
        if (r == (size_t)-2) { s += nms; nms = 0; break; }       // incomplete at the end of the input: kept in the state
        if (r == 0) {                                             // the terminating NUL
            if (dst) { dst[count] = 0; *src = nullptr; }
            return count;
        }
        if (dst) dst[count] = wc;
        count++;
        s += r;
        nms -= r;
    }
    if (dst) *src = s;
    return count;
}
size_t mbsrtowcs(wchar_t* dst, const char** src, size_t len, mbstate_t* st) {
    return mbsnrtowcs(dst, src, (size_t)-1, len, st ? st : (mbstate_t*)&g_mbsrtowcs_state);
}
size_t mbstowcs(wchar_t* dst, const char* src, size_t len) {
    MbState st{0, 0};
    const char* s = src;
    return mbsnrtowcs(dst, &s, (size_t)-1, len, (mbstate_t*)&st);
}

size_t wcsnrtombs(char* dst, const wchar_t** src, size_t nwc, size_t len, mbstate_t*) {
    const wchar_t* s = *src;
    size_t count = 0;
    char buf[4];
    for (; nwc > 0; s++, nwc--) {
        const uint32_t c = (uint32_t)*s;
        if (!c) {
            if (dst) {
                if (count >= len) break;
                dst[count] = 0;
                *src = nullptr;
            }
            return count;
        }
        const size_t n = put_utf8(buf, c);
        if (!n) {
            if (dst) *src = s;
            errno = EILSEQ;
            return (size_t)-1;
        }
        if (dst) {
            if (count + n > len) break;
            memcpy(dst + count, buf, n);
        }
        count += n;
    }
    if (dst) *src = s;
    return count;
}
size_t wcsrtombs(char* dst, const wchar_t** src, size_t len, mbstate_t* st) { return wcsnrtombs(dst, src, (size_t)-1, len, st); }
size_t wcstombs(char* dst, const wchar_t* src, size_t len) {
    const wchar_t* s = src;
    return wcsnrtombs(dst, &s, (size_t)-1, len, nullptr);
}

// ---- numbers -------------------------------------------------------------------------------------------------------------------------
long wcstol(const wchar_t* s, wchar_t** e, int base) {
    return wcsto_number<long>(s, e, [base](const char* b, char** x) { return strtol(b, x, base); });
}
unsigned long wcstoul(const wchar_t* s, wchar_t** e, int base) {
    return wcsto_number<unsigned long>(s, e, [base](const char* b, char** x) { return strtoul(b, x, base); });
}
long long wcstoll(const wchar_t* s, wchar_t** e, int base) {
    return wcsto_number<long long>(s, e, [base](const char* b, char** x) { return strtoll(b, x, base); });
}
unsigned long long wcstoull(const wchar_t* s, wchar_t** e, int base) {
    return wcsto_number<unsigned long long>(s, e, [base](const char* b, char** x) { return strtoull(b, x, base); });
}
intmax_t wcstoimax(const wchar_t* s, wchar_t** e, int base) { return (intmax_t)wcstoll(s, e, base); }
uintmax_t wcstoumax(const wchar_t* s, wchar_t** e, int base) { return (uintmax_t)wcstoull(s, e, base); }
float wcstof(const wchar_t* s, wchar_t** e) {
    return wcsto_number<float>(s, e, [](const char* b, char** x) { return strtof(b, x); });
}
double wcstod(const wchar_t* s, wchar_t** e) {
    return wcsto_number<double>(s, e, [](const char* b, char** x) { return strtod(b, x); });
}
long double wcstold(const wchar_t* s, wchar_t** e) {
    return wcsto_number<long double>(s, e, [](const char* b, char** x) { return strtold(b, x); });
}

// ---- formatting ----------------------------------------------------------------------------------------------------------------------
// The callers format numbers and ASCII text (libc++ to_wstring, upstream's save-file names): the format is narrowed, formatted by
// vsnprintf and widened. %ls / %lc arguments are not supported here (they would go through musl's 2-byte reading): refused.
int vswprintf(wchar_t* out, size_t n, const wchar_t* fmt, va_list ap) {
    char nf[512];
    size_t i = 0;
    for (; fmt[i]; i++) {
        if (i + 1 >= sizeof nf || (uint32_t)fmt[i] >= 0x80) { errno = EINVAL; return -1; }
        nf[i] = (char)fmt[i];
        if (fmt[i] == L'l' && i > 0 && (fmt[i + 1] == L's' || fmt[i + 1] == L'c')) { errno = EINVAL; return -1; }
    }
    nf[i] = 0;
    va_list aq;
    va_copy(aq, ap);
    const int len = vsnprintf(nullptr, 0, nf, aq);
    va_end(aq);
    if (len < 0) return -1;
    char small[512];
    char* b = (size_t)len < sizeof small ? small : (char*)malloc((size_t)len + 1);
    if (!b) { errno = ENOMEM; return -1; }
    vsnprintf(b, (size_t)len + 1, nf, ap);
    // widen as UTF-8 (string arguments may hold it)
    MbState st{0, 0};
    const char* s = b;
    size_t w = 0;
    bool fits = true;
    while (*s) {
        wchar_t wc;
        size_t r = mbrtowc_impl(&wc, s, strlen(s), &st);
        if (r == (size_t)-1 || r == (size_t)-2) { wc = 0xFFFD; r = 1; st = MbState{0, 0}; }
        if (w + 1 >= n) { fits = false; break; }
        out[w++] = wc;
        s += r;
    }
    if (n) out[w < n ? w : n - 1] = 0;
    if (b != small) free(b);
    if (!fits) { errno = EOVERFLOW; return -1; }
    return (int)w;
}
int swprintf(wchar_t* out, size_t n, const wchar_t* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int r = vswprintf(out, n, fmt, ap);
    va_end(ap);
    return r;
}

}  // extern "C"
