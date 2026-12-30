#include "../../src/submit.h"
#include "../../src/aperture.h"
#include <cassert>
#include <cstdio>
#include <memory>
#include <algorithm>
#include <vector>

using namespace zorn;
using namespace zorn::pm4;
struct Rig {
    Chain chain{};
    U va[images]{};
    U ring[ringWords]{};
    U mem[arenaBytes / 4]{};
    Program program{};
    Queue q{};
    Cursor cursor{ringWords - step, ringWords - step};
    U snapshots = 0;
    bool live = true, failKick = false;
    Rig() {
        for (U i = 0; i < images; i++)
            va[i] = window + i * planeBytes;
        assert(init(chain, 1440, 3200));
        chain.bound = true;
        assert(initialize(program, mem, 1440, 3200));
        Io io = {this, ring,
                 [](void *p, Cursor &v) {
                     auto r = static_cast<Rig *>(p);
                     ++r->snapshots;
                     v = r->cursor;
                     return r->live;
                 },
                 []() {},
                 [](void *p, U from, U to) {
                     auto r = static_cast<Rig *>(p);
                     assert(from == r->cursor.write);
                     r->cursor.write = to;
                     return !r->failKick;
                 }};
        assert(start(q, chain, va, program, io, 100));
    }
    Result post(U dst, U tick, bool full) {
        Edit edits[] = {
            {Kind::Fill, full ? Rect{0, 0, 1440, 3200} : Rect{4, 1, 3, 7}, 0, 0, 0xff111111 + tick},
            {Kind::Over, {1, 7, 102, 505}, 7, 2, 0},
            {Kind::Scroll, {6, 3, 111, 500}, 1, 1, 0}};
        return push(q, dst, edits, 3, tick);
    }
    void write(U slot, U which = 7) {
        auto f = q.active[slot];
        auto packet = ring + ((f.goal - step) & mask);
        assert(packet[3] == base + slotBase(slot) + primary && packet[5] == f.words);
        for (U i = 0; i < 3; i++)
            if (which & (1u << i)) {
                U address = packet[17 + i * 5], tag = packet[19 + i * 5];
                assert(tag == f.tag && address >= base + milestones && address < base + arenaBytes);
                mem[(address - base) / 4] = tag;
            }
    }
};
static void cycling() {
    auto r = std::make_unique<Rig>();
    auto &q = r->q;
    auto &c = r->chain;
    std::vector<U> snapshot[slots];
    U tick = 0;
    for (U i = 0; i < 1026; i += 3) {
        U order[] = {i % 2 ? 1u : 0u, i % 2 ? 0u : 2u, i % 2 ? 2u : 1u};
        for (U j = 0; j < 3; j++) {
            assert(r->post(order[j], ++tick, i + j == 0) == Result::Ready);
            auto data = r->mem + slotBase(j) / 4;
            snapshot[j].assign(data, data + stride / 4);
            for (U k = 0; k < j; k++)
                assert(
                    std::equal(snapshot[k].begin(), snapshot[k].end(), r->mem + slotBase(k) / 4));
        }
        auto &f = q.active;
        assert(q.count == slots && r->post(1, tick, false) == Result::Busy);
        assert(f[0].signal == i + 1 && f[1].signal == i + 2 && f[2].signal == i + 3);
        r->write(2);
        r->write(1);
        r->write(0, 1);
        assert(retire(q, tick) == Result::Pending && c.complete == i);
        r->cursor.read = f[0].goal;
        r->write(0, 2);
        assert(retire(q, tick) == Result::Pending && c.complete == i);
        r->write(0, 4);
        assert(retire(q, tick) == Result::Pending && c.complete == i + 1 && q.count == 2);
        assert(!release(c, order[1], i + 2));
        assert(r->post(order[0], tick, false) == Result::Busy);
        r->cursor.read = f[2].goal;
        assert(retire(q, tick) == Result::Ready && c.complete == i + 3 && q.count == 0);
        assert(!shutdown(q));
        for (U j = 0; j < 3; j++)
            assert(release(c, order[j], i + j + 1));
    }
    assert(shutdown(q) && !q.lost);
    puts("PASS 1026 ordered submissions, three independent slots, five ring wraps, partial and "
         "out-of-order stamps, display holds");
}
static void errors() {
    for (U step = 0; step < 6; step++) {
        auto r = std::make_unique<Rig>();
        auto &q = r->q;
        if (step == 0)
            r->failKick = true;
        auto v = r->post(1, 1, true);
        if (step) {
            assert(v == Result::Ready);
            switch (step) {
            case 1:
                r->cursor.read = r->cursor.write;
                break;
            case 2:
                r->mem[milestones / 4] = 99;
                break;
            case 3:
                r->live = false;
                break;
            case 4:
                r->cursor.write = 64;
                break;
            case 5:
                r->write(0);
                break;
            }
            v = retire(q, 101);
        }
        assert(v == Result::Lost && q.lost && r->chain.poisoned && !shutdown(q));
        assert(r->post(1, 102, true) == Result::Lost && !r->chain.complete);
    }
    puts("PASS quarantine on doorbell failure, timeout, stale stamp, ownership loss, foreign WPTR "
         "and "
         "stalled RPTR");
}
static void capacity() {
    auto r = std::make_unique<Rig>();
    auto &p = r->program;
    auto &va = r->va;
    Batch batch = {};
    batch.count = maxOps;
    for (U i = 0; i < maxDamage; i++)
        batch.ops[i] = {Kind::Copy, 0, 1, {i, i, 1, 1}, i, i, 0};
    for (U i = maxDamage; i < maxOps; i += 2) {
        batch.ops[i] = {Kind::Copy, scratch, 0, {0, 0, 644, 700}, 10, 20, 0};
        batch.ops[i + 1] = {Kind::Copy, 0, scratch, {11, 22, 644, 700}, 0, 0, 0};
    }
    assert(encode(p, 2, va, batch) == maxOps * 272);
    // Maximum IB and state sizes including the final record in the last slot.
    for (auto &op : batch.ops)
        op = {Kind::Over, 0, layer, {0, 0, 1440, 3200}, 0, 0, 0};
    assert(encode(p, 2, va, batch) == maxOps * 312);
    auto before = std::vector<U>(r->mem, r->mem + arenaBytes / 4);
    for (U i = milestones / 4; i < arenaBytes / 4; i++)
        assert(!before[i]);
    auto &last = batch.ops[maxOps - 1];
    last.sx = 1;
    assert(!encode(p, 2, va, batch));
    last.sx = 0;
    last.dst = layer;
    assert(!encode(p, 2, va, batch));
    last.dst = 0;
    va[layer] = va[0] + 4096;
    assert(!encode(p, 2, va, batch));
    va[layer] = window - 4096;
    assert(!encode(p, 2, va, batch));
    va[layer] = window + layer * planeBytes;
    batch.count++;
    assert(!encode(p, 2, va, batch));
    assert(std::equal(before.begin(), before.end(), r->mem));
    puts("PASS 80 operations, last slot and maximum IB, bad source/target, alias and out-of-window "
         "rejection");
}
static void streaming() {
    auto r = std::make_unique<Rig>();
    auto &q = r->q;
    for (U i = 0; i < slots; i++)
        assert(r->post(i, i, !i) == Result::Ready);
    r->write(0);
    r->cursor.read = q.active[0].goal;
    assert(retire(q, 4) == Result::Pending && q.count == 2);
    assert(release(r->chain, 0, 1));
    assert(r->post(0, 5, false) == Result::Ready && r->chain.pending.waitReader == 2);
    assert(q.active[0].tag == 4 && q.active[0].signal == 4);
    assert(!r->mem[milestones / 4] && !r->mem[milestones / 4 + 16] && !r->mem[milestones / 4 + 32]);
    r->write(1);
    r->write(2);
    r->cursor.read = q.write;
    assert(retire(q, 6) == Result::Pending && r->chain.complete == 3);
    r->mem[milestones / 4] = 1;
    assert(retire(q, 7) == Result::Lost && r->chain.complete == 3);
    r = std::make_unique<Rig>();
    assert(r->post(0, 1, true) == Result::Ready);
    r->cursor.read = 0;
    assert(retire(r->q, 2) == Result::Pending);
    r->cursor.read = ringWords - 1;
    assert(retire(r->q, 3) == Result::Lost);
    puts("PASS slot reuse with two pending frames, dependency, old tag and regressing RPTR "
         "rejection");
}
static void reconnect() {
    auto r = std::make_unique<Rig>();
    auto &q = r->q;
    for (U i = 0; i < 2; i++) {
        if (i) {
            r->chain = {};
            assert(init(r->chain, 1440, 3200));
            r->chain.bound = true;
            assert(start(q, r->chain, r->va, r->program, q.io, 100));
        }
        assert(r->post(0, i, true) == Result::Ready);
        r->write(q.head);
        r->cursor.read = q.write;
        assert(retire(q, i) == Result::Ready);
        if (i)
            assert(!release(r->chain, 0, 1));
        assert(release(r->chain, 0, i + 1));
        assert(shutdown(q));
    }
    puts("PASS stale display release rejected across queue reconnect");
}
static void recordings() {
    auto r = std::make_unique<Rig>();
    auto &q = r->q;
    assert(shutdown(q) && startSurfaces(q, r->program, q.io, 100));
    Fence signal = 77;
    Recording old{}, next{};
    U at = q.write;
    assert(beginRecording(q, 1, old) == Result::Ready);
    assert(!shutdown(q) && retire(q, 1) == Result::Busy);
    assert(beginRecording(q, 1, next) == Result::Busy);
    assert(commitRecording(q, old, 0, signal) == Result::Invalid);
    // Even with identical slot, tick, CPU pointer and GPU VA, a cancelled
    // reservation must neither publish nor cancel the replacement.
    assert(beginRecording(q, 1, next) == Result::Ready && next.id != old.id);
    assert(commitRecording(q, old, 1, signal) == Result::Invalid && q.recording);
    assert(commitRecording(q, next, next.room + 1, signal) == Result::Invalid);
    assert(beginRecording(q, 1, next) == Result::Ready);
    next.address += 4;
    assert(commitRecording(q, next, 1, signal) == Result::Invalid);
    assert(beginRecording(q, 1, next) == Result::Ready);
    next.cpu++;
    assert(commitRecording(q, next, 1, signal) == Result::Invalid);
    assert(signal == 77 && q.write == at && !q.count && !q.serial);
    assert(beginRecording(q, 1, next) == Result::Ready);
    next.cpu[0] = 0x70268000;
    assert(commitRecording(q, next, 1, signal) == Result::Ready && signal == 1);
    assert(commitRecording(q, next, 1, signal) == Result::Invalid);
    r->write(q.head);
    r->cursor.read = q.write;
    assert(retire(q, 2) == Result::Ready && shutdown(q));
    puts("PASS private IB reservation, stale token, invalid span, nested owner and replay");
}
static void polling() {
    for (int scenario = 0; scenario < 4; ++scenario) {
        auto r = std::make_unique<Rig>();
        auto &q = r->q;
        assert(shutdown(q) && startSurfaces(q, r->program, q.io, 10000));
        Recording rec{};
        Fence seq = 0;
        assert(beginRecording(q, 9800, rec) == Result::Ready);
        rec.cpu[0] = 0x70268000;
        assert(commitRecording(q, rec, 1, seq) == Result::Ready);
        auto reads = r->snapshots, write = q.write;
        assert(deferSurfacePoll(q, 9900) && q.lastTick == 9900);
        assert(!deferSurfacePoll(q, 9899) && !deferSurfacePoll(q, 10000));
        assert(!deferSurfacePoll(q, 19800) && !q.retired && q.count == 1);
        assert(reads == r->snapshots);
        if (scenario == 0) {
            assert(beginRecording(q, 9950, rec) == Result::Ready && rec.slot != q.head);
            assert(!deferSurfacePoll(q, 9950) && reads == r->snapshots);
            r->live = false;
            assert(commitRecording(q, rec, 1, seq) == Result::Lost);
            assert(q.write == write && q.count == 1 && !q.retired);
        } else if (scenario == 1) {
            r->write(q.head);
            assert(!deferSurfacePoll(q, 9950));
            assert(retire(q, 9950) == Result::Pending && !q.retired);
            r->cursor.read = write;
            assert(retire(q, 9960) == Result::Ready && q.retired == seq);
        } else if (scenario == 2) {
            r->write(q.head);
            q.active[q.head].tag++;
            assert(!deferSurfacePoll(q, 9960) && retire(q, 9960) == Result::Lost);
        } else {
            assert(retire(q, 19800) == Result::Lost);
        }
    }
    puts("PASS pending surface hint, monotonic clock, deadline, stale tags, cursor lag, ownership loss at commit");
}
int main() {
    polling();
    recordings();
    reconnect();
    capacity();
    cycling();
    streaming();
    errors();
}
