// Shared constants and helpers for the fefwps4 probe (Gate B).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string>
#include "fw_common.h"


// Sony kernel protection / mapping constants (the OpenOrbis headers do not name them).
constexpr int FW_MAP_FIXED = 0x10;        // SCE_KERNEL_MAP_FIXED (== FreeBSD MAP_FIXED)
constexpr int FW_MAP_NO_OVERWRITE = 0x80; // SCE_KERNEL_MAP_NO_OVERWRITE: fail instead of replacing an existing mapping
constexpr int FW_BSD_MAP_PRIVATE = 0x2;   // FreeBSD values, for sceKernelMmap
constexpr int FW_BSD_MAP_ANON = 0x1000;
constexpr int FW_MTYPE_WB_ONION = 0;      // SCE_KERNEL_WB_ONION

// "123456789 B (117.74 MiB)"
std::string fw_sz(uint64_t bytes);
#define SZ(x) fw_sz((uint64_t)(x)).c_str()

// Direct memory helpers (test_memory.cpp)
struct Dm { int64_t off = 0; void* addr = nullptr; size_t len = 0; };
int dm_alloc_map(size_t len, size_t align, Dm& out, int* rc_alloc, int* rc_map);   // 0 on success
void dm_free(Dm& d);
uint64_t flex_available();

// Tests, run in this order by main.cpp
void test_system();
void test_io();
void test_memory();
void test_fixed();
void test_threads();
void test_timing();
void test_audio();
void test_gpu();
void test_signals();

// runner.cpp
void run_test(const char* name, void (*fn)(), int timeout_seconds);
const char* runner_current();
