#pragma once
#include "plan.h"
#include "seam.h"

namespace zorn::g266 {
// All timestamps at this boundary are interrupt time in 100 ns units.
// The old scan remains leased until the original AC + CTL + route test.
struct Trace {
    U tag,done,ctlUs,mdpUs,acUs,rdUs,mdpHits,rdHits,ctlFirst,mdpFirst;
    U acFirst,late,early,skipped,acDelta,mdpDelta,rdDelta,wrZero,wr,ar;
    U ac,mdp,rd,fetch,shape,peakBytes,boosts,fast,stale,config;
};
static_assert(sizeof(Trace)==120);
inline U crossings(const Plan &p){
    U n=0;
    for(U i=0;i<p.count;i++){
        const auto &q=p.pipe[i];
        if(q.id>2) n+=across(q.dst.x,q.dst.w);
    }
    return n;
}
struct Cadence {
    Trace log;
    U baseAc,baseMdp,baseRd,seen,ctlAt,mdpAt,acAt,rdAt;
    bool active,signalled,eligible;
    Fence start,previous;
    U lateRun,fastRun;
    bool urgent;
    bool configured()const{return log.config==0x80000001 || log.config==1;}
    void feedback(bool slow){
        if(slow){
            fastRun=0;
            if(lateRun<2)++lateRun;
            if(lateRun==2)urgent=true;
        }else{
            lateRun=0;
            if(fastRun<16)++fastRun;
            if(fastRun==16)urgent=false;
        }
    }
    void idle(){
        active=false;previous=0;lateRun=fastRun=0;urgent=false;
    }
    static constexpr U tag=0x36363243;
    static constexpr U ctlBit=1, mdpBit=2, acBit=4, rdBit=8;
    void begin(Fence now,U ac,U mdp,U rd,U cfg,bool same){
        active=true;start=now;baseAc=ac;baseMdp=mdp;baseRd=rd;
        seen=ctlAt=mdpAt=acAt=rdAt=0;
        signalled=false;
        eligible=same && cfg==0x80000001 && previous && now>=previous;
        log.config=cfg;
    }
    // Observe the old front at most once per in-flight flip. A valid pulse
    // needs both independent edges, an outstanding flush and no AC change.
    // Never extrapolate ticks after stalls, mode changes or counter resets.
    bool sample(Fence now,U flush,U ac,U mdp,U rd,bool allow){
        if(!active || now<start)return false;
        U age=U((now-start)/10);
        U dm=mdp-baseMdp, dr=(rd-baseRd)&65535;
        if(!flush && !(seen&ctlBit)){seen|=ctlBit;ctlAt=age;}
        if(dm && dm<=32 && !(seen&mdpBit)){seen|=mdpBit;mdpAt=age;}
        if(dr && dr<=32 && !(seen&rdBit)){seen|=rdBit;rdAt=age;}
        if(ac!=baseAc && !(seen&acBit)){seen|=acBit;acAt=age;}
        if(dm>1 || dr>1 || !flush || ac!=baseAc)eligible=false;
        if(!eligible || signalled || dm!=1 || dr!=1 || !allow ||
           now<previous || now-previous<70000 || now-previous>112000 ||
           age>10500 || (mdpAt>rdAt?mdpAt-rdAt:rdAt-mdpAt)>1600)return false;
        signalled=true;
        return true;
    }
    void finish(Fence now,U ac,U mdp,U rd,U wr,U ar,U fetch,U shape){
        if(!active)return;
        active=false;previous=now;
        ++log.done;log.tag=tag;
        log.ctlUs+=ctlAt;log.acUs+=acAt;
        if(seen&mdpBit){log.mdpUs+=mdpAt;++log.mdpHits;}
        if(seen&rdBit){log.rdUs+=rdAt;++log.rdHits;}
        log.ctlFirst+=ctlAt+1000<acAt;
        log.acFirst+=acAt+1000<ctlAt;
        log.mdpFirst+=(seen&mdpBit) && mdpAt+1000<acAt;
        log.late+=now-start>=120000;
        if(configured() && (shape>>16 & 255)>=3)
            feedback(now-start>=120000);
        else {lateRun=fastRun=0;urgent=false;}
        log.acDelta+=ac-baseAc;
        if(mdp-baseMdp<=32)log.mdpDelta+=mdp-baseMdp;
        else ++log.stale;
        if(((rd-baseRd)&65535)<=32)log.rdDelta+=(rd-baseRd)&65535;
        else ++log.stale;
        log.ac=ac;log.mdp=mdp;log.rd=rd;
        log.wrZero+=!wr;log.wr=wr;log.ar=ar;
        log.fetch=fetch;log.shape=shape;
    }
};

// Estimate the most expensive active band, not the sum of all windows'
// bounding boxes. For a fixed set of rectangles the maximum begins at a
// top edge. Include the physical pitch and flag rows of tiled buffers.
inline Fence scanBudget(const Frame &f,const Plan &p,Fence actual){
    if(f.count<2 || f.count>maxLayers || f.desktop>=f.count ||
       !actual || !p.count || p.count>maxPipes)return actual;
    Fence peak=0;
    for(U i=0;i<f.count;i++){
        U line=f.view[i].dst.y;
        Fence bytes=0;
        for(U j=0;j<f.count;j++){
            const auto &v=f.view[j];
            if(!v.dst.h || line<v.dst.y || line-v.dst.y>=v.dst.h)continue;
            auto l=v.image.ubwc?tiled(v.image.w,v.image.h):Surface{};
            Fence row=Fence(v.src.w)*4;
            if(v.image.fmt==Format::NV12){
                // An active luma row can fetch a full interleaved UV row.
                // Use both bursts at crop boundaries, not four RGBA bytes.
                U end=roundTo(v.src.x+v.src.w,64);
                row=Fence(end-(v.src.x&~63u))*2;
            }else if(l){
                // Round both crop edges out to tile boundaries. Never
                // charge more than the physical row, even on split fetch.
                U end=roundTo(v.src.x+v.src.w,64);
                row=Fence(end-(v.src.x&~63u))*4;
                if(row>l.pitch)row=l.pitch;
                row+=ceilDiv(l.meta,v.image.h);
            }
            bytes+=ceilDiv(row*v.src.h,v.dst.h);
        }
        if(bytes>peak)peak=bytes;
    }
    Fence band=peak*panelH;
    // Keep the validated MM0 encoding, cap extra headroom at 2x the
    // original reservation. Do not change other clocks or RSC domains.
    if(band>actual*2)band=actual*2;
    return band>actual && vote(band,f.hz)?band:actual;
}
}
