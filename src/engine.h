#pragma once
#include "cb0.h"
#include "submit.h"

namespace zorn::wd {
// Trusted mappings supplied by the calibrated engine owner. Engine::owns
// must also cover health (GX, both SMMU banks, CP faults and GMU status).
struct Ring {
    volatile ULONG *cp;
    volatile U *words;
    // Explicit acknowledgement that hardware can no longer dereference
    // the program, including any amble registered in the context.
    bool (*released)(void *owner);
};
struct Published {
    Fence identity, epoch, signal;
};
struct Import {
    HANDLE readView;
    Published version;
};
// Only the owning device can supply an update. All handles and versions
// are kernel-side values. A user may supply only bounded fill metadata.
struct Write {
    Device *owner;
    HANDLE writable;
    Published expected;
    Change patch;
};
struct Commands {
    Hardware *hardware;
    Resident *resident;
    Ring ring;
    pm4::Program program;
    pm4::Queue queue;
    U inputCount;
    U writing;
    Fence pendingWrite;
    Allocation *sampled[textureLimit];
    Published version[textureLimit];
};
// Only for a serialized worker holding adapter rundown and the engine
// lease, at PASSIVE_LEVEL. No ISR/DPC, paging or display interrupt callers.
PageResult startCommands(Commands &, Hardware &, Ring, U w, U h);
bool unlinkForReset(Commands &);
bool detachedForReset(Commands &,U,U);
bool relinkForReset(Commands &,U,U);
bool challengeForReset(Commands &,Fence,Fence &);
bool connectSurfaces(Commands &, Fence timeout);
bool connect(Commands &, Resident &, Fence timeout, const Import *sources = nullptr, U count = 0);
bool publishImage(Commands &, U index, Fence completed, Published &);
pm4::Result submit(Commands &, U dst, const Edit *, U count, Fence tick,
                   const Write *writer = nullptr);
pm4::Result poll(Commands &, Fence tick);
bool displayReleased(Commands &, U dst, Fence signal);
// Change only private transient storage between retired batches. The
// caller retains the underlying allocation until diagnostics finish.
bool replaceScratch(Commands &, Device &, HANDLE);
bool disconnect(Commands &);
PageResult stopCommands(Commands &);
} // namespace zorn::wd
