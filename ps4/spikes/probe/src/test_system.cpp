// system: SDK/firmware version, CPU count, CPU mode, TSC frequency, CPUID feature flags.
#include "common.h"
#include "log.h"
#include <stdio.h>
#include <string.h>
#include <orbis/libkernel.h>

extern "C" int sysctlbyname(const char*, void*, size_t*, const void*, size_t);   // exported by libkernel

static void cpuid(uint32_t leaf, uint32_t sub, uint32_t r[4]) {
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(sub));
}

static void sysctl_dump(const char* name) {
    unsigned char buf[64];
    size_t len = sizeof buf;
    memset(buf, 0, sizeof buf);
    int rc = sysctlbyname(name, buf, &len, nullptr, 0);
    char hex[160]; int p = 0;
    for (size_t i = 0; i < len && i < 16; i++) p += snprintf(hex + p, sizeof hex - p, "%02x", buf[i]);
    hex[p] = 0;
    if (rc == 0 && len == 4) { uint32_t v; memcpy(&v, buf, 4); logf("sysctl %s rc=0x%08x len=%zu value=0x%08x (%u)", name, HEX(rc), len, v, v); }
    else logf("sysctl %s rc=0x%08x len=%zu bytes(LE)=%s", name, HEX(rc), len, hex);
}

void test_system() {
    sysctl_dump("kern.sdk_version");
    sysctl_dump("hw.ncpu");
    sysctl_dump("kern.smp.cpus");
    sysctl_dump("hw.physmem");
    sysctl_dump("hw.pagesize");

    OrbisKernelSwVersion sw;
    memset(&sw, 0, sizeof sw);
    sw.Size = sizeof sw;
    int rc = sceKernelGetSystemSwVersion(&sw);
    logf("sceKernelGetSystemSwVersion rc=0x%08x string='%.28s' version=0x%08x", HEX(rc), sw.VersionString, sw.Version);

    int sdk = 0;
    rc = ((int (*)(int*))&sceKernelGetCompiledSdkVersion)(&sdk);
    logf("sceKernelGetCompiledSdkVersion rc=0x%08x sdk=0x%08x", HEX(rc), HEX(sdk));

    rc = sceKernelGetCpumode();
    logf("sceKernelGetCpumode -> 0x%08x (%d)", HEX(rc), rc);
    logf("sceKernelGetCurrentCpu -> %d", sceKernelGetCurrentCpu());
    logf("sceKernelGetTscFrequency -> %llu Hz (%.3f MHz)", (unsigned long long)sceKernelGetTscFrequency(),
         (double)sceKernelGetTscFrequency() / 1e6);

    uint32_t r[4];
    cpuid(0, 0, r);
    char vendor[13]; memcpy(vendor, &r[1], 4); memcpy(vendor + 4, &r[3], 4); memcpy(vendor + 8, &r[2], 4); vendor[12] = 0;
    uint32_t maxleaf = r[0];
    char brand[49] = {0};
    for (uint32_t i = 0; i < 3; i++) { cpuid(0x80000002 + i, 0, r); memcpy(brand + 16 * i, r, 16); }
    logf("cpuid vendor='%s' maxleaf=%u brand='%s'", vendor, maxleaf, brand);

    cpuid(1, 0, r);
    uint32_t ecx = r[2];
    uint32_t b7 = 0;
    if (maxleaf >= 7) { cpuid(7, 0, r); b7 = r[1]; }
    uint32_t xcr0 = 0;
    if (ecx & (1u << 27)) { uint32_t lo, hi; __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0)); xcr0 = lo; }
    logf("cpuid.1.ecx=0x%08x cpuid.7.ebx=0x%08x xcr0=0x%08x (OS saves AVX state: %s)", ecx, b7, xcr0, (xcr0 & 6) == 6 ? "yes" : "no");
    auto flag = [](const char* n, bool v) { logf("  cpu %-7s %s", n, v ? "YES" : "no"); };
    flag("SSE4.2", ecx & (1u << 20));
    flag("POPCNT", ecx & (1u << 23));
    flag("AVX", ecx & (1u << 28));
    flag("AVX2", b7 & (1u << 5));
    flag("FMA", ecx & (1u << 12));
    flag("F16C", ecx & (1u << 29));
    flag("BMI1", b7 & (1u << 3));
    flag("BMI2", b7 & (1u << 8));
    flag("CX16", ecx & (1u << 13));
    flag("MOVBE", ecx & (1u << 22));
}
