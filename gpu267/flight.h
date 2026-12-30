#pragma once
// A single passive-level worker publishes snapshots. Dxgkrnl can interrupt it
// at any point. Each slot has a commit generation. Readers never wait for an
// interrupted writer, dereference a saved pointer or read a live GPU register.
namespace zorn::g267 {
struct FlightData {
    using U=unsigned;
    U serial,retiredLo,retiredHi,read,write,depth,head,ageUs;
    U observed,events,dpcs,outstanding,flags,preempt,late,rechecks;
};
struct FlightLog {
    using U=unsigned;
    static constexpr U magic=0x3736325a, size=4;
    struct Item {U seq,words[16];};
    struct Record {U tag,bytes,reason,entries;Item recent[size];};
    static_assert(sizeof(FlightData)==64 && sizeof(Record)==288);
    U latest;
    Item ring[size];
    static U load(const U &v){return __atomic_load_n(&v,__ATOMIC_ACQUIRE);}
    static void set(U &v,U value){__atomic_store_n(&v,value,__ATOMIC_RELEASE);}
    void save(const FlightData &src){
        U next=load(latest)+1;if(!next)next=1;
        auto &slot=ring[next%size];
        set(slot.seq,0);
        U data[16];__builtin_memcpy(data,&src,sizeof data);
        for(U j=0;j<16;++j)set(slot.words[j],data[j]);
        set(slot.seq,next);
        set(latest,next);
    }
    // No more than four probes, including if a writer is parked by a bugcheck.
    bool collect(U reason,void *out,unsigned long long bytes)const{
        if(!out || bytes<sizeof(Record))return false;
        Record r{};r.tag=magic;r.bytes=sizeof r;r.reason=reason;
        for(U seq=load(latest),i=0;seq && i<size;++i,--seq){
            auto &slot=ring[seq%size];
            if(load(slot.seq)!=seq)continue;
            Item item{};item.seq=seq;
            for(U j=0;j<16;++j)item.words[j]=load(slot.words[j]);
            if(load(slot.seq)==seq)r.recent[r.entries++]=item;
        }
        if(!r.entries)return false;
        __builtin_memcpy(out,&r,sizeof r);
        return true;
    }
};
}
