#pragma once
namespace zorn::g267 {
// A timeout is recoverable here only if the actual CP has already stopped
// making memory accesses. Never reset a live power island or replay work.
// Even if the new base can already be read back, a still outstanding
// flush must be confirmed by the panel counter before any alias release.
template<class Panel> bool restoreScan(Panel &p,unsigned gop){
    if(p.pending && !p.settle(p.submittedAt))return false;
    return p.restore() && !p.pending && p.current==gop && p.route(gop);
}
// Keep lifetime counters for the registry, but only depend on events
// delivered since the last arm. A previously healthy IRQ may be silent
// after either a local rearm or a timeout recovery.
struct IrqEpoch {
    using U=unsigned;
    U events,dpcs,panelDpcs,reads,writes;
    static bool newSince(U now,U base,U minimum){
        const U dt=now-base;
        return dt>=minimum && dt<0x80000000u;
    }
    template<class Gpu> void gpuArm(const Gpu &g){
        events=U(g.events);dpcs=U(g.dpcs);
    }
    template<class Gpu> bool gpuReady(const Gpu &g)const{
        return newSince(U(g.events),events,4) && newSince(U(g.dpcs),dpcs,4);
    }
    template<class Panel> void panelArm(const Panel &p){
        reads=U(p.reads);writes=U(p.writes);panelDpcs=U(p.dpcs);
    }
    template<class Panel> bool panelReady(const Panel &p)const{
        return newSince(U(p.reads),reads,2) && newSince(U(p.writes),writes,2) &&
               newSince(U(p.dpcs),panelDpcs,4);
    }
};
struct Timeout {
    using U=unsigned;
    enum Phase:U {Running,Request,Parked,Cleanup,Starting,Failed};
    enum Refusal:U {None,Concurrent,Worker,Busy,Interrupts,Ownership,Dma,Panel,
                    Subtree,Unlink,Changed,Relink,Probe,Verify,Aborted};
    struct Journal {
        U phase,reason,requests,parked,quiet,disconnected,restarted,refused;
        U withdrawn,settled,preempt,doorbell,serial,probe,interrupts,workerSleeps;
    } log;
    static_assert(sizeof(Journal)==64);
    U phase()const{return __atomic_load_n(&log.phase,__ATOMIC_ACQUIRE);}
    bool step(U from,U to){
        return __atomic_compare_exchange_n(&log.phase,&from,to,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    }
    bool reject(U reason){
        if(phase()!=Failed){
            log.reason=reason;
            ++log.refused;
            __atomic_store_n(&log.phase,U(Failed),__ATOMIC_RELEASE);
        }
        return false;
    }
    // Only the passive service thread can acknowledge the request. It
    // remains stopped until the OS has finished unmapping its allocations.
    bool hold(){
        if(phase()==Request)step(Request,Parked);
        return phase()!=Running;
    }
    template<class Device> bool reset(Device &d){
        if(!step(Running,Request))return reject(Concurrent);
        ++log.requests;log.reason=None;
        if(!d.wait() || phase()!=Parked)return reject(Worker);
        ++log.parked;
        if(!d.quiet())return reject(Busy);
        if(!d.owned())return reject(Ownership);
        if(!d.mask())return reject(Interrupts);
        if(!d.idle())return reject(Ownership);
        if(!d.retire())return reject(Dma);
        ++log.quiet;
        if(!d.restore())return reject(Panel);
        if(!d.revoke())return reject(Subtree);
        if(!d.disconnect())return reject(Unlink);
        if(!d.detached() || !d.idle())return reject(Verify);
        ++log.disconnected;
        if(!step(Parked,Cleanup))return reject(Aborted);
        return true;
    }
    template<class Device> bool restart(Device &d){
        if(!step(Cleanup,Starting))return reject(Concurrent);
        if(!d.quiet() || !d.detached() || !d.idle())return reject(Changed);
        if(!d.reconnect())return reject(Relink);
        if(!d.challenge())return reject(Probe);
        if(!d.idle())return reject(Verify);
        if(!d.resume())return reject(Aborted);
        ++log.restarted;
        return step(Starting,Running);
    }
};
}
