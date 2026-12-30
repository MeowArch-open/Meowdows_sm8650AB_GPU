// Called with the submission gate closed and the passive owner parked.
// The last DMA may have finished while its interrupt was delayed. All
// three original writebacks and the cursor must agree. No OS completion
// callback is legal from here. The OS owns cancellation during TDR.
bool drainForReset(Scheduler &s,Fence tick,U &settled,U &withdrawn){
    if(!s.resetting || s.entering || s.servicing || s.failed || !s.commands)return false;
    auto &c=*s.commands;
    auto &q=c.queue;
    if(!c.hardware || !c.hardware->adapter || q.lost || !q.surface || q.chain ||
       q.recording || q.count>slots || q.head>=slots || s.current>=capacity ||
       s.next>=capacity || U(s.tail)>=capacity || U(s.outstanding)>capacity)return false;
    auto &a=*c.hardware->adapter;
    Lock guard(a);
    bool missing=false;
    if(pm4::retire(q,tick,s.deadline.held?&missing:nullptr)!=pm4::Result::Ready ||
       missing || q.count || q.read!=q.write ||
       q.retired!=q.lastSignal || a.space.lost)return false;
    for(U i=0;i<capacity;i++){
        auto &j=s.jobs[s.current];
        if(j.state!=3)break;
        auto ctx=static_cast<Context *>(j.meta.context);
        U progress=0;
        if(!j.signal || j.signal>q.retired || !ctx || ctx->queued<=0 || !s.outstanding ||
           !ctx->device || ctx->device->adapter!=&a || ctx->namespaceId!=j.meta.namespaceId ||
           !resolveCut(s,j,progress) || !finish(s,j,false))return false;
        retireShaders(s,j.meta);
        ctx->complete(j.meta.serial);
        if(ctx->closing)reap(s,*ctx);
        j.meta.context=nullptr;
        InterlockedDecrement(&ctx->queued);
        InterlockedDecrement(&s.outstanding);
        InterlockedExchange(&j.state,0);
        s.current=(s.current+1)%capacity;
        ++settled;
    }
    if(s.cutSignal || s.current!=s.next)return false;
    U tail=U(s.outstanding);
    if(!yieldTail(s) || s.failed || s.outstanding || s.tail!=LONG(s.current))return false;
    for(const auto &j:s.jobs)if(j.state)return false;
    // Invalidating a ticket does not complete its Windows fence. No old
    // Patch or Submit is allowed to replay across a reset generation.
    for(auto p=&s.clients;p;p=p->next)for(auto &ctx:p->contexts)if(ctx.device){
        if(ctx.queued)return false;
        ctx.parkedCount=ctx.reissued=0;
        ctx.watermark=ctx.issued;
    }
    if(s.deadline.held){
        ++s.deadline.reset;
        s.deadline.held=0;
    }
    withdrawn+=tail;
    return true;
}
