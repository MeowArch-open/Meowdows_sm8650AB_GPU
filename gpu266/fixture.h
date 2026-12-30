#pragma once
#include "bank.h"
#include "blend266.h"
namespace zorn::g266 {
// Two private 4500-page allocations. A tiled 960x544 RGB surface, a
// 1280x720 NV12 surface and one independent, linear BGRA strip at +2 MiB.
// The CPU only records commands. Both graphics and video input are GPU-made.
constexpr U stripOffset=0x200000;
constexpr U fixtureCapacity=4500*4096;
// Each transition changes just one source. Retain the DMA pair and VIG2
// across all steps. This distinguishes a format failure from a new pipe.
constexpr U lastPass=5;
constexpr Fence passDuration(U pass){return pass==lastPass?20000000:5000000;}
// Only skip writing previously validated, unchanged descriptors of this
// immutable marker. Never reused by the OS submission path.
constexpr U keepSources(U from,U to){
    if(!from || from+1!=to || to>lastPass)return 0;
    constexpr U strip=(1u<<5)|(1u<<6);
    return strip | (to>=3 && to<=4 ? 1u<<3 : 0) | (to==5 ? 1u<<4 : 0);
}
inline bool pattern(Frame &f,Plan &p,U pass=lastPass){
    if(!pass || pass>lastPass)return false;
    f={};
    f.count=pass==1?2:pass==2?3:4;
    f.desktop=0;f.hz=120;
    auto l=tiled(960,544);
    f.view[0]={{Format::BGRA,1440,3200,5760,fixtureCapacity,0,false,Matrix::Rgb},
               {0,0,1440,3200},{0,0,1440,3200},Rotation::R0,false};
    f.view[1]={{Format::BGRA,1152,192,4608,fixtureCapacity-stripOffset,0,false,Matrix::Rgb},
               {0,0,1152,192},{144,2192,1152,192},Rotation::R180,false};
    f.view[2]={{Format::RGBA,960,544,l.pitch,l.bytes,0,true,Matrix::Rgb},
               {0,0,960,544},{240,1120,960,544},Rotation::R0,false};
    if(pass==5){
        f.view[2].rotation=Rotation::R90;
        f.view[2].dst={448,1120,544,960};
    }
    f.view[3]={{Format::NV12,1280,720,1280,stripOffset,1280*720,false,Matrix::Limited601},
               {0,0,960,540},{240,480,960,540},Rotation::R0,false};
    if(pass>=4)f.view[3].src={0,0,1280,720};
    return allocate(f,All,p,1u<<2)==Reject::None;
}
inline U patternCommands(const pm4::Program &program,U slot,U index,U address){
    if(index>2 || address<window || (address&4095) ||
       Fence(address)+fixtureCapacity>Fence(window)+segmentPages*pageBytes)return 0;
    pm4::Inputs input{};
    if(!index){
        // UNORM output packs B,G,R,A. Neutral UV on the left, color on the right.
        const Op bars[]={
            {Kind::Fill,0,0,{0,0,320,1080},0,0,0x44444444},
            {Kind::Fill,0,0,{80,0,80,720},0,0,0x80808080},
            {Kind::Fill,0,0,{160,0,80,720},0,0,0xb0b0b0b0},
            {Kind::Fill,0,0,{240,0,80,720},0,0,0xe0e0e0e0},
            {Kind::Fill,0,0,{0,720,320,360},0,0,0x80808080},
            {Kind::Fill,0,0,{160,720,160,360},0,0,0x68bc68bc}};
        input.sizes[0]={320,1080,1280};
        return pm4::encodeSurface(program,slot,address,input,bars,6);
    }
    if(index==1){
        // R == B keeps the orientation check independent of component swap.
        const Op flag[]={
            {Kind::Fill,0,0,{0,0,960,544},0,0,0xff303030},
            {Kind::Fill,0,0,{0,0,480,272},0,0,0xffffffff},
            {Kind::Fill,0,0,{480,0,480,272},0,0,0xff30cc30},
            {Kind::Fill,0,0,{0,272,480,272},0,0,0xffcd30cd}};
        return clearTarget(program,slot,{address,fixtureCapacity,960,544},flag,4,false);
    }
    const Op strip[]={
        {Kind::Fill,0,0,{0,0,1152,192},0,0,0xff209030},
        {Kind::Fill,0,0,{0,0,384,96},0,0,0xffffffff}};
    input.sizes[0]={1152,192,4608};
    return pm4::encodeSurface(program,slot,address+stripOffset,input,strip,2);
}
// A temporary linear texture is sampled exactly once. The same storage
// then becomes NV12, only after the Over job's cache fence has retired.
constexpr U jobs=5;
constexpr U writer(U i){return U(i==1 || i==2);}
inline U drawJob(const pm4::Program &p,U slot,U job,const U (&address)[2]){
    if(job>=jobs || Fence(address[0])+fixtureCapacity>Fence(window)+segmentPages*pageBytes ||
       Fence(address[1])+fixtureCapacity>Fence(window)+segmentPages*pageBytes ||
       address[0]<window || address[1]<window || ((address[0]|address[1])&4095) ||
       (Fence(address[0])+fixtureCapacity>address[1] &&
        Fence(address[1])+fixtureCapacity>address[0]))return 0;
    if(!job){
        pm4::Inputs in{};
        in.sizes[0]={960,544,3840};
        Op sample{Kind::Fill,0,0,{0,0,960,544},0,0,0x80808080};
        return pm4::encodeSurface(p,slot,address[0],in,&sample,1);
    }
    if(job==2){
        Op overlay{Kind::Over,0,layer,{288,240,384,64},64,80,0};
        return blendTarget(p,slot,{address[1],fixtureCapacity,960,544},address[0],overlay);
    }
    return patternCommands(p,slot,job==1?1:job==3?0:2,address[writer(job)]);
}

}
