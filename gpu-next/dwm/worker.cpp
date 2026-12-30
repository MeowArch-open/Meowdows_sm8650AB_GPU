#include "../../gpu273/policy273.h"
#include "plane.h"
#include "../../gpu267/authorize.h"
#include "buffer_copy.h"
#include "../../gpu266/attachment.h"
namespace zorn::desktop {
namespace {
using pm4::Result;
Object *resolveImage(Adapter &a, const Binding &b) {
    U k = U(ULONG_PTR(b.allocation) & 4095);
    if (!b.allocation || k >= objectLimit)
        return nullptr;
    auto &o = a.objects[k];
    return o.handle == b.allocation && o.image.id == b.identity && o.image.epoch == b.epoch
               ? &o
               : nullptr;
}
struct Work {
    const Header *headers[limit];
    Object *pins[limit];
    Programs programs;
    pm4::Inputs src;
    Primary *target;
    Job *prior;
    LONG old;
};
// Only the serialized service owner advances next or retires a Job. The
// previous job must be the last actual PM4 packet, not just the previous
// OS fence. Never group a scan copy, present, foreign context or reader.
static Job *precedingWriter(Scheduler &s, const Metadata &m, Object &o) {
    auto &q = s.commands->queue;
    if (!q.surface || q.chain || q.lost || !q.count || q.count >= slots ||
        q.head >= slots || o.readers || o.image.ready || o.image.timeline != s.commands ||
        o.scan >= 2 || o.header.flags == bufferData || m.present || m.patchedBlt ||
        !m.context || !m.serial || m.command.magic == byteCopy)
        return nullptr;
    auto &j = s.jobs[(s.next + capacity - 1) % capacity];
    if (InterlockedCompareExchange(&j.state,0,0) != 3 || j.followed ||
        !j.signal || j.signal <= q.retired || j.signal != q.lastSignal ||
        q.active[(q.head + q.count - 1) % slots].signal != j.signal)
        return nullptr;
    const auto &prev = j.meta;
    const auto &a = prev.bindings[0], &b = m.bindings[0];
    if (prev.present || prev.patchedBlt || prev.command.magic == byteCopy ||
        prev.context != m.context || prev.namespaceId != m.namespaceId ||
        !prev.serial || prev.serial >= m.serial || a.identity != b.identity ||
        a.allocation != b.allocation || a.epoch != b.epoch || a.gpu != b.gpu)
        return nullptr;
    return &j;
}
// The command owner holds the adapter lock. Publish nothing until the OS
// supplied identity, next generation, ledger, links and exact address agree.
__declspec(noinline) bool confirmPlacement(Adapter &a, Binding &b) {
    if (!b.gpu || !b.identity || (b.epoch & 1) || b.epoch >= ~Fence(0) - 1)
        return false;
    auto candidate = b;
    ++candidate.epoch;
    auto obj = resolveImage(a, candidate);
    U gpu{};
    if (!obj || !mappedAddress(a.space, obj->image, gpu) || gpu != b.gpu)
        return false;
    b.epoch = candidate.epoch;
    InterlockedIncrement(&confirmedPlacement);
    return true;
}
Result reserve(Scheduler &s, Metadata &m, bool draw, Work &w,bool resume,Fence tick) {
    auto &c = *s.commands;
    auto &a = *c.hardware->adapter;
    auto &l = m.command;
    if (draw ? !s.encode || !m.namespaceId : !validBytes(l) && !validList(l, 8192, 8192))
        return Result::Invalid;
    auto &target = w.target;
    auto &src = w.src;
    auto &pins = w.pins;
    if (draw && !heldShaders(s, m, w.programs))
        return Result::Invalid;
    if (!draw)
        src.count = l.resources - 1;
    for (U i = 0; i < l.resources; i++) {
        auto &b = m.bindings[i];
        if (!(b.epoch & 1) && !confirmPlacement(a, b))
            return Result::Invalid;
        auto obj = resolveImage(a, b);
        U addressVA = 0;
        if (!obj || !mappedAddress(a.space, obj->image, addressVA) || addressVA != b.gpu)
            return Result::Invalid;
        if(renderOnly(obj->header) && !scanBacking(obj->header,obj->image.pages))return Result::Invalid;
        w.headers[i] = &obj->header;
        auto &v = obj->image;
        // A parked partial target is never a fresh OS import.
        if(resume && !i && (v.ready || v.timeline!=&c))return Result::Invalid;
        if (obj->readers) {
            if (!v.leased || obj->readers >= slots || primary(s, v))
                return Result::Lost;
            if (!i) {
                ++sequences.reader;
                return Result::Busy; // writer after one or more consumers
            }
        } else if (v.leased) {
            auto p = primary(s, v);
            if (!p) {
                if (i || !(w.prior = precedingWriter(s, m, *obj))) {
                    ++sequences.blocked;
                    sequences.scan += obj->scan >= 2;
                    sequences.boundary += !i;
                    return Result::Busy;
                }
                // Previous validated write initializes this exact backing
                // before the new packet. Do not advertise ready to a reader.
                pins[0] = obj;
                continue;
            }
            // A primary is exclusively a scan target in this contract.
            if (i)
                return Result::Invalid;
            if (p->state == Drawing || p->state == Held)
                return Result::Busy;
            target = p;
        }
        // First GPU access after a VidMm map. These are system allocations,
        // synchronized by Patch/Submit and the D3D lock callbacks. Never
        // import the private scan pair or bypass a live writer.
        // target refers to slot zero for the entire draw. Test the current
        // allocation instead, or a primary output blocks every fresh SRV.
        if (s.osImports && !v.leased && !v.ready && !v.timeline &&
            obj->header.flags != bufferData && !primary(s, v) &&
            (draw || i || !initializes(l, obj->header.w, obj->header.h))) {
            if (!s.visible || !s.visible(s.encoder, b, v.bytes))
                return Result::Invalid;
            v.timeline = &c;
            v.ready = ~Fence(0);
            s.imported++;
        }
        if ((draw || l.magic == byteCopy) && obj->header.flags == bufferData) {
            if ((!i && draw) || !s.visible || !s.visible(s.encoder, b, obj->header.w))
                return Result::Invalid;
        } else if ((v.timeline != &c || (!v.ready && !(resume && draw && !i))) &&
                   (draw || i || !initializes(l, obj->header.w, obj->header.h)))
            return Result::Invalid;
        pins[i] = obj;
        if (!draw && i)
            src.addresses[i - 1] = addressVA;
    }
    if (!draw) {
        if ((m.turns && !m.present) || !validTransfers(l, w.headers, m.turns))
            return Result::Invalid;
        // The copy engine uses the same raw byte lane for R8 and A8.
        // validTransfers prevents mixed views and R8 clears.
        src.rgbaMask = wd::byteSurface(w.headers[0]->format) ? pm4::Inputs::alphaBit : 0;
        for (U i = 0; i < l.resources; i++) {
            auto &h = *w.headers[i];
            if (wd::colorOrder(h.format)==28)
                src.rgbaMask |= 1u << i;
            src.sizes[i] = {h.w, h.h, h.pitch};
        }
    }
    auto *issuer=static_cast<Context *>(m.context);
    if(!issuer || !m.namespaceId || issuer->namespaceId!=m.namespaceId ||
       !issuer->device || issuer->device->adapter!=&a)return Result::Invalid;
    const Allocation *grants[limit]{};
    for(U i=0;i<l.resources;++i)grants[i]=&pins[i]->image;
    auto access=authorize(c,m.namespaceId,grants,l.resources,1,resume?0:tick);
    if(access!=Result::Ready)return access;
    auto &old = w.old;
    if (target) {
        old = InterlockedCompareExchange(&target->state, Drawing, Available);
        if (old == Blank && InterlockedCompareExchange(&target->state, Drawing, Blank) != Blank)
            return Result::Busy;
        if (old != Blank && old != Available)
            return Result::Busy;
    }
    pins[0]->image.leased = true;
    for (U i = 1; i < l.resources; i++) {
        pins[i]->image.leased = true;
        pins[i]->readers++;
    }
    return Result::Ready;
}
void releasePins(Object *const *pins, U count, Primary *target, bool keep = false) {
    if (!target && !keep)
        pins[0]->image.leased = false;
    for (U i = 1; i < count; i++)
        if (!--pins[i]->readers)
            pins[i]->image.leased = false;
}
Result submitted(Commands &c, Work &w, U count, Result result) {
    if (result == Result::Ready) {
        if (w.prior) {
            // Hand the single exclusive lease forward only after successful
            // WPTR publication. Both jobs keep separate stamps and fences.
            w.prior->followed = true;
            ++sequences.ordered;
        }
        ++sequences.launches;
        if (c.queue.count > 1) ++sequences.occupied;
        ++sequences.outstanding[c.queue.count - 1];
        w.pins[0]->image.ready = 0;
        w.pins[0]->image.timeline = &c;
    } else if (result != Result::Lost) {
        if (w.target)
            InterlockedExchange(&w.target->state, w.old);
        // The previous writer still owns an inherited lease on rollback.
        releasePins(w.pins, count, w.target, w.prior != nullptr);
    }
    return result;
}
// The worker retains the job, its shaders and each allocation until retirement.
// A stale identity, lost mapping or lost lease invalidates the whole queue.
bool pinned(Adapter &a, Object *o, U i, const Binding &b) {
    return o && bool(o->readers) == bool(i) && o->readers <= slots &&
           linkedInput(a.space, o->image, b.gpu);
}
bool stillReserved(Scheduler &s, const Metadata &m, const Work &w,bool resume) {
    auto &c = *s.commands;
    auto &a = *c.hardware->adapter;
    if (s.failed || a.scheduler != &s || a.space.lost || (w.target && w.target->state != Drawing))
        return false;
    for (U i = 0; i < m.command.resources; i++) {
        auto &b = m.bindings[i];
        auto obj = resolveImage(a, b);
        if (obj != w.pins[i] || !pinned(a, obj, i, b))
            return false;
        if (obj->header.flags == bufferData) {
            if (!s.visible || !s.visible(s.encoder, b, obj->header.w))
                return false;
        } else if (!i && w.prior) {
            if (precedingWriter(s, m, *obj) != w.prior) return false;
        } else if (obj->image.timeline != &c || (!obj->image.ready && !(resume && !i)))
            return false;
    }
    return true;
}
// Rewrite only validated, private packets before their single publication.
// No compatibility image is updated after a clear, draw or copy.
static Result commit266(Scheduler &s,Job &j,Work &w,const pm4::Recording &r,U n,bool draw){
    auto &c = *s.commands;
    auto &o=*w.pins[0];
    auto &cmd=j.meta.command;
    g266::WriteKind kind=g266::Linear;
    g266::Target dst{};
    if(renderOnly(o.header)){
        auto &h=o.header;
        dst={j.meta.bindings[0].gpu,o.image.pages*pageBytes,h.w,h.h};
        kind=draw?g266::Draw:g266::Clear;
    }
    if(n && draw && dst.address){
        if(n!=pm4::passWords || !g266::renderTarget(r.cpu+1024,pm4::passHead,dst,false,
                                                     dst.address,o.header.format))n=0;
    }else if(n && !draw && j.meta.turns){
        // The oriented path emitted a complete image-to-image R2D stream,
        // including UBWC endpoint descriptors. Never rewrite it twice.
        if(dst.address)kind=g266::Upload;
    }else if(n && !draw){
        U mask=0;
        for(U i=0;i<cmd.resources;i++)if(renderOnly(*w.headers[i]))mask|=1u<<i;
        if(mask){
            U copies=0;
            n=g266::rewrite(c.queue.program,r.slot,n,j.meta.bindings[0].gpu,w.src,
                            cmd.ops,cmd.operations,mask,copies);
            if(copies && dst.address)kind=g266::Upload;
        }
    }
    // Reset can race the unlocked encoder or a long surface rewrite.
    // Never unpin on an ambiguous handoff to the ring.
    if (s.failed)
        return Result::Lost;
    auto rc=pm4::commitRecording(c.queue,r,n,j.signal);
    if(rc==Result::Ready && kind!=g266::Linear){
        j.nativePass=kind!=g266::Upload;
        o.tileFence=j.signal;o.tileEpoch=o.image.epoch;o.tileWriter=kind;
        if(kind==g266::Upload)++tiles266.uploads;
        else if(kind==g266::Draw)++tiles266.draws;
        else ++tiles266.clears;
    }
    return rc;
}
Result launch(Scheduler &s, Job &j, Fence tick) {
    auto &c = *s.commands;
    auto &a = *c.hardware->adapter;
    auto &m = j.meta;
    j.followed = j.nativePass = false;
    bool gate=false,drainShared=false;
    j.cut=0;
    auto &l = m.command;
    Work w{};
    pm4::Recording r{};
    {
        Lock guard(a);
        if (s.failed)
            return Result::Lost;
        bool draw = packed(l);
        if(j.skip && (!draw || j.skip>=l.operations || !s.cutEncoder))return Result::Lost;
        if(j.skip && c.queue.count)return Result::Busy;
        auto rc = reserve(s,m,draw,w,j.skip!=0,tick);
        if (rc != Result::Ready)
            return rc;
        if ((draw || l.magic == byteCopy) && c.queue.count)
            ++s.reservations;
        if (l.magic == byteCopy) {
            rc = pm4::beginRecording(c.queue, tick, r);
            if (rc == Result::Ready) {
                U words = encodeBufferCopy(r.cpu, pm4::Recording::room, l, w.headers,
                                           m.bindings[0].gpu, m.bindings[1].gpu);
                rc = s.failed ? Result::Lost : pm4::commitRecording(c.queue, r, words, j.signal);
            }
            return submitted(c, w, l.resources, rc);
        }
        if (!draw) {
            rc=pm4::beginRecording(c.queue,tick,r);
            if(rc==Result::Ready){
                U n=0;
                if(m.turns){
                    auto view=[&](U i){
                        const auto &h=*w.headers[i];
                        return g266::View2D{m.bindings[i].gpu,h.w,h.h,h.pitch,
                                            h.format==28,renderOnly(h)};
                    };
                    n=g266::orientedCopies(r.cpu,pm4::Recording::room,view(0),view(1),
                                           l.ops,l.operations,m.turns);
                }else n=pm4::encodeSurface(c.queue.program,r.slot,m.bindings[0].gpu,w.src,l.ops,l.operations);
                rc=commit266(s,j,w,r,n,false);
            }
            return submitted(c, w, l.resources, rc);
        }
        const auto ctx=static_cast<Context *>(m.context);
        const auto &h=*w.headers[0];
        // Only a private packed draw can yield in-flight. Keep the ordinary
        // overlapped submission path for a busy queue and for scanout.
        gate=s.cutEncoder && s.preempt && ctx && !ctx->system && !ctx->compositor &&
             !m.present && !m.patchedBlt && !m.turns && !w.target &&
             // 1 is a mapped MPO-capable image, 2+ is a real scan pin.
             g273::owner(j.skip,w.pins[0]->opens,w.pins[0]->scan,
                 !w.pins[0]->image.ready && w.pins[0]->image.timeline==&c) &&
             h.flags!=primaryImage &&
             l.operations>=2 && (l.operations>=3 || Fence(h.w)*h.h>=512*512 || j.skip);
        drainShared=gate && j.skip && w.pins[0]->opens>1;
        if(j.skip && !gate)return submitted(c,w,l.resources,Result::Invalid);
        rc = pm4::beginRecording(c.queue, tick, r);
        if (rc != Result::Ready)
            return submitted(c, w, l.resources, rc);
    }
    // No adapter mutex or ring publication while the trusted encoder runs.
    if(gate){
        s.cut={r.slot,r.serial+1,j.skip};
        if(*s.cutEncoder || !s.cut.valid(r.address,l.operations) ||
           !s.cut.prepare(c.queue.program.cpu,c.queue.io.barrier))return Result::Lost;
        *s.cutEncoder=&s.cut;
    }
    U n = s.encode(s.encoder, m.namespaceId, w.programs, l, m.bindings, w.headers, r.address, r.cpu,
                   r.room);
    Lock guard(a);
    if(gate)*s.cutEncoder=nullptr;
    if (!stillReserved(s,m,w,j.skip!=0))
        return Result::Lost;
    auto rc = commit266(s,j,w,r,n,true);
    if(gate && rc==Result::Ready){
        s.cutSignal=j.signal;s.cutStopped=false;j.cut=drainShared?2:1;
        if(drainShared)++g273::log.shared;
        ++s.cuts.armed;
        if(j.skip){++s.cuts.resumed;s.cuts.skipped+=j.skip;}
    }
    if (w.prior && rc == Result::Ready) {
        ++sequences.draws;
        sequences.dwm += static_cast<Context *>(m.context)->compositor != 0;
    }
    return submitted(c, w, l.resources, rc);
}
bool finish(Scheduler &s, Job &j,bool report=true) {
    auto &c = *s.commands;
    auto &a = *c.hardware->adapter;
    auto &m = j.meta;
    Object *pins[limit]{};
    for (U i = 0; i < m.command.resources; i++) {
        auto &b = m.bindings[i];
        auto obj = resolveImage(a, b);
        if (!pinned(a, obj, i, b))
            return false;
        pins[i] = obj;
    }
    auto ctx = static_cast<Context *>(m.context);
    pins[0]->desktopWriter = 0;
    if (ctx->compositor && packed(m.command)) {
        pins[0]->desktopWriter = ctx->compositor;
        s.dwmRetired++;
    } else if (m.command.resources == 2 && m.command.operations == 1 &&
               m.command.ops[0].kind == Kind::Copy && initializes(m.command, 1440, 3200)) {
        pins[0]->desktopWriter = pins[1]->desktopWriter;
    }
    if (m.command.magic == byteCopy) {
        ++s.bufferCopies;
        s.bufferCopyBytes += m.command.ops[0].to.w;
    }
    auto target = primary(s, pins[0]->image);
    if(m.turns)InterlockedIncrement(&s.rotationLog.retired);
    if(j.nativePass)++tiles266.retired;
    if (j.followed) {
        auto &next = s.jobs[(s.current + 1) % capacity];
        const auto &a0 = m.bindings[0], &b0 = next.meta.bindings[0];
        if (target || next.state != 3 || next.signal != j.signal + 1 ||
            m.context != next.meta.context || m.namespaceId != next.meta.namespaceId ||
            a0.allocation != b0.allocation || a0.identity != b0.identity ||
            a0.epoch != b0.epoch || a0.gpu != b0.gpu ||
            pins[0]->image.timeline != &c || pins[0]->image.ready)
            return false;
        releasePins(pins, m.command.resources, nullptr, true);
        ++sequences.retained;
        return true;
    }
    if(renderOnly(pins[0]->header)){
        if(pins[0]->tileFence!=j.signal || pins[0]->tileEpoch!=pins[0]->image.epoch)return false;
    }
    // A parked suffix still owns the only promise of a complete image.
    // While ready==0 no reader, display path or alternative draw may
    // import this as a fresh mapping (timeline is still attached).
    pins[0]->image.ready = report ? j.signal : 0;
    if (target && InterlockedCompareExchange(&target->state, Available, Drawing) != Drawing)
        return false;
    releasePins(pins, m.command.resources, target);
    if(report)produced(s, *pins[0]);
    return true;
}
bool fail(Scheduler &s,U site=__builtin_LINE()) {
    remember275(3,site);
    auto &c = *s.commands;
    {
        Lock guard(*c.hardware->adapter);
        c.hardware->adapter->space.lost = true;
        c.queue.lost = true;
    }
    // A partially submitted DMA packet and all referenced pages are
    // quarantined. Never complete a fence after a failed hardware check.
    auto &j = s.jobs[s.current];
    if (!InterlockedExchange(&s.failed, 1) && j.state >= 2)
        s.notify(s.owner, j.meta.fence, false);
    return false;
}
// Hold only a contiguous suffix of already published Windows buffers.
// Display copies, probes and any unaccounted ring entry fail closed.
// All hardware leases stay pinned. No notify, preemption or new publication.
static bool heldPrefix(const Scheduler &s,const pm4::Queue &q){
    if(!q.count || q.count>slots || q.head>=slots || q.lost || q.recording ||
       s.next>=capacity || s.current>=capacity || !q.surface || q.chain ||
       !q.timeout || q.write%pm4::step || q.serial<q.count ||
       q.lastSignal<q.count || q.lastSignal-q.count!=q.retired)return false;
    U n=(s.next+capacity-s.current)%capacity;
    if(n<q.count || n>slots || s.outstanding<LONG(n))return false;
    for(U i=0;i<q.count;++i){
        const auto &j=s.jobs[(s.next+capacity-q.count+i)%capacity];
        const auto &f=q.active[(q.head+i)%slots];
        if(j.state!=3 || !j.meta.context || !j.meta.serial || !j.meta.namespaceId ||
           j.signal!=f.signal || !f.words || f.signal!=q.retired+i+1 ||
           f.tag!=q.serial-q.count+i+1 || f.since>q.lastTick ||
           f.goal!=((q.write-(q.count-i-1)*pm4::step)&pm4::mask))return false;
    }
    return true;
}
// Serialize queue owners even when a passive callback runs without the lock.
struct ServiceGuard {
    Scheduler &s;
    bool acquired;
    explicit ServiceGuard(Scheduler &owner)
        : s(owner), acquired(!InterlockedCompareExchange(&s.servicing, 1, 0)) {}
    ServiceGuard(const ServiceGuard &) = delete;
    ServiceGuard &operator=(const ServiceGuard &) = delete;
    ~ServiceGuard() {
        if (acquired)
            InterlockedExchange(&s.servicing, 0);
    }
};
} // namespace
bool attach(Scheduler &s, Commands &c, Fence timeout, void *owner, void (*wake)(void *),
            bool (*notify)(void *, U, bool)) {
    if (s.commands || !wake || !notify || !owner || !c.hardware || c.hardware->adapter->scheduler ||
        s.entering || s.failed || s.current != s.next || s.next != U(s.tail))
        return false;
    if (!connectSurfaces(c, timeout))
        return false;
    sequences = {};
    s.commands = &c;
    s.owner = owner;
    s.wake = wake;
    s.notify = notify;
    c.hardware->adapter->scheduler = &s;
    return true;
}
// Stop accepting new contexts and drain the worker before detach.
bool detach(Scheduler &s) {
    ServiceGuard owner(s);
    if (!owner.acquired || !s.commands || s.display || s.failed || s.entering)
        return false;
    auto &c = *s.commands;
    Lock guard(*c.hardware->adapter);
    for (const auto &shader : s.shaders)
        if (shader.code)
            return false;
    if (s.clients.next || s.clients.liveDevices || s.clients.liveContexts)
        return false;
    for (auto &dev : s.clients.devices)
        if (dev.adapter)
            return false;
    for (auto &ctx : s.clients.contexts)
        if (ctx.device)
            return false;
    for (auto &j : s.jobs)
        if (j.state)
            return false;
    if (!c.hardware->engine.idle(c.hardware->engine.owner) || !pm4::shutdown(c.queue))
        return false;
    c.hardware->adapter->scheduler = nullptr;
    s.commands = nullptr;
    return true;
}
// A CP-confirmed partial draw re-enters this path as a queued suffix.
// Never cancel CP work, scan leases, partially recorded commands or fences.
// Called by the sole consumer after retiring the entire hardware prefix.
// Exclude the producer and validate the entire tail before changing any slot.
static bool yieldTail(Scheduler &s) {
    if (s.current != s.next || s.commands->queue.count || s.commands->queue.recording)
        return true;
    Scheduler::Tickets guard(s);
    if (s.failed)
        return true;
    const U n = (U(s.tail) + capacity - s.next) % capacity;
    const U count = n || !s.jobs[s.next].state ? n : capacity;
    bool safe = U(s.outstanding)==count;
    for (U i = 0; safe && i < count; ++i) {
        auto &j = s.jobs[(s.next+i)%capacity];
        auto *c = static_cast<Context *>(j.meta.context);
        if (j.state != 2 || j.signal || !c || !j.meta.serial ||
            j.meta.namespaceId != c->namespaceId || c->parkedCount > capacity ||
            j.meta.serial>c->issued || j.meta.serial<=c->finished) {
            safe = false;
            break;
        }
        // A mixed tail only consumes new tickets in its own context.
        // Count each before mutation. Re-withdrawing a reissue reuses its
        // existing ticket. Never conflate identical serials in two contexts.
        U added=0,refs=0;
        if(c->queued<=0 || c->queued>LONG(count) || (c->reissued>>c->parkedCount)){
            safe=false;break;
        }
        if(c->find(j.meta.serial)<c->parkedCount &&
           !(c->reissued & (1u<<c->find(j.meta.serial)))){safe=false;break;}
        for(U k=0;k<=i;++k){
            auto &m=s.jobs[(s.next+k)%capacity].meta;
            if(m.context!=c)continue;
            if(++refs>U(c->queued)){safe=false;break;}
            if(k!=i && m.serial==j.meta.serial){safe=false;break;}
            added+=c->find(m.serial)==c->parkedCount;
        }
        if(!safe || added>capacity-c->parkedCount){safe=false;break;}
    }
    if (safe) {
        for (U i = 0; i < count; ++i) {
            auto &j = s.jobs[(s.next+i)%capacity];
            auto *c = static_cast<Context *>(j.meta.context);
            c->suspend(j.meta.serial,j.skip);
            if(j.skip)c->partial[c->find(j.meta.serial)]=j.meta.bindings[0].identity;
            // No binding or primary is leased before launch. Drop only the
            // enqueue references. Do not advance finished, completed or reap.
            retireShaders(s, j.meta);
            j.meta.context = nullptr;
            InterlockedDecrement(&c->queued);
            InterlockedExchange(&j.state, 0);
            InterlockedDecrement(&s.outstanding);
        }
        s.tail = LONG(s.next);
        s.boundary.withdrawn += count;
    } else {
        // Finite ticket storage: fall back to the G253 ordered drain.
        ++s.boundary.drained;
    }
    return safe;
}
// Sole consumer owns the predicate. ISR and DxgkDdiPreemptCommand
// only wake the worker. No changes to an IB after publishing WPTR.
static bool requestCut(Scheduler &s){
    if(!s.cutSignal || s.cutStopped || s.resetting || !s.preempt ||
       InterlockedCompareExchange(s.preempt,0,0)!=2)return true;
    auto &q=s.commands->queue;
    // An ordinary clear or upload can precede this draw. The gate
    // always refers to the last published packet. No later GPU producer
    // can bypass it while the passive worker is waiting for retirement.
    auto &j=s.jobs[(s.next+capacity-1)%capacity];
    const U tail=(q.head+q.count-1)%slots;
    if(j.state!=3 || !j.cut || j.signal!=s.cutSignal || !q.count || q.count>slots ||
       q.head>=slots || tail!=s.cut.slot || q.serial!=s.cut.tag ||
       q.active[tail].tag!=s.cut.tag || q.active[tail].signal!=j.signal ||
       q.lastSignal!=j.signal || (j.cut!=2 && !s.cut.stop(q.program.cpu,q.io.barrier))){
        ++s.cuts.fault;
        return false;
    }
    // A newly shared target keeps its lease until all remaining draws retire.
    if(j.cut==2)return true;
    s.cutStopped=true;
    ++s.cuts.stops;
    return true;
}
static bool resolveCut(Scheduler &s,Job &j,U &progress){
    progress=0;
    if(!j.cut)return !j.skip && (!s.cutSignal || (j.signal && j.signal<s.cutSignal));
    auto &q=s.commands->queue;
    auto &d=s.cut;
    const U count=j.meta.command.operations;
    if(j.cut && j.signal && s.cutSignal==j.signal && d.slot<slots &&
       q.program.cpu && q.retired==j.signal && q.lastSignal==j.signal &&
       q.read==q.write && !q.count && !q.recording && !q.lost &&
       q.serial==d.tag && q.head==(d.slot+1)%slots && j.skip==d.skip &&
       s.next==(s.current+1)%capacity && packed(j.meta.command)){
        auto p=q.program.cpu+(pm4::milestones+d.slot*256)/4;
        U done=d.prefix(q.program.cpu,count,s.cutStopped);
        if(done && p[0]==d.tag && p[16]==d.tag && p[32]==d.tag){
            if(done<count){
                if(!s.resetting && (!s.preempt || InterlockedCompareExchange(s.preempt,0,0)!=2)){
                    ++s.cuts.fault;return false;
                }
                progress=done;++s.cuts.paused;
            }else{
                ++s.cuts.full;
                if(j.cut==2)++g273::log.drained;
                s.cuts.late+=s.cutStopped;
            }
            s.cutSignal=0;s.cutStopped=false;j.cut=0;
            return true;
        }
    }
    ++s.cuts.fault;
    return false;
}
// Single PASSIVE_LEVEL worker. Service it on enqueue and while any flight is
// outstanding. OS fence IDs may wrap and are never compared to GPU tags.
bool service(Scheduler &s, Fence tick, bool firstProbe) {
    ServiceGuard owner(s);
    if (!owner.acquired || !s.commands || s.failed)
        return false;
    auto &c = *s.commands;
    auto &a = *c.hardware->adapter;
    bool ok;
    if(s.deadline.held==2)return true;
    if(!requestCut(s))return fail(s);
    {
        Lock guard(a);
        auto &q = c.queue;
        // A VSync-only wake has no GPU fence to retire. Keep the clock
        // current for scan copies, and sample hardware at least once per
        // 100 ms bucket while idle. Active retirements always validate live faults and cursors.
        if (!q.count && q.surface && !q.chain && !q.lost && !q.recording &&
            tick >= q.lastTick && tick / 1000000 == q.lastTick / 1000000) {
            q.lastTick = tick;
            ok = !a.space.lost;
        } else if (!s.deadline.held && !firstProbe && pm4::deferSurfacePoll(q, tick)) {
            ++s.deferredPolls;
            ok = !a.space.lost;
        } else {
            auto &d=s.deadline;
            bool miss=false;
            auto status = pm4::retire(q,tick,s.watchDeadline?&miss:nullptr);
            ok = !a.space.lost && (status == Result::Ready || status == Result::Pending);
            if(miss || d.held){
                // A read pointer alone cannot release an image. Even if the
                // first job retires, wait for ALL writes from this prefix.
                if(!ok || s.failed || (q.count && !heldPrefix(s,q))){
                    ++d.refused;ok=false;
                }else if(q.count){
                    const auto &f=q.active[q.head];
                    if(!d.held){++d.misses;d.firstTag=f.tag;d.held=1;}
                    if(tick>=f.since && tick-f.since>=q.timeout){
                        auto us=(tick-f.since-q.timeout)/10;
                        if(us>d.maxExtraUs)d.maxExtraUs=us>~U(0)?~U(0):U(us);
                    }
                    ++d.probes;
                    return true;
                }else if(status!=Result::Ready || q.read!=q.write || q.retired!=q.lastSignal ||
                         q.observed267!=15){
                    ++d.refused;ok=false;
                }else{
                    ++d.late;d.held=0;
                }
            }
        }
        // The parked reset path consumes this prefix without reporting
        // Windows completions if the OS raced the last hardware write.
        if(ok && !s.failed && s.resetting)return true;
        if(ok && !s.failed)ok=collectDomains(c);
    }
    if (!ok || s.failed)
        return fail(s);
    U retired = 0;
    while (true) {
        auto &j = s.jobs[s.current];
        if (InterlockedCompareExchange(&j.state, 0, 0) != 3 || j.signal > c.queue.retired)
            break;
        U progress=0;
        {
            Lock guard(a);
            ok = !s.failed && resolveCut(s,j,progress) && finish(s,j,!progress);
        }
        if (!ok)
            return fail(s);
        if(progress){
            // Leave the logical fence incomplete. Reuse its existing
            // context ticket, or drain the suffix if tickets are full.
            j.skip=static_cast<unsigned char>(progress);
            j.signal=0;s.next=s.current;
            InterlockedExchange(&j.state,2);
            if(yieldTail(s))return !s.failed;
            break;
        }
        retireShaders(s, j.meta);
        auto context = static_cast<Context *>(j.meta.context);
        {
            Lock guard(a);
            {
                // SubmitCommand observes the completion watermark under
                // this same guard, including the no-parked-jobs case.
                Scheduler::Tickets tickets(s);
                context->complete(j.meta.serial);
            }
            if (context->closing) reap(s, *context);
            j.meta.context = nullptr;
            InterlockedDecrement(&context->queued);
        }
        if (s.failed)
            return fail(s);
        U fence = j.meta.fence;
        InterlockedExchange(&s.completed, LONG(fence));
        if (!s.notify(s.owner, fence, true)) {
            // The callback may already have consumed the interrupt.
            // Quarantine without emitting a contradictory fault for it.
            InterlockedExchange(&s.failed, 1);
            return fail(s);
        }
        InterlockedDecrement(&s.outstanding);
        ++retired;
        s.current = (s.current + 1) % capacity;
        InterlockedExchange(&j.state, 0);
        if (s.failed)
            return fail(s);
    }
    if(s.cutSignal){
        if(!c.queue.count)return fail(s);
        return !s.failed;
    }
    sequences.multiRetire += retired > 1;
    if (s.failed || !advance(s) || s.failed)
        return fail(s);
    bool drain=false;
    while (!s.resetting && !s.cutSignal && c.queue.count < slots) {
        // Check between launches too: a request may arrive during encode.
        if (!drain && s.preempt && InterlockedCompareExchange(s.preempt, 0, 0) == 2) {
            if (c.queue.count) ++s.boundary.deferrals;
            if (yieldTail(s)) return s.failed ? fail(s) : true;
            drain=true;
        }
        auto &j = s.jobs[s.next];
        if (InterlockedCompareExchange(&j.state, 0, 0) != 2) {
            sequences.noSuccessor += c.queue.count != 0;
            break;
        }
        auto rc = launch(s, j, tick);
        // No publication, no guessed completion. Park until WDDM hands
        // ownership to the existing quiescent-reset and rearm path.
        if(rc==Result::Invalid && s.watchDeadline && !s.failed && !s.resetting &&
           !j.signal && j.state==2 && !s.cutSignal && s.next==s.current &&
           !a.space.lost && g273::quiescent(c.queue)){
            s.deadline.held=2;
            ++g273::log.waiting;
            if(!s.notify(s.owner,j.meta.fence,false))++g273::log.missed;
            return true;
        }
        if (rc == Result::Busy) {
            if (s.failed)
                return fail(s);
            break;
        }
        if (rc != Result::Ready)
            return fail(s);
        sequences.depthThree += c.queue.count == slots;
        s.next = (s.next + 1) % capacity;
        InterlockedExchange(&j.state, 3);
        // A WPTR write won the race. Preserve this flight, its references
        // and its signal. Do not issue a second packet after observing reset.
        if (s.failed)
            return fail(s);
    }
    return true;
}
#include "../../gpu267/fence_reset.inc"
} // namespace zorn::desktop
