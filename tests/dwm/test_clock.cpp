// Build on the host only. Replace QPC, GMU and kernel primitives with a
// deterministic clock. The code under test is included exactly as in engine.cpp.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {
using ULONG = uint32_t;
using UINT = uint32_t;
using LONG = int32_t;
using ULONGLONG = uint64_t;
using VOID = void;
using HANDLE = void *;
using KSPIN_LOCK = bool;
using KIRQL = unsigned;
enum NTSTATUS {
    STATUS_SUCCESS,
    STATUS_INVALID_PARAMETER,
    STATUS_DEVICE_NOT_READY,
    STATUS_NOT_SUPPORTED
};
struct LARGE_INTEGER {
    int64_t QuadPart;
};
struct DXGKARG_CALIBRATEGPUCLOCK {
    ULONGLONG GpuClockCounter, CpuClockCounter, GpuFrequency;
};
struct DXGKARG_SETSTABLEPOWERSTATE {
    bool Enabled;
};
struct DXGKARG_FORMATHISTORYBUFFER {
    UINT NumTimestamps;
};
struct Node {
    bool stopping, failed;
    struct { bool resetting; } scheduler;
    struct {
        UINT clockSamples;
    } trace;
};
Node &node(HANDLE n) { return *static_cast<Node *>(n); }
constexpr unsigned GMU = 0, KernelMode = 0, FALSE = 0;
bool map[] = {true}, blocked;
int64_t qpc;
ULONGLONG ticks;
ULONG rate = 19200000, reads;
unsigned mismatch;
ULONG rd(unsigned block, unsigned offset) {
    assert(map[GMU] && block == GMU && (offset == 0x204 || offset == 0x200));
    ++reads;
    if (offset == 0x200)
        return ULONG(ticks);
    if (mismatch && reads % 3 == 0) {
        --mismatch;
        return ULONG(ticks >> 32) + 1;
    }
    return ULONG(ticks >> 32);
}
LARGE_INTEGER KeQueryPerformanceCounter(LARGE_INTEGER *f) {
    if (f)
        f->QuadPart = 10000000;
    return {qpc++};
}
void KeDelayExecutionThread(unsigned, unsigned, LARGE_INTEGER *t) {
    qpc -= t->QuadPart;
    ticks += ULONGLONG(-t->QuadPart) * rate / 10000000;
}
void RtlZeroMemory(void *p, size_t n) { std::memset(p, 0, n); }
void KeInitializeSpinLock(bool *l) { *l = false; }
void KeAcquireSpinLock(bool *l, unsigned *irql) {
    assert(!*l);
    *l = true;
    *irql = 0;
}
void KeReleaseSpinLock(bool *l, unsigned irql) {
    assert(*l && !irql);
    *l = false;
}
void InterlockedExchange(volatile LONG *p, LONG state) { *p = state; }

#include "../../src/dwm/kmd/clock.inc"
} // namespace

int main() {
    Node n{};
    DXGKARG_CALIBRATEGPUCLOCK c{};
    initClock();
    assert(timing.hz == 19200000);
    ticks = (13ull << 32) | 7;
    mismatch = 1;
    auto prev = reads;
    assert(calibrate(&n, 0, 0, &c) == STATUS_SUCCESS && reads == prev + 6);
    assert(c.GpuClockCounter == ticks && c.GpuFrequency == rate && n.trace.clockSamples == 1);
    mismatch = 3;
    assert(calibrate(&n, 0, 0, &c) == STATUS_DEVICE_NOT_READY && !c.GpuFrequency);
    prev = reads;
    assert(calibrate(&n, 0, 1, &c) == STATUS_INVALID_PARAMETER);
    n.scheduler.resetting = true;
    assert(calibrate(&n, 0, 0, &c) == STATUS_DEVICE_NOT_READY && reads == prev);
    n.scheduler.resetting = false;
    n.stopping = true;
    assert(calibrate(&n, 0, 0, &c) == STATUS_DEVICE_NOT_READY);
    n.stopping = false;
    blocked = true;
    assert(calibrate(&n, 0, 0, &c) == STATUS_DEVICE_NOT_READY);
    blocked = false;
    DXGKARG_SETSTABLEPOWERSTATE p{true};
    stable(&n, &p);
    assert(timing.stable);
    p.Enabled = false;
    stable(&n, &p);
    assert(!timing.stable);
    DXGKARG_FORMATHISTORYBUFFER buf{1};
    assert(history(&n, &buf) == STATUS_NOT_SUPPORTED);
    stopClock();
    map[GMU] = false;
    assert(calibrate(&n, 0, 0, &c) == STATUS_DEVICE_NOT_READY && prev == reads);
    map[GMU] = true;
    rate = 24000000;
    initClock();
    assert(!timing.hz && calibrate(&n, 0, 0, &c) == STATUS_DEVICE_NOT_READY);
    assert(n.trace.clockSamples == 1 && !timing.lock);
    std::puts("PASS synthetic GMU/QPC, torn high word, unavailable hardware, wrong rate and stop");
}
