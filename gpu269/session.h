#pragma once
namespace zorn::g269 {
// Single worker writes, copied after drain. IRQ readers never write this record.
struct Session {
    using U=unsigned;
    using Tick=unsigned long long;
    U audits,saved,tails,eligible,prepared,starts,streaming,late;
    U edgeRace,startRace,deferRearm,held,expired,abort;
    U staticFrame,staticJob;
    Tick idleAt,retryAt;
    template<class P,class W>
    bool resample(const P &panel,const W &wake,bool transfer) {
        if(wake.epoch!=panel.drained || wake.before==U(panel.dpcs))return false;
        ++(transfer?edgeRace:startRace);
        return true;
    }
    template<class N>
    bool drained(const N &n){
        const auto &s=n.scheduler;
        if(!s.failed && !s.resetting && !s.deadline.held && !s.cutSignal &&
           !n.drain268.running && !n.irq.pending && !n.failed && !n.stopping)return true;
        ++deferRearm;
        return false;
    }
    // A brief sensor retry can only *preserve* an established idle floor.
    // Do not change sensor validity, hot/cold streaks or the next deadline.
    bool hold(Tick now, U job,U frame,bool quiet,bool retry,bool confirmed){
        if(retry && !retryAt)retryAt=now;
        if(!quiet || job!=staticJob || frame!=staticFrame || !retry ||
           !idleAt || now<=idleAt || now-idleAt>1500000 || now<retryAt || now-retryAt>200000){
            if(idleAt && retry){
                if(now>=retryAt && now-retryAt>200000)++expired;else ++abort;
            }
            idleAt=retryAt=0;
            if(quiet && confirmed && !retry){idleAt=now;staticJob=job;staticFrame=frame;}
            return false;
        }
        ++held;
        return true;
    }
};
static_assert(sizeof(Session)==80);
}
