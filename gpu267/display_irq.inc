// Both level lines use message zero. Check both devices independently.
// Serialize ownership of the MMIO page across the ISR and StopDevice.
namespace { static bool idleRetraceReady(Node &); }
namespace displayirq {
using Irq=g267::DisplayIrq;
static bool resources(Node &n){
    DXGK_DEVICE_INFO info{};
    if(!panelAssigned || !n.os.DxgkCbGetDeviceInformation ||
       !NT_SUCCESS(n.os.DxgkCbGetDeviceInformation(n.os.DeviceHandle,&info)))return false;
    auto list=info.TranslatedResourceList;
    if(!list || list->Count!=1)return false;
    auto &l=list->List[0].PartialResourceList;
    U count=0,first=0;
    for(U j=0;j<l.Count;j++){
        auto &r=l.PartialDescriptors[j];
        if(r.Type!=CmResourceTypeInterrupt)continue;
        if(r.ShareDisposition==CmResourceShareShared ||
           (r.Flags&(CM_RESOURCE_INTERRUPT_MESSAGE|CM_RESOURCE_INTERRUPT_LATCHED)) ||
           !r.u.Interrupt.Vector || r.u.Interrupt.Vector==first)return false;
        if(!count)first=r.u.Interrupt.Vector;
        ++count;
    }
    n.panelIrq.vectorCount=count;
    return count==2;
}
static BOOLEAN NTAPI start(void *ctx){
    auto &n=node(ctx);
    auto &i=n.panelIrq;
    if(n.stopping || !n.bus.base[0] || i.live)return FALSE;
    n.epoch267.panelArm(i);
    i.seen=U(i.dpcs);
    InterlockedExchange(&i.burst,0);
    n.panel274.clear();
    if(!i.arm(n.bus))return FALSE;
    InterlockedExchange(&i.live,1);
    return TRUE;
}
static BOOLEAN NTAPI stop(void *ctx){
    auto &n=node(ctx);
    auto &i=n.panelIrq;
    const auto was=InterlockedCompareExchange(&i.live,0,1);
    if(was==2)return FALSE;
    if(was==1 && !n.panel274.gap.masked){i.mask(n.bus);++i.drained;}
    n.panel274.gap.masked=0;
    return TRUE;
}
static void close(Node &n){
    if(!n.panelIrq.live)return;
    BOOLEAN ok=FALSE;
    auto &c=n.callbacks;
    if(!c.sync || !NT_SUCCESS(c.sync(c.handle,stop,&n,0,&ok)) || !ok)
        while(!stop(&n))YieldProcessor();
}
static BOOLEAN isr(Node &n){
    auto &i=n.panelIrq;
    if(InterlockedCompareExchange(&i.live,2,1)!=1)return FALSE;
    if(n.panel274.gap.masked){InterlockedExchange(&i.live,1);return FALSE;}
    U hit=i.service(n.bus);
    if(hit){
        if(hit&Irq::readPtr)InterlockedIncrement(&i.reads);
        if(hit&Irq::writePtr)InterlockedIncrement(&i.writes);
        if(InterlockedIncrement(&i.burst)>16)i.reason=Irq::Storm;
    }
    if(i.reason){
        i.mask(n.bus);
        InterlockedExchange(&i.live,0);
        return hit!=0;
    }
    if(hit && !InterlockedExchange(&i.pending,1))
        n.callbacks.dpc(n.callbacks.handle);
    InterlockedExchange(&i.live,1);
    return hit!=0;
}
static void dpc(Node &n){
    auto &i=n.panelIrq;
    if(!i.pending)return;
    InterlockedIncrement(&n.panel274.delivering);
    if(InterlockedExchange(&i.pending,0) && !n.stopping){
        InterlockedIncrement(&i.dpcs);
        KeSetEvent(&n.event,IO_NO_INCREMENT,FALSE);
    }
    InterlockedDecrement(&n.panel274.delivering);
}
// A frame-counter jump may be the worker returning from a long scheduling
// gap. Never accept a jump, the ISR or a DPC as a latch/fence receipt.
static bool canRetry274(Node &n,U drains=0){
    auto &i=n.panelIrq;
    return panelAssigned && n.bus.base[0] && n.callbacks.dpc && !n.stopping &&
           !n.failed && !n.scheduler.failed && !n.scheduler.resetting &&
           !stopGate266.closing && !rateWaiters266 && !n.preempt &&
           n.trace.stage==20 && n.display.enabled && !n.display.started &&
           !n.display.request && !n.flip.pending && !i.busy && !i.reason &&
           i.vectorCount==2 && i.armed==1 && i.drained==drains && !i.original &&
           i.enabled==Irq::owned;
}
static BOOLEAN NTAPI retry274(void *ctx){
    auto &n=node(ctx);
    auto &i=n.panelIrq;
    auto &p=n.panel274;
    auto &r=p.log;
    // Synchronization with ISR does not imply synchronization with DPC.
    // Pin the same live gate as the ISR and check for a pending handoff.
    const LONG state=InterlockedCompareExchange(&i.live,2,1);
    if(state==2){++r.busy;return TRUE;}  // ISR in flight on the other line
    if(state!=1)return FALSE;
    if(i.pending || p.delivering || U(i.dpcs)!=i.seen){
        ++r.busy;
        InterlockedExchange(&i.live,1);
        return TRUE;
    }
    const U ac=n.bus.read(0,0xac);
    r.confirmAc=ac;
    const U delta=ac-p.start;
    if(delta<2 || delta>=0x80000000u || ac==~U(0)){
        ++r.busy;
        InterlockedExchange(&i.live,1);
        return TRUE;
    }
    // Only the existing, untouched enable mask is eligible. Fall back to
    // the ordinary close path on a foreign configuration or invalid MMIO.
    r.priorEnable=n.bus.read(0,Irq::en);
    r.priorStatus=n.bus.read(0,Irq::status);
    if(r.priorEnable!=Irq::owned || r.priorStatus==~U(0)){
        i.reason=r.priorEnable!=Irq::owned?Irq::Changed:Irq::Invalid;
        InterlockedExchange(&i.live,1);
        return FALSE;
    }
    if(!canRetry274(n) || !p.eligible || r.attempts){
        ++r.deferred;
        InterlockedExchange(&i.live,1);
        return TRUE;
    }
    ++r.attempts;
    // DPCs may have arrived between the first suspect interval and rearm.
    // The following probation must use the synchronized rearm baseline.
    r.priorDpcs=i.seen;
    i.mask(n.bus);
    ++i.drained;
    if(i.reason || n.bus.read(0,Irq::en)!=0 || n.stopping || n.scheduler.resetting ||
       n.failed || n.scheduler.failed || stopGate266.closing || rateWaiters266){
        if(!i.reason)i.reason=Irq::Changed;
        InterlockedExchange(&i.live,0);
        return FALSE;
    }
    n.epoch267.panelArm(i);
    i.seen=U(i.dpcs);
    InterlockedExchange(&i.burst,0);
    i.armed=0;
    if(!i.arm(n.bus)){
        InterlockedExchange(&i.live,0);
        return FALSE;
    }
    p.clear();
    p.probing=1;
    ++r.rearmed;
    InterlockedExchange(&i.live,1);
    return TRUE;
}
static void abandon274(Node &n){
    auto &i=n.panelIrq;
    auto &p=n.panel274;
    if(!i.reason){++i.lost;i.reason=Irq::Lost;}
    ++p.log.fallback;
    p.clear();
    close(n);
}
// Once only, after an immediate rearm produced no DPC and both RD/WR
// flags have latched again. Separate mask and arm using actual AC changes.
// No busy wait at DIRQL and no synthetic event or release.
static BOOLEAN NTAPI gapSync279(void *ctx){
    auto &n=node(ctx);
    auto &i=n.panelIrq;
    auto &p=n.panel274;
    auto &g=p.gap;
    const LONG state=InterlockedCompareExchange(&i.live,2,1);
    if(state!=1)return state==2;
    const auto done=[&](bool ok){InterlockedExchange(&i.live,1);return BOOLEAN(ok);};
    if(i.pending || p.delivering || U(i.dpcs)!=i.seen)return done(!g.masked);
    if(!p.probing || p.log.confirmed || p.log.rearmed!=1 || i.seen!=p.log.priorDpcs ||
       g.rearmed || !canRetry274(n,1+g.masked))return done(false);
    const U ac=n.bus.read(0,0xac),dt=ac-(g.masked?g.start:p.start);
    if(ac==~U(0) || dt<2 || dt>=8)return done(false);
    const U mask=n.bus.read(0,Irq::en),flags=n.bus.read(0,Irq::status);
    if(flags==~U(0) || mask!=(g.masked?0:Irq::owned))return done(false);
    if(!g.masked){
        if(g.attempts || (flags&Irq::owned)!=Irq::owned)return done(false);
        ++g.attempts;
        g.flags=flags;
        i.mask(n.bus);
        ++i.drained;
        if(i.reason || n.bus.read(0,Irq::en)!=0)return done(false);
        g.start=ac;
        g.masked=1;
        return done(true);
    }
    g.end=ac;
    g.stale=flags;
    n.epoch267.panelArm(i);
    InterlockedExchange(&i.burst,0);
    i.armed=0;
    if(!i.arm(n.bus))return done(false);
    g.masked=0;
    ++g.rearmed;
    p.clear();
    p.probing=1;
    return done(true);
}
static void gap279(Node &n,U ac){
    auto &p=n.panel274;
    auto &g=p.gap;
    const U dt=ac-(g.masked?g.start:p.start);
    if(ac!=~U(0) && dt<2)return;
    if(ac!=~U(0) && dt<8){
        if(!canRetry274(n,1+g.masked) || !idleRetraceReady(n))return;
        if(g.masked && ac==p.lastFrame)return;
        p.lastFrame=ac;
        ++g.checks;
        auto &c=n.callbacks;
        BOOLEAN ok=FALSE;
        if(c.sync && NT_SUCCESS(c.sync(c.handle,gapSync279,&n,0,&ok)) && ok)return;
    }
    ++g.refused;
    abandon274(n);
}
static void monitor274(Node &n){
    auto &i=n.panelIrq;
    auto &p=n.panel274;
    auto &r=p.log;
    if(i.live!=1 || !n.display.enabled || !n.bus.base[0])return;
    const U ac=n.bus.read(0,0xac);
    if(p.gap.masked){gap279(n,ac);return;}
    if(ac==~U(0))return;
    if(i.progress(ac)){
        if(p.active){++r.late;p.active=p.eligible=0;}
        if(p.probing && n.epoch267.panelReady(i) && i.healthy()){
            if(p.gap.rearmed)++p.gap.confirmed;
            ++r.confirmed;r.afterDpcs=U(i.dpcs);p.probing=0;
        }
        return;
    }
    if(!p.active){
        p.eligible=!r.attempts && i.healthy() && n.epoch267.panelReady(i);
        p.start=p.lastFrame=ac;
        p.active=1;
        ++r.suspects;
        if(r.suspects==1){r.firstAc=ac;r.priorDpcs=i.seen;}
        // Suppress IRQ pacing until fresh RD, WR and DPC observations.
        // Work is still driven by the ordinary bounded verifier.
        n.epoch267.panelArm(i);
        i.qualified=0;
        return;
    }
    const U delta=ac-p.start;
    if(delta<2 || delta>=0x80000000u || ac==p.lastFrame)return;
    p.lastFrame=ac;
    if(i.pending || p.delivering || i.live!=1 || U(i.dpcs)!=i.seen){
        ++r.busy;
        if(delta<8 || U(i.dpcs)!=i.seen)return;
        abandon274(n);return;
    }
    if(p.probing && r.rearmed==1 && !r.confirmed && !p.gap.attempts &&
       (r.priorStatus&Irq::owned)==Irq::owned && i.seen==r.priorDpcs){
        gap279(n,ac);return;
    }
    if(!p.eligible || r.attempts || delta>=8){
        abandon274(n);return;
    }
    // No new wait, timer, or polling loop. Limit admission to the normal
    // idle worker boundary and at most one sync per observed AC value.
    if(!canRetry274(n) || !idleRetraceReady(n)){++r.deferred;return;}
    BOOLEAN ok=FALSE;
    auto &c=n.callbacks;
    ++r.syncs;
    if(!c.sync || !NT_SUCCESS(c.sync(c.handle,retry274,&n,0,&ok)) || !ok){
        ++r.failed;
        abandon274(n);
    }
}
static void update(Node &n){
    auto &i=n.panelIrq;
    if(i.reason || n.stopping || n.failed || n.scheduler.failed){close(n);return;}
    if(!i.armed){
        if(i.pending || n.trace.stage!=20 || n.display.flips<3 || !n.display.enabled)return;
        auto &c=n.callbacks;
        if(!c.sync || !c.dpc || !resources(n)){i.reason=Irq::Resources;return;}
        BOOLEAN ok=FALSE;
        if(!NT_SUCCESS(c.sync(c.handle,start,&n,0,&ok)) || !ok){
            if(!i.reason)i.reason=Irq::Sync;
            close(n);
        }
        return;
    }
    InterlockedExchange(&i.burst,0);
    // observed can still refer to the previous flip during arm.
    monitor274(n);
}
}
