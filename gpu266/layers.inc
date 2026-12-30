// Nonpaged per-adapter scratch. Only the FIFO producer holding stream.writing
// can resolve deltas. Do not put six WDK attribute records on the kernel stack.
struct LayerScratch {
    LayerSet set;
    Plane2 saved[g266::maxLayers];
    Object *pins[g266::maxLayers];
};
static LayerScratch batch;

static bool box266(RECT r,g266::Box &out) {
    if(r.left<0 || r.top<0 || r.right<=r.left || r.bottom<=r.top)return false;
    out={U(r.left),U(r.top),U(r.right-r.left),U(r.bottom-r.top)};
    return true;
}
static bool describe266(Object &o,const DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES2 &a,g266::View &v) {
    auto &h=o.header;
    const bool yuv=h.format==103;
    const U color=U(a.ColorSpaceType);
    if(a.Flags.Value || a.VideoFrameFormat || a.StereoFormat || a.StereoFlipMode ||
       (yuv ? ((color!=6 && color!=8) || a.Blend.Value) : color!=0) || a.Blend.Value>1 ||
       U(a.Rotation)<1 || U(a.Rotation)>4 ||
       (h.format!=87 && h.format!=28 && !yuv) || (h.flags && h.flags!=primaryImage && h.flags!=paddedImage) ||
       !scanBacking(h,o.image.pages))return false;
    v.image={g266::Format(h.format),h.w,h.h,h.pitch,linearPages(h)*pageBytes,0,false,g266::Matrix::Rgb};
    v.alpha=!!a.Blend.Value;
    v.rotation=g266::Rotation(U(a.Rotation)-1);
    if(yuv){
        if(h.w>1920 || h.h>3200 || h.pitch>4096 || (h.pitch*h.h)%4096)return false;
        v.image.uvOffset=h.pitch*h.h;
        v.image.matrix=color==6?g266::Matrix::Limited601:g266::Matrix::Limited709;
    }
    if(renderOnly(h)){
        auto tile=g266::tiled(h.w,h.h);
        if(!tile || tile.bytes!=o.image.pages*pageBytes)return false;
        v.image.ubwc=true;v.image.bytes=tile.bytes;v.image.pitch=tile.pitch;
    }
    if(g266::turn(v.rotation)){
        // Reserve space for every mandatory turn, including remapped sources.
        // Layout must exactly match the A750 transfer and SSPP fetch layout.
        if(h.format!=28 || (!renderOnly(h) && !g266::canTile(h.w,h.h,h.pitch)))return false;
        auto tile=g266::tiled(h.w,h.h);
        v.image.ubwc=true;v.image.bytes=tile.bytes;v.image.pitch=tile.pitch;
    }
    g266::Box clip{};
    if(!box266(a.SrcRect,v.src) || !box266(a.DstRect,v.dst) || !box266(a.ClipRect,clip) ||
       !g266::fits(v.src,h.w,h.h) || !g266::fits(v.dst,width,height) ||
       clip.x<v.dst.x || clip.y<v.dst.y || !g266::fits(clip,v.dst.x+v.dst.w,v.dst.y+v.dst.h))
        return false;
    if(clip.w!=v.dst.w || clip.h!=v.dst.h){
        g266::Crop src{v.src.x,v.src.y,v.src.w,v.src.h};
        if(!g266::cropPlane(src,v.dst.w,v.dst.h,{clip.x-v.dst.x,clip.y-v.dst.y,clip.w,clip.h},
                            U(v.rotation),yuv))return false;
        v.src={src.x,src.y,src.w,src.h};v.dst=clip;
    }
    return true;
}
static constexpr U panelFeatures=features275;
static bool correctMode275(const g266::Frame &f){
    if(f.desktop>=f.count)return false;
    auto &image=f.view[f.desktop].image;
    if(image.w==width && image.h==height)return !panelStats.logicalW || panelStats.logicalW==width;
    return g266::lower278(image.w) && panelStats.logicalW==image.w && panelStats.logicalH==image.h;
}
static bool add266(g266::Frame &f,Object &o,const DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES2 &a) {
    if(f.count>=g266::maxLayers)return false;
    auto &v=f.view[f.count];
    if(!describe266(o,a,v))return false;
    if(v.image.ubwc && !renderOnly(o.header)){
        U bytes=v.image.bytes;
        for(U j=0;j<f.count;j++)if(f.view[j].image.ubwc && g266::turn(f.view[j].rotation))bytes+=f.view[j].image.bytes;
        if(bytes>scanPages*pageBytes)return false;
    }
    if(f.desktop==g266::maxLayers && (native(o) || logical275(o)) && v.dst.w==o.header.w && v.dst.h==o.header.h &&
       !g266::scaled(v) && v.rotation==g266::Rotation::R0)f.desktop=f.count;
    ++f.count;
    return true;
}
static bool extended266(const DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES2 &a) {
    auto s=a.SrcRect,d=a.DstRect;
    return a.Rotation!=D3DDDI_ROTATION_IDENTITY || (LONG64(s.right)-s.left!=LONG64(d.right)-d.left) ||
           (LONG64(s.bottom)-s.top!=LONG64(d.bottom)-d.top);
}
static __declspec(noinline) bool check266(Node &n,DXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT2 &a) {
    if(!bank.ready || a.PlaneCount<2 || a.PlaneCount>g266::maxLayers)return false;
    g266::Frame f{};g266::Plan plan{};
    f.desktop=g266::maxLayers;f.hz=120;
    for(U z=a.PlaneCount;z;--z){
        U i=0;
        while(i<a.PlaneCount && a.pPlanes[i].LayerIndex!=z-1)++i;
        if(i==a.PlaneCount)return false;
        auto &p=a.pPlanes[i];
        for(U k=0;k<a.PlaneCount;k++)if(k!=i && p.hAllocation==a.pPlanes[k].hAllocation)return false;
        auto o=lookup(n,p.hAllocation);
        if(!o || p.VidPnSourceId || primary(n.scheduler,o->image) || !add266(f,*o,p.PlaneAttributes)){
            a.ReturnInfo.FailingPlane=i;
            return false;
        }
    }
    // Count fully parsed NV12 requests, including planner refusals.
    for(U i=0;i<f.count;++i)if(f.view[i].image.fmt==g266::Format::NV12)
        nv268.record(f.view[i],g268::Video::Checked);
    if(!correctMode275(f) || g266::project278(f,panelFeatures,plan)!=g266::Reject::None)return false;
    InterlockedIncrement(&geometry275.support[modeIndex275(plan.logical)]);
    routes276.record(0,f);
    observe266(osPlanes.supported,f);
    return true;
}
static __declspec(noinline) NTSTATUS set266(Node &n,const DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY2 &a){
    using namespace g266;
    auto &work=batch;
    RtlZeroMemory(&work,sizeof(work));
    auto &set=work.set;
    auto &f=set.frame;f.desktop=maxLayers;f.hz=120;
    auto reject=[&](U reason){
        for(auto o:work.pins)if(o)releaseScan(*o);
        InterlockedIncrement(&state.stats.rejects);
        InterlockedIncrement(&updates.rejected);
        InterlockedExchange(&updates.lastFailure,reason);
        InterlockedExchange(&stream.writing,0);
        return STATUS_NOT_SUPPORTED;
    };
    if(!bank.ready || a.PlaneCount>maxLayers)return reject(40);
    const Plane2 *byZ[maxLayers]{};
    for(U i=0;i<a.PlaneCount;i++){
        auto &p=a.pPlanes[i];
        if(p.LayerIndex>=maxLayers || byZ[p.LayerIndex])return reject(41);
        byZ[p.LayerIndex]=&p;
    }
    // Record the original request, before omitted layers are retained.
    if(a.Flags.FlipOnNextVSync && !a.Flags.ModeChange && !a.Flags.SharedPrimaryTransition){
        for(U i=0;i<a.PlaneCount;i++){
            if(!a.pPlanes[i].Enabled){set.delta=0;break;}
            set.delta|=1u<<a.pPlanes[i].LayerIndex;
        }
    }
    if(!a.Flags.ModeChange && stream.latest.layers.planes){
        for(U i=0;i<maxLayers;i++)
            if(!byZ[i] && retain(i,work.saved[i]))byZ[i]=&work.saved[i];
    }
    // VidSchiProcessIsrVSync packs the enabled entries as received.
    // VidSchiIsExpectedVSyncCookie consumes them by ascending mask bit.
    // Separate this top-first report from the bottom-first DPU walk.
    for(U z=0;z<maxLayers;z++)
        if(byZ[z])describe(set.report[set.planes++],*byZ[z]);
    U base=0,offset=0;
    for(U z=maxLayers;z;--z){
        if(!byZ[z-1])continue;
        auto &p=*byZ[z-1];
        if(!p.Enabled)continue;
        U page=0;
        if(p.AllocationSegment!=1 || !segmentOffset(Page(p.AllocationAddress.QuadPart),page))return reject(42);
        auto o=lookup(n,p.hAllocation);
        if(!o)return reject(43);
        for(auto pin:work.pins)if(pin==o)return reject(44);
        if(!reserveQueued(*o))return reject(45);
        U i=f.count;
        work.pins[i]=o;
        set.token[z-1]=p.hAllocation;
        set.z[i]=z-1;
        set.object[i]=o;
        if(o->handle!=p.hAllocation || o->image.first*pageBytes!=page ||
           primary(n.scheduler,o->image) ||
           (!(o->image.ready && o->image.timeline==n.scheduler.commands) &&
             !(o->header.format==103 && !o->image.ready && !o->image.timeline)) ||
           !add266(f,*o,p.PlaneAttributes))return reject(46);
        if(f.desktop==i){
            offset=page;
            base=Page(p.AllocationAddress.QuadPart)>=window?window:0;
        }
    }
    if(f.count==1)f.view[0].alpha=false;
    if(!correctMode275(f))return reject(47);
    auto reason=project278(f,panelFeatures,set.plan);
    if(reason!=Reject::None)return reject(50+U(reason));
    if(f.count==1){
        // Return to the inherited VIG pair. Keep the disable reports.
        f={};set.plan={};
    }else{
        routes276.record(1,f);
        InterlockedIncrement(&geometry275.submitted[modeIndex275(set.plan.logical)]);
        set.dma=work.pins[f.desktop==0?1:0];
        set.layer.below=f.desktop!=0;
    }
    if(set.planes>a.PlaneCount){
        InterlockedIncrement(&updates.preserved);
        InterlockedIncrement(&panelStats.partial);
    }
    observe266(osPlanes.accepted,f);
    InterlockedIncrement(&updates.accepted);
    publish(n,*work.pins[f.desktop],base,offset,set);
    InterlockedIncrement(&n.flip.requests);
    InterlockedCompareExchange64(&n.submittedAt,LONG64(n.bus.now()),0);
    if(!InterlockedExchange(&n.flip.pending,1))n.callbacks.dpc(n.callbacks.handle);
    return STATUS_SUCCESS;
}
