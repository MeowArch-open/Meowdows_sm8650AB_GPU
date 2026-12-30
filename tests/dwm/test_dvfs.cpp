// Host simulation. Feed captured worker intervals as five integers per row.
// HFI acknowledgements are synthetic. No hardware clocks or MMIO here.
#include <cassert>
#include <cstdio>
#include <cstring>
namespace zorn::desktop::mini {
using U = unsigned;
using Fence = unsigned long long;
}
#include "../../src/dwm/kmd/dvfs.h"
using namespace zorn::desktop::mini;
struct Queue {
    U data[3072]{}, rings{}, clears{};
    power::Channel c{};
    bool online = true;
    Queue() {
        U init[] = {0,168,6,12,3,3};
        std::memcpy(data,init,sizeof init);
        for (U i=0; i<3; ++i) {
            U *q=data+6+12*i;
            q[0]=1; q[1]=0x60009000+i*4096; q[2]=0xa00+i; q[3]=1024;
        }
        data[16]=data[17]=232;
        U boot[]={0x50041e,1,1,power::vote(0)};
        std::memcpy(data+1024+228,boot,sizeof boot);
        data[28]=data[29]=1020;
        c.ring=data;
    }
    bool owned() { return online; }
    void door() { ++rings; }
    void clear() { ++clears; }
    void fence() {}
    void response() {
        U pos=data[28];
        data[16]=data[17];
        data[2048+pos]=0x1037e;
        data[2049+pos]=c.sequence<<20 | 0x41e;
        data[2050+pos]=0;
        data[29]=(pos+4)&1023;
    }
};
static void protocol() {
    Queue q;
    for (U i=0;i<8200;i++) {
        auto &c=q.c;
        U idx=(i+1)%12, at=q.data[17];
        c.service(q,100,idx);
        assert(q.rings==i+1 && c.pending && !c.error);
        assert(q.data[1024+at]==(c.sequence<<20|0x41e));
        assert(q.data[1026+at]==idx+1 && q.data[1027+at]==power::vote(idx));
        c.service(q,1000,0);
        assert(q.rings==i+1 && c.index==i%12);
        q.response();
        c.service(q,1050,0);
        assert(!c.pending && !c.error && c.index==idx && c.acks==i+1 && c.maxUs==95);
    }
    for(U f=0;f<13;f++) {
        Queue x;
        if (f==0) x.online=false;
        if (f==1) x.data[17]=1024;
        if (f==2) x.data[29]=2;
        if (f==3) x.data[16]=4;
        if (f==4) x.data[1024+228]^=1;
        if (f==5) x.data[29]=0;
        x.c.service(x,2000,1);
        if (f<6) assert(!x.rings && x.c.error);
        else {
            if (f!=6) x.response();
            if (f==7) x.data[3070]=1;
            if (f==8) x.data[3069]^=1u<<20;
            if (f==9) x.data[3068]=0x1027e;
            if (f==10) x.data[3069]^=1;
            if (f==11) x.data[29]=12;
            if (f==12) x.online=false;
            x.c.service(x,1002000,0);
            assert(x.rings==1 && x.c.error && !x.c.acks && !x.c.index);
        }
        x.c.service(x,3000000,2);
        assert(!x.clears && x.rings==U(f>=6));
    }
    puts("PASS 8200 synthetic DCVS transitions, ring/sequence wraps, delayed ACK, 13 fault cases");
}
int main() {
    constexpr U blue=2368u<<16|1152;
    static_assert(power::displayFloor(blue,120,11,false)==3);
    static_assert(power::displayFloor(blue,60,11,false)==2);
    static_assert(power::displayFloor(blue,30,11,false)==0);
    static_assert(power::displayFloor(3200u<<16|1440,120,11,false)==3);
    static_assert(power::displayFloor(blue,120,0,false)==0);
    static_assert(power::displayFloor(blue,120,3,false)==3);
    static_assert(power::displayFloor(blue,120,6,false)==3);
    static_assert(power::displayFloor(3200u<<16|240,120,11,false)==0);
    static_assert(power::displayFloor(blue,120,11,true)==0);
    static_assert(power::displayFloor(0,120,11,false)==0);
    protocol();
    constexpr U ok = 1u<<21;
    power::Thermal therm{};
    U sensors[8]{};
    therm.cap=3;
    Fence now=1;
    auto sample = [&](){
        now+=500000;
        auto read=[&](U i){return sensors[i];};
        therm.observe(now,read);
        if(therm.retry) therm.observe(now+200000,read);
    };
    sample();
    assert(therm.invalid==1 && therm.cap==3);
    for(auto &v:sensors) v=ok+510;
    sample();
    assert(therm.current==510 && therm.cap==11);
    for (U i=0;i<8;i++) {
        sensors[i]=ok+915;
        sample();
        assert(therm.current==915 && therm.cap==0);
        sensors[i]=0xffffffffu;
        sample();
        assert(!therm.cap);
        sensors[i]=ok+862;
        sample();
        assert(!therm.cap);
        sensors[i]=ok+823;
        sample();
        assert(therm.cap==3);
        sensors[i]=ok+790;
        sample();
        assert(therm.cap==6);
        sensors[i]=ok+510;
        sample();
        assert(therm.cap==11 && therm.maximum==915);
    }
    power::Thermal trial{};
    trial.cap=3;
    U reads=0;
    for (U i=0;i<8;i++) {
        trial.observe(1+10000*i,[&](U j){
            assert(j>=i);
            ++reads;
            return j==i ? ok+420+i : 550;
        });
        if(i!=7) assert(trial.cap==3 && !trial.current && trial.retry);
    }
    assert(reads==36 && trial.cap==11 && trial.current==427 && !trial.retry);
    assert(trial.first==1 && trial.last==255 && trial.recovered==1);
    trial.observe(500001,[&](U j){return j==4?ok+913:0;});
    assert(trial.cap==0 && trial.retry);
    trial.observe(700001,[&](U){assert(false);return 0;});
    assert(!trial.current && !trial.retry && !trial.cap && trial.missed==239);
    trial.observe(1000001,[&](U j){return j==4?0:ok+520;});
    assert(trial.mask==239 && !trial.cap);
    trial.observe(1010001,[&](U j){assert(j==4);return ok+581;});
    assert(trial.current==581 && trial.cap==11);
    puts("PASS K80 staggered VALID, incomplete hot set, deadline and fresh mask");
    power::Policy p{};
    U jobs=0, flips=0;
    for (U i=1;i<=20;++i) {
        if(i<4){jobs+=60;flips++;}
        p.sample(i*500000ull,i*960000ull,i*8000ull,jobs,flips,false);
        if(i==3||i==5) assert(p.desired==11);
        if(i>=6) assert(!p.desired);
    }
    p.sample(10500000,20160000,1000000,200,10,false);
    assert(p.desired==11);
    p.sample(11000000,21120000,1900000,300,20,true);
    assert(!p.desired);
    constexpr U loads[12]={0,2,4,6,9,12,16,20,25,32,40,50};
    for(U k=0;k<12;k++) {
        p={};
        p.sample(500000,960000,0,1,1,false);
        p.sample(1000000,1920000,loads[k]*9600,1,1,false);
        assert(p.desired==k);
    }
    puts("PASS all 12 levels, stable and idle, 8 sensors, invalid readings, 3 trip levels, cooldown");
    p={};
    Fence tick,xo,busy;
    U n[12]{}, changes=0;
    while(std::scanf("%llu %llu %llu %u %u",&tick,&xo,&busy,&jobs,&flips)==5) {
        U last=p.desired;
        p.sample(tick,xo,busy,jobs,flips,false);
        ++n[p.desired];
        changes+=p.desired!=last;
    }
    std::printf("Input trace (~200 ms), uncapped policy only: ");
    for (U k=0;k<12;k++) std::printf("%u=%u ",power::mhz[k],n[k]);
    std::printf("changes=%u\n",changes);
    assert(n[0] && n[11] && changes);
}
