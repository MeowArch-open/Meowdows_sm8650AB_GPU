// Register indices in Linux generated/a6xx*.xml.h are words. The existing
// mappings start at GMU 0x1f800, AO 0x23800, RBBM 0x0000, CP 0x0800.
// All reads run in the engine worker, after a successful service pass.
static bool readPair(U bank, U off, Fence &value) {
    for (U i = 0; i < 3; i++) {
        U hi = hw::rd(bank, off + 4);
        U lo = hw::rd(bank, off);
        if (hi == hw::rd(bank, off + 4)) {
            value = (Fence(hi) << 32) | lo;
            return true;
        }
    }
    return false;
}
__declspec(noinline) void counters(Node &n, Counters &v) {
    if (n.stopping || n.failed || n.scheduler.failed || hw::blocked ||
        !hw::map[hw::GMU] || !hw::map[hw::AO] || !hw::map[hw::RBBM] || !hw::map[hw::CP])
        return;
    if (readPair(hw::GMU, 0x200, v.xo))
        v.flags |= 1;
    // Linux a6xx_gpu_busy uses XOCLK0 with selector bit 5 at 19.2 MHz.
    if ((hw::rd(hw::GMU, 0x100) & 1) && (hw::rd(hw::GMU, 0x104) & 255) == 32 &&
        hw::rd(hw::AO, 0xc38) == 0xff000000 && readPair(hw::GMU, 0x110, v.busy))
        v.flags |= 2;
    // Reuse the worker's normal health + ownership check. RESULT131 includes
    // a 256 KiB pixel array and must never be a kernel stack temporary.
    if (n.stopping || !checkDevice(n) || n.stopping)
        return;
    // The two CP counters count different events. Never use either as the
    // calibrated WDDM clock. Respect a changed selector and mark unavailable.
    if (hw::rd(hw::CP, 0x340) == 0 && readPair(hw::RBBM, 0xc00, v.cycles))
        v.flags |= 4;
    if (hw::rd(hw::CP, 0x344) == 2 && readPair(hw::RBBM, 0xc08, v.cpBusy))
        v.flags |= 8;
}
__declspec(noinline) void observeWorker(Node &n, Fence now) {
    auto &r = n.recorder;
    auto &t = r.page;
    auto &s = n.scheduler;
    const U flip = n.display.flips;
    if (n.trace.stage != 20 || n.stopping || n.failed || r.revision >= 2000000 ||
        t.lastCounter >= 3000 || (flip == t.lastFlip && now < r.next))
        return;
    // Keep the writer interval short. Gather hardware data outside the
    // sequence lock. Only the passive logger copies the finished page.
    const bool due = now >= r.next;
    Counters v{};
    if (due) {
        v.id = t.lastCounter + 1;
        v.tick = now;
        v.flips = flip;
        v.draws = n.encoder.draws;
        v.batches = n.encoder.batches;
        v.dwmBatches = s.dwmBatches;
        v.copies = n.display.copies;
        v.events = n.trace.events;
        v.dwmRetired = s.dwmRetired;
        v.passes = n.pacing.passes;
        v.serviceUs = n.pacing.serviceUs;
        v.waitUs = n.pacing.waitUs;
        v.walks = n.ownership.calls;
        v.walkUs = n.ownership.totalUs;
        v.deferred = s.deferredPolls;
        v.reservations = s.reservations;
        const auto &c = n.power.channel;
        v.depth = n.commands.queue.count | (c.index << 8) | (c.target << 12) |
                  (c.pending << 16) | (c.error << 17) | (n.power.thermal.cap << 20) |
                  ((n.power.thermal.current / 10) << 24);
        v.preempts = n.trace.preempts;
        v.fence = s.completed;
        counters(n, v);
        // Preserve low nibble for the original validated counter flags.
        const auto &thermal = n.power.thermal;
        v.flags |= thermal.first << 4 | thermal.last << 12 |
                   ((n.phases[1].calls & 4095) << 20);
        v.cost = U(n.bus.now() - now);
        r.next = now + 2000000;
    }
    InterlockedIncrement(&r.revision);
    t.format = 0x314d365a;
    t.reserved[0] = U(earlyPlacement);
    t.reserved[1] = U(correctedPlacement);
    t.reserved[2] = U(confirmedPlacement);
    t.reserved[3] = r.probes;
    t.reserved[4] = r.probeDone;
    const auto &channel = n.power.channel;
    t.reserved[5] = clientPages;
    t.reserved[6] = n.adapter.space.livePages;
    t.reserved[7] = n.adapter.space.highWater;
    t.reserved[8] = channel.requests;
    t.reserved[9] = channel.acks;
    t.reserved[10] = channel.maxUs;
    t.reserved[11] = channel.error | (n.power.thermal.maximum << 8) |
                     (n.power.thermal.invalid << 20);
    if (flip && flip != t.lastFlip) {
        t.flips[(flip - 1) % 128] = {flip, U(now), n.encoder.draws, n.encoder.batches,
                                    s.dwmBatches, n.display.copies};
        t.lastFlip = flip;
    }
    if (due) {
        t.counters[(v.id - 1) % 8] = v;
        t.lastCounter = v.id;
    }
    InterlockedIncrement(&r.revision);
}
