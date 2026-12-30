#pragma once
#include "exchange.h"
#include "../a750.h"

namespace zorn::desktop::broker {
// One serialized catalog per physical adapter, in nonpaged memory. The
// service can see only tokenized source, never allocations or flight state.
enum class Phase : U { Empty, Queued, Compiling, Ready, Rejected };
constexpr U entries = 128;
struct Entry {
    Fence ticket, stamp;
    U key, waiters;
    Phase phase;
    U rejection; // 1 compiler, 2 binary contract
    Source source;
    U tokens[requestWords];
    adreno::Binary binary;
    U code[outputWords];
    adreno::Program program;
};
// Bounded diagnostics. Roles are fixed categories, never process paths.
struct Lifecycle {
    struct Item {
        U reports, pid, role, usage, width, height, bytes, levels, sub, access, status;
    } closedMap, empty;
    U firstErrorPid, firstErrorRole, firstDevicePid, firstDeviceRole;
};
// Test diagnostics for short compiler declines. Only active signature
// entries and tokens are copied. Published entries stay immutable for
// the life of this catalog. Never store allocation ids or caller pointers.
struct Sample {
    U key;
    Source source;
    U tokens[128];
};
static_assert(sizeof(Sample) == 2068);
struct Catalog {
    Fence sequence, clock;
    U requests, hits, rejected, consumed;
    Entry entries_[entries];
    Lifecycle lifecycle;
    U sampleCount;
    Sample samples[4];
    // Supplemental banks have the full input and output limits. A published
    // program's pointers stay fixed. Allocation is best effort at adapter
    // startup, never in Escape, under a spin lock or in the render loop.
    static constexpr U bankSize=64, banks=2;
    struct Bank { Entry items[bankSize]; };
    Bank *spare[banks];
    U reserved, activated, exhausted, large, invalid, evictions, pending, abandoned;
    U capacity() const { return entries + bankSize * activated; }
    Entry &at(U i) {
        if(i<entries)return entries_[i];
        i-=entries;
        return spare[i/bankSize]->items[i%bankSize];
    }
    void remember(const Entry &);
    U sampleBytes() const {
        return __atomic_load_n(&sampleCount, __ATOMIC_ACQUIRE) * sizeof(Sample);
    }
    Entry *find(Fence);
    Entry *request(const Source &, const U *, void *,
                   bool (*pinned)(void *, const adreno::Program *));
    bool fetch(Work &);
    bool deliver(const Answer &);
    void release(Entry &);
};
} // namespace zorn::desktop::broker
