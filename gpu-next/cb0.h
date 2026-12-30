#pragma once
#include "wddm.h"

namespace zorn::wd {
// Borrowed views from the trusted firmware handoff. Caller owns device
// rundown and the engine gate at start/stop, after calibration and drain.
struct Engine {
    U firmware;
    volatile ULONG *cb0;
    volatile Page *root;
    void *owner;
    bool (*owns)(void *); // Full engine ownership, not just a TTBR match.
    bool (*idle)(void *);
    bool (*privatePage)(void *, U); // Exclude other active adapter reservations.
};
struct Hardware {
    Engine engine;
    PPHYSICAL_MEMORY_RANGE ram;
    Ledger *ledger;
    Page *leaves;
    Adapter *adapter;
    U commandFirst, commandPages;
    // Written only by the serialized producer after fenced MMIO readback.
    alignas(8) volatile Page ttbr;
};
PageResult startMemory(Adapter &, Hardware &, const Engine &);
bool isolateMemory(Hardware &);
PageResult stopMemory(Hardware &);
void segment(DXGK_SEGMENTDESCRIPTOR4 &);
} // namespace zorn::wd
