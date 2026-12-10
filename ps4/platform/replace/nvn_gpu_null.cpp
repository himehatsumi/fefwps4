// be::gpu without a GPU, for the headless console build until a real back end exists. Replaces: runtime/src/gfx/nvn/nvn_gpu_stub.cpp.
//
// Upstream's stub (a unit-test stand-in) drops every submitted command list. A game that waits on what its GPU writes into memory then
// waits forever: report values and counters (the console's GPU writes {value, timestamp} into a buffer the CPU polls), event signals,
// buffer fills and copies. The second console run after the clock fix showed exactly that kind of stall: black screen, the main thread
// busy in its loop, audio voices no longer updated, no frame ever counted. So submit() walks each list on the CPU and performs the effects
// the CPU can see, the way the Vulkan replay does (nvn_replay.cpp): ReportCounter / ReportValue, SignalEvent, FenceSync, ClearBuffer,
// CopyBufferToBuffer, UpdateUniformBuffer, CallCommands. Draws, dispatches and texture work are skipped. Guest pools are host memory at
// their GPU address (nvn_core.h host_ptr), so the writes go straight into the game's memory, as on the console's unified memory.
//
// present() counts a frame for the freeze watchdog and paces the caller to 60 Hz (the console's display), and every 10 s a log line says
// what the lists held, so a log shows whether the game relies on any of it.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

#include "nvn_gpu.h"
#include "nxrt/diag.h"
#include "nxrt/log.h"

namespace nxrt::nvn::be {
// Destructors of host objects that own GPU resources (as in nvn_gpu_stub.cpp).
Texture::~Texture() { lifetime_texture_freed(this); }
MemoryPool::~MemoryPool() { lifetime_pool_freed(this); }
}  // namespace nxrt::nvn::be

