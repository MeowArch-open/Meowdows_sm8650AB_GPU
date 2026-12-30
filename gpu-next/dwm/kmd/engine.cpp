#include "../../../gpu273/policy273.h"
#include "adapter.h"
#include "../../../gpu267/authorize.h"
#include "../control.h"
#include "dpu.h"
#include "../../../gpu266/primary266.h"
#include "../../../gpu266/physical.h"
#include "../../../gpu266/tickets.h"
#include "../../../gpu266/demand.h"
#include "../../../gpu266/cadence.h"
#include "../../../gpu266/scanclock.h"
#include "../../../gpu266/kick266.h"
#include "../../../gpu266/fixture.h"
#include "../../../gpu266/held.h"
#include "../../../gpu266/bandwidth.h"
#include "../../../gpu239/ubwc.h"
#include "../../../gpu266/attachment.h"
#include "../plane_order.h"
#include <aux_klib.h>
#include "../../../stable152/src/api.h"
namespace zorn::desktop::mini {
namespace hw {
#include "dwm_handoff.inc"
#include "clock.inc"
}
#include "../../../gpu267/display_irq.inc"
namespace { bool checkDevice(Node &); }
#include "interrupt.inc"
void registerClock(DRIVER_INITIALIZATION_DATA &d) {
    d.DxgkDdiCalibrateGpuClock = hw::calibrate;
    d.DxgkDdiSetStablePowerState = hw::stable;
    d.DxgkDdiFormatHistoryBuffer = hw::history;
}
bool Bus::open() {
    for (U i = 0; i < 4; i++) {
        PHYSICAL_ADDRESS pa{};
        pa.QuadPart = screen::blocks[i];
        base[i] = static_cast<PULONG>(MmMapIoSpaceEx(
            pa, pageBytes, (i == screen::iface && !panelAssigned ? PAGE_READONLY : PAGE_READWRITE) | PAGE_NOCACHE));
        if (!base[i])
            return false;
    }
    return true;
}
void Bus::close() {
    for (auto &p : base)
        if (p) {
            MmUnmapIoSpace(p, pageBytes);
            p = nullptr;
        }
}
#include "display.inc"
bool ownsDsi(Node &n){return scanout::assigned(n,0xae94000,pageBytes,true);}
namespace {
RESULT131 warm;

static constexpr SIZE_T panelBytes = sizeof(PanelOutput<Bus>);
alignas(PanelOutput<Bus>) static UCHAR panelStore[panelBytes];
// Each phase reads ordinary, non-destructive status registers. The ARM64
// WDK READ_REGISTER_ULONG emits a DSB SY for every load. Fence the groups
// instead. Finish the health checks before any access to the GX CP page.
// Faults and CB state are live on every call. TLBI and doorbells are separate.
struct Split { Fence faults, routes, banks; };
static bool deviceState(U pa, Node *node = nullptr, Split *t = nullptr, bool recent = false) {
    auto read = [](U bank, U off) {
        return READ_REGISTER_NOFENCE_ULONG(hw::map[bank] + off / 4);
    };
    using namespace hw;
    // Sample AO busy as part of the calibrated health group. Its busy bit
    // by itself is normal under load and doesn't imply a fault.
    U gx = read(GMU, 0x340);
    (void)read(AO, 0xc30);
    if ((gx & 3) || (read(AO, 0xc4c) & 1) || (read(CB, 0x58) & ~0x600U) ||
        read(MMU, 0x48) || read(GMU, 0) || (read(AO, 0xc14) & 0x29) ||
        (read(GMU, 0x648) & 0x800000) || (read(CB1, 0x58) & ~0x600U))
        return false;
    _DataSynchronizationBarrier();
    if (t) t->faults = node->bus.now();
    // The graphics worker never rewrites stream routing. The bounded
    // audit below covers only the seven immutable MMU control / stream
    // registers. The global fault register above is always sampled.
    if (!recent && ((read(MMU,0) & ~0xf0000U) != 0x200406 || read(MMU,0x800) != 0x80000005 ||
        read(MMU,0xc00) != 1 || read(MMU,0x804) != 0x80000000 || read(MMU,0xc04) ||
        read(MMU,0x808) != 0x80000001 || read(MMU,0xc08)))
        return false;
    if (t) t->routes = recent ? t->faults : node->bus.now();
    const Page root=(node && node->hardware.adapter) ? node->hardware.ttbr : Page(pa)+136*pageBytes;
    if(!root || (root&4095) || root>=0xb00000000ull)return false;
    for (U bank = CB; bank <= CB1; ++bank)
        if ((read(bank,0) & 0x1f1) != (0x1127 & 0x1f1) ||
            read(bank,0x20) != (bank==CB ? U(root) : pa) ||
            read(bank,0x24) != (bank==CB ? U(root>>32) : 0x10000u) ||
            (read(bank,0x30) & 0x80ffbf) != (0x803520 & 0x80ffbf) ||
            (read(bank,0x38) & 0xffffff) != 0x04ff44)
            return false;
    _DataSynchronizationBarrier();
    if (t) t->banks = node->bus.now();
    return !(read(RBBM, 0x804) & ~(0x28001U | U(completion::allowed)));
}
bool checkDevice(Node &n) {
    _DataSynchronizationBarrier();
    bool ok = deviceState(hw::addr,&n);
    _DataSynchronizationBarrier();
    return ok;
}
// Startup runs before Engine::owner is installed. Pass the actual node
// explicitly so even the first hardware check has valid counter storage.
bool ownsDevice(Node &n, Fence since = 0) {
    auto start = n.bus.now();
    // PASSIVE_LEVEL graphics work on this node's exclusive ring only.
    // No cache for startup, idle, paging, preemption, teardown or a late
    // job. A skipped read never extends the audit period. Time is in
    // 100 ns units. Also limit the number of checks if the clock stalls.
    // Bound repeated checks of the seven constant stream routes to
    // one 120 Hz scan at most, and only with proven interrupt progress.
    // The age of the actual in-flight job and every dynamic fault test
    // retain the strict path. Never extend a window on a cache hit.
    auto &q=n.commands.queue;
    auto &grant=q.grant269;
    const bool inside=!since && grant.start;
    const bool proven = (since || inside) && n.commands.queue.signalIrq && n.irq.live && !n.irq.reason &&
                        n.epoch267.gpuReady(n.irq) && n.commands.queue.serial - n.irq.last < 64;
    const Fence period = proven ? 80000 : 20000;
    const bool work = since && start >= since && start - since < 20000 &&
                      n.trace.stage == 20 && !n.stopping && !stopGate266.closing && !n.preempt &&
                      !n.failed && !n.scheduler.failed;
    const bool eligible=inside && proven && n.trace.stage==20 && !n.stopping &&
        !stopGate266.closing && !n.preempt && !n.failed && !n.scheduler.failed &&
        n.scheduler.servicing==1 && !n.scheduler.resetting && !n.scheduler.deadline.held &&
        !n.adapter.space.lost && !q.lost && !q.recording && !q.chain && q.surface &&
        q.lastTick==grant.start && !q.count && q.read==q.write && q.retired==q.lastSignal;
    const bool scoped=eligible && grant.recent(start,n.auditedAt,n.previousCheck,n.checksLeft);
    const bool recent = scoped || (work && (proven || n.checksLeft <= 15) && n.checksLeft && n.auditedAt &&
                        start >= n.previousCheck && start >= n.auditedAt &&
                        start - n.auditedAt < period);
    Split split{};
    _DataSynchronizationBarrier();
    bool good = deviceState(hw::addr, &n, &split, recent);
    _DataSynchronizationBarrier();
    auto end = n.bus.now();
    if(inside){
        ++n.session269.audits;
        n.session269.saved+=scoped;
        if(scoped && !grant.proof)--n.checksLeft;
        grant.observe(start,end,eligible,good,scoped);
        if(!good || !eligible || !grant.start)n.checksLeft=0;
    }
    if (since) {
        n.previousCheck = start;
        if (!good || !work || end < start || end - start >= 20000) {
            n.checksLeft = 0;
        } else if (recent) {
            --n.checksLeft;
            n.flip.wideReuses += proven;
        } else {
            n.auditedAt = start;
            n.checksLeft = proven ? 63 : 15;
            n.flip.wideAudits += proven;
        }
    }
    if (good) {
        auto &p = n.phases[recent];
        ++p.calls;
        p.faults += U(split.faults - start);
        p.routes += U(split.routes - split.faults);
        p.banks += U(split.banks - split.routes);
        p.irq += U(end - split.banks);
    }
    auto elapsed = U((end - start) / 10);
    auto &v = n.ownership;
    InterlockedIncrement(&v.calls);
    InterlockedExchangeAdd(&v.totalUs, LONG(elapsed));
    if (elapsed >= 100)
        InterlockedIncrement(&v.over100us);
    if (elapsed >= 1000)
        InterlockedIncrement(&v.over1ms);
    return good;
}
bool owns(void *arg) {
    return arg && ownsDevice(*static_cast<Node *>(arg));
}
bool idle(void *arg) {
    return owns(arg) && hw::idle(&warm, hw::rd(hw::CP, 0x1c));
}
bool prepare(Node &n) {
    n.trace.stage = 10;
    if ((n.trace.detail = hw::attach()) || !ownsDevice(n) || !hw::idle(&warm, 32))
        return false;
    hw::progress(&warm, hw::map[hw::DATA]);
    if (!hw::markers(&warm, 2) || warm.shadow != 32)
        return false;
    if ((n.trace.detail = hw::tables(hw::map[hw::MEM], hw::addr + 136 * pageBytes)))
        return false;
    for (U seq = 3; seq <= 4; seq++) {
        n.trace.stage = 8 + seq;
        n.trace.detail = hw::renderBatch(&warm, hw::addr, hw::map[hw::MEM], seq, nullptr, 1);
        if (n.trace.detail)
            return false;
    }
    return true;
}
bool allocate(Node &n, U index) {
    PHYSICAL_ADDRESS lo{}, hi{}, skip{};
    lo.QuadPart = 0x80000000;
    hi.QuadPart = screen::gop - 1;
    auto &ptr = n.memory[index];
    ptr = MmAllocateContiguousMemorySpecifyCache(pm4::planeBytes, lo, hi, skip, MmNonCached);
    if (!ptr)
        return false;
    PMDL mdl = IoAllocateMdl(ptr, pm4::planeBytes, FALSE, FALSE, nullptr);
    if (!mdl)
        return false;
    MmBuildMdlForNonPagedPool(mdl);
    static DRIVER_INITIALIZATION_DATA mem;
    registerMemory(mem);
    Header header{resourceMagic, width, height, row, 87, 0, primaryImage};
    DXGK_ALLOCATIONINFO info{};
    DXGKARG_CREATEALLOCATION create{};
    info.pPrivateDriverData = &header;
    create.pPrivateDriverData = &header;
    info.PrivateDriverDataSize = create.PrivateDriverDataSize = sizeof header;
    create.NumAllocations = 1;
    create.pAllocationInfo = &info;
    auto status = mem.DxgkDdiCreateAllocation(&n.adapter, &create);
    if (NT_SUCCESS(status)) {
        n.targets[index] = info.hAllocation;
        DXGKARG_BUILDPAGINGBUFFER args{};
        args.Operation = DXGK_OPERATION_MAP_APERTURE_SEGMENT;
        auto &m = args.MapApertureSegment;
        m.hAllocation = info.hAllocation;
        m.SegmentId = 1;
        m.OffsetInPages = clientPages + index * scanPages;
        m.NumberOfPages = scanPages;
        m.pMdl = mdl;
        status = mem.DxgkDdiBuildPagingBuffer(&n.adapter, &args);
    }
    IoFreeMdl(mdl);
    n.trace.detail = status;
    return NT_SUCCESS(status);
}
void wake(void *self) {
    auto &n = *static_cast<Node *>(self);
    KeSetEvent(&n.event, IO_NO_INCREMENT, FALSE);
}
bool complete(void *self, U fence, bool good) {
    auto &n = *static_cast<Node *>(self);
    n.trace.events++;
    return good ? notifyCompletion(n.callbacks, fence, n.scheduler.failed)
                : notifyWindows(&n.callbacks, fence, false);
}
bool retrace(void *self, U offset) {
    auto &n = *static_cast<Node *>(self);
    const bool ok = scanout::notify(n, offset);
    if (ok) {
        ++n.scan.vsyncs;
        n.scan.lastAddress = offset;
        n.scan.lastFlip = n.display.flips;
    } else {
        ++n.scan.failures;
    }
    return ok;
}
BOOLEAN NTAPI preempted(void *self) {
    auto &n = *static_cast<Node *>(self);
    if (n.scheduler.failed)
        return FALSE;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA irq{};
    // Recheck at DIRQL. A submission that won before this cut belongs
    // to this prefix. Defer until the worker resolves it. Later submissions
    // belong to the following epoch and cannot launch inside this callback.
    if (InterlockedCompareExchange(&n.scheduler.outstanding, 0, 0))
        return TRUE;
    irq.InterruptType = DXGK_INTERRUPT_DMA_PREEMPTED;
    irq.DmaPreempted.PreemptionFenceId = n.preemptionId;
    irq.DmaPreempted.LastCompletedFenceId = U(n.scheduler.completed);
    n.trace.preempts++;
    InterlockedExchange(&n.preempt, 0);
    n.callbacks.interrupt(n.callbacks.handle, &irq);
    n.callbacks.dpc(n.callbacks.handle);
    return TRUE;
}
__declspec(noinline) bool dispatchSource(Node &n) {
    if (n.submittedAt) {
        Fence stamp = Fence(InterlockedExchange64(&n.submittedAt, 0));
        Fence now = n.bus.now();
        if (stamp && now >= stamp) {
            U delay = U((now - stamp) / 10);
            ++n.flip.arrivals;
            n.flip.delayUs += delay;
            if (delay > n.flip.maxUs) n.flip.maxUs = delay;
            n.flip.over1ms += delay > 1000;
        }
    }
    return scanout::promote(n);
}
// Only the display worker can take the old front as a source. A normal
// queued presentation already replaces it and always takes precedence.
__declspec(noinline) void retireFront(Node &n) {
    auto &d = n.display;
    auto base = extension.front[0];
    if (!base || d.request || !d.managed || scanout::depth() || scanout::stream.writing)
        return;
    auto wanted = [](Object *o) {
        if (!o) return false;
        auto h = o->handle;
        return h && ReadPointerAcquire(&retiring[ULONG_PTR(h) & (objectLimit - 1)]) == h;
    };
    bool move = wanted(base);
    bool drop=move;
    for (U i=1;i<g266::maxLayers;++i)drop|=wanted(extension.front[i]);
    if (!drop)
        return;
    auto &next = n.nextSource;
    if (InterlockedCompareExchange(&next.state, -1, 0))
        return;
    if (!InterlockedCompareExchange(&d.request, -1, 0)) {
        if (reserveScan(*base)) {
            // A revoked foreground alone only requires a fresh base
            // binding. Losing the base retires the entire plane set.
            extension.parking = move;
            if (move) {
                InterlockedIncrement(&retirement.parks);
            } else {
                d.sourceOffset = d.latchedOffset;
                d.requestedBase = d.latchedBase;
                InterlockedIncrement(&retirement.drops);
            }
            d.source = base;
            d.copy = 0;
            InterlockedExchange(&d.request, LONG(d.count + 1));
        } else {
            InterlockedExchange(&d.request, 0);
        }
    }
    InterlockedExchange(&next.state, 0);
}
// Sample only the private queue on the single producer. Keep the last
// completed prefix if a later service call stalls before it can publish.
static void checkpoint267(Node &n,bool failed){
    auto &q=n.commands.queue;
    const Fence now=n.bus.now();
    const U flags=U(failed)|(U(q.lost)<<1)|(U(q.recording)<<2)|(U(q.signalIrq)<<3)|
                  (U(n.scheduler.failed!=0)<<4)|(U(n.adapter.space.lost)<<5)|(U(n.scheduler.deadline.held!=0)<<6);
    const U state=flags|(q.observed267<<8)|(q.count<<16);
    if(!failed && n.sampledSerial267==q.serial && n.sampledState267==state &&
       now>=n.sampledAt267 && now-n.sampledAt267<1000000)return;
    n.sampledSerial267=q.serial;n.sampledState267=state;n.sampledAt267=now;
    const Fence since=q.count && q.head<slots?q.active[q.head].since:now;
    Fence age=now>=since?(now-since)/10:0;
    n.history267.save({q.serial,U(q.retired),U(q.retired>>32),q.read,q.write,q.count,q.head,
        age>~U(0)?~U(0):U(age),q.observed267,U(n.irq.events),U(n.irq.dpcs),
        U(n.scheduler.outstanding),flags,U(n.preempt),q.lateCompletions,q.expiryChecks});
}
bool process(Node &n, bool firstProbe) {
    auto &s = n.scheduler;
    if(s.deadline.held || s.cutSignal){
        if(!service(s,n.bus.now(),true) || s.failed)return false;
        // Deliver an acknowledged withdrawal in this same wake. Display
        // staging must not insert a second packet behind a conditional IB.
        if(s.deadline.held || s.cutSignal || s.resetting)return true;
    }else{
        if (!scanout::serviceTail266(n.bus) || s.failed || !dispatchSource(n)) return false;
        retireFront(n);
        if (!service(s,n.bus.now(),firstProbe) || s.failed)return false;
        if(s.deadline.held || s.resetting)return true;
    }
    if (InterlockedCompareExchange(&n.preempt, 0, 0) == 2 && !s.entering &&
        !n.commands.queue.count) {
        for (auto &j : s.jobs)
            if (j.state)
                return true;
        // No application bank may remain reachable when Dxgkrnl is
        // notified. Do the actual TLB handshake here, outside DIRQL.
        {
            Lock guard(n.adapter);
            auto rc=authorize(n.commands,0,nullptr,0);
            if(rc==pm4::Result::Busy)return true;
            if(rc!=pm4::Result::Ready)return false;
        }
        BOOLEAN delivered = FALSE;
        auto &c = n.callbacks;
        return NT_SUCCESS(c.sync(c.handle, preempted, &n, 0, &delivered)) && delivered;
    }
    return true;
}
// Bounded diagnostics for a blank screen where SCM cannot be used.
// Observe each selected completed flip once, even if Windows has queued the
// next request. Only this thread can release the held private front buffer.
void sampleScan(Node &n) {
    auto &d = n.display;
    const U f = d.flips;
    if (!f || f > 600 || d.front >= privateSlots || d.started ||
        d.entries[d.front].state != Held || !n.memory[d.front])
        return;
    const U i = f <= 4 ? f - 1 : f == 8 ? 4 : f == 32 ? 5 : f == 120 ? 6 : f == 600 ? 7 : 8;
    if (i >= 8 || n.scan.samples[i].flip)
        return;
    auto &s = n.scan.samples[i];
    s.sourceOffset = d.latchedOffset;
    s.front = d.front;
    s.dwm = !!d.origin;
    s.routed = scanout::route(n.panel->panel.current,scanout::state.live);
    if (extension.front[0]) {
        // Never sample stale private pages or map user PFNs from the worker.
        s.flip = f;
        return;
    }
    auto pixels = static_cast<const volatile U *>(n.memory[d.front]);
    KeMemoryBarrier();
    U hash = 2166136261u, previous = 0, count = 0, nonblack = 0, changed = 0;
    for (U y = 40; y < height; y += 80) {
        for (U x = 40; x < width; x += 80) {
            const U rgb = pixels[y * width + x] & 0xffffffu;
            nonblack += !!rgb;
            changed += count && rgb != previous;
            hash = (hash ^ rgb) * 16777619u;
            previous = rgb;
            ++count;
        }
    }
    n.trace.readbackBytes += count * sizeof(U);
    s.nonblack = nonblack;
    s.changed = changed;
    s.hash = hash;
    KeMemoryBarrier();
    s.flip = f;
}
// User requests one diagnostic frame via an SCM control. File creation is
// exclusive in the administrator-owned Windows directory. The worker owns the
// panel for the whole operation and never samples a pending flip.
void captureFrame(Node &n) {
    auto &d = n.display;
    if (extension.front[0] || !n.scheduler.capture || d.front >= privateSlots || d.started || d.request ||
        d.entries[d.front].state != Held || n.trace.captureCount ||
        !n.panel->panel.route(d.entries[d.front].physical))
        return;
    if (InterlockedCompareExchange(&n.scheduler.capture, 0, 1) != 1)
        return;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\SystemRoot\\ZornDwm280.bgra");
    OBJECT_ATTRIBUTES obj;
    InitializeObjectAttributes(&obj, &name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, nullptr,
                               nullptr);
    HANDLE file = nullptr;
    IO_STATUS_BLOCK io{};
    auto rc = ZwCreateFile(&file, FILE_WRITE_DATA | SYNCHRONIZE, &obj, &io, nullptr,
                           FILE_ATTRIBUTE_NORMAL, 0, FILE_CREATE,
                           FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, nullptr, 0);
    if (!NT_SUCCESS(rc))
        return;
    KeMemoryBarrier();
    rc = ZwWriteFile(file, nullptr, nullptr, nullptr, &io, n.memory[d.front], pm4::planeBytes,
                     nullptr, nullptr);
    if (NT_SUCCESS(rc)) {
        n.trace.readbackBytes += io.Information;
        if (io.Information == pm4::planeBytes)
            n.trace.captureCount++;
    }
    ZwClose(file);
}
#include "meter.inc"
#include "dvfs.inc"
// Sample private queue state only on the consumer, between process() calls.
// This certifies command retirement, not a panel latch, rail collapse or reset.
static bool workerStop266(Node &n) {
    auto &g = stopGate266;
    if (!g.closing || !InterlockedCompareExchange(&g.closing, 0, 0))
        return false;
    auto &s = n.scheduler;
    auto &q = n.commands.queue;
    if (n.failed || s.failed || q.lost) {
        InterlockedCompareExchange(&g.result, StopGate266::Fault, StopGate266::Waiting);
        return true;
    }
    if (g.result != StopGate266::Waiting)
        return true;
    if (s.servicing || s.entering || s.outstanding || n.preempt || q.count || q.recording ||
        scanout::stream.writing || scanout::posted266.paused || scanout::tail266.live)
        return false;
    InterlockedCompareExchange(&g.result, StopGate266::Drained, StopGate266::Waiting);
    return true;
}
// Worker-only. Sleep longer only immediately after consecutive *real*
// idle retraces. No extrapolated VSync, new IRQ, or lease operation.
struct IdleRetrace {
    Fence lastStart, edge;
    U frame, delivered, ready;
    // Time units: 100 ns. Keep the existing 1.5 ms probe around edges.
    U wait(bool quiet,Fence start,Fence now,U ac,U vblank,Fence powerDue,Fence meterDue) {
        constexpr U plain=15000;
        if (!quiet || now<start || now-start>10000 || !start) {
            *this={};
            return plain;
        }
        const Fence previous=lastStart;
        const U frames=ac-frame, reports=vblank-delivered;
        frame=ac;
        delivered=vblank;
        lastStart=start;
        if (!previous || previous>=start || start-previous>70000) {
            edge=ready=0;
            return plain;
        }
        if (!frames && !reports)
            return plain;
        // The sample preceding a new observed edge is a conservative
        // lower bound on its time. Reject missed frames or late service.
        if (frames!=1 || reports!=1 || start-previous>30000) {
            edge=ready=0;
            return plain;
        }
        if (!edge || start-edge<60000 || start-edge>110000)
            ready=0;
        else if (ready<2)
            ++ready;
        edge=start;
        if (ready<2 || powerDue<=now || meterDue<=now)
            return plain;
        Fence span=70000-(now-previous);
        if (span>50000) span=50000;
        if (span>powerDue-now) span=powerDue-now;
        if (span>meterDue-now) span=meterDue-now;
        return span>plain ? U(span) : plain;
    }
};
static bool idleRetraceReady(Node &n) {
    auto &q=n.commands.queue;
    auto &s=n.scheduler;
    auto &d=n.display;
    auto &p=n.power;
    auto &v=scanout::voter;
    return n.trace.stage==20 && n.trace.sourceHz==120 && d.enabled &&
           d.front<privateSlots && !d.started && !d.request && !d.copy &&
           !n.stopping && !n.failed && !n.preempt && !s.failed && !s.entering &&
           !s.outstanding && !s.capture && !q.count && !q.lost && !q.recording &&
           !n.irq.pending && !n.flip.pending && !n.submittedAt && !n.nextSource.state &&
           !scanout::collecting266 && !scanout::stream.writing && !scanout::depth() &&
           !scanout::marker.dma && !scanout::compression.signal && !extension.parking &&
           v.state==g266::Voter::Ready && !v.low && !p.channel.error &&
           !p.channel.pending && !p.thermal.retry;
}
void NTAPI threadMain(void *arg) {
    auto &n = *static_cast<Node *>(arg);
    // Only the worker owns this synchronization timer. A submission, stop or
    // preemption event must always be able to interrupt the timeout.
    auto timer = ExAllocateTimer(nullptr, nullptr, EX_TIMER_HIGH_RESOLUTION);
    PVOID objects[] = {&n.event, timer};
    auto &p = n.pacing;
    p.highResolution = timer != nullptr;
    Fence checked = 0, retried = 0;
    bool firstProbe = false;
    IdleRetrace retraceWait{};
    U streak = 0;
    while (!InterlockedCompareExchange(&n.stopping, 0, 0)) {
        if(n.scheduler.resetting || n.timeout267.phase()!=g267::Timeout::Running){
            if(n.failed || n.scheduler.failed || n.timeout267.phase()==g267::Timeout::Failed)break;
            n.timeout267.hold();
            firstProbe=false;checked=retried=0;streak=0;retraceWait={};
            // Restart, failure and stop all signal this event. Avoid
            // 0.5 ms polling while VidMm purges old address mappings.
            LARGE_INTEGER parked{};
            parked.QuadPart=-100000;
            KeWaitForSingleObject(&n.event,Executive,KernelMode,FALSE,&parked);
            continue;
        }
        if (workerStop266(n))
            break;
        auto start = n.bus.now();
        const bool ok267=process(n,firstProbe) && (n.scheduler.deadline.held ||
                             n.scheduler.cutSignal || n.scheduler.resetting || scanout::desktopProbe(n));
        checkpoint267(n,!ok267);
        if (!ok267) {
            // No worker remains to consume producer tickets after this exit.
            InterlockedExchange(&n.scheduler.failed, 1);
            InterlockedExchange(&n.failed, 1);
            n.trace.status = STATUS_DEVICE_HARDWARE_ERROR;
            KeSetEvent(&n.patternEvent,IO_NO_INCREMENT,FALSE);
            break;
        }
        if(n.scheduler.deadline.held){
            // Poll only when neither an IRQ nor reset/stop signalled us.
            // Do not update DVFS, advance display transfers or write WPTR.
            LARGE_INTEGER bound{};bound.QuadPart=-40000;
            KeWaitForSingleObject(&n.event,Executive,KernelMode,FALSE,&bound);
            firstProbe=false;checked=retried=0;streak=0;
            continue;
        }
        if (firstProbe) {
            ++n.recorder.probes;
            n.recorder.probeDone += n.commands.queue.retired >= checked;
            firstProbe = false;
        }
        completion::update(n);
        displayirq::update(n);
        if (!scanout::collecting266 && scanout::depth() && !n.display.request)
            KeSetEvent(&n.event, IO_NO_INCREMENT, FALSE);
        if(n.trace.stage==20)scanout::bandwidth(n.bus.now());
        sampleScan(n);
        captureFrame(n);
        auto before = n.bus.now();
        if (n.trace.stage == 20 && !n.power.channel.error &&
            (before >= n.power.next || (n.power.channel.pending && before >= n.power.poll) ||
             (n.power.thermal.retry && before >= n.power.thermal.retry))) {
            govern(n, before);
            before = n.bus.now();
        }
        if (n.trace.stage == 20 && (n.display.flips != n.recorder.page.lastFlip ||
                                    before >= n.recorder.next)) {
            observeWorker(n, before);
            before = n.bus.now();
        }
        const U cost = U((before - start) / 10);
        ++p.passes;
        p.serviceUs += cost;
        if (cost > p.peakServiceUs)
            p.peakServiceUs = cost;
        auto &q = n.commands.queue;
        // Do not arm a timer for an iteration that cannot wait. Allow
        // one extra pass if the three writebacks landed between service
        // and sleep. Even with a held RPTR this cannot spin on one head.
        // Only retire(), with live hardware checks, can deliver a fence.
        if (q.count && !n.preempt && streak < 4) {
            const auto head = q.active[q.head].signal;
            const bool fresh = checked != head;
            // After real DPC deliveries avoid probing empty hardware. A
            // writeback before sleep still wins, even if the DPC is late.
            if (fresh && q.signalIrq && n.epoch267.gpuReady(n.irq) && !pm4::completionHint(q)) {
                ++n.irq.waits;
                checked = head;
            } else if (fresh || (retried != head && pm4::completionHint(q))) {
                if (!fresh)
                    retried = head;
                checked = head;
                ++p.resamples;
                ++streak;
                firstProbe = true;
                continue;
            }
        }
        auto &pulse=n.pulse272;
        const auto depth272=scanout::depth();
        const U flags272=U(n.display.request!=0)|(U(n.display.started!=0)<<1)|
            (U(n.flip.pending!=0)<<2)|(U(n.nextSource.state!=0)<<3)|
            (U(scanout::collecting266!=0)<<4)|(U(depth272!=0)<<5)|
            (U(n.preempt!=0)<<6)|(U(n.scheduler.resetting!=0)<<7)|
            (U(n.submittedAt!=0)<<8)|(U(n.scheduler.entering!=0)<<9);
        if(n.trace.stage==20)
            pulse.sample({before,U(n.display.flips),U(scanout::state.stats.requests),
                U(n.flip.requests),q.serial,U(n.panelIrq.dpcs),U(q.count),
                U(n.scheduler.outstanding),flags272});
        const bool active = q.count || n.display.request || scanout::collecting266 || scanout::tail266.live;
        LARGE_INTEGER sleep{};
        sleep.QuadPart = q.count ? -1000 : active ? -3000 : n.display.enabled ? -15000 : -250000;
        const bool timed = timer && (active || n.display.enabled);
        const bool irqOnly = timed && q.count && g266::Runtime::waitLong(
            q.signalIrq && n.irq.live==1 && !n.irq.reason && n.epoch267.gpuReady(n.irq), U(n.irq.dpcs-n.epoch267.dpcs), U(q.serial-n.irq.last),
            n.display.request || n.flip.pending || n.nextSource.state || scanout::collecting266 ||
            scanout::tail266.live || scanout::depth() || n.preempt || n.failed || n.scheduler.failed ||
            n.stopping || stopGate266.closing || n.power.channel.pending || n.power.thermal.retry);
        const auto beforeDpc=n.irq.dpcs;
        if (irqOnly) {
            ++n.runtime266.irqWaits;
            // Event only wakes the verifier. No fence can retire without
            // the matching CP, RB and cache tags and hardware read cursor.
            sleep.QuadPart=-LONGLONG(n.tune266.delay());
        } else if(q.count && !q.signalIrq) ++n.runtime266.slowFallback;
        const bool quiet=timed && !active && idleRetraceReady(n);
        const Fence meterDue=n.recorder.next>before ? n.recorder.next : n.power.next;
        const U probe=retraceWait.wait(quiet,start,before,n.display.observed,n.scan.vsyncs,
                                       n.power.next,meterDue);
        if (quiet)
            sleep.QuadPart = -LONGLONG(probe);
        // Never use an IRQ receipt as authorization to release a layer.
        const auto powerDue268=hw::blocked?0:g268::Wake::deadline(n.power);
        const auto due268=g268::Wake::earlier(powerDue268,g268::Wake::meter(n.recorder));
        bool waitTransfer=false;
        auto &panel=n.panelIrq;
        const bool safe272=quiet && panel.healthy() && n.epoch267.panelReady(panel) &&
            !panel.pending && !panel.busy && !n.scheduler.resetting && !stopGate266.closing &&
            !rateWaiters266 && !hw::blocked && !flags272 && !n.scheduler.deadline.held &&
            !n.scheduler.cutSignal && !n.drain268.running;
        const U idle272=pulse.idle(safe272,U(panel.dpcs),panel.drained,U(-sleep.QuadPart));
        const bool longer272=safe272 && idle272>50000;
        if(longer272){
            const U delay=g273::deadline(n.trace.sourceHz,idle272);
            g273::log.longIdle+=delay>idle272;
            sleep.QuadPart=-LONGLONG(delay);
        }
        U displayWait=0;
        if(timed && panel.healthy() && n.epoch267.panelReady(panel) && !q.count && n.display.started &&
           !n.preempt && !n.stopping && !n.failed && !n.scheduler.failed &&
           !n.power.channel.pending && !n.power.thermal.retry && !n.nextSource.state &&
           !scanout::tail266.live && !scanout::collecting266 && !stopGate266.closing){
            auto &w=n.wake268;
            if(n.panel && w.clear(false,n.flip.pending ||
                    scanout::depth() || n.scheduler.outstanding || n.scheduler.entering ||
                    n.scheduler.resetting || extension.parking || rateWaiters266)){
                const auto line=n.bus.read(screen::iface,0x2b0);
                const bool started=n.bus.read(screen::iface,0xac)!=n.display.observed;
                const auto now=n.bus.now();
                auto &post=scanout::posted266;
                const bool middle=post.paused && g266::Tickets275::postedWait(
                    post.advancing,post.fromEnd,line,flags272 || hw::blocked || post.missed ||
                    n.scheduler.cutSignal || n.scheduler.deadline.held || n.drain268.running);
                if(post.paused && !middle)++w.posted;
                else if(now>=n.panel->start && due268>now) {
                    auto left=due268-now;
                    if(middle && left>6500)left=6500;
                    displayWait=w.plan(panel,started,line,n.trace.sourceHz,
                             now-n.panel->start,left,waitTransfer);
                    if(middle && displayWait)++geometry275.postedWait;
                }
                if(displayWait){
                    ++panel.waits;
                    sleep.QuadPart=-LONGLONG(displayWait);
                }
            }
        }
        if(timed && n.trace.stage==20)
            sleep.QuadPart=-LONGLONG(n.wake268.bound(U(-sleep.QuadPart),
                n.bus.now(),powerDue268,g268::Wake::meter(n.recorder)));
        // The ready prefix still passes promote(), ownership, TLBI,
        // bandwidth and the real scan checks. Never extend an armed wait.
        if(timed && scanout::collecting266 && !q.count && !n.display.request &&
           !displayWait && !n.preempt && !n.scheduler.resetting && !n.stopping &&
           !stopGate266.closing && !n.failed && !n.scheduler.failed){
            U wait=n.window271.plan(scanout::confirmed266,n.bus.now(),U(-sleep.QuadPart));
            if(!wait)continue;
            sleep.QuadPart=-LONGLONG(wait);
        }
        if(longer272 && !pulse.begin(U(panel.dpcs),panel.drained,
                panel.healthy() && !panel.pending && idleRetraceReady(n) && !n.scheduler.resetting &&
                !stopGate266.closing && !rateWaiters266 && !hw::blocked,U(-sleep.QuadPart))){
            if(pulse.seen!=U(panel.dpcs))continue;
            if(U(-sleep.QuadPart)>probe)sleep.QuadPart=-LONGLONG(probe);
        }
        if (timed)
            ExSetTimer(timer, sleep.QuadPart, 0, nullptr);
        if(pulse.waiting && (panel.pending || !panel.healthy() || U(panel.dpcs)!=pulse.dpc ||
           panel.drained!=pulse.drain || n.scheduler.outstanding || n.scheduler.entering)){
            pulse.finish(U(panel.dpcs),panel.drained,false);
            ++g273::log.latePanel;
            continue;
        }
        // Each trial has a one-shot latch for this frame. A DPC landing
        // during arming asks for a fresh poll, never a release or a second START.
        if(displayWait && n.session269.resample(panel,n.wake268,waitTransfer)){
            n.wake268.finish(panel,waitTransfer,false);
            continue;
        }
        // Close the timer-arm window for a late GPU writeback. This is
        // the same bounded retry, never a second retry on a blocked head.
        // ExSetTimer replaces any pending timer on the next timed wait.
        if (timed && q.count && !n.preempt && streak < 4 &&
            retried != checked && checked == q.active[q.head].signal &&
            (pm4::completionHint(q) || (irqOnly && n.irq.dpcs!=beforeDpc))) {
            if(irqOnly && n.irq.dpcs!=beforeDpc)++g273::log.lateGpu;
            retried = checked;
            ++p.resamples;
            ++streak;
            firstProbe = true;
            continue;
        }
        streak = 0;
        auto result = timed ? KeWaitForMultipleObjects(2, objects, WaitAny, Executive, KernelMode,
                                                       FALSE, nullptr, nullptr)
                            : KeWaitForSingleObject(&n.event, Executive, KernelMode, FALSE, &sleep);
        pulse.finish(U(panel.dpcs),panel.drained,result==STATUS_WAIT_1);
        if(displayWait)n.wake268.finish(panel,waitTransfer,result==STATUS_WAIT_1);
        if (active) {
            U duration = U((n.bus.now() - before) / 10);
            if(irqOnly){
                // An ordinary producer event cannot establish IRQ health.
                if(result==STATUS_WAIT_1 || beforeDpc!=n.irq.dpcs)
                    n.tune266.wake(result==STATUS_WAIT_1);
                if(result==STATUS_WAIT_1){
                    ++n.runtime266.timerWakes;
                    if(beforeDpc==n.irq.dpcs)pulse.watchdog(q.retired,U(beforeDpc));
                }
            }
            ++p.activeWaits;
            p.eventWakes += result == STATUS_WAIT_0;
            p.waitUs += duration;
            p.waitsOver2ms += duration > 2000;
            if (duration > p.peakWaitUs)
                p.peakWaitUs = duration;
        }
    }
    displayirq::close(n);
    scanout::stopPosted266(n.bus);
    if (timer)
        ExDeleteTimer(timer, TRUE, TRUE, nullptr);
    PsTerminateSystemThread(STATUS_SUCCESS);
}
} // namespace
#include "../../../gpu267/timeout.inc"
bool verifyWork(void *owner, Fence since) {
    return owner && ownsDevice(*static_cast<Node *>(owner), since);
}
NTSTATUS startEngine(Node &n) {
    auto &os = n.os;
    n.callbacks = {os.DeviceHandle, os.DxgkCbSynchronizeExecution, os.DxgkCbNotifyInterrupt,
                   os.DxgkCbQueueDpc};
    if (!n.callbacks.sync || !n.callbacks.interrupt || !n.callbacks.dpc ||
        !os.DxgkCbAcquireHandleData || !os.DxgkCbReleaseHandleData || !os.DxgkCbNotifyDpc)
        return STATUS_NOT_SUPPORTED;
    initialize(n.adapter, os.DxgkCbAcquireHandleData, os.DxgkCbReleaseHandleData);
    KeInitializeEvent(&n.event, SynchronizationEvent, FALSE);
    KeInitializeEvent(&n.patternEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&panelGate266, SynchronizationEvent, TRUE);
    panelAssigned=scanout::assigned(n,screen::blocks[screen::iface],pageBytes,true);
    if (!n.bus.open())
        return STATUS_INSUFFICIENT_RESOURCES;
    auto rate = n.bus.read(screen::iface, 0x2b4);
    if (rate < 0x80000001 || rate > 0x80000004)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    n.checksLeft = 0;
    n.trace.sourceHz = inheritedHz = 120 / (rate & 7);
    if (!prepare(n))
        return STATUS_DEVICE_HARDWARE_ERROR;
    Engine e{
        hw::addr,
        hw::map[hw::CB],
        reinterpret_cast<volatile Page *>(hw::map[hw::MEM] + 1024),
        &n,
        owns,
        idle,
        [](void *, U p) { return p >= hw::addr / pageBytes && p < hw::addr / pageBytes + 581; }};
    n.trace.stage = 13;
    if ((n.trace.detail = U(startMemory(n.adapter, n.hardware, e))))
        return STATUS_DEVICE_HARDWARE_ERROR;
    if (!isolateMemory(n.hardware)) {
        n.trace.detail=0x2671;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    n.adapter.space.ledger->domains.sampleTime=[]()->Fence{
        ULONG64 stamp;
        return KeQueryInterruptTimePrecise(&stamp);
    };
    Ring ring{hw::map[hw::CP], reinterpret_cast<volatile U *>(hw::map[hw::RING]),
              [](void *) { return false; }};
    n.trace.stage = 14;
    if ((n.trace.detail = U(startCommands(n.commands, n.hardware, ring, width, height))))
        return STATUS_DEVICE_HARDWARE_ERROR;
    auto &s = n.scheduler;
    n.trace.stage = 15;
    s.catalog = static_cast<broker::Catalog *>(
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(broker::Catalog), 'ciRZ'));
    if (!s.catalog)
        return STATUS_INSUFFICIENT_RESOURCES;
    using Catalog274=broker::Catalog;
    for(U i=0;i<Catalog274::banks;++i){
        auto bank=static_cast<Catalog274::Bank *>(
            ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(Catalog274::Bank),'bxRZ'));
        if(!bank)break;
        s.catalog->spare[s.catalog->reserved++]=bank;
    }
    s.encoder = &n.encoder;
    s.cutEncoder = &n.encoder.cut;
    s.encode = adreno::encode;
    // VidMm writes to the non-cached aperture are synchronized through the
    // lock/unlock callbacks. The engine cannot observe a cached CPU alias.
    s.visible = [](void *, const Binding &b, U bytes) {
        if (!bytes || b.gpu < window || Fence(b.gpu) + bytes > window + clientPages * pageBytes)
            return false;
        KeMemoryBarrier();
        return true;
    };
    s.osImports = true;
    s.watchDeadline = true;
    s.vertical = retrace;
    if (!attach(s, n.commands, 10000000, &n, wake, complete))
        return STATUS_DEVICE_HARDWARE_ERROR;
    for (U i = 0; i < privateSlots; i++) {
        n.trace.stage = 16 + i;
        if (!allocate(n, i))
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    auto &panel = *new (panelStore) PanelOutput<Bus>{{n.bus}};
    n.panel = &panel;
    n.trace.stage = 18;
    if (!configure(s, n.display, panel.bind(), n.targets, privateSlots))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    n.display.managed = true;
    if (!scanout::start(n)) return STATUS_DEVICE_HARDWARE_ERROR;
    hw::initClock();
    n.trace.clockHz = hw::timing.hz;
    openPower(n);
    n.trace.stage = 19;
    OBJECT_ATTRIBUTES obj;
    InitializeObjectAttributes(&obj, nullptr, OBJ_KERNEL_HANDLE, nullptr, nullptr);
    auto rc = PsCreateSystemThread(&n.thread, SYNCHRONIZE, &obj, nullptr, nullptr, threadMain, &n);
    if (NT_SUCCESS(rc)) {
        n.trace.stage = 20;
        KeInitializeEvent(&n.finish, NotificationEvent, FALSE);
        // Diagnostics never delay a render, a flip or the start of the GPU.
        if (!NT_SUCCESS(PsCreateSystemThread(&n.logger, SYNCHRONIZE, &obj, nullptr, nullptr,
                                             monitor, &n)))
            n.logger = nullptr;
    }
    return rc;
}
// Normal StopDevice at PASSIVE_LEVEL only. No MMIO here, no synthetic
// completions. Never hold the producer lock across a wake, callback or wait.
static void closeDma266(Node &n) {
    if (!n.thread || n.trace.stage != 20)
        return;
    auto &s = n.scheduler;
    auto &g = stopGate266;
    {
        Scheduler::Tickets guard(s);
        g.initial = s.outstanding;
        InterlockedExchange(&g.closing, 1);
    }
    const auto start = n.bus.now();
    wake(&n);
    for (U i = 0; i < 200 && !n.failed && !s.failed && !g.result; ++i) {
        if (n.bus.now() - start >= 1000000)
            break;
        ++g.sleeps;
        n.bus.sleep();
    }
    if (n.failed || s.failed)
        InterlockedExchange(&g.result, StopGate266::Fault);
    InterlockedCompareExchange(&g.result, StopGate266::Expired, StopGate266::Waiting);
    if (g.result != StopGate266::Drained) {
        InterlockedExchange(&s.failed, 1);
        InterlockedExchange(&n.failed, 1);
        n.trace.status = STATUS_DEVICE_HARDWARE_ERROR;
    }
}
void stopEngine(Node &n) {
    closeDma266(n);
    InterlockedExchange(&n.stopping, 1);
    hw::stopClock();
    if (n.logger) {
        KeSetEvent(&n.finish, IO_NO_INCREMENT, FALSE);
        ZwWaitForSingleObject(n.logger, FALSE, nullptr);
        ZwClose(n.logger);
        n.logger = nullptr;
    }
    if (n.thread) {
        wake(&n);
        ZwWaitForSingleObject(n.thread, FALSE, nullptr);
        ZwClose(n.thread);
        n.thread = nullptr;
    }
    displayirq::close(n);
    completion::close(n);
    scanout::drainQueue();
    // A normal stop leaves no client root installed, even if the last
    // Windows submission was off-screen and the panel never flipped.
    if(n.trace.stage==20 && !n.failed && !n.scheduler.failed && n.adapter.space.ledger &&
       n.commands.hardware && !n.adapter.space.withdrawn){
        Lock guard(n.adapter);
        if(authorize(n.commands,0,nullptr,0)!=pm4::Result::Ready ||
           n.hardware.ttbr!=Page(hw::addr)+136*pageBytes ||
           n.adapter.space.hw.branch!=n.hardware.engine.root-leafEntries)
            n.trace.status=STATUS_DEVICE_HARDWARE_ERROR;
    }
    closePower(n);
    const bool restored = scanout::stop(n);
    if (!restored)
        n.trace.status = STATUS_DEVICE_HARDWARE_ERROR;
    if (n.scheduler.catalog) {
        for(auto bank:n.scheduler.catalog->spare)
            if(bank)ExFreePoolWithTag(bank,'bxRZ');
        ExFreePoolWithTag(n.scheduler.catalog, 'ciRZ');
        n.scheduler.catalog = nullptr;
    }
    // The firmware can retain the amble or the CB0 root until a cold boot.
    // Never free arena or scan pages while a register can still reach them.
    n.bus.close();
    hw::release();
}
} // namespace zorn::desktop::mini
