#pragma once
#include "target.h"

namespace zorn::g266 {
// One trusted shader draw into a previously initialized private target.
// Source and destination are distinct, permanently leased scan allocations.
// A slot owns its state until CP, RB and cache completion. Shared graphics
// state, the linear VidMm representation and user allocations stay intact.
inline U blendTarget(const pm4::Program &p,U slot,Target dst,U src,const Op &op){
    constexpr U w=960,h=544,dim=w|(h<<15),pitch=0x20000000|(4*w<<7);
    const auto s=dst.checked();
    if(!s || dst.w!=w || dst.h!=h || dst.capacity!=pm4::planeBytes ||
       p.width!=1440 || p.height!=3200 || !p.cpu || slot>=slots ||
       op.kind!=Kind::Over || op.src!=layer || op.dst || op.rgba ||
       op.to.w>w || op.to.h>h || op.to.x>w-op.to.w || op.to.y>h-op.to.h ||
       op.sx>w-op.to.w || op.sy>h-op.to.h)return 0;
    pm4::Inputs input{};
    input.count=1;input.addresses[0]=src;
    // encodeSurface verifies both full allocation ranges and disjointness.
    U count=pm4::encodeSurface(p,slot,dst.address,input,&op,1);
    if(count!=312)return 0;
    auto base=p.cpu+pm4::slotBase(slot)/4;
    auto outer=base+pm4::primary/4;
    auto draw=base+pm4::secondary/4;
    auto params=base+pm4::state/4;
    if(base[4]!=src || draw[16]!=90 || draw[40]!=90 ||
       outer[205]!=0xc7f059f || outer[208]!=0xc7f059f || draw[5]!=0xc7f059f)return 0;
    constexpr U end=(w-1)|((h-1)<<16);
    outer[205]=end;outer[208]=end;draw[5]=end;
    draw[16]=w/16;draw[40]=w/16;
    if(!renderTarget(draw,pm4::passHead,dst,false))return 0;
    base[1]=dim;base[2]=pitch;
    for(U index=32;index<=48;index+=16){
        params[index+1]=dim;params[index+2]=pitch;
    }
    // Both copies of the attachment descriptor must match the compressed
    // color and flag buffers, also when the shader itself only samples src.
    for(U i=112;i<=128;i+=16){
        if(params[i]!=0x4c006880 || params[i+4]!=dst.address || params[i+7])return 0;
        params[i]=0xc006883;params[i+1]=dim;params[i+2]=pitch|2;
        params[i+3]=0x10000000|(s.pixels/4096);
        params[i+4]=dst.address+s.meta;params[i+7]=dst.address;
        params[i+9]=s.meta/64;params[i+10]=0x8601;
    }
    // The only size-dependent draw state reached by this Over pipeline is
    // group 19. Preserve its viewport and scissor block next to the parameters.
    constexpr U group=0x73dc, off=pm4::state+pm4::recordSize;
    static_assert(off+18*4<=pm4::stride);
    if(draw[210]!=0x13700012 || draw[211]!=pm4::base+group || draw[212])return 0;
    auto v=base+off/4;
    for(U j=0;j<18;j++)v[j]=p.cpu[group/4+j];
    if(v[1]!=0x44340000 || v[3]!=0x44c80000 || v[9]!=0xc7f059f || v[14]!=0x43559)return 0;
    v[1]=0x43f00000;v[2]=v[1];v[3]=0x43880000;v[4]=v[3];
    v[9]=end;v[14]=0x6dd83;
    draw[211]=pm4::base+pm4::slotBase(slot)+off;
    return count;
}
}
