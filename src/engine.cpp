#include "engine.h"

#ifdef ZORN_DWM_VERIFIED_CB0
namespace zorn::desktop::mini {
bool verifyWork(void *node, Fence since);
}
#endif
namespace zorn::wd {
namespace {
using pm4::Result;
constexpr U pages = pm4::arenaBytes / pageBytes, bytes = pm4::arenaBytes + pageBytes;
static_assert(pages <= leafEntries && pm4::base + 0x200000 <= window && pm4::base % 0x200000 == 0);
Page entry(U first) {
    return (Page(first + pages) << 12) | 3;
}
bool attached(Hardware &h, Fence since = 0) {
    const auto &s = h.adapter->space;
    // The page-table callback only checks CB0. At command boundaries also
    // require the engine, SMMU streams, CB1 and interrupt status to be valid.
    if (!s.attached || s.lost || s.hw.context != &h)
        return false;
#ifdef ZORN_DWM_VERIFIED_CB0
    if (since ? !desktop::mini::verifyWork(h.engine.owner, since)
              : !h.engine.owns(h.engine.owner))
#else
    (void)since;
    if (!h.engine.owns(h.engine.owner))
#endif
        return false;
#ifdef ZORN_DWM_VERIFIED_CB0
    // K80 KMD only. owns() just read CB0 SCTLR, TTBR0, TCR, MAIR and
    // FSR via healthy + ownership. Check the two RAM links here too.
    // Only a surface snapshot may reuse a recent static stream configuration.
    const auto &e = h.engine;
    return e.root &&
#ifdef ZORN_WIDE_APERTURE
           s.ledger && s.ledger->domains.matched(s.hw) && parentValid(s.hw) &&
           s.ledger->domains.bank[0].root==e.root-leafEntries &&
#endif
           e.root[128] == ((Page(e.firmware) + 138 * pageBytes) | 3) &&
           e.root[136] == ((Page(e.firmware) + 193 * pageBytes) | 3);
#else
    return s.hw.owned(&h);
#endif
}
bool linked(Hardware &h, Fence since = 0) {
    return attached(h, since) && h.commandPages == pages + 1 &&
           h.engine.root[pm4::branchIndex] == entry(h.commandFirst);
}
bool snapshot(void *ctx, pm4::Cursor &v) {
    auto &c = *static_cast<Commands *>(ctx);
    auto &h = *c.hardware;
    if (!linked(h, v.workSince))
        return false;
#ifdef ZORN_DWM_VERIFIED_CB0
    // linked() ordered all previous status reads. CP configuration and
    // cursors are one volatile group. Publish/retire use separate barriers.
    _DataSynchronizationBarrier();
    auto read = [&](U offset) { return READ_REGISTER_NOFENCE_ULONG(c.ring.cp + offset / 4); };
#else
    auto read = [&](U offset) { return READ_REGISTER_ULONG(c.ring.cp + offset / 4); };
#endif
    if (read(0) != 0x10020000 || read(4) || read(8) != 0x20c || read(0x10) != 0x10030000 ||
        read(0x14) || read(0x13c) != 11) {
#ifdef ZORN_DWM_VERIFIED_CB0
        _DataSynchronizationBarrier();
#endif
        return false;
    }
    v = {read(0x18), read(0x1c)};
#ifdef ZORN_DWM_VERIFIED_CB0
    _DataSynchronizationBarrier();
#endif
    return true;
}
void barrier() {
    KeMemoryBarrier();
}
bool publish(void *ctx, U from, U to) {
    auto &c = *static_cast<Commands *>(ctx);
    if (to != ((from + pm4::step) & pm4::mask))
        return false;
    // commitRecording has just revalidated CP, both translation banks and
    // RPTR under the adapter mutex. Only this worker writes WPTR. Check the
    // actual doorbell on both sides. retire() still requires a live snapshot
    // before any lease, Windows fence or scan buffer can be released.
    const bool surface = c.queue.surface && !c.queue.chain;
    pm4::Cursor cursor{};
    auto wp = c.ring.cp + 0x1c / 4;
    if (surface ? READ_REGISTER_ULONG(wp) != from : (!snapshot(ctx, cursor) || cursor.write != from))
        return false;
    KeMemoryBarrier();
    WRITE_REGISTER_ULONG(wp, to);
    KeMemoryBarrier();
    return surface ? READ_REGISTER_ULONG(wp) == to : snapshot(ctx, cursor) && cursor.write == to;
}
bool matches(const Commands &c, const Allocation &a, const Published &p) {
    return p.signal && a.ready == p.signal && a.timeline == &c && a.id == p.identity &&
           a.epoch == p.epoch && (p.epoch & 1) && !a.coherent;
}
bool valid(Commands &c, Resident &r) {
    auto &h = *c.hardware;
    if (r.adapter != h.adapter || !current(h.adapter->space, r.bound, r.gpu, r.generation) ||
        h.commandPages != pages + 1 || h.engine.root[pm4::branchIndex] != entry(h.commandFirst))
        return false;
    if (r.inQueue) {
        if (c.inputCount != c.queue.inputs.count || c.inputCount > textureLimit)
            return false;
        for (U i = 0; i < c.inputCount; i++) {
            auto a = c.sampled[i];
            if (!a || !matches(c, *a, c.version[i]) ||
                !linkedInput(h.adapter->space, *a, c.queue.inputs.addresses[i]))
                return false;
        }
        for (U i = 0; i < images; i++)
            if (r.gpu[i] != c.queue.gpu[i])
                return false;
    }
    return true;
}
Result check(Commands &c, Result result, U site=__builtin_LINE()) {
    if (result == Result::Lost) {
        remember275(4,site);
        c.hardware->adapter->space.lost = true;
        c.queue.lost = true;
        quarantine(*c.queue.chain);
    }
    return result;
}
void freeArena(Commands &c) {
    auto h = c.hardware;
    MmFreeContiguousMemorySpecifyCache(const_cast<U *>(c.program.cpu), bytes, MmNonCached);
    h->commandFirst = h->commandPages = 0;
    c.hardware = nullptr;
    c.program = {};
    c.ring = {};
    c.queue.io = {};
    c.queue.program = {};
}
} // namespace
PageResult startCommands(Commands &c, Hardware &h, Ring r, U w, U height) {
    if (c.hardware || !h.adapter || !r.cp || !r.words || !r.released)
        return PageResult::Invalid;
    Lock lock(*h.adapter);
    if (!attached(h) || h.commandPages || !h.engine.idle(h.engine.owner) ||
        h.engine.root[pm4::branchIndex])
        return PageResult::Busy;
    PHYSICAL_ADDRESS lo = {}, hi = {}, boundary = {};
    lo.QuadPart = 0x80000000ull;
    hi.QuadPart = 0xaffffffffull;
    auto mem = static_cast<U *>(
        MmAllocateContiguousMemorySpecifyCache(bytes, lo, hi, boundary, MmNonCached));
    if (!mem)
        return PageResult::Invalid;
    auto &s = h.adapter->space;
    Page pa = Page(MmGetPhysicalAddress(mem).QuadPart);
    for (U i = 0; i <= pages; i++) {
        if ((pa & (pageBytes - 1)) || !available(s, (pa >> 12) + i)) {
            MmFreeContiguousMemorySpecifyCache(mem, bytes, MmNonCached);
            return PageResult::Invalid;
        }
    }
    volatile U *out = mem;
    for (U i = 0; i < pm4::arenaBytes / 4; i++)
        out[i] = 0;
    if (!pm4::initialize(c.program, out, w, height)) {
        MmFreeContiguousMemorySpecifyCache(mem, bytes, MmNonCached);
        return PageResult::Unsupported;
    }
    auto pt = reinterpret_cast<volatile Page *>(mem + pm4::arenaBytes / 4);
    for (U i = 0; i < leafEntries; i++) {
        // Turnip globals and writebacks are writable. All command, shader,
        // descriptor and parameter pages are GPU read-only. Never map the L3.
        bool writable = i < 5 || i == pm4::milestones / pageBytes;
        pt[i] = i < pages ? ((pa + Page(i) * pageBytes) | (3ull << 53) | (writable ? 0xf43 : 0xfc3))
                          : 0;
    }
    h.commandFirst = U(pa >> 12);
    h.commandPages = pages + 1;
    c.hardware = &h;
    c.ring = r;
    KeMemoryBarrier();
    if (!attached(h) || !h.engine.idle(h.engine.owner) || h.engine.root[pm4::branchIndex]) {
        freeArena(c);
        return PageResult::Busy;
    }
    h.engine.root[pm4::branchIndex] = entry(h.commandFirst);
    if (!s.hw.sync(&h) || !linked(h)) {
        s.lost = true;
        return PageResult::Lost;
    }
    return PageResult::Ok;
}
bool connectSurfaces(Commands &c, Fence timeout) {
    if (!c.hardware || c.resident || c.inputCount || c.pendingWrite)
        return false;
    Lock lock(*c.hardware->adapter);
    if (!linked(*c.hardware) || !c.hardware->engine.idle(c.hardware->engine.owner))
        return false;
    pm4::Io io = {&c, c.ring.words, snapshot, barrier, publish};
    return pm4::startSurfaces(c.queue, c.program, io, timeout);
}
bool connect(Commands &c, Resident &r, Fence timeout, const Import *sources, U count) {
    if (!c.hardware)
        return false;
    Lock lock(*c.hardware->adapter);
    if (c.resident || r.inQueue || !valid(c, r) ||
        !c.hardware->engine.idle(c.hardware->engine.owner))
        return false;
    if (count > textureLimit || bool(count) != bool(sources) || c.inputCount)
        return false;
    auto &ad = *c.hardware->adapter;
    Allocation *alloc[textureLimit] = {};
    pm4::Inputs table = {};
    table.count = count;
    for (U i = 0; i < count; i++) {
        auto &src = sources[i];
        U k = U(ULONG_PTR(src.readView) & 0xfff);
        if (!src.readView || k >= openLimit)
            return false;
        auto &v = ad.views[k];
        if (v.handle != src.readView || v.owner != r.owner || !v.readOnly || !v.object)
            return false;
        auto &a = v.object->image;
        if (!matches(c, a, src.version) || a.w != c.program.width || a.h != c.program.height ||
            (!i ? &a != r.bound.storage[layer] : a.leased) ||
            !address(ad.space, a, table.addresses[i]))
            return false;
        for (U j = 0; j < i; j++)
            if (alloc[j] == &a)
                return false;
        alloc[i] = &a;
    }
    pm4::Io io = {&c, c.ring.words, snapshot, barrier, publish};
#ifdef ZORN_WIDE_APERTURE
    if(ad.space.ledger->domains.log.banks){
        if(c.queue.count || c.queue.recording || c.queue.chain || c.queue.surface)return false;
        const Allocation *grants[images+textureLimit]{};
        static_assert(images+textureLimit<=16);
        for(U i=0;i<images;i++)grants[i]=r.bound.storage[i];
        for(U i=0;i<count;i++)grants[images+i]=alloc[i];
        if(g267::grant(ad.space,0,grants,images+count,true)!=PageResult::Ok)return false;
    }
#endif
    if (!pm4::start(c.queue, *r.bound.chain, r.gpu, c.program, io, timeout))
        return false;
    c.queue.inputs = table;
    c.inputCount = count;
    for (U i = 0; i < count; i++) {
        c.sampled[i] = alloc[i];
        c.version[i] = sources[i].version;
        alloc[i]->leased = true;
    }
    c.resident = &r;
    r.inQueue = true;
    return true;
}
Result submit(Commands &c, U dst, const Edit *edits, U count, Fence tick, const Write *writer) {
    if (!c.hardware)
        return Result::Invalid;
    Lock lock(*c.hardware->adapter);
    if (!c.resident)
        return Result::Invalid;
    if (!valid(c, *c.resident))
        return check(c, Result::Lost);
    // No earlier reader may remain when an imported image is reused
    // in-place. This engine uses a single ordered hardware queue.
    auto &q = c.queue;
    if (c.pendingWrite)
        return Result::Busy;
    if (writer) {
        if (q.count || !q.chain || q.chain->complete != q.chain->issued)
            return Result::Busy;
        auto &ad = *c.hardware->adapter;
        U src = writer->patch.source;
        U k = U(ULONG_PTR(writer->writable) & 0xfff);
        if (!writer->owner || !writer->writable || k >= openLimit || src >= c.inputCount ||
            writer->owner == c.resident->owner ||
            !validated(writer->patch, c.program.width, c.program.height))
            return Result::Invalid;
        auto &v = ad.views[k];
        if (v.handle != writer->writable || v.owner != writer->owner || !v.object || v.readOnly ||
            &v.object->image != c.sampled[src] || !matches(c, v.object->image, writer->expected))
            return Result::Invalid;
    }
    auto result =
        check(c, pm4::push(q, dst, edits, count, tick, writer ? &writer->patch : nullptr));
    if (result == Result::Ready) {
        if (writer) {
            c.writing = writer->patch.source;
            c.pendingWrite = q.chain->issued;
        }
        auto &b = c.resident->bound;
        b.storage[dst]->ready = 0;
        for (U i = 0; i < count; i++)
            if (edits[i].kind == Kind::Scroll || edits[i].kind == Kind::Snapshot)
                b.storage[scratch]->ready = 0;
    }
    return result;
}
Result poll(Commands &c, Fence tick) {
    if (!c.hardware)
        return Result::Invalid;
    Lock lock(*c.hardware->adapter);
    if (!c.resident)
        return Result::Invalid;
    if (!valid(c, *c.resident))
        return check(c, Result::Lost);
    auto result = check(c, pm4::retire(c.queue, tick));
    // Publish to the next producer only after RB, CCU and CP completion
    // plus the hardware read pointer. A timeout leaves the lease quarantined.
    if (c.pendingWrite && result == Result::Ready) {
        if (c.queue.count || c.queue.chain->complete != c.pendingWrite || c.writing >= c.inputCount)
            return check(c, Result::Lost);
        c.sampled[c.writing]->ready = c.pendingWrite;
        c.version[c.writing].signal = c.pendingWrite;
        c.pendingWrite = 0;
    }
    return result;
}
bool publishImage(Commands &c, U index, Fence completed, Published &out) {
    if (!c.hardware || index >= slots || !completed)
        return false;
    Lock lock(*c.hardware->adapter);
    if (!c.resident || !valid(c, *c.resident))
        return false;
    auto &q = c.queue;
    if (!q.chain || q.lost || q.chain->poisoned || q.chain->complete < completed ||
        !q.chain->storage[index].held || q.chain->storage[index].version != completed)
        return false;
    auto &a = *c.resident->bound.storage[index];
    a.ready = completed;
    a.timeline = &c;
    out = {a.id, a.epoch, completed};
    return true;
}
bool displayReleased(Commands &c, U dst, Fence signal) {
    if (!c.hardware)
        return false;
    Lock lock(*c.hardware->adapter);
    return c.resident && !c.hardware->adapter->space.lost && release(*c.queue.chain, dst, signal);
}
bool replaceScratch(Commands &c, Device &d, HANDLE opened) {
    if (!c.hardware || !opened || d.adapter != c.hardware->adapter)
        return false;
    Lock lock(*d.adapter);
    auto r = c.resident;
    auto &q = c.queue;
    if (c.pendingWrite || !r || r->owner != &d || !r->inQueue || q.count || q.lost || !q.chain ||
        q.chain != r->bound.chain || q.chain->preparing || q.chain->poisoned ||
        q.chain->complete != q.chain->issued)
        return false;
    if (!valid(c, *r)) {
        check(c, Result::Lost);
        return false;
    }
    auto &ad = *d.adapter;
    U index = U(ULONG_PTR(opened) & 0xfff);
    if (index >= openLimit)
        return false;
    const auto &view = ad.views[index];
    if (view.handle != opened || view.owner != &d || !view.object || view.readOnly)
        return false;
    auto &next = view.object->image;
    auto old = r->bound.storage[scratch];
    U addressVA = 0;
    if (next.leased || next.bytes != old->bytes || next.w != old->w || next.h != old->h ||
        !address(ad.space, next, addressVA))
        return false;
    // The mapping ledger already excludes aliases. Keep the original
    // lease if the queue is not idle or any validation above failed.
    next.leased = true;
    r->bound.storage[scratch] = &next;
    q.gpu[scratch] = r->gpu[scratch] = addressVA;
    r->generation[scratch] = next.epoch;
    old->leased = false;
    return true;
}
bool disconnect(Commands &c) {
    if (!c.hardware)
        return false;
    Lock lock(*c.hardware->adapter);
    if (c.pendingWrite || !c.resident)
        return false;
    if (!valid(c, *c.resident)) {
        check(c, Result::Lost);
        return false;
    }
    auto &engine = c.hardware->engine;
    if (!engine.idle(engine.owner))
        return false;
    if (!pm4::shutdown(c.queue)) {
        if (c.queue.lost)
            check(c, Result::Lost);
        return false;
    }
    for (U i = 0; i < c.inputCount; i++) {
        if (i)
            c.sampled[i]->leased = false;
        c.sampled[i] = nullptr;
        c.version[i] = {};
    }
    c.inputCount = 0;
    c.queue.inputs = {};
    c.resident->inQueue = false;
    c.resident = nullptr;
    return true;
}
PageResult stopCommands(Commands &c) {
    if (!c.hardware)
        return PageResult::Invalid;
    auto &h = *c.hardware;
    Lock lock(*h.adapter);
    auto &s = h.adapter->space;
    if (!linked(h)) {
        s.lost = true;
        return PageResult::Lost;
    }
    if (c.resident || c.queue.surface || !h.engine.idle(h.engine.owner) ||
        !c.ring.released(h.engine.owner))
        return PageResult::Busy;
    h.engine.root[pm4::branchIndex] = 0;
    if (!s.hw.sync(&h) || !attached(h) || h.engine.root[pm4::branchIndex]) {
        s.lost = true;
        return PageResult::Lost;
    }
    freeArena(c);
    return PageResult::Ok;
}
#include "scheduler/ring_reset.inc"
} // namespace zorn::wd
