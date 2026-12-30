// Host-only CB0 page-table walker. Simulate a TLB acknowledgement, never DMA.
#include "../../src/aperture.h"
#include <cassert>
#include <cstdio>
#include <vector>
#include <memory>
using namespace zorn;
using R = PageResult;
constexpr Page firmware = 0xc0800000, tables = 0x880000000ull, dummy = 0x881000000ull;
struct Rig {
    Aperture s{};
    Ledger l{};
    Page root[512]{};
    Page leaf[tablePages * leafEntries]{};
#ifdef ZORN_WIDE_APERTURE
    Rig() { root[0] = (firmware + 137 * pageBytes) | 3; }
    static constexpr U slot = 2;
#else
    static constexpr U slot = firstBranch;
#endif
    bool owns = true;
    U syncs = 0, fail = 0, watch = 0, breaks = 0;
    static bool sync(void *p) {
        auto &r = *static_cast<Rig *>(p);
        if (r.watch && !r.leaf[r.watch])
            r.breaks++;
        return ++r.syncs != r.fail;
    }
    PageTables hw() {
        return {root,   leaf,
                tables, firmware,
                this,   [](void *p) {return static_cast<Rig*>(p)->owns; },
                sync,   [](void *, U page) {return page!=0xa8000; }};
    }
    Page walk(U va) {
#ifdef ZORN_WIDE_APERTURE
        assert(va >= window && root[va>>30] == ((tables+Page(branchCount+(va>>30)-2)*pageBytes)|3));
        Page link = leaf[segmentPages + ((va-window) >> 21)];
#else
        Page link = root[va >> 21];
#endif
        assert((link & 4095) == 3 && link >= tables && link < tables + branchCount * 4096);
        U index = U((link - tables) / 4096) * 512 + ((va >> 12) & 511);
        Page word = leaf[index];
        assert((word & 0xfff0000000000fffull) == 0x0060000000000f43ull);
        return (word & 0x0000fffffffff000ull) | (va & 4095);
    }
};
static void ranges() {
    auto storage = std::make_unique<Rig>();
    auto &r = *storage;
    auto &s = r.s;
    r.root[383] = 0x203;
    r.root[Rig::slot] = 7;
    assert(attach(s, r.hw(), r.l) == R::Invalid && !r.root[385]);
    r.root[Rig::slot] = 0;
    assert(attach(s, r.hw(), r.l) == R::Ok && r.root[383] == 0x203);
    Allocation a = {}, b = {}, neighbor = {};
    Fence next = 0;
    assert(describe(a, next, 1440, 3200, 5760, 87) && a.pages == 4500);
    assert(describe(b, next, 1024, 3, 4096, 87) && describe(neighbor, next, 1024, 1, 4096, 87));
    constexpr U offset = 3;
    std::vector<Page> data(a.pages + offset, 0);
    for (U i = 0; i < a.pages; i++)
        data[i + offset] = 0x890000 + (i * 17) % 4500;
    MapRange m = {1, 511, a.pages, offset, data.size() * 4096, 0, 0};
    auto submit = [&]() { return install(s, a, m, data.data(), U(data.size())); };
    assert(install(s, a, m, data.data(), a.pages) == R::Invalid);
    m.flags = 1;
    assert(submit() == R::Unsupported);
    m.flags = 0;
    Page save = data.back();
    auto syncs = r.syncs;
    for (Page bad : {Page(0), data[offset], firmware >> 12, tables >> 12, (tables >> 12) + tablePages - 1, Page(0xfc400), Page(0xa8000),
                     Page(0xb00000), ~Page(0)}) {
        data.back() = bad;
        assert(submit() == R::Invalid && r.syncs == syncs && !a.epoch && !s.livePages);
        for (U i = 0; i < segmentPages; i++)
            assert(!r.l.heads[i] && !r.l.pfns[i] && !r.leaf[i]);
    }
    data.back() = save;
    assert(submit() == R::Ok && s.livePages == 4500);
    U va = 0;
    assert(address(s, a, va) && va == window + (511 << 12));
    auto forged = a;
    assert(!address(s, forged, va) && remove(s, forged, 1, a.first, a.pages, dummy) == R::Invalid);
    for (U i = 0; i < 4500; i++)
        assert(r.walk(va + i * 4096 + 4095) == data[i + offset] * 4096 + 4095);
    // A collision in physical storage is illegal even for disjoint segment offsets.
    Page pages[] = {0x8a0000, 0x8b0000, 0x8c0000};
    MapRange tail = {1, segmentPages - 3, 3, 0, 12288, 0, 0};
    auto collide = tail;
    collide.first = 510;
    assert(install(s, b, collide, pages, 3) == R::Busy);
    assert(install(s, b, tail, data.data() + offset, 3) == R::Invalid);
    assert(install(s, b, tail, pages, 3) == R::Ok && r.walk(window + segmentPages * pageBytes - 1) == pages[2] * 4096 + 4095);
    Page near = 0x8d0000;
    assert(install(s, neighbor, {1, 510, 1, 0, 4096, 0, 0}, &near, 1) == R::Ok);
    auto saved = r.leaf[510];
    auto drop = [&](Page d) { return remove(s, a, 1, 511, 4500, d); };
    assert(drop(dummy + 1) == R::Invalid && drop(pages[1] * 4096) == R::Invalid);
    a.leased = true;
    assert(drop(dummy) == R::Busy);
    a.leased = false;
    r.watch = 511;
    assert(drop(dummy) == R::Ok && r.breaks == 1 && !address(s, a, va));
    for (U i = 0; i < 4500; i++)
        assert(r.walk(va + i * 4096) == dummy);
    assert(r.leaf[510] == saved && r.walk(window + segmentPages * pageBytes - pageBytes) == pages[2] * 4096);
    data.back() = dummy >> 12;
    assert(submit() == R::Invalid);
    data.back() = save;
    assert(submit() == R::Ok && a.epoch == 3 && r.breaks == 2);
    assert(detach(s) == R::Busy && drop(dummy) == R::Ok);
    assert(remove(s, b, 1, segmentPages - 3, 3, dummy) == R::Ok);
    assert(remove(s, neighbor, 1, 510, 1, dummy) == R::Ok);
    assert(detach(s) == R::Ok && r.root[383] == 0x203);
    assert(!r.root[Rig::slot]);
    assert(attach(s, r.hw(), r.l) == R::Ok && detach(s) == R::Ok);
    puts("PASS 4500 fragmented pages, nonzero MDL offset, boundaries, PFN rejection, dummy page, "
         "remap, neighbors, detach");
}
static void failures() {
    for (U step = 1; step <= 6; step++) {
        auto r = std::make_unique<Rig>();
        auto &s = r->s;
        r->fail = step;
        Allocation a = {};
        Fence next = 0;
        Page p = 0x8a0000;
        assert(describe(a, next, 1024, 1, 4096, 87));
        auto rc = attach(s, r->hw(), r->l);
        if (rc == R::Ok)
            rc = install(s, a, {1, 0, 1, 0, 4096, 0, 0}, &p, 1);
        if (rc == R::Ok)
            rc = remove(s, a, 1, 0, 1, dummy);
        if (rc == R::Ok)
            rc = detach(s);
        assert(rc == R::Lost && s.lost && s.attached && detach(s) == R::Lost);
        U va;
        assert(!address(s, a, va));
    }
    auto r = std::make_unique<Rig>();
    auto &s = r->s;
    assert(attach(s, r->hw(), r->l) == R::Ok);
    Allocation a = {};
    Fence next = 0;
    Page p = 0x8a0000;
    U va;
    assert(describe(a, next, 1024, 1, 4096, 87));
    assert(install(s, a, {1, 0, 1, 0, 4096, 0, 0}, &p, 1) == R::Ok);
    r->root[Rig::slot] = 0;
    assert(!address(s, a, va) && s.lost && detach(s) == R::Lost);
    puts("PASS quarantine on all 6 injected TLB acknowledgement failures and branch ownership loss");
}
#ifdef ZORN_WIDE_APERTURE
static void capacity() {
    auto r = std::make_unique<Rig>();
    auto &s = r->s;
    assert(attach(s, r->hw(), r->l) == R::Ok);
    Allocation pages[32]{};
    Fence id = 0;
    U first = 0;
    std::vector<Page> pfns(16384);
    for (auto &a : pages) {
        assert(describe(a, id, 4096, 4096, 16384, 87));
        for (U i = 0; i < a.pages; ++i)
            pfns[i] = 0x900000 + first + i;
        assert(install(s, a, {1, first, a.pages, 0, a.bytes, 0, 0}, pfns.data(), a.pages) == R::Ok);
        U gpu = 0;
        assert(address(s, a, gpu) && gpu == window + first * pageBytes);
        assert(r->walk(gpu) == pfns[0] * pageBytes);
        first += a.pages;
    }
    assert(s.livePages == 524288 && s.highWater == s.livePages);
    assert(!available(s, (tables >> 12) + branchCount));
    for (auto &a : pages)
        assert(remove(s, a, 1, a.first, a.pages, dummy) == R::Ok);
    assert(!s.livePages && s.highWater == 524288);
    assert(detach(s) == R::Ok && vacantParents(r->root));
    puts("PASS 2 GiB simultaneous synthetic residency, 32 x 64 MiB maps, all PFNs, release, L1 detach");
}
#endif
int main() {
#ifdef ZORN_WIDE_APERTURE
    capacity();
#endif
    ranges();
    failures();
}