namespace nxrt::nvn::be::gpu {
namespace {

constexpr const char* kTag = "nvn.null";

std::atomic<uint64_t> g_serial{0};
std::mutex g_mu;   // one list walk at a time (lists from several queues may be submitted concurrently)

struct Stats {
    uint64_t submits = 0, lists = 0, records = 0, draws = 0, dispatches = 0;
    uint64_t counters = 0, values = 0, events = 0, fences = 0, fills = 0, copies = 0, ubo = 0, calls = 0;
    uint64_t no_pool = 0, virtual_pool = 0, presents = 0;
} g_st, g_last;
uint64_t g_last_log_ns = 0;

uint64_t now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// The host bytes behind [addr, addr + size) of one pool; null when the range is in no pool (counted) or in a virtual pool.
uint8_t* cpu_ptr(uint64_t addr, uint64_t size) {
    if (!addr) return nullptr;
    const PoolHit h = pool_lookup(addr);
    if (!h.pool) { g_st.no_pool++; return nullptr; }
    if (h.pool->is_virtual || !h.pool->base) { g_st.virtual_pool++; return nullptr; }
    if (h.offset > h.pool->size || size > h.pool->size - h.offset) { g_st.no_pool++; return nullptr; }
    return h.pool->base + h.offset;
}

void write_report(uint64_t addr, uint64_t counter) {
    struct { uint64_t counter, timestamp; } rep = {counter, timestamp_ns()};
    if (uint8_t* p = cpu_ptr(addr, sizeof rep)) std::memcpy(p, &rep, sizeof rep);
}

void run_list(const CmdList& l, uint64_t serial, int depth) {
    g_st.lists++;
    for (RecordReader r(l); r.next();) {
        g_st.records++;
        switch (r.op()) {
            case Op::DrawArrays: case Op::DrawElements: case Op::DrawIndirect: case Op::DrawTexture: case Op::DrawXfb: g_st.draws++; break;
            case Op::Dispatch: case Op::DispatchIndirect: g_st.dispatches++; break;
            case Op::ReportCounter: {
                const auto& p = r.payload<P_Counter>();
                g_st.counters++;
                // timestamps report counter 0; every other counter 1 (samples passed: visible; the replay's answer without a query)
                const bool stamp = p.type == NVN_COUNTER_TYPE_TIMESTAMP || p.type == NVN_COUNTER_TYPE_TIMESTAMP_TOP;
                write_report(p.address, stamp ? 0 : 1);
                break;
            }
            case Op::ReportValue: {
                const auto& p = r.payload<P_ReportValue>();
                g_st.values++;
                write_report(p.address, p.value);
                break;
            }
            case Op::SignalEvent: {
                const auto& p = r.payload<P_Event>();
                g_st.events++;
                Event* ev = p.event;
                if (!ev || !ev->pool || !ev->pool->base) break;
                uint8_t* mem = ev->pool->base + ev->offset;
                uint32_t v = p.value;
                if (p.mode != NVN_EVENT_SIGNAL_MODE_WRITE) {     // ADD
                    uint32_t base = 0;
                    std::memcpy(&base, mem, 4);
                    v = base + p.value;
                }
                ev->shadow.store(v);
                ev->shadow_valid.store(true);
                std::memcpy(mem, &v, 4);
                break;
            }
            case Op::FenceSync: {
                const auto& p = r.payload<P_Sync>();
                g_st.fences++;
                if (p.sync) { p.sync->serial.store(serial); p.sync->armed.store(true); }
                break;
            }
            case Op::ClearBuffer: {
                const auto& p = r.payload<P_ClearBuffer>();
                g_st.fills++;
                const uint64_t n = p.size & ~3ull;
                if (uint8_t* d = cpu_ptr(p.address, n)) {
                    for (uint64_t i = 0; i < n; i += 4) std::memcpy(d + i, &p.value, 4);
                }
                break;
            }
            case Op::CopyBufferToBuffer: {
                const auto& p = r.payload<P_CopyBufferToBuffer>();
                g_st.copies++;
                uint8_t* s = cpu_ptr(p.src, p.size);
                uint8_t* d = cpu_ptr(p.dst, p.size);
                if (s && d) std::memmove(d, s, static_cast<size_t>(p.size));
                break;
            }
            case Op::UpdateUniformBuffer: {
                const auto& p = r.payload<P_UpdateUniformBuffer>();
                g_st.ubo++;
                const uint64_t n = p.size & ~3ull;
                if (uint8_t* d = cpu_ptr(p.address + static_cast<uint64_t>(p.offset), n)) std::memcpy(d, r.blob<P_UpdateUniformBuffer>(), n);
                break;
            }
            case Op::CallCommands: {
                const auto& p = r.payload<P_CallCommands>();
                g_st.calls++;
                if (depth >= 8) break;
                const uint64_t* h = reinterpret_cast<const uint64_t*>(r.blob<P_CallCommands>());
                for (uint32_t i = 0; i < p.count; ++i)
                    if (Ref<CmdList> sub = handle_lookup(h[i])) run_list(*sub, serial, depth + 1);
                break;
            }
            default: break;
        }
    }
}

void maybe_log(uint64_t now) {
    if (!g_last_log_ns) g_last_log_ns = now;
    if (now - g_last_log_ns < 10'000'000'000ull) return;
    g_last_log_ns = now;
    const Stats& a = g_st;
    const Stats& b = g_last;
    NXLOG_I(kTag,
            "last 10 s: %llu presents, %llu submits, %llu lists, %llu records (%llu draws, %llu dispatches skipped); CPU-run: %llu counters, "
            "%llu values, %llu events, %llu fences, %llu fills, %llu copies, %llu ubo updates, %llu calls; addresses in no pool %llu, virtual %llu",
            (unsigned long long)(a.presents - b.presents), (unsigned long long)(a.submits - b.submits), (unsigned long long)(a.lists - b.lists),
            (unsigned long long)(a.records - b.records), (unsigned long long)(a.draws - b.draws), (unsigned long long)(a.dispatches - b.dispatches),
            (unsigned long long)(a.counters - b.counters), (unsigned long long)(a.values - b.values), (unsigned long long)(a.events - b.events),
            (unsigned long long)(a.fences - b.fences), (unsigned long long)(a.fills - b.fills), (unsigned long long)(a.copies - b.copies),
            (unsigned long long)(a.ubo - b.ubo), (unsigned long long)(a.calls - b.calls), (unsigned long long)(a.no_pool - b.no_pool),
            (unsigned long long)(a.virtual_pool - b.virtual_pool));
    g_last = g_st;
}

}  // namespace

bool active() { return false; }
bool debug_labels() { return false; }
uint64_t submit(const std::vector<Ref<CmdList>>& lists) {
    std::lock_guard<std::mutex> lk(g_mu);
    const uint64_t serial = g_serial.load() + 1;
    g_st.submits++;
    for (const Ref<CmdList>& l : lists)
        if (l) run_list(*l, serial, 0);
    g_serial.store(serial);          // the work is done before its serial is visible
    maybe_log(now_ns());
    return serial;
}
uint64_t flush() { return g_serial.load(); }
void finish() {}
uint64_t last_serial() { return g_serial.load(); }
bool wait_serial(uint64_t, uint64_t) { return true; }
bool serial_done(uint64_t) { return true; }
void present(Window*, int) {
    diag_frame_tick();               // the freeze watchdog counts presented frames
    // pace to the console's 60 Hz display: the game's loop would otherwise spin without a limiter
    static uint64_t next = 0;
    const uint64_t now = now_ns(), period = 16'666'667ull;
    if (next > now && next - now <= period) std::this_thread::sleep_for(std::chrono::nanoseconds(next - now));
    const uint64_t after = now_ns();
    next = (next > after && next - after <= period ? next : after) + period;
    std::lock_guard<std::mutex> lk(g_mu);
    g_st.presents++;
    maybe_log(after);
}
void destroy_texture_gpu(TexGpu*) {}
void destroy_pool_gpu(PoolGpu*) {}
void release_texture_gpu(Texture*) {}
void prefetch_pool(MemoryPool*) {}
void prewarm_program_shaders(const ShaderInfo* const*) {}
void program_bound(const ShaderInfo* const*) {}
void mark_texture_cpu_dirty(Texture*) {}
void texture_bound(Texture*) {}
void texture_registered(Texture*) {}
bool download_texture(Texture*) { return false; }
void cpu_will_read(uint64_t, uint64_t) {}
void set_window_modes(int, int) {}
uint64_t timestamp_ns() { return now_ns(); }
}  // namespace nxrt::nvn::be::gpu
namespace nxrt::nvn::be {
bool astc_bc1_active() { return false; }   // [gfx] astc_bc: no GPU, no BC1 choice (nvn_texdata.h)
}  // namespace nxrt::nvn::be
