#include "submit.h"
namespace zorn::pm4 {
namespace {
static_assert(slots * step < ringWords && !(ringWords % step));
constexpr U stampOffset(U i) {
    return milestones + i * 256;
}
constexpr U rb = 16, clean = 32, cp = 0;
constexpr U marker(U slot, U word) {
    return base + stampOffset(slot) + 4 * word;
}
bool cursor(Queue &q, Cursor &v) {
    if (!q.io.snapshot(q.io.context, v) || v.read >= ringWords || v.write != q.write)
        return false;
    // In an exclusive ring the unread distance can only decrease, and
    // cannot exceed the number of words we have published but not retired.
    U remaining = (q.write - v.read) & mask;
    if (remaining > q.count * step || remaining > ((q.write - q.read) & mask))
        return false;
    q.read = v.read;
    return true;
}
Result lost(Queue &q) {
    q.lost = true;
    if (q.chain)
        quarantine(*q.chain);
    return Result::Lost;
}
volatile U *stamps(Queue &q, U i) {
    return q.program.cpu + stampOffset(i) / 4;
}
bool emit(Queue &q, U slot, U n, U tag) {
    // Use the calibrated G155 envelope, but with separate writeback records.
    // The three stores land on disjoint cache lines for each in-flight job.
    const U packet[] = {0x70970001,
                        0x08000001,
                        0x70bf8003,
                        base + slotBase(slot) + primary,
                        0,
                        n,
                        0x70100007,
                        0,
                        0,
                        0,
                        0,
                        0,
                        0,
                        0,
                        0x70268000,
                        0x70460004,
                        0x08000016,
                        marker(slot, rb),
                        0,
                        tag,
                        0x70460004,
                        q.signalIrq && q.surface && !q.chain ? 0x88000031u : 0x08000031u,
                        marker(slot, clean),
                        0,
                        tag,
                        0x70138000,
                        0x703d8003,
                        marker(slot, cp),
                        0,
                        tag,
                        0x70928000,
                        0x70268000};
    static_assert(sizeof packet == step * sizeof(U));
    auto s = stamps(q, slot);
    s[cp] = 0;
    s[rb] = 0;
    s[clean] = 0;
    auto out = q.io.ring + q.write;
    for (U i = 0; i < step; i++)
        out[i] = packet[i];
    q.io.barrier();
    for (U i = 0; i < step; i++)
        if (out[i] != packet[i])
            return false;
    return !s[cp] && !s[rb] && !s[clean];
}
Result publishBatch(Queue &q, U slot, U n, Fence signal, Fence tick, U dst) {
    if(!q.count)q.observed267=0;
    U tag = ++q.serial;
    if (!emit(q, slot, n, tag))
        return lost(q);
    U goal = (q.write + step) & mask;
    q.active[slot] = {signal, tick, dst, tag, goal, n};
    q.io.barrier();
    // No rollback after a potentially observed doorbell write.
    if (!q.io.publish(q.io.context, q.write, goal))
        return lost(q);
    if (q.chain && !accept(*q.chain, signal))
        return lost(q);
    q.write = goal;
    q.count++;
    return Result::Ready;
}
} // namespace
bool startSurfaces(Queue &q, const Program &p, Io io, Fence timeout) {
    if (q.surface || q.chain || q.lost || q.count || !p.cpu || !timeout || !io.ring ||
        !io.snapshot || !io.publish || !io.barrier)
        return false;
    Cursor v{};
    if (!io.snapshot(io.context, v) || v.read != v.write || v.write >= ringWords || v.write % step)
        return false;
    q.surface = true;
    q.timeout = timeout;
    q.io = io;
    q.program = p;
    q.read = q.write = v.read;
    q.lastSignal = q.lastSignal < q.serial ? q.serial : q.lastSignal;
    q.retired = q.lastSignal;
    return true;
}
Result issueSurface(Queue &q, U target, const Inputs &inputs, const Op *ops, U count, Fence tick,
                    Fence &submitted) {
    Recording r{};
    auto status = beginRecording(q, tick, r);
    if (status != Result::Ready)
        return status;
    U n = encodeSurface(q.program, r.slot, target, inputs, ops, count);
    return commitRecording(q, r, n, submitted);
}
Result beginRecording(Queue &q, Fence tick, Recording &r) {
    r = {};
    if (!q.surface || q.chain || !q.program.cpu)
        return Result::Invalid;
    if (q.recording && !q.lost)
        return Result::Busy;
    if (q.lost || q.serial == ~0u || q.lastSignal == ~Fence(0) || q.recordingId == ~Fence(0) ||
        tick < q.lastTick)
        return lost(q);
    q.lastTick = tick;
    if (q.count && tick - q.active[q.head].since >= q.timeout)
        return Result::Busy;
    if (q.count >= slots)
        return Result::Busy;
    // The unretired prefix owns exactly count slots, regardless of RPTR.
    // We reserve only its disjoint tail. No writes to ring or doorbell
    // until commitRecording has validated live hardware under the lock.
    U slot = (q.head + q.count) % slots;
    U offset = slotBase(slot) + primary;
    q.recording = true;
    r = {q.program.cpu + offset / 4, base + offset, slot, q.serial, tick, ++q.recordingId};
    return Result::Ready;
}
Result commitRecording(Queue &q, const Recording &r, U n, Fence &submitted) {
    if (q.lost)
        return Result::Lost;
    if (!q.recording || r.id != q.recordingId)
        return Result::Invalid;
    q.recording = false;
    if (!q.surface || q.chain || !q.program.cpu || !n || n > Recording::room || q.count >= slots ||
        q.head >= slots ||
        r.serial != q.serial || r.tick != q.lastTick || r.slot != (q.head + q.count) % slots)
        return Result::Invalid;
    U offset = slotBase(r.slot) + primary;
    if (r.cpu != q.program.cpu + offset / 4 || r.address != base + offset)
        return Result::Invalid;
    // Hardware can advance RPTR or lose the engine during recording.
    // Check ownership before touching even the unpublished ring.
    Cursor at{};
    at.workSince = q.count ? q.active[q.head].since : r.tick;
    if (!cursor(q, at))
        return lost(q);
    auto result = publishBatch(q, r.slot, n, ++q.lastSignal, r.tick, 0);
    if (result == Result::Ready)
        submitted = q.lastSignal;
    return result;
}
bool start(Queue &q, Chain &c, const U (&va)[images], const Program &p, Io io, Fence timeout) {
    if (q.surface || q.chain || q.lost || q.lastSignal == ~Fence(0) || c.serial == ~Fence(0) ||
        !timeout || !io.ring || !io.barrier || !io.snapshot || !io.publish || !p.cpu || !c.bound ||
        c.issued || !drained(c) || p.width != c.width || p.height != c.height)
        return false;
    Cursor v = {};
    if (!io.snapshot(io.context, v) || v.read != v.write || v.write >= ringWords || v.write % step)
        return false;
    // A delayed display completion from a previous binding cannot release
    // a new frame, even when the target and object storage are reused.
    if (c.serial < q.lastSignal)
        c.serial = q.lastSignal;
    q.inputs = {};
    q.io = io;
    q.program = p;
    q.chain = &c;
    q.timeout = timeout;
    q.read = v.read;
    q.write = v.write;
    for (U i = 0; i < images; i++)
        q.gpu[i] = va[i];
    return true;
}
Result push(Queue &q, U dst, const Edit *edits, U count, Fence tick, const Change *update) {
    if (!q.chain)
        return Result::Invalid;
    if (q.lost || q.chain->poisoned || !q.chain->bound || tick < q.lastTick || q.serial == ~0u)
        return lost(q);
    q.lastTick = tick;
    if (q.count && tick - q.active[q.head].since >= q.timeout) {
        auto r = retire(q, tick);
        if (r == Result::Lost)
            return r;
    }
    if (q.count >= slots || (dst < slots && q.chain->storage[dst].held))
        return Result::Busy;
    auto &chain = *q.chain;
    auto batch = prepare(chain, dst, edits, count, PriorRead::Barrier);
    if (!batch)
        return Result::Invalid;
    if (batch->after != chain.issued || batch->waitReader > batch->after)
        return lost(q);
    Cursor at = {};
    if (!cursor(q, at))
        return lost(q);
    U slot = (q.head + q.count) % slots;
    U n = encode(q.program, slot, q.gpu, *batch, q.inputs, update);
    if (!n) {
        if (!cancel(chain, batch->signal))
            return lost(q);
        return Result::Invalid;
    }
    return publishBatch(q, slot, n, batch->signal, tick, dst);
}
bool completionHint(Queue &q) {
    if (!q.count || q.lost || q.head >= slots || !q.program.cpu)
        return false;
    const auto tag = q.active[q.head].tag;
    auto s = stamps(q, q.head);
    return tag && s[cp] == tag && s[rb] == tag && s[clean] == tag;
}
// Skip an empty wake only. Never consume stamps or release a slot here.
// The worker clock uses 100 ns units. Even on a stalled head, take a full
// snapshot at each 1 ms boundary or at the deadline, whichever comes first.
bool deferSurfacePoll(Queue &q, Fence tick) {
    if (!q.surface || q.chain || !q.count || q.count > slots || q.head >= slots ||
        !q.program.cpu || q.recording || q.lost || tick < q.lastTick ||
        tick / 10000 != q.lastTick / 10000)
        return false;
    const auto &item = q.active[q.head];
    if (!item.tag || tick < item.since || tick - item.since >= q.timeout)
        return false;
    auto s = stamps(q, q.head);
    const U a = s[cp], b = s[rb], c = s[clean];
    if ((a && b && c) || (a && a != item.tag) || (b && b != item.tag) || (c && c != item.tag))
        return false;
    q.lastTick = tick;
    return true;
}
Result retire(Queue &q, Fence tick, bool *deadlineMiss) {
    if(deadlineMiss)*deadlineMiss=false;
    if (!q.chain && !q.surface)
        return Result::Invalid;
    if (q.recording && !q.lost)
        return Result::Busy;
    if (q.lost || (q.chain && (q.chain->poisoned || !q.chain->bound)) || tick < q.lastTick)
        return lost(q);
    q.lastTick = tick;
    Cursor v = {};
    q.observed267=0;
    // Only live surface work can share the static routing audit. Expired
    // jobs, non-surface chains and idle polls always take a full snapshot.
    if (q.surface && !q.chain && q.count && q.count <= slots && q.head < slots &&
        q.active[q.head].since <= tick && tick - q.active[q.head].since < q.timeout)
        v.workSince = q.active[q.head].since;
    if (!cursor(q, v)){
        q.observed267=32;
        return lost(q);
    }
    q.io.barrier();
    U unread = (q.write - v.read) & mask;
    while (q.count) {
        auto &item = q.active[q.head];
        auto s = stamps(q, q.head);
        U token = s[cp], render = s[rb], cache = s[clean];
        auto observe=[&](U p,U r,U c){
            return (r==item.tag?1u:0u)|(c==item.tag?2u:0u)|(p==item.tag?4u:0u)|
                   (unread<=(q.count-1)*step?8u:0u)|
                   ((p && p!=item.tag)||(r && r!=item.tag)||(c && c!=item.tag)?16u:0u);
        };
        q.observed267=observe(token,render,cache);
        if ((token && token != item.tag) || (render && render != item.tag) ||
            (cache && cache != item.tag))
            return lost(q);
        if (!token || !render || !cache || unread > (q.count - 1) * step) {
            if (tick - item.since < q.timeout)
                return Result::Pending;
            // A completion can become visible between the first cursor
            // read and the stamp reads, even at the deadline. One full
            // ownership/fault check on the serialized surface queue. Never
            // replay commands or infer a missing stamp. The scheduler may
            // keep ownership after a clean miss for DxgkDdiResetFromTimeout.
            if (!q.surface || q.chain)
                return lost(q);
            ++q.expiryChecks;
            q.io.barrier();
            Cursor final = {};
            if (!cursor(q, final)){
                q.observed267|=32;
                return lost(q);
            }
            q.io.barrier();
            unread = (q.write - final.read) & mask;
            token=s[cp];render=s[rb];cache=s[clean];
            q.observed267=observe(token,render,cache);
            if (!item.tag || (q.observed267 & 16))return lost(q);
            if (unread > (q.count - 1) * step || token!=item.tag ||
                render!=item.tag || cache!=item.tag){
                if(!deadlineMiss)return lost(q);
                *deadlineMiss=true;
                return Result::Pending;
            }
            ++q.lateCompletions;
        }
        q.io.barrier();
        if (q.chain && !completed(*q.chain, item.signal))
            return lost(q);
        q.retired = item.signal;
        q.head = (q.head + 1) % slots;
        q.count--;
    }
    return Result::Ready;
}
bool shutdown(Queue &q) {
    if ((!q.chain && !q.surface) || q.lost || q.recording || q.count ||
        (q.chain && !drained(*q.chain)))
        return false;
    Cursor v = {};
    if (!cursor(q, v)) {
        lost(q);
        return false;
    }
    // Do not erase the serial or program. Context teardown is a separate
    // operation requiring hardware idleness and revocation of the amble.
    if (q.chain)
        q.lastSignal = q.chain->serial;
    q.signalIrq = false;
    q.surface = false;
    q.chain = nullptr;
    return true;
}
} // namespace zorn::pm4
