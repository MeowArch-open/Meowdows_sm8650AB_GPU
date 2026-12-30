#pragma once
#include "plan.h"
namespace zorn::g266 {
// The DISP RSC has no active TCS. Android borrows the wake slot for an
// active-only request. Require exclusive ownership and an empty slot, never
// overwrite a firmware wake set or send requests on the APPS/GMU instance.
constexpr U rscPa=0xaf20000,clockPa=0xaf0c000;
struct Voter {
    static constexpr U irq=0x1c00, wake=irq+0x2a0, control=wake+0x24, enable=wake+0x2c;
    static constexpr U msg=wake+0x34,addr=msg+4,data=addr+4,reply=data+4;
    enum State:U {Off,Unavailable,Clock,Version,Busy,Ready,Sent,AckLost,Ownership,Shutdown};
    State state;
    U id,config,word,current,wanted,requests,complete,lowers,lastIRQ,lastStatus,peakUs;
    U old[3],low;
    Fence sent,lowSince;
    static constexpr U release=0x40000000;
    // Preserve the original 80-byte diagnostic prefix. Append the request
    // words and completion status for the new multi-domain transaction.
    U count,doneMask,words[5],fullAck;
    static constexpr U step=24, all=31, waits=29;
    static_assert(wake+0x40+4*step<8192);
    static constexpr U address(U i){
        // Stock DISP DRV0 VCD order. SH0/SH1 share a commit domain.
        return i==0?0x50000:i==1?0x50004:i==2?0x50008:i==3?0x50028:0x50068;
    }
    static constexpr U enableMask(U n){return n==5?all:1;}
    static constexpr U waitMask(U n){return n==5?waits:0;}
    // rpmh_write_batch forces a response for every command, including
    // noncommitting SH0. Only the four VCD tails are in the wait mask.
    static constexpr U message(U){return 0x10108;}
    // Recover a conservative traffic bound from MM0's ceil(2*t/2350000).
    // This keeps the existing MM0 vote and its hysteresis authoritative.
    // Both memory nodes have four channels and BCM width = channels*buswidth.
    // The stock integer division floors after converting to kB/s.
    static constexpr U memory(U request,U unit){
        if(request==release)return release;
        U kb=(request&0x3fff)*1175;
        Fence avg=Fence(kb)*1000/unit,peak=Fence(kb)*4000/unit;
        return 0x60000000u|(U(avg?avg:1)<<14)|U(peak?peak:1);
    }
    static constexpr U encode(U request,U i){
        if(i==3)return request;
        if(i==0 || i==1){
            U v=memory(request,i?4800000:4700000);
            return i?v&~release:v;
        }
        // Only the normal enable mask. Do not request auxiliary or GPU
        // performance masks. No active bandwidth means valid=0.
        return request==release ? release:0x60000001;
    }
    template<class IO> bool open(IO &io,bool exclusive) {
        if(!exclusive){state=Unavailable;return false;}
        if(!io.clock()){state=Clock;return false;}
        id=io.read(0);config=io.read(12);
        if(((id>>16)&255)!=3 || (config&63)<2 || !(config>>27) || config==~0u){
            state=Version;return false;
        }
        if(!free(io)){state=Busy;return false;}
        // Restrict the five-command transaction to the exact captured RSC.
        // Other compatible revisions retain the single MM0 request.
        count=(id==0x30200 && config==0x80000002u)?5:1;
        state=Ready;
        return true;
    }
    template<class IO> bool free(IO &io) const {
        return !io.read(irq) && !io.read(irq+4) && !io.read(enable) &&
            !io.read(control) && !io.read(wake+0x20) && io.read(wake+0x28)==1;
    }
    template<class IO> bool owns(IO &io) const {
        return io.clock() && io.read(0)==id && io.read(12)==config;
    }
    template<class IO> static bool sync(IO &io,U off,U value){
        io.write(off,value);
        for(U i=0;i<32;i++)if(io.read(off)==value)return true;
        return false;
    }
    template<class IO> bool intact(IO &io)const{
        for(U i=0;i<count;++i)
            if(io.read(msg+i*step)!=message(i) ||
               io.read(addr+i*step)!=(count==5?address(i):address(3)) ||
               io.read(data+i*step)!=words[i])return false;
        return true;
    }
    template<class IO> bool submit(IO &io,Fence now,U request) {
        if(state!=Ready || (!request && !current))return false;
        if(!owns(io) || !free(io)){state=Ownership;return false;}
        for(U j=0;j<3;j++)old[j]=io.read(msg+j*4);
        for(U i=1;i<count;++i)for(U j=0;j<3;j++)
            io.saved[i-1][j]=io.read(msg+i*step+j*4);
        word=request?request:release;
        doneMask=0;
        for(U i=0;i<count;++i){
            words[i]=count==5?encode(word,i):word;
            io.write(msg+i*step,message(i));
            io.write(addr+i*step,count==5?address(i):address(3));
            io.write(data+i*step,words[i]);
        }
        if(!intact(io) || !free(io) ||
           (count==5 && !sync(io,wake+0x20,waits)) ||
           !sync(io,enable,enableMask(count)) || !sync(io,irq,2) || !sync(io,control,1<<16)){
            state=Ownership;return false;
        }
        sent=now;
        state=Sent;
        ++requests;
        io.write(control,0x1010000);
        return true;
    }
    // A timeout, partial response, foreign IRQ or ownership change must
    // never clear an in-flight TCS. Stop voting without claiming completion.
    template<class IO> void poll(IO &io,Fence now){
        if(state!=Sent)return;
        if(!owns(io) || io.read(irq)!=2 || io.read(enable)!=enableMask(count) ||
           io.read(wake+0x20)!=waitMask(count) || !intact(io)){state=Ownership;return;}
        lastIRQ=io.read(irq+4);
        if(lastIRQ&~2u){state=Ownership;return;}
        doneMask=0;
        if(lastIRQ&2)for(U i=0;i<count;++i){
            U status=io.read(reply+i*step);
            if(i==(count==5?3u:0u))lastStatus=status;
            if((status&0x10100)==0x10100)doneMask|=1u<<i;
        }
        if(doneMask!=enableMask(count) || io.read(wake+0x28)!=1){
            if(now-sent>=200000)state=AckLost;
            return;
        }
        if(!sync(io,control,1<<16) || !sync(io,control,0) || !sync(io,enable,0) ||
           (count==5 && !sync(io,wake+0x20,0))){
            state=Ownership;return;
        }
        io.write(irq+8,2);
        if(!sync(io,irq,0) || !free(io) || !intact(io)){state=Ownership;return;}
        for(U i=0;i<count;++i)for(U j=0;j<3;j++)
            if(!sync(io,msg+i*step+j*4,i?io.saved[i-1][j]:old[j])){
                state=Ownership;return;
            }
        U elapsed=U((now-sent)/10);
        if(elapsed>peakUs)peakUs=elapsed;
        current=word==release?0:word;
        state=Ready;
        ++complete;
        if(count==5)++fullAck;
    }
    template<class IO> void service(IO &io,Fence now,Fence bytes,U hz){
        U next=vote(bytes,hz);
        // Even a transient lack of a new mode must not strand a pending
        // TCS. Retain the previous vote until a valid budget is known.
        poll(io,now);
        if(!next){low=0;return;}
        wanted=next;
        if(state!=Ready)return;
        if(next==current){low=0;return;}
        if(next<current){
            // Track the high-water mark of a sustained downvote window.
            // A changing crop must not keep the old peak pinned indefinitely.
            if(!low || now<lowSince){low=next;lowSince=now;return;}
            if(next>low)low=next;
            if(now-lowSince<1500000)return;
            next=low;
            ++lowers;
        }
        low=0;
        submit(io,now,next);
    }
    // Only the passive diagnostic worker may wait. Never let a change of
    // composition race a previous request or an outstanding downvote.
    template<class IO> bool reserve(IO &io,Fence bytes,U hz){
        U need=vote(bytes,hz);
        if(!need)return false;
        for(U i=0;i<512;i++){
            const auto now=io.now();
            poll(io,now);
            if(state==Ready){
                low=0;
                wanted=need;
                if(current>=need)return true;
                if(!submit(io,now,need))return false;
            }
            if(state!=Sent)return false;
            io.pause();
        }
        poll(io,io.now());
        return state==Ready && current>=need;
    }
    template<class IO> void close(IO &io){
        for(U i=0;i<64 && (state==Sent || (state==Ready && current));i++){
            if(state==Ready)submit(io,io.now(),0);
            if(state==Sent){io.pause();poll(io,io.now());}
        }
        if(state==Ready && !current)state=Shutdown;
        if(state==Sent)state=AckLost;
    }
};
}
