#pragma once
#include "backing.h"

namespace zorn {
// Segment offsets and CB0 virtual addresses occupy disjoint ranges.
// Boot diagnostics still use a 256 MiB slice of the firmware L2.
using Page = unsigned long long;
constexpr U pageBytes = 4096, leafEntries = 512;
#ifdef ZORN_WIDE_APERTURE
// 32-bit CB0 VA. L1[0] remains firmware-owned. Keep L1[1] empty so
// the 2 GiB segment offsets and their absolute addresses are disjoint.
// VidMm supplies and withdraws actual PFNs at map/unmap, never pre-pin a heap.
constexpr U segmentPages=1u<<19, branchCount=segmentPages/leafEntries, firstBranch=0;
constexpr U window=0x80000000u, tablePages=branchCount+2;
static_assert(branchCount==2*leafEntries && Page(window)+Page(segmentPages)*pageBytes==(1ull<<32));
#else
constexpr U segmentPages = 65536, branchCount = segmentPages / leafEntries;
constexpr U firstBranch = leafEntries - branchCount;
constexpr U window = firstBranch * (leafEntries * pageBytes);
static_assert(window == 0x30000000u);
constexpr U tablePages = branchCount;
#endif
// VidMm passes an address with a segment ID. Accept the two disjoint
// representations of our single aperture, never a PFN or an arbitrary VA.
// This only decodes the request. The owner and exact placement must agree.
constexpr bool segmentOffset(Page value, U &offset) {
    constexpr Page length = Page(segmentPages) * pageBytes;
    static_assert(window >= length && window + length <= 0x100000000ull);
    if (value >= window)
        value -= window;
    if (value >= length || value % pageBytes)
        return false;
    offset = U(value);
    return true;
}
struct PageTables {
    volatile Page *branch;   // CB0 L1 for wide, existing L2 for boot diagnostics
    volatile Page *leaves;   // contiguous uncached, owned by this backend
    Page physical, firmware; // byte addresses
    void *context;
    bool (*owned)(void *);
    bool (*sync)(void *); // full store barrier and acknowledged CB0 TLB sync
    // OS-granted physical RAM, excluding any additional adapter-owned storage.
    bool (*allowed)(void *, U pfn);
};
#ifdef ZORN_WIDE_APERTURE
// The last two pages are the two adjacent L2 directories. The caller
// serializes both stores, orders them with a full barrier and acknowledges
// a CB0 TLBI before allowing submission or recycling either half.
inline Page directoryPA(Page leaves,U half) {
    return (leaves + Page(branchCount+half)*pageBytes) | 3;
}
inline bool windowState(const volatile Page *root,Page leaves,bool linked) {
    return !root[1] && root[2]==(linked?directoryPA(leaves,0):0) &&
           root[3]==(linked?directoryPA(leaves,1):0);
}
inline void linkWindow(volatile Page *root,Page leaves) {
    root[2]=directoryPA(leaves,0);
    root[3]=directoryPA(leaves,1);
}
inline void unlinkWindow(volatile Page *root) {
    root[2]=0;
    root[3]=0;
}
inline bool vacantParents(const volatile Page *root) {
    return windowState(root,0,false);
}
inline bool parentValid(const PageTables &t) {
    return t.branch[0] == ((t.firmware + 137 * pageBytes) | 3) &&
           windowState(t.branch,t.physical,true);
}
#endif
enum class PageResult { Ok, Invalid, Busy, Unsupported, Lost };
#ifdef ZORN_WIDE_APERTURE
#include "../gpu267/domains.h"
#include "../gpu274/usage.h"
#endif
struct Ledger {
    // Index 0 in a bucket is the end. All other links are slot + 1.
    const Allocation *owner[segmentPages]; // Only the first page of a live mapping.
    U heads[segmentPages], next[segmentPages], pfns[segmentPages];
#ifdef ZORN_WIDE_APERTURE
    g267::Domains domains;
    UmaUsage usage;
#endif
};
// Single-adapter, first fault since device start. Host tools resolve
// module and call site against this build. Never changes paging results.
inline volatile U faultSite275;
inline void remember275(U module,U site){
    U expected=0;
    __atomic_compare_exchange_n(&faultSite275,&expected,(module<<12)|(site&4095u),false,
                                __ATOMIC_RELAXED,__ATOMIC_RELAXED);
}
struct Aperture {
    PageTables hw;
    Ledger *ledger;
    volatile U livePages;
    U dummy;
    bool attached, lost, withdrawn;
    volatile U highWater; // Includes private scans. Uses existing padding.
};
// Serialized access, also for submission and close. No borrowed MDL retained.
// Ledger and Aperture must start zeroed and stay alive until successful detach.
PageResult attach(Aperture &, const PageTables &, Ledger &);
PageResult detach(Aperture &);
PageResult install(Aperture &, Allocation &, const MapRange &, const Page *mdlPfns, U entries);
PageResult remove(Aperture &, Allocation &, U segment, Page first, Page count, Page dummyAddress);
// Called under the same lock before reserving any additional private pages.
bool available(const Aperture &, Page pfn);
// Single CB0 sample for a leased group under adapter serialization.
// Each member still has its epoch, VA, lease, owner and all L2 links checked.
bool current(Aperture &, const Bound &, const U (&gpu)[images], const Fence (&generation)[images]);
// After current() verified residency and CB0 ownership under the same lock.
bool linkedInput(Aperture &, const Allocation &, U gpu);
// Resolve a VidMm placement while holding the adapter lock. This alone
// never grants permission to write the ring or change a page table.
bool mappedAddress(Aperture &, const Allocation &, U &gpu);
bool address(Aperture &, const Allocation &, U &gpu);
#ifdef ZORN_WIDE_APERTURE
namespace g267 {
bool addDomain(Aperture &,volatile Page *,Page);
bool reapBanks(Aperture &);
bool withdrawWindow(Aperture &);
bool auditedWindow(const Aperture &,const Allocation *const *,U count,U pages);
bool restoreWindow(Aperture &);
PageResult grant(Aperture &,Fence,const Allocation *const *,U,bool,U=~0u);
}
#endif
} // namespace zorn
