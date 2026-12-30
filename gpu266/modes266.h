#pragma once
namespace zorn::g266 {
constexpr bool small(U w,U h) {
    return (w==720 && h==1600) || (w==1080 && h==2400);
}
constexpr bool outputSize(U w,U h) {return small(w,h) || (w==1440 && h==3200);}
constexpr U strideFor(U w){return (w*4+63)&~63u;}
constexpr U rates[]={120,60,40,30};
constexpr U widths[]={1440,1080,720};
constexpr U divisor(U hz){return hz==120?1:hz==60?2:hz==40?3:hz==30?4:0;}
constexpr U exactHz(U a,U b){
    if(b)for(auto hz:rates)if(Fence(hz)*b==a)return hz;
    return 0;
}
template<class B> bool setRate(B &b,U hz){
    auto div=divisor(hz);
    if(!div)return false;
    U prev=b.read(0,0x2b4), next=0x80000000|div;
    if(prev<0x80000001 || prev>0x80000004 || b.read(0,0x60)!=0x1111 ||
       b.read(0,0x284)!=9 || b.read(0,0x288)!=0x180031 || b.read(0,0x28c)!=0xfffffff0)return false;
    if(prev==next)return true;
    b.write(0,0x2b4,next);
    b.barrier();
    if(b.read(0,0x2b4)==next)return true;
    b.write(0,0x2b4,prev);
    b.barrier();
    return false;
}
}
