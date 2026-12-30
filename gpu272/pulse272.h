#pragma once
namespace zorn::g272 {
// Writer is the passive worker only. All times are KeQueryInterruptTimePrecise
// in 100 ns. Summaries observe the queues, never change a fence or a lease.
struct Pulse {
    using U=unsigned;
    using Tick=unsigned long long;
    struct Point {
        Tick at;
        U flips,requests,published,serial,panel,depth,work,bits;
    };
    struct Gap {
        Tick begin,end;
        U flips,requests,published,jobs,panel,depth,work,bits,passes,pad;
    };
    struct Report {
        U armed,fresh,expired,other,backoff,races,aborted,records;
        U epochs,proven,rearms,recovered,late,poll,progress,unproven;
        Gap gaps[12];
    } log;
    Point first;
    Tick retired,watch;
    U dpc,seen,drain,banned,serial,events,gpuDpc,reason,proof,pollDpc;
    bool waiting,polling;
    static bool newer(U a,U b){return a!=b && a-b<0x80000000u;}
    // The first sample at the new flip belongs to the next interval. In
    // particular the work that *ends* a pause isn't treated as backlog.
    U passes,depth,work,flags;
    Point previous;
    void sample(Point p){
        if(!p.at || !p.flips || p.at<=previous.at){first=previous={};return;}
        if(first.flips!=p.flips){
            if(first.at && previous.at-first.at>=500000 && newer(p.flips,first.flips)){
                auto &g=log.gaps[log.records++%12];
                g={first.at,previous.at,first.flips,previous.requests-first.requests,
                    previous.published-first.published,previous.serial-first.serial,
                    previous.panel-first.panel,depth,work,flags,passes,0};
            }
            first=p;passes=depth=work=flags=0;
        }
        if(p.depth>depth)depth=p.depth;
        if(p.work>work)work=p.work;
        flags|=p.bits;++passes;previous=p;
    }
    // Only a fresh panel DPC can unlock one longer *idle* sleep. Work,
    // control and power events can interrupt the timer at any point.
    U idle(bool safe,U count,U epoch,U ordinary){
        if(drain!=epoch){drain=epoch;banned=0;seen=count;return ordinary;}
        if(!safe || !newer(count,seen) || ordinary>50000)return ordinary;
        if(banned){
            U n=count-seen;seen=count;banned=n>=banned?0:banned-n;
            ++log.backoff;return ordinary;
        }
        seen=count;
        return 88000; // one 120 Hz interval plus a watchdog margin
    }
    bool begin(U current,U epoch,bool safe,U span){
        if(!safe || epoch!=drain || span<=50000){++log.aborted;return false;}
        if(current!=seen){++log.races;return false;}
        dpc=current;waiting=true;++log.armed;return true;
    }
    void finish(U current,U epoch,bool timer){
        if(!waiting)return;
        waiting=false;
        if(epoch!=drain){++log.other;return;}
        if(newer(current,dpc))++log.fresh;
        else if(timer){++log.expired;banned=32;}
        else ++log.other;
    }
    void arm(Tick done,U issued,U hits,U dpcs,bool retry){
        if(proof==1)++log.unproven;
        ++log.epochs;log.rearms+=retry;
        retired=done;serial=issued;events=hits;gpuDpc=dpcs;reason=retry;proof=1;
    }
    // Require a fresh submission, IRQ, DPC and verified tag retirement in
    // this arm epoch. A DPC alone cannot vouch for the resumed channel.
    bool check(Tick done,U issued,U hits,U dpcs,bool safe){
        if(proof!=1)return false;
        if(!safe || done<retired){++log.unproven;proof=0;return false;}
        if(done==retired || !newer(issued,serial) || !newer(hits,events) || !newer(dpcs,gpuDpc))return false;
        ++log.proven;log.recovered+=reason;proof=2;
        return true;
    }
    void watchdog(Tick done,U count){
        ++log.late;polling=true;watch=done;pollDpc=count;
    }
    void checked(Tick done,U count){
        if(!polling)return;
        polling=false;
        if(count==pollDpc){++log.poll;log.progress+=done>watch;}
    }
};
static_assert(sizeof(Pulse::Report)==736);
}
