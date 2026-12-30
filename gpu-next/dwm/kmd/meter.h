#pragma once
// Fixed width data only. One producer, no pixel reads or memory addresses.
// Consecutive flips bracket work observed by the worker, not a per-app present.
namespace zorn::desktop::mini {
struct FlipCount {
    U id, timeLow, draws, batches, dwmBatches, copies;
};
struct Counters {
    Fence tick, xo, busy, cycles, cpBusy;
    U id, flags, cost, flips, draws, batches, dwmBatches, copies;
    U events, dwmRetired, passes, serviceUs, waitUs, walks, walkUs, deferred;
    U reservations, depth, preempts, fence;
};
struct Timeline {
    U format, lastFlip, lastCounter, retries;
    U reserved[12];
    FlipCount flips[128];
    Counters counters[8];
};
static_assert(sizeof(Counters) == 120 && sizeof(Timeline) == 4096);
struct Recorder {
    volatile LONG revision;
    Fence next;
    Timeline page;
    U probes, probeDone;
};
} // namespace zorn::desktop::mini
