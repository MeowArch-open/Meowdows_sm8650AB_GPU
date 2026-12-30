#pragma once
#include "phase266.h"
#include "../gpu270/end270.h"
namespace zorn::g266 {
// SM8650, command master only. See stockcmd/test.py. Only exact, owned
// 120 Hz configurations may enter. CTL_START is NEVER issued with AR.
struct Kick {
    static constexpr U applied=0x100, skipped=0x200, bypass=0x400, fault=0x800;
    static constexpr U ar=0x80000001, external=0x180031;
    static constexpr U prepared=0x1000, timeout=0x4000;
    // A first G258 PREPARE changed 0x01 to 0x10. G259 never got
    // there: 0x01 was present before every single attempted prepare.
    // A scheduler value alone does not prove a transfer has retired.
    static bool recognized(U status){return status==1 || status==0x10;}
    enum Reason : U {
        Gate=1u<<5, Mode=2u<<5, Config=3u<<5, Active=4u<<5,
        Scheduler=5u<<5, Source=6u<<5, Late=7u<<5
    };
    static constexpr U atFlush16=0x2000,atStart16=0x8000;
    U flags, priorAC;
    Fence quietSince;
    U quietWr,quietCtl,quietFlush,quietAc;
    // Bits 5..6 have no skip-reason meaning on a manual receipt.
    static constexpr U continued=1u<<5, carried=1u<<6;
    U movingLine;
    bool advancing,missed;
    bool fromEnd;
    g270::Finish finish270;
    bool ended270,restoreRetried280;
    struct Endpoint {
        bool checked;
        U ac;
    };
    // A single handoff, from an already accepted front. Never infer
    // completion from the WR sample. AR must still be quiet at START.
    template<class Bus> static bool stableEnd(Bus &b,U iface,U ctl,U ac){
        return !b.read(iface,0x2c0) && b.read(iface,0xac)==ac &&
               b.read(iface,0x2b0)==3200 && !b.read(ctl,0x1c);
    }
    // A complete AC edge for the preceding scan, command consumed, all
    // shadow writes drained and a new, advancing scan. 0x20 is observed
    // with the OLD auto-refresh transaction still running on the K80.
    static bool active(U wr,U status,U start,U flush,U ac,U previous){
        return status==0x30 && !start && !flush && ac-previous==1 && wr && wr<3200;
    }
    bool stream(U wr,U status,U start,U flush,U ac,U arStatus){
        if(missed || arStatus || !active(wr,status,start,flush,ac,priorAC)){
            movingLine=0;
            return false;
        }
        bool increasing=movingLine && wr>movingLine;
        movingLine=wr;
        return increasing;
    }
    // Stock cmd checks CTL_START readback after a missed WR interrupt.
    // Do not assume that a scheduler value means the command is consumed.
    static bool terminal(U wr){return wr==0 || wr==3200;}
    enum class Result { Wait, Restore, Retry, Unsafe };
    bool paused;
    template<class Bus> bool restore(Bus &b,U iface){
        b.write(iface,0x2b4,ar);
        b.barrier();
        if(b.read(iface,0x288)!=external || b.read(iface,0x2b4)!=ar){
            flags|=fault;
            restoreRetried280=true;
            // Retry both original values once. The original route and timeout
            // checks are still mandatory before releasing the old lease.
            b.write(iface,0x288,external);
            b.write(iface,0x2b4,ar);
            b.barrier();
        }
        paused=false;
        return b.read(iface,0x288)==external && b.read(iface,0x2b4)==ar;
    }
    template<class Bus> void prepare(Bus &b,U iface,U ctl,Endpoint end={false,0}){
        fromEnd=false;
        flags=skipped|Config;
        if(b.read(ctl,0x18) || b.read(ctl,0x1c) || b.read(iface,0x60)!=0x1111 ||
           b.read(iface,0x284)!=9 || b.read(iface,0x288)!=external ||
           b.read(iface,0x28c)!=0xfffffff0 || b.read(iface,0x2b4)!=ar)return;
        // Limit the first manual transfer to the observed slow / idle window.
        const U line=b.read(iface,0x2b0);
        if(line){
            if(line!=3200 || !end.checked || b.read(ctl,0x64)!=1 ||
               !stableEnd(b,iface,ctl,end.ac) || b.read(ctl,0x18)){
                flags=skipped|Active;return;
            }
            fromEnd=true;priorAC=end.ac;
        }else if(!recognized(b.read(ctl,0x64))){flags=skipped|Scheduler;return;}
        // Pineapple AUTOREFRESH_DISABLE_SEQ2. External TE is disconnected
        // only for the middle write. Never edit thresholds, PLL or WRCOUNT.
        b.write(iface,0x288,external&~0x100000u);
        b.write(iface,0x2b4,1);
        b.write(iface,0x288,external);
        b.barrier();
        if(b.read(iface,0x288)!=external || b.read(iface,0x2b4)!=1){
            flags=fault;
            restore(b,iface);
            return;
        }
        b.write(ctl,0xd0,1);
        b.barrier();
        paused=true;
    }
    template<class Bus> void submit(Bus &b,U iface,U ctl,U bits){
        b.barrier();
        b.write(ctl,0x18,bits);
        b.barrier();
        if(!paused)return;
        // Source-only fast path. The AR disable and PREPARE precede the
        // plane writes. Re-read immediately before CTL_START, never retry it.
        const U before=b.read(ctl,0x64);
        if(flags&continued && (flags&applied)){
            // Only a validated, pinned same-route successor can get here.
            // FLUSH may be outstanding. Never send START if one is pending.
            U line=b.read(iface,0x2b0),ac=b.read(iface,0xac);
            const bool activeScan=(before==0x30 || before==0x10) && ac==priorAC && line && line<3200;
            const bool ended=recognized(before) && terminal(line) && ac-priorAC==1;
            if(missed || (!activeScan && !ended) || (bits&~sourceBits) || (bits&3)!=3 || !(bits&~3u) ||
               b.read(iface,0x288)!=external || b.read(iface,0x2b4)!=1 ||
               b.read(iface,0x2c0) || b.read(ctl,0x1c)){
                // The scan may have crossed its endpoint during programming.
                // Retain both leases. Drain and rearm the exact pending shadow.
                missed=true;
                return;
            }
            priorAC=ac;
            b.write(ctl,0x1c,1);
            b.barrier();
            if(before==0x10)flags|=atFlush16;
            if(b.read(ctl,0x64)==0x10)flags|=atStart16;
            return;
        }
        if((bits & ~sourceBits) || (bits&3)!=3 || !(bits&~3u))
            flags=skipped|Source;
        else if(!recognized(before) || b.read(ctl,0x1c))flags=skipped|Scheduler;
        else if(b.read(iface,0x288)!=external || b.read(iface,0x2b4)!=1 ||
                (fromEnd?!stableEnd(b,iface,ctl,priorAC):b.read(iface,0x2b0)!=0))flags=skipped|Late;
        else flags=applied;
        if(flags!=applied){
            if(!restore(b,iface) || (flags&fault))flags=fault;
            return;
        }
        const U ac=b.read(iface,0xac);
        if(fromEnd && ac!=priorAC){
            flags=skipped|Late;
            if(!restore(b,iface) || (flags&fault))flags=fault;
            return;
        }
        priorAC=ac;
        b.write(ctl,0x1c,1);
        b.barrier();
        if(before==0x10)flags|=atFlush16;
        if(b.read(ctl,0x64)==0x10)flags|=atStart16;
    }
    // Called from poll only on a verified terminal-line submission.
    // First take the G269 checks. Never replace Retry, Unsafe or a
    // hardware-confirmed ordinary completion. Do not set advancing:
    // overlapping scans and the old release logic remain independent.
    Result sampleEnd(U wr,U scheduler,U flush,U ac,Fence age,U start,bool manual){
        const auto old=sample(wr,scheduler,flush,ac,age,start);
        ended270=false;
        if(old!=Result::Wait || !paused || !fromEnd || missed || !(flags&applied) ||
           flags&(continued|fault|timeout))return old;
        ended270=finish270.observe(wr,scheduler,flush,ac-priorAC,age,start,manual);
        return ended270?Result::Restore:old;
    }
    // WR is only a hint to do read-only work. Completion still goes through
    // the hardware counter, CTL, address and full route checks in poll().
    Result sample(U wr,U scheduler,U flush,U ac,Fence age,U start){
        const bool known=recognized(scheduler);
        if(wr && wr<3200 && (known || scheduler==0x20 || scheduler==0x30)){
            if(!(flags>>16))flags|=U(age>=655340 ? 65535 : 1+age/10)<<16;
            // An earlier AR frame can still be in flight during the switch.
            // Never credit that observation as a manual transfer.
            if(!missed && (known || (scheduler==0x30 && !start && !flush && ac!=priorAC)))
                advancing=true;
        }
        if(age>=1500000){flags|=timeout|fault;return Result::Unsafe;}
        if(start || !terminal(wr) || !known){
            quietSince=0;
            return Result::Wait;
        }
        // No pending manual command. Require a real transfer and the full
        // latch contract even at the exact end of the visible frame.
        if(advancing && !flush && ac!=priorAC)
            return Result::Restore;
        // A stuck shadow FLUSH is *not* evidence of a running transfer.
        // Allow AR1 to consume that same shadow, without releasing either
        // lease. Never retry START. Wait for a stable idle interval and
        // resample the live command register immediately before rearming.
        if(!quietSince || age<quietSince || wr!=quietWr || scheduler!=quietCtl ||
           flush!=quietFlush || ac!=quietAc){
            quietSince=age;quietWr=wr;quietCtl=scheduler;quietFlush=flush;quietAc=ac;
        }
        if(age<250000 || age-quietSince<10000)return Result::Wait;
        flags|=timeout|fault;
        return Result::Retry;
    }
};
// The confirmed new scan remains pinned as the front. Keep exclusive
// ownership of the mode gate until the next START or a verified idle
// endpoint. Never rearm AR on top of active scanout.
struct ScanTail {
    bool live;
    U ac,line;
    Fence since;
    template<class Bus> bool idle(Bus &b,U iface,U ctl) const{
        return Kick::terminal(b.read(iface,0x2b0)) &&
               Kick::recognized(b.read(ctl,0x64)) && !b.read(ctl,0x18) &&
               !b.read(ctl,0x1c) && b.read(iface,0xac)-ac==1 &&
               !b.read(iface,0x2c0) && b.read(iface,0x2b4)==1 &&
               b.read(iface,0x288)==Kick::external;
    }
    template<class Bus> bool prepare(Bus &b,U iface,U ctl,Kick &k) const{
        if(!live || b.read(iface,0x2b4)!=1 || b.read(iface,0x288)!=Kick::external ||
           b.read(iface,0x60)!=0x1111 || b.read(iface,0x284)!=9 ||
           b.read(iface,0x28c)!=0xfffffff0 || b.read(iface,0x2c0))return false;
        U wr=b.read(iface,0x2b0);
        if(wr<line || !Kick::active(wr,b.read(ctl,0x64),b.read(ctl,0x1c),
            b.read(ctl,0x18),b.read(iface,0xac),ac-1))return false;
        k.paused=true;
        k.flags=Kick::applied|Kick::continued;
        k.priorAC=ac;
        b.write(ctl,0xd0,1);
        b.barrier();
        return true;
    }
};
// Only a run of actual late receipts on the same source-only route can
// start a trial. Decide using inter-receipt intervals, not poll counts.
// No callback, wait or fabricated fence is generated by the policy.
struct KickPolicy {
    U layers,bits,slow,attempts,fast;
    Fence last;
    U disabled;
    bool broken,fastCarry;
    U select(U n,U mask,Fence now)const{
        if(n<3 || n>8 || (mask&routeBits))return 0;
        if(broken || (disabled&(1u<<n)))return Kick::bypass;
        return layers==n && bits==mask && slow>=6 && now>=last && now-last<100000 ? Kick::applied:0;
    }
    void idle(){
        layers=bits=slow=attempts=fast=0;last=0;fastCarry=false;
    }
    void observe(U n,U mask,U flags,Fence now){
        if(flags&Kick::fault)broken=true;
        if(n<3 || n>8 || (mask&routeBits) || broken){idle();return;}
        const bool previous=fastCarry;
        fastCarry=false;
        if(n!=layers || mask!=bits || now<=last){
            idle();layers=n;bits=mask;last=now;return;
        }
        Fence dt=now-last;last=now;
        if(dt>300000){
            // One WR-busy skip can span four 120 Hz intervals. Keep only
            // partial history after a verified fast stream on this route.
            // Require a fresh slow automatic receipt before selection.
            // No new START, shortened hardware check or synthetic receipt.
            if(previous && slow>=6 && dt<=340000 &&
               flags==(Kick::skipped|Kick::Active) && !(disabled&(1u<<n))){
                slow=5;
                return;
            }
            idle();layers=n;bits=mask;last=now;return;
        }
        if(flags&Kick::applied){
            ++attempts;
            const bool quick=dt>=62500 && dt<110000;
            fast+=quick;
            fastCarry=quick && (flags&Kick::carried) && !(flags&Kick::timeout);
            if(attempts==24){
                if(fast<12)disabled|=1u<<n;
                attempts=fast=0;
            }
        }else if(!flags){
            slow=dt>=125000 && dt<=215000 ? slow+1:0;
        }
    }
};

// A worker can miss the entire successor scan between two observations.
// Preserve the original timeout, AR retry and all pin/route rules. This
// predicate only nominates the policy for re-learning AFTER another scan.
template<class Flight>
bool missedScan280(const Kick &k,const Flight &f,bool broken){
    const auto &a=f.first;
    const auto &b=f.last;
    constexpr U expected=Kick::continued|Kick::applied|Kick::timeout|Kick::fault;
    const U source=f.mask;
    return !broken && k.paused && !k.missed && !k.fromEnd && !k.advancing &&
           (k.flags&0xffff)==expected && f.flags==k.flags && f.state==4 &&
           f.base==k.priorAC && f.base!=~U(0) && f.attempt &&
           !(source&~sourceBits) && (source&3)==3 && (source&~3u) &&
           a.ageUs<8334 && a.start==1 && a.status==0x30 && a.wr && a.wr<3200 &&
           a.flush==source && a.ac==f.base && !a.ar &&
           b.ageUs>=25000 && b.ageUs<50000 && !b.start && b.status==1 &&
           b.wr==3200 && !b.flush && b.ac-f.base==2 && b.ac!=~U(0) && !b.ar &&
           k.quietSince && k.quietAc==b.ac && k.quietCtl==1 &&
           k.quietWr==3200 && !k.quietFlush;
}
struct Recheck280 {
    U attempts,pending,resumed,denied,attempt,serial,baseline,after,ageUs,slot;
    void cancel(){
        if(pending){pending=0;++denied;}
    }
    void arm(U id,U done,U ac,U age,U next,bool ready){
        if(attempts)return;
        ++attempts;attempt=id;serial=done;baseline=ac;ageUs=age;slot=next;
        pending=1;
        if(!ready)cancel();
    }
    // Called only for Accepted + confirmed tickets. No I/O or completion.
    void confirmed(KickPolicy &policy,U id,U done,U next,U ac,bool ready){
        if(!pending)return;
        after=ac;
        if(!ready || !policy.broken || id!=attempt || done!=serial || next!=slot ||
           ac==~U(0) || ac-baseline!=1){
            cancel();return;
        }
        pending=0;
        policy.idle();
        policy.broken=false;
        ++resumed;
    }
};
static_assert(sizeof(Recheck280)==40);
}
