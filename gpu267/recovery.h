#pragma once
namespace zorn::g267 {
// Recovery of the completion source only. Never resubmit a command, move a
// read pointer, clear GPU fault state or manufacture a scheduler receipt.
struct Recovery {
    using U=unsigned;
    using Fence=unsigned long long;
    Fence retired;
    U reason,cold,armed,confirmed,refused,beforeEvents,beforeDpc,beforeSerial;
    void missed(Fence value,U why){
        retired=value;reason=why;
    }
    bool candidate(Fence now,U why,bool safe,U events,U dpcs)const{
        if(!safe || !reason || why!=reason || now<retired)return false;
        if(why==4)return !events && !dpcs && !cold && now-retired>=128;
        return why==5 && dpcs>=4 && now-retired>=64;
    }
    template<class Device,class Runtime,class Tuning>
    bool recover(Device verify,Runtime &r,Tuning &t,Fence now,U why,bool safe,U events,U dpcs,U serial){
        if(!candidate(now,why,safe,events,dpcs))return false;
        if(why==5 && (t.rearms>=3 || (t.rearms && (!r.restored || dpcs-t.restoredAt<256 ||
            dpcs-t.restoredAt>=0x80000000u || now-retired<(64u<<t.rearms)))))return false;
        if(!verify()){++refused;reason=0;return false;}
        if(why==4)++cold;
        else if(!t.retry(r,U(now),dpcs,why,safe))return false;
        beforeEvents=events;beforeDpc=dpcs;beforeSerial=serial;
        ++armed;
        reason=0;
        return true;
    }
    bool observed(U events,U dpcs,U serial){
        // All three counters must move forward in this epoch. Do not
        // confirm a delayed callback from a failed or superseded attempt.
        auto newer=[](U a,U b){return a!=b && U(a-b)<0x80000000u;};
        if(!armed || reason || confirmed==armed || !newer(serial,beforeSerial) ||
           !newer(events,beforeEvents) || !newer(dpcs,beforeDpc))return false;
        confirmed=armed;
        return true;
    }
};
static_assert(sizeof(Recovery)==40);
}
