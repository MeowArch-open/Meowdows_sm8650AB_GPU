#pragma once
#include "plan.h"

namespace zorn::g266 {
enum WriteKind:U { Linear=0,Upload=1,Clear=2,Draw=3 };

constexpr U log2ceil(U x){
    U n=0;
    for(U v=x?x-1:0;v;v>>=1)++n;
    return n;
}
// A750 sampled image descriptor, both shader stages. UBWC stores BGRA
// targets with the same hardware swizzle as RGBA. No second image.
inline bool sampleTarget(volatile U *p,Target tile){
    auto s=tile.checked();
    if(!p || !s || (s.pixels&4095) || tile.capacity!=s.bytes)return false;
    p[0]=0x0c006883;p[1]=s.width|(s.height<<15);
    p[2]=0x20000002|(s.pitch<<7);p[3]=0x10000000|(s.pixels>>12);
    p[4]=tile.address+s.meta;p[5]=0x20000;p[6]=0;
    p[7]=tile.address;p[8]=0;p[9]=s.meta/64;
    p[10]=(log2ceil((s.height+3)/4)<<12)|(log2ceil((s.width+15)/16)<<8)|(s.flagPitch/64);
    for(U i=11;i<16;++i)p[i]=0;
    return true;
}
struct View2D {
    U base,w,h,pitch;
    bool rgba,compressed;
    constexpr Surface layout() const {return compressed?tiled(w,h):Surface{};}
    constexpr U bytes() const {return compressed?layout().bytes:h*pitch;}
    constexpr bool valid() const {
        return w && h && w<=8192 && h<=8192 && pitch==((4*w+63)&~63u) &&
               base>=window && !(base&4095) && bytes() &&
               Fence(base)+bytes()<=Fence(window)+segmentPages*pageBytes;
    }
};
// A750 image-to-image R2D, including partial rectangles. A linear endpoint
// uses its own pitch and swap. Both flag registers are reset on every blit.
constexpr U blitWords=234;
inline U blit(volatile U *out,U room,View2D d,View2D s,const Op &op,U turns=0){
    constexpr U prefix[]={
#include "resolve.inc"
    };
    auto a=s.layout(),b=d.layout();
    auto r=op.to;
    const U sw=r.w,sh=r.h;
    const U lw=(turns&1)?d.h:d.w,lh=(turns&1)?d.w:d.h;
    if(!out || room<blitWords || !s.valid() || !d.valid() || op.kind!=Kind::Copy ||
       turns>3 || !sw || !sh || sw>s.w || sw>lw || sh>s.h || sh>lh ||
       r.x>lw-sw || r.y>lh-sh || op.sx>s.w-sw || op.sy>s.h-sh ||
       (d.base<Fence(s.base)+s.bytes() && s.base<Fence(d.base)+d.bytes()))return 0;
    // VidPN rotates counter-clockwise. R2D uses clockwise rotation.
    // Rotate the destination about the panel, the source within the crop.
    if(turns==1)r={r.y,d.h-r.x-sw,sh,sw};
    if(turns==2)r={d.w-r.x-sw,d.h-r.y-sh,sw,sh};
    if(turns==3)r={d.w-r.y-sh,r.x,sh,sw};
    static_assert(prefix[193]==0x408c0001 && prefix[195]==0x48840001 &&
                  prefix[194]==0xf03000 && prefix[196]==0xf03000);
    for(U i=0;i<201;++i)out[i]=prefix[i];
    out[194]=out[196]=prefix[194]|((4-turns)&3);
    out[201]=0x48840502;out[202]=r.x|(r.y<<16);out[203]=(r.x+r.w-1)|((r.y+r.h-1)<<16);
    out[204]=0x40840104;out[205]=op.sx<<8;out[206]=(op.sx+sw-1)<<8;
    out[207]=op.sy<<8;out[208]=(op.sy+sh-1)<<8;
    out[209]=0x48b2c085;out[210]=a?0x501330:s.rgba?0x500030:0x500430;
    out[211]=s.w|(s.h<<15);out[212]=s.base+a.meta;out[213]=0;
    out[214]=(a?a.pitch:s.pitch)<<3;
    out[215]=0x48b2ca83;out[216]=s.base;out[217]=0;out[218]=(a.meta<<2)|(a.flagPitch/64);
    out[219]=0x408c1704;out[220]=b?0x1330:d.rgba?0x30:0x430;
    out[221]=d.base+b.meta;out[222]=0;out[223]=(b?b.pitch:d.pitch)>>6;
    out[224]=0x488c2083;out[225]=d.base;out[226]=0;out[227]=(b.meta<<2)|(b.flagPitch/64);
    for(U i=0;i<6;++i)out[228+i]=prefix[224+i];
    return blitWords;
}
// All addresses and bounds belong to the live, revalidated DMA bindings.
// A rejected list never reaches commitRecording with a partial word count.
inline U orientedCopies(volatile U *out,U room,View2D d,View2D s,const Op *ops,U n,U turns){
    if(!out || !ops || !n || n>maxEdits || n>room/blitWords || !turns || turns>3)return 0;
    for(U k=0;k<n;k++){
        if(ops[k].dst || ops[k].src!=layer || ops[k].rgba ||
           !blit(out+k*blitWords,blitWords,d,s,ops[k],turns))return 0;
    }
    return n*blitWords;
}
// After encodeSurface validation, compact only the outer IB. Nested
// addresses remain fixed. A mixed copy/clear list is ordered as submitted.
inline U rewrite(const pm4::Program &p,U slot,U words,U address,const pm4::Inputs &in,
                 const Op *ops,U count,U mask,U &copies){
    if(!p.cpu || slot>=slots || !ops || !count || count>maxOps || in.count>textureLimit ||
       !mask || (mask>>(in.count+1)) || in.alphaOnly() ||
       words>(pm4::secondary-pm4::primary)/4)return 0;
    auto base=p.cpu+pm4::slotBase(slot)/4,main=base+pm4::primary/4;
    auto view=[&](U i){
        auto &v=in.sizes[i];
        return View2D{i?in.addresses[i-1]:address,v.w,v.h,v.pitch,
                      bool(in.rgbaMask&(1u<<i)),bool(mask&(1u<<i))};
    };
    auto dst=view(0);
    if(!dst.valid())return 0;
    U read=0,written=0;
    copies=0;
    for(U i=0;i<count;i++){
        auto &o=ops[i];
        const bool copy=o.kind==Kind::Copy,fill=o.kind==Kind::Fill;
        U n=copy?272:pm4::passWords;
        if(n>words-read || o.dst || (!fill && (o.src<layer || o.src-layer>=in.count)) ||
           (!copy && !fill && o.kind!=Kind::Over))return 0;
        U k=fill?0:1+o.src-layer;
        auto src=view(k);
        if(!src.valid())return 0;
        if(copy && (dst.compressed || src.compressed)){
            if(!blit(main+written,n,dst,src,o))return 0;
            written+=blitWords;
            ++copies;
        }else{
            if(!copy && dst.compressed && !renderTarget(base+(pm4::secondary+i*pm4::recordSize)/4,
                pm4::recordSize/4,{address,dst.bytes(),dst.w,dst.h},fill,address,dst.rgba?28:87))return 0;
            if(o.kind==Kind::Over && src.compressed &&
               !sampleTarget(base+(k-1)*256,{src.base,src.bytes(),src.w,src.h}))return 0;
            if(written!=read)for(U j=0;j<n;j++)main[written+j]=main[read+j];
            written+=n;
        }
        read+=n;
    }
    return read==words?written:0;
}
}
