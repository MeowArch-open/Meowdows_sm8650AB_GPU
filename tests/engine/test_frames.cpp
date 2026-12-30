#include "../../src/backing.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <random>

using namespace zorn;

static void protocol() {
    Chain c = {};
    assert(!init(c, 0, 1) && !init(c, ~0u, 1) && !init(c, 8192, 8192));
    assert(init(c, 1440, 3200) && drained(c));
    Edit full = {Kind::Fill, {0, 0, 1440, 3200}, 0, 0, 0xff006699};
    Edit small = {Kind::Over, {20, 10, 30, 40}, 31, 33, 0};
    assert(!prepare(c, 0, &small, 1) && !prepare(c, 3, &full, 1));
    auto p = prepare(c, 0, &full, 1);
    assert(p && p->count == 1 && !p->after && !p->repairs && !drained(c));
    Fence stale = p->signal;
    assert(!prepare(c, 1, &full, 1) && !accept(c, stale + 1));
    assert(!cancel(c, stale + 1) && cancel(c, stale) && drained(c));
    assert(!prepare(c, 0, &small, 1));
    p = prepare(c, 0, &full, 1);
    Fence first = p->signal;
    assert(!accept(c, stale) && accept(c, first) && !completed(c, stale));
    assert(!release(c, 0, first) && !prepare(c, 0, &full, 1));
    p = prepare(c, 1, &small, 1);
    assert(p && p->after == first && p->repairs == 1 && p->ops[0].src == 0);
    Fence second = p->signal;
    assert(accept(c, second) && !completed(c, second + 1));
    assert(completed(c, first) && !release(c, 0, second) && release(c, 0, first));
    // Display no longer reads buffer 0 but the second GPU batch still does.
    assert(!prepare(c, 0, &full, 1));
    auto ordered = prepare(c, 0, &small, 1, PriorRead::Barrier);
    assert(ordered && ordered->waitReader == second && cancel(c, ordered->signal));
    assert(!prepare(c, 1, &full, 1, PriorRead::Barrier));
    assert(completed(c, second) && !completed(c, first) && !prepare(c, 1, &full, 1));
    p = prepare(c, 0, &small, 1);
    assert(p && p->repairs == 1 && p->ops[0].to.w == 30);
    Fence third = p->signal;
    assert(accept(c, third) && release(c, 1, second) && completed(c, third));
    assert(!release(c, 0, first) && release(c, 0, third) && drained(c));
    for (U source = 0; source < 2; source++) {
        Edit bad = {Kind::Scroll, {2, 2, 3, 4}, 3, 4, 0};
        if (source)
            bad.sx = ~0u;
        else
            bad.to.w = ~0u;
        assert(!prepare(c, 0, &bad, 1) && drained(c) && c.issued == third);
    }
    Edit injected = {Kind::Copy, small.to, 0, 0, 0};
    assert(!prepare(c, 1, &injected, 1) && !prepare(c, 1, &small, maxEdits + 1));
    c.serial = ~Fence(0);
    assert(!prepare(c, 1, &full, 1));
    quarantine(c);
    assert(!drained(c) && !completed(c, third) && !prepare(c, 1, &full, 1));
    puts("PASS cancellation, stale completion, display hold, later readers, bounds, wrap and "
         "quarantine");
}
static void randomized() {
    constexpr U w = 107, h = 61;
    Chain c = {};
    assert(init(c, w, h));
    U expected[h][w] = {}, back[images][h][w] = {};
    std::mt19937 rng(750);
    for (U frame = 1; frame <= 10000; frame++) {
        U dst = rng() % slots;
        Edit edits[maxEdits] = {};
        U n = 1 + rng() % maxEdits;
        for (U i = 0; i < n; i++) {
            auto &e = edits[i];
            U x = rng() % w, y = rng() % h;
            e.kind = rng() % 3 ? Kind::Fill : Kind::Scroll;
            e.to = {x, y, U(1 + rng() % std::min(9u, w - x)), U(1 + rng() % std::min(7u, h - y))};
            e.rgba = frame * maxEdits + i;
            e.sx = rng() % (1 + w - e.to.w);
            e.sy = rng() % (1 + h - e.to.h);
        }
        if (frame == 1 || frame % 191 == 0)
            edits[0] = {Kind::Fill, {0, 0, w, h}, 0, 0, frame};
        auto p = prepare(c, dst, edits, n);
        assert(p && p->count <= maxOps);
        for (U i = 0; i < n; i++) {
            auto e = edits[i];
            U tmp[7][9];
            if (e.kind == Kind::Scroll)
                for (U y = 0; y < e.to.h; y++)
                    for (U x = 0; x < e.to.w; x++)
                        tmp[y][x] = expected[e.sy + y][e.sx + x];
            for (U y = 0; y < e.to.h; y++)
                for (U x = 0; x < e.to.w; x++)
                    expected[e.to.y + y][e.to.x + x] = e.kind == Kind::Fill ? e.rgba : tmp[y][x];
        }
        for (U i = 0; i < p->count; i++) {
            auto o = p->ops[i];
            assert(o.kind == Kind::Fill || (o.kind == Kind::Copy && o.src != o.dst));
            for (U y = 0; y < o.to.h; y++)
                for (U x = 0; x < o.to.w; x++)
                    back[o.dst][o.to.y + y][o.to.x + x] =
                        o.kind == Kind::Fill ? o.rgba : back[o.src][o.sy + y][o.sx + x];
        }
        for (U y = 0; y < h; y++)
            for (U x = 0; x < w; x++)
                assert(back[dst][y][x] == expected[y][x]);
        Fence f = p->signal;
        assert(accept(c, f) && completed(c, f) && release(c, dst, f));
    }
    puts("PASS 10000 randomized complete-frame comparisons including bounded damage overflow");
}

