// Included from kmd/engine.cpp. Quiescent WDDM recovery for an already
// drained CP. Never power-cycle GX or infer completion from idle alone.
namespace {
struct TimeoutDevice {
    Node &n;
    g267::Timeout::Journal &log;
    bool wait(){
        wake(&n);
        auto start=n.bus.now();
        for(U i=0;i<200 && !n.failed && !n.stopping;++i){
            if(n.timeout267.phase()==g267::Timeout::Parked)return true;
            if(n.bus.now()-start>=1000000)break;
            ++log.workerSleeps;n.bus.sleep();
        }
        return false;
    }
    bool quiet(){
        auto &s=n.scheduler;
        auto &d=n.display;
        auto &r=scanout::state;
        return s.resetting && !s.entering && !s.servicing && !s.failed && !n.failed &&
            !n.stopping && !stopGate266.closing && n.trace.stage==20 && s.display==&d &&
            s.commands==&n.commands && n.commands.hardware==&n.hardware &&
            n.hardware.adapter==&n.adapter && n.panel && r.owner==&n &&
            !d.request && !d.started && !d.copy && !d.source && !n.panel->panel.pending &&
            !r.staged && !r.next && !r.pending.frame.count && !r.pending.dma &&
            !scanout::depth() && !scanout::stream.writing && !scanout::collecting266 &&
            !scanout::compression.signal && !scanout::tail266.live && !scanout::posted266.paused &&
            !scanout::marker.dma && !extension.parking && !extension.resume &&
            !n.nextSource.state && !n.flip.pending && !n.submittedAt && n.preempt!=1 &&
            !n.power.channel.pending && !s.capture && !n.commands.queue.lost &&
            !n.commands.queue.recording && n.adapter.space.ledger && !n.adapter.space.lost;
    }
    bool owned(){
        n.checksLeft=0;
        return owns(&n) && scanout::state.healthy();
    }
    bool mask(){
        // The OS can still run both ISR and DPC callbacks. A failed
        // synchronization must not turn into an unbounded DIRQL spin.
        log.interrupts=U(n.irq.live!=0)|(U(n.panelIrq.live!=0)<<1);
        n.commands.queue.signalIrq=false;
        auto &c=n.callbacks;
        BOOLEAN ok=FALSE;
        if(!c.sync || !NT_SUCCESS(c.sync(c.handle,completion::disarm,&n,0,&ok)) || !ok)return false;
        ok=FALSE;
        if(!NT_SUCCESS(c.sync(c.handle,displayirq::stop,&n,0,&ok)) || !ok)return false;
        if(n.irq.live || n.panelIrq.live || n.irq.reason==7 ||
           (completion::read(completion::mask)&completion::bit))return false;
        if((log.interrupts&2) && (n.bus.read(0,g267::DisplayIrq::en)&g267::DisplayIrq::owned))
            return false;
        auto status=completion::read(completion::status);
        if(status & ~(0x28001u|U(completion::allowed)))return false;
        if(status&completion::bit)completion::write(completion::clear,completion::bit);
        InterlockedExchange(&completion::allowed,0);
        return n.drain268.wait(n);
    }
    bool idle(){
        return !n.stopping && !n.failed && !n.scheduler.failed && !n.irq.live && !n.panelIrq.live &&
               !n.adapter.space.lost && mini::idle(&n);
    }
    bool retire(){
        auto &q=n.commands.queue;
        if(!drainForReset(n.scheduler,n.bus.now(),log.settled,log.withdrawn))return false;
        log.preempt=U(n.preempt);log.serial=q.serial;log.doorbell=q.write;
        // Drop a delayed preemption, never report a fabricated interrupt.
        InterlockedExchange(&n.preempt,0);
        return true;
    }
    bool restore(){
        auto &r=scanout::state;
        auto &p=n.panel->panel;
        auto &d=n.display;
        if(!quiet() || !r.healthy() || d.count!=privateSlots ||
           (d.front!=slots && d.front>=privateSlots) ||
           p.current!=(d.front==slots?screen::gop:p.pa[d.front]) ||
           (extension.front[0] && d.front==slots))return false;
        for(U j=0;j<privateSlots;++j){
            auto state=d.entries[j].state;
            if(j==d.front ? state!=Held : (state!=Available && state!=Blank))return false;
        }
        // The inherited framebuffer is permanently reserved. No GPU blit,
        // CPU readback or release until both physical routes have returned.
        LARGE_INTEGER zero{};
        if(KeWaitForSingleObject(&panelGate266,Executive,KernelMode,FALSE,&zero)!=STATUS_SUCCESS)
            return false;
        bool ok=scanout::route(p.current,r.live);
        if(ok && (r.mixer.active || scanout::primaryScan.compressed))
            scanout::flush(screen::gop,{});
        // Shutdown tolerates a stalled counter on an already routed GOP.
        // TDR cannot release an old scan lease on that weaker evidence.
        if(ok)ok=g267::restoreScan(p,screen::gop) &&
                 !r.mixer.active && !scanout::primaryScan.compressed;
        KeSetEvent(&panelGate266,IO_NO_INCREMENT,FALSE);
        if(!ok)return false;
        if(d.front!=slots){
            Lock guard(n.adapter);
            if(!scanout::latched(n.scheduler,slots))return false;
            InterlockedExchange(&d.entries[d.front].state,Available);
        }
        d.front=slots;
        d.latchedOffset=d.latchedBase=d.requestedBase=d.sourceOffset=0;
        d.pendingId=d.pendingEpoch=0;d.pendingOffset=0;
        for(U j=0;j<privateSlots;++j)p.pa[j]=d.entries[j].physical;
        for(auto o:extension.front)if(o)return false;
        return true;
    }
    bool revoke(){
        Lock guard(n.adapter);
        auto &s=n.adapter.space;
        if(authorize(n.commands,0,nullptr,0)!=pm4::Result::Ready)return false;
        auto &d=s.ledger->domains;
        for(U j=1;j<d.log.banks;++j)if(d.bank[j].owner)d.close(d.bank[j].owner);
        if(!g267::reapBanks(s) || d.active)return false;
        for(U j=0;j<d.log.banks;++j)if(d.bank[j].count || d.bank[j].owner)return false;
        return true;
    }
    bool disconnect(){
        if(!wd::unlinkForReset(n.commands))return false;
        Lock guard(n.adapter);
        return g267::withdrawWindow(n.adapter.space);
    }
    bool detached(){
        return n.adapter.space.withdrawn && !n.scheduler.outstanding && n.display.front==slots && n.panel->panel.route(screen::gop) &&
               scanout::state.healthy() && wd::detachedForReset(n.commands,log.serial,log.doorbell);
    }
    bool reconnect(){
        auto &s=n.adapter.space;
        const Allocation *keep[privateSlots]{};
        if(n.display.count!=privateSlots)return false;
        for(U j=0;j<privateSlots;++j)keep[j]=n.display.entries[j].image;
        if(!g267::auditedWindow(s,keep,privateSlots,scanPages))return false;
        {
            Lock guard(n.adapter);
            if(n.stopping || n.failed || n.scheduler.failed ||
               n.timeout267.phase()!=g267::Timeout::Starting ||
               !g267::restoreWindow(s))return false;
        }
        return wd::relinkForReset(n.commands,log.serial,log.doorbell);
    }
    bool challenge(){
        auto &c=n.commands;
        auto &q=c.queue;
        Fence test=0,start=n.bus.now();
        if(!wd::challengeForReset(c,start,test))return false;
        log.probe=q.serial;
        for(U i=0;i<160 && !n.failed && !n.stopping && !n.scheduler.failed;++i){
            Fence now=n.bus.now();
            auto rc=pm4::retire(q,now);
            if(rc==pm4::Result::Ready)return !q.count && q.read==q.write && q.retired==test &&
               q.lastSignal==test && q.serial==log.serial+1 && q.observed267==15;
            if(rc!=pm4::Result::Pending || now-start>=500000)break;
            n.bus.sleep();
        }
        return false;
    }
    bool resume(){
        if(!quiet() || n.scheduler.outstanding || n.irq.live || n.panelIrq.live ||
           !scanout::state.healthy() || !n.panel->panel.route(screen::gop))return false;
        n.irq.at=0;n.irq.seen=n.irq.dpcs;
        n.panelIrq.armed=0;
        n.checksLeft=0;
        return true;
    }
};
}
NTSTATUS APIENTRY reset267(HANDLE h){
    if(!h || KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_DEVICE_HARDWARE_ERROR;
    auto &n=node(h);
    InterlockedIncrement(&n.health.tdr);
    TimeoutDevice d{n,n.timeout267.log};
    bool start=false;
    if(n.thread && n.trace.stage==20 && !n.stopping && !n.failed){
        Scheduler::Tickets guard(n.scheduler);
        start=!n.scheduler.failed && !n.scheduler.resetting && !stopGate266.closing;
        if(start)InterlockedExchange(&n.scheduler.resetting,1);
    }
    if(start && n.timeout267.reset(d))return STATUS_SUCCESS;
    InterlockedExchange(&n.scheduler.failed,1);
    if(n.thread)wake(&n);
    return STATUS_DEVICE_HARDWARE_ERROR;
}
NTSTATUS APIENTRY restart267(HANDLE h){
    if(!h || KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_DEVICE_HARDWARE_ERROR;
    auto &n=node(h);
    TimeoutDevice d{n,n.timeout267.log};
    if(n.scheduler.resetting && n.timeout267.restart(d)){
        InterlockedExchange(&n.scheduler.resetting,0);
        wake(&n);
        return STATUS_SUCCESS;
    }
    InterlockedExchange(&n.scheduler.failed,1);
    if(n.thread)wake(&n);
    return STATUS_DEVICE_HARDWARE_ERROR;
}
