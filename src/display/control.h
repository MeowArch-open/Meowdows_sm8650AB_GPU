#pragma once
namespace zorn::g266 {
// One passive producer. DPCs wake it, but never publish a fence or this record.
struct Runtime {
    unsigned dwell[12]; // ms at the last acknowledged HFI index, excluding large gaps
    unsigned sampledMs,warmMs,coolMs,soft,limited,changes,previous,gaps;
    unsigned irqWaits,timerWakes,irqTrips,irqRetries,restored,slowFallback,lastRetired,retryDpc;
    unsigned long long last;
    void measure(unsigned long long now,unsigned index,unsigned temp,bool complete) {
        const auto delta=now-last;
        const bool valid=last && delta<=5000000 && now>last && index<12;
        if(valid){
            const unsigned ms=unsigned(delta/10000);
            dwell[index]+=ms;
            sampledMs+=ms;
            changes+=previous!=index;
            if(complete && temp){
                if(temp>=780){
                    coolMs=0;
                    if(warmMs<2000)warmMs+=ms;
                    if(warmMs>=2000)soft=1;
                }else if(temp<=740){
                    warmMs=0;
                    if(coolMs<2000)coolMs+=ms;
                    if(coolMs>=2000)soft=0;
                }else warmMs=coolMs=0;
            }else warmMs=coolMs=0;
        }else{
            gaps+=last!=0;
            warmMs=coolMs=0;
        }
        previous=index;
        last=now;
    }
    unsigned limit(unsigned requested){
        if(soft && requested>9){++limited;return 9;}
        return requested;
    }
    // A verified IRQ can replace frequent GPU-only polling. Never lengthen
    // a scanout deadline or the recovery/teardown path.
    static constexpr bool waitLong(bool enabled,unsigned dpcs,unsigned age,bool busy){
        return enabled && dpcs>=4 && age<4 && !busy;
    }
    bool retry(unsigned retired,unsigned dpcs,unsigned reason,bool idle){
        if(!idle || reason!=5 || !irqTrips || irqRetries || dpcs<4 ||
           unsigned(retired-lastRetired)<64)return false;
        ++irqRetries;retryDpc=dpcs;
        return true;
    }
};
static_assert(sizeof(Runtime)==120);
}

namespace zorn::g266 {
// Single passive worker. Times are 100 ns, attributed to the last HFI ACK,
// not to a requested OPP. Keep the 120-byte Runtime diagnostic ABI intact.
struct Tuning {
    using Tick=unsigned long long;
    Tick dwell[12],last,observed,unknown,hot,quiet;
    unsigned index,changes,burst,throttles,stale,windows;
    unsigned timely,missed,streak,watch,restoredAt,rearms;
    void account(Tick now,unsigned ack){
        if(last && now>last){
            Tick dt=now-last;
            if(index<12 && dt<=5000000){
                dwell[index]+=dt;
                observed+=dt;
            }else unknown+=dt;
        }
        if(last && ack!=index)++changes;
        last=now;
        index=ack;
    }
    // React to a sustained queue sooner without raising the ceiling or
    // relaxing a TSENS limit. Never boost a full but non-progressing queue.
    unsigned cadence(unsigned depth,unsigned load,bool stable,bool valid){
        ++windows;
        if(!valid){++stale;return 500000;}
        if(!stable && (depth>=2 || load>=7)){++burst;return 250000;}
        return 500000;
    }
    unsigned pressure(unsigned desired,unsigned temp,bool complete,Tick dt){
        if(!complete || !dt || dt>5000000){
            quiet=0;
            if(hot<40000000)hot=0;
        }else if(temp>=750){
            quiet=0;
            if(hot<40000000)hot+=dt;
        }else if(temp<=720){
            if(quiet<20000000)quiet+=dt;
            if(quiet>=20000000)hot=0;
        }else{
            quiet=0;
            if(hot<40000000)hot=0;
        }
        // Bound sustained heat below the hard hysteresis. This ceiling is
        // independent from, and always subordinate to, the sensor limits.
        if(hot>=40000000 && desired>8){++throttles;return 8;}
        return desired;
    }
    unsigned delay() const {return streak>=2?1000u:watch?8000u:5000u;}
    void wake(bool timeout){
        if(timeout){
            ++missed;timely=watch=0;
            if(streak<2)++streak;
        }else{
            streak=0;
            if(timely<64)++timely;
            watch=timely==64;
        }
    }
    // Require proof of at least 256 *new* DPCs before another episode
    // may rearm. Three attempts per adapter lifetime, no storm retries.
    bool retry(Runtime &r,unsigned retired,unsigned dpc,unsigned reason,bool safe){
        if(!safe || reason!=5 || rearms>=3)return false;
        if(rearms){
            if(!r.restored || dpc-restoredAt<256 || dpc-restoredAt>=0x80000000u ||
               retired-r.lastRetired<(64u<<rearms))return false;
            r.retryDpc=dpc;++r.irqRetries;
        }else if(!r.retry(retired,dpc,reason,safe))return false;
        r.restored=0;restoredAt=dpc;++rearms;
        streak=timely=watch=0;
        return true;
    }
};
static_assert(sizeof(Tuning)==184);
}
