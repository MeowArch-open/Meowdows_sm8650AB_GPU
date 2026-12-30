#include "aperture.h"

namespace zorn {
namespace {
constexpr Page attributes = (3ull << 53) | 0xf43; // CB0 MAIR index 0, noncacheable, XN, GPU R/W
constexpr Page mask = pageBytes - 1;
Page pte(U pfn) {
    return (Page(pfn) << 12) | attributes;
}
Page branch(const PageTables &t, U i) {
    return (t.physical + Page(i) * pageBytes) | 3;
}
bool ram(Page pfn) {
    return pfn >= 0x80000 && pfn < 0xb00000 && !(pfn >= 0xfc400 && pfn < 0xfe800);
}
bool permitted(const PageTables &t, Page pfn) {
    if (!ram(pfn))
        return false;
    Page fw = t.firmware >> 12, pt = t.physical >> 12;
    return !(pfn >= fw && pfn < fw + 581) && !(pfn >= pt && pfn < pt + tablePages) &&
           t.allowed(t.context, U(pfn));
}
PageResult lost(Aperture &s, U site=__builtin_LINE()) {
    remember275(1,site);
    // No later call may recycle these tables after an uncertain invalidation.
    s.lost = true;
    return PageResult::Lost;
}
volatile Page *directory(const PageTables &t) {
#ifdef ZORN_WIDE_APERTURE
    return t.leaves + segmentPages; // two L2 pages following all L3 pages
#else
    return t.branch + firstBranch;
#endif
}
bool linkedRange(const Aperture &s, U first, U count) {
#ifdef ZORN_WIDE_APERTURE
    if (!parentValid(s.hw))
        return false;
#endif
    for (U i = first / leafEntries; i <= (first + count - 1) / leafEntries; i++)
        if (directory(s.hw)[i] != branch(s.hw, i))
            return false;
    return true;
}
bool links(const Aperture &s, U first, U count) {
    return s.hw.owned(s.hw.context) && linkedRange(s, first, count);
}
bool flush(Aperture &s) {
    return s.hw.sync(s.hw.context) && s.hw.owned(s.hw.context);
}
U bucket(U pfn) {
    return pfn & (segmentPages - 1);
}
bool present(const Ledger &l, U pfn) {
    for (U j = l.heads[bucket(pfn)]; j; j = l.next[j - 1])
        if (l.pfns[j - 1] == pfn)
            return true;
    return false;
}
void insert(Ledger &l, U slot, U pfn) {
    auto &head = l.heads[bucket(pfn)];
    l.pfns[slot] = pfn;
    l.next[slot] = head;
    head = slot + 1;
}
bool erase(Ledger &l, U slot) {
    U *link = &l.heads[bucket(l.pfns[slot])];
    while (*link != slot + 1) {
        if (!*link)
            return false;
        link = &l.next[*link - 1];
    }
    *link = l.next[slot];
    l.pfns[slot] = l.next[slot] = 0;
    return true;
}
bool clear(Aperture &s, U first, U count) {
    for (U i = 0; i < count; i++)
        s.hw.leaves[first + i] = 0;
    return flush(s);
}
} // namespace
#ifdef ZORN_WIDE_APERTURE
#include "../gpu267/domains.inc"
#include "../gpu267/window_reset.inc"
#endif
PageResult attach(Aperture &s, const PageTables &t, Ledger &l) {
    if (s.lost)
        return PageResult::Lost;
    if (s.attached || !t.branch || !t.leaves || !t.owned || !t.sync || !t.allowed ||
        ((t.physical | t.firmware) & mask) || t.firmware < 0xb8000000ull ||
        t.firmware > 0xd3a00000ull - 581 * pageBytes || !t.owned(t.context))
        return PageResult::Invalid;
    Page start = t.physical >> 12, fw = t.firmware >> 12;
#ifdef ZORN_WIDE_APERTURE
    if (t.branch[0] != ((t.firmware + 137 * pageBytes) | 3) || !vacantParents(t.branch))
        return PageResult::Invalid;
#endif
    for (U i = 0; i < tablePages; i++) {
        Page p = start + i;
        if (!ram(p) || (p >= fw && p < fw + 581))
            return PageResult::Invalid;
#ifndef ZORN_WIDE_APERTURE
        if (directory(t)[i])
            return PageResult::Invalid;
#endif
    }
    for (U i = 0; i < segmentPages; i++)
        if (l.owner[i] || l.heads[i] || l.next[i] || l.pfns[i])
            return PageResult::Invalid;
    s.hw = t;
    s.ledger = &l;
    s.attached = true;
    s.livePages = s.dummy = s.highWater = 0;
    for (U i = 0; i < segmentPages; i++)
        t.leaves[i] = 0;
#ifdef ZORN_WIDE_APERTURE
    // Initialize the entire private subtree before the first reachable link.
    for (U i = 0; i < branchCount; i++)
        directory(t)[i] = branch(t, i);
    if (!flush(s) || t.branch[0] != ((t.firmware + 137 * pageBytes) | 3) || !vacantParents(t.branch))
        return lost(s);
    linkWindow(t.branch,t.physical);
#else
    // Publish only completely initialized leaves.
    if (!flush(s))
        return lost(s);
    for (U i = 0; i < branchCount; i++)
        directory(t)[i] = branch(t, i);
#endif
    if (!flush(s) || !links(s, 0, segmentPages))
        return lost(s);
    return PageResult::Ok;
}
PageResult detach(Aperture &s) {
    if (s.lost)
        return PageResult::Lost;
    if (!s.attached)
        return PageResult::Invalid;
    if (s.livePages)
        return PageResult::Busy;
    if (!links(s, 0, segmentPages))
        return lost(s);
#ifdef ZORN_WIDE_APERTURE
    if(s.ledger->domains.active){
        // No client allocation or command arena survives stopMemory.
        auto rc=g267::grant(s,0,nullptr,0,true);
        if(rc!=PageResult::Ok)return rc;
    }
    if(s.ledger->domains.log.banks && !g267::selected(s))return lost(s);
    unlinkWindow(s.hw.branch);
    if (!flush(s) || !vacantParents(s.hw.branch) || s.hw.branch[0] != ((s.hw.firmware + 137 * pageBytes) | 3))
        return lost(s);
#else
    for (U i = 0; i < branchCount; i++)
        directory(s.hw)[i] = 0;
    if (!flush(s))
        return lost(s);
    for (U i = 0; i < branchCount; i++)
        if (directory(s.hw)[i])
            return lost(s);
#endif
    s.attached = false;
    s.ledger = nullptr;
    s.hw = {};
    return PageResult::Ok;
}
PageResult install(Aperture &s, Allocation &a, const MapRange &r, const Page *pfns, U entries) {
    if (s.lost)
        return PageResult::Lost;
    if(s.withdrawn)return PageResult::Busy;
    if (!s.attached || !pfns || !validRange(a, r) || r.mdlOffset > entries ||
        r.count > entries - r.mdlOffset)
        return PageResult::Invalid;
    // No verified I/O-coherent path yet. Never silently degrade a coherent request.
    if (r.flags)
        return PageResult::Unsupported;
    const U first = U(r.first), count = U(r.count);
    if (!links(s, first, count))
        return lost(s);
    auto &l = *s.ledger;
    bool replace = false;
    for (U i = 0; i < count; i++) {
        U k = first + i;
        if (l.pfns[k])
            return PageResult::Busy;
        Page old = s.hw.leaves[k];
        if (old) {
            if (!s.dummy || old != pte(s.dummy))
                return lost(s);
            replace = true;
        }
    }
    // Validate and reserve before the first hardware write. Snapshot each
    // borrowed PFN once, including when the MDL starts partway through a list.
    for (U i = 0; i < count; i++) {
        Page p = pfns[r.mdlOffset + i];
        if (!permitted(s.hw, p) || p == s.dummy || present(l, U(p))
#ifdef ZORN_WIDE_APERTURE
            || l.domains.ownsPFN(p)
#endif
        ) {
            while (i)
                if (!erase(l, first + --i))
                    return lost(s);
            return PageResult::Invalid;
        }
        insert(l, first + i, U(p));
    }
#ifdef ZORN_WIDE_APERTURE
    if(l.domains.log.banks){
        if(!g267::prepareGrant(s,first,count))return g267::quarantine(s);
    }else
#endif
    {
    if (replace && !clear(s, first, count))
        return lost(s);
    for (U i = first; i < first + count; i++)
        s.hw.leaves[i] = pte(l.pfns[i]);
    if (!flush(s))
        return lost(s);
    for (U i = first; i < first + count; i++)
        if (s.hw.leaves[i] != pte(l.pfns[i]))
            return lost(s);
    }
    if (!mapped(a, r))
        return lost(s);
    l.owner[first] = &a;
#ifdef ZORN_WIDE_APERTURE
    l.usage.track(first,count,true);
#endif
    s.livePages += count;
    if (s.livePages > s.highWater)
        s.highWater = s.livePages;
    return PageResult::Ok;
}
PageResult remove(Aperture &s, Allocation &a, U segment, Page first, Page count,
                  Page dummyAddress) {
    if (s.lost)
        return PageResult::Lost;
    if (!s.attached || !a.id || !(a.epoch & 1) || segment != 1 || first != a.first ||
        count != a.pages || first >= segmentPages || !count || count > segmentPages - first ||
        (dummyAddress & mask) || !permitted(s.hw, dummyAddress >> 12))
        return PageResult::Invalid;
    if (s.ledger->owner[first] != &a)
        return PageResult::Invalid;
    if (a.leased)
        return PageResult::Busy;
    U dummy = U(dummyAddress >> 12);
    auto &l = *s.ledger;
#ifdef ZORN_WIDE_APERTURE
    if(l.domains.ownsPFN(dummy))return PageResult::Invalid;
#endif
    if (present(l, dummy))
        return PageResult::Invalid;
    if (s.dummy && s.dummy != dummy)
        return PageResult::Unsupported;
    if(s.livePages<count || (!s.withdrawn && !links(s,U(first),U(count))))return lost(s);
#ifdef ZORN_WIDE_APERTURE
    if(s.withdrawn){
        if(!g267::removeOffline(s,a,dummy))return g267::quarantine(s);
    }else if(l.domains.log.banks){
        if(!g267::eraseGrants(s,a,dummy))return g267::quarantine(s);
    }else
#endif
    {
    U end = U(first + count);
    for (U i = a.first; i < end; i++)
        if (!l.pfns[i] || s.hw.leaves[i] != pte(l.pfns[i]))
            return lost(s);
    // Break before make. The OS requires valid read/write access to DummyPage.
    if (!clear(s, a.first, a.pages))
        return lost(s);
    for (U i = a.first; i < end; i++)
        s.hw.leaves[i] = pte(dummy);
    if (!flush(s))
        return lost(s);
    for (U i = a.first; i < end; i++)
        if (s.hw.leaves[i] != pte(dummy))
            return lost(s);
    }
    for (U i = a.first; i < first+count; i++)
        if (!erase(l, i))
            return lost(s);
    l.owner[first] = nullptr;
#ifdef ZORN_WIDE_APERTURE
    l.usage.track(a.first,a.pages,false);
#endif
    s.livePages -= a.pages;
    s.dummy = dummy;
    if (!unmapped(a, segment, first, count))
        return lost(s);
    return PageResult::Ok;
}
bool available(const Aperture &s, Page pfn) {
    return s.attached && !s.lost && permitted(s.hw, pfn) && pfn != s.dummy &&
#ifdef ZORN_WIDE_APERTURE
           !s.ledger->domains.ownsPFN(pfn) &&
#endif
           !present(*s.ledger, U(pfn));
}
bool current(Aperture &s, const Bound &group, const U (&gpu)[images],
             const Fence (&generation)[images]) {
    if (s.lost || !s.attached || !group.chain || !group.chain->bound || !s.hw.owned(s.hw.context))
        return false;
    for (U i = 0; i < images; i++) {
        auto a = group.storage[i];
        if (!a || !a->id || !a->leased || a->epoch != generation[i] || !(a->epoch & 1) ||
            a->coherent || !a->pages || a->first >= segmentPages ||
            a->pages > segmentPages - a->first || s.ledger->owner[a->first] != a ||
            gpu[i] != window + a->first * pageBytes)
            return false;
        if (!linkedRange(s, a->first, a->pages)) {
            lost(s);
            return false;
        }
    }
    return true;
}
bool linkedInput(Aperture &s, const Allocation &a, U gpu) {
    if (!s.attached || s.lost || !a.leased || !a.pages || a.first >= segmentPages ||
        a.pages > segmentPages - a.first || s.ledger->owner[a.first] != &a ||
        gpu != window + a.first * pageBytes)
        return false;
    if (!linkedRange(s, a.first, a.pages)) {
        lost(s);
        return false;
    }
    return true;
}
bool mappedAddress(Aperture &s, const Allocation &a, U &gpu) {
    if (s.withdrawn || s.lost || !s.attached || !a.id || !(a.epoch & 1) || a.coherent || !a.pages ||
        a.first >= segmentPages || a.pages > segmentPages - a.first ||
        s.ledger->owner[a.first] != &a)
        return false;
    if (!linkedRange(s, a.first, a.pages)) {
        lost(s);
        return false;
    }
    gpu = window + a.first * pageBytes;
    return true;
}
bool address(Aperture &s, const Allocation &a, U &gpu) {
    U va;
    if (!mappedAddress(s, a, va))
        return false;
    if (!s.hw.owned(s.hw.context)) {
        lost(s);
        return false;
    }
    gpu = va;
    return true;
}
} // namespace zorn
