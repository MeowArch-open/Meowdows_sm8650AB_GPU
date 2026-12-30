#pragma once
namespace zorn::g266 {
// Source and destination are half-open. Preserve the resampler's phase:
// do not round an endpoint into an adjacent luma or chroma sample.
struct Crop { unsigned x,y,w,h; };
constexpr bool cropPlane(Crop &s,unsigned dw,unsigned dh,Crop r,unsigned rotation,bool nv12){
    if(rotation>3 || !s.w || !s.h || s.w>3200 || s.h>3200 || s.x>3200-s.w || s.y>3200-s.h ||
       !r.w || !r.h || dw>3200 || dh>3200 || r.w>dw || r.h>dh || r.x>dw-r.w || r.y>dh-r.h)
        return false;
    unsigned u=rotation&1?s.h:s.w, v=rotation&1?s.w:s.h;
    if((r.x*u)%dw || (r.w*u)%dw || (r.y*v)%dh || (r.h*v)%dh)return false;
    unsigned x=r.x*u/dw, y=r.y*v/dh, w=r.w*u/dw, h=r.h*v/dh;
    if(rotation==1 || rotation==2)x=u-x-w;
    if(rotation==2 || rotation==3)y=v-y-h;
    Crop next=rotation&1?Crop{s.x+y,s.y+x,h,w}:Crop{s.x+x,s.y+y,w,h};
    if(nv12 && ((next.x|next.y|next.w|next.h)&1))return false;
    s=next;
    return true;
}
}
