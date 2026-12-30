#pragma once
// Include after d3dukmdt.h (same ABI in the UMD and the test harness).
#include "batch.h"
namespace zorn::desktop {
struct RuntimeBuffers {
    void *commands;
    U bytes;
    D3DDDI_ALLOCATIONLIST *allocations;
    U entries;
    D3DDDI_PATCHLOCATIONLIST *locations;
    U patches;
};
inline bool record(const Builder &b, RuntimeBuffers &r, U w, U h) {
    if (!w || !h)
        return false;
    auto &l = b.list;
    if ((!validList(l, 8192, 8192) && !validBytes(l) && !packed(l)) || !r.commands || r.bytes < sizeof l ||
        !r.allocations || r.entries < l.resources || !r.locations || r.patches < l.resources)
        return false;
    for (U i = 0; i < l.resources; i++) {
        if (!b.handles[i] || l.indices[i] != i)
            return false;
        for (U j = 0; j < i; j++)
            if (b.handles[i] == b.handles[j])
                return false;
    }
    for (U i = 0; i < l.resources; i++) {
        r.allocations[i] = {};
        r.allocations[i].hAllocation = b.handles[i];
        r.allocations[i].WriteOperation = i == 0;
        r.locations[i] = {};
        r.locations[i].AllocationIndex = i;
        r.locations[i].PatchOffset = __builtin_offsetof(List, indices) + 4 * i;
    }
    __builtin_memcpy(r.commands, &l, sizeof l);
    return true;
}
} // namespace zorn::desktop
