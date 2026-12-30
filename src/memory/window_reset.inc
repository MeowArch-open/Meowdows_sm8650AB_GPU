// One physical adapter. Keep the firmware root and DPU mappings independent
// of the VidMm aperture. Cleanup between the two TDR DDIs cannot access MMIO.
namespace g267 {
static bool vacant(const Aperture &s){
    if(!s.attached || s.lost || !s.ledger)return false;
    auto &d=s.ledger->domains;
    if(d.active || d.retiring || d.log.banks<2 || d.log.banks>Domains::capacity ||
       d.bank[0].physical!=s.hw.physical || d.bank[0].leaves!=s.hw.leaves)return false;
    for(U j=0;j<d.log.banks;++j)
        if(d.bank[j].count || d.bank[j].owner || !rootValid(s,j,!s.withdrawn && !j))return false;
    return true;
}
bool withdrawWindow(Aperture &s){
    if(s.withdrawn || !vacant(s) || !links(s,0,segmentPages))return false;
    unlinkWindow(s.hw.branch);
    if(!flush(s) || !vacantParents(s.hw.branch) || s.hw.branch[0]!=((s.hw.firmware+137*pageBytes)|3)){
        quarantine(s);return false;
    }
    s.withdrawn=true;
    return true;
}
static bool removeOffline(Aperture &s,const Allocation &a,U dummy){
    // The OS still supplies a dummy page for an evicted allocation. The
    // disconnected leaves are plain noncached RAM. No device access here.
    if(!s.withdrawn || !vacant(s) || !vacantParents(s.hw.branch) ||
       s.hw.branch[0]!=((s.hw.firmware+137*pageBytes)|3))return false;
    auto &d=s.ledger->domains;
    for(U k=0;k<d.log.banks;++k)
        for(U i=a.first;i<a.first+a.pages;++i)
            if(!s.ledger->pfns[i] || d.bank[k].leaves[i])return false;
    for(U k=0;k<d.log.banks;++k)
        for(U i=a.first;i<a.first+a.pages;++i)d.bank[k].leaves[i]=pte(dummy);
    return true;
}
// RestartFromTimeout runs serialized at PASSIVE_LEVEL. The passive owner
// is parked, both roots are unreachable and OS unmaps have completed.
// Inspect every leaf before publishing both L1 entries. Do not walk up to 16 MiB of
// uncached table memory while holding the adapter spin lock.
bool auditedWindow(const Aperture &s,const Allocation *const *keep,U count,U pages){
    if(!s.withdrawn || !vacant(s) || !vacantParents(s.hw.branch) || !count || !pages ||
       !keep || count>segmentPages/pages || s.livePages!=pages*count)return false;
    const U first=segmentPages-pages*count;
    auto &l=*s.ledger;
    for(U j=0;j<count;++j){
        auto a=keep[j];
        if(!a || !a->id || !a->leased || !(a->epoch&1) || a->pages!=pages ||
           a->first!=first+j*pages || l.owner[a->first]!=a)return false;
    }
    for(U i=0;i<segmentPages;++i){
        if(i<first){
            if(l.owner[i] || l.pfns[i] || l.next[i])return false;
        }else if(!l.pfns[i] || ((i-first)%pages && l.owner[i]))return false;
    }
    auto &d=l.domains;
    const auto empty=s.dummy?pte(s.dummy):0;
    for(U k=0;k<d.log.banks;++k){
        auto ptr=d.bank[k].leaves;
        if(!ptr)return false;
        for(U i=0;i<segmentPages;++i){
            auto entry=ptr[i];
            if(entry && (entry!=empty || i>=first))return false;
        }
    }
    return s.withdrawn && vacantParents(s.hw.branch) && s.livePages==pages*count;
}
bool restoreWindow(Aperture &s){
    if(!s.withdrawn || !vacant(s))return false;
    auto &d=s.ledger->domains;
    for(U k=0;k<d.log.banks;++k){
        auto &b=d.bank[k];
        for(U j=0;j<branchCount;++j)if(b.leaves[segmentPages+j]!=
            ((b.physical+Page(j)*pageBytes)|3)){quarantine(s);return false;}
    }
    // Order the cleanup writes before relinking the detached aperture.
    if(!vacantParents(s.hw.branch) || !flush(s) || !vacantParents(s.hw.branch) ||
       s.hw.branch[0]!=((s.hw.firmware+137*pageBytes)|3)){quarantine(s);return false;}
    linkWindow(s.hw.branch,s.hw.physical);
    if(!flush(s) || !links(s,0,segmentPages)){quarantine(s);return false;}
    s.withdrawn=false;
    return true;
}
}
