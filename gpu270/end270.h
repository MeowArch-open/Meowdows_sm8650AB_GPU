#pragma once
namespace zorn::g270 {
struct Stats {
    unsigned motion,completed,confirmed,ambiguous,unsafe,overlap;
    unsigned firstAc,firstWr,lastAc,lastWr,lastAgeUs,broken;
};
static_assert(sizeof(Stats)==48);

// A manual command started from the verified WR end of a previous scan.
// Some controllers increment AC only at the end of this transfer. Keep
// this evidence separate from an already progressing overlapping scan.
struct Finish {
    using U=unsigned;
    using Tick=unsigned long long;
    Tick since;
    U last;
    bool invalid;
    bool observe(U line,U status,U flush,U delta,Tick age,U start,bool manual){
        if(invalid || !age || age>=250000)return false;
        if(!manual || start || flush){
            if(since)invalid=true;
            return false;
        }
        if(!delta && status==0x30 && line && line<3200){
            if(!since)since=age;
            if(age<since || line<last)invalid=true;
            last=line;
            return false;
        }
        // No credit for an old endpoint, jumps in AC, a second transfer,
        // a drop in WR, or an unsupported scheduler state.
        if(!since)return false;
        if(age<=since || delta>1 || !line || line>3200 || line<last){
            invalid=true;
            return false;
        }
        return delta==1 && line==3200 && status==1;
    }
};
}
