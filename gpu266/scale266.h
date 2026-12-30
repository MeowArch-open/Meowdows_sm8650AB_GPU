#pragma once
#include "modes266.h"
namespace zorn::g266 {
// The DPU always reads the native scan pair. Low modes only use one A750
// bilinear blit, with independent source pitch and visible width.
inline U upscale(volatile U *out,U room,U src,U dst,U w,U h,U pitch,U pages) {
    constexpr U cmd[]={
#include "scale_packet.inc"
    };
    constexpr U n=sizeof(cmd)/sizeof(U);
    static_assert(n==234);
    if(!out || room<n || !small(w,h) || pitch!=strideFor(w) || pages*4096ull!=Fence(h)*pitch ||
       src<window || dst<window || ((src|dst)&4095) ||
       Fence(src)+h*pitch>Fence(window)+Fence(segmentPages)*pageBytes || Fence(dst)+18432000>Fence(window)+Fence(segmentPages)*pageBytes ||
       (Fence(src)<Fence(dst)+18432000 && Fence(dst)<Fence(src)+h*pitch))return 0;
    for(U i=0;i<n;i++)out[i]=cmd[i];
    out[206]=(w-1)<<8;out[208]=(h-1)<<8;
    out[211]=(h<<15)|w;out[214]=pitch<<3;
    out[212]=out[216]=src;out[221]=out[225]=dst;
    return n;
}
}
