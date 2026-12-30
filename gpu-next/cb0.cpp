#include "cb0.h"

namespace zorn::wd {
namespace {
constexpr U bytes = tablePages * pageBytes;
// Page operations are serialized with queue publication by the adapter lock.
// Never cache a previous ownership result across mappings or TLB invalidations.
bool active(const Hardware &h) {
    const auto &e=h.engine;
    const auto pa=h.ttbr;
    auto read = [&](U offset) { return READ_REGISTER_ULONG(e.cb0 + offset / 4); };
    return pa && read(0x20) == U(pa) && read(0x24) == U(pa>>32) &&
           !(read(0x58) & ~0x600U) &&
           e.root[128] == ((Page(e.firmware) + 138 * pageBytes) | 3) &&
           e.root[136] == ((Page(e.firmware) + 193 * pageBytes) | 3);
}
bool bank(void *context) {
    auto &e = static_cast<Hardware *>(context)->engine;
    auto read = [&](U offset) { return READ_REGISTER_ULONG(e.cb0 + offset / 4); };
    return active(*static_cast<Hardware *>(context)) && (read(0) & 0x1f1) == (0x1127 & 0x1f1) &&
           (read(0x30) & 0x80ffbf) == (0x803520 & 0x80ffbf) &&
           (read(0x38) & 0xffffff) == 0x04ff44;
}
bool synchronize(void *context) {
    auto &e = static_cast<Hardware *>(context)->engine;
    auto cb = e.cb0;
    // flush checks the complete bank after the acknowledgement. Check the
    // live translation base and fault state again immediately before TLBI.
    if (!active(*static_cast<Hardware *>(context)))
        return false;
    KeMemoryBarrier();
    WRITE_REGISTER_ULONG(cb + 0x610 / 4, 0);
    WRITE_REGISTER_ULONG(cb + 0x7f0 / 4, 0);
    for (U i = 0; i < 500; i++) {
        if (!(READ_REGISTER_ULONG(cb + 0x7f4 / 4) & 1)) {
            KeMemoryBarrier();
            return true;
        }
        KeStallExecutionProcessor(2);
    }
    // The last two microseconds were previously unobserved. No second
    // invalidation, write or grace interval. Verify CB0 before accepting.
    if(!bank(context) || (READ_REGISTER_ULONG(cb+0x7f4/4)&1))return false;
    KeMemoryBarrier();
    return bank(context);
}
#ifdef ZORN_WIDE_APERTURE
#include "../gpu267/roots.inc"
#endif
bool allowed(void *context, U pfn) {
    auto &h = *static_cast<Hardware *>(context);
    if ((pfn >= h.commandFirst && pfn - h.commandFirst < h.commandPages) ||
        h.engine.privatePage(h.engine.owner, pfn))
        return false;
    Page pa = Page(pfn) << 12;
    for (auto r = h.ram; r->NumberOfBytes.QuadPart > 0; r++) {
        Page base = Page(r->BaseAddress.QuadPart), len = Page(r->NumberOfBytes.QuadPart);
        if (pa >= base && len >= pageBytes && pa - base <= len - pageBytes)
            return true;
    }
    return false;
}
void dispose(Hardware &h) {
#ifdef ZORN_WIDE_APERTURE
    if(h.ledger){
        auto &d=h.ledger->domains;
        for(U i=1;i<d.log.banks;++i)
            MmFreeContiguousMemorySpecifyCache(const_cast<Page *>(d.bank[i].leaves),bytes+pageBytes,MmNonCached);
    }
#endif
    if (h.leaves)
        MmFreeContiguousMemorySpecifyCache(h.leaves, bytes, MmNonCached);
    if (h.ledger)
        ExFreePoolWithTag(h.ledger, 'tPzZ');
    if (h.ram)
        ExFreePool(h.ram);
    h = {};
}
} // namespace
void segment(DXGK_SEGMENTDESCRIPTOR4 &s) {
    s = {};
    s.Flags.Aperture = 1;
    s.BaseAddress.QuadPart = window;
    s.Size = s.CommitLimit = segmentPages * pageBytes;
}
PageResult startMemory(Adapter &a, Hardware &h, const Engine &e) {
    if (h.adapter || a.space.attached || a.space.lost || !e.owns || !e.idle || !e.privatePage ||
        !e.root || !e.cb0 || !e.owns(e.owner) || !e.idle(e.owner))
        return PageResult::Invalid;
    h.adapter = &a;
    h.engine = e;
    h.ttbr=Page(e.firmware)+136*pageBytes;
    if (!bank(&h)) {
        dispose(h);
        return PageResult::Invalid;
    }
    h.ram = MmGetPhysicalMemoryRangesEx2(nullptr, 0);
    h.ledger = static_cast<Ledger *>(ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(Ledger), 'tPzZ'));
    PHYSICAL_ADDRESS lo = {}, hi = {}, boundary = {};
    lo.QuadPart = 0x80000000ull;
    hi.QuadPart = 0xaffffffffull;
    h.leaves = static_cast<Page *>(
        MmAllocateContiguousMemorySpecifyCache(bytes, lo, hi, boundary, MmNonCached));
    if (!h.ram || !h.ledger || !h.leaves) {
        dispose(h);
        return PageResult::Invalid;
    }
    Page physical = Page(MmGetPhysicalAddress(h.leaves).QuadPart);
    auto directory = e.root;
#ifdef ZORN_WIDE_APERTURE
    // MEM maps the two consecutive firmware pages starting at TTBR0.
    directory -= leafEntries;
#endif
    PageTables t = {directory, h.leaves, physical, e.firmware, &h, bank, synchronize, allowed};
    if (!e.owns(e.owner)) {
        dispose(h);
        return PageResult::Invalid;
    }
    auto status = attach(a.space, t, *h.ledger);
    // A failed shootdown may still leave the table pages reachable.
    if (status != PageResult::Ok && status != PageResult::Lost)
        dispose(h);
    return status;
}
#ifdef ZORN_WIDE_APERTURE
bool isolateMemory(Hardware &h){
    if(!h.adapter || !h.ledger || h.commandPages || !bank(&h) ||
       !h.engine.idle(h.engine.owner))return false;
    auto &s=h.adapter->space;
    if(s.ledger!=h.ledger || s.livePages || h.ledger->domains.log.banks)return false;
    PHYSICAL_ADDRESS lo{},hi{},boundary{};
    auto &d=s.ledger->domains;
    d.idle=idleRoot;d.exchange=writeRoot;d.check=expectedRoot;
    lo.QuadPart=0x80000000ull;hi.QuadPart=0xaffffffffull;
    for(U j=1;j<g267::Domains::capacity;++j){
        auto p=static_cast<Page *>(MmAllocateContiguousMemorySpecifyCache(bytes+pageBytes,lo,hi,boundary,MmNonCached));
        if(!p)break;
        if(!g267::addDomain(s,p,Page(MmGetPhysicalAddress(p).QuadPart))){
            MmFreeContiguousMemorySpecifyCache(p,bytes+pageBytes,MmNonCached);
            return false;
        }
    }
    return h.ledger->domains.log.banks>=2;
}
#endif
PageResult stopMemory(Hardware &h) {
    if (!h.adapter)
        return PageResult::Invalid;
    if (h.adapter->space.lost)
        return PageResult::Lost;
    if (h.commandPages || !h.engine.owns(h.engine.owner) || !bank(&h) ||
        !h.engine.idle(h.engine.owner))
        return PageResult::Busy;
    auto status = detach(h.adapter->space);
    if (status == PageResult::Ok)
        dispose(h);
    return status;
}
} // namespace zorn::wd
