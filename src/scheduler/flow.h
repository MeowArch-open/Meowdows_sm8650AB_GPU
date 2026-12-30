#pragma once
namespace zorn::g267 {
// Display bandwidth and HFI are independent. Never await an ACK while
// holding an adapter lock. Re-enter on an ordinary worker pass instead.
struct Flow {
    using U=unsigned;
    using Tick=unsigned long long;
    U ready,blocked,up,down,skipped,unavailable,peakUs,aborted;
    U accepted,released,retiredLayers,invalid,nextFrame,idleFrames,idleDrops,hotCaps;
    Tick since,lastSubmit;
    U frame,job;
    Tick lastSample;
    template<class V, class IO>
    bool defer(V &v,IO &io,Tick now,Tick bytes,U hz,U need){
        if(!need || (v.state!=V::Ready && v.state!=V::Sent)){
            since=0;++unavailable;return false;
        }
        v.service(io,now,bytes,hz);
        if(v.state!=V::Ready && v.state!=V::Sent){
            ++aborted;since=0;return false;
        }
        // An outstanding decrease may race a new large surface. The
        // current confirmed floor and in-flight vote must both suffice.
        const bool sufficient=v.current>=need;
        const bool downInFlight=v.state==V::Sent && v.word<need;
        if(!sufficient || downInFlight){
            if(!since)since=now;
            ++blocked;
            if(downInFlight)++down;else ++up;
            return true;
        }
        if(since && now>since && (now-since)/10>peakUs)peakUs=U((now-since)/10);
        since=0;
        ++ready;
        return false;
    }
    // Format validation must precede unbinding the old DPU aliases.
    template<class Set>
    bool validate(const Set &s,U max){
        const auto &f=s.frame;
        const U layers=s.slotsUsed();
        if(!layers || layers>max || s.planes>max || (f.count && f.desktop>=f.count) ||
           s.resident>=layers || s.cached>=layers-s.resident ||
           s.converted>=layers-s.resident-s.cached){
            ++invalid;return false;
        }
        for(U i=1;i<layers;i++)if(!s.overlay(i)){++invalid;return false;}
        for(U i=0;i<s.planes;i++)if(s.report[i].LayerIndex>=max){
            ++invalid;return false;
        }
        return true;
    }
    // A TSENS round can finish on a retry wake, between policy ticks.
    // Count the round once and never treat a partial sample as cooling.
    template<class Thermal,class Runtime,class Tuning>
    U temperature(const Thermal &th,U before,Runtime &r,Tuning &t,Tick now,U index,U target){
        const U advanced=th.rounds-before;
        if(!advanced)return target;
        // Missing the retry deadline and opening a fresh round in one
        // wake must not bridge two hot or cool runs across a data gap.
        if(advanced!=1){
            t.pressure(target,0,false,0);
            r.coolMs=r.warmMs=0;
        }
        const bool full=!th.retry && th.last==255 && th.current;
        const Tick dt=advanced==1 && r.last && now>r.last?now-r.last:0;
        r.measure(now,index,th.current,full && advanced==1);
        return t.pressure(target,th.current,full,dt);
    }
    // Limit for the GPU side of a completed display-only workload. Let
    // an independent RSC request carry scanout once the signal is quiet.
    U ceiling(U requested,U thermal,bool soft,Tick now,U jobs,U frames,
              bool busy,bool complete,bool displayReady,bool holdIdle=false){
        // Only a gap in observations restarts the idle interval. A long,
        // continuously sampled static desktop must not reboost every second.
        const bool restarted=!lastSample || jobs!=job || now<=lastSample ||
                       now-lastSample>5000000 || busy || !displayReady || (!complete && !holdIdle) || requested;
        lastSample=now;
        if(restarted)lastSubmit=now;
        if(!restarted && frames!=frame)++idleFrames;
        frame=frames;job=jobs;
        if(soft && thermal>8){thermal=8;++hotCaps;}
        if(!restarted && (complete || holdIdle) && !requested && now-lastSubmit>=2000000){
            ++idleDrops;return 0;
        }
        return thermal;
    }
};
static_assert(sizeof(Flow)==96);
}
