#pragma once
#include "plan.h"

namespace zorn::g266 {
constexpr bool lower278(U w){return w==720 || w==1080;}
// Round endpoints, not sizes. Neighbours must agree even at the mixer seam.
constexpr U edge278(U x,U w){return (x*panelW+w/2)/w;}

// Only the worker rewrites its private copy after checking pins.
// logical is a queue/telemetry key, never a width for the primary SSPP.
inline Reject project278(const Frame &src,U features,Plan &out,Frame *visible=nullptr){
    if(!src.count || src.count>maxLayers || src.desktop>=src.count)return Reject::Count;
    auto &d=src.view[src.desktop];
    const U w=d.image.w,h=d.image.h;
    features &= ~Destination;
    if(w==panelW)return allocate(src,features,out);
    if(!lower278(w) || h!=w*20/9 || d.image.fmt!=Format::BGRA ||
       d.rotation!=Rotation::R0 || d.src.x || d.src.y || d.src.w!=w || d.src.h!=h ||
       d.dst.x || d.dst.y || d.dst.w!=w || d.dst.h!=h)return Reject::Desktop;
    auto layout=check(d,features);
    if(layout!=Reject::None)return layout;
    Frame f=src;
    for(U i=0;i<f.count;++i){
        auto &v=f.view[i];
        if(i==f.desktop){
            v.image={Format::BGRA,panelW,panelH,panelW*4,panelW*panelH*4,0,false,Matrix::Rgb};
            v.dst=v.src={0,0,panelW,panelH};
            continue;
        }
        // The inactive private frame belongs to scaleDesktop. Never use
        // that same storage for rotation scratch or a UBWC conversion.
        if(turn(v.rotation))return Reject::Rotation;
        const Box b=v.dst;
        if(!fits(b,w,h))return Reject::Geometry;
        U x=edge278(b.x,w),y=edge278(b.y,w);
        v.dst={x,y,edge278(b.x+b.w,w)-x,edge278(b.y+b.h,w)-y};
    }
    const auto reason=allocate(f,features,out);
    if(reason!=Reject::None)return reason;
    out.logical=w;
    if(visible)*visible=f;
    return Reject::None;
}
}
