#pragma once
#include "path.h"
#include "../display/panel.h"

namespace zorn::desktop {
enum State : LONG { Blank, Available, Drawing, Held };
struct Primary {
    HANDLE object;
    Allocation *image;
    U offset, physical;
    volatile LONG state;
};
enum class Scan { Pending, Accepted, Fault, Repeat };
// The singleton physical adapter installs these after validation. Synthetic
// and legacy outputs continue using their original copy-only contract.
struct DisplayExtension {
    Object *volatile front[8];
    enum Result { Copy, Prepared, Wait, Fault };
    Result (*prepare)(Scheduler &, Object &, U);
    bool (*latched)(Scheduler &, U);
    bool (*defer)(); // Wait for the active transfer before changing routes.
    // Worker-only. An eviction is independent of the next Windows flip.
    bool parking;
    Object *resume; // stable slot, identity rechecked by produced under lock
    U parked;
    // Non-owning alias of State::next. The source scan pin is transferred
    // to the front only after the GPU fence and both hardware latches.
    Object *scaledFront278;
    // Worker-only retry before the first pipe write. Not a completion.
    bool retryStart279;
};
inline DisplayExtension extension;
// The low reference belongs to VidMm. Unmap can only claim 1 -> 0.
// One scan pin per queued use plus the live and armed frame. This
// bounded CAS cannot turn an unmapped object back into a live one.
constexpr U displayDepth = 8;
struct QueueCounts {
    volatile LONG published, promoted, peak, overlap, collision, full, invalid, cancelled;
};
inline QueueCounts queueCounts;
// Updated by the passive worker, diagnostic snapshots are best-effort.
struct DisplayTiming {
    U saved[6], enabled, restored, mismatch, fast, moved, full;
    U mixed, waitUs, peakUs, over12ms, over20ms, frameDelta;
    U counter, refresh, autoStatus, dst, floorMHz, floorVotes;
};
inline DisplayTiming displayTiming;
struct SplitTiming {
    U enabled, restored, latched, waitUs, over12ms, over20ms, widths, mismatch;
};
inline SplitTiming splitTiming;
struct CompressionTiming {
    U queued, completed, latched, unsupported, gpuUs, scanUs;
};
inline CompressionTiming compressionTiming;
inline bool reserveQueued(Object &o) {
    LONG n = InterlockedCompareExchange(&o.scan, 0, 0);
    for (U i = 0; i < displayDepth + 3 && n > 0 && n < LONG(displayDepth + 3); ++i) {
        LONG got = InterlockedCompareExchange(&o.scan, n + 1, n);
        if (got == n)
            return true;
        n = got;
    }
    return false;
}
inline bool reserveScan(Object &o) {
    auto n = InterlockedCompareExchange(&o.scan, 2, 1);
    if (n == 1) return true;
    // A second reference is allowed only for an already latched surface.
    bool live=false;
    for (auto ptr:extension.front)live|=ptr==&o;
    return n == 2 && live &&
           InterlockedCompareExchange(&o.scan, 3, 2) == 2;
}
inline void releaseScan(Object &o) { InterlockedDecrement(&o.scan); }
struct Output {
    void *owner;
    bool (*arm)(void *, const Primary *, U);
    bool (*begin)(void *, U, U);
    Scan (*poll)(void *, U);
    bool (*restore)(void *);
    U (*counter)(void *);
};
struct Display {
    Output output;
    Primary entries[slots];
    U count, front;
    volatile LONG request; // 0 idle, -1 reserving, positive slot + 1
    bool started;
    U latchedOffset; // observable only after the two pipes and counter agree
    U flips, observed;
    volatile LONG enabled;
    // A scattered primary cannot be scanned by these two identity-mapped pipes.
    // Keep a G177 low buffer pair private; only the GPU writes them.
    bool managed;
    Object *source;
    Fence copy;
    U sourceOffset, copies, rejected;
    U requestedBase, latchedBase;
    Fence copiedBytes;
    U origin;
    struct SourceStats {
        volatile LONG calls, missing, resolved, unsupported, invalidSlot, noBase, busy,
                      unmapped, stale, wrongOffset, privateTarget, accepted, firstFlags,
                      based, relative, outOfRange, unaligned, zeroMismatch;
    } stats;
    // Passive service owner only. A waiting mode does not retain a mapping.
    Fence pendingId, pendingEpoch;
    U pendingOffset, resumed, replaced, expired;

};
template <class Bus> struct PanelOutput {
    screen::Panel<Bus> panel;
    Fence start;
    Output bind() {
        return {this,
                [](void *self, const Primary *slotsIn, U count) {
                    auto &p = static_cast<PanelOutput *>(self)->panel;
                    for (U i = 0; i < count; i++)
                        p.pa[i] = slotsIn[i].physical;
                    return p.arm(count);
                },
                [](void *self, U from, U to) {
                    auto &b = *static_cast<PanelOutput *>(self);
                    if (!b.panel.begin(from, to))
                        return false;
                    b.start = b.panel.bus.now();
                    return true;
                },
                [](void *self, U next) {
                    auto &b = *static_cast<PanelOutput *>(self);
                    auto &p = b.panel;
                    if (!p.pending || next >= p.armed || p.current != p.pa[next])
                        return Scan::Fault;
                    U frame = p.counter();
                    if (p.read(screen::ctl, 0x18) || frame == p.submittedAt)
                        return p.bus.now() - b.start >= 1500000 ? Scan::Fault : Scan::Pending;
                    if (frame - p.submittedAt > 32 || !p.route(p.current))
                        return Scan::Fault;
                    p.latchedAt = frame;
                    p.pending = false;
                    return Scan::Accepted;
                },
                [](void *self) { return static_cast<PanelOutput *>(self)->panel.restore(); },
                [](void *self) { return static_cast<PanelOutput *>(self)->panel.counter(); }};
    }
};
// Setup and teardown run at PASSIVE after disabling incoming calls and
// draining both workers. The reservation also prevents future VidMm unmaps.
bool configure(Scheduler &, Display &, Output, const HANDLE *, U);
bool disconnect(Scheduler &);
bool advance(Scheduler &);
void produced(Scheduler &, Object &);
Primary *primary(Scheduler &, Allocation &);
NTSTATUS APIENTRY controlInterrupt(HANDLE, DXGK_INTERRUPT_TYPE, BOOLEAN);
// One software reservation while the previous primary is in flight.
// This slot cannot arm a pipe, replace a frame or report a vertical blank.
struct NextSource {
    volatile LONG state; // 0 free, -1 owned, 1 pinned
    Object *source;
    HANDLE handle;
    U base, offset;
};
NTSTATUS scheduleSource(HANDLE, const DXGKARG_SETVIDPNSOURCEADDRESS *, NextSource *, bool capture = false);
bool promoteSource(Display &, NextSource &);
NTSTATUS APIENTRY setSource(HANDLE, const DXGKARG_SETVIDPNSOURCEADDRESS *);
} // namespace zorn::desktop
