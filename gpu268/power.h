#pragma once
namespace zorn::g268 {
// Track policy time in interrupt-time units (100 ns), not wall energy.
// Classify an interval only when both endpoints have a complete set.
// Include failed/retried samples in the timeline, never infer cooling.
struct Power {
    using U=unsigned;
    using Tick=unsigned long long;
    Tick last,band[5],unknown,limited,idle;
    U prior,recorded,gaps,recovered,holds,quick,quiet,limit;
    template<class Thermal>
    void observe(Tick now,const Thermal &t,U advanced,bool throttled,bool inactive){
        if(!advanced)return;
        const bool full=advanced==1 && !t.retry && t.last==255 && t.current;
        const U category=!full?5:t.current>=900?4:t.current>=850?3:t.current>=800?2:t.current>=750?1:0;
        if(last && now>last){
            const Tick dt=now-last;
            if(full && prior<5 && dt<=5000000){
                band[prior]+=dt;
                if(limit)limited+=dt;
                if(quiet && inactive)idle+=dt;
            }else {unknown+=dt;++gaps;}
        }
        last=now;prior=category;quiet=inactive;limit=throttled;
        ++recorded;
        recovered+=full && t.first!=255;
    }
    template<class Thermal>
    U cadence(U old,const Thermal &t,bool stable){
        // React sooner to the upper part of the 75..80 C window. The
        // absolute limits and a previously requested reduction still win.
        if(!stable && !t.retry && t.last==255 && t.current>=780 && old>250000){
            ++quick;return 250000;
        }
        return old;
    }
    U target(U request,U ack,U floor,bool retry){
        // Preserve the display floor, but do not add a speculative workload
        // boost while the worker is collecting missing sensors. Do not
        // modify the governor request: a complete retry may use it directly.
        if(retry && request>ack && request>floor){
            ++holds;return floor>ack?floor:ack;
        }
        return request;
    }
};
static_assert(sizeof(Power)==104);
}
