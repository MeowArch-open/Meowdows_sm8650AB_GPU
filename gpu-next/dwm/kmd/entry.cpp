#include "../../../gpu273/policy273.h"
#include "adapter.h"
namespace zorn::desktop::mini {
namespace {
alignas(Node) static UCHAR storage[sizeof(Node)];
static LONG volatile acquired;
#include "../../../gpu266/light266.inc"
static DRIVER_INITIALIZATION_DATA callbacks;
// One adapter per boot. Keep diagnostic counts outside the rendering path.
// No process, address, handle, or buffer contents enter the registry.
struct Creation {
    volatile LONG requests, missing, successes, firstStatus, failedFlags;
};
static Creation creation[6]; // normal/system pairs, followed by GDI device and context
static decltype(callbacks.DxgkDdiCreateDevice) createDevice;
static decltype(callbacks.DxgkDdiCreateContext) createContext;
static decltype(callbacks.DxgkDdiBuildPagingBuffer) rawPaging;
// VidMm can evict the bootstrap primary without ever sending another
// SetSource. DEVICE_BUSY here is fatal on this OS. The raw DDI releases
// Adapter::lock on every return. Never sleep holding it or detach a PFN
// before both the GPU lease and the scan pins have actually drained.
static NTSTATUS APIENTRY pagingWithRetirement(HANDLE h, DXGKARG_BUILDPAGINGBUFFER *p) {
    auto status = rawPaging(h, p);
    if (status != STATUS_DEVICE_BUSY || !p ||
        p->Operation != DXGK_OPERATION_UNMAP_APERTURE_SEGMENT ||
        !extension.prepare || KeGetCurrentIrql() > APC_LEVEL)
        return status;
    auto &n = node(h);
    auto cookie = p->UnmapApertureSegment.hAllocation;
    auto &slot = retiring[ULONG_PTR(cookie) & (objectLimit - 1)];
    if (!cookie || !n.thread || InterlockedCompareExchangePointer(&slot, cookie, nullptr))
        return status;
    InterlockedIncrement(&retirement.waits);
    const auto start = n.bus.now();
    KeSetEvent(&n.event, IO_NO_INCREMENT, FALSE);
    do {
        n.bus.sleep();
        status = rawPaging(h, p);
    } while (status == STATUS_DEVICE_BUSY && !n.failed && !n.stopping &&
             n.bus.now() - start < 5000000);
    InterlockedExchangePointer(&slot, nullptr);
    LONG us = LONG((n.bus.now() - start) / 10);
    for (LONG old = retirement.longestUs; us > old; old = retirement.longestUs)
        if (InterlockedCompareExchange(&retirement.longestUs, us, old) == old)
            break;
    if (NT_SUCCESS(status))
        InterlockedIncrement(&retirement.cleared);
    else
        InterlockedIncrement(&retirement.failed);
    // A failed hardware retirement must never be reported as a successful
    // unmap. Leave the pages protected, even if VidMm stops this boot.
    return status;
}
static NTSTATUS record(U index, U flags, bool missing, NTSTATUS status) {
    auto &c = creation[index];
    InterlockedIncrement(&c.requests);
    if (missing)
        InterlockedIncrement(&c.missing);
    if (NT_SUCCESS(status))
        InterlockedIncrement(&c.successes);
    else if (!InterlockedCompareExchange(&c.firstStatus, status, 0))
        InterlockedExchange(&c.failedFlags, static_cast<LONG>(flags));
    return status;
}
static NTSTATUS APIENTRY observeDevice(HANDLE adapter, DXGKARG_CREATEDEVICE *p) {
    const U flags = p ? p->Flags.Value : 0;
    const bool missing = !p || !p->hDevice;
    return record(flags & 2u ? 4u : flags & 1u, flags, missing, createDevice(adapter, p));
}
static NTSTATUS APIENTRY observeContext(HANDLE device, DXGKARG_CREATECONTEXT *p) {
    const U flags = p ? p->Flags.Value : 0;
    const bool missing = !p || !p->hContext;
    return record(flags & 2u ? 5u : 2u + (flags & 1u), flags, missing, createContext(device, p));
}
NTSTATUS stop(void *ctx) {
    auto &n = node(ctx);
    if (n.stopping)
        return n.trace.status;
    light::close(n);
    stopEngine(n);
    n.trace.stage = 90;
    if (stopGate266.closing) {
        auto &g = stopGate266;
        LONG report[] = {266, g.result, g.initial, n.scheduler.outstanding, g.sleeps,
                         g.rejected, n.failed, n.scheduler.failed, LONG(n.trace.status)};
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Lifecycle266",
                              REG_BINARY, report, sizeof report);
    }
    snapshot(n, true);
    return n.trace.status;
}
NTSTATUS start(void *ctx, DXGK_START_INFO *, DXGKRNL_INTERFACE *os, ULONG *views, ULONG *children) {
    if (!ctx || !views || !children || !os || !os->DeviceHandle ||
        !os->DxgkCbAcquirePostDisplayOwnership)
        return STATUS_INVALID_PARAMETER;
    auto &n = node(ctx);
    if (n.trace.stage)
        return STATUS_DEVICE_BUSY;
    KeInitializeSpinLock(&n.scheduler.ticketLock);
    n.scheduler.preempt = &n.preempt;
    faultSite275=0;
    n.trace.version = 280;
    n.trace.stage = 1;
    n.os = *os;
    auto rc = os->DxgkCbAcquirePostDisplayOwnership(os->DeviceHandle, &n.post);
    if (!NT_SUCCESS(rc))
        return rc;
    auto &f = n.post;
    if (f.Width != width || f.Height != height || f.Pitch != row ||
        f.PhysicAddress.QuadPart != screen::gop ||
        (f.ColorFormat != D3DDDIFMT_A8R8G8B8 && f.ColorFormat != D3DDDIFMT_X8R8G8B8))
        rc = STATUS_DEVICE_CONFIGURATION_ERROR;
    if (NT_SUCCESS(rc))
        rc = startEngine(n);
    if (!NT_SUCCESS(rc)) {
        n.trace.status = rc;
        stopEngine(n);
        snapshot(n, true);
        return rc;
    }
    light::start(n);
    *views = 1;
    *children = 1;
    return STATUS_SUCCESS;
}
NTSTATUS preempt(HANDLE ctx, const DXGKARG_PREEMPTCOMMAND *p) {
    if (!ctx || !p || p->NodeOrdinal || p->EngineOrdinal)
        return STATUS_INVALID_PARAMETER;
    auto &n = node(ctx);
    if (n.stopping || n.failed || n.scheduler.failed || n.scheduler.resetting || stopGate266.closing)
        return STATUS_DEVICE_NOT_READY;
    if (InterlockedCompareExchange(&n.preempt, 1, 0))
        return STATUS_DEVICE_BUSY;
    if (stopGate266.closing || n.scheduler.failed || n.scheduler.resetting) {
        InterlockedExchange(&n.preempt, 0);
        return STATUS_DEVICE_NOT_READY;
    }
    n.preemptionId = p->PreemptionFenceId;
    ++n.scheduler.boundary.requests;
    InterlockedExchange(&n.preempt, 2);
    KeSetEvent(&n.event, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}
void pnp(DRIVER_INITIALIZATION_DATA &d) {
    d.DxgkDdiAddDevice = [](PDEVICE_OBJECT p, void **out) -> NTSTATUS {
        if (!p || !out || InterlockedCompareExchange(&acquired, 1, 0))
            return STATUS_DEVICE_BUSY;
        auto unit = new (storage) Node{};
        ExInitializeFastMutex(&light::gate);
        unit->physical = p;
        *out = unit;
        return STATUS_SUCCESS;
    };
    d.DxgkDdiStartDevice = start;
    d.DxgkDdiStopDevice = stop;
    d.DxgkDdiStopDeviceAndReleasePostDisplayOwnership =
        [](void *ctx, UINT target, DXGK_DISPLAY_INFORMATION *out) -> NTSTATUS {
        if (!ctx || !out || target)
            return STATUS_INVALID_PARAMETER;
        auto rc = stop(ctx);
        *out = node(ctx).post;
        return rc;
    };
    d.DxgkDdiRemoveDevice = [](void *ctx) -> NTSTATUS {
        if (ctx && node(ctx).thread)
            stop(ctx);
        return STATUS_SUCCESS;
    };
    d.DxgkDdiUnload = []() {};
    d.DxgkDdiDispatchIoRequest = [](void *, ULONG, VIDEO_REQUEST_PACKET *) -> NTSTATUS {
        return STATUS_NOT_SUPPORTED;
    };
    d.DxgkDdiInterruptRoutine = gpuInterrupt;
    d.DxgkDdiDpcRoutine = gpuDpc;
    d.DxgkDdiQueryChildRelations = [](void *, DXGK_CHILD_DESCRIPTOR *p, ULONG size) -> NTSTATUS {
        if (!p || size < 2 * sizeof(*p))
            return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(p, size);
        p->ChildDeviceType = TypeVideoOutput;
        p->ChildCapabilities.HpdAwareness = HpdAwarenessAlwaysConnected;
        auto &v = p->ChildCapabilities.Type.VideoOutput;
        v.InterfaceTechnology = D3DKMDT_VOT_INTERNAL;
        v.MonitorOrientationAwareness = D3DKMDT_MOA_NONE;
        return STATUS_SUCCESS;
    };
    d.DxgkDdiQueryChildStatus = [](void *, DXGK_CHILD_STATUS *p, BOOLEAN) -> NTSTATUS {
        if (p->ChildUid || p->Type != StatusConnection)
            return STATUS_NOT_SUPPORTED;
        p->HotPlug.Connected = TRUE;
        return STATUS_SUCCESS;
    };
    d.DxgkDdiQueryDeviceDescriptor = [](void *, ULONG, DXGK_DEVICE_DESCRIPTOR *) -> NTSTATUS {
        return STATUS_GRAPHICS_CHILD_DESCRIPTOR_NOT_SUPPORTED;
    };
    d.DxgkDdiQueryInterface = light::query;
    d.DxgkDdiSetPowerState = [](void *ctx, ULONG id, DEVICE_POWER_STATE state,
                                POWER_ACTION) -> NTSTATUS {
        if (id == DISPLAY_ADAPTER_HW_ID) {
            auto &n = node(ctx);
            auto &h = n.health;
            LONG prior = InterlockedExchange(&h.lastState, LONG(state));
            if (state == PowerDeviceD0) {
                InterlockedIncrement(&h.d0);
                if (prior >= PowerDeviceD1 && prior <= PowerDeviceD3)
                    InterlockedIncrement(&h.resumeAfterLow);
                if (n.failed || n.scheduler.failed)
                    return STATUS_DEVICE_HARDWARE_ERROR;
            } else if (state >= PowerDeviceD1 && state <= PowerDeviceD3)
                InterlockedIncrement(&h.lowPower);
        }
        return STATUS_SUCCESS;
    };
    d.DxgkDdiSetPointerPosition = [](HANDLE, const DXGKARG_SETPOINTERPOSITION *p) -> NTSTATUS {
        // No cursor plane is advertised. Hiding the hardware pointer on
        // our sole source is idempotent; a visible pointer needs a plane.
        if (!p || p->VidPnSourceId)
            return STATUS_INVALID_PARAMETER;
        return !p->Flags.Value ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;
    };
    d.DxgkDdiSetPointerShape = [](HANDLE, const DXGKARG_SETPOINTERSHAPE *) -> NTSTATUS {
        return STATUS_NOT_SUPPORTED;
    };
    d.DxgkDdiPreemptCommand = preempt;
    d.DxgkDdiResetDevice = [](void *ctx) {
        InterlockedIncrement(&node(ctx).health.reset);
        InterlockedExchange(&node(ctx).scheduler.failed, 1);
    };
    d.DxgkDdiResetFromTimeout=reset267;
    d.DxgkDdiRestartFromTimeout=restart267;
}
} // namespace
#include "diagnostics.inc"
void snapshot(Node &n, bool closed) {
    auto &t = n.trace;
    auto &s = n.scheduler;
    t.fail = s.failed;
    // Observations only, not a coherent ownership or completion protocol.
    U report266[31] = {0x36363248,n.commands.queue.expiryChecks,n.commands.queue.lateCompletions};
    RtlCopyMemory(report266+3,&n.health,sizeof n.health);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Health266", REG_BINARY,
                          report266,sizeof report266);
    static_assert(sizeof s.boundary == 24);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"DmaBoundary", REG_BINARY,
                          &s.boundary, sizeof s.boundary);
    t.fence = s.completed;
    t.batches = n.encoder.batches;
    t.draws = n.encoder.draws;
    t.gpuCopies = n.display.copies;
    t.gpuBytes = n.display.copiedBytes;
    t.flips = n.display.flips;
    t.displayCounter = n.display.observed;
    t.displayedOffset = n.display.latchedOffset;
    t.heartbeat = n.bus.now();
    t.dwmPid = s.dwmPid;
    t.dwmBatches = s.dwmBatches;
    t.dwmReads = s.dwmReads;
    t.dwmRetired = s.dwmRetired;
    t.dwmScans = s.dwmScans;
    t.imported = s.imported;
    t.servicePolls = s.servicePolls;
    t.umdErrors = s.umdErrors;
    t.lastFailure = s.lastFailure;
    t.firstDwmFailure = s.firstDwmFailure;
    t.drawCalls = s.drawCalls;
    t.renderCalls = s.renderCalls;
    t.uploadBytes = s.uploadBytes;
    t.firstErrorSite = s.firstErrorSite;
    t.dwmErrorSite = s.dwmErrorSite;
    if (!closed && s.catalog) {
        t.shaders = s.catalog->requests;
        t.compiled = s.catalog->consumed;
        t.hits = s.catalog->hits;
        t.rejected = s.catalog->rejected;
    }
    if (!closed && n.history) {
        // After the initial four minutes, keep the existing registry
        // cadence but persist only one in four seconds outside a burst.
        static U slowSample;
        if(lastSample.sequence<history || n.burstHistory || !(++slowSample&3))
            saveHistory(n);
        // Short, write-through file samples should not generate a burst of
        // registry writes in the middle of the hardware exercise.
        if (n.burstHistory) return;
        if (lastSample.sequence <= history && lastSample.sequence % (lastSample.sequence <= 400 ? 16 : 4) != 1)
            return;
    }
    // Snapshot counters only at PASSIVE_LEVEL. Never log handles or addresses.
    static_assert(sizeof s.samples == 960 && sizeof s.traffic == 128);
    // Measure actual submissions and retirements, including offscreen work.
    // Repeated MPO presentations are accounted separately by the DPU.
    osPlanes.nativeQueued=tiles266.clears+tiles266.draws;
    osPlanes.nativeCompleted=tiles266.retired;
    static_assert(sizeof(tiles266)==32*sizeof(LONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Attachments266", REG_BINARY,
                          &tiles266,sizeof tiles266);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Nv268",REG_BINARY,
                          &nv268,sizeof nv268);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"WindowsPlanes", REG_BINARY,
                          &osPlanes,sizeof osPlanes);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Runtime266", REG_BINARY,
                          &n.runtime266,sizeof n.runtime266);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Tuning266", REG_BINARY,
                          &n.tune266,sizeof n.tune266);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Orientation266", REG_BINARY,
                          &s.rotationLog,sizeof s.rotationLog);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Panel266", REG_BINARY,
                          &panelStats, sizeof(panelStats));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"RenderAudit", REG_BINARY,
                          &renderAudit, sizeof renderAudit);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"LocationFailures", REG_BINARY,
                          locationFailures, sizeof locationFailures);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"UploadKinds", REG_BINARY,
                          uploadKinds, sizeof uploadKinds);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Sources279",REG_BINARY,
                          sources279,sizeof sources279);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"MapGroups", REG_BINARY,
                          mapGroups, sizeof mapGroups);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Origins", REG_BINARY,
                          broker::origins, sizeof broker::origins);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"FirstIssues", REG_BINARY,
                          broker::issues, sizeof broker::issues);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Residency", REG_BINARY,
                          broker::residency, sizeof broker::residency);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Retirement", REG_BINARY,
                          &retirement, sizeof(retirement));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"PagingTime", REG_BINARY,
                          paging, sizeof paging);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"StagingGroups", REG_BINARY,
                          broker::staging, sizeof broker::staging);
    const auto &tune = n.power.thermal;
    U temp[] = {tune.rounds, tune.attempts, tune.recovered, tune.missed, tune.last, tune.first};
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Temperature", REG_BINARY,
                          temp, sizeof temp);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"PhaseTicks", REG_BINARY,
                          n.phases, sizeof n.phases);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"CompletionIrq", REG_BINARY,
                          &n.irq, sizeof n.irq);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Drain268",REG_BINARY,
                          &n.drain268,sizeof n.drain268);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Session269",REG_BINARY,
                          &n.session269,sizeof n.session269);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"End270",REG_BINARY,
                          &n.end270,sizeof n.end270);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Load268",REG_BINARY,
                          &n.load268,sizeof n.load268);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Heat274",REG_BINARY,
                          &g273::sensor.extra,sizeof g273::sensor.extra);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Trip273",REG_BINARY,
                          &g273::log,sizeof g273::log);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Pulse273",REG_BINARY,
                          &n.pulse272.log,sizeof n.pulse272.log);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Wake268",REG_BINARY,
                          &n.wake268,sizeof n.wake268);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"DisplayIrq267",REG_BINARY,
                          &n.panelIrq,sizeof n.panelIrq);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Routes280",REG_BINARY,
                          &routes276,sizeof routes276);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"DeferredStarts279",REG_DWORD,
                          &deferredStarts279,sizeof deferredStarts279);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Recheck280",REG_BINARY,
                          &recheck280,sizeof recheck280);
    U fault=faultSite275;
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"FirstFault280",REG_DWORD,&fault,sizeof fault);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Geometry280",REG_BINARY,
                          &geometry275,sizeof geometry275);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Panel274",REG_BINARY,
                          &n.panel274.log,sizeof n.panel274.log);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Gap279",REG_BINARY,
                          &n.panel274.gap,sizeof n.panel274.gap);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Recovery267",REG_BINARY,
                          &n.recovery,sizeof n.recovery);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Timeout267",REG_BINARY,
                          &n.timeout267.log,sizeof n.timeout267.log);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Deadline267",REG_BINARY,
                          &n.scheduler.deadline,sizeof n.scheduler.deadline);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"DrawCut267",REG_BINARY,
                          &n.scheduler.cuts,sizeof n.scheduler.cuts);
    g267::FlightLog::Record flight{};
    if(n.history267.collect(0,&flight,sizeof flight))
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Flight267",REG_BINARY,
                              &flight,sizeof flight);
    if(n.adapter.space.ledger){
        static_assert(umaClientPages==clientPages);
        struct { Page limit; UmaCounters data; } memory{clientPages,{}};
        if(n.adapter.space.ledger->usage.sample(memory.data))
            RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Uma274",REG_BINARY,
                                  &memory,sizeof memory);
        auto &domain=n.adapter.space.ledger->domains;
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Permission271",REG_BINARY,
                              &domain.permission,sizeof domain.permission);
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Window271",REG_BINARY,
                              &n.window271,sizeof n.window271);
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Roots267",REG_BINARY,
                              &domain.roots,sizeof domain.roots);
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Domains267",REG_BINARY,
                              &domain.log,sizeof domain.log);
    }
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Flow267",REG_BINARY,
                          &n.flow,sizeof n.flow);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"FlipDispatch", REG_BINARY,
                          &n.flip, sizeof n.flip);
    recordDisplay();
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"SequenceStats", REG_BINARY,
                          &sequences, sizeof sequences);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Ownership", REG_BINARY,
                          &n.ownership, sizeof n.ownership);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Inputs", REG_BINARY,
                          s.samples, sizeof s.samples);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Traffic", REG_BINARY,
                          s.traffic, sizeof s.traffic);
    auto &screen = n.display;
    U waits[] = {screen.rejected, screen.resumed, screen.replaced, screen.expired};
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Waiting", REG_BINARY,
                          waits, sizeof waits);
    auto &stats = n.display.stats;
    static_assert(sizeof(stats) == 18 * sizeof(LONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"SourceStats", REG_BINARY,
                          &stats, sizeof stats);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"ShaderReports", REG_BINARY,
                          s.shaderReports, sizeof s.shaderReports);
    // Snapshot scalar pressure counters even after the 600 history blocks
    // have filled. Last open-adapter observation survives teardown.
    if(!closed && s.catalog){
        const auto &pool=*s.catalog;
        U point[]={pool.capacity(),broker::entries+pool.reserved*pool.bankSize,
            pool.requests,pool.hits,pool.consumed,pool.rejected,
            pool.pending,pool.abandoned,pool.exhausted,pool.large,pool.invalid,
            pool.evictions,s.catalogMisses,s.slotMisses,s.liveShaders,s.peakShaders};
        static_assert(sizeof(point)==64);
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"ShaderPool274",
                              REG_BINARY,point,sizeof point);
    }
    if (!closed && s.catalog)
        if (auto bytes = s.catalog->sampleBytes())
            RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"ShaderSamples",
                                  REG_BINARY, s.catalog->samples, bytes);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"ResourceReports", REG_BINARY,
                          s.resourceReports, sizeof s.resourceReports);
    static_assert(sizeof(s.submissions) == 9 * sizeof(LONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Submissions", REG_BINARY,
                          &s.submissions, sizeof s.submissions);
    U states[] = {s.samplerInfo, s.dwmSamplerInfo};
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Sampler", REG_BINARY,
                          states, sizeof states);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Errors", REG_BINARY,
                          s.errors, sizeof s.errors);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Creation", REG_BINARY,
                          creation, sizeof creation);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Startup", REG_BINARY,
                          &n.startup, sizeof n.startup);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"Progress", REG_BINARY, &t,
                          sizeof t);
}
NTSTATUS initializeDriver(PDRIVER_OBJECT driver, PUNICODE_STRING key) {
    auto &d = callbacks;
    d.Version = DXGKDDI_INTERFACE_VERSION;
    pnp(d);
    registerModes(d);
    registerCaps(d);
    registerClock(d);
    registerMemory(d);
    rawPaging = d.DxgkDdiBuildPagingBuffer;
    d.DxgkDdiBuildPagingBuffer = pagingWithRetirement;
    registerPath(d);
    registerDisplay(d);
    d.DxgkDdiSetVidPnSourceAddress = [](HANDLE h, const DXGKARG_SETVIDPNSOURCEADDRESS *r) -> NTSTATUS {
        if (stopGate266.closing)
            return STATUS_DEVICE_NOT_READY;
        if (!h || node(h).trace.stage != 20)
            return setSource(h, r);
        auto &n = node(h);
        if (n.stopping || n.failed || n.scheduler.failed || n.scheduler.resetting || stopGate266.closing)
            return STATUS_DEVICE_NOT_READY;
        auto status = queuePrimary(n, r);
        if (NT_SUCCESS(status)) {
            // A MMIO flip can arrive at DIRQL with the GPU idle. Wake
            // through dispatch, never wait or render from this callback.
            InterlockedIncrement(&n.flip.requests);
            InterlockedCompareExchange64(&n.submittedAt, LONG64(n.bus.now()), 0);
            if (!InterlockedExchange(&n.flip.pending, 1))
                n.callbacks.dpc(n.callbacks.handle);
        }
        return status;
    };
    createDevice = d.DxgkDdiCreateDevice;
    createContext = d.DxgkDdiCreateContext;
    d.DxgkDdiCreateDevice = observeDevice;
    d.DxgkDdiCreateContext = observeContext;
    observeCalls(d);
    return DxgkInitialize(driver, key, &d);
}
} // namespace zorn::desktop::mini
extern "C" NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING key) {
    return zorn::desktop::mini::initializeDriver(driver, key);
}
