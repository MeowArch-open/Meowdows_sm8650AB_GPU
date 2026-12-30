#pragma once
#include "frames.h"

namespace zorn {
// Adapter-private slots in nonpaged storage. All calls serialized by owner.
// The driver must already hold a reference to the OS allocation. No UMD
// pointer, handle number, PFN, or MDL is an identity.
struct Allocation {
    U w, h, bytes, pages;
    Fence id, epoch;
    U first;
    bool coherent, leased;
    // The writer publishes the latest completed GPU version only. A later
    // write invalidates it immediately, even before the new fence retires.
    Fence ready = 0;
    const void *timeline = nullptr;
};
struct MapRange {
    U segment;
    Fence first, count, mdlOffset, mdlBytes;
    U byteOffset, flags;
};
struct View {
    Allocation *allocation;
    const void *device;
    Fence id, epoch;
    bool readOnly;
};
struct Bound {
    Chain *chain;
    Allocation *storage[images];
};
// Narrow first format: tightly packed BGRA8_UNORM. Caller owns a zeroed
// Allocation and a monotonically increasing id counter for the adapter.
bool describe(Allocation &, Fence &next, U w, U h, U pitch, U dxgi);
bool validRange(const Allocation &, const MapRange &);
// These two notifications are only for completed backend mapping changes.
// They perform no GPU mapping, cache maintenance or WDDM paging completion.
bool mapped(Allocation &, const MapRange &);
bool unmapped(Allocation &, U segment, Fence first, Fence pages);
View openView(Allocation &, const void *device, bool readOnly);
bool bind(Bound &, Chain &, const void *device, const View (&views)[images]);
bool unbind(Bound &);
} // namespace zorn
