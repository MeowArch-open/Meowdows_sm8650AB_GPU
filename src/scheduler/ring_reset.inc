// Revoke only the private command subtree. Keep its physical pages pinned
// throughout OS cleanup. The root of the firmware ring is never replaced.
bool detachedForReset(Commands &c,U serial,U position){
    if(!c.hardware || !c.hardware->adapter)return false;
    auto &h=*c.hardware;
    auto &q=c.queue;
    auto &s=h.adapter->space;
    if(s.withdrawn){
        if(!s.attached || s.lost || !s.ledger || s.hw.context!=&h ||
           s.hw.branch!=h.engine.root-leafEntries || !vacantParents(s.hw.branch) ||
           s.hw.branch[0]!=((s.hw.firmware+137*pageBytes)|3) ||
           !h.engine.owns(h.engine.owner) || !s.hw.owned(&h))return false;
    }else if(!attached(h))return false;
    return !q.surface && !q.chain && !q.lost && !q.count && !q.recording &&
           q.serial==serial && q.retired==q.lastSignal && q.read==position && q.write==position &&
           !c.resident && !c.inputCount && !c.pendingWrite &&
           h.commandPages==pages+1 && !h.engine.root[pm4::branchIndex] &&
           READ_REGISTER_ULONG(c.ring.cp+6)==position && READ_REGISTER_ULONG(c.ring.cp+7)==position;
}
bool unlinkForReset(Commands &c){
    if(!c.hardware || !c.hardware->adapter)return false;
    auto &h=*c.hardware;
    auto &a=*h.adapter;
    Lock lock(a);
    auto &s=a.space;
    auto &q=c.queue;
    if(!q.surface || q.signalIrq || q.chain || q.recording || q.count || q.lost ||
       q.retired!=q.lastSignal || q.read!=q.write || q.serial>q.retired ||
       !linked(h) || !h.engine.idle(h.engine.owner) || !pm4::shutdown(q))return false;
    h.engine.root[pm4::branchIndex]=0;
    if(!s.hw.sync(&h) || !detachedForReset(c,q.serial,q.write)){s.lost=true;return false;}
    return true;
}
bool relinkForReset(Commands &c,U serial,U position){
    if(!c.hardware || !c.hardware->adapter)return false;
    auto &h=*c.hardware;
    Lock lock(*h.adapter);
    auto &s=h.adapter->space;
    if(s.withdrawn || !detachedForReset(c,serial,position) || !h.engine.idle(h.engine.owner))return false;
    const auto previous=c.queue.retired;
    h.engine.root[pm4::branchIndex]=entry(h.commandFirst);
    if(!s.hw.sync(&h) || !linked(h)){s.lost=true;return false;}
    pm4::Io io={&c,c.ring.words,snapshot,barrier,publish};
    if(!pm4::startSurfaces(c.queue,c.program,io,c.queue.timeout) ||
       c.queue.retired!=previous || c.queue.read!=position || c.queue.write!=position){
        s.lost=true;return false;
    }
    return true;
}
// Empty IB containing the same WAIT_FOR_IDLE operation used by normal
// submissions. Only commitRecording can publish it and advance the serial.
bool challengeForReset(Commands &c,Fence now,Fence &signal){
    auto &q=c.queue;
    if(q.signalIrq || q.count || q.recording || q.lost || q.retired!=q.lastSignal)return false;
    pm4::Recording r{};
    if(pm4::beginRecording(q,now,r)!=pm4::Result::Ready)return false;
    r.cpu[0]=0x70268000;
    return pm4::commitRecording(q,r,1,signal)==pm4::Result::Ready && q.count==1;
}
