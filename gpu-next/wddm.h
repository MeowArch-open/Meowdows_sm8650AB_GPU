#pragma once
#include <ntifs.h>
extern "C" {
#include <dispmprt.h>
}
#include "aperture.h"
#include "allocation.h"

namespace zorn::wd {
static_assert(sizeof(Header) == 36 && PAGE_SIZE == pageBytes && sizeof(HANDLE) == 8);
struct Adapter;
struct Device {
    Adapter *adapter;
    bool gdi;
};
struct Object {
    HANDLE handle;
    HANDLE group;
    Allocation image;
    Header header;
    U opens;
    // Under Adapter::lock. A nonzero count owns one mapping lease shared
    // by in-flight read-only inputs on this adapter's single WDDM queue.
    U readers;
    // 0 unmapped, 1 mapped, plus one pin for each live, armed or queued use.
    // Only 1->2 may read a cookie and offset without the adapter mutex.
    volatile LONG scan;
    U desktopWriter;
    // Published only with a committed PM4 batch. A scan must also match
    // ready, the mapping epoch and the queue's retired sequence.
    U tileWriter;
    Fence tileFence,tileEpoch;
};
struct AttachmentStats {
    volatile LONG clears,draws,loads,resolves,uploads,retired,stale;
    volatile LONG nativeLayers,drawLayers,cachedLayers,scratchLayers,linearLayers;
    volatile LONG counts[8],drained,angles[4],scaled,scaledVideo,allNative;
    volatile LONG desktopTiled,desktopLinear,eightNative,parking;
};
inline AttachmentStats tiles266{};
struct Open {
    HANDLE handle;
    Device *owner;
    Object *object;
    bool readOnly;
};
struct Resource {
    HANDLE handle, allocation;
};
// Cookies already carry a 12-bit index. Cover that namespace without
// changing their generation, the physical aperture or the GPU page tables.
constexpr U objectLimit = 4096, openLimit = 4096;
struct SlotUse {
    // Protected by Adapter::lock. A set bit means occupied. Zero-initialized
    // at adapter creation, including the summary of completely full words.
    Fence used[64], full;
    volatile U live, peak;
};
// Nonpaged, initially zero. Caller owns adapter and device rundown.
// The only OS allocation lookup is in OpenAllocation, while pinned by Dxgkrnl.
struct Adapter {
    FAST_MUTEX lock;
    DXGKCB_ACQUIREHANDLEDATA acquire;
    DXGKCB_RELEASEHANDLEDATA release;
    Fence nextHandle, nextImage;
    Aperture space;
    Object objects[objectLimit];
    Open views[openLimit];
    Resource groups[objectLimit];
    void *scheduler; // Set before exposing contexts, cleared only after rundown.
    // Slot-indexed segment page + 1. Only a hint until scan is reserved and
    // the matching live mapping has been checked. Zero is never a valid key.
    volatile LONG scanBase[objectLimit];
    SlotUse objectUse, groupUse, viewUse;
};
struct Lock {
    Adapter &adapter;
    explicit Lock(Adapter &a) : adapter(a) { ExAcquireFastMutex(&adapter.lock); }
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;
    ~Lock() { ExReleaseFastMutex(&adapter.lock); }
};
struct Resident {
    Bound bound;
    Device *owner;
    Adapter *adapter;
    U gpu[images];
    Fence generation[images];
    bool inQueue;
};
void initialize(Adapter &, DXGKCB_ACQUIREHANDLEDATA, DXGKCB_RELEASEHANDLEDATA);
void registerMemory(DRIVER_INITIALIZATION_DATA &);
bool pin(Device &, const HANDLE (&handles)[images], Chain &, Resident &);
bool unpin(Resident &);
} // namespace zorn::wd
