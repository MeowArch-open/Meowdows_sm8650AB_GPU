#pragma once
namespace zorn::g268 {
// Append-only. Measure actual clipped source/destination in display pixels.
// No addresses retained. Check, Set and verified latch may be concurrent.
struct Video {
    enum Step:unsigned {Checked,Supported,Accepted,Latched};
    struct Row {
        alignas(8) volatile LONG64 key;
        volatile LONG counts[4];
    } rows[16];
    volatile LONG overflow[4];
    template<class View>
    void record(const View &v,Step stage){
        const auto &s=v.src;
        const auto &d=v.dst;
        if(!s.w || !s.h || !d.w || !d.h || (s.w|s.h|d.w|d.h)>65535)return;
        const LONG64 key=LONG64(s.w | (1ull*s.h<<16) | (1ull*d.w<<32) | (1ull*d.h<<48));
        for(auto &r:rows){
            auto found=__atomic_load_n(&r.key,__ATOMIC_ACQUIRE);
            if(!found)found=InterlockedCompareExchange64(&r.key,key,0);
            if(!found || found==key){
                InterlockedIncrement(&r.counts[stage]);
                return;
            }
        }
        InterlockedIncrement(&overflow[stage]);
    }
};
static_assert(sizeof(Video)==400);
}
