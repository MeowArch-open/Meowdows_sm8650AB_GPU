static const LayerSet &visible(const LayerSet &os);
// Enter only with Windows-assigned, private resources. Never program the
// clock branch or the global interrupt distributor from the display driver.
static bool assigned(Node &n,U base,U size,bool write){
    DXGK_DEVICE_INFO info{};
    if(!n.os.DxgkCbGetDeviceInformation ||
       !NT_SUCCESS(n.os.DxgkCbGetDeviceInformation(n.os.DeviceHandle,&info)))return false;
    auto list=info.TranslatedResourceList;
    if(!list || list->Count!=1)return false;
    auto &l=list->List[0].PartialResourceList;
    for(U j=0;j<l.Count;j++){
        auto &r=l.PartialDescriptors[j];
        if(r.Type==CmResourceTypeMemory && r.u.Memory.Start.QuadPart==base &&
           r.u.Memory.Length==size && (!write || !(r.Flags & CM_RESOURCE_MEMORY_READ_ONLY)) &&
           r.ShareDisposition!=CmResourceShareShared)return true;
    }
    return false;
}
struct RscIO {
    PULONG clocks,regs;
    U saved[4][3];
    bool clock(){return clocks && (READ_REGISTER_ULONG(clocks+3)&0x80000001)==1;}
    U read(U off){return READ_REGISTER_ULONG(regs+off/4);}
    void write(U off,U v){WRITE_REGISTER_ULONG(regs+off/4,v);}
    Fence now(){return state.io.bus->now();}
    void pause(){KeStallExecutionProcessor(8);}
    bool map(Node &n){
        if(!assigned(n,g266::clockPa,pageBytes,false) || !assigned(n,g266::rscPa,8192,true))return false;
        clocks=IO::map(g266::clockPa);
        PHYSICAL_ADDRESS pa{};pa.QuadPart=g266::rscPa;
        regs=static_cast<PULONG>(MmMapIoSpaceEx(pa,8192,PAGE_READWRITE|PAGE_NOCACHE));
        return regs && clocks;
    }
    void close(){
        IO::close(clocks);
        if(regs)MmUnmapIoSpace(regs,8192);
        regs=nullptr;
    }
};
static RscIO rsc;
static g266::Voter voter;
static Fence traffic(const LayerSet &s){
    if(s.bandBytes)return s.bandBytes;
    // The simple path previously charged only linear desktop pixels.
    // Reserve the padded data and flag planes, without assuming a ratio.
    const Fence primary=s.desktopTiled ? g266::desktopLayout.bytes : Fence(width)*height*4;
    if(s.frame.count){
        const auto &img=s.frame.view[s.frame.desktop].image;
        const Fence included=Fence(img.w)*img.h*4+
            (img.ubwc?g266::tiled(img.w,img.h).meta:0);
        return s.plan.readBytes+(primary>included?primary-included:0);
    }
    const Fence extra=Fence(s.layer.size&65535)*(s.layer.size>>16)*4+
           Fence(s.layer.metaPages)*pageBytes;
    return primary+extra;
}
static U extent(const LayerSet &s){
    if(!s.frame.count)return s.dma?s.layer.size:0;
    U w=0;
    for(U i=0;i<s.frame.count;i++)
        if(i!=s.frame.desktop)w+=s.frame.view[i].src.w;
    return w;
}
static g266::Demand275 demand;
static void bandwidth(Fence now){
    auto &r=state;
    if(voter.state!=g266::Voter::Ready && voter.state!=g266::Voter::Sent)return;
    Fence live=traffic(visible(r.live)),incoming=traffic(visible(r.pending));
    voter.service(rsc,now,incoming>live?incoming:live,r.owner->trace.sourceHz);
}
struct FlipStats {
    U count[g266::maxLayers+1],scale,reverse,rgba,positions,content,both,duplicate,positionOnly,unchanged,fixtureFences,fixtureLatches;
};
static FlipStats geometryStats;
static void observe(const LayerSet &old,const LayerSet &next){
    auto &t=geometryStats;
    ++t.count[next.slotsUsed()];
    if(next.frame.count){
        for(U i=0;i<next.frame.count;i++){
            auto &v=next.frame.view[i];
            t.scale+=g266::scaled(v);
            t.reverse+=v.rotation==g266::Rotation::R180;
            t.rgba+=v.image.fmt==g266::Format::RGBA;
        }
    }else if(old.dma && next.dma && !old.frame.count){
        bool moved=old.layer.dst!=next.layer.dst;
        bool flip=old.dma!=next.dma;
        t.positions+=moved;t.content+=flip;t.both+=moved&&flip;
        t.positionOnly+=moved&&!flip;
        t.duplicate+=!moved&&!flip;
        t.unchanged+=!moved&&flip;
    }
}
