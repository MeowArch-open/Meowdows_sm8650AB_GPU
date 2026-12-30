#pragma once
namespace zorn::g266 {
// One producer: the PASSIVE scanout worker. Slots are reused, so a repeated
// index is insufficient to match an acknowledgement to the current transaction.
struct Tickets275 {
    using Number=unsigned long long;
    Number submitted,verified,front,released;
    unsigned previous,target,owned;
    bool open;
    bool idle(unsigned from,unsigned to)const{
        return !open && from!=to && (!front || owned==from);
    }
    void start(unsigned from,unsigned to){
        previous=from;target=to;open=true;
        if(!++submitted)++submitted;
        verified=0;
    }
    bool pending(unsigned to)const{return open && !verified && target==to;}
    bool confirm(unsigned to){
        if(!pending(to))return false;
        verified=submitted;
        return true;
    }
    bool permit(unsigned from,unsigned to)const{
        return open && submitted && verified==submitted && previous==from && target==to &&
               (!front || owned==from);
    }
    // Only invoked after the old aliases have been invalidated and old
    // scan pins returned. Never invoked from the interrupt path.
    void retire(){
        released=front;front=verified;owned=target;open=false;
    }
    static bool postedWait(bool advancing,bool end,unsigned line,bool blocked){
        return advancing && !end && !blocked && line>=128 && line<2200;
    }
};
}
