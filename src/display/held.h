#pragma once
// A private fixed pattern borrows both scan targets. The only allocation
// allowed to change while held is the OS primary, pinned by prepare().
namespace zorn::g266 {
enum class Step { Wait, Accept, Withdraw, Fault };
constexpr Step checkFlip(U flush, U frames, Fence age, bool route) {
    if (flush) return age >= 1500000 ? Step::Fault : Step::Wait;
    if (!frames) return age >= 500000 ? Step::Withdraw : Step::Wait;
    return frames <= 32 && route ? Step::Accept : Step::Withdraw;
}
template<class Panel> bool baseOnly(Panel &p, U base, U &mirror, Fence &start) {
    if (!base || base == p.current || p.pending || p.read(screen::ctl,0x18))
        return false;
    // Panel::flush writes VIG0/1 SRC0_ADDR and just their two CTL bits.
    p.flush(base);
    mirror=base;
    start=p.bus.now();
    return true;
}
template<class Panel, class Healthy, class Restore, class Check>
bool withdraw(Panel &p, Healthy healthy, Restore restore, Check checked) {
    // No new write over a pending CTL transaction. Keep all leases until
    // a complete new primary-only frame AND a subsequent scan are observed.
    if (!healthy() || p.read(screen::ctl,0x18)) return false;
    U base = p.current;
    restore(base);
    return p.settle(p.submittedAt) && p.current == base && healthy() &&
           checked(base,p.latchedAt) && healthy();
}
}
