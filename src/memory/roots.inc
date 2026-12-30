// CB0 is the GPU context bank. CB1 is the firmware's GMU bank and never
// changes. Only switch between registered, pinned stage-1 roots. The caller
// holds the adapter mutex, stopped all dispatch and drained the entire CP.
static bool expectedRoot(void *arg,Page base){
    auto &h=*static_cast<Hardware *>(arg);
    return base && h.ttbr==base;
}
static bool idleRoot(void *arg,Page expected){
    auto &h=*static_cast<Hardware *>(arg);
    return expectedRoot(arg,expected) && bank(arg) && h.engine.idle(h.engine.owner);
}
static bool writeRoot(void *arg,Page from,Page to){
    auto &h=*static_cast<Hardware *>(arg);
    if(!h.ledger || !h.adapter || !h.engine.cb0 || !h.engine.root ||
       !to || to==from || (to&(pageBytes-1)) || to>=0xb00000000ull ||
       !idleRoot(arg,from))return false;
    auto &s=h.adapter->space;
    auto &d=h.ledger->domains;
    if(s.ledger!=h.ledger || s.lost || s.withdrawn || !s.attached || !d.matched(s.hw) ||
       d.bank[0].base!=Page(h.engine.firmware)+136*pageBytes ||
       d.bank[0].root!=h.engine.root-leafEntries || d.bank[d.active].base!=from)return false;
    U found=0;
    for(U j=0;j<d.log.banks;++j){
        auto &b=d.bank[j];
        if(!b.root || !b.leaves || (j && (b.root!=b.leaves+tablePages*leafEntries ||
               b.base!=b.physical+Page(tablePages)*pageBytes)))return false;
        const bool next=b.base==to;
        if(b.root[0]!=((Page(h.engine.firmware)+137*pageBytes)|3) ||
           !windowState(b.root,b.physical,next))return false;
        found+=U(next);
    }
    if(found!=1)return false;
    // Same ASID 0, no new global SMMU ownership. The old L1 pair has already
    // been revoked and the first TLBIASID completed. A 32-bit pair of MMIO
    // stores is not atomic when high physical memory is involved.
    auto reg=reinterpret_cast<volatile ULONG64 *>(h.engine.cb0+0x20/4);
    if((ULONG_PTR(reg)&7) || READ_REGISTER_ULONG64(reg)!=from ||
       (READ_REGISTER_ULONG(h.engine.cb0+0x7f4/4)&1))return false;
    KeMemoryBarrier();
    WRITE_REGISTER_ULONG64(reg,to);
    KeMemoryBarrier();
    if(READ_REGISTER_ULONG64(reg)!=to)return false;
    h.ttbr=to;
    KeMemoryBarrier();
    // Caller still has to invalidate *again* and verify the new bank
    // before returning to the command producer. No rollback on uncertainty.
    return bank(arg);
}
