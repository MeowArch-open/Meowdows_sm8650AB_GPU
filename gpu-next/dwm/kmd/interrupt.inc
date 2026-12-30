// GIC 332, level high. ZDIS only owns CP_CACHE_FLUSH_TS. No allocation,
// scheduling decisions, fence callbacks or surface access at device IRQL.
namespace completion {
constexpr U bit = 1u << 20;
constexpr U mask = 0x38, clear = 0x37, status = 0x201; // dword offsets
// The mapping and the queue are singletons. A late posted clean event is
// expected even after masking, until the last IRQ-tagged packet drains.
static volatile LONG allowed;
static U read(U reg) { return READ_REGISTER_ULONG(hw::map[hw::RBBM] + reg); }
static void write(U reg, U value) { WRITE_REGISTER_ULONG(hw::map[hw::RBBM] + reg, value); }
static void maskSource(Node &n) {
    auto &i = n.irq;
    const U current=read(mask);
    if(current==~U(0))i.reason=7;
    else if(current&bit){
        write(mask,current&~bit);
        if(read(mask)&bit)i.reason=7;
        const U flags=read(status);
        if(flags!=~U(0) && (flags&bit))write(clear,bit);
    }
    InterlockedExchange(&i.live, 0);
}
static BOOLEAN NTAPI arm(void *ctx) {
    auto &n = node(ctx);
    auto &i = n.irq;
    if (n.stopping || !hw::map[hw::RBBM]) return FALSE;
    i.original = read(mask);
    if (i.original || (read(status) & ~0x28001U)) {
        i.reason = 2;
        return FALSE;
    }
    n.epoch267.gpuArm(i);
    i.seen=i.dpcs;
    InterlockedExchange(&i.burst,0);
    n.tune266.watch=n.tune266.streak=n.tune266.timely=0;
    InterlockedExchange(&allowed, bit);
    InterlockedExchange(&i.live, 1);
    write(mask, bit);
    i.enabled = read(mask);
    if (i.enabled != bit) {
        i.reason = 3;
        maskSource(n);
        return FALSE;
    }
    return TRUE;
}
// Worker at PASSIVE_LEVEL. Normally synchronized with the ISR by dxgkrnl.
// A late teardown can lose that callback. Claim the same gate before unmap.
static BOOLEAN NTAPI disarm(void *ctx) {
    auto &n = node(ctx);
    auto state = InterlockedCompareExchange(&n.irq.live, 0, 1);
    if (state == 2) return FALSE;
    if (state == 1) maskSource(n);
    return TRUE;
}
static void disable(Node &n) {
    n.commands.queue.signalIrq = false;
    if (!n.irq.live) return;
    BOOLEAN ok = FALSE;
    auto &c = n.callbacks;
    if (!NT_SUCCESS(c.sync(c.handle, disarm, &n, 0, &ok)) || !ok)
        while (!disarm(&n)) YieldProcessor();
}
__declspec(noinline) static void update(Node &n) {
    auto &q = n.commands.queue;
    auto &i = n.irq;
    // Polling proved that the GPU still retires. Check the entire route
    // again at a quiet boundary, separately from the completion source.
    auto &r=n.runtime266;
    auto &pulse=n.pulse272;
    pulse.checked(q.retired,U(i.dpcs));
    if(pulse.check(q.retired,q.serial,U(i.events),U(i.dpcs),
           !i.reason && !q.lost && !n.stopping && !n.failed && !n.scheduler.resetting &&
           !n.scheduler.failed && q.signalIrq && i.live!=0) &&
       n.recovery.observed(U(i.events),U(i.dpcs),q.serial) && r.irqRetries)
        r.restored=1;
    if ((i.reason==4 || i.reason==5) && n.session269.drained(n) &&
        n.recovery.recover([&n]{return checkDevice(n);},
           r,n.tune266,q.retired,U(i.reason),
           !i.live && !i.pending && !n.stopping && !stopGate266.closing && !n.failed &&
           !n.scheduler.failed && !n.scheduler.resetting && !n.preempt && !q.lost && !q.count && !q.recording &&
           !q.chain && q.surface && n.trace.stage==20 && n.callbacks.sync && n.callbacks.dpc,
           U(i.events),U(i.dpcs),q.serial)) {
        i.at=0;
        i.reason=0;
        i.seen=i.dpcs;
    }
    if (i.reason || n.stopping || q.lost) {
        if (q.signalIrq) disable(n);
        return;
    }
    if (!i.at) {
        if (i.pending || q.serial < 32 || !q.surface || q.chain || n.trace.stage != 20 || n.preempt ||
            !n.callbacks.sync || !n.callbacks.dpc || !n.session269.drained(n)) return;
        i.at = i.last = q.serial;
        auto &c = n.callbacks;
        BOOLEAN ok = FALSE;
        if (!NT_SUCCESS(c.sync(c.handle, arm, &n, 0, &ok)) || !ok || !i.live) {
            if (!i.reason) i.reason = 1;
            disable(n);
            return;
        }
        pulse.arm(q.retired,q.serial,U(i.events),U(i.dpcs),
                  n.recovery.armed!=n.recovery.confirmed);
        q.signalIrq = true;
        return;
    }
    InterlockedExchange(&i.burst, 0);
    LONG delivered = i.dpcs;
    if (delivered != i.seen) {
        i.seen = delivered;
        i.last = q.serial;
    } else if (q.serial - i.last >= 64) {
        ++r.irqTrips;
        r.lastRetired=U(q.retired);
        i.reason = i.events ? 5 : 4;
        disable(n);
        n.recovery.missed(q.retired,U(i.reason));
    }
}
static void close(Node &n) {
    disable(n);
    if (allowed && hw::map[hw::RBBM]) {
        const U flags=read(status);
        if(flags!=~U(0) && (flags&bit))write(clear,bit);
    }
    InterlockedExchange(&allowed, 0);
}
} // namespace completion
static BOOLEAN gpuSource(void *ctx, ULONG message) {
    using namespace completion;
    if (message || !ctx) return FALSE;
    auto &n = node(ctx);
    auto &i = n.irq;
    if (InterlockedCompareExchange(&i.live, 2, 1) != 1) return FALSE;
    const U flags=read(status);
    if (flags==~U(0)) {
        i.reason=7;
        InterlockedExchange(&i.live,0);
        return FALSE;
    }
    if (!(flags & bit)) {
        InterlockedExchange(&i.live, 1);
        return FALSE;
    }
    write(clear, bit);
    InterlockedIncrement(&i.events);
    // A second packet may land during acknowledgement. Bound a stuck line
    // without mistaking a pair of real completions for a fault.
    if (InterlockedIncrement(&i.burst) > 8) {
        i.reason = 6;
        maskSource(n);
        return TRUE;
    }
    if (!InterlockedExchange(&i.pending, 1))
        n.callbacks.dpc(n.callbacks.handle);
    InterlockedExchange(&i.live, 1);
    return TRUE;
}
BOOLEAN APIENTRY gpuInterrupt(void *ctx, ULONG message) {
    if(!ctx || message)return FALSE;
    const BOOLEAN display=displayirq::isr(node(ctx));
    const BOOLEAN gpu=gpuSource(ctx,message);
    return gpu || display;
}
void APIENTRY gpuDpc(void *ctx) {
    auto &n = node(ctx);
    InterlockedIncrement(&n.drain268.running);
    displayirq::dpc(n);
    if (InterlockedExchange(&n.irq.pending, 0) && !n.stopping) {
        InterlockedIncrement(&n.irq.dpcs);
        KeSetEvent(&n.event, IO_NO_INCREMENT, FALSE);
    }
    if (InterlockedExchange(&n.flip.pending, 0) && !n.stopping) {
        InterlockedIncrement(&n.flip.dpcs);
        KeSetEvent(&n.event, IO_NO_INCREMENT, FALSE);
    }
    InterlockedDecrement(&n.drain268.running);
    n.os.DxgkCbNotifyDpc(n.os.DeviceHandle);
}
