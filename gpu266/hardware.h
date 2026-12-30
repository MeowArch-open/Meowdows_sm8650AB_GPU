#pragma once
#include "plan.h"
namespace zorn::g266 {
constexpr U pair(U lo,U hi){return lo|(hi<<16);}
constexpr U phase(U src,U dst){return U((Fence(src)<<21)/dst);}
// SDE 10, VIG QSEED3lite 0x3003. Y and UV have independent phase steps.
// One scaler across both mixers. Never reset the phase at the seam.
template<class Sink> void qseed(Sink &s,const View &v){
    auto w=v.src.w,h=v.src.h;
    if(turn(v.rotation)){w=v.src.h;h=v.src.w;}
    const bool video=v.image.fmt==Format::NV12;
    const U d=video?2:1;
    // K80 _sde_plane_setup_scaler keeps QSEED active on quarter turns
    // even at unity ratio. PE continues to use the unrotated crop.
    if (video || turn(v.rotation) || scaled(v)){
        for(U i=0;i<4;i++)s(0xa90+i*4,0);
        s(0xa10,phase(w,v.dst.w));s(0xa14,phase(h,v.dst.h));
        s(0xa18,phase(w,v.dst.w)/d);s(0xa1c,phase(h,v.dst.h)/d);
        s(0xa20,0x02040204);
        s(0xa40,pair(w,h));s(0xa44,pair(w/d,h/d));s(0xa48,pair(v.dst.w,v.dst.h));
        s(0xa04,video?0x83035001:0xa0034401);
    }else s(0xa04,0x4400);
}
template<class Sink> void csc(Sink &s,Matrix matrix){
    if(matrix!=Matrix::Rgb){
        // Signed S2.13 coefficients converted to CSC10 S4.9. 601L from
        // K80 msm_drm.ko, 709L per BT.709 limited range with 10-bit offsets.
        constexpr int m[][9]={{596,0,817,596,-201,-416,596,1033,0},
                              {596,0,918,596,-109,-273,596,1082,0}};
        auto k=m[matrix==Matrix::Limited709];
        for(U j=0;j<9;j+=2)s(0x1a04+j*2,pair(U(k[j])&0x1fff,j<8?U(k[j+1])&0x1fff:0));
        for(U j=0;j<3;++j){
            s(0x1a18+4*j,j?0x4003c0:0x4003ac);
            s(0x1a24+4*j,0x3ff);
            s(0x1a30+4*j,j?0xfe00:0xffc0);
            s(0x1a3c+4*j,0);
        }
    }
    s(0x1a00,matrix==Matrix::Rgb?0:3);
}
template<class Sink> void format(Sink &s,const View &v){
    const bool video=v.image.fmt==Format::NV12;
    U flags=turn(v.rotation)?0x800:0;
    if(v.image.ubwc){flags|=0x80000000;s(0x48,0xc0087);s(0x44,0x40000000);}
    // Both Turnip tiled outputs are AB24. BGRA's swap belongs to the
    // linear view only. The flag and data addresses describe one image.
    U unpack=v.image.fmt==Format::BGRA && !v.image.ubwc?0x3020001:0x3010002;
    s(0x30,flags|(video?0x192923f:0x237ff));
    s(0x34,video?0x201:unpack);
    U flips=v.rotation==Rotation::R180 || v.rotation==Rotation::R270 ? 0x6000:0;
    s(0x38,0x80000000|flips|U(v.image.ubwc));
}
// Program neither global SMMU nor bus policy. Caller owns the idle pipe and
// an immutable alias set until the complete CTL latch is observed.
template<class Sink> void source(Sink &s,const View &v,const Pipe &p,U address){
    auto a=v.image;
    auto size=pair(p.src.w,p.src.h);
    auto l=a.ubwc?tiled(a.w,a.h):Surface{};
    bool video=a.fmt==Format::NV12;
    s(0,size);s(8,pair(p.src.x,p.src.y));s(12,pair(p.dst.w,p.dst.h));
    s(16,pair(p.dst.x,p.dst.y));
    s(20,address+l.meta);s(24,video?address+a.uvOffset:0);s(28,a.ubwc?address:0);
    s(36,pair(a.pitch,video?a.pitch:0));s(40,l.flagPitch);
    for(U i=0;i<3;i++){
        s(0x100+16*i,0);s(0x104+16*i,0);
        s(0x108+16*i,(video && i==1)?pair(p.src.w/2,p.src.h/2):size);
    }
    if(p.id<=4){
        csc(s,a.matrix);qseed(s,v);
    }
    s(0x134,a.ubwc?15:9);
    format(s,v);
}
}
