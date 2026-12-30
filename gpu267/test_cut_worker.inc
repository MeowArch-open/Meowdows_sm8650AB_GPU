// ARM64 WDDM replay. Use the live allocation and the scheduler's existing
// SubmitCommand, substituting a marker-only encoder for the GPU. test_draw.py
// separately checks all the actual encoder packets from the driver DLL.
{
    auto oldEncode=scheduler.encode;
    volatile LONG request=0;
    scheduler.preempt=&request;
    const g267::Cut *encoding=nullptr;
    scheduler.cutEncoder=&encoding;
    scheduler.encode=+[](void *,Fence,const Programs &,const List &l,const Binding *,
                         const Header *const *,U,volatile U *dst,U)->U{
        if(l.operations!=3 || !*scheduler.cutEncoder)return 0;
        dst[0]=0x70100000;
        return 1;
    };
    constexpr U preceding=0;
    for(U n267=0;n267!=preceding;n267++){
        b={};
        CHECK(b.begin(1) && b.add(Kind::Fill,{0,0,1440,3200},0,0,0,0xff102030)==Added::Ok);
        CHECK(prepare(client,120+n267));
    }
    b={};
    CHECK(b.begin(1) && b.add(Kind::Fill,{0,0,1440,3200},0,0,0,0xff102030)==Added::Ok);
    CHECK(prepare(client,106));
    auto &m=scheduler.jobs[(scheduler.current+preceding)%capacity].meta;
    auto z=adapter.views[ULONG_PTR(local[0])&4095].object;
    auto savedHeader=z->header;
    CHECK(z->scan==1 && !z->image.leased);
    // The preceding display fixture is disconnected. Reuse its pages
    // for a private BGRA texture with MPO capability and no active pin.
    z->header={wd::resourceMagic,1440,3200,5760,87,0,0,0,0};
    CHECK(z->scan==1 && z->opens==1);
    CHECK(wd::validHeader(z->header));
    m.command.magic=graphics;m.command.operations=3;m.command.payload.size=4;
    m.modules=1;m.keys[0]=1024;
    auto &shader=scheduler.shaders[0];
    CHECK(!shader.code);
    shader.owner=client.namespaceId;
    shader.state=(LONG64(1024)<<32)+(1u<<30)+1;
    shader.code=&shader;
    static Metadata same;
    same=m;same.prepared=0x33434d44;
    DXGKARG_SUBMITCOMMAND replay{};
    replay.hContext=&client;replay.Flags.Resubmission=1;
    replay.DmaBufferSize=pageBytes;
    replay.DmaBufferSubmissionEndOffset=72;
    replay.pDmaBufferPrivateData=&same;
    replay.DmaBufferPrivateDataSize=replay.DmaBufferPrivateDataSubmissionEndOffset=sizeof same;
    const U before=completions+preceding;
    for(U index=0;index<3;++index){
        U base267=cp[7];
        const U older=index?0:preceding;
        CHECK(service(scheduler,q.lastTick+1) && q.count==older+1 && !encoding &&
              scheduler.cutSignal==q.lastSignal && scheduler.cut.skip==index);
        U head267=cp[7];
        auto p267=scheduler.cut.memory(q.program.cpu);
        CHECK(p267[0]==1 && !p267[16+index]);
        p267[16+index]=q.serial;
        request=2;
        CHECK(service(scheduler,q.lastTick+1) && !p267[0] && cp[7]==head267 &&
              q.count==older+1 && completions==before-older && client.queued==LONG(older+1));
        for(U k=0;k!=older;k++){
            ack(base267, 3);base267=(base267+pm4::step)&pm4::mask;cp[6]=base267;
            CHECK(service(scheduler,q.lastTick+1) && completions==before-older+k+1 &&
                  fences[completions-1]==120+k && !z->image.ready && z->image.leased &&
                  q.count==older-k && !scheduler.failed && scheduler.cutSignal==q.lastSignal);
        }
        ack(base267,2);cp[6]=head267;
        CHECK(service(scheduler,q.lastTick+1) && q.count && completions==before);
        ack(base267,3);
        CHECK(service(scheduler,q.lastTick+1) && !q.count && !scheduler.cutSignal &&
              cp[7]==head267 && !client.queued && !scheduler.outstanding);
        request=0;
        if(index==2)break;
        CHECK(!z->image.ready && !z->image.leased && z->image.timeline==&commands);
        CHECK(completions==before && client.finished<same.serial &&
              client.parkedCount==1 && client.done[0]==index+1 &&
              !client.reissued && !scheduler.failed);
        replay.SubmissionFenceId=107+index;
        CHECK(!ddi.DxgkDdiSubmitCommand(&adapter,&replay) && client.reissued==1);
        CHECK(ddi.DxgkDdiSubmitCommand(&adapter,&replay)==STATUS_INVALID_PARAMETER);
    }
    CHECK(z->image.ready==q.retired && !z->image.leased);
    const auto &cuts=scheduler.cuts;
    CHECK(completions==before+1 && fences[before]==108 && !client.parkedCount &&
          !client.reissued && client.finished==same.serial && cuts.armed==3 &&
          cuts.stops==3 && cuts.late==1 && cuts.paused==2 && cuts.resumed==2 &&
          cuts.skipped==3 && cuts.full==1 && cuts.fault==0);
    CHECK((shader.state&0x3fffffff)==0);
    shader.state=0;shader.code=nullptr;shader.owner=0;
    CHECK(z->scan==1);
    z->header=savedHeader;
    scheduler.preempt=nullptr;scheduler.cutEncoder=nullptr;scheduler.encode=oldEncode;
}
