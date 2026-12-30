#pragma once
namespace zorn::g273 {
using U = unsigned int;
using Tick = unsigned long long;

// Private scheduler tickets carry a target identity across Patch. The GPU VA
// may be relocated. The live ledger and permissions are checked on each launch.
inline bool replay(U progress,Tick saved,Tick current,U ops) {
    return !progress || (saved && saved==current && progress<ops);
}
inline bool owner(U progress,U opens,U scan,bool partial) {
    return scan<2 && (progress ? opens!=0 && partial : opens==1);
}
inline U deadline(U hz,U ordinary) {
    if(ordinary!=88000 || hz<30 || hz>120)return ordinary;
    U ticks=(10000000u+hz-1)/hz+4666;
    return ticks<170000?ticks:170000;
}
template<class Q> inline bool quiescent(const Q &q) {
    return q.surface && !q.chain && !q.lost && !q.recording && !q.count &&
        q.read==q.write && q.lastSignal==q.retired;
}
struct Report {
    U shared,drained,waiting,missed,latePanel,lateGpu,longIdle,samples;
    Tick covered,gaps,limited,peakWarm;
    U throttle,released,active,clamps;
};
static_assert(sizeof(Report)==80);
inline Report log;
// Worker only. Trip273 stays ABI compatible. Heat274 reports time in 100 ns.
// Four exclusive causes at the last full TSENS decision partition Trip.limited.
// ACK dwell is independent and can include gaps in sensor observations.
struct HeatReport {
    Tick lowDemand,sensorBound,otherBound,tripBound;
    Tick ackBelow,ackAt,ackAbove,ackUnknown;
    U rounds,skipped,invalid,late,retryOk,activeRounds;
    U cutRounds,sent,acked,failed,pending,blocked;
};
static_assert(sizeof(HeatReport)==112);
struct Heat {
    HeatReport extra;
    Tick last,warm,cool,lastWorker;
    enum Cause : U { Low, Sensor, Other, Trip } prior;
    U prev;

    // Every worker pass, before a new decision or an echo changes the index.
    // Count nominal OPP residency, not wall power or requested frequency.
    void account(const Report &r,Tick now,U index) {
        if(r.active && lastWorker && now>lastWorker){
            const Tick dt=now-lastWorker;
            if(dt>5000000 || index>=12)extra.ackUnknown+=dt;
            else if(index<8)extra.ackBelow+=dt;
            else if(index==8)extra.ackAt+=dt;
            else extra.ackAbove+=dt;
        }
        lastWorker=now;
    }

    // A stale retry can expire and a second round finish in the same call.
    // Never bridge the invalid round, even if the second temperature is good.
    void sample(Report &r,Tick now,U value,bool valid,U advanced=1,bool retried=false) {
        if(!advanced)return;
        const Tick dt=last && now>last ? now-last : 0;
        last=now;
        ++extra.rounds;
        extra.skipped+=advanced-1;
        extra.invalid+=!valid || !value;
        extra.late+=dt>5000000;
        const bool full=advanced==1 && valid && value;
        extra.retryOk+=full && retried;
        if(!full || !prev || !dt || dt>5000000){
            r.gaps+=dt;warm=cool=0;
        }else{
            r.covered+=dt;
            if(r.active){
                r.limited+=dt;
                switch(prior){
                case Low:    extra.lowDemand+=dt;break;
                case Sensor: extra.sensorBound+=dt;break;
                case Other:  extra.otherBound+=dt;break;
                case Trip:   extra.tripBound+=dt;break;
                }
            }
            warm=value>=780 && prev>=780 ? warm+dt : 0;
            cool=value<=740 && prev<=740 ? cool+dt : 0;
            if(warm>r.peakWarm)r.peakWarm=warm;
            if(!r.active && warm>=10000000){r.active=1;++r.throttle;}
            if(r.active && cool>=20000000){r.active=0;++r.released;}
        }
        prev=full?value:0;
        r.samples+=full;
    }
    U cap(Report &r,U demand,U floor) const {
        const U limit=floor>8?floor:8;
        if(r.active && demand>limit){++r.clamps;return limit;}
        return demand;
    }
    // Only classify the decision at the TSENS boundary. Calls between
    // observations still enforce the live cap and track HFI separately.
    void classify(const Report &r,U requested,U sensorCap,U before,U after,U floor) {
        if(!r.active || !prev)return;
        ++extra.activeRounds;
        const U limit=floor>8?floor:8;
        if(after<before){prior=Trip;++extra.cutRounds;}
        else if(requested<=limit)prior=Low;
        else if(sensorCap<=limit)prior=Sensor;
        else prior=Other;
    }
    template<class Channel>
    void votes(const Channel &c,U requests,U acks,U before,U after) {
        // A delayed high echo may be followed by an immediate downvote.
        // Attribute the echo to the old vote before recording the new one.
        if(extra.pending && c.acks!=acks){
            ++extra.acked;extra.pending=0;
        }
        if(c.error){
            if(extra.pending){++extra.failed;extra.pending=0;}
            if(before>after)++extra.blocked;
            return;
        }
        if(c.requests!=requests && c.pending && c.target==after && before>after){
            ++extra.sent;extra.pending=1;
        }
    }
};
inline Heat sensor;
}
