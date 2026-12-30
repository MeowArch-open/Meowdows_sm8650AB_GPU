// Included after attachment.h and scale266.h. Lower desktop modes still
// use the two native scan allocations. A single A750 R2D pass reads the
// actual source backing, with no intermediate linear source or CPU copy.
namespace zorn::g267 {
inline U scaleDesktop(volatile U *out,U room,U src,U dst,const wd::Header &h,U pages){
    using namespace g266;
    if(h.format!=87 || !wd::validHeader(h) || !small(h.w,h.h) ||
       h.pitch!=strideFor(h.w) || !wd::scanBacking(h,pages))return 0;
    if(!wd::renderOnly(h))return upscale(out,room,src,dst,h.w,h.h,h.pitch,pages);
    const auto tile=Target{src,pages*pageBytes,h.w,h.h}.checked();
    if(!tile || tile.bytes!=pages*pageBytes || !out || room<blitWords ||
       dst<window || (dst&4095) ||
       Fence(dst)+18432000>Fence(window)+segmentPages*pageBytes ||
       (Fence(src)<Fence(dst)+18432000 && Fence(dst)<Fence(src)+tile.bytes))return 0;

    // Use the UBWC blit builder to emit BOTH plane addresses and their
    // pitches. Set the full panel extent and SP_PS_2D_SRC_INFO.FILTER only.
    const View2D to{dst,1440,3200,5760,false,false};
    const View2D from{src,h.w,h.h,h.pitch,false,true};
    Op op{Kind::Copy,0,layer,{0,0,h.w,h.h},0,0,0};
    U n=blit(out,room,to,from,op);
    if(n!=blitWords || out[201]!=0x48840502 || out[209]!=0x48b2c085 ||
       out[210]!=0x501330 || out[212]!=src+tile.meta || out[216]!=src)return 0;
    out[203]=(3199u<<16)|1439u;
    out[210]=0x511330;
    return n;
}
}
