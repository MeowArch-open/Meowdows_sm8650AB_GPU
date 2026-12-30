#pragma once
namespace zorn::ubwc {
using Word=unsigned;
using Wide=unsigned long long;
struct Layout {
    Word pitch, flags, meta, bytes;
    explicit operator bool() const {return bytes!=0;}
};
// BGRA8, native 1:1, 16x4 flag blocks, 64-byte pitch and 16-row alignment.
// This initial subset needs neither source repacking nor tiled row padding.
constexpr Layout layout(Word w,Word h,Word pitch) {
    if (w<=720 || w>1440 || !h || h>3200 || w%64 || h%32 || pitch!=w*4)
        return {};
    Word flags=(w+1023)/1024*64;
    Word meta=(flags*((h+63)/64*16)+4095)&~4095u;
    Word bytes=w*h*4+meta;
    return bytes<=16777216 ? Layout{pitch,flags,meta,bytes}:Layout{};
}
constexpr Word words=232;
inline Word encode(volatile Word *out, Word room, Word src, Word dst, Word w, Word h, Word pitch) {
    constexpr Word stream[]={
#include "transfer.inc"
    };
    static_assert(sizeof(stream)/4==words);
    auto l=layout(w,h,pitch);
    if (!out || room<words || !l || ((src|dst)&4095) || src<0x40000000 || dst<0x40000000 ||
        Wide(dst)+l.bytes>0x100000000ull || Wide(src)+pitch*h>0x100000000ull ||
        (Wide(dst)<Wide(src)+pitch*h && Wide(src)<Wide(dst)+l.bytes))return 0;
    for(Word i=0;i<words;i++)out[i]=stream[i];
    out[203]=dst+l.meta;
    out[205]=pitch/64;
    out[207]=dst;
    out[209]=(l.meta<<2)|(l.flags/64);
    out[214]=(h<<15)|w;
    out[215]=src;
    out[217]=pitch*8;
    out[220]=((h-1)<<16)|(w-1);
    out[223]=(w-1)<<8;
    out[225]=(h-1)<<8;
    return words;
}
}
