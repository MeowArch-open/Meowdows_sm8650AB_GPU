#pragma once
namespace zorn::g268 {
// All producers masked before calling this routine. A DPC may already
// have exchanged pending to zero without having published its receipt.
struct Drain {
    volatile LONG running;
    unsigned waited,expired,drained;
    template<class Device>
    bool wait(Device &n){
        auto start=n.bus.now();
        for(unsigned i=0;;++i){
            if(n.failed || n.stopping || n.scheduler.failed || !n.scheduler.resetting ||
               n.irq.live || n.panelIrq.live)return false;
            if(!n.irq.pending && !n.panelIrq.pending && !n.flip.pending &&
               !InterlockedCompareExchange(&running,0,0)){
                ++drained;return true;
            }
            if(i>=10 || n.bus.now()-start>=50000){++expired;return false;}
            ++waited;n.bus.sleep();
        }
    }
};
static_assert(sizeof(Drain)==16);
}
