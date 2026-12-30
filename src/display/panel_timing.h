#pragma once
namespace zorn::g274 {
// Counters are independent of DisplayIrq267. Arm observations belong to one
// adapter, with a single retry budget even across timeout recovery.
struct Panel {
    using U=unsigned;
    struct Report {
        U suspects,late,deferred,syncs,attempts,rearmed,confirmed,fallback;
        U firstAc,confirmAc,priorDpcs,afterDpcs,priorEnable,priorStatus,busy,failed;
    } log;
    // One split rearm per adapter. The ISR only reads masked while live is pinned.
    struct Gap {U attempts,masked,start,flags,end,stale,rearmed,confirmed,refused,checks;} gap;
    volatile LONG delivering;
    U active,lastFrame,eligible,probing,start;
    void clear(){active=eligible=probing=0;}
};
static_assert(sizeof(Panel::Report)==64);
}
