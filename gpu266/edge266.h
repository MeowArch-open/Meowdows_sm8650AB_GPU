#pragma once
#include "scanmarks.h"
namespace zorn::g266 {
using namespace scanmarks;
// One passive writer. Store completion-aligned observations so the 7ms bin
// belongs to the same commit as its later CTL acknowledgement.
struct EdgeRecord {
    Word tag,control,done,shape;
    unsigned short at[3],panel[3],mdp[3],lines[3],writes[3];
    unsigned short okPanel,onePanel,twoPanel,okMdp,oneMdp,twoMdp,switched;
};
static_assert(sizeof(EdgeRecord)==60);
struct EdgeRaw {
    Word init,rd,wr,frame,interfaceLine,flags,ageUs,flush;
};
struct EdgeObserver {
    EdgeRecord log;
    EdgeRaw last[5];
    Sample saved[5];
    Word seen,peak;
    bool active;
    template<class Read> void take(Read read,Word slot,Word age,Word flush){
        auto v=capture(read);
        saved[slot]=v;
        last[slot]={v.initial,v.line,v.writeLine,v.rdFrame,v.interfaceLine,v.valid,age,flush};
        seen|=1u<<slot;
    }
    template<class Read> void begin(Read read,Word width,Word reserve){
        seen=0;active=true;
        peak=width | (reserve<<16);
        take(read,0,0,0);
    }
    template<class Read> void pending(Read read,Tick age100ns,Word flush){
        if(!active || !flush || age100ns<40000 || age100ns>=130000)return;
        Word k=Word((age100ns-40000)/30000)+1;
        if((seen>>k)&1)return;
        take(read,k,Word(age100ns/10),flush);
    }
    void count(Word source,unsigned short &valid,unsigned short &one,unsigned short &two){
        Tick ticks;
        if(delta(saved[0],saved[4],source,ticks)){
            ++valid;
            one+=ticks>=144000 && ticks<=176000;
            two+=ticks>=288000 && ticks<=352000;
        }
    }
    template<class Read> void finish(Read read,Tick age100ns){
        if(!active)return;
        active=false;
        if(age100ns>1500000)return;
        take(read,4,Word(age100ns/10),0);
        log.tag=0x36363245u;
        log.control=saved[0].control;
        log.shape=peak;
        ++log.done;
        bool changed=false;
        for(Word k=1;k<=4;++k){
            if(!((seen>>k)&1)){ last[k]={};continue; }
            const auto &v=saved[k];
            changed|=v.control!=saved[0].control;
        }
        if(changed){ ++log.switched;return; }
        count(Panel,log.okPanel,log.onePanel,log.twoPanel);
        count(Mdp,log.okMdp,log.oneMdp,log.twoMdp);
        for(Word i=0;i<3;++i){
            if(!((seen>>(i+1))&1))continue;
            const auto &v=saved[i+1];
            ++log.at[i];
            Tick elapsed;
            if(delta(saved[0],v,Panel,elapsed) && elapsed)++log.panel[i];
            if(delta(saved[0],v,Mdp,elapsed) && elapsed)++log.mdp[i];
            if((saved[0].valid&v.valid&Lines) && saved[0].initial==v.initial){
                log.lines[i]+=saved[0].line!=v.line;
                log.writes[i]+=v.writeLine!=0;
            }
        }
    }
};
}
