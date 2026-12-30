#pragma once
namespace zorn::g266 {
// Read only on the passive scan worker. Offsets and source/divider codes are
// shared with clock/clock.inc, which observes the same block before EBS.
constexpr U pllPage=0x0af00000,rcgPage=0x0af08000;
struct ClockFields {
    U cb,cmd,cfg,mode,op,l,alpha,hz;
};
enum ClockResult : U { Absent=0, Gated, Updating, Parent, PllOff, Changed, Invalid, Valid };
template<class Read> ClockResult sampleClock(Read read,ClockFields &f,bool rcg,bool pll) {
    f={};
    if(!rcg)return Absent;
    f.cb=read(false,12);
    if((f.cb&0xd0000001u)!=1 || f.cb==~0u)return Gated;
    f.cmd=read(false,216);
    if(f.cmd&0x80000001u)return Updating;
    f.cfg=read(false,220);
    if((f.cfg&0x371fu)!=0x105u)return Parent;
    if(!pll)return Absent;
    f.mode=read(true,0);
    if((f.mode&0x80000001u)!=0x80000001u || f.mode==~0u)return PllOff;
    f.op=read(true,4);
    if(f.op!=1)return PllOff;
    f.l=read(true,16); f.alpha=read(true,20);
    if(! (f.l&65535) || f.alpha>65535)return Invalid;
    if(f.l!=read(true,16) || f.alpha!=read(true,20) || f.op!=read(true,4) ||
       f.mode!=read(true,0) || f.cfg!=read(false,220) || f.cmd!=read(false,216) ||
       f.cb!=read(false,12))return Changed;
    // PLL0, HID=5. Keep the raw L and ALPHA for host reconstruction.
    auto hz=(6400000ull*((f.l&65535)*65536ull+f.alpha)+32768)/65536;
    if(hz<80000000 || hz>520000000)return Invalid;
    f.hz=U(hz);
    return Valid;
}
// 32 bytes in place of the unused first historical scan sample. No added
// pixel reads. Clock status, counts, and the pending CTL population at 7 ms.
struct Pulse {
    U tag, samples, status, hz, pending, acMoved, mdpMoved, suppressed;
};
static_assert(sizeof(Pulse)==32);
struct ScanClock {
    Pulse pulse;
    U results[8];
    ClockFields last;
    U assigned, mapped, live, first, low, high, changes, status, origin;
    bool sampled;
    void begin(){sampled=false;}
    void check(Fence now,Fence started,U mask,U ac,U mdp){
        if(sampled || now<started || now-started<70000 || now-started>100000)return;
        sampled=true;
        if(!mask)return;
        ++pulse.pending;
        pulse.acMoved+=ac!=0;
        pulse.mdpMoved+=mdp!=0;
    }
    template<class Read> void capture(Read read,U done){
        ClockFields f{};
        const auto s=sampleClock(read,f,(mapped&1)!=0,(mapped&2)!=0);
        last=f; ++results[s];status=s;origin=done;
        if(s==Valid){
            ++live;
            if(!first)first=f.hz;
            if(!low || low>f.hz)low=f.hz;
            if(high<f.hz)high=f.hz;
            if(pulse.hz && pulse.hz!=f.hz)++changes;
        }
        pulse.status=s|(assigned<<4)|(mapped<<8);pulse.hz=f.hz;
        ++pulse.samples;
        pulse.tag=0x3636324d; // M266
    }
};
}
