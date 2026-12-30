// Passive worker only. The desktop is pinned on its own alias. Neither
// scratch target may be the active scanout, a queued command or a scan copy.
static __declspec(noinline) bool buildFixture(Node &n,LayerSet &out){
    auto &q=n.commands.queue;
    auto &d=n.display;
    auto &v=geometryStats;
    if(!bank.ready || q.count || q.lost || compression.signal || d.copy || extension.parking ||
       state.staged || !extension.front[0] || extension.front[1] || depth() ||
       !g266::pattern(out.frame,out.plan))return false;
    U address[2]{};
    for(U i=0;i<2;++i){
        auto &e=d.entries[i];
        auto a=e.image;
        if(!a || a->pages!=scanPages || !a->leased || a->bytes<g266::fixtureCapacity ||
           !mappedAddress(n.adapter.space,*a,address[i]))return false;
    }
    for(U i=0;i<g266::jobs;i++){
        pm4::Recording rec{};
        if(pm4::beginRecording(q,n.bus.now(),rec)!=pm4::Result::Ready)return false;
        U words=g266::drawJob(q.program,rec.slot,i,address);
        Fence signal=0;
        if(pm4::commitRecording(q,rec,words,signal)!=pm4::Result::Ready)return false;
        while(q.count){
            auto status=pm4::retire(q,n.bus.now());
            if(status!=pm4::Result::Ready && status!=pm4::Result::Pending)return false;
            if(q.count)KeStallExecutionProcessor(5);
        }
        if(q.retired!=signal)return false;
        auto image=d.entries[g266::writer(i)].image;
        image->timeline=n.scheduler.commands;
        image->ready=signal;
        ++v.fixtureFences;
    }
    out.addr[3]=d.entries[0].physical;
    out.addr[2]=d.entries[1].physical;
    out.addr[1]=out.addr[3]+g266::stripOffset;
    return true;
}
