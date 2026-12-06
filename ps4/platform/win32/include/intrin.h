// MSVC <intrin.h> on clang/x86-64: the SSE/AVX headers, __cpuid/__rdtsc via clang's own headers, and the MSVC names the runtime uses.
#pragma once
#include <x86intrin.h>
#include <cpuid.h>
#include <stdint.h>
#include <stdlib.h>
#undef __cpuid     // clang's <cpuid.h> macro has another signature than MSVC's function; __cpuidex is already MSVC-shaped there
static inline void __cpuid(int info[4], int leaf) { __cpuid_count(leaf, 0, info[0], info[1], info[2], info[3]); }
static inline unsigned char _BitScanForward(unsigned long* idx, unsigned long mask) {
    if (!mask) return 0;
    *idx = (unsigned long)__builtin_ctz((unsigned)mask);
    return 1;
}
static inline unsigned char _BitScanReverse(unsigned long* idx, unsigned long mask) {
    if (!mask) return 0;
    *idx = 31ul - (unsigned long)__builtin_clz((unsigned)mask);
    return 1;
}
static inline unsigned char _BitScanForward64(unsigned long* idx, unsigned long long mask) {
    if (!mask) return 0;
    *idx = (unsigned long)__builtin_ctzll(mask);
    return 1;
}
static inline unsigned char _BitScanReverse64(unsigned long* idx, unsigned long long mask) {
    if (!mask) return 0;
    *idx = 63ul - (unsigned long)__builtin_clzll(mask);
    return 1;
}
#define __debugbreak() __builtin_debugtrap()
#define _ReadWriteBarrier() __atomic_signal_fence(__ATOMIC_SEQ_CST)
#define _byteswap_ulong(x) __builtin_bswap32(x)
#define _byteswap_uint64(x) __builtin_bswap64(x)
#define _byteswap_ushort(x) __builtin_bswap16(x)
