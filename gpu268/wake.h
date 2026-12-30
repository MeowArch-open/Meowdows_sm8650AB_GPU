#pragma once
// PASSIVE_LEVEL only. The timer and DPC are hints to re-sample hardware.
// Never manufacture a release or alter a pending/posted scan transaction.
namespace zorn::g268 {
struct Wake {
    using U=unsigned;
    using Tick=unsigned long long;
    struct Trial {
        U tries,fresh,expired,other;
        U last,skip,suppressed,streak;
        bool allowed(U frame){
            // With no verified progress, do not repeatedly extend one wait.
            if(tries && frame-last<=skip){++suppressed;return false;}
            return true;
        }
        void rearm(U frame){streak=skip=0;last=frame-1;}
        void arm(U frame){last=frame;++tries;}
        void finish(bool timer,bool dpc){
            if(dpc){++fresh;skip=streak=0;}
            else if(timer){
                ++expired;
                if(streak<6)++streak;
                skip=(1u<<streak)-1;
            }else ++other; // a new producer is neither an IRQ nor a miss
        }
    } start,edge;
    U queued,posted,governor,observer;
    U epoch,before,late,shortened;
    static Tick earlier(Tick a,Tick b){return !a || (b && b<a)?b:a;}
    template<class Power>
    static Tick deadline(const Power &p){
        if(p.channel.error || !p.channel.ring)return 0;
        return earlier(earlier(p.next,p.thermal.retry),p.channel.pending?p.poll:0);
    }
    template<class Recorder>
    static Tick meter(const Recorder &r){
        // observeWorker stops publishing after the fixed capture budget.
        // Never spin on its last timestamp for the rest of the session.
        return r.revision>=2000000 || r.page.lastCounter>=3000?0:r.next;
    }
    // Absolute 100 ns deadlines. Avoid zero and already-expired relative
    // timers spinning on a stale sample. Never lengthen the initial sleep.
    U bound(U ticks,Tick now,Tick power,Tick meter){
        const Tick end=earlier(power,meter);
        if(!end || (end>now && end-now>=ticks))return ticks;
        if(end==power)++governor;else ++observer;
        const Tick span=end>now?end-now:0;
        late+=end<=now;
        if(span<1000){++shortened;return ticks<1000?ticks:1000;}
        return U(span);
    }
    bool clear(bool paused,bool waiting){
        if(paused){++posted;return false;}
        if(waiting){++queued;return false;}
        return true;
    }
    template<class Panel>
    U plan(Panel &p,bool started,U line,U hz,Tick age,Tick remaining,bool &transfer){
        transfer=false;
        if(!p.busy || p.pending || !p.healthy() || remaining<=3000 ||
           (hz!=30 && hz!=40 && hz!=60 && hz!=120) || line>=3200 || age>=10000000u/hz)return 0;
        if(epoch!=p.drained){
            epoch=p.drained;
            // Discard old cooldowns on rearm, preserve diagnostic counters.
            start.rearm(p.released);
            edge.rearm(p.released);
        }
        U delay=0;
        before=U(p.dpcs);
        if(!line && !started && start.allowed(p.released)){
            delay=p.delay(true,false,false,hz);
            if(delay>remaining)delay=U(remaining);
            if(delay)start.arm(p.released);
        }else if(line && p.qualified>=8 && !p.attempted && edge.allowed(p.released)){
            delay=p.transferDelay(line,hz,age,remaining);
            if(delay){
                before=p.edgeBefore;
                edge.arm(p.released);
                transfer=true;
            }
        }
        return delay;
    }
    template<class Panel>
    void finish(Panel &p,bool transfer,bool timer){
        const bool advanced=before!=U(p.dpcs);
        if(transfer){
            if(advanced)++p.edgeWakes;
            else if(timer){++p.edgeTimeouts;p.attempted=2;p.qualified=0;}
            else ++p.edgeOther;
        }
        (transfer?edge:start).finish(timer,advanced);
        if(timer)++p.watchdogs;else ++p.wakeChecks;
    }
};
static_assert(sizeof(Wake)==96);
}
