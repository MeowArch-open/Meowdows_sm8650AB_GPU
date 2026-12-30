// Inside zorn::, after the aperture helpers. No OS callbacks except the
// existing CB0 verification and TLBI protocol. One adapter mutex throughout.
namespace g267 {
// SMMU stage 1 AP[2]. Preserve the firmware attributes and XN.
static Page accessPte(U pfn,bool writable){return pte(pfn)|(writable?0ull:0x80ull);}
#include "../gpu271/pte271.h"
static PageResult quarantine(Aperture &s,U site=__builtin_LINE()){
    remember275(2,site);
    if(s.ledger)++s.ledger->domains.log.faults;
    return lost(s);
}
static bool selected(const Aperture &s){
    const auto &d=s.ledger->domains;
    return d.matched(s.hw) && parentValid(s.hw);
}
// T0SZ=32, 4K granule: four reachable L1 entries. Only command
// memory (L1[0]) and this domain's VidMm region (L1[2..3]) may be valid.
static bool rootValid(const Aperture &s,U id,bool linked){
    const auto &d=s.ledger->domains;
    if(id>=d.log.banks || id>=Domains::capacity)return false;
    auto &b=d.bank[id];
    const auto expected=id?b.physical+Page(tablePages)*pageBytes:s.hw.firmware+136*pageBytes;
    if(!b.root || !b.leaves || b.base!=expected || (b.base&4095) ||
       (id && b.root!=b.leaves+tablePages*leafEntries))return false;
    return b.root[0]==((s.hw.firmware+137*pageBytes)|3) &&
           windowState(b.root,b.physical,linked);
}
bool addDomain(Aperture &s,volatile Page *extra,Page pa){
    if(s.lost || !s.attached || !s.ledger || !extra || (pa&4095) || s.livePages ||
       s.dummy || !links(s,0,segmentPages))return false;
    auto &d=s.ledger->domains;
    if(d.log.banks>=Domains::capacity || d.active || d.clock ||
       !d.idle || !d.exchange || !d.check || !d.check(s.hw.context,s.hw.firmware+136*pageBytes) ||
       !parentValid(s.hw))return false;
    for(U j=0;j<privatePages;++j){
        const Page pfn=(pa>>12)+j;
        if(!permitted(s.hw,pfn) || d.ownsPFN(pfn))return false;
    }
    if(s.hw.leaves==extra)return false;
    for(U i=1;i<d.log.banks;i++)if(d.bank[i].leaves==extra)return false;
    if(!d.log.banks){
        d.bank[0].leaves=s.hw.leaves;d.bank[0].physical=s.hw.physical;
        d.bank[0].root=s.hw.branch;
        d.bank[0].base=s.hw.firmware+136*pageBytes;
        d.log.banks=1;
    }
    for(U i=0;i<segmentPages;++i)extra[i]=0;
    for(U i=0;i<branchCount;++i)extra[segmentPages+i]=(pa+Page(i)*pageBytes)|3;
    auto &b=d.bank[d.log.banks++];
    b.physical=pa;b.leaves=extra;
    b.root=extra+tablePages*leafEntries;
    b.base=pa+Page(tablePages)*pageBytes;
    for(U i=1;i<leafEntries;++i)b.root[i]=0;
    b.root[0]=(s.hw.firmware+137*pageBytes)|3;
    ++d.roots.installed;
    return true;
}
// On unmap all views lose the PFNs before VidMm can recycle them.
// The OS placeholder lives in every view until the next successful map.
static bool eraseGrants(Aperture &s,const Allocation &a,U dummy){
    auto &d=s.ledger->domains;
    if(!selected(s))return false;
    for(U k=0;k<d.log.banks;++k){
        auto &b=d.bank[k];const U pos=b.find(a.first);
        for(U j=a.first;j<a.first+a.pages;++j){
            const U p=s.ledger->pfns[j];
            if(!p || b.leaves[j]!=(pos<b.count?accessPte(p,b.mapped[pos].writable):0ull))return false;
        }
    }
    for(U k=0;k<d.log.banks;++k){
        auto &b=d.bank[k];const U pos=b.find(a.first);
        if(pos==b.count)continue;
        for(U j=a.first;j<a.first+a.pages;++j)b.leaves[j]=0;
        b.mapped[pos]=b.mapped[--b.count];
        ++d.log.revoked;
        d.log.removedPages+=a.pages;
    }
    if(!flush(s) || !selected(s))return false;
    for(U k=0;k<d.log.banks;++k){
        auto &b=d.bank[k];
        for(U j=a.first;j<a.first+a.pages;++j)b.leaves[j]=pte(dummy);
    }
    return flush(s) && selected(s);
}
static bool prepareGrant(Aperture &s,U first,U count){
    auto &d=s.ledger->domains;
    if(!selected(s))return false;
    bool changes=false;
    for(U k=0;k<d.log.banks;++k){
        auto &b=d.bank[k];
        for(U j=first;j<first+count;++j){
            auto old=b.leaves[j];
            if(!old)continue;
            if(!s.dummy || old!=pte(s.dummy))return false;
            b.leaves[j]=0;changes=true;
        }
    }
    return !changes || (flush(s) && selected(s));
}
static bool purge(Aperture &s,Domain &b){
    auto &log=s.ledger->domains.log;
    for(U i=0;i<b.count;++i){
        const U start=b.mapped[i].first;
        if(start>=segmentPages)return false;
        auto a=s.ledger->owner[start];
        if(!a || a->first!=start || !a->pages || a->pages>segmentPages-start)return false;
        for(U j=start;j<start+a->pages;++j)b.leaves[j]=0;
        log.removedPages+=a->pages;
    }
    log.revoked+=b.count; // Include revocations on reset, context exit or replacement.
    ++log.evictions;
    b.count=0;
    return true;
}
// Only detached banks whose last active TLB has been invalidated can
// be purged. Leave the placeholder entries installed for VidMm.
bool reapBanks(Aperture &s){
    if(s.lost || !s.attached || !s.ledger || !selected(s))return false;
    auto &d=s.ledger->domains;
    if(d.retiring & (1u<<d.active))return false;
    for(U j=1;j<d.log.banks;++j)if(d.retiring&(1u<<j)){
        auto &b=d.bank[j];
        if(!purge(s,b)){quarantine(s);return false;}
        b.owner=b.last=0;
        d.retiring&=~(1u<<j);
    }
    return !d.retiring;
}
PageResult grant(Aperture &s,Fence ns,const Allocation *const *objects,U count,bool drained,U writes){
    if(!s.attached || !s.ledger || s.lost)return PageResult::Lost;
    auto &d=s.ledger->domains;
    auto &log=d.log;
    if(!log.banks)return PageResult::Ok;
    ++log.requests;
    if(!selected(s) || log.banks<2 || !s.hw.owned(s.hw.context))return quarantine(s);
    // A null display request is only used for a drained preemption cut.
    const bool park=!ns && !count && !objects;
    if(!park && (!objects || !count || count>16))return PageResult::Invalid;
    if(park && !drained){++log.blocked;return PageResult::Busy;}
    const bool change=d.bank[d.active].owner!=ns;
    if(change && !drained){++log.blocked;return PageResult::Busy;}
    U next=0;
    if(ns){
        next=1;
        for(U j=1;j<log.banks;j++){
            auto &b=d.bank[j];
            if(b.owner==ns){next=j;break;}
            if(b.last<d.bank[next].last)next=j;
        }
    }
    if(d.retiring&(1u<<next))return d.bank[next].owner==ns?PageResult::Invalid:PageResult::Busy;
    auto &b=d.bank[next];
    if(!b.leaves || b.count>Domain::entries)return quarantine(s);
    bool rebuild=b.owner!=ns || (park && b.count);
    U missing=0,permissions=0;
    for(U i=0;i<count;++i){
        auto a=objects[i];
        if(!a || !a->id || !(a->epoch&1) || a->coherent || !a->pages ||
           a->first>=segmentPages || a->pages>segmentPages-a->first ||
           s.ledger->owner[a->first]!=a)return PageResult::Invalid;
        for(U j=a->first/leafEntries;j<=(a->first+a->pages-1)/leafEntries;++j)
            if(b.leaves[segmentPages+j]!=((b.physical+Page(j)*pageBytes)|3))return quarantine(s);
        for(U j=0;j<i;++j)if(objects[j]==a && (((writes>>i)^(writes>>j))&1))
            return PageResult::Invalid;
        auto pos=b.find(a->first);
        if(pos==b.count)++missing;
        else if(!rebuild && b.mapped[pos].writable!=bool((writes>>i)&1))permissions|=1u<<i;
    }
    rebuild|=missing>Domain::entries-b.count;
    if((rebuild || permissions) && !drained){++log.blocked;return PageResult::Busy;}
    // Old and new banks can use identical VAs. Always break the L1 link
    // and wait for the active ASID's invalidate before changing its identity.
    const bool publish=next!=d.active || rebuild || permissions;
    const bool different=next!=d.active;
    const auto previous=d.bank[d.active].base;
    if(publish){
        if(!rootValid(s,d.active,true) || (different && !rootValid(s,next,false))){
            ++d.roots.invalid;return quarantine(s);
        }
        if(different){
            ++d.roots.attempts;
            if(!drained || !d.idle(s.hw.context,previous)){
                if(!selected(s) || !s.hw.owned(s.hw.context))return quarantine(s);
                ++d.roots.deferred;
                if(++d.busyChecks>=64){++d.roots.invalid;return quarantine(s);}
                return PageResult::Busy;
            }
            d.busyChecks=0;
        }
        ++log.rootChecks;
        unlinkWindow(s.hw.branch);
        if(!flush(s) || !vacantParents(s.hw.branch) || s.hw.branch[0]!=((s.hw.firmware+137*pageBytes)|3))
            return quarantine(s);
        if(rebuild){
            if(b.count && !purge(s,b))return quarantine(s);
            b.owner=ns;
        }else ++log.reused;
    }
    bool dirty=false;
    for(U i=0;i<count;++i){
        auto a=objects[i];
        bool write=bool((writes>>i)&1);
        U pos=b.find(a->first);
        if(pos<b.count){
            if(b.mapped[pos].writable==write){++log.hits;continue;}
            // The subtree is detached and the old permissions have been
            // invalidated. Preserve every unrelated mapping on a role change.
            if(!publish || !drained || !permissions)return quarantine(s);
            auto &cost=d.permission;
            const Fence start=d.sampleTime?d.sampleTime():0;
            if(!changeAccess(b.leaves+a->first,s.ledger->pfns+a->first,a->pages,write)){
                ++cost.failed;
                return quarantine(s);
            }
            const Fence finish=d.sampleTime?d.sampleTime():0;
            ++cost.ranges;cost.pages+=a->pages;
            if(a->pages>=512){++cost.large;cost.widePages+=a->pages;}
            if(!start || finish<start)++cost.clockErrors;
            else{
                const Fence ticks=finish-start;
                cost.ticks+=ticks;
                if(ticks>cost.maxTicks)cost.maxTicks=ticks;
            }
            b.mapped[pos].writable=write;
            if(write)++log.promotions;else ++log.demotions;
            continue;
        }
        if(b.count==Domain::entries)return quarantine(s);
        for(U j=a->first;j<a->first+a->pages;j++){
            U p=s.ledger->pfns[j];
            if(!p || b.leaves[j] || d.ownsPFN(p))return quarantine(s);
            b.leaves[j]=accessPte(p,write);
        }
        b.mapped[b.count++]={a->first,write};
        if(write)++log.writers;else ++log.readers;
        if(log.peak<b.count)log.peak=b.count;
        log.mappedPages+=a->pages;
        ++log.inserts;dirty=true;
    }
    if(publish){
        // A fresh table must be visible before its link, even on an
        // uncached CPU mapping. The barrier also precedes reusing a bank.
        if(!s.hw.owned(s.hw.context) || !vacantParents(s.hw.branch))return quarantine(s);
#if defined(_M_ARM64) || defined(__aarch64__)
        __asm__ volatile("dsb sy" ::: "memory");
#else
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
        if(!rootValid(s,next,false))return quarantine(s);
        linkWindow(b.root,b.physical);
        if(different){
            // The other root is not yet reachable. Recheck the old one
            // with its VidMm entry cleared before changing TTBR0.
            if(!rootValid(s,d.active,false) || !rootValid(s,next,true) ||
               !d.exchange(s.hw.context,previous,b.base)){
                ++d.roots.writeFailures;return quarantine(s);
            }
        }
        s.hw.branch=b.root;s.hw.leaves=b.leaves;s.hw.physical=b.physical;
        d.active=next;
        ++log.switches;dirty=true;
    }
    if(dirty && (!flush(s) || !selected(s) || !rootValid(s,next,true))){
        if(different)++d.roots.postFailures;
        return quarantine(s);
    }
    if(different){
        ++d.roots.switched;
        if(!next)++d.roots.returned;
    }
    if(park)++log.parks;
    b.last=++d.clock;
    return PageResult::Ok;
}
}
