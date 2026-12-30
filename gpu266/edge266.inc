static g266::EdgeObserver sweep;
static g266::Kick posted266;
// Separate from receipts. Remains visible if poll never reaches Accepted.
// 42*192+4+124 = 8192. One writer (the ordinary passive display worker).
struct Flight266 {
    U tag,attempt,previous,mask,base,flags,state;
    struct Point { U ageUs,start,status,wr,flush,ac,mdp,ar; } first,late,last;
};
static_assert(sizeof(Flight266)==124 && sizeof(Flight266)+sizeof(g266::PhaseRing)==8192);
static Flight266 flight266;
static volatile LONG flightSeq266;
static void postBegin266(U previous,U mask,U ac){
    InterlockedIncrement(&flightSeq266);
    U seq=flight266.attempt+1;
    flight266={};
    flight266.tag=0x36363246;
    flight266.attempt=seq;flight266.previous=previous;flight266.mask=mask;
    flight266.base=ac;flight266.state=1;
    InterlockedIncrement(&flightSeq266);
}
static void postRecord266(U state,U flags,Flight266::Point point){
    InterlockedIncrement(&flightSeq266);
    if(flight266.state==1)flight266.first=point;
    if(point.ageUs>=16700 && !flight266.late.ageUs)flight266.late=point;
    flight266.flags=flags;flight266.state=state;flight266.last=point;
    InterlockedIncrement(&flightSeq266);
}
static void postCopy266(void *dst){
    for(U k=0;k<3;k++){
        LONG seq=InterlockedCompareExchange(&flightSeq266,0,0);
        if(seq&1)continue;
        RtlCopyMemory(dst,&flight266,sizeof flight266);
        KeMemoryBarrier();
        if(seq==InterlockedCompareExchange(&flightSeq266,0,0))return;
    }
    RtlZeroMemory(dst,sizeof flight266);
}
static volatile LONG sweepSeq;
struct EdgeSummary {
    g266::EdgeRecord counts;
    g266::EdgeRaw last[5];
    U validSlots;
};
static EdgeSummary publishedSweep;
static void publishSweep(){
    InterlockedIncrement(&sweepSeq);
    publishedSweep.counts=sweep.log;
    for(U i=0;i<5;++i)publishedSweep.last[i]=sweep.last[i];
    publishedSweep.validSlots=sweep.seen;
    InterlockedIncrement(&sweepSeq);
}
static bool readSweep(EdgeSummary &record){
    for(U i=0;i<3;++i){
        LONG start=InterlockedCompareExchange(&sweepSeq,0,0);
        if(start&1)continue;
        record=publishedSweep;
        KeMemoryBarrier();
        if(start==InterlockedCompareExchange(&sweepSeq,0,0))
            return record.counts.tag==0x36363245;
    }
    return false;
}
static void observeFlush(const LayerSet &s){
    auto &r=state;
    sweep.active=false;
    if(!s.dma || !s.desktopTiled || &s!=&r.pending || !r.owner ||
       r.owner->trace.stage!=20 || r.owner->trace.sourceHz!=120 ||
       r.owner->stopping || r.owner->failed || marker.dma || extension.parking)return;
    auto &p=r.owner->panel->panel;
    if(p.read(screen::iface,0x2b4)!=(posted266.paused ? 1u : g266::Kick::ar))return;
    U peak=0;
    if(s.frame.count){
        for(U i=0;i<s.frame.count;i++){
            if(i==s.frame.desktop)continue;
            U y=s.frame.view[i].dst.y,width=0;
            for(U j=0;j<s.frame.count;j++){
                auto &box=s.frame.view[j].dst;
                if(j!=s.frame.desktop && y>=box.y && y-box.y<box.h)width+=box.w;
            }
            if(width>peak)peak=width;
        }
    }
    // Record the active MM0 request code independently from the traffic estimate.
    sweep.begin([&](U off){return p.read(screen::iface,off);},peak,voter.current&0x3fff);
}
// The passive display worker is the sole producer. No lock is held over IO.
static g266::PhaseProbe probe266;
static g266::KickPolicy policy266;
static U flags266;
static g266::PhaseRing phases266;
static volatile LONG phaseSeq266;
static void publishPhase(){
    if(!probe266.close(sweep,cadence))return;
    auto &row=probe266.row;
    row.valid|=flags266;
    policy266.observe((row.shape>>16)&255,row.mask,flags266,cadence.previous);
    InterlockedIncrement(&phaseSeq266);
    phases266.push(probe266.row);
    InterlockedIncrement(&phaseSeq266);
}
