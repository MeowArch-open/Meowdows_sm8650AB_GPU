#include "broker.h"
namespace zorn::desktop {
namespace {
// Never relocate a live Device or Context. Allocate an overflow block only
// on create, never in Render, Submit, ISR or DPC. Bound the list by the
// adapter's object table to keep the worst case nonpaged usage finite.
ClientSlots *space(Scheduler &s, bool device, U &live) {
    ClientSlots *chosen = nullptr;
    U count = 0;
    live = 0;
    for (auto p = &s.clients; p; p = p->next) {
        const U used = device ? p->liveDevices : p->liveContexts;
        live += used;
        count += ClientSlots::count;
        if (!chosen && used < ClientSlots::count)
            chosen = p;
    }
    if (chosen || count >= objectLimit)
        return chosen;
    // ExAllocatePool2 zeroes the complete block by default.
    auto p = static_cast<ClientSlots *>(
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(ClientSlots), 'slCZ'));
    if (p) {
        p->next = s.clients.next;
        s.clients.next = p;
        ++renderAudit.pagesAllocated;
    }
    return p;
}
void trim(Scheduler &s, ClientSlots *p) {
    if (p == &s.clients || p->liveDevices || p->liveContexts)
        return;
    for (auto q = &s.clients; q; q = q->next) {
        if (q->next == p) {
            q->next = p->next;
            ++renderAudit.pagesFreed;
            ExFreePoolWithTag(p, 'slCZ');
            return;
        }
    }
}
// Physical command model. System contexts may be allocated, but no virtual
// GPU addressing, multiple nodes, GDI acceleration or hardware queues here.
NTSTATUS APIENTRY makeDevice(HANDLE h, DXGKARG_CREATEDEVICE *args) {
    auto a = static_cast<Adapter *>(h);
    // VidSchCreateSystemDevices supplies no runtime device cookie. A system
    // device still needs its own live slot for the scheduler and teardown.
    if (!a || !args || (!args->hDevice && !args->Flags.SystemDevice))
        return STATUS_INVALID_PARAMETER;
    // CDD opens a separate GDI device even without an accelerated
    // RenderGdi path. Do not advertise GDI drawing or accept reserved bits.
    if (args->Flags.Value > 2u)
        return STATUS_NOT_SUPPORTED;
    Lock guard(*a);
    auto s = static_cast<Scheduler *>(a->scheduler);
    if (!s || s->failed || a->space.lost)
        return STATUS_DEVICE_NOT_READY;
    U live;
    if (auto p = space(*s, true, live)) {
        for (auto &slot : p->devices) {
            if (slot.adapter)
                continue;
            slot.adapter = a;
            slot.gdi = args->Flags.GdiDevice;
            args->hDevice = &slot;
            ++p->liveDevices;
            ++renderAudit.deviceOpens;
            if (++live > renderAudit.deviceHighWater)
                renderAudit.deviceHighWater = live;
            return STATUS_SUCCESS;
        }
    }
    ++renderAudit.deviceFull;
    return STATUS_INSUFFICIENT_RESOURCES;
}
NTSTATUS APIENTRY dropDevice(HANDLE h) {
    auto dev = static_cast<Device *>(h);
    if (!dev || !dev->adapter)
        return STATUS_INVALID_HANDLE;
    auto &a = *dev->adapter;
    Lock guard(a);
    auto s = static_cast<Scheduler *>(a.scheduler);
    if (!s)
        return STATUS_INVALID_HANDLE;
    for (auto p = &s->clients; p; p = p->next)
        for (auto &c : p->contexts)
            if (c.device == dev) {
                ++renderAudit.deviceBusy;
                return STATUS_DEVICE_BUSY;
            }
    for (auto &v : a.views)
        if (v.owner == dev && v.handle) {
            ++renderAudit.deviceBusy;
            return STATUS_DEVICE_BUSY;
        }
    for (auto p = &s->clients; p; p = p->next)
        for (auto &d : p->devices)
            if (&d == dev) {
                d = {};
                --p->liveDevices;
                ++renderAudit.deviceCloses;
                trim(*s, p);
                return STATUS_SUCCESS;
            }
    return STATUS_INVALID_HANDLE;
}
NTSTATUS APIENTRY makeContext(HANDLE h, DXGKARG_CREATECONTEXT *r) {
    auto dev = static_cast<Device *>(h);
    // Dxgkrnl may leave the incoming handle empty. Return our own context
    // after validation, independent of any incoming runtime cookie.
    if (!dev || !dev->adapter || !r)
        return STATUS_INVALID_PARAMETER;
    if (r->NodeOrdinal || r->EngineAffinity != 1 || r->PrivateDriverDataSize ||
        (r->Flags.Value & ~3u) || (r->Flags.GdiContext && !dev->gdi))
        return STATUS_NOT_SUPPORTED;
    auto &a = *dev->adapter;
    Lock guard(a);
    auto s = static_cast<Scheduler *>(a.scheduler);
    if (!s || s->failed || a.space.lost || s->lastNamespace == ~Fence(0))
        return STATUS_DEVICE_NOT_READY;
    U live;
    if (auto p = space(*s, false, live)) {
        for (auto &c : p->contexts) {
            if (c.device)
                continue;
            c.device = dev;
            c.namespaceId = ++s->lastNamespace;
            c.system = r->Flags.SystemContext || dev->gdi;
            r->hContext = &c;
            auto &out = r->ContextInfo;
            out = {};
            // VidMm command buffers in system memory. The CP sees only the
            // private slot, never this marker or the user's command stream.
            out.DmaBufferSize = pageBytes;
            out.DmaBufferPrivateDataSize = sizeof(Metadata);
            out.AllocationListSize = out.PatchLocationListSize = limit;
            ++p->liveContexts;
            ++renderAudit.contextOpens;
            if (++live > renderAudit.peakContexts)
                renderAudit.peakContexts = live;
            return STATUS_SUCCESS;
        }
    }
    ++renderAudit.contextFull;
    return STATUS_INSUFFICIENT_RESOURCES;
}
NTSTATUS APIENTRY dropContext(HANDLE h) {
    auto c = static_cast<Context *>(h);
    if (!c || !c->device || !c->device->adapter)
        return STATUS_INVALID_HANDLE;
    auto &a = *c->device->adapter;
    Lock guard(a);
    auto s = static_cast<Scheduler *>(a.scheduler);
    if (!s)
        return STATUS_INVALID_HANDLE;
    auto contextBusy = [] {
        ++renderAudit.contextBusy;
        return STATUS_DEVICE_BUSY;
    };
    for (auto p = &s->clients; p; p = p->next) {
        for (auto &slot : p->contexts)
            if (&slot == c) {
                // Dxgkrnl must serialize context destruction against calls
                // into SubmitCommand. Submitted work holds its own reference.
                if (InterlockedCompareExchange(&c->queued, 0, 0))
                    return contextBusy();
                broker::cancel(*s, *c);
                if (s->catalog) {
                    for (auto &shader : s->shaders)
                        if (shader.owner == c->namespaceId && shader.code) {
                            if (!shader.closing)
                                ++c->closing;
                            shader.closing = true;
                            shader.lastRead = 0;
                        }
                    reap(*s, *c);
                }
                for (auto &shader : s->shaders)
                    if (shader.owner == c->namespaceId && shader.code)
                        return contextBusy();
                if(a.space.ledger && a.space.ledger->domains.close(c->namespaceId) && s->wake)
                    s->wake(s->owner);
                slot = {};
                --p->liveContexts;
                ++renderAudit.contextCloses;
                trim(*s, p);
                return STATUS_SUCCESS;
            }
    }
    return STATUS_INVALID_HANDLE;
}
} // namespace
void registerContexts(DRIVER_INITIALIZATION_DATA &d) {
    d.DxgkDdiEscape = escape;
    d.DxgkDdiCreateDevice = makeDevice;
    d.DxgkDdiDestroyDevice = dropDevice;
    d.DxgkDdiCreateContext = makeContext;
    d.DxgkDdiDestroyContext = dropContext;
}
} // namespace zorn::desktop
