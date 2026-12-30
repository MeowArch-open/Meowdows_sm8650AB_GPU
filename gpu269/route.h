#pragma once
// Only the independent, immutable global stream group may be shared.
// One serialized grant has one CP cursor and up to two root-idle checks.
// Never carry the local proof to a different grant, including a retry.
namespace zorn::g269 {
using Tick=unsigned long long;
struct Grant {
    Tick start,proof,previous;
    unsigned remaining;
    bool sameOwner;
    void begin(Tick t,bool same){sameOwner=same;start=t;proof=previous=0;remaining=2;}
    void end(){sameOwner=false;start=proof=previous=0;remaining=0;}
    bool valid(Tick now) const {
        return start && now>=start && now-start<20000 && now>=previous;
    }
    bool recent(Tick now,Tick audited,Tick prior,unsigned credits) const {
        // When borrowing the ordinary worker's proof, it too must be
        // younger than 2 ms. A hit never advances the global audit clock.
        auto when=proof?proof:audited;
        return valid(now) && remaining && when && (proof || (sameOwner && credits)) &&
               now>=prior && now>=when && now-when<20000;
    }
    void observe(Tick at,Tick done,bool eligible,bool success,bool reused){
        if(!eligible || !success || !valid(at) || done<at || !valid(done)){
            end();return;
        }
        previous=done;
        if(reused){if(remaining)--remaining;}
        else proof=at;
    }
};
}
