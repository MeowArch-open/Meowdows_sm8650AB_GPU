#pragma once
// Included inside namespace zorn. Count successful VidMm maps only. Private
// scan pages are above the client range and never contribute to these totals.
constexpr U umaClientPages=segmentPages-2*4500;
struct UmaCounters {
    Page added, removed, upperAdded, upperRemoved, peak, peakUpper;
};
struct UmaUsage {
    UmaCounters stats;
    U generation;
    // One writer under Adapter::lock. Readers only take diagnostic snapshots.
    void track(U first,U pages,bool map) {
        if(first>=umaClientPages)return;
        U end=first+pages;
        if(end>umaClientPages)end=umaClientPages;
        constexpr U split=1u<<18;
        U start=first>split?first:split;
        U upper=end>start?end-start:0;
        __atomic_fetch_add(&generation,1,__ATOMIC_ACQ_REL);
        auto &a=map?stats.added:stats.removed;
        auto &b=map?stats.upperAdded:stats.upperRemoved;
        __atomic_store_n(&a,a+(end-first),__ATOMIC_RELAXED);
        __atomic_store_n(&b,b+upper,__ATOMIC_RELAXED);
        if(map){
            Page live=stats.added-stats.removed;
            Page hi=stats.upperAdded-stats.upperRemoved;
            if(stats.peak<live)__atomic_store_n(&stats.peak,live,__ATOMIC_RELAXED);
            if(stats.peakUpper<hi)__atomic_store_n(&stats.peakUpper,hi,__ATOMIC_RELAXED);
        }
        __atomic_fetch_add(&generation,1,__ATOMIC_RELEASE);
    }
    bool sample(UmaCounters &v)const {
        U before=__atomic_load_n(&generation,__ATOMIC_ACQUIRE);
        if(before&1)return false;
        v={__atomic_load_n(&stats.added,__ATOMIC_RELAXED),__atomic_load_n(&stats.removed,__ATOMIC_RELAXED),
           __atomic_load_n(&stats.upperAdded,__ATOMIC_RELAXED),__atomic_load_n(&stats.upperRemoved,__ATOMIC_RELAXED),
           __atomic_load_n(&stats.peak,__ATOMIC_RELAXED),__atomic_load_n(&stats.peakUpper,__ATOMIC_RELAXED)};
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        return before==__atomic_load_n(&generation,__ATOMIC_RELAXED);
    }
};
static_assert(sizeof(UmaCounters)==48);
