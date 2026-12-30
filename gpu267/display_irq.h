#pragma once
// MDSS INTF1, K80. Offsets relative to the assigned INTF page, in bytes.
// Status acknowledges are W1C. No global MDSS or GIC writes.
namespace zorn::g267 {
struct DisplayIrq {
    using U=unsigned;
    using Tick=unsigned long long;
    static constexpr U en=0x800, status=0x804, clear=0x808;
    static constexpr U readPtr=4, writePtr=2, owned=readPtr|writePtr;
    // live=2 pins the mapping in the ISR. Only the PASSIVE worker arms it.
    volatile LONG live,pending,reads,writes,dpcs,burst,reason,unexpected;
    U original,enabled,vectorCount,armFrame,frameAtIrq,seen,waits,watchdogs;
    U wakeChecks,lateChecks,released,carried,activeReads,activeWrites,stale;
    U lost,armed,drained,busy,seenMask;
    U baseDpcs,qualified,attempted,edgeWaits,edgeWakes,edgeTimeouts,edgeOther,edgeBefore;
    enum Reason : U { Resources=1, Sync=2, Foreign=3, Enable=4, Lost=5, Storm=6,
                      Changed=7, Stuck=8, Invalid=9 };
    template<class Bus> void mask(Bus &b){
        const U cur=b.read(0,en);
        if(cur==~U(0)){reason=Invalid;return;}
        // Keep unrelated enables and acknowledge only sources this driver
        // still owns. A foreign reconfiguration may already have revoked one.
        const U ours=cur&owned;
        if(!ours)return;
        b.write(0,en,cur & ~ours);
        if(b.read(0,en)&ours)reason=Stuck;
        const U pendingBits=b.read(0,status);
        if(pendingBits!=~U(0) && (pendingBits&ours)){
            b.write(0,clear,pendingBits&ours);
            (void)b.read(0,status);
        }
    }
    template<class Bus> bool arm(Bus &b){
        if(armed || reason || vectorCount!=2)return false;
        original=b.read(0,en);
        if(original){reason=original==~U(0)?Invalid:Foreign;return false;}
        const U prior=b.read(0,status);
        if(prior==~U(0)){reason=Invalid;return false;}
        if(prior&owned){stale=prior&owned;b.write(0,clear,stale);}
        armFrame=frameAtIrq=b.read(0,0xac);
        b.write(0,en,owned);
        enabled=b.read(0,en);
        if(enabled!=owned){reason=Enable;mask(b);return false;}
        busy=qualified=attempted=0;
        ++armed;
        return true;
    }
    // Return 0 for a different source. A combined RD+WR receipt is one
    // wakeup. No access to submitted addresses or DXGK fences in the ISR.
    template<class Bus> U service(Bus &b){
        const U flags=b.read(0,status);
        if(flags==~U(0)){reason=Invalid;return 0;}
        const U mine=flags&owned;
        if(!mine){if(flags)++unexpected;return 0;}
        if(b.read(0,en)!=owned){reason=Changed;return 0;}
        b.write(0,clear,mine);
        (void)b.read(0,status);
        return mine;
    }
    bool healthy() const {
        return live==1 && !reason && dpcs>=4 && reads>=2 && writes>=2;
    }
    // A long gap is a reason to investigate, never a completion signal.
    bool progress(U ac){
        const U now=U(dpcs);
        if(now!=seen){seen=now;frameAtIrq=ac;return true;}
        const U delta=ac-frameAtIrq;
        if(delta>=0x80000000u){frameAtIrq=ac;return true;}
        return delta<6;
    }
    // Observation window, never a fence. The release decision still
    // belongs to the hardware verifier, even if both notifications arrive.
    void begin(){
        busy=live==1 && !reason;
        activeReads=U(reads);activeWrites=U(writes);
        baseDpcs=U(dpcs);attempted=0;
    }
    void accepted(){
        if(!busy)return;
        busy=0;
        const U pair=(activeReads!=U(reads)?1u:0u)|(activeWrites!=U(writes)?2u:0u);
        seenMask|=1u<<pair;
        ++released;
        if(pair==3)++carried;else ++lateChecks;
        // Only weight pairs which preceded a verified, accepted flip.
        // A timer wake with no fresh DPC forfeits this observation.
        if(pair!=3 || baseDpcs==U(dpcs) || attempted==2)qualified=0;
        else if(qualified<8)++qualified;
    }
    // One IRQ-paced wait per active, non-posted transfer. Limit the
    // watchdog to 1/4 frame, never delay a queued producer, a power
    // request or the final line. A fresh pair goes straight to verify.
    U transferDelay(U line,U hz,Tick age,Tick due){
        if(!busy || !healthy() || pending || attempted || qualified<8 ||
           !line || line>=3200 || (hz!=30 && hz!=40 && hz!=60 && hz!=120))return 0;
        const U period=10000000u/hz;
        if(age>=period || due<=3000)return 0;
        const U wd=(period/4)*(3200-line)/3200;
        Tick span=period-age;
        if(span>wd)span=wd;
        if(span>due)span=due;
        if(span<=3000)return 0;
        edgeBefore=U(dpcs);
        if((activeReads!=U(reads) && activeWrites!=U(writes)) || pending)return 0;
        attempted=1;++edgeWaits;
        return U(span);
    }
    void transferWake(bool timer){
        if(edgeBefore!=U(dpcs)){++edgeWakes;return;}
        if(!timer){++edgeOther;return;}
        ++edgeTimeouts;attempted=2;qualified=0;
    }
    // The watchdog only re-enters the existing hardware verifier.
    U delay(bool waitingForStart,bool transfer,bool backlogged,U hz) const {
        if(!healthy() || !waitingForStart || transfer || backlogged || !hz)return 0;
        return hz>=120?12500u:25000u;
    }
};
static_assert(sizeof(DisplayIrq)==144);
}
