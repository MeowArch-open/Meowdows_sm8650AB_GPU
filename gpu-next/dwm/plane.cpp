#include "plane.h"
#include "../../gpu267/authorize.h"
#include "../../gpu266/attachment.h"
#include "../../gpu266/scale266.h"
#include "../../gpu267/scale.inc"
namespace zorn::desktop {
namespace {
bool quiet(Scheduler &s) {
    if (!s.commands || s.failed || s.entering || s.commands->queue.count)
        return false;
    for (auto &j : s.jobs)
        if (j.state)
            return false;
    return true;
}
bool validate(Adapter &a, Commands &c, HANDLE h, Primary &out) {
    U k = U(ULONG_PTR(h) & 4095), gpu = 0;
    if (!h || k >= objectLimit)
        return false;
    auto &o = a.objects[k];
    auto &v = o.image;
    if (o.handle != h || o.header.flags != 8 || o.header.format != 87 || o.header.pitch != 5760 ||
        v.w != 1440 || v.h != 3200 || v.pages != 4500 || v.leased || !address(a.space, v, gpu))
        return false;
    auto pfns = a.space.ledger->pfns + v.first;
    if (pfns[0] < 0x80000 || pfns[0] > screen::gop / pageBytes - v.pages)
        return false;
    for (U i = 1; i < v.pages; i++)
        if (pfns[i] != pfns[0] + i)
            return false;
    out = {h, &v, v.first * pageBytes, pfns[0] * pageBytes,
           v.timeline == &c && v.ready ? Available : Blank};
    return true;
}
void releaseAll(Adapter &a, Display &d) {
    Lock guard(a);
    for (U i = 0; i < d.count; i++)
        d.entries[i].image->leased = false;
    d = {};
}
} // namespace
bool configure(Scheduler &s, Display &d, Output o, const HANDLE *handles, U n) {
    if (s.display || d.count || !quiet(s) || n < 2 || n > slots || !handles || !o.owner || !o.arm ||
        !o.begin || !o.poll || !o.restore || !o.counter)
        return false;
    auto &c = *s.commands;
    auto &a = *c.hardware->adapter;
    if (c.program.width != 1440 || c.program.height != 3200)
        return false;
    d = {};
    {
        Lock guard(a);
        for (U i = 0; i < n; i++) {
            if (!validate(a, c, handles[i], d.entries[i]))
                return false;
            for (U k = 0; k < i; k++)
                if (handles[k] == handles[i])
                    return false;
        }
        for (U i = 0; i < n; i++)
            d.entries[i].image->leased = true;
        d.count = n;
    }
    // arm only validates the inherited route, never programs a new base.
    if (!o.arm(o.owner, d.entries, n)) {
        releaseAll(a, d);
        return false;
    }
    d.output = o;
    d.observed = o.counter(o.owner);
    d.front = slots;
    s.display = &d;
    return true;
}
bool disconnect(Scheduler &s) {
    auto d = s.display;
    if (!d || !quiet(s) || d->request || d->started || !d->output.restore(d->output.owner))
        return false;
    s.display = nullptr;
    releaseAll(*s.commands->hardware->adapter, *d);
    return true;
}
Primary *primary(Scheduler &s, Allocation &image) {
    auto d = s.display;
    if (d)
        for (U i = 0; i < d->count; i++)
            if (d->entries[i].image == &image)
                return &d->entries[i];
    return nullptr;
}
// The WDK permits this callback above DISPATCH_LEVEL. Only touch the
// prevalidated, nonpaged table. Do not wait, allocate, or queue a work item.
NTSTATUS APIENTRY setSource(HANDLE h, const DXGKARG_SETVIDPNSOURCEADDRESS *r) {
    return scheduleSource(h, r, nullptr);
}
NTSTATUS scheduleSource(HANDLE h, const DXGKARG_SETVIDPNSOURCEADDRESS *r, NextSource *next, bool capture) {
    auto ad = static_cast<Adapter *>(h);
    auto s = ad ? static_cast<Scheduler *>(ad->scheduler) : nullptr;
    if (!s || s->failed || s->resetting || !s->display)
        return STATUS_DEVICE_NOT_READY;
    auto &d = *s->display;
    if (capture && (!next || !d.managed))
        return STATUS_INVALID_PARAMETER;
    auto &t = d.stats;
    if (InterlockedIncrement(&t.calls) == 1 && r)
        InterlockedExchange(&t.firstFlags, LONG(r->Flags.Value));
    if (r && !r->hAllocation)
        InterlockedIncrement(&t.missing);
    auto reject = [](volatile LONG &why, NTSTATUS rc) {
        InterlockedIncrement(&why);
        return rc;
    };
    if (!r || r->VidPnSourceId || r->PrimarySegment != 1 || r->Duration || r->ContextCount > 1 ||
        r->DriverPrivateDataSize || !(r->Flags.ModeChange || r->Flags.FlipOnNextVSync ||
                                     (d.managed && r->Flags.FlipImmediate)) ||
        (r->Flags.FlipImmediate && (r->Flags.FlipOnNextVSync || r->Flags.ModeChange)))
        return reject(t.unsupported, STATUS_NOT_SUPPORTED);
    DXGK_SETVIDPNSOURCEADDRESS_FLAGS allowed{};
    allowed.ModeChange = allowed.FlipOnNextVSync = 1;
    if (d.managed)
        allowed.FlipImmediate = allowed.SharedPrimaryTransition = allowed.IndependentFlipExclusive = 1;
    if (r->Flags.Value & ~allowed.Value)
        return reject(t.unsupported, STATUS_NOT_SUPPORTED);
    if (d.managed) {
        const auto raw = Page(r->PrimaryAddress.QuadPart);
        U requested = 0;
        if (!segmentOffset(raw, requested))
            return reject(raw % pageBytes ? t.unaligned : t.outOfRange, STATUS_INVALID_PARAMETER);
        if (raw >= window)
            InterlockedIncrement(&t.based);
        else
            InterlockedIncrement(&t.relative);
        U k = U(ULONG_PTR(r->hAllocation) & 4095);
        if (!r->hAllocation) {
            const LONG key = LONG(requested / pageBytes + 1);
            for (k = 0; k < objectLimit; ++k)
                if (ad->scanBase[k] == key)
                    break;
            if (k == objectLimit)
                return reject(t.noBase, STATUS_INVALID_PARAMETER);
        } else if (k >= objectLimit)
            return reject(t.invalidSlot, STATUS_INVALID_PARAMETER);
        // Serialize publication with the worker. A newly arriving flip
        // must not overtake the second one when the first is released.
        if (next && InterlockedCompareExchange(&next->state, -1, 0))
            return reject(t.busy, STATUS_DEVICE_BUSY);
        // In FIFO mode next is private to this callback. Validation
        // reserves one pin, with publication to the worker done by caller.
        LONG active = capture ? 1 : InterlockedCompareExchange(&d.request, -1, 0);
        auto cancel = [&]() {
            if (!active) InterlockedExchange(&d.request, 0);
            if (next) InterlockedExchange(&next->state, 0);
        };
        if (!capture && active && (!next || active < 0 || active > LONG(d.count + 1) ||
                       !r->Flags.FlipOnNextVSync || r->Flags.ModeChange ||
                       r->Flags.SharedPrimaryTransition || r->Flags.IndependentFlipExclusive)) {
            cancel();
            return reject(t.busy, STATUS_DEVICE_BUSY);
        }
        auto &obj = ad->objects[k];
        if (!(capture ? reserveQueued(obj) : reserveScan(obj))) {
            cancel();
            if (obj.scan >= 2)
                return reject(t.busy, STATUS_DEVICE_BUSY);
            return reject(t.unmapped, STATUS_INVALID_HANDLE);
        }
        U offset = obj.image.first * pageBytes;
        volatile LONG *error = nullptr;
        if (!obj.handle || (r->hAllocation && obj.handle != r->hAllocation))
            error = &t.stale;
        else if (requested != offset) {
            if (!requested)
                InterlockedIncrement(&t.zeroMismatch);
            error = &t.wrongOffset;
        } else if (!g266::outputSize(obj.header.w,obj.header.h) ||
                   obj.header.pitch!=g266::strideFor(obj.header.w) ||
                   obj.header.format!=87 || !scanBacking(obj.header,obj.image.pages) ||
                   (obj.header.flags && obj.header.flags!=primaryImage && obj.header.flags!=paddedImage) ||
                   primary(*s, obj.image))
            error = &t.privateTarget;
        if (error) {
            releaseScan(obj);
            cancel();
            return reject(*error, STATUS_INVALID_PARAMETER);
        }
        if (active) {
            next->source = &obj;
            next->handle = obj.handle;
            next->offset = offset;
            next->base = raw >= window ? window : 0;
        } else {
            d.source = &obj;
            d.sourceOffset = offset;
            d.requestedBase = raw >= window ? window : 0;
            d.copy = 0;
        }
        if (!r->hAllocation)
            InterlockedIncrement(&t.resolved);
        InterlockedIncrement(&t.accepted);
        if (!active) InterlockedExchange(&d.request, LONG(d.count + 1));
        if (next) InterlockedExchange(&next->state, active ? 1 : 0);
        return STATUS_SUCCESS;
    }
    for (U i = 0; i < d.count; i++) {
        auto &p = d.entries[i];
        if (p.object != r->hAllocation || r->PrimaryAddress.QuadPart != p.offset)
            continue;
        if (InterlockedCompareExchange(&d.request, -1, 0))
            return STATUS_DEVICE_BUSY;
        if (InterlockedCompareExchange(&p.state, Held, Available) != Available) {
            InterlockedExchange(&d.request, 0);
            return STATUS_DEVICE_BUSY;
        }
        InterlockedExchange(&d.request, LONG(i + 1));
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}
// Single passive consumer. Once published, obj.scan protects the same
// handle and mapping until stage() has finished the GPU copy.
bool promoteSource(Display &d, NextSource &next) {
    if (d.request || InterlockedCompareExchange(&next.state, -1, 1) != 1)
        return true;
    auto p = next.source;
    if (!p || p->scan < 2 || !p->handle || p->handle != next.handle ||
        p->image.first * pageBytes != next.offset || d.source || d.started || d.copy ||
        InterlockedCompareExchange(&d.request, -1, 0)) {
        InterlockedExchange(&next.state, 1);
        return false;
    }
    d.source = p;
    d.sourceOffset = next.offset;
    d.requestedBase = next.base;
    next.source = nullptr;
    InterlockedExchange(&d.request, LONG(d.count + 1));
    InterlockedExchange(&next.state, 0);
    return true;
}
NTSTATUS APIENTRY controlInterrupt(HANDLE h, DXGK_INTERRUPT_TYPE type, BOOLEAN enabled) {
    auto a = static_cast<Adapter *>(h);
    auto s = a ? static_cast<Scheduler *>(a->scheduler) : nullptr;
    if (!s || !s->display || !s->vertical || s->failed)
        return STATUS_DEVICE_NOT_READY;
    if (type != DXGK_INTERRUPT_CRTC_VSYNC &&
        !(extension.prepare && type == DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY))
        return STATUS_NOT_SUPPORTED;
    InterlockedExchange(&s->display->enabled, enabled ? 1 : 0);
    return STATUS_SUCCESS;
}
// Forward only an observed change with a known, latched primary. During
// a flip we suppress ambiguous samples. Never manufacture missed retraces.
static bool report(Scheduler &s) {
    auto &d = *s.display;
    U frame = d.output.counter(d.output.owner);
    U delta = frame - d.observed;
    if (!delta)
        return true;
    d.observed = frame;
    if (d.front == slots || !InterlockedCompareExchange(&d.enabled, 0, 0))
        return true;
    return s.vertical && s.vertical(s.owner, d.latchedBase + d.latchedOffset);
}
// Called after retiring an actual GPU write, with the adapter lock held.
// A newer request wins. Only the passive owner reads/writes the identity;
// setSource only serializes on request and the non-paged scan reservation.
void produced(Scheduler &s, Object &obj) {
    auto d = s.display;
    const auto &v = obj.image;
    if (!d || !d->managed || !d->pendingId || d->pendingId != v.id ||
        !v.ready || v.timeline != s.commands || v.leased)
        return;
    if (v.epoch != d->pendingEpoch || v.first * pageBytes != d->pendingOffset) {
        d->pendingId = 0;
        d->expired++;
        return;
    }
    if (InterlockedCompareExchange(&d->request, -1, 0)) {
        if (extension.parking)
            extension.resume = &obj;
        return;
    }
    if (InterlockedCompareExchange(&obj.scan, 2, 1) != 1) {
        InterlockedExchange(&d->request, 0);
        return;
    }
    d->pendingId = 0;
    d->source = &obj;
    d->resumed++;
    InterlockedExchange(&d->request, LONG(d->count + 1));
}
// The async scanout lease and the GPU fence are independent. No virtual
// addresses or PFNs supplied at DIRQL are ever used to program the panel.
static bool stage(Scheduler &s) {
    auto &d = *s.display;
    auto &c = *s.commands;
    auto &a = *c.hardware->adapter;
    Lock lock(a);
    Object *obj = d.source;
    if (!obj || obj->scan < 2 || d.count < 2 || a.space.lost)
        return false;
    if (d.pendingId && !extension.parking) {
        d.pendingId = 0;
        d.replaced++;
    }
    auto &src = obj->image;
    U next = d.front == slots ? 0 : (d.front + 1) % d.count;
    auto &p = d.entries[next];
    auto &dst = *p.image;
    U from = 0, to = 0;
    if (!mappedAddress(a.space, src, from) || !mappedAddress(a.space, dst, to) || !dst.leased ||
        src.first * pageBytes != (extension.parking ? d.latchedOffset : d.sourceOffset))
        return false;
    if (d.copy) {
        if (!src.leased || p.state != Drawing || dst.ready)
            return false;
        if (d.copy > c.queue.retired)
            return true;
        dst.ready = d.copy;
        dst.timeline = &c;
        d.copy = 0;
        d.origin = obj->desktopWriter;
        src.leased = false;
        if (extension.scaledFront278) {
            if (extension.scaledFront278 != obj) return false;
            extension.scaledFront278 = nullptr;
        } else releaseScan(*obj);
        d.source = nullptr;
        d.copies++;
        d.copiedBytes += pm4::planeBytes;
        InterlockedExchange(&p.state, Held);
        InterlockedExchange(&d.request, LONG(next + 1));
        return true;
    }
    if (src.leased || c.queue.count >= slots)
        return true;
    // Mode set can precede the first producer. Do not expose uninitialised
    // contents or wait indefinitely for a producer that may never draw.
    if (!src.ready || src.timeline != &c) {
        // An actual front has already passed this producer check. Keep
        // both pins on a lost timeline rather than exposing another image.
        if (extension.parking)
            return false;
        d.pendingId = src.id;
        d.pendingEpoch = src.epoch;
        d.pendingOffset = d.sourceOffset;
        releaseScan(*obj);
        d.source = nullptr;
        d.rejected++;
        InterlockedExchange(&d.request, 0);
        return true;
    }
    if (p.state != Available && p.state != Blank)
        return false;
    if (extension.prepare) {
        auto rc = extension.prepare(s, *obj, next);
        if (rc == DisplayExtension::Wait) return true;
        if (rc == DisplayExtension::Fault) return false;
        if (rc == DisplayExtension::Prepared) {
            d.origin = obj->desktopWriter;
            d.source = nullptr;
            InterlockedExchange(&p.state, Held);
            InterlockedExchange(&d.request, LONG(next + 1));
            return true;
        }
    }
    const Allocation *grants[]={&dst,&src};
    auto access=authorize(c,0,grants,2);
    if(access==pm4::Result::Busy)return true;
    if(access!=pm4::Result::Ready)return false;
    pm4::Inputs in{};
    in.count = 1;
    in.addresses[0] = from;
    Op op{Kind::Copy, 0, layer, {0, 0, 1440, 3200}};
    Fence signal = 0;
    pm4::Result rc;
    const auto &h=obj->header;
    if(g266::small(h.w,h.h)){
        pm4::Recording r{};
        rc=pm4::beginRecording(c.queue,c.queue.lastTick,r);
        if(rc==pm4::Result::Ready){
            U words=g267::scaleDesktop(r.cpu,r.room,from,to,h,src.pages);
            rc=pm4::commitRecording(c.queue,r,words,signal);
        }
    }else{
        if(h.w!=1440 || h.h!=3200 || h.pitch!=5760 || !scanBacking(h,src.pages))return false;
        if(renderOnly(h)){
            // Only when the OS needs its front allocation returned or
            // the private uncompressed recovery frame must take over.
            pm4::Recording r{};
            rc=pm4::beginRecording(c.queue,c.queue.lastTick,r);
            if(rc==pm4::Result::Ready){
                U words=g266::blit(r.cpu,r.room,{to,1440,3200,5760,false,false},
                                   {from,1440,3200,5760,false,true},op);
                rc=pm4::commitRecording(c.queue,r,words,signal);
                if(rc==pm4::Result::Ready)++tiles266.parking;
            }
        }else rc=pm4::issueSurface(c.queue,to,in,&op,1,c.queue.lastTick,signal);
    }
    if (rc == pm4::Result::Busy)
        return true;
    if (rc != pm4::Result::Ready || !signal)
        return false;
    src.leased = true;
    dst.ready = 0;
    d.copy = signal;
    InterlockedExchange(&p.state, Drawing);
    return true;
}
// One nonblocking observation per service call. A later frame and a drained
// flush are both required. A timeout leaves both buffers reserved for reset.
bool advance(Scheduler &s) {
    if (!s.display)
        return true;
    auto &d = *s.display;
    LONG request = InterlockedCompareExchange(&d.request, 0, 0);
    if (request <= 0)
        return report(s);
    if (d.managed && request == LONG(d.count + 1)) {
        if (!stage(s))
            return false;
        if (d.request == LONG(d.count + 1) || !d.request)
            return report(s);
        request = d.request;
    }
    U next = U(request) - 1;
    if (next >= d.count || d.entries[next].state != Held || next == d.front)
        return false;
    auto &o = d.output;
    if (!d.started) {
        if (extension.defer && extension.defer()) return true;
        if (!o.begin(o.owner, d.front, next))
            return false;
        if (extension.retryStart279) {
            extension.retryStart279 = false;
            return true; // Leave request and both sets of pins intact.
        }
        d.started = true;
        return true;
    }
    auto result = o.poll(o.owner, next);
    if (result == Scan::Pending)
        return true;
    // A qualified independent TE/MDP edge, with the old scan still
    // active. No promotion, lease release, new receipt or AC credit here.
    if (result == Scan::Repeat) {
        if (d.front == slots || !InterlockedCompareExchange(&d.enabled,0,0))
            return true;
        return s.vertical && s.vertical(s.owner, d.latchedBase + d.latchedOffset);
    }
    if (result != Scan::Accepted)
        return false;
    if (extension.latched && !extension.latched(s, next)) return false;
    U previous = d.front;
    d.front = next;
    // Report the same WDDM address convention only after the two pipes
    // agree. The copy and panel still use independently validated mappings.
    const bool parked = extension.parking;
    if (parked) {
        d.latchedBase = d.latchedOffset = 0;
        extension.parking = false;
        ++extension.parked;
    } else {
        d.latchedBase = d.managed ? d.requestedBase : 0;
        d.latchedOffset = d.managed ? d.sourceOffset : d.entries[next].offset;
    }
    d.flips++;
    if (!parked && d.managed && d.origin)
        s.dwmScans++;
    d.started = false;
    if (previous < d.count)
        InterlockedExchange(&d.entries[previous].state, Available);
    InterlockedExchange(&d.request, 0);
    if (parked && extension.resume) {
        Lock guard(*s.commands->hardware->adapter);
        produced(s, *extension.resume);
        extension.resume = nullptr;
    }
    return report(s);
}
} // namespace zorn::desktop
