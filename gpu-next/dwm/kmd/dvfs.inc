// GMU register offsets from the calibrated G122 handoff. Retain the
// cold-boot queue in reserved RAM. Do not map debug data or firmware code.
struct Mailbox {
    Node &n;
    bool owned() {
        return !hw::blocked && checkDevice(n) && hw::rd(hw::GMU, 0x610) == 1 &&
               hw::rd(hw::GMU, 0x614) == 0x60008000;
    }
    void fence() { KeMemoryBarrier(); }
    void door() { WRITE_REGISTER_ULONG(hw::map[hw::GMU] + 0x650 / 4, 1); }
    void clear() { WRITE_REGISTER_ULONG(hw::map[hw::GMU] + 0x644 / 4, 1); }
};
static void openPower(Node &n) {
    auto &c = n.power.channel;
    if (!n.trace.clockHz || !Mailbox{n}.owned()) {
        c.error = power::Ownership;
        return;
    }
    PHYSICAL_ADDRESS pa{};
    pa.QuadPart = hw::addr + 117 * pageBytes;
    c.ring = static_cast<volatile U *>(
        MmMapIoSpaceEx(pa, 3 * pageBytes, PAGE_READWRITE | PAGE_NOCACHE));
    if (!c.ring) {
        c.error = power::Map;
        return;
    }
    // G209 _CRS describes this TM resource as read-only. Never touch
    // TSENS control, calibration, interrupt masks or trip configuration.
    pa.QuadPart = 0x0c22a000;
    n.power.sensors = static_cast<volatile U *>(
        MmMapIoSpaceEx(pa, pageBytes, PAGE_READONLY | PAGE_NOCACHE));
    n.power.thermal.cap = 3;
}
__declspec(noinline) void govern(Node &n, Fence now) {
    auto &state = n.power;
    auto &c = state.channel;
    if (!c.ring || c.error || n.stopping || n.failed || n.scheduler.failed || hw::blocked)
        return;
    auto &p = state.governor;
    auto &t=n.tune266;
    t.account(now,c.index);
    const bool stable = !!hw::timing.stable;
    auto &thermal = state.thermal;
    const U priorRound=thermal.rounds;
    if (now >= state.next || (thermal.retry && now >= thermal.retry)) {
        auto tm = reinterpret_cast<volatile ULONG *>(state.sensors);
        // If a late wake missed the entire retry window, fail the stale
        // set first. Do not let an old channel count towards a new round.
        if (thermal.retry && now >= state.next)
            thermal.finish(false);
        thermal.observe(now, [tm](U i) -> U {
            return tm ? READ_REGISTER_ULONG(tm + 0xa4 / 4 + i) : 0;
        });
        if (!tm && thermal.retry)
            thermal.finish(false);
    }
    if (now >= state.next) {
        Fence xo = 0, busy = 0;
        if ((hw::rd(hw::GMU, 0x100) & 1) && (hw::rd(hw::GMU, 0x104) & 255) == 32 &&
            hw::rd(hw::AO, 0xc38) == 0xff000000 && readPair(hw::GMU, 0x200, xo) &&
            readPair(hw::GMU, 0x110, busy))
            p.sample(now, xo, busy, n.encoder.batches, n.display.flips, stable,
                     n.commands.queue.count);
        else
            p = {};
    }
    const U requested274=p.desired;
    p.desired=n.flow.temperature(thermal,priorRound,n.runtime266,t,now,c.index,p.desired);
    if(now>=state.next){
        const bool full=!thermal.retry && thermal.last==255 && thermal.current;
        auto &stats=n.health;
        ++stats.decisions;
        stats.idle+=!p.desired && !n.commands.queue.count;
        stats.warm+=full && thermal.current>=750;
        stats.strict+=thermal.cap<=3;
        stats.partial+=thermal.retry!=0;
        if(thermal.maximum>stats.hotMax)stats.hotMax=thermal.maximum;
        stats.limited+=p.desired>thermal.cap;
        const auto interval=t.cadence(n.commands.queue.count,p.desired,stable,full);
        state.next=now+n.load268.cadence(interval,thermal,stable);
    }
    Mailbox io{n};
    if (p.desired > state.thermal.cap)
        p.desired = state.thermal.cap;
    auto &r = scanout::state;
    U active = scanout::extent(r.live);
    U staged = scanout::extent(r.pending);
    auto floor = power::displayFloor(active, n.trace.sourceHz, thermal.cap, stable);
    auto incoming = power::displayFloor(staged, n.trace.sourceHz, thermal.cap, stable);
    if (incoming > floor)
        floor = incoming;
    const auto &v=scanout::voter;
    const Fence liveBytes=scanout::traffic(scanout::visible(r.live));
    const Fence nextBytes=scanout::traffic(scanout::visible(r.pending));
    const U need=g266::vote(liveBytes>nextBytes?liveBytes:nextBytes,n.trace.sourceHz);
    const bool reserved=v.state==g266::Voter::Ready && v.count==5 && v.doneMask==31 &&
            need && v.current>=need && v.complete && v.complete==v.fullAck && !v.low;
    const bool occupied=n.commands.queue.count || n.commands.queue.recording ||
            n.scheduler.outstanding || n.scheduler.entering || n.display.request ||
            n.preempt || n.flip.pending;
    const bool full269=!thermal.retry && thermal.last==255 && thermal.current;
    const bool idle269=n.session269.hold(now,n.encoder.batches,n.display.flips,
            reserved && !occupied && !p.desired && !c.index && !c.pending,
            thermal.retry!=0,full269 && n.flow.lastSubmit && now>=n.flow.lastSubmit &&
            now-n.flow.lastSubmit>=2000000 && n.flow.job==n.encoder.batches &&
            n.flow.frame==n.display.flips);
    const auto cap=n.flow.ceiling(p.desired,thermal.cap,t.hot>=40000000,now,
            n.encoder.batches,n.display.flips,occupied,
            full269,reserved,idle269);
    if(floor>cap)floor=cap;
    if(p.desired>cap)p.desired=cap;
    displayTiming.floorMHz = floor ? power::mhz[floor] : 0;
    U target = stable ? 0 : n.runtime266.limit(p.desired);
    if (target < floor) {
        target = floor;
        if (!c.pending && c.index != target)
            ++displayTiming.floorVotes;
    }
    n.load268.observe(now,thermal,thermal.rounds-priorRound,
            thermal.cap<power::top || t.hot>=40000000 || n.runtime266.soft,
            !occupied && !target && !c.index && !c.pending);
    target=n.load268.target(target,c.index,floor,thermal.retry!=0);
    auto &heat274=g273::sensor;
    heat274.account(g273::log,now,c.index);
    const U advanced274=thermal.rounds-priorRound;
    if(advanced274)
        heat274.sample(g273::log,now,thermal.current,!thermal.retry && thermal.last==255,
                       advanced274,thermal.first!=255);
    const U before274=target,requests274=c.requests,acks274=c.acks;
    target=heat274.cap(g273::log,target,floor);
    if(advanced274)
        heat274.classify(g273::log,requested274,thermal.cap,before274,target,floor);
    const bool awaiting=c.pending!=0;
    c.service(io, now, target);
    if(!c.error && c.index!=t.index)t.account(now,c.index);
    // An old upward vote can finish after the ceiling has dropped.
    // Account for the confirmed OPP, then request the lower one now.
    // Channel::service revalidates ownership, echo, offsets and previous
    // command. No second outstanding HFI request and no speculative boost.
    if(awaiting && !c.pending && !c.error && c.index>target && !n.stopping &&
       !n.failed && !n.scheduler.failed && !n.scheduler.resetting && !hw::blocked)
        c.service(io,now,target);
    heat274.votes(c,requests274,acks274,before274,target);
    state.poll = now + 10000;
}
// Called only once the sole producer has exited. A missing ACK or unknown
// ownership disables further writes, including any speculative rollback.
static void closePower(Node &n) {
    auto &c = n.power.channel;
    if (!c.ring)
        return;
    Mailbox io{n};
    for (U i = 0; i < 64 && (c.pending || c.index) && !n.failed && !c.error; ++i) {
        c.service(io, n.bus.now(), 0);
        if (c.pending && !c.error)
            n.bus.sleep();
    }
    MmUnmapIoSpace(const_cast<U *>(c.ring), 3 * pageBytes);
    c.ring = nullptr;
    if (n.power.sensors) {
        MmUnmapIoSpace(const_cast<U *>(n.power.sensors), pageBytes);
        n.power.sensors = nullptr;
    }
}
