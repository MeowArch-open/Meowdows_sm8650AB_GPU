#pragma once
#include "../gpu-next/packets.h"
#include "../gpu-next/aperture.h"

// This layout describes one pinned GPU allocation. Its first plane holds
// UBWC flags. Linear VidMm allocations must never be reinterpreted as tiled.
namespace zorn::g266 {
struct Surface {
    U width, height, pitch, flagPitch, meta, pixels, bytes;
    constexpr explicit operator bool() const { return bytes!=0; }
};
constexpr U roundTo(U v,U alignment) {return (v+alignment-1)&~(alignment-1);}
constexpr Surface tiled(U w,U h) {
    if (w<256 || w>3200 || h<128 || h>3200) return {};
    U flagPitch=roundTo((w+15)/16,64);
    U meta=roundTo(flagPitch*roundTo((h+3)/4,16),4096);
    U pitch=roundTo(w*4,256), pixels=pitch*roundTo(h,16);
    return {w,h,pitch,flagPitch,meta,pixels,meta+roundTo(pixels,4096)};
}
static_assert(tiled(1440,3200).bytes==0x1211000);
struct Target {
    U address,capacity,w,h;
    constexpr Surface checked() const {
        Surface s=tiled(w,h);
        if (!s || address<window || (address&4095) || (capacity&4095) || capacity<s.bytes ||
            Fence(address)+capacity>Fence(window)+segmentPages*pageBytes) return {};
        return s;
    }
};
// Patch a private, not yet submitted A750 IB produced by graphicsPass or
// encodeSurface. Do not infer the data plane from a source or a packet VA.
inline bool renderTarget(volatile U *ib, U words, Target target,bool clear,U linear=0,U format=87) {
    Surface s=target.checked();
    if (!s || !ib || words<(clear?24u:51u))return false;
    if(!linear)linear=target.address;
    if(format!=87 && format!=28)return false;
    U color=clear?12u:39u, meta=clear?21u:48u;
    if (ib[color-1]!=0x48882286 || ib[color]!=(format==28?0x30u:0x2030u) || ib[color+1]!=(s.width+15)/16 ||
        ib[color+2] || ib[color+3]!=linear || ib[color+4] ||
        ib[meta-1]!=0x40890383 || ib[meta]!=linear || ib[meta+1] || ib[meta+2]) return false;
    if (!clear && (ib[12]!=0x4888d704 || ib[13]!=0x1820 || ib[14]!=linear ||
        ib[15] || ib[16]!=(s.width+15)/16 || ib[17]!=0x4088dc83 || ib[18]!=linear ||
        ib[19] || ib[20])) return false;
    U flags=(s.meta*4)|(s.flagPitch/64);
    if (!clear) {
        ib[13]=0x1807;
        ib[14]=target.address+s.meta;
        ib[16]=s.pitch/64;
        ib[18]=target.address;
        ib[20]=flags;
    }
    ib[color]=0xb30;
    ib[color+1]=s.pitch/64;
    ib[color+2]=s.pixels/64;
    ib[color+3]=target.address+s.meta;
    ib[meta]=target.address;
    ib[meta+2]=flags;
    return true;
}
inline bool graphics(volatile U *packet,U entry,Target target,U nestedWords) {
    if (!target.checked() || !pm4::graphicsPass(packet,entry,target.address,roundTo(target.w*4,64),
                                             target.w,target.h,nestedWords,87))return false;
    return renderTarget(packet+1024,pm4::passHead,target,false);
}
inline U clearTarget(const pm4::Program &program,U slot,Target target,const Op *ops,U count,
                     bool initialized) {
    if (!target.checked() || !count || count>maxOps || !ops || slot>=slots) return 0;
    if (!initialized && (ops[0].to.w!=target.w || ops[0].to.h!=target.h))return 0;
    for(U i=0;i<count;++i)
        if(ops[i].kind!=Kind::Fill) return 0;
    pm4::Inputs input{};
    input.sizes[0]={target.w,target.h,roundTo(target.w*4,64)};
    U n=pm4::encodeSurface(program,slot,target.address,input,ops,count);
    if (!n) return 0;
    for (U i=0;i<count;++i) {
        auto nested=program.cpu+(pm4::slotBase(slot)+pm4::secondary+i*pm4::recordSize)/4;
        if (!renderTarget(nested,pm4::recordSize/4,target,true))return 0;
    }
    return n;
}
}
