// Included in engine.cpp. A separate non-secure MDP bank, never the KGSL
// bank. No change to the stream router or the treatment of unmatched SIDs.
namespace scanout {
struct IO {
    PULONG global, attr, ctx, pipes[3];
    Bus *bus;
    static PULONG map(U pa, bool write = false) {
        PHYSICAL_ADDRESS p{};
        p.QuadPart = pa;
        return static_cast<PULONG>(
            MmMapIoSpaceEx(p, pageBytes, (write ? PAGE_READWRITE : PAGE_READONLY) | PAGE_NOCACHE));
    }
    static void close(PULONG &p) {
        if (p)
            MmUnmapIoSpace(p, pageBytes);
        p = nullptr;
    }
    U gr(U off) { return READ_REGISTER_ULONG(global + off / 4); }
    U bank(U off) { return READ_REGISTER_ULONG(ctx + off / 4); }
    void bank(U off, U value) { WRITE_REGISTER_ULONG(ctx + off / 4, value); }
    U dma(U off) { return READ_REGISTER_ULONG(pipes[0] + off / 4); }
    void dma(U off, U v) { WRITE_REGISTER_ULONG(pipes[0] + off / 4, v); }
    U mix(U k, U off) { return READ_REGISTER_ULONG(pipes[1 + k] + off / 4); }
    void mix(U k, U off, U v) { WRITE_REGISTER_ULONG(pipes[1 + k] + off / 4, v); }
    void ctl(U off, U v) { bus->write(screen::ctl, off, v); }
    void close() {
        for (auto &p : pipes)
            close(p);
        close(ctx);
        close(attr);
        close(global);
    }
};
struct Stats {
    U stage, match, bank, sctlr, attr, a2, tcr, fault;
    U candidates, linear, aliases, copied, direct, retired, faults, busy;
    volatile LONG caps, checks, supported, requests, rejects;
    U mixer, mixed, disabled, frames, pageUs, maxUs, syncs;
    U probeBottom, probeTop, marker, lost;
};
static_assert(sizeof(Stats) == 128);
static g266::Cadence cadence;
struct LayerSet {
    Fence bandBytes;
    Object *dma;
    dpu::Layer layer;
    DXGK_MULTIPLANE_OVERLAY_VSYNC_INFO report[g266::maxLayers];
    g266::Frame frame;
    g266::Plan plan;
    Object *object[g266::maxLayers];
    HANDLE token[g266::maxLayers];
    U z[g266::maxLayers],addr[g266::maxLayers];
    U slotsUsed() const {return frame.count?frame.count:(dma?2:1);}
    Object *overlay(U i)const{
        if(!i || i>=slotsUsed())return nullptr;
        if(!frame.count)return dma;
        return object[i<=frame.desktop?i-1:i];
    }
    void releaseOverlays()const{
        for(U i=1;i<slotsUsed();++i)releaseScan(*overlay(i));
    }
    U planes;
    U delta, combined;
    U tiledKind; // bit 0 transfer, bit 1 resident A750 render pass
    U resident,drawn,cached,converted;
    bool desktopTiled;
};
struct State {
    IO io;
    Node *owner;
    U smr, asid;
    U original[8];
    dpu::Tables *tables;
    bool translated, taken, staged;
    dpu::Mixer mixer;
    LayerSet pending, live;
    Object *next;
    Output old;
    Stats stats;
    bool sameBank() {
        auto &t = stats;
        return io.gr(0x800 + 4 * smr) == t.match && io.gr(0xc00 + 4 * smr) == t.bank &&
               READ_REGISTER_ULONG(io.attr + t.bank) == t.attr &&
               READ_REGISTER_ULONG(io.attr + 0x800 / 4 + t.bank) == t.a2;
    }
    bool sync() {
        ++stats.syncs;
        KeMemoryBarrier();
        io.bank(0x610, asid);
        io.bank(0x7f0, 0);
        for (U i = 0; i < 500; i++) {
            if (!(io.bank(0x7f4) & 1)) {
                KeMemoryBarrier();
                return !(io.bank(0x58) & ~0x600u);
            }
            KeStallExecutionProcessor(2);
        }
        return false;
    }
    bool healthy() {
        if (!translated)
            return true;
        if (!sameBank())
            return false;
        stats.fault = io.bank(0x58);
        return !(stats.fault & ~0x600u) && io.bank(0x20) == U(tables->base) &&
               io.bank(0x24) == (U(tables->base >> 32) | (asid << 16)) &&
               io.bank(0) == (stats.sctlr | 7) && (io.bank(0x30) & 0x80ffbf) == 0x803520;
    }
    static constexpr U offsets[] = {0x10, 0x30, 0x20, 0x24, 0x28, 0x2c, 0x38, 0x3c};
    bool undo() {
        if (!taken)
            return true;
        if (!sameBank())
            return false;
        if (io.bank(0) & 1) {
            if (io.bank(0x20) != U(tables->base) ||
                io.bank(0x24) != (U(tables->base >> 32) | (asid << 16)))
                return false;
            io.bank(0, stats.sctlr);
            if (io.bank(0) & 1)
                return false;
        }
        sync();
        for (U j = 0; j < 8; j++)
            io.bank(offsets[j], original[j]);
        translated = taken = false;
        return io.bank(0) == stats.sctlr;
    }
    bool openMap(Node &n) {
        auto &t = stats;
        t.stage = 1;
        io.bus = &n.bus;
        io.global = IO::map(0x15000000);
        io.attr = IO::map(0x15001000);
        if (!io.global || !io.attr)
            return false;
        t.stage = 2;
        if (!dpu::locate(io, smr, t.bank, t.match))
            return false;
        t.stage = 3;
        t.attr = READ_REGISTER_ULONG(io.attr + t.bank);
        t.a2 = READ_REGISTER_ULONG(io.attr + 0x800 / 4 + t.bank);
        if ((t.attr & 0x30000) != 0x10000 || !(t.a2 & 1) || t.a2 == ~0u)
            return false;
        io.ctx = IO::map(0x15080000 + t.bank * 4096, true);
        if (!io.ctx)
            return false;
        t.stage = 4;
        t.sctlr = io.bank(0);
        t.tcr = io.bank(0x30);
        t.fault = io.bank(0x58);
        if ((t.sctlr & 1) || (t.fault & ~0x600u) || (t.sctlr & 0xe0) != 0xe0)
            return false;
        for (U j = 0; j < 8; j++)
            original[j] = io.bank(offsets[j]);
        // Do not displace a table supplied by another driver, even if dormant.
        if (original[2] || original[3] || original[4] || original[5])
            return false;
        t.stage = 5;
        PHYSICAL_ADDRESS lo{}, hi{}, boundary{};
        lo.QuadPart = 0x80000000;
        hi.QuadPart = 0xaffffffffull;
        tables = static_cast<dpu::Tables *>(
            MmAllocateContiguousMemorySpecifyCache(sizeof(dpu::Tables), lo, hi, boundary, MmNonCached));
        if (!tables || !tables->start(MmGetPhysicalAddress(tables).QuadPart) ||
            !tables->identity(screen::gop))
            return false;
        for (U k = 0; k < privateSlots; k++) {
            if (!tables->identity(n.display.entries[k].physical))
                return false;
            for (U l = 0; l < g266::maxLayers; l++)
                if (!tables->bind(dpu::alias(k, l), nullptr, 0))
                    return false;
        }
        // The bank is disabled, firmware uses bypass. Establish identity
        // coverage for the GOP and both emergency scan buffers first.
        t.stage = 6;
        asid = t.bank;
        U values[] = {0x38011, 0x803520,   U(tables->base), U(tables->base >> 32) | (asid << 16),
                      0,       asid << 16, 0x04ff44,        0};
        U masks[] = {0xf, 0x80ffbf, ~0u, ~0u, ~0u, 0xffff, 0xffffff, 0};
        if (!sameBank() || io.bank(0) != t.sctlr || !n.panel->panel.route(screen::gop))
            return false;
        taken = true;
        KeMemoryBarrier();
        for (U j = 0; j < 8; j++)
            io.bank(offsets[j], values[j]);
        for (U j = 0; j < 8; j++)
            if ((io.bank(offsets[j]) ^ values[j]) & masks[j])
                return false;
        t.stage = 7;
        if (!sync() || !sameBank() || io.bank(0) != t.sctlr)
            return false;
        auto &panel = n.panel->panel;
        auto start = panel.counter();
        io.bank(0, t.sctlr | 7);
        translated = true;
        if (!healthy() || !panel.settle(start) || !healthy())
            return false;
        t.stage = 8;
        return true;
    }
};
static State state;
static dpu::FetchPolicy policy;
static bool verifyPolicy;
struct Companion {
    PULONG regs;
    dpu::FetchPolicy qos;
    U saved[dpu::Mixer::count];
    bool verify;
    U dma(U off) { return READ_REGISTER_ULONG(regs + off / 4); }
    void dma(U off, U value) { WRITE_REGISTER_ULONG(regs + off / 4, value); }
    bool available() { return regs && !dma(0x70) && !dma(0x170); }
    void enable() {
        if (qos.armed)
            return;
        for (U i=0;i<dpu::Mixer::count;i++)
            saved[i]=dma(dpu::Mixer::offsets[i]);
        qos.arm(*this);
        verify=true;
        ++splitTiming.enabled;
    }
    void disable() {
        if (!qos.armed)
            return;
        for (U i=0;i<dpu::Mixer::count;i++)
            dma(dpu::Mixer::offsets[i],saved[i]);
        qos.restore(*this);
        verify=true;
        ++splitTiming.restored;
    }
};
static Companion companion;
#include "../../../gpu266/mmio.inc"
#include "../../../gpu266/rsc.inc"
#include "../../../gpu266/scanclock.inc"
// Producer-owned shadow and fixed, nonpaged FIFO for the single VidPn
// source. MMIO callbacks publish complete snapshots. The passive worker
// is the sole consumer. No adapter lock, MMIO, wait or allocation at DIRQL.
struct Submission {
    Object *primary;
    HANDLE token, secondary;
    U base, offset;
    LayerSet layers;
};
struct Stream {
    volatile LONG writing, head, tail;
    Submission latest, entries[displayDepth];
};
static Stream stream;
#include "../../../gpu266/merge.inc"
// Written and consumed only by the display worker.
static Fence confirmed266;
static bool collecting266;
static U depth() {
    U head = U(InterlockedCompareExchange(&stream.head, 0, 0));
    return U(InterlockedCompareExchange(&stream.tail, 0, 0)) - head;
}
// The producer only appends pinned, complete snapshots. The worker is the
// sole consumer. Never edit the ring or touch hardware from the preview.
static struct {
    U head, count;
    Prefix266 group;
} preview266;
static bool previewNext266(){
    const U count=depth(),head=U(stream.head);
    if(count<2 || count>displayDepth)return false;
    if(preview266.count!=count || preview266.head!=head)
        preview266={head,count,prefix266(stream.entries,head,count,true)};
    return true;
}
static bool enter() {
    if (InterlockedCompareExchange(&stream.writing, 1, 0)) {
        InterlockedIncrement(&queueCounts.collision);
        return false;
    }
    // A stop can race the unlocked check in a primary or MPO callback.
    if (stopGate266.closing) {
        InterlockedExchange(&stream.writing, 0);
        return false;
    }
    if (depth() < displayDepth)
        return true;
    InterlockedIncrement(&queueCounts.full);
    InterlockedExchange(&stream.writing, 0);
    return false;
}
static void publish(Node &n, Object &primary, U base, U offset, const LayerSet &layers) {
    const U tail = U(stream.tail);
    const U count = depth();
    auto &slot = stream.entries[tail % displayDepth];
    slot = {&primary, primary.handle, layers.dma ? layers.dma->handle : nullptr,
            base, offset, layers};
    // The producer never dereferences a shadow pointer. Every retained
    // layer is resolved by its full generation token and pinned again.
    stream.latest = slot;
    if (count + 1 > U(queueCounts.peak))
        queueCounts.peak = LONG(count + 1);
    InterlockedIncrement(&queueCounts.published);
    if (layers.planes && (count || n.display.request))
        InterlockedIncrement(&queueCounts.overlap);
    InterlockedExchange(&stream.tail, LONG(tail + 1));
    InterlockedExchange(&stream.writing, 0);
}
static NTSTATUS enqueuePrimary(Node &n, const DXGKARG_SETVIDPNSOURCEADDRESS *r) {
    if (!n.display.managed)
        return setSource(&n, r);
    if (!enter())
        return STATUS_DEVICE_BUSY;
    NextSource job{};
    auto rc = scheduleSource(&n, r, &job, true);
    if (NT_SUCCESS(rc))
        publish(n, *job.source, job.base, job.offset, {});
    else
        InterlockedExchange(&stream.writing, 0);
    return rc;
}
static bool owned(const Submission &item) {
    auto p = item.primary, o = item.layers.dma;
    if (!p || p->scan < 2 || !item.token || p->handle != item.token ||
        p->image.first * pageBytes != item.offset)
        return false;
    auto &set=item.layers;
    if(set.frame.count){
        for(U i=0;i<set.frame.count;++i){
            auto obj=set.object[i];
            auto z=set.z[i];
            if(!obj || obj->scan<2 || !obj->handle || obj->handle!=set.token[z])return false;
            bool match=false;
            for(U k=0;k<set.planes;++k){
                auto &v=set.report[k]; U page=0;
                if(v.Enabled && v.LayerIndex==z && segmentOffset(Page(v.PhysicalAddress.QuadPart),page)
                   && obj->image.first*pageBytes==page)match=true;
            }
            if(!match)return false;
        }
        return set.object[set.frame.desktop]==p;
    }
    if (!o)
        return true;
    U offset = 0;
    if (o == p || o->scan < 2 || !item.secondary || o->handle != item.secondary)
        return false;
    for (U i = 0; i < item.layers.planes; ++i) {
        const auto &v = item.layers.report[i];
        if (v.Enabled && v.LayerIndex == U(item.layers.layer.below))
            return segmentOffset(Page(v.PhysicalAddress.QuadPart), offset) &&
                   o->image.first * pageBytes == offset;
    }
    return false;
}
// Run before the worker begins any eviction. The current frame retains its
// own two pins until the output confirms the complete flip. Never expose
// queued addresses to a VSync interrupt.
static __declspec(noinline) bool promote(Node &n) {
    auto &d = n.display;
    const bool waited=collecting266;
    collecting266 = false;
    if (d.request) return true;
    const U count = depth();
    if (!count) return true;
    const U head = U(stream.head);
    const Fence now = n.bus.now();
    // Time spent waiting for CTL is not a reason to shorten collection.
    // G252 joined fewer updates per latch under this feedback condition.
    const bool early = confirmed266 && now >= confirmed266 &&
        now - confirmed266 < g271::Window::gather && n.pacing.highResolution && !n.preempt &&
        state.live.frame.count >= 3 && n.trace.sourceHz == 120;
    const bool reusable = preview266.count==count && preview266.head==head;
    auto group = reusable ? preview266.group : prefix266(stream.entries, head, count, early);
    preview266.count=0;
    if(!early)group.gather=false;
    if (group.gather) {
        collecting266 = true;
        return true;
    }
    if (InterlockedCompareExchange(&d.request, -1, 0)) return true;
    for (U i=0; i<group.count; ++i) {
        if (d.source || d.started || d.copy || !owned(stream.entries[(head+i)%displayDepth])) {
            InterlockedIncrement(&queueCounts.invalid);
            InterlockedExchange(&d.request, 0);
            return false;
        }
    }
    const auto &item = stream.entries[(head+group.count-1) % displayDepth];
    if(waited)n.window271.promoted(confirmed266,now);
    state.pending = item.layers;
    state.pending.combined = group.count-1;
    releasePrefix266(stream.entries,head,group.count);
    d.source = item.primary;
    d.sourceOffset = item.offset;
    d.requestedBase = item.base;
    InterlockedExchange(&d.request, LONG(d.count + 1));
    InterlockedExchange(&stream.head, LONG(head + group.count));
    InterlockedIncrement(&queueCounts.promoted);
    ++n.flip.promoted;
    return true;
}
// Called after stopping admission and joining the worker. Only unarmed
// submissions are drained here. The panel is restored by stop().
static __declspec(noinline) void drainQueue() {
    while (depth()) {
        const U head = U(stream.head);
        const auto &item = stream.entries[head % displayDepth];
        releaseScan(*item.primary);
        item.layers.releaseOverlays();
        InterlockedIncrement(&queueCounts.cancelled);
        InterlockedExchange(&stream.head, LONG(head + 1));
    }
    stream.latest = {};
}

struct PlaneRoutes {
    volatile LONG checked, supported, submitted, latched, alphaLatched;
    volatile LONG failedSet, failedRoute, alphaSupported;
};
static PlaneRoutes routes;
// This diagnostic is separate from OS plane requests and is never run
// implicitly. Do not publish live addresses or image contents.
struct OverlayProbe {
    U stage, reason, before, first, last, after, flush, fault;
    U priorExtent, programmed, restored, savedOp, held, startFlip, endFlip, usable;
};
static OverlayProbe trial;
// Worker-owned borrowed view of an already pinned, GPU-filled boot target.
// It never takes a VidMm lease and never increments OS plane counts.
static LayerSet marker;
static Fence markerSince;
struct PatternAudit {
    U writes, accepted, retired, recovered, failed, lastFrame, atFlush, mask, fsr;
    U extMask, lastCause, firstCounter, finalCounter;
};
static PatternAudit audit;
struct PatternWalk {
    U pass,stableMask,heldMask,liveFrame,clockBits,ubwcStatus;
};
static PatternWalk walk;
// Read only the worker-owned VIG2 geometry. No addresses, pixels or writes
// from the monitoring thread. The final sample survives layer withdrawal.
struct RotationTrace {
    U pass,format,crop,extent,dest,mode,source,output;
    U stepX,stepY,uvX,uvY,preload,clearStatus,counter;
};
static RotationTrace rotationTrace;
static bool retirePattern(U cause);
static const LayerSet &visible(const LayerSet &os) {
    return marker.dma && !os.dma ? marker : os;
}

static bool physical(const U *pfns, U count, U &pa) {
    if (!count || count > dpu::pages || pfns[0] < 0x80000 || pfns[0] > screen::gop / pageBytes - count)
        return false;
    for (U k = 1; k < count; k++)
        if (pfns[k] != pfns[0] + k)
            return false;
    pa = pfns[0] * pageBytes;
    return true;
}
static bool native(const Object &o) {
    auto &h = o.header;
    return h.format == 87 && (h.flags == primaryImage || !h.flags) && h.w == width && h.h == height &&
           h.pitch == row && scanBacking(h,o.image.pages);
}
static bool logical275(const Object &o) {
    auto &h=o.header;
    return g266::small(h.w,h.h) && h.format==87 && validHeader(h) &&
        h.pitch==g266::strideFor(h.w) && scanBacking(h,o.image.pages) &&
        (!h.flags || h.flags==primaryImage || h.flags==paddedImage);
}
static U modeIndex275(U w){return w==720?2:w==1080?1:0;}
static bool pinnedLayer(Scheduler &s, Object &o) {
    auto &a = *s.commands->hardware->adapter;
    U va = 0;
    if(o.scan<2 || o.image.leased || primary(s,o.image) || !mappedAddress(a.space,o.image,va))return false;
    if(o.header.format==103){
        // A present-only allocation has no graphics writer. Validate the
        // noncached VidMm aperture and order every Lock/Unlock on the worker.
        Binding b{o.handle,o.image.id,o.image.epoch,va};
        return s.osImports && s.visible && s.visible(s.encoder,b,o.image.bytes);
    }
    return o.image.ready && o.image.timeline==s.commands;
}
// Descriptor order follows Frame, not DDI order. A zero length means that
// the original linear PFNs are used. Only the worker can change this batch.
struct ScanImage266 {
    Object *obj;
    U first,pages;
    bool scratch;
};
struct Compression {
    Fence signal,start;
    Allocation *output;
    U slot,used;
    ScanImage266 scan[g266::maxLayers];
};
static Compression compression;

static bool current266(const Object &o,Fence retired){
    return renderOnly(o.header) && scanBacking(o.header,o.image.pages) &&
           o.tileWriter>=g266::Upload && o.tileWriter<=g266::Draw &&
           o.tileFence && o.tileFence==o.image.ready && o.tileFence<=retired &&
           o.tileEpoch==o.image.epoch && (o.tileEpoch&1);
}
static void observe266(volatile LONG *bins,const g266::Frame &frame,U kind=0){
    U mask=frame.count>=3?1u:0u;
    for(U i=0;i<frame.count;i++){
        auto &v=frame.view[i];
        if(g266::scaled(v))mask|=2;
        if(v.rotation!=g266::Rotation::R0)mask|=4;
        if(v.image.fmt==g266::Format::NV12){
            mask|=8;
            using V=g268::Video;
            nv268.record(v,bins==osPlanes.supported?V::Supported:
                           bins==osPlanes.accepted?V::Accepted:V::Latched);
        }
        if(v.image.ubwc)mask|=16;
    }
    if(kind)mask|=16;
    if(kind&2)mask|=32;
    for(U i=0;i<6;i++)if(mask&(1u<<i))InterlockedIncrement(bins+i);
}
static DisplayExtension::Result prepare(Scheduler &s, Object &o, U slot) {
    using E = DisplayExtension;
    auto &r = state;
    auto &t = r.stats;
    auto &d = *s.display;
    auto &a = *s.commands->hardware->adapter;
    auto &p = r.owner->panel->panel;
    if (slot >= privateSlots || slot == d.front)return E::Fault;
    const U logical=r.pending.plan.logical;
    // PM4 authorization or recording may be busy after aliases were bound.
    // Re-enter only for this exact job, without projecting the frame twice.
    if(r.staged)return logical && r.next==&o && extension.scaledFront278==&o &&
        p.pa[slot]==d.entries[slot].physical ? E::Copy:E::Fault;
    if(extension.scaledFront278)return E::Fault;
    if(logical && (!logical275(o) || logical!=o.header.w || !r.translated ||
       !r.pending.frame.count || r.pending.frame.count>g266::maxLayers ||
       r.pending.frame.desktop>=r.pending.frame.count ||
       r.pending.object[r.pending.frame.desktop]!=&o || !r.pending.dma || extension.parking ||
       compression.signal || !r.healthy() || (marker.dma && !retirePattern(12))))return E::Fault;
    if(!logical && g266::small(o.header.w,o.header.h)){
        if (r.pending.dma || compression.signal || !r.healthy() ||
            (marker.dma && !retirePattern(12)))return E::Fault;
        p.pa[slot]=d.entries[slot].physical;
        ++t.copied;
        InterlockedIncrement(&panelStats.scaleSubmits);
        return E::Copy;
    }
    if (!logical && !native(o))
        return E::Fault;
    if (extension.parking) {
        if (r.pending.dma || extension.front[0] != &o || !r.healthy())
            return E::Fault;
        // Parking writes the private primary. It must not overwrite a
        // tile, chroma plane or strip still being read by the marker.
        if (marker.dma && !retirePattern(12))
            return E::Fault;
        // Both private frames have permanent identity mappings. Only
        // issueSurface writes the inactive one. latched() still invalidates
        // the old DPU aliases and waits for TLBI before dropping the pins.
        p.pa[slot] = d.entries[slot].physical;
        ++t.copied;
        return E::Copy;
    }
    auto &pending=r.pending;
    pending.desktopTiled=!logical && renderOnly(o.header);
    if(pending.desktopTiled && (!r.translated || marker.dma) &&
       (!r.translated || !retirePattern(14)))return E::Fault;
    auto &frame=pending.frame;
    Object *secondary=pending.dma;
    auto &job=compression;
    auto &queue=s.commands->queue;
    auto &timing=compressionTiming;
    auto spare=d.entries[slot].image;
    const U limit=frame.count?frame.count:2;
    auto sourceAt=[&](U i)->Object*{
        return frame.count?(i==frame.desktop?nullptr:pending.object[i]):(i?secondary:nullptr);
    };
    const bool complete=job.signal!=0;
    if(complete){
        if(job.slot!=slot || !spare || job.output!=spare || !spare->leased || queue.lost)
            return E::Fault;
        if(job.signal>queue.retired)return E::Wait;
        for(U i=0;i<limit;i++){
            auto obj=sourceAt(i);
            if(!obj)continue;
            if(job.scan[i].obj!=obj || !obj->image.leased || obj->readers)return E::Fault;
            obj->image.leased=false;
        }
        spare->ready=job.signal;
        spare->timeline=s.commands;
        timing.gpuUs+=U((p.bus.now()-job.start)/10);
        ++timing.completed;
        ++osPlanes.convertedDone;
        job.signal=0;
    }
    for(U i=0;i<limit;i++){
        auto obj=sourceAt(i);
        if(!obj)continue;
        if(obj->image.leased || obj->readers){
            ++t.busy;
            return complete?E::Fault:E::Wait;
        }
        if(!pinnedLayer(s,*obj) || !scanBacking(obj->header,obj->image.pages))return E::Fault;
    }
    if(logical && (g266::project278(frame,features275,pending.plan,&frame)!=g266::Reject::None ||
                   pending.plan.logical!=logical))return E::Fault;
    if(!complete){
        job={};
        pending.tiledKind=0;
        pending.layer.metaPages=0;
        pending.resident=pending.drawn=pending.cached=pending.converted=0;
        bool eligible=secondary && r.translated && !marker.dma;
        if(frame.count && !eligible){
            for(U i=0;i<frame.count;i++)if(frame.view[i].image.ubwc){
                if(!r.translated || (marker.dma && !retirePattern(13)))return E::Fault;
                eligible=true;
            }
        }
        const U room=spare && spare->leased && spare->pages==scanPages ? spare->bytes:0;
        // Mandatory inline rotations have priority. Admission budgets the
        // worst case (all need scratch). Reuse any valid resident attachment
        // regardless of the inactive buffer budget.
        if(frame.count)for(U i=0;i<frame.count;i++){
            auto &v=frame.view[i];
            if(i==frame.desktop)continue;
            if(v.image.ubwc && !renderOnly(pending.object[i]->header) && !g266::turn(v.rotation)){
                v.image.ubwc=false;
                v.image.bytes=linearPages(pending.object[i]->header)*pageBytes;
            }
        }
        if(eligible)for(U pass=0;pass<2;pass++)for(U i=0;i<limit;i++){
            auto obj=sourceAt(i);
            if(!obj)continue;
            auto &entry=job.scan[i];
            const auto &h=obj->header;
            auto &im=frame.view[i].image;
            bool required=renderOnly(h) || (frame.count && g266::turn(frame.view[i].rotation));
            if(required!=(pass==0))continue;
            if(logical && !renderOnly(h))continue; // no private scratch in scaled mode
            entry.obj=obj;
            // Transfer alignment describes a scratch conversion only.
            // Native resources own padded color and metadata planes.
            const bool nativeTile=renderOnly(h);
            if(h.format==103 || (!nativeTile && !g266::canTile(h.w,h.h,h.pitch))){
                if(required)return E::Fault;
                continue;
            }
            auto tile=g266::tiled(h.w,h.h);
            if(!tile || (nativeTile && (tile.bytes!=attachmentPages(h)*pageBytes ||
               obj->image.pages!=attachmentPages(h))))return E::Fault;
            bool resident=current266(*obj,queue.retired);
            if(!resident && renderOnly(h)){
                // Eviction preserves the sole physical layout. An imported
                // ready allocation has no local writer to attribute it to.
                if(obj->image.ready!=~Fence(0)){++tiles266.stale;return E::Fault;}
                resident=true;
            }
            if(!resident && (tile.bytes>room-job.used || (!frame.count && !pending.layer.below))){
                if(required)return E::Fault;
                ++timing.unsupported;
                continue;
            }
            if(frame.count){
                auto old=im;
                im.ubwc=true;im.bytes=tile.bytes;im.pitch=tile.pitch;
                if(!logical && g266::allocate(frame,features275,pending.plan)!=g266::Reject::None){
                    im=old;
                    if(required)return E::Fault;
                    continue;
                }
            }else{
                pending.layer.pitch=tile.pitch;
                pending.layer.metaPages=(unsigned short)(tile.meta/pageBytes);
            }
            entry.pages=tile.bytes/pageBytes;
            if(resident){
                entry.first=obj->image.first;
                if(entry.pages!=attachmentPages(h))return E::Fault;
                if(obj->tileWriter==g266::Upload || obj->image.ready==~Fence(0)){
                    pending.tiledKind|=1;
                    ++pending.cached;
                }else{
                    pending.tiledKind|=2;
                    ++pending.resident;
                    pending.drawn+=obj->tileWriter==g266::Draw;
                }
            }else{
                entry.first=spare->first+job.used/pageBytes;
                entry.scratch=true;
                job.used+=tile.bytes;
                pending.tiledKind|=1;
                ++pending.converted;
            }
        }
        if(job.used){
            U dst=0;
            if(!mappedAddress(a.space,*spare,dst))return E::Fault;
            const Allocation *grants[g266::maxLayers]{spare};
            U grantCount=1;
            for(U i=0;i<limit;++i)if(job.scan[i].scratch){
                if(!job.scan[i].obj || grantCount==g266::maxLayers)return E::Fault;
                grants[grantCount++]=&job.scan[i].obj->image;
            }
            auto access=authorize(*s.commands,0,grants,grantCount);
            if(access==pm4::Result::Busy)return E::Wait;
            if(access!=pm4::Result::Ready)return E::Fault;
            pm4::Recording recording{};
            auto rc=pm4::beginRecording(queue,queue.lastTick,recording);
            if(rc==pm4::Result::Busy)return E::Wait;
            if(rc!=pm4::Result::Ready)return E::Fault;
            U words=0;
            for(U i=0;i<limit;i++){
                auto &entry=job.scan[i];
                if(!entry.scratch)continue;
                auto &src=*entry.obj;
                U va=0;
                if(!mappedAddress(a.space,src.image,va) ||
                   (src.image.ready!=~Fence(0) && src.image.ready>queue.retired))return E::Fault;
                auto &h=src.header;
                g266::Target tile{dst+(entry.first-spare->first)*pageBytes,entry.pages*pageBytes,h.w,h.h};
                if(renderOnly(h) || !tile.checked())return E::Fault;
                U n=g266::blit(recording.cpu+words,recording.room-words,
                      {tile.address,h.w,h.h,h.pitch,h.format==28,true},
                      {va,h.w,h.h,h.pitch,h.format==28,false},
                      {Kind::Copy,0,layer,{0,0,h.w,h.h},0,0,0});
                if(!n)return E::Fault;
                words+=n;
            }
            Fence fence=0;
            if(pm4::commitRecording(queue,recording,words,fence)!=pm4::Result::Ready || !fence)
                return E::Fault;
            // Hold every participating image through the common completion,
            // including native attachments and the unchanged linear planes.
            for(U i=0;i<limit;i++)if(auto obj=sourceAt(i))obj->image.leased=true;
            spare->ready=0;
            job.output=spare;job.start=p.bus.now();job.signal=fence;job.slot=slot;
            ++timing.queued;++osPlanes.converted;
            return E::Wait;
        }
    }
    // Compute at the passive prepare boundary, once per finished group.
    pending.bandBytes=0;
    if(frame.count){
        Fence actual=traffic(pending);
        pending.bandBytes=g266::scanBudget(frame,pending.plan,actual);
        if(cadence.urgent && frame.count>=3 && frame.hz==120 && g266::vote(actual*2,120))
            pending.bandBytes=actual*2;
        cadence.log.peakBytes=U(pending.bandBytes);
        cadence.log.boosts+=pending.bandBytes>actual;
    }
    ++t.candidates;
    auto list = a.space.ledger->pfns + o.image.first;
    U base = 0;
    if (r.translated) {
        if (!r.healthy())
            return E::Fault;
        auto start = r.io.bus->now();
        // The private output has a permanent identity map. Publish only
        // the overlay aliases until the inactive primary has been rendered.
        base = logical ? d.entries[slot].physical : dpu::alias(slot, 0);
        if (!base || (!logical && !r.tables->bind(base, list, o.image.pages)))
            return E::Fault;
        if(pending.frame.count){
            for(U i=0;i<pending.frame.count;i++){
                if(i==pending.frame.desktop){pending.addr[i]=base;continue;}
                auto &entry=job.scan[i];
                auto obj=pending.object[i];
                if(!obj)return E::Fault;
                auto address=dpu::alias(slot,i+(i<frame.desktop));
                pending.addr[i]=address;
                U first=entry.pages?entry.first:obj->image.first;
                U pages=entry.pages?entry.pages:linearPages(obj->header);
                if(!r.tables->bind(address,a.space.ledger->pfns+first,pages))return E::Fault;
            }
        }else if(secondary){
            auto &entry=job.scan[1];
            pending.layer.base=dpu::alias(slot,1);
            U first=entry.pages?entry.first:secondary->image.first;
            U pages=entry.pages?entry.pages:linearPages(secondary->header);
            if(!r.tables->bind(pending.layer.base,a.space.ledger->pfns+first,pages))return E::Fault;
        }
        if (!r.sync())
            return E::Fault;
        U elapsed = U((r.io.bus->now() - start) / 10);
        t.pageUs += elapsed;
        if (elapsed > t.maxUs)
            t.maxUs = elapsed;
        ++t.aliases;
    } else if (!secondary && r.stats.stage >= 4 && !(t.sctlr & 1) && physical(list, scanPages, base)) {
        ++t.linear;
    } else {
        if (secondary)
            return E::Fault;
        p.pa[slot] = d.entries[slot].physical;
        ++t.copied;
        return E::Copy;
    }
    p.pa[slot] = base;
    r.staged = true;
    r.next = &o;
    if(logical){
        extension.scaledFront278=&o;
        ++t.copied;
        InterlockedIncrement(&panelStats.scaleSubmits);
        return E::Copy;
    }
    return E::Prepared;
}

// Sample a compact description of the extended notification, never the VA
// or allocation token. One word contains order, enabled mask and disables.
static volatile LONG64 lastExtended;
static_assert(g266::maxLayers==dpu::displayLayers &&
              sizeof(extension.front)/sizeof(extension.front[0])==g266::maxLayers &&
              sizeof(panelStats.layerCount)/sizeof(LONG)==g266::maxLayers+1);
static g266::Tickets275 tickets;
static bool latched(Scheduler &s, U slot) {
    auto &r = state;
    if (!r.healthy()) {
        ++r.stats.faults;
        return false;
    }
    auto &flow=r.owner->flow;
    if(!flow.validate(r.pending,g266::maxLayers))return false;
    auto prior = s.display->front;
    if(!tickets.permit(prior,slot)){++geometry275.rejected;return false;}
    if (prior < privateSlots && prior != slot && r.translated && extension.front[0]) {
        // Break-before-make. Revoke the previous aliases and wait for the
        // bank's own TLBI completion before VidMm can unmap a single PFN.
        for(U i=0;i<r.live.slotsUsed();i++)
            if(!r.tables->bind(dpu::alias(prior,i),nullptr,0))return false;
        if (!r.sync())
            return false;
    }
    // No fallible checks beyond this point. Swap the entire front before
    // returning any lease, including repeated layers on the new front.
    Object *drop[g266::maxLayers]{};
    for(U i=0;i<g266::maxLayers;++i)drop[i]=extension.front[i];
    auto old = drop[0], overlay = drop[1];
    extension.front[0] = r.next;
    for(U i=1;i<g266::maxLayers;++i){
        extension.front[i]=r.pending.overlay(i);
    }
    if(r.staged){
        if(r.pending.desktopTiled){
            ++tiles266.desktopTiled;
            if(r.pending.resident==7)++tiles266.eightNative;
        }else ++tiles266.desktopLinear;
    }
    const U mode=modeIndex275(r.pending.plan.logical);
    if(r.pending.frame.count){
        ++geometry275.latched[mode];
        routes276.record(2,r.pending.frame,r.pending.plan.logical);
        if(r.pending.plan.dual)++geometry275.pairs;
    }
    if(!mode && r.live.plan.logical)++geometry275.restores;
    observe266(osPlanes.latched,r.pending.frame,r.pending.tiledKind);
    U active=r.pending.frame.count?r.pending.frame.count:(r.pending.dma?2u:1u);
    if(active<=g266::maxLayers){
        const U compressed=r.pending.resident+r.pending.cached+r.pending.converted;
        // Bounded by Flow::validate prior to alias revocation.
        ++tiles266.counts[compressed];
        if(r.pending.resident==7)++tiles266.allNative;
        for(U i=0;i<r.pending.frame.count;i++){
            if(i==r.pending.frame.desktop)continue;
            auto &v=r.pending.frame.view[i];
            ++tiles266.angles[U(v.rotation)];
            if(g266::scaled(v)){
                ++tiles266.scaled;
                if(v.image.fmt==g266::Format::NV12)++tiles266.scaledVideo;
            }
        }
        tiles266.nativeLayers+=r.pending.resident;
        tiles266.drawLayers+=r.pending.drawn;
        tiles266.cachedLayers+=r.pending.cached;
        tiles266.scratchLayers+=r.pending.converted;
        tiles266.linearLayers+=active-1-compressed;
        if(active==1 && r.live.dma)++tiles266.drained;
        InterlockedIncrement(&panelStats.layerCount[active]);
        if(active>=3)InterlockedIncrement(&panelStats.multiLatched);
        if(active>U(panelStats.maxLatched))InterlockedExchange(&panelStats.maxLatched,LONG(active));
    }
    if (active != r.live.slotsUsed()) InterlockedIncrement(&panelStats.changes);
    for(U i=0;i<r.pending.planes;i++)
        if(!r.pending.report[i].Enabled)InterlockedIncrement(&panelStats.disables);
    if(r.pending.planes>=3 || r.pending.frame.count){
        // Eight 3-bit raw indices, explicit count, joined count, two
        // independent masks. The monitor must never see a torn receipt.
        Fence report=Fence(r.pending.planes)<<24 | Fence(r.pending.combined)<<28;
        for(U i=0;i<r.pending.planes;i++){
            const auto &v=r.pending.report[i];
            report|=Fence(v.LayerIndex)<<(3*i);
            report|=Fence(1)<<((v.Enabled?32:40)+v.LayerIndex);
        }
        InterlockedExchange64(&lastExtended,LONG64(report));
    }
    confirmed266 = r.owner->bus.now();
    if (r.pending.combined) {
        InterlockedExchangeAdd(&panelStats.layerCount[0],LONG(r.pending.combined));
        ++geometryStats.count[0];
    }
    observe(r.live,r.pending);
    r.live = r.pending;
    r.pending = {};
    r.stats.direct += r.staged && !mode;
    r.stats.mixed += !!r.live.dma;
    if (r.live.dma) {
        InterlockedIncrement(&updates.mixed);
        if (r.live.layer.alpha)
            InterlockedIncrement(&updates.alpha);
    } else if (overlay)
        InterlockedIncrement(&updates.removed);
    if (r.live.dma && r.live.layer.below) {
        InterlockedIncrement(&routes.latched);
        if (r.live.layer.alpha)
            InterlockedIncrement(&routes.alphaLatched);
    }
    r.stats.disabled += overlay && !r.live.dma;
    ++r.stats.frames;
    r.next = nullptr;
    r.staged = false;
    r.owner->panelIrq.accepted();
    ++flow.accepted;
    for(U i=1;i<g266::maxLayers;++i)if(drop[i]){
        releaseScan(*drop[i]);
        ++flow.retiredLayers;
    }
    if (old) {
        releaseScan(*old);
        ++r.stats.retired;
        ++flow.released;
    }
    tickets.retire();
    if(tickets.released)++geometry275.released;
    return true;
}

// Verify the same inherited interface and VIG geometry as Panel::route.
// Accept the additional DMA0 route only when every programmed register agrees.
struct RouteView {
    State &r;
    U expected;
    U read(U id, U off) {
        auto v = r.io.bus->read(id, off);
        if (r.mixer.active && id == screen::ctl && off == dpu::fetch)
            return v == (dpu::dualFetch | (companion.qos.armed ? 2u : 0u)) ? dpu::inheritedFetch : ~0u;
        if (r.mixer.active && id == screen::ctl && (off == 0 || off == 4))
            return v == expected ? dpu::inherited : ~0u;
        return v;
    }
};
template<class Pipe> static bool source(Pipe &io, const dpu::Layer &l) {
    return state.mixer.extent(io,l.size) && io.dma(20)==l.data() && io.dma(36)==l.pitch &&
           io.dma(0)==l.size && io.dma(8)==l.src && io.dma(12)==l.size && io.dma(16)==l.dst &&
           io.dma(48)==l.format() && io.dma(52)==(l.metaPages?0x3010002u:0x3020001u) && io.dma(56)==l.mode() &&
           (!l.metaPages || (io.dma(28)==l.base && io.dma(40)==l.flags() &&
                            io.dma(0x44)==0x40000000 && io.dma(0x48)==0xc0087)) &&
           !io.dma(0x70) && !io.dma(0x170);
}
static g266::PrimaryScan primaryScan;
static g266::ScanTail tail266;
static g266::Kick::Endpoint end269;
static bool route(U base, const LayerSet &set) {
    if(primaryScan.compressed!=set.desktopTiled || primaryScan.logical)return false;
    auto &r = state;
    if(set.frame.count){
        Route266 view{set.plan};
        screen::Panel<Route266> panel{view};
        return r.mixer.active && panel.route(base,set.desktopTiled,tail266.live) && bank.latched(ext,set.frame,set.plan,set.addr);
    }
    if(bank.mask)return false;
    auto rows = dpu::parts(set.layer);
    if (companion.qos.armed != (set.dma && rows.pair))
        return false;
    RouteView view{r, dpu::routing(set.layer, rows.pair)};
    screen::Panel<RouteView> panel{view};
    if (!panel.route(base,set.desktopTiled) || bool(set.dma) != r.mixer.active)
        return false;
    if (!set.dma)
        return true;
    auto &l = set.layer;
    auto &io = r.io;
    if (!source(io,rows.left) || (rows.pair && !source(companion,rows.right)))
        return false;
    for (U k = 0; k < 2; k++)
        if (io.mix(k, dpu::lowerOp) != (l.below ? 0x100u : r.mixer.lower[k][0]) ||
            io.mix(k, dpu::lowerOp + 4) != (l.below ? 0xff0000u : r.mixer.lower[k][1]) ||
            io.mix(k, dpu::stageOp) != (l.alpha ? 0x600u : 0x100u) ||
            io.mix(k, dpu::stageOp + 4) != 0xff0000)
            return false;
    return true;
}
#include "../../../gpu266/edge266.inc"
// Sole owner is the passive worker. The mode-change gate spans the
// entire manual transfer, including restoration and readback of AR1.
template<class Bus> static bool finishPosted266(Bus &bus,bool abort){
    if(abort)preview266.count=0;
    if(!posted266.paused)return true;
    if(abort)posted266.flags|=g266::Kick::fault;
    const bool ok=posted266.restore(bus,screen::iface);
    flags266=posted266.flags;
    if(!ok || (flags266&g266::Kick::fault))policy266.broken=true;
    KeSetEvent(&panelGate266,IO_NO_INCREMENT,FALSE);
    return ok;
}
// Called before dispatch even if Windows is idle. An unconfirmed scan is
// never converted to an automatic refresh by a timeout.
template<class Bus> static bool serviceTail266(Bus &bus){
    if(!tail266.live)return true;
    if(!tail266.idle(bus,screen::iface,screen::ctl) ||
       !tail266.idle(bus,screen::iface,screen::ctl)){
        const auto now=bus.now();
        return now>=tail266.since && now-tail266.since<1500000;
    }
    g266::Kick k{};
    if(!k.restore(bus,screen::iface))return false;
    if(k.flags&g266::Kick::fault)policy266.broken=true;
    // Both idle() reads above verified AC=old+1, AR off, TE and no
    // outstanding command. Carry the expected counter through one flush.
    end269={!policy266.broken && !rateWaiters266 && !stopGate266.closing,tail266.ac+1};
    tail266={};
    KeSetEvent(&panelGate266,IO_NO_INCREMENT,FALSE);
    return true;
}
template<class Bus> static void stopPosted266(Bus &bus){
    if(tail266.live){
        const auto start=bus.now();
        while(tail266.live && bus.now()-start<333333){
            if(!serviceTail266(bus))return;
            if(tail266.live)bus.sleep();
        }
        if(tail266.live)return;
    }
    preview266.count=0;
    if(!posted266.paused)return;
    // A fault can interrupt a posted frame. Do not rearm while hardware
    // still owns the transfer. Leave the mode gate closed on a hard fault.
    const auto start=bus.now();
    while(bus.read(screen::ctl,0x1c) || !g266::Kick::terminal(bus.read(screen::iface,0x2b0)) ||
          !g266::Kick::recognized(bus.read(screen::ctl,0x64)) ||
          bus.read(screen::ctl,0x18)){
        if(bus.now()-start>=333333)return;
        bus.sleep();
    }
    finishPosted266(bus,true);
}
// No unverified topology changes or format writes while WR is active.
// This callback runs only after stage() has resolved the complete lease set.
static bool defer266(){
    auto &r=state;
    auto &n=*r.owner;
    if(r.staged && !n.stopping && !stopGate266.closing && !extension.parking &&
       !rateWaiters266 && !n.failed && n.trace.stage==20){
        const auto a=traffic(visible(r.live)),b=traffic(visible(r.pending));
        const auto bytes=a>b?a:b;
        const auto hz=n.trace.sourceHz;
        if(n.flow.defer(voter,rsc,n.bus.now(),bytes,hz,g266::vote(bytes,hz)))return true;
    }else {n.flow.since=0;++n.flow.skipped;}
    if(!tail266.live)return false;
    const auto &s=r.pending;
    if(rateWaiters266 || stopGate266.closing || r.owner->stopping || r.owner->failed ||
       r.owner->trace.stage!=20 || r.owner->trace.sourceHz!=120 ||
       !r.live.desktopTiled || !s.desktopTiled || !s.dma || !primaryScan.compressed ||
       !s.frame.count || s.frame.hz!=120 || extension.parking || marker.dma ||
       companion.qos.armed || dpu::parts(s.layer).pair ||
       !bank.reusable(r.live.frame,r.live.plan,s.frame,s.plan))return true;
    auto &bus=r.owner->panel->panel.bus;
    const U sources=g266::rgbFlush(s.plan.flush,0,true);
    if(policy266.select(s.frame.count,sources,bus.now())!=g266::Kick::applied)return true;
    const auto wr=bus.read(screen::iface,0x2b0);
    return wr<tail266.line || wr>=2900 || bus.read(screen::iface,0x2c0) ||
        !g266::Kick::active(wr,bus.read(screen::ctl,0x64),bus.read(screen::ctl,0x1c),
            bus.read(screen::ctl,0x18),bus.read(screen::iface,0xac),tail266.ac-1);
}
static void flush(U address, const LayerSet &set,U keep=0) {
    auto &r = state;
    auto &p = r.owner->panel->panel;
    auto &t = displayTiming;
    mdpReader.log.begin();
    sweep.active=false;
    probe266.armed=false;
    auto rows = dpu::parts(set.layer);
    bool pair = set.dma && rows.pair;
    bool prior = companion.qos.armed;
    U extra = (prior || pair) ? dpu::dma1Flush : 0;
    U mask = dpu::dmaFlush | 3 | extra;
    bool wasExtended=!!bank.mask;
    g266::Kick kick{};
    auto priorEnd=end269;
    auto &diag269=r.owner->session269;
    diag269.tails+=priorEnd.checked;
    end269={};
    flags266=0;
    bool locked=false;
    const bool monitor=set.dma && set.desktopTiled && &set==&r.pending &&
        r.owner->trace.stage==20 && !r.owner->stopping && !r.owner->failed &&
        r.owner->trace.sourceHz==120 && !marker.dma && !extension.parking;
    auto prepare=[&](){
        if(tail266.live){
            const U sources=g266::rgbFlush(set.plan.flush,mask,true);
            probe266.begin(p,screen::ctl,screen::iface,sources);
            // Same persistent gate, no AR write and no new disabled interval.
            if(!tail266.prepare(p.bus,screen::iface,screen::ctl,kick)){
                // The old scan may end between defer() and this last check.
                // No PREPARE or SSPP write was issued. Keep the gate and the
                // original tail deadline until serviceTail266 verifies idle.
                extension.retryStart279=true;
                return;
            }
            tail266={};
            return;
        }
        if(rateWaiters266 || !monitor || stopGate266.closing || !r.live.desktopTiled || !primaryScan.compressed || prior || pair ||
           set.frame.hz!=120 || p.read(screen::iface,0x2b4)!=0x80000001)return;
        const U sources=g266::rgbFlush(set.plan.flush,mask,true);
        const U choice=policy266.select(set.frame.count,sources,p.bus.now());
        if(choice!=g266::Kick::applied){kick.flags=choice;return;}
        kick.flags=g266::Kick::skipped|g266::Kick::Gate;
        LARGE_INTEGER zero{};
        if(!panelAssigned || KeWaitForSingleObject(&panelGate266,Executive,KernelMode,FALSE,&zero)!=STATUS_SUCCESS)return;
        locked=true;
        kick.flags=g266::Kick::skipped|g266::Kick::Mode;
        if(stopGate266.closing || r.owner->stopping || r.owner->failed || r.owner->trace.sourceHz!=120)return;
        probe266.begin(p,screen::ctl,screen::iface,sources);
        if(!r.owner->panelIrq.healthy() ||
           !r.owner->epoch267.panelReady(r.owner->panelIrq) || rateWaiters266 ||
           r.owner->scheduler.resetting || extension.parking || !primaryScan.compressed)
            priorEnd.checked=false;
        diag269.eligible+=priorEnd.checked;
        kick.prepare(p.bus,screen::iface,screen::ctl,priorEnd);
    };
    if(set.frame.count){
        if(!wasExtended){
            companion.disable();
            r.mixer.clear(r.io);
            policy.restore(r.io);
            companion.verify=verifyPolicy=false;
        }
        if(wasExtended && !keep && !marker.dma && &set==&r.pending &&
           bank.moveRgb(ext,r.live.frame,r.live.plan,set.frame,set.plan,set.addr,
                        r.live.addr,&mdpReader.log.pulse.suppressed,prepare,&extension.retryStart279)){
            // On a proven stable 120 Hz RGB route only SSPPs were touched.
            // Never omit a used DMA/VIG, and do not carry a stale DMA0 bit.
            const bool same=r.live.desktopTiled && set.desktopTiled && primaryScan.compressed &&
                set.frame.hz==120 && r.owner->trace.sourceHz==120 && !prior && !pair &&
                !extension.parking && !r.owner->stopping && !r.owner->failed &&
                r.owner->trace.stage==20 && (kick.paused || p.read(screen::iface,0x2b4)==0x80000001);
            mask=g266::rgbFlush(set.plan.flush,mask,same);
            ++t.fast;
            if(set.plan.dual)++geometry275.pairedQuick;
        }else if(extension.retryStart279){
            probe266.armed=false;
            ++deferredStarts279;
            return;
        }else{
            mask|=bank.apply(ext,set.frame,set.plan,set.addr,keep);
            ++t.full;
        }
        r.mixer.active=true;
    }else{
    if(wasExtended){
        mask|=bank.clear(ext);
        r.mixer.active=false;
    }
    if (pair)
        companion.enable();
    else
        companion.disable();
    if (set.dma) {
        if (!policy.armed) {
            policy.arm(r.io);
            verifyPolicy = true;
            ++t.enabled;
            for (U i=0; i<6; ++i)
                t.saved[i] = policy.saved[i];
        }
        if (r.mixer.active && r.live.dma && !marker.dma && &set == &r.pending &&
            prior == pair && dpu::compatible(r.live.layer, set.layer)) {
            auto old = dpu::parts(r.live.layer);
            dpu::update(r.io,old.left,rows.left);
            if (pair)
                dpu::update(companion,old.right,rows.right);
            mask = dpu::sources | extra;
            ++t.fast;
            t.moved += r.live.layer.dst != set.layer.dst;
        } else {
            if (pair)
                dpu::Mixer::programSource(companion,rows.right);
            r.mixer.program(r.io,rows.left,pair);
            verifyPolicy=true;
            if(pair) companion.verify=true;
            ++t.full;
        }
    } else {
        r.mixer.clear(r.io);
        if (policy.armed) {
            policy.restore(r.io);
            verifyPolicy = true;
            ++t.restored;
        }
    }
    }
    // Initial sticky errors can come from the previous owner. Never W1C.
    auto &health=r.owner->health;
    if(set.desktopTiled && !health.initialValid){
        for(U side=0;side<2;side++){
            health.initial[2*side]=p.read(screen::pipe0+side,0x138);
            health.initial[2*side+1]=p.read(screen::pipe0+side,0x12c);
        }
        health.initialValid=1;
    }
    primaryScan.program(p.bus,screen::pipe0,address,set.desktopTiled);
    p.bus.barrier();
    if(monitor && !probe266.armed)probe266.begin(p,screen::ctl,screen::iface,mask);
    probe266.row.mask=mask;
    kick.submit(p.bus,screen::iface,screen::ctl,mask);
    if(kick.fromEnd){
        ++diag269.prepared;
        if(kick.flags&g266::Kick::applied)++diag269.starts;
        else ++diag269.late;
    }
    if(kick.paused){
        posted266=kick;
        postBegin266(cadence.log.done,mask,kick.priorAC);
    }
    else if(locked)KeSetEvent(&panelGate266,IO_NO_INCREMENT,FALSE);
    flags266=kick.flags;
    if(flags266&g266::Kick::fault)policy266.broken=true;
    if(!monitor || (mask&g266::routeBits))policy266.idle();
    p.current = address;
    p.submittedAt = kick.paused ? kick.priorAC : p.counter();
    p.touched = p.pending = true;
    r.owner->panel->start = p.bus.now();
    observeFlush(set);
}
static bool ready280(){
    auto &n=*state.owner;
    return !n.stopping && !n.failed && n.trace.stage==20 && n.trace.sourceHz==120 &&
           !stopGate266.closing && !rateWaiters266 && !extension.parking &&
           !n.scheduler.failed && !n.scheduler.resetting && primaryScan.compressed &&
           n.panelIrq.healthy() && n.epoch267.panelReady(n.panelIrq);
}
static bool steady280(U ac){
    auto &p=state.owner->panel->panel;
    return ready280() && p.read(screen::iface,0x288)==g266::Kick::external &&
        p.read(screen::iface,0x2b4)==g266::Kick::ar && !p.read(screen::ctl,0x18) &&
        !p.read(screen::ctl,0x1c) && p.counter()==ac;
}
static bool issue275(void *owner, U from, U to) {
    recheck280.cancel();
    auto &r = state;
    auto &p = r.owner->panel->panel;
    if (!r.healthy())
        return false;
    r.owner->panelIrq.begin();
    r.owner->flow.nextFrame=r.owner->display.flips+1;
    if (!r.mixer.active && !r.pending.dma && !r.pending.desktopTiled && !r.live.desktopTiled)
        return r.old.begin(owner, from, to);
    if (p.pending || to >= p.armed || !p.pa[to] || from == to || (from != slots && from >= p.armed) ||
        p.current != (from == slots ? screen::gop : p.pa[from]))
        return false;
    if (!route(p.current, visible(r.live)) &&
        (!marker.dma || !retirePattern(13) || !route(p.current, r.live)))
        return false;
    if (r.pending.dma && dpu::parts(r.pending.layer).pair && !companion.available() &&
        !(companion.regs && (bank.mask & bank.dual & (1u<<6)) &&
          !companion.dma(0x70) && companion.dma(0x170)==3))
        return false;
    if (marker.dma && r.pending.dma) {
        // A real OS overlay has priority, including during the test.
        marker = {};
        trial.reason = 9;
        trial.last = p.counter();
        trial.held = trial.last - trial.first;
        trial.endFlip = r.owner->display.flips;
    }
    bandwidth(p.bus.now());
    if (marker.dma) {
        // The caller already checked both VIGs, the extended bank, routing,
        // lease set and CTL. No source, mixer or QoS state has changed.
        if (r.live.dma || r.pending.dma || !bank.mask || !r.staged ||
            !g266::baseOnly(p,p.pa[to],marker.addr[0],r.owner->panel->start))
            return false;
        ++audit.writes;
        audit.atFlush=p.submittedAt;
        return true;
    }
    flush(p.pa[to], r.pending);
    if(extension.retryStart279){
        r.owner->panelIrq.busy=0;
        return true; // No ticket, address update, FLUSH or armed transfer.
    }
    if(r.pending.dma){
        bool stable=r.live.planes && r.pending.planes==r.live.planes &&
            r.live.desktopTiled && r.pending.desktopTiled && !extension.parking &&
            r.pending.frame.count>=3 && r.pending.frame.count==r.live.frame.count &&
            r.pending.plan.fetch==r.live.plan.fetch && r.owner->trace.sourceHz==120;
        if(stable)for(U i=0;i<r.live.planes;++i)
            if(!r.live.report[i].Enabled || !r.pending.report[i].Enabled ||
               r.live.report[i].LayerIndex!=r.pending.report[i].LayerIndex)stable=false;
        cadence.begin(r.owner->panel->start,p.submittedAt,p.read(screen::iface,0xa4),
                      p.read(screen::iface,0x298)>>16,p.read(screen::iface,0x2b4),stable);
    }else cadence.idle();
    return true;
}
static bool begin(void *owner,U from,U to){
    const auto width=state.pending.plan.logical;
    if(!tickets.idle(from,to) || (width && !g266::lower278(width))){
        ++geometry275.rejected;
        return false;
    }
    if(extension.retryStart279 || !issue275(owner,from,to))return false;
    if(extension.retryStart279)return true;
    tickets.start(from,to);
    ++geometry275.commits;
    demand.sample(state.pending.plan,state.owner->trace.sourceHz);
    return true;
}
static Scan observe275(void *owner, U next) {
    auto &r = state;
    // clear() already marked the mixer inactive. The flush that removes
    // DMA0 still needs its CTL/route confirmation before dropping the pin.
    if (!r.mixer.active && !r.live.dma && !r.pending.desktopTiled && !r.live.desktopTiled)
        return r.old.poll(owner, next);
    auto &p = r.owner->panel->panel;
    if (!p.pending || next >= p.armed || p.current != p.pa[next])
        return Scan::Fault;
    U frame = p.counter();
    if (marker.dma) {
        const U ctl = p.read(screen::ctl,0x18);
        const U elapsed = frame - p.submittedAt;
        audit.lastFrame=frame;
        audit.mask=ctl;
        const auto action=g266::checkFlip(ctl,elapsed,p.bus.now()-r.owner->panel->start,
            !ctl && elapsed && route(p.current,marker));
        if (action==g266::Step::Wait) return Scan::Pending;
        if (action==g266::Step::Fault) {
            // Do not issue even a restore while CTL is busy.
            audit.lastCause=14;
            audit.fsr=r.io.bank(0x58);
            ++audit.failed;
            return Scan::Fault;
        }
        if (action==g266::Step::Withdraw) {
            if (!retirePattern(elapsed ? 15 : 16)) return Scan::Fault;
            ++audit.recovered;
        } else {
            p.latchedAt=frame;
            p.pending=false;
            ++audit.accepted;
        }
        return Scan::Accepted;
    }
    const U flushMask=p.read(screen::ctl,0x18);
    U mdp=0,rd=0;
    if(r.pending.dma && cadence.active){
        mdp=p.read(screen::iface,0xa4);
        rd=p.read(screen::iface,0x298)>>16;
        const auto observedAt=p.bus.now();
        if(r.pending.frame.count>=3 && cadence.configured())
            mdpReader.log.check(observedAt,cadence.start,flushMask,frame-cadence.baseAc,mdp-cadence.baseMdp);
        if(sweep.active && observedAt>=cadence.start){
            const U before=sweep.seen;
            sweep.pending([&](U off){return p.read(screen::iface,off);},observedAt-cadence.start,flushMask);
            if(before!=sweep.seen){
                const U k=U((observedAt-cadence.start-40000)/30000)+1;
                probe266.update(p,screen::ctl,screen::iface,sweep,k);
            }
        }
        if(cadence.sample(observedAt,flushMask,frame,mdp,rd,
                          !r.owner->stopping && !r.owner->failed && r.owner->trace.stage==20)){
            // Confirm an outstanding latch after observing both edges.
            if(p.read(screen::ctl,0x18)==flushMask && p.counter()==frame &&
               p.read(screen::iface,0x2b4)==0x80000001){
                ++cadence.log.early;
                return Scan::Repeat;
            }
            ++cadence.log.skipped;
        }
    }
    if(posted266.paused){
        using Result=g266::Kick::Result;
        const U wr=p.read(screen::iface,0x2b0);
        const U sched=p.read(screen::ctl,0x64);
        const U start=p.read(screen::ctl,0x1c);
        const auto elapsed=p.bus.now()-r.owner->panel->start;
        auto &endStats=r.owner->end270;
        const bool tracked=posted266.fromEnd;
        const bool priorMotion=posted266.finish270.since!=0;
        const bool manual=tracked && !posted266.advancing &&
            !p.read(screen::iface,0x2c0) && p.read(screen::iface,0x2b4)==1 &&
            p.read(screen::iface,0x288)==g266::Kick::external;
        const auto result=tracked ?
            posted266.sampleEnd(wr,sched,flushMask,frame,elapsed,start,manual) :
            posted266.sample(wr,sched,flushMask,frame,elapsed,start);
        if(!priorMotion && posted266.finish270.since){
            ++endStats.motion;
            endStats.firstWr=wr;endStats.firstAc=frame;
        }
        const auto record=[&](U stateCode){
            postRecord266(stateCode,posted266.flags,{U(elapsed/10),start,sched,wr,
                          flushMask,frame,mdp,p.read(screen::iface,0x2c0)});
        };
        const bool overlapping=result==Result::Wait && !r.owner->stopping && !r.owner->failed &&
            !rateWaiters266 && !stopGate266.closing && posted266.stream(wr,sched,start,flushMask,frame,
                                                              p.read(screen::iface,0x2c0));
        if(overlapping){
            // AC retired the previous image, the new image is scanning.
            // Re-read live hardware and then take the normal address and
            // route checks below. The new front remains pinned throughout.
            const U line=p.read(screen::iface,0x2b0);
            if(line<wr || !g266::Kick::active(line,p.read(screen::ctl,0x64),p.read(screen::ctl,0x1c),
                   p.read(screen::ctl,0x18),p.counter(),posted266.priorAC) ||
               p.read(screen::iface,0x2b4)!=1 || p.read(screen::iface,0x2c0) ||
               p.read(screen::iface,0x288)!=g266::Kick::external){
                record(6);
                return Scan::Pending;
            }
            posted266.flags|=g266::Kick::carried;
            flags266=posted266.flags;
            endStats.overlap+=tracked;
            record(8);
            r.owner->session269.streaming+=posted266.fromEnd;
            tail266={true,frame,line,p.bus.now()};
            posted266.paused=false;
        }else{
        if(result==Result::Wait){
            if((posted266.flags>>16) && !r.owner->stopping && !r.owner->failed &&
               previewNext266())posted266.flags|=g266::Kick::prepared;
            // Record first, first late, then no more than once per 4 ms.
            if(flight266.state==1 || (elapsed>=167000 && !flight266.late.ageUs) ||
               elapsed/10>=flight266.last.ageUs+4000)record(2);
            return Scan::Pending;
        }
        if(result==Result::Unsafe){
            ++endStats.unsafe;
            record(5);
            policy266.broken=true;
            return Scan::Fault;
        }
        // Close the status/readback window. A changed sample is not a
        // completion and never permits a second trigger.
        if((posted266.ended270 && p.read(screen::iface,0x2c0)) ||
           p.read(screen::iface,0x2b4)!=1 ||
           p.read(screen::iface,0x288)!=g266::Kick::external ||
           p.read(screen::iface,0x2b0)!=wr || p.read(screen::ctl,0x64)!=sched ||
           p.read(screen::ctl,0x18)!=flushMask || p.counter()!=frame ||
           p.read(screen::ctl,0x1c)){
            posted266.quietSince=0;
            record(6);
            return Scan::Pending;
        }
        if(tracked){
            endStats.ambiguous+=result==Result::Retry;
            endStats.completed+=posted266.ended270;
            endStats.lastAc=frame;endStats.lastWr=wr;endStats.lastAgeUs=U(elapsed/10);
        }
        record(result==Result::Retry ? 4u : 3u);
        const bool consider=result==Result::Retry && !recheck280.attempts && sweep.active &&
            g266::missedScan280(posted266,flight266,policy266.broken) && ready280();
        if(!finishPosted266(p.bus,result!=Result::Restore)){
            ++endStats.broken;
            record(7);
            return Scan::Fault;
        }
        endStats.broken+=policy266.broken;
        if(result==Result::Retry){
            // The transfer was ambiguous. Require another real counter
            // advance after AR restoration. Do not extend the 150 ms limit.
            p.submittedAt=p.counter();
            if(consider)recheck280.arm(flight266.attempt,flight266.previous+1,
                p.submittedAt,U(elapsed/10),next,!posted266.restoreRetried280 &&
                p.submittedAt==frame && steady280(frame));
            return Scan::Pending;
        }
        }
    }
    if (flushMask || frame == p.submittedAt)
        return p.bus.now() - r.owner->panel->start >= 1500000 ? Scan::Fault : Scan::Pending;
    if (frame - p.submittedAt > 32 || !route(p.current, visible(r.pending))) {
        InterlockedIncrement(&routes.failedRoute);
        return Scan::Fault;
    }
    // Only count after restore, AC, flush, address and live route checks.
    if((flags266&g266::Kick::applied) && posted266.ended270 && !(flags266&g266::Kick::fault)){
        ++r.owner->end270.confirmed;
        posted266.ended270=false;
    }
    auto &t = displayTiming;
    if (companion.verify) {
        splitTiming.mismatch |= companion.qos.mismatch(companion,r.pending.layer.metaPages!=0) << (companion.qos.armed ? 0 : 8);
        companion.verify=false;
    }
    if (verifyPolicy) {
        // Some QoS bits may be write-only. Report differences without
        // disturbing the checked address/geometry/CTL latch contract.
        t.mismatch |= policy.mismatch(r.io,r.pending.layer.metaPages!=0) << (policy.armed ? 0 : 8);
        verifyPolicy = false;
    }
    if (r.pending.dma) {
        U elapsed = U((p.bus.now() - r.owner->panel->start) / 10);
        if (companion.qos.armed) {
            auto &u=splitTiming;
            ++u.latched;
            u.waitUs += elapsed;
            u.over12ms += elapsed >= 12000;
            u.over20ms += elapsed >= 20000;
            auto crops = dpu::parts(r.pending.layer);
            u.widths=(crops.left.size & 65535) | (crops.right.size << 16);
        }
        if (r.pending.tiledKind) {
            ++compressionTiming.latched;
            compressionTiming.scanUs+=elapsed;
        }
        ++t.mixed;
        t.waitUs += elapsed;
        if (elapsed > t.peakUs)
            t.peakUs = elapsed;
        t.over12ms += elapsed >= 12000;
        t.over20ms += elapsed >= 20000;
        t.frameDelta += frame - p.submittedAt;
        t.counter = frame;
        t.refresh = p.read(screen::iface, 0x2b4);
        t.autoStatus = p.read(screen::iface, 0x2c0);
        U maxWidth=0;
        for(U i=0;i<r.pending.plan.count;i++){
            auto &q=r.pending.plan.pipe[i];
            if(q.id>2 && q.src.w>maxWidth)maxWidth=q.src.w;
        }
        if(!r.pending.plan.count){
            auto half=dpu::parts(r.pending.layer);
            U left=half.left.size&65535,right=half.right.size&65535;
            maxWidth=left>right?left:right;
        }
        cadence.finish(p.bus.now(),frame,mdp,rd,p.read(screen::iface,0x2b0),t.autoStatus,
                       p.read(screen::ctl,0xfc),maxWidth|(g266::crossings(r.pending.plan)<<12)|(r.pending.slotsUsed()<<16)|
                       (r.pending.plan.count<<24));
        if(sweep.active){
            sweep.finish([&](U off){return p.read(screen::iface,off);},cadence.previous-cadence.start);
            probe266.update(p,screen::ctl,screen::iface,sweep,4);
            publishPhase();
            publishSweep();
        }
        if(r.pending.desktopTiled && (cadence.log.done&7)==1 && cadence.configured() &&
           !r.owner->stopping && !r.owner->failed && r.owner->trace.stage==20)
            mdpReader.sample(cadence.log.done);
        auto &h=r.owner->health;
        if(r.pending.desktopTiled && h.initialValid && !(cadence.log.done&31)){
            for(U side=0;side<2;side++){
                h.observed[2*side]|=p.read(screen::pipe0+side,0x138);
                h.observed[2*side+1]|=p.read(screen::pipe0+side,0x12c);
            }
            ++h.primarySamples;
        }
        if(r.pending.desktopTiled && r.pending.frame.count==8){
            U n=g266::crossings(r.pending.plan);
            if(n==6){++h.center;h.centerLate+=elapsed>=12000;}
            else if(!n){++h.side;h.sideLate+=elapsed>=12000;}
            else ++h.other;
        }
        t.dst = r.pending.layer.dst;
    }
    p.latchedAt = frame;
    p.pending = false;
    return Scan::Accepted;
}

static void checked280(U next){
    if(!recheck280.pending)return;
    auto &p=state.owner->panel->panel;
    recheck280.confirmed(policy266,flight266.attempt,cadence.log.done,next,p.latchedAt,
        !p.pending && !posted266.paused && p.submittedAt==recheck280.baseline &&
        flags266==flight266.flags && flight266.state==4 && !tail266.live &&
        steady280(p.latchedAt));
}
static Scan poll(void *owner,U next){
    if(!tickets.pending(next)){++geometry275.rejected;return Scan::Fault;}
    const Scan result=observe275(owner,next);
    if(result==Scan::Accepted){
        if(!tickets.confirm(next)){++geometry275.rejected;return Scan::Fault;}
        ++geometry275.verified;
        checked280(next);
    }
    return result;
}
static Object *lookup(Node &, HANDLE);
// Use two real A750 targets before the OS can submit. The upper strip
// crosses the mixer seam. This is NOT counted as a DXGI or DWM flip.
static bool stable(U base, const LayerSet &set, U first, U frames, Fence minimum) {
    auto &r = state;
    auto &p = r.owner->panel->panel;
    auto start = p.bus.now();
    for (;;) {
        U elapsed = p.counter() - first;
        auto duration = p.bus.now() - start;
        if (duration >= 2200000 || elapsed > 64 || !r.healthy())
            return false;
        if (!p.read(screen::ctl, 0x18) && elapsed >= frames && duration >= minimum)
            return route(base, set);
        p.bus.sleep();
    }
}
// Optional marker only. Never drop OS layers or claim a completed GPU job.
static __declspec(noinline) bool retirePattern(U cause) {
    auto &r=state;
    auto &p=r.owner->panel->panel;
    if (!marker.dma || !bank.mask || r.live.dma) return false;
    audit.lastCause=cause;
    audit.mask=p.read(screen::ctl,0x18);
    audit.fsr=r.io.bank(0x58);
    audit.extMask=bank.mask;
    trial.last=p.counter();
    trial.held=trial.last-trial.first;
    trial.reason=cause;
    static const LayerSet blank{};
    if (!g266::withdraw(p,[&](){return r.healthy();},
            [&](U base){flush(base,blank);},
            [&](U base,U at){return stable(base,blank,at,2,0);})) {
        ++audit.failed;
        return false;
    }
    marker={};
    trial.after=p.counter();
    trial.restored=r.io.dma(0x108);
    trial.endFlip=r.owner->display.flips;
    audit.finalCounter=trial.after;
    ++audit.retired;
    return true;
}
static bool probe(Node &n) {
    auto &r = state;
    auto &t = r.stats;
    auto &p = n.panel->panel;
    auto &q = n.commands.queue;
    U bases[2]{};
    for (U k = 0; k < 2; k++) {
        auto &slot = n.display.entries[k];
        auto image = slot.image;
        U va = 0;
        const Allocation *grants[]={image};
        if (authorize(n.commands,0,grants,1)!=pm4::Result::Ready)return false;
        if (!mappedAddress(n.adapter.space, *image, va) || q.count)
            return false;
        Op op{Kind::Fill, 0, 0, {0, 0, width, height}, 0, 0, k ? 0xffdce019U : 0xff422215U};
        Fence signal = 0;
        if (pm4::issueSurface(q, va, {}, &op, 1, n.bus.now(), signal) != pm4::Result::Ready)
            return false;
        while (q.count) {
            auto rc = pm4::retire(q, n.bus.now());
            if (rc != pm4::Result::Ready && rc != pm4::Result::Pending)
                return false;
            if (q.count)
                KeStallExecutionProcessor(5);
        }
        if (q.retired != signal)
            return false;
        KeMemoryBarrier();
        auto pixels = static_cast<volatile U *>(n.memory[k]);
        auto a = pixels[0], b = pixels[width * height - 1];
        n.trace.readbackBytes += 8;
        if (a != b || a != (k ? 0xff19e0dcu : 0xff152242u)) {
            t.lost = 1;
            return false;
        }
        if (k)
            t.probeTop = a;
        else
            t.probeBottom = a;
        bases[k] = slot.physical;
        if (!k && r.translated) {
            bases[k] = dpu::alias(0, k);
            if (!r.tables->bind(bases[k], n.adapter.space.ledger->pfns + image->first, scanPages))
                return false;
        }
    }
    t.marker = 1;
    if (!r.sync() || !r.healthy() || !p.route(screen::gop))
        return false;
    // Prove an alias on the inherited route first. No DMA or mixer
    // writes occur during StartDevice. A single edge can be the tail
    // of the previous frame, so observe several complete scans too.
    p.flush(bases[0]);
    if (p.settle(p.submittedAt) && r.healthy()) {
        t.marker = 2;
        auto first = p.latchedAt;
        if (stable(p.current, {}, first, 4, 0))
            t.marker = 3;
    }
    // Do not recycle any pages until the original scan has resumed.
    if (!p.restore() || !r.healthy() ||
        !stable(screen::gop, {}, p.latchedAt, 2, 0))
        return false;
    if (!r.tables->bind(bases[0], nullptr, 0) || !r.sync())
        return false;
    if (t.marker == 3)
        t.marker = 4;
    return true;
}

// Worker only, after an explicit SCM request, between presentations.
// Preserve the VidMm front lease. Use a dedicated identity-mapped test
// image filled by the GPU on request. No access to the desktop's pixels and no change
// to flip accounting, VSync payload, primary address or page tables.
#include "../../../gpu266/fixture.inc"
// Only the passive worker reads mapped registers. The monitor snapshots
// the six scalar fields even when the display worker fails.
static void observePattern() {
    walk.liveFrame=state.owner->panel->panel.counter();
    U clocks=0;
    for(U id=3;id<=6;++id)
        if(bank.mask&(1u<<id))clocks|=(ext.read(id,0x334)&1u)<<id;
    walk.clockBits=clocks;
    if(bank.mask&(1u<<3)){
        walk.ubwcStatus|=ext.read(3,0x138);
        auto read=[](U off){return ext.read(3,off);};
        rotationTrace={walk.pass,read(0x30),read(0),read(0x108),read(12),
                       read(0xa04),read(0xa40),read(0xa48),read(0xa10),read(0xa14),
                       read(0xa18),read(0xa1c),read(0xa20),walk.ubwcStatus,walk.liveFrame};
    }
}
static __declspec(noinline) bool desktopProbe(Node &n) {
    auto &r = state;
    auto &d = n.display;
    auto &p = n.panel->panel;
    auto &v = trial;
    U next=0;
    // The worker owns the two scratch surfaces throughout the sequence.
    // No sleeps for the visible dwell, no access to desktop pixels.
    LayerSet set{};
    if (marker.dma) {
        // Let normal submission, VSync and page retirement run between
        // checks. Do not sleep in the scheduler for the visible interval.
        InterlockedCompareExchange(&n.scheduler.capture, 0, 2);
        if (d.started || p.pending || n.stopping)
            return true;
        v.last = p.counter();
        v.held = v.last - v.first;
        auto age = p.bus.now() - markerSince;
        if (age < g266::passDuration(walk.pass) && (v.held || age < 1500000))
            return true;
        observePattern();
        if (v.held >= 4 && v.held <= 1024 && route(p.current, marker)) {
            walk.heldMask |= 1u<<(walk.pass-1);
            if(walk.pass==g266::lastPass) v.stage=5;
            else if (d.request || d.copy || r.staged || r.live.dma || r.pending.dma ||
                     depth() || extension.parking || compression.signal || n.preempt){
                if(age<10000000)return true;
                v.reason=19;
            } else {
                next=walk.pass+1;
                set=marker;
            }
        } else v.reason=5;
    } else {
        if (n.scheduler.capture != 2)
            return true;
        if (!v.stage)
            v.stage = 1;
        if (r.live.desktopTiled || r.pending.desktopTiled || v.stage > 1 || !v.usable || d.copies != extension.parked || n.stopping) {
            InterlockedCompareExchange(&n.scheduler.capture, 0, 2);
            if (v.stage == 1) v.reason = 1;
            return true;
        }
        if (d.started || d.request || d.copy || n.preempt || n.commands.queue.count ||
            n.commands.queue.recording || compression.signal || depth() || extension.parking ||
            !d.enabled || p.pending || d.front >= privateSlots || !extension.front[0] ||
            !r.stats.direct || r.staged || r.live.dma || r.pending.dma || !r.translated)
            return true;
        if (InterlockedCompareExchange(&n.scheduler.capture, 0, 2) != 2)
            return true;
        v.stage = 2;
        KeSetEvent(&n.patternEvent,IO_NO_INCREMENT,FALSE);
        v.startFlip = d.flips;
        U base = dpu::alias(d.front, 0);
        if (p.current != base || !route(base, {}) || !r.healthy() || !r.mixer.save(r.io)) {
            v.reason = 2;
            return true;
        }
        v.savedOp = r.io.dma(0x38);
        v.priorExtent = r.io.dma(0x108);
        set.dma = lookup(n, n.targets[1]);
        if (!set.dma || n.display.entries[1].image != &set.dma->image) {
            v.reason = 3;
            return true;
        }
        if(!bank.ready){v.reason=10;return true;}
        {
            Lock guard(n.adapter);
            const Allocation *grants[]={d.entries[0].image,d.entries[1].image};
            if(authorize(n.commands,0,grants,2,3)!=pm4::Result::Ready){
                v.reason=12;
                return false;
            }
        }
        if(!buildFixture(n,set)){
            v.reason=11;
            return !n.commands.queue.lost && !n.commands.queue.count;
        }
        next=1;
    }
    if(next){
        const U base=p.current;
        set.addr[0]=base;
        // No CTL write before the display RSC has acknowledged capacity.
        // A previous vote is allowed only when it is at least as large.
        if(!g266::pattern(set.frame,set.plan,next))v.reason=17;
        else if(!voter.reserve(rsc,traffic(set),n.trace.sourceHz))v.reason=18;
        else if(!r.healthy() || p.pending || p.read(screen::ctl,0x18) ||
                !route(base,marker))v.reason=20;
        if(v.reason){
            audit.lastCause=v.reason;
            if(!marker.dma)return true;
        } else {
            U keep=g266::keepSources(walk.pass,next);
            walk.pass=next;
            v.stage=3;
            v.first=v.held=v.last=0;
            v.before=p.counter();
            flush(base,set,keep);
            v.programmed=r.io.dma(0x108);
            audit.atFlush=p.submittedAt;
            audit.extMask=bank.mask;
            observePattern();
            // A single edge can still be the end of the previous frame.
            if(stable(base,set,p.submittedAt,3,0)){
                observePattern();
                walk.stableMask|=1u<<(next-1);
                v.stage=4;
                v.first=p.counter();
                audit.firstCounter=v.first;
                marker=set;
                ++geometryStats.fixtureLatches;
                markerSince=p.bus.now();
                p.latchedAt=v.first;
                p.pending=false;
                return true;
            }
            observePattern();
            audit.lastCause=v.reason=4;
            v.last=p.counter();
        }
    }
    v.flush = p.read(screen::ctl, 0x18);
    v.fault = r.io.bank(0x58);
    audit.mask=v.flush;
    audit.fsr=v.fault;
    // Never overwrite an outstanding hardware flush. If the display
    // wedges, keep all scan references intact for the stop path.
    if (v.flush || !r.healthy()) {
        v.reason = 6;
        return false;
    }
    const U current = p.current;
    marker = {};
    flush(current, {});
    if (!p.settle(p.submittedAt) || !stable(current, {}, p.latchedAt, 2, 0)) {
        v.reason = 7;
        return false;
    }
    v.after = p.counter();
    audit.finalCounter=v.after;
    ++audit.retired;
    v.restored = r.io.dma(0x108);
    v.endFlip = d.flips;
    if (!v.reason && v.restored == v.priorExtent && r.io.dma(0x38) == v.savedOp)
        v.stage = 6;
    else if (!v.reason)
        v.reason = 8;
    return true;
}
static bool start(Node &n) {
    auto &r = state;
    stream = {};
    displayTiming = {};
    cadence = {};
    splitTiming = {};
    compressionTiming = {};
    compression = {};
    companion = {};
    policy = {};
    verifyPolicy = false;
    r.owner = &n;
    if (!r.openMap(n)) {
        if (!r.undo())
            return false;
    }
    if (r.translated) {
        if (!probe(n))
            return false;
        if (r.stats.marker != 4 && !r.undo())
            return false;
    }
    if (r.translated) {
        r.io.pipes[0] = IO::map(0xae25000, true);
        r.io.pipes[1] = IO::map(0xae45000, true);
        r.io.pipes[2] = IO::map(0xae46000, true);
        companion.regs = IO::map(0xae27000,true);
        trial.usable = companion.available() && r.io.pipes[0] && r.io.pipes[1] && r.io.pipes[2] &&
                       r.stats.marker == 4 && route(screen::gop, {}) && r.mixer.save(r.io);
    }
    // System capabilities must not change partway through device lifetime.
    // ZRN0266 boot already proved both mixers and DMA0/1 fetch masks.
    r.stats.mixer = r.translated && trial.usable;
    bank={};tickets={};demand={};geometry275={};geometry275.tag=280; routes276={}; deferredStarts279=0;
    geometryStats={};
    confirmed266=0; collecting266=false;
    extendedReady=r.stats.mixer && assigned(n,0xae09000,0x4000,true) &&
        assigned(n,0xae25000,0xb000,true) && assigned(n,0xae45000,0x2000,true) && ext.open() && bank.save(ext);
    voter={};
    voter.open(rsc,r.stats.mixer && rsc.map(n));
    if(r.stats.mixer)mdpReader.open(n);
    if(!extendedReady)ext.close();
    mixerReady = !!r.stats.mixer;
    extension.prepare = prepare;
    extension.latched = latched;
    extension.defer = defer266;
    recheck280.cancel();
    end269={};tail266={};posted266={};policy266={};
    r.old = n.display.output;
    n.display.output.begin = begin;
    n.display.output.poll = poll;
    return true;
}
static bool stop(Node &n) {
    auto &r = state;
    bool ok = true;
    if (n.panel) {
        auto &p = n.panel->panel;
        if (r.mixer.active || primaryScan.compressed) {
            auto start = p.bus.now();
            while (p.read(screen::ctl, 0x18) || p.counter() == p.submittedAt) {
                if (p.bus.now() - start > 1500000)
                    return false;
                p.bus.sleep();
            }
            if (!route(p.current, visible(p.pending ? r.pending : r.live)))
                return false;
            flush(screen::gop, {});
        }
        ok = p.restore();
    }
    if(ok)voter.close(rsc);
    mdpReader.close();
    rsc.close();
    if (ok)
        ok = r.undo();
    if (ok) {
        for (auto &o : extension.front)
            if (o)
                releaseScan(*o);
        if (r.next)
            releaseScan(*r.next);
        else if (n.display.source)
            releaseScan(*n.display.source);
        r.pending.releaseOverlays();
        extendedReady=false;
        ext.close();
        marker = {};
        markerSince = 0;
        mixerReady = false;
        extension = {};
        IO::close(companion.regs);
        r.io.close();
    }
    return ok;
}
// WDDM 2.0 MPO2 uses the original (address-based) MPO VSync, not
// WDDM 2.1's present-id interrupt. Layer 0 is the topmost layer.
static Object *lookup(Node &n, HANDLE h) {
    U index = U(ULONG_PTR(h) & 4095);
    if (!h || index >= objectLimit)
        return nullptr;
    auto &o = n.adapter.objects[index];
    return o.handle == h ? &o : nullptr;
}
static bool geometry(const Object &o, const DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES2 &a,
                     bool fullscreen, bool bottom, dpu::Layer &out) {
    auto &h = o.header;
    auto &s = a.SrcRect;
    auto &d = a.DstRect;
    auto &c = a.ClipRect;
    if (a.Flags.Value || a.VideoFrameFormat || a.StereoFormat || a.StereoFlipMode || a.ColorSpaceType ||
        a.Rotation != D3DDDI_ROTATION_IDENTITY || a.Blend.Value > 1 || h.format != 87 ||
        (h.flags != primaryImage && h.flags && h.flags != paddedImage) || !o.image.pages ||
        !scanBacking(h,o.image.pages) || h.pitch > 65535 || h.pitch < h.w * 4 || (h.pitch & 63) ||
        Fence(h.pitch) * h.h > Fence(o.image.pages) * pageBytes || s.left < 0 || s.top < 0 ||
        s.right <= s.left || s.bottom <= s.top || U(s.right) > h.w || U(s.bottom) > h.h || d.left < 0 ||
        d.top < 0 || d.right <= d.left || d.bottom <= d.top || d.right > LONG(width) ||
        d.bottom > LONG(height) || d.right - d.left != s.right - s.left ||
        d.bottom - d.top != s.bottom - s.top || c.left < d.left || c.right > d.right || c.top < d.top ||
        c.bottom > d.bottom || c.right <= c.left || c.bottom <= c.top)
        return false;
    if (bottom && a.Blend.Value)
        return false;
    // Either array order is legal. Only the foreground sets blend mode.
    if (!bottom)
        out.alpha = !!a.Blend.Value;
    if (fullscreen)
        return native(o) && !c.left && !c.top && c.right == LONG(width) &&
               c.bottom == LONG(height);
    out = {0,
           h.pitch,
           U(s.left + c.left - d.left) | (U(s.top + c.top - d.top) << 16),
           U(c.left) | (U(c.top) << 16),
           U(c.right - c.left) | (U(c.bottom - c.top) << 16),
           out.alpha, bottom};
    return true;
}
// Capture the first rejected geometry for each reason. Do not persist
// allocation handles, virtual addresses or any surface contents.
struct PlaneRefusal {
    volatile LONG count, complete;
    U total, index, layer, source, w, h, pitch, format, tag, flags, rotation, alpha, color;
    RECT src, dst, clip;
};
static_assert(sizeof(PlaneRefusal) == 27 * 4);
static PlaneRefusal refusals[8];
static void describe(DXGK_MULTIPLANE_OVERLAY_VSYNC_INFO &dst, const DXGK_MULTIPLANE_OVERLAY_PLANE2 &p) {
    dst.LayerIndex = p.LayerIndex;
    dst.Enabled = p.Enabled;
    if (!p.Enabled)
        return;
    dst.PhysicalAddress = p.AllocationAddress;
    auto &v = dst.PlaneAttributes;
    auto &a = p.PlaneAttributes;
    v.Flags = a.Flags;
    v.SrcRect = a.SrcRect;
    v.DstRect = a.DstRect;
    v.ClipRect = a.ClipRect;
    v.Rotation = a.Rotation;
    v.Blend = a.Blend;
    v.VideoFrameFormat = a.VideoFrameFormat;
    v.StretchQuality = a.StretchQuality;
    v.YCbCrFlags.Value=U(a.ColorSpaceType)==6?1:U(a.ColorSpaceType)==8?3:0;
}
// Resolve an omitted layer against the last accepted transaction,
// including updates which have not yet reached the panel.
using Plane2 = DXGK_MULTIPLANE_OVERLAY_PLANE2;
static bool retain(U index, Plane2 &p) {
    const auto &prior = stream.latest;
    const auto &live = prior.layers;
    if (!prior.token)
        return false;
    p.LayerIndex = index;
    p.Enabled = TRUE;
    p.AllocationSegment = 1;
    auto &a = p.PlaneAttributes;
    for (U i = 0; i < live.planes; ++i) {
        const auto &prev = live.report[i];
        if (prev.LayerIndex != index || !prev.Enabled)
            continue;
        const bool secondary = live.dma && index == U(live.layer.below);
        p.hAllocation = live.token[index]?live.token[index]:(secondary ? prior.secondary : prior.token);
        p.AllocationAddress = prev.PhysicalAddress;
        const auto &v = prev.PlaneAttributes;
        a.Flags = v.Flags;
        a.SrcRect = v.SrcRect;
        a.DstRect = v.DstRect;
        a.ClipRect = v.ClipRect;
        a.Rotation = v.Rotation;
        a.Blend = v.Blend;
        a.VideoFrameFormat = v.VideoFrameFormat;
        a.StretchQuality = v.StretchQuality;
        a.ColorSpaceType=decltype(a.ColorSpaceType)(v.YCbCrFlags.Value==1?6:v.YCbCrFlags.Value==3?8:0);
        return true;
    }
    // A direct primary has no plane report. A retired or reused
    // generation cannot pass the pin, handle and placement checks below.
    if (live.planes)
        return false;
    p.hAllocation = prior.token;
    p.AllocationAddress.QuadPart = Page(prior.base) + prior.offset;
    a.SrcRect = a.DstRect = a.ClipRect = RECT{0, 0, LONG(width), LONG(height)};
    a.Rotation = D3DDDI_ROTATION_IDENTITY;
    // A newly exposed background uses the native BGRA desktop's
    // premultiplied alpha. A desktop below a foreground is opaque.
    a.Blend.Value = !index;
    return true;
}
#include "../../../gpu266/layers.inc"
static NTSTATUS APIENTRY check(HANDLE h, DXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT2 *args) {
    if (!args || !h || !args->pPlanes)
        return STATUS_INVALID_PARAMETER;
    auto &r = state;
    InterlockedIncrement(&r.stats.checks);
    args->Supported = FALSE;
    args->ReturnInfo = {};
    if (!r.stats.mixer || r.owner != h || !args->PlaneCount || args->PlaneCount > g266::maxLayers) {
        InterlockedIncrement(&refusals[0].count);
        return STATUS_SUCCESS;
    }
    auto &n = node(h);
    Lock guard(n.adapter);
    const bool low=panelStats.logicalW && panelStats.logicalW!=width;
    if(low && !g266::lower278(panelStats.logicalW))return STATUS_SUCCESS;
    bool extended=low || args->PlaneCount>2;
    for(U i=0;i<args->PlaneCount;i++){
        auto &p=args->pPlanes[i];auto o=lookup(n,p.hAllocation);
        extended|=extended266(p.PlaneAttributes) || (o && (o->header.format==28 || o->header.format==103));
    }
    if(extended){
        if(args->PlaneCount>=3)InterlockedIncrement(&panelStats.multiCheck);
        if(extendedReady && check266(n,*args)){
            if(args->PlaneCount>=3)InterlockedIncrement(&panelStats.multiSupported);
            args->Supported=TRUE;
            InterlockedIncrement(&r.stats.supported);
        }
        return STATUS_SUCCESS;
    }
    U mask = 0;
    dpu::Layer scratch{};
    U full = desktopPlane(args->pPlanes, args->PlaneCount, (1u << args->PlaneCount) - 1);
    bool underlay = args->PlaneCount == 2 && full == 0;
    if (underlay)
        InterlockedIncrement(&routes.checked);
    for (U i = 0; i < args->PlaneCount; i++) {
        auto &p = args->pPlanes[i];
        auto o = lookup(n, p.hAllocation);
        auto &a = p.PlaneAttributes;
        bool bottom = p.LayerIndex + 1 == args->PlaneCount;
        U why = 0;
        if (p.VidPnSourceId || p.LayerIndex >= args->PlaneCount || (mask & (1u << p.LayerIndex)))
            why = 1;
        else if (!o)
            why = 2;
        else if (primary(n.scheduler, o->image))
            why = 3;
        else if (i && p.hAllocation == args->pPlanes[0].hAllocation)
            why = 4;
        else if (!geometry(*o, a, p.LayerIndex == full, bottom, scratch))
            why = !bottom ? 5 : args->PlaneCount == 1 ? 6 : 7;
        if (why) {
            auto &v = refusals[why];
            if (InterlockedIncrement(&v.count) == 1) {
                v.total = args->PlaneCount;
                v.index = i;
                v.layer = p.LayerIndex;
                v.source = p.VidPnSourceId;
                if (o) {
                    v.w = o->header.w;
                    v.h = o->header.h;
                    v.pitch = o->header.pitch;
                    v.format = o->header.format;
                    v.tag = o->header.flags;
                }
                v.flags = a.Flags.Value;
                v.rotation = U(a.Rotation);
                v.alpha = a.Blend.Value;
                v.color = U(a.ColorSpaceType);
                v.src = a.SrcRect;
                v.dst = a.DstRect;
                v.clip = a.ClipRect;
                InterlockedExchange(&v.complete, 1);
            }
            args->ReturnInfo.FailingPlane = i;
            return STATUS_SUCCESS;
        }
        mask |= 1u << p.LayerIndex;
    }
    args->Supported = TRUE;
    if (underlay) {
        InterlockedIncrement(&routes.supported);
        if (scratch.alpha)
            InterlockedIncrement(&routes.alphaSupported);
    }
    InterlockedIncrement(&r.stats.supported);
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY set(HANDLE h, const DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY2 *a) {
    auto &r = state;
    InterlockedIncrement(&r.stats.requests);
    InterlockedIncrement(&updates.requests);
    auto gate = [](NTSTATUS status) {
        if (status == STATUS_DEVICE_BUSY)
            InterlockedIncrement(&updates.busy);
        else
            InterlockedIncrement(&updates.rejected);
        InterlockedExchange(&updates.lastFailure, status == STATUS_DEVICE_BUSY ? 2 : 1);
        if (status == STATUS_DEVICE_BUSY)
            InterlockedIncrement(&mpoAudit.busy);
        else
            InterlockedIncrement(&mpoAudit.gate);
        return status;
    };
    if (!h || !a || !r.stats.mixer || r.owner != h || a->VidPnSourceId || a->Duration ||
        a->PlaneCount > g266::maxLayers || !a->PlaneCount || !a->pPlanes || a->ContextCount > 1)
        return gate(STATUS_NOT_SUPPORTED);
    auto &n = node(h);
    if (n.stopping || n.failed || n.scheduler.failed || n.scheduler.resetting || stopGate266.closing || n.trace.stage != 20)
        return gate(STATUS_DEVICE_NOT_READY);
    DXGK_SETVIDPNSOURCEADDRESS_FLAGS allowed{};
    allowed.FlipOnNextVSync = allowed.ModeChange = allowed.SharedPrimaryTransition = 1;
    if ((a->Flags.Value & ~allowed.Value) || !(a->Flags.ModeChange || a->Flags.FlipOnNextVSync))
        return gate(STATUS_NOT_SUPPORTED);
    if (!enter())
        return gate(STATUS_DEVICE_BUSY);
    const bool low=panelStats.logicalW && panelStats.logicalW!=width;
    if(low && !g266::lower278(panelStats.logicalW)){
        InterlockedExchange(&stream.writing,0);
        return STATUS_NOT_SUPPORTED;
    }
    bool extended=low || a->PlaneCount>2 || stream.latest.layers.frame.count || stream.latest.layers.planes>2;
    for(U i=0;i<a->PlaneCount;i++){
        auto &p=a->pPlanes[i];
        extended|=p.LayerIndex>=2;
        if(!p.Enabled)continue;
        auto o=lookup(n,p.hAllocation);
        extended|=extended266(p.PlaneAttributes) || (o && (o->header.format==28 || o->header.format==103));
    }
    if(extended){
        if(a->PlaneCount>=3)InterlockedIncrement(&panelStats.multiSet);
        if(!extendedReady){InterlockedExchange(&stream.writing,0);return STATUS_NOT_SUPPORTED;}
        return set266(n,*a);
    }
    Object *pins[2]{};
    auto reject = [&](LONG reason) {
        InterlockedIncrement(&updates.rejected);
        InterlockedExchange(&updates.lastFailure, reason);
        InterlockedIncrement(&routes.failedSet);
        for (auto p : pins)
            if (p)
                releaseScan(*p);
        InterlockedIncrement(&r.stats.rejects);
        InterlockedExchange(&stream.writing, 0);
        return STATUS_NOT_SUPPORTED;
    };
    LayerSet layer{};
    Plane2 saved{};
    const Plane2 *planes[2]{a->pPlanes, a->PlaneCount == 2 ? a->pPlanes + 1 : nullptr};
    U count = a->PlaneCount;
    U mask = 0, enabled = 0;
    for (U i = 0; i < count; i++) {
        const auto &p = *planes[i];
        if (p.LayerIndex > 1 || (mask & (1u << p.LayerIndex)))
            return reject(3);
        mask |= 1u << p.LayerIndex;
        if (p.Enabled)
            enabled |= 1u << p.LayerIndex;
    }
    InterlockedExchange(&updates.lastMask, LONG(mask | (enabled << 8)));
    if (enabled != mask)
        InterlockedIncrement(&updates.disables);
    if (count == 1) {
        InterlockedIncrement(&updates.single);
        const auto &p = *planes[0];
        const U other = 1 - p.LayerIndex;
        const auto &c = p.PlaneAttributes.ClipRect;
        // Never resurrect a disabled layer, or a primary across a mode set.
        // A standalone full flip may replace a non-MPO primary outright.
        if (!a->Flags.ModeChange &&
            (stream.latest.layers.planes || !enabled || c.left || c.top ||
             c.right != LONG(width) || c.bottom != LONG(height)) &&
            retain(other, saved)) {
            planes[p.LayerIndex] = &p;
            planes[other] = &saved;
            enabled |= 1u << other;
            count = 2;
        }
    }
    if (!enabled)
        return reject(4);
    const U bottom = enabled & 2 ? 1 : 0;
    const Plane2 &lower = *planes[planes[0]->LayerIndex == bottom ? 0 : 1];
    const auto &clip = lower.PlaneAttributes.ClipRect;
    const U full = enabled == 3 && (clip.left || clip.top || clip.right != LONG(width) ||
                                   clip.bottom != LONG(height)) ? 0 : bottom;
    // This includes a retained layer and any explicit disable. A sparse
    // single entry keeps its original LayerIndex, not array index zero.
    if(count==2 && planes[0]->LayerIndex>planes[1]->LayerIndex){
        auto first=planes[0];planes[0]=planes[1];planes[1]=first;
    }
    layer.planes = count;
    U offset = 0, base = 0;
    for (U i = 0; i < count; i++) {
        const auto &p = *planes[i];
        describe(layer.report[i], p);
        if (!p.Enabled)
            continue;
        U page = 0;
        if (p.AllocationSegment != 1 || !segmentOffset(Page(p.AllocationAddress.QuadPart), page))
            return reject(5);
        auto o = lookup(n, p.hAllocation);
        if (!o || o == pins[1 - p.LayerIndex] || !reserveQueued(*o))
            return reject(6);
        pins[p.LayerIndex] = o;
        if (o->handle != p.hAllocation || o->image.first * pageBytes != page ||
            primary(n.scheduler, o->image) || !o->image.ready ||
            o->image.timeline != n.scheduler.commands)
            return reject(7);
        // After removing an underlay a lone premultiplied desktop can be
        // scanned directly. Only an actual two-plane bottom must be opaque.
        if (!geometry(*o, p.PlaneAttributes, p.LayerIndex == full,
                      p.LayerIndex == bottom && (enabled == 3 || bottom == 1), layer.layer))
            return reject(8);
        if (p.LayerIndex == full) {
            offset = page;
            base = Page(p.AllocationAddress.QuadPart) >= window ? window : 0;
        } else
            layer.dma = o;
    }
    if (count > a->PlaneCount) {
        InterlockedIncrement(&panelStats.partial);
        InterlockedIncrement(&updates.preserved);
        if (!stream.latest.layers.planes)
            InterlockedIncrement(&updates.inherited);
    }
    InterlockedIncrement(&updates.accepted);
    if (layer.dma && layer.layer.below)
        InterlockedIncrement(&routes.submitted);
    publish(n, *pins[full], base, offset, layer);
    InterlockedIncrement(&n.flip.requests);
    InterlockedCompareExchange64(&n.submittedAt, LONG64(n.bus.now()), 0);
    if (!InterlockedExchange(&n.flip.pending, 1))
        n.callbacks.dpc(n.callbacks.handle);
    return STATUS_SUCCESS;
}
static BOOLEAN NTAPI deliver(void *arg) {
    auto &n = *static_cast<Node *>(arg);
    auto &v = state.live;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA data{};
    data.InterruptType = DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY;
    auto &p = data.CrtcVsyncWithMultiPlaneOverlay;
    p.VidPnTargetId = 0;
    p.PhysicalAdapterMask = 1;
    static_assert(sizeof(v.report[0])==0x68 && sizeof(v.report)==g266::maxLayers*0x68);
    p.MultiPlaneOverlayVsyncInfoCount = v.planes;
    p.pMultiPlaneOverlayVsyncInfo = v.report;
    n.callbacks.interrupt(n.callbacks.handle, &data);
    n.callbacks.dpc(n.callbacks.handle);
    return TRUE;
}
static bool notify(Node &n, U offset) {
    if (!state.live.planes)
        return notifyVertical(&n.callbacks, offset);
    BOOLEAN ran = FALSE;
    bool ok = NT_SUCCESS(n.callbacks.sync(n.callbacks.handle, deliver, &n, 0, &ran)) && ran;
    if (ok)
        InterlockedIncrement(&mpoAudit.notified);
    else
        InterlockedIncrement(&mpoAudit.notifyFailed);
    return ok;
}
} // namespace scanout
NTSTATUS queuePrimary(Node &n, const DXGKARG_SETVIDPNSOURCEADDRESS *a) {
    return scanout::enqueuePrimary(n, a);
}
void registerDisplay(DRIVER_INITIALIZATION_DATA &d) {
    d.DxgkDdiCheckMultiPlaneOverlaySupport2 = scanout::check;
    d.DxgkDdiSetVidPnSourceAddressWithMultiPlaneOverlay2 = scanout::set;
}
// One bounded copy into the existing write-through history. No MMIO on
// the monitor thread and no user addresses or image data in this record.
bool recordPattern(void *dst) {
    using namespace scanout;
    if (!trial.stage) {
        if (!panelStats.multiCheck && !panelStats.multiSet && !lastExtended) return false;
        // The first slot now has a tagged summary of completed transfers.
        EdgeSummary point{};
        if(readSweep(point))RtlCopyMemory(dst,&point.counts,sizeof point.counts);
        if(cadence.log.tag==g266::Cadence::tag)
            RtlCopyMemory(static_cast<UCHAR*>(dst)+60,&cadence.log,sizeof cadence.log);
        // Use the last
        // slot for counters even when the user process cannot flush its log.
        Fence receipt=Fence(InterlockedCompareExchange64(&lastExtended,0,0));
        const LONG extra[]={0x36363257, panelStats.multiCheck,panelStats.multiSupported,
            panelStats.multiSet,panelStats.multiLatched,LONG(receipt),LONG(receipt>>32),
            LONG((U(panelStats.changes)&0xffffu)|(U(panelStats.layerCount[0])<<16)),
            LONG((U(panelStats.disables)&0xffffu)|(geometryStats.count[0]<<16)),
            panelStats.layerCount[3],panelStats.layerCount[4],panelStats.layerCount[5],
            panelStats.layerCount[6],panelStats.layerCount[7],panelStats.layerCount[8]};
        static_assert(sizeof(extra)==60);
        RtlCopyMemory(static_cast<UCHAR*>(dst)+180,extra,sizeof extra);
        return true;
    }
    struct Entry {
        U tag;
        OverlayProbe overlay;
        PatternAudit stats;
        U fences,latches,phase,sent,done,lowers,lastIrq,lastStatus;
        PatternWalk steps; U full;
    } e{0x36363250,trial,audit,geometryStats.fixtureFences,geometryStats.fixtureLatches,
        voter.state,voter.requests,voter.complete,voter.lowers,voter.lastIRQ,voter.lastStatus,
        walk,displayTiming.full};
    static_assert(sizeof(e)==180);
    static_assert(sizeof(rotationTrace)==60);
    RtlCopyMemory(dst,&rotationTrace,sizeof rotationTrace);
    RtlCopyMemory(static_cast<UCHAR*>(dst)+sizeof rotationTrace,&e,sizeof e);
    return true;
}
void recordPulse(void *dst) {
    auto &pulse=scanout::mdpReader.log.pulse;
    RtlCopyMemory(dst,&pulse,sizeof pulse);
}
void recordPhases(void *dst) {
    using namespace scanout;
    for(U i=0;i<3;++i){
        LONG start=InterlockedCompareExchange(&phaseSeq266,0,0);
        if(start&1)continue;
        RtlCopyMemory(dst,&phases266,sizeof phases266);
        KeMemoryBarrier();
        if(start==InterlockedCompareExchange(&phaseSeq266,0,0)){
            postCopy266(static_cast<UCHAR*>(dst)+sizeof phases266);
            return;
        }
    }
    RtlZeroMemory(dst,sizeof phases266);
    postCopy266(static_cast<UCHAR*>(dst)+sizeof phases266);
}
void recordDisplay() {
    scanout::EdgeSummary point{};
    if(scanout::readSweep(point))
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"ScanEdges266",REG_BINARY,&point,sizeof point);
    auto &c=scanout::mdpReader.log;
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Demand280",REG_BINARY,&scanout::demand,sizeof scanout::demand);
    U clk[27]={0x3636324d,c.assigned,c.mapped,c.live,c.first,c.low,c.high,c.changes,c.status,c.origin,c.pulse.suppressed};
    RtlCopyMemory(clk+11,&c.last,sizeof c.last);
    RtlCopyMemory(clk+19,&c.results,sizeof c.results);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"ScanClock266",REG_BINARY,clk,sizeof clk);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"DisplayRsc",REG_BINARY,
                          &scanout::voter,sizeof(scanout::voter));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"FrameKinds",REG_BINARY,
                          &scanout::geometryStats,sizeof(scanout::geometryStats));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"PlanePresent", REG_BINARY,
                          &mpoAudit, sizeof(mpoAudit));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"PlaneRoutes", REG_BINARY,
                          &scanout::routes, sizeof(scanout::routes));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"PlaneRefusals", REG_BINARY,
                          scanout::refusals, sizeof(scanout::refusals));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"DxResults", REG_BINARY,
                          dxResults, sizeof(dxResults));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"PlaneEvents", REG_BINARY,
                          planeEvents, U(PlaneEvent::FlipFlags)*sizeof(U));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"ZornDwm280",L"Client280",REG_BINARY,
                          planeEvents+U(PlaneEvent::FlipFlags),
                          sizeof(planeEvents)-U(PlaneEvent::FlipFlags)*sizeof(U));
    auto &v = scanout::trial;
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"OverlayProbe", REG_BINARY, &v,
                          sizeof(v));
    auto &t = scanout::state.stats;
    t.caps = mixerReports;
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"ZornDwm280", L"PanelPlanes", REG_BINARY, &t,
                          sizeof(t));
}
