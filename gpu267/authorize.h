#pragma once
// The caller holds the adapter lock and owns the only producer. Do not
// switch address spaces with an open recording or an incomplete DMA fence.
namespace zorn::wd {
inline pm4::Result authorize(Commands &c,Fence ns,const Allocation *const *allocations,U count,U writes=1,Fence tick=0){
    using R=pm4::Result;
    auto &s=c.hardware->adapter->space;
    auto &q=c.queue;
    if(!s.ledger || s.lost || !s.attached || q.lost)return R::Lost;
    auto &d=s.ledger->domains;
    if(d.log.banks<2 || d.log.banks>g267::Domains::capacity)return R::Lost;
    if(!q.surface || q.chain || q.recording || !q.io.snapshot || !q.io.barrier ||
       d.active>=d.log.banks || d.active>=g267::Domains::capacity)return R::Lost;
    bool idle=!q.count && q.lastSignal==q.retired && q.read==q.write;
    auto &current=d.bank[d.active];
    if(current.count>g267::Domain::entries)return R::Lost;
    const bool park=!ns && !count && !allocations;
    if(park && !idle){++d.log.blocked;return R::Busy;}
    if(count>16 || (!allocations && !park))return R::Invalid;
    bool resample=park || ns!=current.owner || count>g267::Domain::entries-current.count;
    for(U i=0;idle && !resample && i<count;++i){
        if(!allocations[i])return R::Invalid;
        U pos=current.find(allocations[i]->first);
        resample=pos<current.count && current.mapped[pos].writable!=bool((writes>>i)&1);
    }
    if(q.grant269.start)return R::Lost;
    // Set only for an ordinary user submission already drained by this
    // worker. All returns, including Fault and Busy, close the scope.
    struct Scope {
        g269::Grant &g;
        ~Scope(){g.end();}
    } guard{q.grant269};
    if(idle && resample){
        if(!park && ns && tick && q.lastTick==tick && q.signalIrq)
            q.grant269.begin(tick,ns==current.owner);
        pm4::Cursor sample{};
        if(!q.io.snapshot(q.io.context,sample) || sample.read!=q.write || sample.write!=q.write){
            ++d.log.faults;
            s.lost=true;
            return R::Lost;
        }
        q.io.barrier();
        ++d.log.drained;
    }
    if(!idle && !q.count){s.lost=true;++d.log.faults;return R::Lost;}
    auto status=g267::grant(s,ns,allocations,count,idle && resample,writes);
    if(status==PageResult::Invalid)return R::Invalid;
    return status==PageResult::Ok?R::Ready:status==PageResult::Busy?R::Busy:R::Lost;
}
inline bool collectDomains(Commands &c){
    auto &s=c.hardware->adapter->space;
    if(!s.ledger || !s.attached || s.lost)return false;
    auto &d=s.ledger->domains;
    if(!d.retiring || c.queue.count)return true;
    if(d.active>=g267::Domains::capacity)return false;
    if(d.retiring&(1u<<d.active)){
        auto rc=authorize(c,0,nullptr,0);
        // An IRQ-tagged packet may have retired before GX becomes idle.
        // Retain both root and ownership until the next worker iteration.
        if(rc==pm4::Result::Busy)return true;
        if(rc!=pm4::Result::Ready)return false;
    }
    return g267::reapBanks(s);
}
}
