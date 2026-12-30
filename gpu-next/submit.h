#pragma once
#include "packets.h"
#include "../gpu269/route.h"

namespace zorn::pm4 {
constexpr U ringWords = 8192, step = 32, mask = ringWords - 1;
struct Cursor {
    U read, write;
    // Input to snapshot only. Oldest surface job, zero for lifecycle and idle.
    Fence workSince = 0;
};
struct Io {
    void *context;
    volatile U *ring;
    // A snapshot must reject device faults and loss of queue ownership.
    bool (*snapshot)(void *, Cursor &);
    void (*barrier)();
    bool (*publish)(void *, U from, U to);
};
struct Flight {
    Fence signal, since;
    U target, tag, goal, words;
};
struct Queue {
    Program program;
    Io io;
    Chain *chain;
    Fence timeout, lastTick, lastSignal;
    U gpu[images];
    Inputs inputs;
    Flight active[slots];
    U count, head, read, write, serial;
    bool lost;
    bool surface = false;
    Fence retired = 0;
    Fence recordingId = 0;
    bool recording = false;
    bool signalIrq = false;
    U expiryChecks = 0, lateCompletions = 0;
    U observed267 = 0;
    g269::Grant grant269{};
};
enum class Result { Ready, Pending, Invalid, Busy, Lost };
// Single serialized owner. The caller holds an exclusive engine lease, has
// calibrated the ring, and retains the resource pins through shutdown.
bool start(Queue &, Chain &, const U (&gpu)[images], const Program &, Io, Fence timeout);
Result push(Queue &, U dst, const Edit *, U count, Fence tick, const Change *update = nullptr);
// The caller owns the per-allocation read/write references through retirement.
bool startSurfaces(Queue &, const Program &, Io, Fence timeout);
// One serialized queue owner from begin through commit. Recording never
// exposes a ring pointer. The trusted encoder can fill only this idle IB
// while the adapter lock is released. Commit consumes the reservation,
// including for a rejected encode (zero words). Faults quarantine the queue.
struct Recording {
    static constexpr U room = (stride - primary) / 4;
    volatile U *cpu;
    U address, slot, serial;
    Fence tick, id;
};
Result beginRecording(Queue &, Fence tick, Recording &);
Result commitRecording(Queue &, const Recording &, U words, Fence &submitted);
Result issueSurface(Queue &, U target, const Inputs &, const Op *, U count, Fence tick,
                    Fence &submitted);
// Scheduling hint for the sole queue owner. Only retire() releases work.
bool completionHint(Queue &);
bool deferSurfacePoll(Queue &, Fence tick);
// Only the WDDM worker can escrow a clean deadline miss. Lifecycle,
// test probes, transfers and reset teardown retain the strict deadline.
Result retire(Queue &, Fence tick, bool *deadlineMiss=nullptr);
bool shutdown(Queue &);
} // namespace zorn::pm4
