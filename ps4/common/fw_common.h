// Constants and tiny helpers shared by the fefwps4 programs (probe, boot).
#pragma once
#include <stdint.h>
#include <stddef.h>

constexpr uint64_t KIB = 1024ull;
constexpr uint64_t MIB = 1024ull * KIB;
constexpr uint64_t GIB = 1024ull * MIB;

// Sony kernel protection constants (the OpenOrbis headers do not name them).
constexpr int FW_PROT_CPU_RW = 0x03;      // SCE_KERNEL_PROT_CPU_READ|WRITE
constexpr int FW_PROT_GPU_RW = 0x30;      // SCE_KERNEL_PROT_GPU_READ|WRITE
constexpr int FW_PROT_CPU_GPU_RW = 0x33;
constexpr uint64_t FW_DMEM_ALIGN = 64 * KIB;

#define HEX(x) ((unsigned)(x))     // for "%08x" return codes

// Direct memory (sysmem.cpp)
uint64_t dm_total();                 // sceKernelGetDirectMemorySize
uint64_t dm_available_largest();     // largest free direct-memory block in bytes (0 on error)
