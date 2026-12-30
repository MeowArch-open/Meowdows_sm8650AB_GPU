#pragma once
#include "hardware.h"
namespace zorn::g266 {
// Extension registers are separate from the first word of each mixer.
constexpr U ctlOffset[]={0,0x40,0x70,0xa0,0xb8};
constexpr U fetchOff=0xfc, firstBlend=0x68;
constexpr U blend(U layer){return firstBlend+0x18*layer;}
constexpr U pipeBase(U id){return id<3||id>10?0:id<5?0xae09000+(id-3)*0x2000:
                                                     0xae25000+(id-5)*0x2000;}
// During setup cache only registers the encoder can actually touch.
// In particular do not save/restore a whole block of MMIO containing W1C.
struct NoPrepare {void operator()()const{}};
// REC1 is a virtual rectangle on the same DMA source. It does not
// own a second XIN, stage 0 address, QoS state or pixel extension block.
template<class Write> inline void rect1(Write &write,const View &v,const Pipe &p,U address){
    const auto &a=v.image;
    const auto l=a.ubwc?tiled(a.w,a.h):Surface{};
    write(0x160,pair(p.dst.w,p.dst.h));write(0x164,pair(p.dst.x,p.dst.y));
    write(0x168,pair(p.src.x,p.src.y));write(0x16c,pair(p.src.w,p.src.h));
    write(0x18,address+l.meta);write(0x20,a.ubwc?address:0);
    write(0x13c,a.ubwc?15:9);
    if(a.ubwc){write(0x48,0xc0087);write(0x1c0,0x40000000);}
    write(0x174,a.ubwc?0x800237ff:0x237ff);
    write(0x178,a.fmt==Format::BGRA && !a.ubwc?0x3020001:0x3010002);
    write(0x17c,0x80000000|U(a.ubwc));
}
struct Bank {
    struct Saved {
        U off[72],value[72],count;
        bool add(U n) {
            for(U i=0;i<count;i++)if(off[i]==n)return true;
            if(count>=72 || n%4 || n>=8192)return false;
            off[count++]=n;
            return true;
        }
    } pipe[8];
    U lm[2][maxLayers][2], mask, dirty, prior, dual;
    bool ready;
    template<class IO> bool save(IO &io) {
        if(mask || ready)return false;
        for(U id=3;id<=10;++id){
            if(io.read(id,0x70) || io.read(id,0x170))return false;
            auto &r=pipe[id-3];
            bool ok=true;
            auto add=[&](U off,U){ok=r.add(off)&&ok;};
            View v{};
            Pipe p{id,0,{0,0,256,256},{0,0,256,256}};
            v.src=v.dst=p.src;
            v.image={Format::BGRA,256,256,1024,0,0,true,Matrix::Rgb};
            source(add,v,p,0);
            if(id<=4){
                v.image={Format::NV12,256,256,256,0,65536,false,Matrix::Limited601};
                source(add,v,p,0);
            }
            if(id>=5){
                rect1(add,v,p,0);
                add(0x170,0);
            }
            qos(add);
            if(!ok)return false;
            for(U i=0;i<r.count;i++)r.value[i]=io.read(id,r.off[i]);
        }
        for(U m=0;m<2;m++)for(U i=0;i<maxLayers;i++)for(U k=0;k<2;k++)
            if((lm[m][i][k]=io.mix(m,blend(i)+4*k))==~0u)return false;
        ready=true;
        return true;
    }
    template<class Write> static void qos(Write &write) {
        write(0x60,0xffff);write(0x64,0xff00);write(0x74,0x44556666);
        write(0x78,0x00112233);write(0x6c,1);
    }
    template<class IO> void restore(IO &io,U next) {
        for(U id=3;id<=10;id++)if((mask&~next)&(1u<<id)){
            auto &r=pipe[id-3];
            for(U i=r.count;i;--i)io.write(id,r.off[i-1],r.value[i-1]);
        }
    }
    // Reuse an unchanged unscaled RGB route, including UBWC and VIG. Verify
    // every pipe before writing the first one. Both halves of a layer
    // crossing x=720 must receive their own new crop and fetch extent.
    bool reusable(const Frame &old,const Plan &before,const Frame &f,const Plan &p) const {
        if(p.dual!=before.dual || p.seconds!=before.seconds || p.logical!=before.logical)return false;
        if(!ready || !mask || prior!=f.count || f.count<3 || f.count!=old.count ||
           old.desktop!=f.desktop || p.count!=before.count || p.fetch!=before.fetch ||
           p.flush!=before.flush || dirty!=p.flush || f.hz!=old.hz)return false;
        for(U i=0;i<5;++i)if(p.ctl[i]!=before.ctl[i])return false;
        U active=0;
        for(U i=0;i<p.count;++i){
            auto &a=before.pipe[i],&b=p.pipe[i];
            if(a.id!=b.id || a.layer!=b.layer || b.layer>=f.count)return false;
            auto &x=old.view[b.layer],&y=f.view[b.layer];
            if(x.alpha!=y.alpha)return false;
            if(b.id<3)continue;
            if(b.id>10 || x.image.ubwc!=y.image.ubwc ||
               (y.image.ubwc && (x.image.w!=y.image.w || x.image.h!=y.image.h ||
                                  !tiled(y.image.w,y.image.h))) ||
               turn(x.rotation) || turn(y.rotation) ||
               x.image.fmt!=y.image.fmt || y.image.fmt==Format::NV12 ||
               x.image.pitch!=y.image.pitch || x.rotation!=y.rotation ||
               scaled(x) || scaled(y))return false;
            active|=1u<<b.id;
        }
        if(active!=mask)return false;
        return true;
    }
    template<class IO,class Prepare=NoPrepare> bool moveRgb(IO &io,const Frame &old,const Plan &before,
                                      const Frame &f,const Plan &p,const U *addr,
                                     const U *live=nullptr,U *saved=nullptr,Prepare prepare={},const bool *defer=nullptr) const {
        if(!reusable(old,before,f,p))return false;
        prepare();
        // A failed preflight has made no writes. Veto both the update and
        // the caller's full-programming fallback. Once started, finish it.
        if(defer && *defer)return false;
        for(U i=0;i<p.count;++i){
            auto &a=before.pipe[i],&b=p.pipe[i];
            U id=b.id;
            if(id<3)continue;
            if(p.second(i)){
                const auto &im=f.view[b.layer].image;
                if(a.src.w!=b.src.w || a.src.h!=b.src.h){
                    io.write(id,0x16c,pair(b.src.w,b.src.h));
                    io.write(id,0x160,pair(b.dst.w,b.dst.h));
                }
                if(a.src.x!=b.src.x || a.src.y!=b.src.y)io.write(id,0x168,pair(b.src.x,b.src.y));
                if(a.dst.x!=b.dst.x || a.dst.y!=b.dst.y)io.write(id,0x164,pair(b.dst.x,b.dst.y));
                if(!live || live[b.layer]!=addr[b.layer]){
                    if(im.ubwc)io.write(id,0x20,addr[b.layer]);
                    io.write(id,0x18,addr[b.layer]+(im.ubwc?tiled(im.w,im.h).meta:0));
                }
                continue;
            }
            if(a.src.w!=b.src.w || a.src.h!=b.src.h){
                U size=pair(b.src.w,b.src.h);
                io.write(id,0,size);
                for(U k=0;k<3;++k)io.write(id,0x108+16*k,size);
            }
            if(a.src.x!=b.src.x || a.src.y!=b.src.y)io.write(id,8,pair(b.src.x,b.src.y));
            if(a.dst.w!=b.dst.w || a.dst.h!=b.dst.h)io.write(id,12,pair(b.dst.w,b.dst.h));
            if(a.dst.x!=b.dst.x || a.dst.y!=b.dst.y)io.write(id,16,pair(b.dst.x,b.dst.y));
            auto &img=f.view[b.layer].image;
            U meta=img.ubwc?tiled(img.w,img.h).meta:0;
            // begin() already checked every live register and pin, and
            // both frames have identical addressing formats. Keep the
            // release fence and complete post-latch check for every pipe.
            if(live && live[b.layer]==addr[b.layer]){
                if(saved)*saved+=meta?2u:1u;
            }else{
                if(meta)io.write(id,28,addr[b.layer]);
                io.write(id,20,addr[b.layer]+meta);
            }
        }
        return true;
    }
    template<class IO> U apply(IO &io,const Frame &f,const Plan &p,const U *addr,U keep=0) {
        // The caller validated all addresses and pinned all resources first.
        U next=0;
        for(U i=0;i<p.count;i++){
            auto &part=p.pipe[i];
            U id=part.id;
            if(id<3)continue;
            next|=1u<<id;
            if(mask & keep & (1u<<id))continue;
            auto write=[&](U off,U value){io.write(id,off,value);};
            if(p.second(i)){
                const auto &v=f.view[part.layer];
                rect1(write,v,part,addr[part.layer]);
                // CTL still owns the previous frame. MMIO reads may
                // return the old pitch until the next flush.
                U first=0;
                while(first<i && p.pipe[first].id!=id)++first;
                const auto &a=f.view[p.pipe[first].layer].image;
                const U stride=a.pitch,flags=a.ubwc?tiled(a.w,a.h).flagPitch:0;
                write(36,pair(stride,v.image.pitch));
                write(40,pair(flags,v.image.ubwc?tiled(v.image.w,v.image.h).flagPitch:0));
                write(0x170,3); // RECT0 | RECT1, parallel fetch
                continue;
            }
            if(id>=5 && (dual&(1u<<id)) && !p.paired(id)){
                write(0x170,0);
                write(0x20,0);
            }
            if(!(mask&(1u<<id)))qos(write);
            source(write,f.view[part.layer],part,addr[part.layer]);
        }
        restore(io,next);
        for(U m=0;m<2;m++){
            for(U i=0;i<f.count||i<prior;i++){
                bool on=i<f.count;
                io.mix(m,blend(i)+4,on?0xff0000:lm[m][i][1]);
                io.mix(m,blend(i),on?(f.view[i].alpha?0x600:0x100):lm[m][i][0]);
            }
            for(U k=0;k<5;k++)io.ctl(ctlOffset[k]+m*4,p.ctl[k]);
        }
        io.ctl(fetchOff,p.fetch);
        U flush=dirty|p.flush;
        dirty=p.flush;dual=p.dual;mask=next;prior=f.count;
        return flush;
    }
    template<class IO> U clear(IO &io) {
        if(!mask)return 0;
        Plan p{};p.fetch=0x30000;p.ctl[0]=0x100002d;
        return apply(io,{},p,nullptr);
    }
    template<class IO> bool latched(IO &io,const Frame &f,const Plan &p,const U *addr) const {
        if(!mask || f.count!=prior)return false;
        for(U i=0;i<p.count;i++){
            auto &q=p.pipe[i];
            if(q.id<3)continue;
            auto &a=f.view[q.layer].image;
            U meta=a.ubwc?tiled(a.w,a.h).meta:0;
            if(q.id>=5 && io.read(q.id,0x170)!=(p.paired(q.id)?3u:0u))return false;
            if(p.second(i)){
                bool match=true;
                auto verify=[&](U reg,U val){if(io.read(q.id,reg)!=val)match=false;};
                rect1(verify,f.view[q.layer],q,addr[q.layer]);
                if(!match || (io.read(q.id,36)>>16)!=a.pitch ||
                   (io.read(q.id,40)>>16)!=(a.ubwc?tiled(a.w,a.h).flagPitch:0))return false;
                continue;
            }
            U strideMask=p.paired(q.id)?65535u:~0u;
            if(io.read(q.id,20)!=addr[q.layer]+meta || io.read(q.id,8)!=pair(q.src.x,q.src.y) ||
               io.read(q.id,12)!=pair(q.dst.w,q.dst.h) || io.read(q.id,16)!=pair(q.dst.x,q.dst.y) ||
               io.read(q.id,0)!=pair(q.src.w,q.src.h) ||
               (io.read(q.id,36)&strideMask)!=pair(a.pitch,a.fmt==Format::NV12?a.pitch:0) ||
               (a.ubwc && (io.read(q.id,28)!=addr[q.layer] ||
                            (io.read(q.id,40)&strideMask)!=tiled(a.w,a.h).flagPitch ||
                            io.read(q.id,52)!=0x3010002 || !(io.read(q.id,56)&1) ||
                            !(io.read(q.id,48)&0x80000000u))) ||
               (a.fmt==Format::NV12 && io.read(q.id,24)!=addr[q.layer]+a.uvOffset))return false;
        }
        for(U m=0;m<2;m++)for(U i=0;i<f.count;i++)
            if(io.mix(m,blend(i))!=(f.view[i].alpha?0x600u:0x100u) ||
               io.mix(m,blend(i)+4)!=0xff0000)return false;
        return true;
    }
};
}
