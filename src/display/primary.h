#pragma once
#include "target.h"
namespace zorn::g266 {
// Both VIGs crop the same allocation. Program the same pitch and metadata
// layout on both sides, including transitions without a format change.
constexpr Surface desktopLayout=tiled(1440,3200);
static_assert(desktopLayout.pitch==5888 && desktopLayout.flagPitch==128 &&
              desktopLayout.meta==102400 && desktopLayout.bytes==4625*4096);
struct PrimaryScan {
    // UBWC4 RGB, without the optional full-frame compression statistics ROI.
    // Reproduce the stock 1:1 real-time fetch policy for both halves.
    // The pre-boot linear source never selected the tiled CDP/CREQ path.
    static constexpr U offsets[]={28,36,40,48,52,56,0x44,0x48,0x134,0x60,0x64,0x74,0x78,0x6c};
    static constexpr U values[]={0,5888,128,0x800237ff,0x3010002,0x80000001,
                                 0x40000000,0xc0087,15,0xffff,0xff00,0x44556666,0x00112233,1};
    static constexpr U count=sizeof(offsets)/sizeof(offsets[0]);
    static_assert(count==sizeof(values)/sizeof(values[0]));
    U original[2][count];
    bool compressed;
    U logical;
    template<class Bus> void program(Bus &b,U first,U base,bool ubwc,U w=0){
        const auto tile=w?tiled(w,w*20/9):desktopLayout;
        for(U side=0;side<2;++side){
            U id=first+side;
            if(ubwc!=compressed || logical!=w){
                for(U k=0;k<count;k++){
                    if(!compressed && !logical)original[side][k]=b.read(id,offsets[k]);
                    U val=ubwc?(k?values[k]:base):original[side][k];
                    if(k==1 && (w || ubwc))val=ubwc?tile.pitch:roundTo(w*4,64);
                    if(k==2 && ubwc)val=tile.flagPitch;
                    b.write(id,offsets[k],val);
                }
            }else if(ubwc)b.write(id,28,base);
            b.write(id,20,base+(ubwc?tile.meta:0));
        }
        compressed=ubwc;logical=w;
    }
};
}
