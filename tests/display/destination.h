#pragma once
#include "../../src/display/hardware.h"

namespace zorn::g266 {
// K80, two active mixers. The logical origin of the second half maps to
// physical x=720 exactly at both ratios, so neither phase accumulates error.
struct Destination275 {
    static constexpr U top=0x0ae61000;
    static constexpr U ds[]={0x0c,0x10,0x14,0x18,0x1c,0x20,0x40,0x44,0x48,0x64,
                            0x90,0x94,0x98,0x9c,0x04};
    static constexpr U src[]={0,8,12,16,0x108,0x118,0x128};
    static constexpr U count=sizeof(ds)/sizeof(U);
    static constexpr U extent=sizeof(src)/sizeof(U);
    U original[2][count],vig[2][extent],lm[2],version[2],active;
    bool ready;
    static constexpr U heightFor(U w){return w*20/9;}
    static constexpr U extentFor(U w){return pair(w/2,heightFor(w));}
    static constexpr U value(U w,U k){
        const U half=extentFor(w);
        // QSEED3lite RGB10 post-blend, no sharpening or custom LUT.
        switch(ds[k]){
        case 0x0c: return 1;
        case 0x10: case 0x14: case 0x18: case 0x1c: return phase(w,1440);
        case 0x20: return 0x02040204;
        case 0x40: case 0x44: return half;
        case 0x48: return extentFor(1440);
        case 0x64: return 0x3ff00000;
        case 0x04: return 0x80030001;
        default: return 0;
        }
    }
    template<class IO> bool save(IO &io) {
        if(ready || active)return false;
        for(U side=0;side<2;++side){
            version[side]=io.ds(side,0);
            if(version[side]!=0x3003 || io.ds(side,0x0c) || (io.ds(side,4)&1))return false;
            lm[side]=io.mix(side,4);
            if(lm[side]!=extentFor(1440))return false;
            for(U k=0;k<count;++k)original[side][k]=io.ds(side,ds[k]);
            for(U k=0;k<extent;++k)vig[side][k]=io.primary(side,src[k]);
            if(vig[side][0]!=lm[side] || vig[side][1]!=side*720 ||
               vig[side][2]!=lm[side] || vig[side][3]!=side*720)return false;
        }
        ready=true;
        return true;
    }
    template<class IO> bool apply(IO &io,U w){
        if(w==active)return true;
        if(!ready || (w && w!=1080 && w!=720))return false;
        for(U side=0;side<2;++side){
            for(U k=0;k<extent;++k){
                U v=(src[k]==8 || src[k]==16)?side*w/2:extentFor(w);
                io.primary(side,src[k],w?v:vig[side][k]);
            }
            io.mix(side,4,w?extentFor(w):lm[side]);
            for(U k=0;k<count;++k)io.ds(side,ds[k],w?value(w,k):original[side][k]);
        }
        active=w;
        return true;
    }
    template<class IO> bool check(IO &io,U w)const{
        if(w!=active)return false;
        if(!ready)return !w;
        for(U side=0;side<2;side++){
            if(io.mix(side,4)!=(w?extentFor(w):lm[side]))return false;
            if(io.ds(side,4)!=(w?value(w,count-1):original[side][count-1]) ||
               io.ds(side,12)!=(w?1u:original[side][0]))return false;
            if(!w)continue;
            for(U k=1;k<count-1;++k)if(io.ds(side,ds[k])!=value(w,k))return false;
            for(U k=4;k<extent;++k)if(io.primary(side,src[k])!=extentFor(w))return false;
        }
        return true;
    }
};
static_assert(Destination275::extentFor(1440)==0x0c8002d0);
static_assert(phase(1080,1440)==0x180000 && phase(720,1440)==0x100000);
}
