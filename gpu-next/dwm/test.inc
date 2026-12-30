#include "buffer_copy.h"
extern "C" {
// Test runtime is single threaded. Catch a nested wait or a missed release.
static void *panelOwner266;
static LONG wait266(void *event,int reason,int mode,int alertable,void *timeout) {
    if(!event || panelOwner266 || reason || mode || alertable || timeout)__builtin_trap();
    panelOwner266=event;
    return 0;
}
static LONG signal266(void *event,LONG boost,int wait) {
    if(!event || event!=panelOwner266 || boost || wait)__builtin_trap();
    panelOwner266=nullptr;
    return 0;
}
decltype(&wait266) __imp_KeWaitForSingleObject = wait266;
decltype(&signal266) __imp_KeSetEvent = signal266;
static KIRQL acquireTickets(PKSPIN_LOCK p) {
    if (*p) __builtin_trap();
    *p=1;
    return 0;
}
static void releaseTickets(PKSPIN_LOCK p, KIRQL level) {
    if (*p!=1 || level) __builtin_trap();
    *p=0;
}
decltype(&acquireTickets) __imp_KeAcquireSpinLockRaiseToDpc = acquireTickets;
decltype(&releaseTickets) __imp_KeReleaseSpinLock = releaseTickets;
}
#include "plane.h"
#include "control.h"
#include "device.h"
#include "broker.h"
#include "kmd/adapter.h"
extern "C" bool testRuntime();
extern "C" bool testResources();
extern "C" bool allocateInKernel(const Header *group, const Header *single, U *out) {
    DXGKARG_CREATEALLOCATION a{};
    DXGK_ALLOCATIONINFO i{};
    Header one = *single, two = *group;
    a.NumAllocations = 1;
    a.Flags.Resource = 1;
    a.pAllocationInfo = &i;
    a.PrivateDriverDataSize = i.PrivateDriverDataSize = sizeof(Header);
    a.pPrivateDriverData = &two;
    i.pPrivateDriverData = &one;
    one.pitch++;
    if (ddi.DxgkDdiCreateAllocation(&adapter, &a) != STATUS_INVALID_PARAMETER)
        return false;
    one = *single;
    if (ddi.DxgkDdiCreateAllocation(&adapter, &a))
        return false;
    objects[images] = i.hAllocation;
    groups[images] = a.hResource;
    U expected = backingPages(one);
    if (renderOnly(one) && (i.FlagsWddm2.CpuVisible || expected <= linearPages(one)))return false;
    if (!a.hResource || !i.hAllocation || i.Size != expected * pageBytes)
        return false;
    *out = images + 1;
    HANDLE localOpen{};
    if (open(compositor, *out, false, localOpen))
        return false;
    auto o = adapter.views[ULONG_PTR(localOpen) & 4095].object;
    if (!o || o->image.pages != expected || !sameHeader(o->header, one))
        return false;
    if ((one.flags == bufferData || one.flags == paddedImage || one.flags == mipImage) && (o->image.w || o->image.h))
        return false;
    if (destroy(images) != STATUS_DEVICE_BUSY)
        return false;
    return close(compositor, localOpen) == STATUS_SUCCESS;
}
extern "C" bool dropInKernel() {
    return destroy(images) == STATUS_SUCCESS;
}
#include "runtime.h"
namespace proof {
using namespace zorn::desktop;
using namespace screen;
static void verifyBus(bool ok) {
    if (!ok)
        __builtin_trap();
}
struct Fake {
    U r[4][256]{};
    Fence t = 0;
    U changes = 0;
    bool stalled = false;
    void initializeBus() {
        r[iface][0x2b4 / 4] = 0x80000001;
        r[iface][0x60 / 4] = 0x1111;
        r[iface][0x284 / 4] = 9;
        r[iface][0x288 / 4] = 0x180031;
        r[iface][0x28c / 4] = 0xfffffff0;
        r[iface][0xac / 4] = ~U(0) - 200;
        r[ctl][0xf4 / 4] = 2;
        r[ctl][0x14 / 4] = 0xf0020000;
        r[ctl][0xfc / 4] = 0x30000;
        for (U i = 0; i < 2; i++) {
            r[ctl][i] = 0x100002d;
            auto p = r[pipe0 + i];
            p[0] = p[3] = 0x0c8002d0;
            p[2] = p[4] = 720 * i;
            p[5] = gop;
            p[9] = 5760;
            p[12] = 0x237ff;
            p[13] = 0x3020001;
            p[14] = 0x80000000;
        }
    }
    U read(U b, U i) {
        verifyBus(b < 4 && i < 1024 && i % 4 == 0);
        return r[b][i / 4];
    }
    void write(U b, U i, U v) {
        if (b == ctl) {
            verifyBus(i == 0x18 && v == 3 && !r[b][i / 4]);
            verifyBus(r[pipe0][5] == r[pipe0 + 1][5]);
            changes++;
        } else
            verifyBus((b == pipe0 || b == pipe0 + 1) && i == 20);
        r[b][i / 4] = v;
    }
    void barrier() {}
    Fence now() { return t; }
    void sleep() {
        t += 10000;
        if (!stalled)
            r[iface][0xac / 4]++;
        if (t % 30000 == 0)
            r[ctl][0x18 / 4] = 0;
    }
};

static Display display;
static Scheduler scheduler;
static U wakeups, completions, dpcs, retraces, lastAddress;
#ifdef ZORN_BRIDGE
static U faults;
#endif
static U fences[16];
static WindowsCallbacks callbacks;
static Context app{&producer, 0x1001, 0, false, 0}, shell{&compositor, 0x1002, 0, false, 0};
static void wake(void *) {
    wakeups++;
}
static NTSTATUS APIENTRY sync(HANDLE h, PKSYNCHRONIZE_ROUTINE fn, void *ctx, ULONG msg,
                              PBOOLEAN out) {
    if (h != &adapter || msg || adapter.lock.Count != 1)
        __builtin_trap();
    *out = fn(ctx);
    return STATUS_SUCCESS;
}
static void APIENTRY interrupt(HANDLE h, DXGKARGCB_NOTIFY_INTERRUPT_DATA *i) {
    if (h == &adapter && i->InterruptType == DXGK_INTERRUPT_CRTC_VSYNC) {
        if (i->CrtcVsync.VidPnTargetId || !display.enabled || display.front == slots)
            __builtin_trap();
        retraces++;
        lastAddress = U(i->CrtcVsync.PhysicalAddress.QuadPart);
        return;
    }
#ifdef ZORN_BRIDGE
    if (h == &adapter && i->InterruptType == DXGK_INTERRUPT_DMA_PAGE_FAULTED) {
        verifyBus(i->DmaPageFaulted.PageFaultFlags ==
                  (DXGK_PAGE_FAULT_FENCE_INVALID | DXGK_PAGE_FAULT_ADAPTER_RESET_REQUIRED) &&
                  i->DmaPageFaulted.FaultErrorCode.DeviceSpecificCode==0x273);
        faults++;
        return;
    }
#endif
    if (h != &adapter || completions >= 16 || i->InterruptType != DXGK_INTERRUPT_DMA_COMPLETED)
        __builtin_trap();
    fences[completions++] = i->DmaCompleted.SubmissionFenceId;
}
static BOOLEAN APIENTRY dpc(HANDLE h) {
    if (h != &adapter)
        __builtin_trap();
    dpcs++;
    return TRUE;
}
static Metadata priv;
static List command;
static U dma[64];
static DXGK_ALLOCATIONLIST allocated[limit];
static D3DDDI_PATCHLOCATIONLIST user[limit], patches[limit];
static D3DDDI_ALLOCATIONLIST names[limit];
static Builder b;
static RuntimeBuffers buffers{&command, sizeof command, names, limit, user, limit};
static HANDLE opens[limit];
static bool accept(Context &c, U id, bool readOnly, U n) {
    if (!n || n > limit || n != command.resources)
        return false;
    for (U i = 0; i < n; i++) {
        if (!names[i].hAllocation || names[i].hAllocation > limit ||
            !opens[names[i].hAllocation - 1])
            return false;
        auto &a = allocated[i];
        a = {};
        a.hDeviceSpecificAllocation = opens[names[i].hAllocation - 1];
        a.WriteOperation = names[i].WriteOperation;
        a.SegmentId = 1;
        auto &v = adapter.views[ULONG_PTR(a.hDeviceSpecificAllocation) & 4095];
        a.PhysicalAddress.QuadPart = v.object->image.first * pageBytes;
    }
    DXGKARG_RENDER r{};
    r.pCommand = &command;
    r.CommandLength = sizeof command;
    r.pDmaBuffer = dma;
    r.DmaSize = sizeof dma;
    r.pDmaBufferPrivateData = &priv;
    r.DmaBufferPrivateDataSize = sizeof priv;
    r.pAllocationList = allocated;
    r.AllocationListSize = n;
    r.pPatchLocationListIn = user;
    r.PatchLocationListInSize = n;
    r.pPatchLocationListOut = patches;
    r.PatchLocationListOutSize = limit;
    auto bad = r;
    bad.CommandLength--;
    if (!ddi.DxgkDdiRender(&c, &bad))
        return false;
    bad = r;
    bad.DmaSize = 4;
    if (ddi.DxgkDdiRender(&c, &bad) != STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER)
        return false;
    user[0].PatchOffset += 4;
    if (!ddi.DxgkDdiRender(&c, &r))
        return false;
    user[0].PatchOffset -= 4;
    if (packed(command)) {
        U length = command.payload.size;
        command.payload.size--;
        if (!ddi.DxgkDdiRender(&c, &r))
            return false;
        command.payload.size = length;
        auto original = allocated[1].hDeviceSpecificAllocation;
        allocated[1].hDeviceSpecificAllocation = allocated[0].hDeviceSpecificAllocation;
        if (!ddi.DxgkDdiRender(&c, &r))
            return false;
        allocated[1].hDeviceSpecificAllocation = original;
        // Neither the stage id nor the reflected slots may be substituted.
        U vs;
        __builtin_memcpy(&vs, command.payload.data, sizeof vs);
        U ps = 2;
        __builtin_memcpy(command.payload.data, &ps, sizeof ps);
        if (!ddi.DxgkDdiRender(&c, &r))
            return false;
        __builtin_memcpy(command.payload.data, &vs, sizeof vs);
        auto saved = scheduler.encode;
        scheduler.encode = nullptr;
        if (ddi.DxgkDdiRender(&c, &r) != STATUS_NOT_SUPPORTED)
            return false;
        scheduler.encode = saved;
        // A texture cannot be a vertex buffer even with valid unrelated handles.
        auto other = allocated[4].hDeviceSpecificAllocation;
        allocated[1].hDeviceSpecificAllocation = other;
        allocated[4].hDeviceSpecificAllocation = original;
        if (!ddi.DxgkDdiRender(&c, &r))
            return false;
        allocated[1].hDeviceSpecificAllocation = original;
        allocated[4].hDeviceSpecificAllocation = other;
    }
    NTSTATUS rc = ddi.DxgkDdiRender(&c, &r);
    if (readOnly)
        return rc == STATUS_INVALID_HANDLE;
    if (rc || r.pDmaBufferPrivateData != &priv + 1 || r.pPatchLocationListOut != patches + n)
        return false;
    // The user command may disappear or change immediately after Render.
    command.magic = 0;
    DXGKARG_PATCH p{};
    p.hContext = &c;
    p.SubmissionFenceId = id;
    p.pDmaBuffer = dma;
    p.DmaBufferSize = sizeof dma;
    p.DmaBufferSubmissionEndOffset =
        U(static_cast<UCHAR *>(r.pDmaBuffer) - reinterpret_cast<UCHAR *>(dma));
    p.pDmaBufferPrivateData = &priv;
    p.DmaBufferPrivateDataSize = p.DmaBufferPrivateDataSubmissionEndOffset = sizeof priv;
    p.pAllocationList = allocated;
    p.AllocationListSize = n;
    p.pPatchLocationList = patches;
    p.PatchLocationListSize = p.PatchLocationListSubmissionLength = n;
    allocated[0].PhysicalAddress.QuadPart += pageBytes;
    if (!ddi.DxgkDdiPatch(&adapter, &p))
        return false;
    allocated[0].PhysicalAddress.QuadPart += window;
    if (!ddi.DxgkDdiPatch(&adapter, &p))
        return false;
    allocated[0].PhysicalAddress.QuadPart -= pageBytes;
    if (ddi.DxgkDdiPatch(&adapter, &p))
        return false;
    allocated[0].PhysicalAddress.QuadPart -= window;
    if (packed(priv.command)) {
        c.namespaceId++;
        if (!ddi.DxgkDdiPatch(&adapter, &p))
            return false;
        c.namespaceId--;
    }
    if (ddi.DxgkDdiPatch(&adapter, &p))
        return false;
    DXGKARG_SUBMITCOMMAND x{};
    x.hContext = &c;
    x.DmaBufferSize = p.DmaBufferSize;
    x.DmaBufferSubmissionEndOffset = p.DmaBufferSubmissionEndOffset;
    x.pDmaBufferPrivateData = &priv;
    x.DmaBufferPrivateDataSize = x.DmaBufferPrivateDataSubmissionEndOffset = sizeof priv;
    x.SubmissionFenceId = id + 1;
    if (!ddi.DxgkDdiSubmitCommand(&adapter, &x))
        return false;
    x.SubmissionFenceId = id;
    if (priv.modules) {
        if (priv.modules != 2)
            return false;
        priv.keys[1] ^= 1u << 16;
        if (ddi.DxgkDdiSubmitCommand(&adapter, &x) != STATUS_INVALID_HANDLE)
            return false;
        priv.keys[1] ^= 1u << 16;
    }
    if (ddi.DxgkDdiSubmitCommand(&adapter, &x))
        return false;
    if (!ddi.DxgkDdiSubmitCommand(&adapter, &x))
        return false;
    priv.command.magic = 0;
    return true;
}
static bool prepare(Context &c, U id, bool readOnly = false) {
    return record(b, buffers, 1440, 3200) && accept(c, id, readOnly, b.list.resources);
}
extern "C" bool testTransfer(RuntimeBuffers *, HANDLE, bool);
extern "C" bool deliverTransfer(HANDLE h, U n) {
    if (h == &app)
        return accept(app, 0xfffffffe, false, n);
    if (h == &shell)
        return accept(shell, 0xffffffff, false, n);
    return false;
}
static void ack(U offset, U n) {
    auto packet = ring + offset;
    for (U i = 0; i < n; i++) {
        U a = packet[17 + i * 5];
        if (a < pm4::base + pm4::milestones || a >= pm4::base + pm4::arenaBytes)
            __builtin_trap();
        arena[(a - pm4::base) / 4] = packet[19 + i * 5];
    }
}
#ifdef ZORN_BRIDGE
#include "bridge_test.inc"
#endif
// Resident Present and Render may go straight to Submit. These two reads
// join the normal GPU and interrupt test below. Keep the original resource
// identity while exercising a missing segment, a wrong page and a repatch.
static U directRead(U destination, bool present) {
    DXGK_ALLOCATIONLIST entries[3]{};
    for (U i = 1; i <= 2; ++i) {
        auto &e = entries[i];
        e.hDeviceSpecificAllocation = local[i == 1 ? 0 : destination - 1];
        e.WriteOperation = i == 2;
        e.SegmentId = 1;
        auto &v = adapter.views[ULONG_PTR(e.hDeviceSpecificAllocation) & 4095];
        e.PhysicalAddress.QuadPart = window + v.object->image.first * pageBytes;
    }
    DXGKARG_SUBMITCOMMAND submit{};
    submit.hContext = &shell;
    submit.Flags.Present = present;
    submit.SubmissionFenceId = destination;
    submit.DmaBufferSize = pageBytes;
    submit.DmaBufferSubmissionEndOffset = 72;
    submit.pDmaBufferPrivateData = &priv;
    submit.DmaBufferPrivateDataSize = submit.DmaBufferPrivateDataSubmissionEndOffset = sizeof priv;
    static_assert(sizeof priv == 0x7b8);
    static U marker[pageBytes / sizeof(U)];
    U rotation=0;
    auto invoke = [&]() -> NTSTATUS {
        DXGKARG_PRESENT p{};
        p.Flags.Blt = 1;
        p.DstRect = p.SrcRect = {0, 0, 1440, 3200};
        if(rotation) {
            p.Flags.Rotate=1;
            p.DstRect={1729,5,1757,37};
            p.SrcRect={4,10,32,42};
        }
        p.pDmaBuffer = marker;
        p.DmaSize = sizeof marker;
        p.pDmaBufferPrivateData = &priv;
        p.DmaBufferPrivateDataSize = sizeof priv;
        p.pAllocationList = entries;
        p.pPatchLocationListOut = patches;
        p.PatchLocationListOutSize = limit;
        if (present)
            return ddi.DxgkDdiPresent(&shell, &p);
        List list{};
        list.magic = api;
        list.resources = 2;
        list.operations = 1;
        list.indices[0] = 2;
        list.indices[1] = 1;
        list.ops[0].kind = Kind::Copy;
        list.ops[0].src = layer;
        list.ops[0].to = {0, 0, 1440, 3200};
        D3DDDI_PATCHLOCATIONLIST input[2]{};
        for (U i = 0; i < 2; i++) {
            input[i].AllocationIndex = list.indices[i];
            input[i].PatchOffset = offsetof(List, indices) + i * 4;
        }
        DXGKARG_RENDER r{};
        r.pCommand = &list;
        r.CommandLength = sizeof list;
        r.pDmaBuffer = marker;
        r.DmaSize = sizeof marker;
        r.pDmaBufferPrivateData = &priv;
        r.DmaBufferPrivateDataSize = sizeof priv;
        r.pAllocationList = entries;
        r.AllocationListSize = 3;
        r.pPatchLocationListIn = input;
        r.PatchLocationListInSize = 2;
        r.pPatchLocationListOut = patches;
        r.PatchLocationListOutSize = limit;
        return ddi.DxgkDdiRender(&shell, &r);
    };
    if(present){
        for(rotation=1;rotation<=3;rotation+=2){
            scheduler.orientation=LONG(rotation);
            CHECK(!invoke() && priv.turns==rotation && priv.present);
            scheduler.orientation=0;
            CHECK(priv.turns==rotation);
        }
        CHECK(invoke()==STATUS_NOT_SUPPORTED);
        rotation=0;
        scheduler.orientation=1;
        CHECK(!invoke() && !priv.turns);
        scheduler.orientation=0;
    }
    entries[1].PhysicalAddress.QuadPart += pageBytes;
    CHECK(invoke() == STATUS_INVALID_PARAMETER);
    entries[1].PhysicalAddress.QuadPart -= pageBytes;
    entries[1].SegmentId = 0;
    CHECK(!invoke() && marker[3] == 0 && marker[2] == entries[2].PhysicalAddress.QuadPart);
    CHECK(ddi.DxgkDdiSubmitCommand(&adapter, &submit) == STATUS_INVALID_PARAMETER);
    entries[1].SegmentId = 1;
    DXGKARG_PATCH repatch{};
    repatch.hContext = &shell;
    repatch.Flags.Present = present;
    repatch.SubmissionFenceId = destination;
    repatch.DmaBufferSize = sizeof marker;
    repatch.DmaBufferSubmissionEndOffset = 72;
    repatch.pDmaBuffer = marker;
    repatch.pDmaBufferPrivateData = &priv;
    repatch.DmaBufferPrivateDataSize = repatch.DmaBufferPrivateDataSubmissionEndOffset = sizeof priv;
    repatch.pAllocationList = entries;
    repatch.AllocationListSize = 3;
    repatch.pPatchLocationList = patches;
    repatch.PatchLocationListSize = repatch.PatchLocationListSubmissionLength = 2;
    CHECK(!ddi.DxgkDdiPatch(&adapter, &repatch) && marker[3]);
    CHECK(!invoke());
    entries[2].PhysicalAddress.QuadPart += pageBytes;
    CHECK(ddi.DxgkDdiPatch(&adapter, &repatch) == STATUS_INVALID_PARAMETER);
    CHECK(ddi.DxgkDdiSubmitCommand(&adapter, &submit) == STATUS_INVALID_PARAMETER);
    entries[2].PhysicalAddress.QuadPart -= pageBytes;
    CHECK(!invoke());
    CHECK(patches[0].AllocationIndex == 2 && patches[1].AllocationIndex == 1 &&
          marker[2] == entries[2].PhysicalAddress.QuadPart &&
          marker[3] == entries[1].PhysicalAddress.QuadPart);
    submit.Flags.Present = !present;
    CHECK(ddi.DxgkDdiSubmitCommand(&adapter, &submit) == STATUS_INVALID_PARAMETER);
    submit.Flags.Present = present;
    CHECK(!ddi.DxgkDdiSubmitCommand(&adapter, &submit));
    CHECK(ddi.DxgkDdiSubmitCommand(&adapter, &submit) == STATUS_INVALID_PARAMETER);
    return 0;
}
// Two consumers can run ahead on the same texture. Its producer must
// stay blocked until the last reader's completion, even with an idle slot.
static U sharedReads() {
    for (U i = 0; i < 3; i++)
        opens[i] = local[i];
    auto direct = scheduler.submissions.direct;
    auto blts = scheduler.submissions.directPresent;
    if (auto rc = directRead(2, true))
        return rc;
    if (auto rc = directRead(3, false))
        return rc;
    CHECK(scheduler.submissions.direct == direct + 2 &&
          scheduler.submissions.directPresent == blts + 1);
    b = {};
    CHECK(b.begin(1) && b.add(Kind::Fill, {0, 0, 1440, 3200}, 0, 0, 0, 0xff990000) == Added::Ok);
    CHECK(prepare(shell, 4));
    Metadata interrupted = scheduler.jobs[(U(scheduler.tail)+capacity-1)%capacity].meta;
    interrupted.prepared = 0x33434d44;
    DXGKARG_SUBMITCOMMAND resume{};
    resume.hContext = &shell;
    resume.Flags.Resubmission = 1;
    resume.SubmissionFenceId = 0x90000004;
    resume.DmaBufferSize = pageBytes;
    resume.DmaBufferSubmissionEndOffset = 72;
    resume.pDmaBufferPrivateData = &interrupted;
    resume.DmaBufferPrivateDataSize = resume.DmaBufferPrivateDataSubmissionEndOffset = sizeof interrupted;
    auto src = adapter.views[ULONG_PTR(local[0]) & 4095].object;
    U start = cp[7], second = (start + pm4::step) & pm4::mask;
    U writer = (second + pm4::step) & pm4::mask;
    CHECK(service(scheduler, 32) && cp[7] == writer && src->readers == 2);
    CHECK(src->image.leased && src->image.ready && unmap(0, 0) == STATUS_DEVICE_BUSY);
    volatile LONG requested = 2;
    scheduler.preempt = &requested;
    CHECK(ddi.DxgkDdiSubmitCommand(&adapter, &resume)==STATUS_INVALID_PARAMETER);
    // A duplicate prepared without Resubmission must not acquire references.
    const LONG beforeDuplicate=scheduler.outstanding;
    interrupted.prepared=0x32434d44;
    resume.Flags.Resubmission=0;
    CHECK(ddi.DxgkDdiSubmitCommand(&adapter, &resume)==STATUS_INVALID_PARAMETER);
    CHECK(scheduler.outstanding==beforeDuplicate && !shell.parkedCount);
    interrupted.prepared=0x33434d44;
    resume.Flags.Resubmission=1;
    ack(start, 3);
    cp[6] = second;
    CHECK(service(scheduler, 33) && src->readers == 1 && cp[7] == writer);
    CHECK(src->image.leased && src->image.ready && unmap(0, 0) == STATUS_DEVICE_BUSY);
    CHECK(completions == 5 && fences[4] == 2);
    ack(second, 3);
    cp[6] = writer;
    CHECK(!scheduler.boundary.withdrawn && scheduler.boundary.deferrals && src->readers==1);
    CHECK(service(scheduler,34) && cp[7]==writer && !src->readers);
    CHECK(scheduler.boundary.withdrawn==1 && shell.parkedCount==1 && !shell.queued &&
          !src->image.leased && scheduler.completed==3 && scheduler.current==U(scheduler.tail));
    scheduler.preempt=nullptr;
    interrupted.serial++;
    CHECK(ddi.DxgkDdiSubmitCommand(&adapter,&resume)==STATUS_INVALID_PARAMETER);
    interrupted.serial--;
    interrupted.namespaceId++;
    CHECK(ddi.DxgkDdiSubmitCommand(&adapter,&resume)==STATUS_INVALID_HANDLE);
    interrupted.namespaceId--;
    CHECK(!ddi.DxgkDdiSubmitCommand(&adapter,&resume));
    CHECK(ddi.DxgkDdiSubmitCommand(&adapter,&resume)==STATUS_INVALID_PARAMETER);
    CHECK(shell.parkedCount==1 && shell.queued==1 && scheduler.boundary.resumed==1);
    CHECK(shell.reissued==1 && scheduler.outstanding==1);
    CHECK(service(scheduler, 34) && !src->readers && cp[7] == ((writer + pm4::step) & pm4::mask));
    CHECK(src->image.leased && !src->image.ready && unmap(0, 0) == STATUS_DEVICE_BUSY);
    CHECK(completions == 6 && fences[5] == 3);
    ack(writer, 3);
    cp[6] = cp[7];
    CHECK(service(scheduler, 35) && !src->image.leased && src->image.ready);
    CHECK(completions == 7 && fences[6] == 0x90000004);
    CHECK(!shell.parkedCount && !shell.reissued && !scheduler.outstanding);
    // A later reissued serial completing first must not unlock Poll or reap.
    Context order{};
    order.suspend(5); order.suspend(6); order.suspend(9);
    order.reissued=7;
    order.complete(6);
    CHECK(order.finished==4 && order.reissued==3 && order.parkedCount==2);
    order.complete(10);
    CHECK(order.finished==4);
    order.suspend(5);
    CHECK(order.reissued==2 && order.parkedCount==2);
    order.reissued|=1;
    order.complete(5);
    CHECK(order.finished==8 && order.reissued==1 && order.parkedCount==1);
    order.complete(9);
    CHECK(order.finished==10 && !order.reissued && !order.parkedCount);
    // One adapter-local lease and three independent PM4 packets. The
    // later CP stamps may land first, but no caller sees the image early.
    U firstWrite = cp[7];
    U priorOrdered = sequences.ordered, retained = sequences.retained;
    for (U i = 0; i != 3; ++i) {
        b = {};
        CHECK(b.begin(1) && b.add(Kind::Fill, {0, 0, 1440, 3200}, 0, 0, 0, 0xff330000+i) == Added::Ok);
        CHECK(prepare(shell, i+5));
    }
    CHECK(service(scheduler, 35));
    CHECK(cp[7] == ((firstWrite+3*pm4::step)&pm4::mask));
    CHECK(sequences.ordered == priorOrdered+2 && completions == 7);
    CHECK(src->image.leased && !src->image.ready && unmap(0, 0) == STATUS_DEVICE_BUSY);
    ack((firstWrite+2*pm4::step)&pm4::mask, 3);
    ack(firstWrite, 2);
    cp[6] = cp[7];
    CHECK(service(scheduler, 35) && completions == 7 && !src->image.ready);
    ack(firstWrite, 3);
    CHECK(service(scheduler, 35) && completions == 8 && fences[7] == 5);
    CHECK(src->image.leased && !src->image.ready && unmap(0, 0) == STATUS_DEVICE_BUSY);
    ack((firstWrite+pm4::step)&pm4::mask, 3);
    CHECK(service(scheduler, 35) && completions == 10 && fences[8] == 6 && fences[9] == 7);
    CHECK(sequences.retained == retained+2 && src->image.ready && !src->image.leased);
    return 0;
}
#include "kmd/test.inc"
#include "test_buffer.inc"
#include "../../gpu266/test-present.inc"
static U run() {
    if (U e = testMiniport())
        return e;
    if (U e = testBufferCommand())
        return e;
    CHECK(testRuntime());
    CHECK(testResources());
    callbacks = {&adapter, sync, interrupt, dpc};
    registerPath(ddi);
    CHECK(attach(scheduler, commands, 100, &callbacks, wake, notifyWindows));
    if (U failure = testPresentPlanes()) return failure;
    // Replay the scheduler's zero-initialized CREATEDEVICE request. Exercise
    // the real callbacks before creating application/compositor resources.
    {
        DXGKARG_CREATEDEVICE sys{}, second{}, bad{};
        CHECK(ddi.DxgkDdiCreateDevice(&adapter, &bad) == STATUS_INVALID_PARAMETER);
        bad.Flags.Value = 3;
        CHECK(ddi.DxgkDdiCreateDevice(&adapter, &bad) == STATUS_NOT_SUPPORTED);
        sys.Flags.SystemDevice = second.Flags.SystemDevice = 1;
        CHECK(!ddi.DxgkDdiCreateDevice(&adapter, &sys) && sys.hDevice);
        CHECK(!ddi.DxgkDdiCreateDevice(&adapter, &second) && second.hDevice &&
              second.hDevice != sys.hDevice);
        DXGKARG_CREATECONTEXT ctx{}, peer{}, badCtx{};
        ctx.EngineAffinity = 1;
        ctx.Flags.SystemContext = 1;
        peer = badCtx = ctx;
        CHECK(ddi.DxgkDdiCreateContext(sys.hDevice, nullptr) == STATUS_INVALID_PARAMETER);
        badCtx.EngineAffinity = 0;
        CHECK(ddi.DxgkDdiCreateContext(sys.hDevice, &badCtx) == STATUS_NOT_SUPPORTED);
        badCtx = ctx;
        badCtx.NodeOrdinal = 1;
        CHECK(ddi.DxgkDdiCreateContext(sys.hDevice, &badCtx) == STATUS_NOT_SUPPORTED);
        badCtx = ctx;
        badCtx.PrivateDriverDataSize = 1;
        CHECK(ddi.DxgkDdiCreateContext(sys.hDevice, &badCtx) == STATUS_NOT_SUPPORTED);
        CHECK(!badCtx.hContext);
        CHECK(!ddi.DxgkDdiCreateContext(sys.hDevice, &ctx));
        CHECK(ctx.hContext && static_cast<Context *>(ctx.hContext)->system);
        CHECK(!ddi.DxgkDdiCreateContext(second.hDevice, &peer));
        CHECK(peer.hContext && peer.hContext != ctx.hContext);
        CHECK(static_cast<Context *>(peer.hContext)->namespaceId !=
              static_cast<Context *>(ctx.hContext)->namespaceId);
        CHECK(ddi.DxgkDdiDestroyDevice(sys.hDevice) == STATUS_DEVICE_BUSY);
        CHECK(!ddi.DxgkDdiDestroyContext(ctx.hContext));
        CHECK(ddi.DxgkDdiDestroyDevice(second.hDevice) == STATUS_DEVICE_BUSY);
        CHECK(!ddi.DxgkDdiDestroyContext(peer.hContext));
        ctx.hContext = &sys;
        CHECK(!ddi.DxgkDdiCreateContext(sys.hDevice, &ctx));
        CHECK(ctx.hContext && ctx.hContext != &sys);
        CHECK(!ddi.DxgkDdiDestroyContext(ctx.hContext));
        CHECK(!ddi.DxgkDdiDestroyDevice(sys.hDevice));
        DXGKARG_CREATEDEVICE cdd{};
        cdd.hDevice = &bad;
        cdd.Flags.GdiDevice = 1;
        CHECK(!ddi.DxgkDdiCreateDevice(&adapter, &cdd));
        DXGKARG_CREATECONTEXT dc{};
        dc.EngineAffinity = 1;
        dc.Flags.GdiContext = 1;
        CHECK(ddi.DxgkDdiCreateContext(second.hDevice, &dc) == STATUS_NOT_SUPPORTED);
        CHECK(!ddi.DxgkDdiCreateContext(cdd.hDevice, &dc));
        CHECK(dc.hContext && static_cast<Context *>(dc.hContext)->system);
        CHECK(ddi.DxgkDdiDestroyDevice(cdd.hDevice) == STATUS_DEVICE_BUSY);
        CHECK(!ddi.DxgkDdiDestroyContext(dc.hContext));
        CHECK(!ddi.DxgkDdiDestroyDevice(cdd.hDevice));
        CHECK(!ddi.DxgkDdiDestroyDevice(second.hDevice));
    }
    {
        // The aggregate carries no resource handles or pointers. Reject
        // malformed reports atomically before any accounting is changed.
        auto &ctx = scheduler.clients.contexts[0];
        CHECK(!ctx.device);
        ctx.device = &producer;
        ctx.namespaceId = 1;
        ctx.compositor = 7;
        DXGKARG_ESCAPE args{};
        MapReport m{{controlVersion, Action::Maps}, {1, 2, 3, 4, 54}};
        m.header.serial = 64ull * 1024 * 1024 * 64;
        m.header.done = 64;
        args.hDevice = &producer;
        args.hContext = &ctx;
        args.pPrivateDriverData = &m;
        args.PrivateDriverDataSize = sizeof m;
        CHECK(!escape(&adapter, &args));
        m.header.serial++;
        CHECK(escape(&adapter, &args) == STATUS_INVALID_PARAMETER);
        m.header.serial = 1;
        ++m.modes[0];
        CHECK(escape(&adapter, &args) == STATUS_INVALID_PARAMETER);
        m.modes[0] = 0;
        CHECK(escape(&adapter, &args) == STATUS_INVALID_PARAMETER);
        args.PrivateDriverDataSize--;
        CHECK(escape(&adapter, &args) == STATUS_NOT_SUPPORTED);
        for (U i = 0; i < 2; i++) {
            CHECK(scheduler.traffic[i][0].calls == 64 && scheduler.traffic[i][0].bytes == (1ull<<32));
            CHECK(mapGroups[i][0] == 1 && mapGroups[i][4] == 4 && mapGroups[i][5] == 54);
            scheduler.traffic[i][0] = {};
            for (auto &v : mapGroups[i])
                v = 0;
        }
        Control upload{controlVersion, Action::BufferUploads, 4096};
        args.pPrivateDriverData = &upload;
        args.PrivateDriverDataSize = sizeof upload;
        upload.done = 65;
        CHECK(escape(&adapter, &args) == STATUS_INVALID_PARAMETER);
        upload.done = 64;
        CHECK(!escape(&adapter, &args));
        upload.action = Action::Upload;
        upload.done = 2;
        upload.module.id = 128;
        CHECK(escape(&adapter, &args) == STATUS_INVALID_PARAMETER);
        upload.module.id = 34;
        CHECK(!escape(&adapter, &args));
        for (U i = 0; i < 2; ++i) {
            CHECK(scheduler.traffic[i][1].calls == 64 && scheduler.traffic[i][1].bytes == 4096);
            CHECK(scheduler.traffic[i][2].calls == 1 && scheduler.traffic[i][2].bytes == 4096);
            CHECK(uploadKinds[i][2].bytes == 4096 && uploadKinds[i][7].calls == 1);
            scheduler.traffic[i][1] = scheduler.traffic[i][2] = {};
            for (auto &v : uploadKinds[i])
                v = {};
        }
        upload.action = Action::Repeated279;
        upload.module.id = 37;
        upload.serial = 262144;
        upload.done = 17;
        CHECK(escape(&adapter, &args) == STATUS_INVALID_PARAMETER);
        upload.done = 0;
        CHECK(escape(&adapter, &args) == STATUS_INVALID_PARAMETER);
        upload.done = 16;
        upload.module.id = 45;
        CHECK(escape(&adapter, &args) == STATUS_INVALID_PARAMETER);
        upload.module.id = 37;
        upload.serial = ~Fence(0);
        CHECK(escape(&adapter, &args) == STATUS_INVALID_PARAMETER);
        upload.serial = 262144;
        CHECK(!escape(&adapter, &args));
        for (U i = 0; i < 2; ++i) {
            CHECK(scheduler.traffic[i][2].calls == 16 && scheduler.traffic[i][2].bytes == 4194304);
            CHECK(uploadKinds[i][1].bytes == 4194304 && uploadKinds[i][7].calls == 16);
            scheduler.traffic[i][2] = {};
            for (auto &v : uploadKinds[i]) v = {};
        }
        CHECK(sources279[63].grouped==16 && sources279[63].tiles==16);
        for (auto &v : sources279) v = {};
        scheduler.uploadBytes = 0;
        ctx = {};
    }
    CHECK(stopCommands(commands) == PageResult::Busy);
    HANDLE appWrite{}, compositorRead{};
    CHECK(open(producer, 1, false, appWrite) == STATUS_SUCCESS);
    CHECK(open(compositor, 1, true, compositorRead) == STATUS_SUCCESS);
    opens[0] = appWrite;
    opens[1] = local[1];
    opens[2] = local[2];
    U base = cp[7];
    Rect all = {0, 0, 1440, 3200};
    CHECK(b.begin(1));
    CHECK(b.add(Kind::Fill, all, 0, 0, 0, 0xff216f33) == Added::Ok);
    CHECK(testTransfer(&buffers, &app, true));
    opens[0] = compositorRead;
    CHECK(prepare(shell, 0, true));
    CHECK(testTransfer(&buffers, &shell, false));
    b = {};
    CHECK(b.begin(3));
    CHECK(b.add(Kind::Fill, all, 0, 0, 0, 0xff702100) == Added::Ok);
    CHECK(prepare(shell, 0));
    CHECK(wakeups == 3 && !completions && !detach(scheduler));
    CHECK(service(scheduler, 12) && cp[7] == base + pm4::step);
    CHECK(unmap(0, 0) == STATUS_DEVICE_BUSY);
    CHECK(close(producer, appWrite) == STATUS_SUCCESS);
    CHECK(close(compositor, compositorRead) == STATUS_SUCCESS);
    ack(base, 2);
    cp[6] = cp[7];
    CHECK(service(scheduler, 13) && !completions);
    ack(base, 3);

    CHECK(service(scheduler, 14) && completions == 1 && fences[0] == 0xfffffffe &&
          cp[7] == base + 3 * pm4::step);
    auto &q = commands.queue;
    auto first = arena + pm4::slotBase(q.head) / 4;
    CHECK(first[4] == window);
    CHECK(first[pm4::primary / 4 + 250] == window &&
          first[pm4::primary / 4 + 259] == window + 5000 * 4096);
    CHECK(unmap(0, 0) == STATUS_DEVICE_BUSY);
    ack(base + pm4::step, 3);
    ack(base + 2 * pm4::step, 3);
    CHECK(service(scheduler, 15) && completions == 1);
    cp[6] = cp[7];
    CHECK(service(scheduler, 16) && completions == 3 && dpcs == 3);
    CHECK(fences[1] == 0xffffffff && fences[2] == 0);
    DXGKARG_QUERYCURRENTFENCE query{};
    query.CurrentFence = 9;
    CHECK(!ddi.DxgkDdiQueryCurrentFence(&adapter, &query) && query.CurrentFence == 0);
    static Fake bus;
    bus.initializeBus();
    PanelOutput<Fake> panel{{bus}};
    HANDLE targets[] = {objects[1], objects[1]};
    CHECK(!configure(scheduler, display, panel.bind(), targets, 2));
    targets[1] = objects[2];
    // An otherwise eligible primary with one broken page run cannot scan.
    auto saved = ledger.pfns[10003];
    ledger.pfns[10003]++;
    CHECK(!configure(scheduler, display, panel.bind(), targets, 2));
    ledger.pfns[10003] = saved;
    bus.r[pipe0 + 1][9] = 0;
    CHECK(!configure(scheduler, display, panel.bind(), targets, 2) && !display.count);
    bus.r[pipe0 + 1][9] = 5760;
    CHECK(configure(scheduler, display, panel.bind(), targets, 2));
    scheduler.vertical = notifyVertical;
    auto vsync = [&](BOOLEAN enabled) {
        return ddi.DxgkDdiControlInterrupt(&adapter, DXGK_INTERRUPT_CRTC_VSYNC, enabled);
    };
    CHECK(!vsync(TRUE));
    CHECK(!detach(scheduler) && unmap(1, 5000) == STATUS_DEVICE_BUSY);
    CHECK(display.entries[0].physical == 0xc2000000 && display.entries[1].physical == 0xc4000000);
    DXGKARG_SETVIDPNSOURCEADDRESS r{};
    r.PrimarySegment = 1;
    r.hAllocation = targets[0];
    auto flip = [&]() { return ddi.DxgkDdiSetVidPnSourceAddress(&adapter, &r); };
    r.PrimaryAddress.QuadPart = 5000 * pageBytes;
    r.Flags.FlipImmediate = 1;
    CHECK(flip() == STATUS_NOT_SUPPORTED);
    r.Flags.Value = 1;
    r.PrimaryAddress.QuadPart += window;
    CHECK(flip() == STATUS_INVALID_PARAMETER);
    r.PrimaryAddress.QuadPart = 5000 * pageBytes;
    CHECK(!flip() && !bus.changes && flip() == STATUS_DEVICE_BUSY);
    CHECK(service(scheduler, 17) && bus.changes == 1 && display.front == slots &&
          !disconnect(scheduler));
    CHECK(service(scheduler, 18) && display.front == slots);
    bus.sleep();
    CHECK(service(scheduler, 19) && display.front == slots);
    bus.sleep();
    CHECK(service(scheduler, 20) && display.front == 0 && display.flips == 1 &&
          display.latchedOffset == 5000 * pageBytes && bus.r[pipe0][5] == 0xc2000000);
    CHECK(retraces == 1 && lastAddress == 5000 * pageBytes);
    // Rewriting the visible image is forbidden even when the GPU is idle.
    U at = cp[7];
#ifdef ZORN_BRIDGE
    if (U e = setupGraphics())
        return e;
    CHECK(service(scheduler, 21) && at == cp[7] && !emitted);
#else
    b = {};
    CHECK(b.begin(2) && b.add(Kind::Fill, all, 0, 0, 0, 0xff224466) == Added::Ok);
    CHECK(prepare(shell, 1) && service(scheduler, 21) && at == cp[7]);
#endif
    r.PrimaryAddress.QuadPart = 10000 * pageBytes;
    r.hAllocation = targets[1];
    r.Flags.Value = 4;
    CHECK(!flip() && service(scheduler, 22) && at == cp[7] && display.front == 0);
    bus.sleep();
    CHECK(service(scheduler, 23) && at == cp[7] && display.front == 0);
    bus.sleep();
    bus.sleep();
#ifdef ZORN_BRIDGE
    U before[pm4::step];
    for (U i = 0; i < pm4::step; i++)
        before[i] = ring[at + i];
#endif
    bool launched = service(scheduler, 24);
#ifdef ZORN_BRIDGE
    if (injection) {
        CHECK(!launched && scheduler.failed && !scheduler.servicing && faults == 1);
        CHECK(adapter.space.lost && commands.queue.lost && cp[7] == at && !commands.queue.count);
        CHECK(completions == 3 && drawing->queued == 1 && !startWrite(3));
        CHECK(!service(scheduler, 25) && faults == 1);
        for (U i = 0; i < pm4::step; i++)
            CHECK(before[i] == ring[at + i]);
        CHECK(output(2, &injection, sizeof injection));
        // Fault quarantine deliberately precludes normal teardown.
        return 80;
    }
    CHECK(!faults);
#endif
    CHECK(launched && cp[7] != at && display.front == 1 && display.flips == 2);
    r.PrimaryAddress.QuadPart = 5000 * pageBytes;
    r.hAllocation = targets[0];
    CHECK(flip() == STATUS_DEVICE_BUSY && completions == 3);
#ifdef ZORN_BRIDGE
    CHECK(!startWrite(3));
    CHECK(emitted == 1 && ring[at + 3] == entryVA && ring[at + 5] == entryWords);
    CHECK(unmap(images, 41000, 1) == STATUS_DEVICE_BUSY &&
          (maskActive ? unmap(maskSlot, 41066, 1) : unmap(0, 0)) == STATUS_DEVICE_BUSY);
    ack(at, 2);
    CHECK(service(scheduler, 24) && flip() == STATUS_DEVICE_BUSY && completions == 3);
    ack(at, 3);
    CHECK(service(scheduler, 24) && flip() == STATUS_DEVICE_BUSY && completions == 3);
#endif
    ack(at, 3);
    cp[6] = cp[7];
    CHECK(service(scheduler, 25) && completions == 4 && fences[3] == 1);
#ifdef ZORN_BRIDGE
    CHECK(pending == r.hAllocation && pending == targets[0] && finishGraphics());
    r.hAllocation = pending;
    pending = nullptr;
#endif
    CHECK(!flip() && service(scheduler, 26) && display.front == 1);
    bus.sleep();
    bus.sleep();
    bus.sleep();
    CHECK(service(scheduler, 27) && display.front == 0 && display.flips == 3);
    CHECK(retraces == 3 && lastAddress == 5000 * pageBytes && dpcs == 7);
    CHECK(service(scheduler, 28) && retraces == 3);
    bus.sleep();
    CHECK(service(scheduler, 29) && retraces == 4);
    CHECK(!vsync(FALSE));
    bus.sleep();
    CHECK(service(scheduler, 30) && retraces == 4);
    CHECK(!vsync(TRUE));
    bus.sleep();
    bus.sleep();
    bus.sleep();
    CHECK(service(scheduler, 31) && retraces == 5 && completions == 4);
    CHECK(!vsync(FALSE));
    CHECK(disconnect(scheduler) && bus.changes == 4 && bus.r[pipe0][5] == gop &&
          bus.r[pipe0 + 1][5] == gop);
    if (U error = sharedReads())
        return error;
    // Exercise the real adapter's GPU-only path for scattered primaries.
    PanelOutput<Fake> panel2{{bus}};
    CHECK(configure(scheduler, display, panel2.bind(), targets, 2));
    display.managed = true;
    r.PrimaryAddress.QuadPart = 0;
    r.hAllocation = objects[0];
    r.Flags.Value = 0;
    r.Flags.IndependentFlipExclusive = 1;
    CHECK(flip() == STATUS_NOT_SUPPORTED);
    r.Flags.FlipImmediate = 1;
    r.Flags.FlipOnNextVSync = 1;
    CHECK(flip() == STATUS_NOT_SUPPORTED); // contradictory timing
    r.Flags.FlipImmediate = 0;
    r.Flags.FlipOnNextVSync = 1;
    r.Flags.SharedPrimaryTransition = 1;
    r.Flags.FlipStereoPreferRight = 1;
    CHECK(flip() == STATUS_NOT_SUPPORTED);
    r.Flags.FlipStereoPreferRight = 0;
    // A redirected, non-primary BGRA allocation is eligible, but cannot
    // be flipped with an alias of its actual aperture address.
    r.hAllocation = objects[scratch];
    CHECK(flip() == STATUS_INVALID_PARAMETER);
    r.hAllocation = objects[0];
    r.PrimaryAddress.QuadPart += pageBytes;
    CHECK(flip() == STATUS_INVALID_PARAMETER);
    r.PrimaryAddress.QuadPart -= pageBytes;
    r.hAllocation = HANDLE(ULONG_PTR(objects[0]) + 4096);
    CHECK(flip() == STATUS_INVALID_PARAMETER && display.stats.stale == 1);
    r.hAllocation = nullptr;
    r.Flags.Value = 0;
    r.Flags.ModeChange = 1;
    r.PrimaryAddress.QuadPart = 1;
    CHECK(flip() == STATUS_INVALID_PARAMETER);
    r.PrimaryAddress.QuadPart = pageBytes;
    CHECK(flip() == STATUS_INVALID_PARAMETER);
    r.PrimaryAddress.QuadPart = window + LONGLONG(segmentPages + 1) * pageBytes;
    CHECK(flip() == STATUS_INVALID_PARAMETER && display.stats.noBase == 1);
    r.PrimaryAddress.QuadPart = window + LONGLONG(segmentPages) * pageBytes;
    CHECK(flip() == STATUS_INVALID_PARAMETER);
    r.PrimaryAddress.QuadPart = 0x100000000ll + window;
    CHECK(flip() == STATUS_INVALID_PARAMETER && display.stats.outOfRange == 3);
    r.PrimaryAddress.QuadPart = window + 1;
    CHECK(flip() == STATUS_INVALID_PARAMETER && display.stats.unaligned == 2);
    r.hAllocation = objects[0];
    r.PrimaryAddress.QuadPart = window + pageBytes;
    CHECK(flip() == STATUS_INVALID_PARAMETER);
    r.PrimaryAddress.QuadPart = window;
    // A VidMm source selected before the producer is mapped but not yet
    // displayable. Do not pin it indefinitely or borrow an unrelated write.
    CHECK(!flip());
    auto &late = *display.source;
    auto savedReady = late.image.ready;
    late.image.ready = 0;
    CHECK(advance(scheduler) && !display.request && !display.source &&
          display.pendingId && !late.image.leased && late.scan == 1);
    produced(scheduler, late);
    CHECK(!display.request && display.pendingId);
    late.image.ready = savedReady;
    display.pendingEpoch += 2;
    produced(scheduler, late);
    CHECK(!display.request && !display.pendingId && display.expired == 1);
    // Superseding an unanswered request must cancel the previous identity.
    CHECK(!flip());
    late.image.ready = 0;
    CHECK(advance(scheduler) && !display.request && display.pendingId);
    late.image.ready = savedReady;
    // ModeChange with the VidMm address and handle, then a handleless relative flip.
    for (U i = 0; i < 2; ++i) {
        U cpStart = cp[7], prior = bus.changes;
        r.hAllocation = i ? nullptr : objects[0];
        r.PrimaryAddress.QuadPart = i ? 0 : window;
        CHECK(!flip() && unmap(0, 0) == STATUS_DEVICE_BUSY);
        CHECK(display.stats.resolved == LONG(i) && display.source &&
              display.source->handle == objects[0]);
        if (!i) {
            late.image.ready = 0;
            CHECK(advance(scheduler) && !display.request && display.pendingId && display.replaced == 1);
            late.image.ready = savedReady;
            Object other{};
            other.image = late.image;
            other.image.id++;
            produced(scheduler, other);
            CHECK(!display.request && display.pendingId);
            produced(scheduler, late);
            CHECK(display.source == &late && !display.pendingId && display.resumed == 1);
        }
        CHECK(service(scheduler, 36 + 3 * i) && display.copy && cp[7] != cpStart &&
              bus.changes == prior);
        CHECK(unmap(0, 0) == STATUS_DEVICE_BUSY && display.flips == i &&
              flip() == STATUS_DEVICE_BUSY);
        ack(cpStart, 3);
        cp[6] = cp[7];
        CHECK(service(scheduler, 37 + 3 * i) && bus.changes == prior + 1 &&
              display.flips == i && !display.source);
        bus.sleep();
        bus.sleep();
        bus.sleep();
        CHECK(service(scheduler, 38 + 3 * i) && display.flips == i + 1 &&
              display.copies == i + 1 && display.copiedBytes == (i + 1) * 18432000 &&
              display.latchedOffset == 0 && display.latchedBase == (i ? 0 : window));
    }
    CHECK(disconnect(scheduler));
    {
        // Four normal Windows submissions. Three have doorbells, one has
        // no hardware effect. The last of the three may finish first.
        auto &client=scheduler.clients.contexts[0];
        CHECK(!client.device);
        client.device=&compositor;client.namespaceId=0xfeed;
        opens[0]=local[0];
        for(U i=0;i<4;i++){
            b={};
            CHECK(b.begin(1) && b.add(Kind::Fill,{0,0,1440,3200},0,0,0,0xff010203+i)==Added::Ok);
            CHECK(prepare(client,100+i));
        }
        U start=cp[7],completeBefore=completions;
        auto &q=commands.queue;
        CHECK(service(scheduler,q.lastTick+1) && q.count==3 && client.queued==4);
        auto tail=q.lastSignal;
        scheduler.watchDeadline=true;
        U heldWptr=cp[7];
        auto deadline=q.active[q.head].since+q.timeout;
        CHECK(service(scheduler,deadline) && scheduler.deadline.held &&
              scheduler.deadline.misses==1 && q.count==3 && !q.lost &&
              cp[7]==heldWptr && client.queued==4 && completions==completeBefore);
        CHECK(service(scheduler,deadline+40000) && scheduler.deadline.held &&
              scheduler.deadline.maxExtraUs==4000 && scheduler.deadline.probes==2 &&
              cp[7]==heldWptr && client.queued==4 && completions==completeBefore);
        const auto &d=ledger.domains;
        const auto base=d.bank[d.active].base;
        CHECK(d.active && base>0xffffffffull && hardware.ttbr==base &&
              registers[0x20/4]==U(base) && registers[0x24/4]==U(base>>32) &&
              vacantParents(roots) && parentValid(adapter.space.hw) &&
              d.bank[d.active].owner==client.namespaceId);
        scheduler.resetting=1;
        U settled=0,dropped=0;
        cp[6]=cp[7];
        ack((start+2*pm4::step)&pm4::mask,3);
        ack(start,2);
        CHECK(!drainForReset(scheduler,q.lastTick+1,settled,dropped) && client.queued==4 &&
              !settled && !dropped && !q.lost && completions==completeBefore);
        ack(start,3);ack((start+pm4::step)&pm4::mask,3);
        CHECK(drainForReset(scheduler,q.lastTick+1,settled,dropped) &&
              settled==3 && dropped==1 && !client.queued && !client.parkedCount &&
              !scheduler.deadline.held && scheduler.deadline.reset==1 &&
              !client.admit(client.namespaceId,client.issued,true) &&
              !client.admit(client.namespaceId,client.issued,false) &&
              client.finished<client.issued && q.retired==tail && completions==completeBefore);
        scheduler.resetting=0;
    }
    // Stop the command walk, invalidate old queue access, resume after
    // cleanup and validate a new no-pixel submission. A partial marker
    // must never restart Windows scheduling.
    {
        auto &q=commands.queue;
        auto was=q.retired;
        U serial=q.serial,wp=cp[7],settled=0,dropped=0;
        CHECK(!drainForReset(scheduler,q.lastTick,settled,dropped));
        scheduler.resetting=1;
        CHECK(drainForReset(scheduler,q.lastTick,settled,dropped) && !settled && !dropped);
        CHECK(authorize(commands,0,nullptr,0)==pm4::Result::Ready);
        auto &banks=adapter.space.ledger->domains;
        CHECK(!banks.active && hardware.ttbr==banks.bank[0].base && parentValid(adapter.space.hw) &&
              !registers[0x24/4] && banks.roots.returned);
        for(U j=1;j<banks.log.banks;++j)CHECK(vacantParents(banks.bank[j].root));
        for(U i=1;i<banks.log.banks;i++)banks.close(banks.bank[i].owner);
        CHECK(g267::reapBanks(adapter.space));
        CHECK(unlinkForReset(commands) && !root[pm4::branchIndex]);
        CHECK(g267::withdrawWindow(adapter.space) && vacantParents(roots));
        CHECK(!relinkForReset(commands,serial,wp) && !root[pm4::branchIndex]);
        CHECK(g267::restoreWindow(adapter.space) && parentValid(adapter.space.hw));
        CHECK(!detachedForReset(commands,serial+1,wp));
        CHECK(!relinkForReset(commands,serial,wp+32) && !root[pm4::branchIndex]);
        CHECK(relinkForReset(commands,serial,wp) && root[pm4::branchIndex] && q.retired==was);
        Fence proofTag=0;
        CHECK(challengeForReset(commands,q.lastTick+1,proofTag) && proofTag==was+1);
        CHECK(!unlinkForReset(commands));
        cp[6]=cp[7];ack(wp,2);
        CHECK(pm4::retire(q,q.lastTick+1)==pm4::Result::Pending && q.retired==was);
        ack(wp,3);
        CHECK(pm4::retire(q,q.lastTick+1)==pm4::Result::Ready && q.retired==proofTag &&
              !q.count && q.serial==serial+1 && q.observed267==15);
        // A fresh Render -> Patch -> Submit on the surviving context
        // must cross the gate exactly once. Rejected work does not spend a
        // serial, and neither the old tail nor the probe gets an OS fence.
        auto &client=scheduler.clients.contexts[0];
        const auto discarded=client.issued;
        const U prior=completions;
        b={};
        CHECK(b.begin(1) && b.add(Kind::Fill,{0,0,1440,3200},0,0,0,0xff102030)==Added::Ok);
        CHECK(!prepare(client,104) && client.issued==discarded && !client.queued);
        scheduler.resetting=0;
        b={};
        CHECK(b.begin(1) && b.add(Kind::Fill,{0,0,1440,3200},0,0,0,0xff102030)==Added::Ok);
        auto next=cp[7];
        CHECK(prepare(client,105) && client.issued>discarded && client.queued==1 &&
              !client.admit(client.namespaceId,discarded,true));
        CHECK(service(scheduler,q.lastTick+1) && q.count==1 && cp[7]!=next);
        cp[6]=cp[7];
        ack(next,2);
        auto afterRestart=q.lastTick+q.timeout+1;
        auto held=cp[7];
        CHECK(service(scheduler,afterRestart) && completions==prior && client.queued==1 &&
              scheduler.deadline.held && scheduler.deadline.misses==2 && cp[7]==held);
        CHECK(service(scheduler,afterRestart+320000) && completions==prior && !scheduler.failed &&
              scheduler.deadline.held && !scheduler.deadline.late && cp[7]==held);
        ack(next,3);
        CHECK(service(scheduler,q.lastTick+1) && completions==prior+1 && fences[prior]==105 &&
              !client.queued && client.finished==client.issued && q.retired==proofTag+1 &&
              !scheduler.deadline.held && scheduler.deadline.late==1 && scheduler.deadline.misses==2 &&
              scheduler.deadline.reset==1 && !scheduler.deadline.refused && cp[7]==held &&
              !q.count && !scheduler.outstanding && !client.admit(client.namespaceId,discarded,false));
        client={};
    }
    // An old front must stay held on a stalled counter, even with a
    // drained control register. Isolate this injected fault from teardown.
    static Fake stalled;
    stalled.initializeBus();
    PanelOutput<Fake> controller{{stalled}};
    static Display bad;
    static Scheduler fault;
    bad.output = controller.bind();
    bad.count = 2;
    bad.entries[0].physical = 0xc2000000;
    bad.entries[1].physical = 0xc4000000;
    bad.entries[0].state = bad.entries[1].state = Held;
    CHECK(bad.output.arm(bad.output.owner, bad.entries, 2));
    CHECK(bad.output.begin(bad.output.owner, slots, 0));
    stalled.sleep();
    stalled.sleep();
    stalled.sleep();
    CHECK(bad.output.poll(bad.output.owner, 0) == Scan::Accepted);
    bad.front = 0;
    bad.request = 2;
    fault.display = &bad;
    CHECK(advance(fault) && bad.started);
    // G266: independent sync never changes either pinned slot, or the
    // previous front's confirmed AC counter. Masked interrupts stay silent.
    auto realPoll=bad.output.poll;
    bad.output.poll=[](void*,U){return Scan::Repeat;};
    static U repeats;
    fault.vertical=[](void*,U base){++repeats;return base==0x40002000;};
    bad.latchedBase=0x40000000;bad.latchedOffset=8192;
    auto observedBefore=bad.observed;
    bad.enabled=0;
    CHECK(advance(fault) && !repeats);
    bad.enabled=1;
    CHECK(advance(fault) && repeats==1 && bad.front==0 && bad.request==2 &&
          bad.started && !bad.flips && bad.observed==observedBefore &&
          bad.entries[0].state==Held && bad.entries[1].state==Held);
    bad.output.poll=realPoll;
    stalled.stalled = true;
    for (U i = 0; i < 151; i++)
        stalled.sleep();
    CHECK(!advance(fault) && bad.request == 2 && !bad.flips && bad.front == 0 &&
          bad.entries[0].state == Held && bad.entries[1].state == Held);
    // Even if the base registers agree, the previous lease cannot be
    // surrendered while the AC counter has stalled.
    auto &scan=controller.panel;
    CHECK(scan.pending && scan.route(scan.current) && !g267::restoreScan(scan,gop));
    CHECK(scan.pending && bad.entries[0].state==Held && bad.entries[1].state==Held);
    stalled.stalled=false;
    CHECK(g267::restoreScan(scan,gop) && scan.current==gop && !scan.pending);
    CHECK(detach(scheduler));
    return 0;
}
} // namespace proof
