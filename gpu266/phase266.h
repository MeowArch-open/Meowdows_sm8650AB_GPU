#pragma once
#include "edge266.h"
#include "cadence.h"
namespace zorn::g266 {
// Use this only after moveRgb has checked every live pipe, format, mixer,
// stage and route. A changed route always needs the full programming path.
constexpr U routeBits=(3u<<6)|(1u<<17);
constexpr U sourceBits=7u|(1u<<18)|(15u<<11)|(3u<<24);
constexpr U rgbFlush(U plan,U fallback,bool eligible){
    return eligible && (plan&(routeBits|3))==(routeBits|3) &&
           (plan&(sourceBits&~3u)) && !(plan&~(routeBits|sourceBits))
           ? (plan&sourceBits) : (fallback|plan);
}
// A point belongs to the same pending surface through its verified latch.
// No pixels, process identifiers, addresses or inferred completions.
struct Point {
    U rd,wr,ar,status,flush,ageUs,panelTicks;
};
struct Phase {
    U serial,startLo,done,shape,mask,peak,ctlUs,acUs,mdpUs,spanUs,valid,baseAc,postTicks;
    Point points[5]; // before CTL_FLUSH, first poll in each of three bins, receipt
};
struct PhaseRing {
    static constexpr U count=42;
    Phase rows[count];
    U used;
    void push(const Phase &row){
        // Avoid division by a monotonically growing 64-bit time.
        if(used==~0u) return;
        auto &dst=rows[used%count];
        dst=row;
        dst.serial=++used;
    }
};
static_assert(sizeof(Phase)==192 && sizeof(PhaseRing)<=8192);
struct PhaseProbe {
    Phase row;
    Sample initial;
    bool armed;
    static U elapsed(const Sample &a,const Sample &b){
        Tick d;
        return a.control==b.control && delta(a,b,Panel,d)?U(d):~0u;
    }
    template<class Bus> void point(Bus &io,U ctl,U iface,U index,const Sample &s,U age,U flush){
        auto &v=row.points[index];
        v.rd=(s.valid&Lines)?s.line:~0u;
        v.wr=s.writeLine;
        v.ar=io.read(iface,0x2c0);
        v.status=io.read(ctl,0x64);
        v.flush=flush;v.ageUs=age;
        v.panelTicks=elapsed(initial,s);
        row.valid|=1u<<index;
    }
    template<class Bus> void begin(Bus &io,U ctl,U iface,U bits){
        auto read=[&](U offset){return io.read(iface,offset);};
        initial=capture(read);
        row={};row.mask=bits;
        point(io,ctl,iface,0,initial,0,io.read(ctl,0x18));
        armed=true;
    }
    template<class Bus> void update(Bus &io,U ctl,U iface,const EdgeObserver &e,U k){
        if(!armed || !(e.seen&(1u<<k)) || row.valid&(1u<<k))return;
        point(io,ctl,iface,k,e.saved[k],e.last[k].ageUs,e.last[k].flush);
    }
    bool close(const EdgeObserver &e,const Cadence &c){
        if(!armed)return false;
        armed=false;
        if(!(row.valid&16) || row.valid!=e.seen || c.previous<c.start ||
           c.previous-c.start>1500000 || !c.configured())return false;
        row.startLo=U(c.start);row.done=c.log.done;row.shape=c.log.shape;
        row.peak=e.peak;row.baseAc=c.baseAc;row.postTicks=elapsed(initial,e.saved[0]);
        row.ctlUs=c.seen&Cadence::ctlBit?c.ctlAt:~0u;
        row.acUs=c.seen&Cadence::acBit?c.acAt:~0u;
        row.mdpUs=c.seen&Cadence::mdpBit?c.mdpAt:~0u;
        row.spanUs=U((c.previous-c.start)/10);
        return true;
    }
};
}
