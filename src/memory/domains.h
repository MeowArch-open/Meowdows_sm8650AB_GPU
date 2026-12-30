#pragma once
// Included from aperture.h inside namespace zorn. The ledger owns domain
// state for a single adapter. The VidMm offset is invariant across views.
namespace g267 {
struct TranslationStats {
    U banks, switches, evictions, drained, blocked, hits, inserts, revoked;
    U mappedPages, removedPages, faults, rootChecks, parks, requests, reused, peak;
    U readers, writers, promotions, demotions;
};
static_assert(sizeof(TranslationStats)==80);
// One page following each application subtree holds its stage-1 L1.
// Bank zero is the existing, firmware-owned L1. Keep the same ASID and
// invalidate before and after every change, including bank recycling.
constexpr U privatePages=tablePages+1;
struct RootStats {
    U installed,attempts,switched,returned,deferred,invalid,writeFailures,postFailures;
};
static_assert(sizeof(RootStats)==32);
struct Domain {
    volatile Page *leaves;
    Page physical;
    volatile Page *root;
    Page base;
    Fence owner,last;
    // Bound the cache. Recycle only an inactive subtree or evict the whole
    // working set after hardware retirement. No borrowed allocation pointers.
    static constexpr U entries=256;
    struct Binding { U first; bool writable; };
    U count;
    Binding mapped[entries];
    // Adapter lock held. Hints store indices only. A hit always validates
    // the live binding, including after swap-remove or a whole-bank purge.
    // The ledger, permissions and hardware audits remain authoritative.
    static_assert(entries<=256);
    mutable unsigned char recent[128];
    U find(U key)const{
        auto &slot=recent[(key*2654435761u)>>25];
        const U pos=slot;
        if(pos<count && mapped[pos].first==key)return pos;
        for(U i=0;i<count;++i)if(mapped[i].first==key){
            slot=static_cast<unsigned char>(i);return i;
        }
        return count;
    }
    bool ownsPFN(Page value)const{
        const Page first=physical>>12;
        return (value>=first && value-first<tablePages) || value==(base>>12);
    }
};
struct Domains {
    // 0 is reserved for kernel-owned copies. Nonzero namespaces are unique
    // for an adapter lifetime, including context destruction and reuse.
    static constexpr U capacity=4;
    Domain bank[capacity];
    U active,retiring;
    // DestroyContext holds the adapter lock, but is not the CP producer.
    // Never touch a live translation or a command-ring cursor there.
    bool close(Fence ns){
        if(ns && log.banks<=capacity)for(U j=1;j<log.banks;++j){
            if(bank[j].owner!=ns)continue;
            retiring|=1u<<j;
            return true;
        }
        return false;
    }
    Fence clock;
    TranslationStats log;
    RootStats roots;
    U busyChecks;
    // Timings in 100 ns. The worker is the only permission writer.
    struct PermissionStats {
        Fence ranges,pages,ticks,failed,maxTicks,large,clockErrors,widePages;
    } permission;
    Fence (*sampleTime)();
    static_assert(sizeof(PermissionStats)==64);
    // Callbacks operate on the owned GPU CB0 only, under Adapter::lock.
    bool (*idle)(void *,Page);
    bool (*exchange)(void *,Page,Page);
    bool (*check)(void *,Page);
    bool matched(const PageTables &hw)const{
        if(!log.banks || active>=log.banks || log.banks>capacity)return false;
        const auto &b=bank[active];
        return b.root && b.root==hw.branch && b.base && b.leaves==hw.leaves &&
               b.physical==hw.physical && check && check(hw.context,b.base);
    }
    bool ownsPFN(Page value)const{
        for(U i=0;i<log.banks;++i)if(bank[i].ownsPFN(value))return true;
        return false;
    }
};
}
