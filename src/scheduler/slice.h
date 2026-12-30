#pragma once
// All addresses are in the last page of the kernel command arena.
// The first 768 bytes are owned by submit.cpp. Keep the CPU predicate,
// CP-written progress vector and guard words on distinct 64-byte lines.
namespace zorn::g267 {
struct Cut {
    U slot,tag,skip;
    static constexpr U limit=12;
    static constexpr U offset(U index){return pm4::milestones+1024+index*256;}
    constexpr U gate()const{return pm4::base+offset(slot);}
    constexpr U stamp(U i)const{return gate()+64+4*i;}
    bool valid(U va,U count)const{
        return slot<slots && tag && count>=2 && count<=limit && skip<count &&
               va==pm4::base+pm4::slotBase(slot)+pm4::primary;
    }
    volatile U *memory(volatile U *base)const{return base+offset(slot)/4;}
    static constexpr U sentinel=0xd70c67ea;
    static_assert(pm4::milestones+1024+slots*256<=pm4::arenaBytes && slots<=4);
    bool prepare(volatile U *base,void (*barrier)())const{
        if(!base || !barrier || slot>=slots || !tag)return false;
        auto p=memory(base);
        p[0]=1;
        p[1]=tag;p[2]=skip;
        for(U i=0;i<limit;i++)p[16+i]=0;
        p[16+limit]=sentinel;
        barrier();
        return p[0]==1 && p[1]==tag && p[2]==skip && !p[16] && p[16+limit]==sentinel;
    }
    bool stop(volatile U *base,void (*barrier)())const{
        if(!base || !barrier || slot>=slots || !tag)return false;
        auto p=memory(base);
        if(p[0]!=1 || p[1]!=tag || p[2]!=skip)return false;
        p[0]=0;
        barrier();
        return p[0]==0;
    }
    // Only after the outer RB, cache, CP and RPTR checks. The first
    // remaining draw is unconditional. No missing prefix or interior hole
    // is ever interpreted as a legal cancellation.
    U prefix(volatile U *base,U count,bool stopped)const{
        if(!base || slot>=slots || !tag || skip>=count || count>limit || count<2)return 0;
        auto p=memory(base);
        if(p[0]!=U(!stopped) || p[1]!=tag || p[2]!=skip || p[16+limit]!=sentinel)return 0;
        U at=skip;
        for(U i=0;i<limit;i++){
            const U value=p[16+i];
            if(!value)continue;
            if(i!=at || i>=count || value!=tag)return 0;
            ++at;
        }
        return at>skip && (stopped || at==count) ? at : 0;
    }
};
struct CutStats {
    U armed,stops,late,paused,resumed,skipped,full,fault;
};
static_assert(sizeof(CutStats)==32);
}