static void bindings() {
    Allocation objects[images] = {};
    View views[images] = {};
    Fence next = 0;
    int app = 1, dwm = 2;
    Chain c = {};
    assert(init(c, 1440, 3200));
    auto &first = objects[0];
    assert(!describe(first, next, 1440, 3200, 5764, 87));
    assert(!describe(first, next, 1440, 3200, 5760, 28));
    for (U i = 0; i < images; i++) {
        auto &a = objects[i];
        assert(describe(a, next, c.width, c.height, 5760, 87) && a.pages == 4500);
        MapRange r = {1, i * 5000, 4500, 3, 4503ull * 4096, 0, 1};
        auto bad = r;
        bad.first = ~Fence(0);
        assert(!validRange(a, bad));
        bad = r;
        bad.first = 65536 - 4499;
        assert(!validRange(a, bad));
        bad = r;
        bad.mdlOffset = ~Fence(0);
        assert(!validRange(a, bad));
        bad = r;
        bad.mdlBytes--;
        assert(!validRange(a, bad));
        bad = r;
        bad.byteOffset = 1;
        assert(!validRange(a, bad));
        bad = r;
        bad.count--;
        assert(!validRange(a, bad));
        bad = r;
        bad.flags = 2;
        assert(!validRange(a, bad));
        assert(mapped(a, r) && !mapped(a, r));
        views[i] = openView(a, &dwm, i == layer);
    }
    auto alias = openView(objects[layer], &app, false);
    assert(alias.id == views[layer].id && alias.epoch == views[layer].epoch);
    Bound b = {};
    auto original = views[0];
    views[0] = alias;
    assert(!bind(b, c, &dwm, views));
    views[0] = views[1];
    assert(!bind(b, c, &dwm, views));
    views[0] = openView(first, &dwm, true);
    assert(!bind(b, c, &dwm, views));
    views[0] = original;
    assert(!unmapped(first, 1, 0, 4499) && unmapped(first, 1, 0, 4500));
    MapRange r = {1, 0, 4500, 0, 4500ull * 4096, 0, 0};
    assert(mapped(first, r));
    assert(!bind(b, c, &dwm, views)); // Same device, id, offset and dimensions, stale residency.
    views[0] = openView(first, &dwm, false);
    assert(bind(b, c, &dwm, views) && !unmapped(first, 1, 0, 4500));
    assert(!init(c, 1440, 3200));
    Bound second = {};
    assert(!bind(second, c, &dwm, views));
    Edit e = {Kind::Fill, {0, 0, c.width, c.height}, 0, 0, 0xff000000};
    auto p = prepare(c, 0, &e, 1);
    assert(p && !unbind(b));
    assert(accept(c, p->signal) && !unbind(b) && completed(c, p->signal) && !unbind(b));
    assert(release(c, 0, p->signal) && unbind(b) && unmapped(first, 1, 0, 4500));
    assert(!bind(second, c, &dwm, views));
    assert(!prepare(c, 0, &e, 1));
    // A final partial page must also be wholly covered by the mapping.
    Allocation odd = {};
    assert(describe(odd, next, 193, 127, 772, 87));
    MapRange tail = {1, 65536 - odd.pages, odd.pages, 0, odd.bytes, 0, 0};
    assert(!validRange(odd, tail));
    tail.mdlBytes = odd.pages * 4096;
    assert(validRange(odd, tail));
    puts("PASS allocation alias, read-only, stale epoch, segment and MDL bounds, scanout lifetime");
}

int main() {
    protocol();
    randomized();
    bindings();
}
