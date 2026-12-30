#pragma once
#include "plan.h"
namespace zorn::g266 {
// Counterfactual clock request in Hz. Not a hardware vote. Keep the real
// five-node bus voter and the measured clock in ScanClock266 independent.
struct Demand275 {
    static constexpr U rates[]={85714286,100000000,150000000,200000000,
                                325000000,402000000,514000000};
    U target,peak,over,up,down,steady,observed[7];
    // Two 720-wide mixers. For downscaling account for the source work
    // in each output line. Parallel rectangles can share a fetch engine.
    static Fence load(const Plan &p,U hz){
        if(!hwHz(hz) || p.count>maxPipes)return 0;
        Fence pixels=720ull*3200;
        Fence byPipe[11]{};
        for(U i=0;i<p.count;++i){
            const auto &r=p.pipe[i];
            if(!r.id || r.id>10 || !r.dst.h || !r.src.w || !r.src.h)return 0;
            auto n=ceilDiv(Fence(r.src.w)*r.src.h*3200,r.dst.h);
            auto &sum=byPipe[r.id];
            sum+=n;
            if(sum>pixels)pixels=sum;
        }
        // Provisional 20 percent margin. Round up, never wrap a request.
        return ceilDiv(pixels*hz*6,5);
    }
    void sample(const Plan &p,U hz){
        Fence requested=load(p,hz);
        if(!requested)return;
        U index=0;
        while(index<6 && rates[index]<requested)++index;
        if(requested>rates[6])++over;
        U candidate=rates[index];
        if(candidate>peak)peak=candidate;
        if(candidate>target){target=candidate;steady=0;++up;}
        else if(candidate==target)steady=0;
        else if(++steady>=8){target=candidate;steady=0;++down;}
        for(U i=0;i<7;++i)if(target==rates[i])++observed[i];
    }
};
}
