// Linux a6xx_gpu.c uses A7XX_GMU_CX_AO_COUNTER for the A750 family.
// Word offsets 0x1f880/1 relative to 0x1f800 are bytes 0x200/4 in the
// existing read-only GMU mapping. Leave clocks, voltages and rails alone.
static struct {
    KSPIN_LOCK lock;
    ULONG hz;
    volatile LONG stable;
} timing;
static bool sampleClock(DXGKARG_CALIBRATEGPUCLOCK *p) {
    for (UINT i = 0; i < 3; i++) {
        auto before = KeQueryPerformanceCounter(nullptr).QuadPart;
        ULONG hi = rd(GMU, 0x204), lo = rd(GMU, 0x200), again = rd(GMU, 0x204);
        auto after = KeQueryPerformanceCounter(nullptr).QuadPart;
        if (hi != again || after < before)
            continue;
        p->GpuClockCounter = ((ULONGLONG)hi << 32) | lo;
        p->CpuClockCounter = before + (after - before) / 2;
        return true;
    }
    return false;
}
static void initClock() {
    KeInitializeSpinLock(&timing.lock);
    timing.hz = 0;
    timing.stable = 0;
    LARGE_INTEGER f = {}, wait = {};
    KeQueryPerformanceCounter(&f);
    if (f.QuadPart <= 0 || f.QuadPart > 1000000000)
        return;
    // Check the actual frequency before advertising the XO timebase.
    for (unsigned i = 0; i < 3; i++) {
        DXGKARG_CALIBRATEGPUCLOCK a = {}, b = {};
        if (!sampleClock(&a))
            continue;
        wait.QuadPart = -40000;
        KeDelayExecutionThread(KernelMode, FALSE, &wait);
        if (!sampleClock(&b) || b.CpuClockCounter <= a.CpuClockCounter ||
            b.GpuClockCounter <= a.GpuClockCounter)
            continue;
        auto q = b.CpuClockCounter - a.CpuClockCounter, x = b.GpuClockCounter - a.GpuClockCounter;
        if (q > (ULONGLONG)f.QuadPart || x > 30000000ULL)
            continue;
        ULONGLONG measured = x * f.QuadPart / q;
        if (measured >= 18816000 && measured <= 19584000) {
            timing.hz = 19200000;
            break;
        }
    }
}
static void stopClock() {
    KIRQL old;
    KeAcquireSpinLock(&timing.lock, &old);
    timing.hz = 0;
    KeReleaseSpinLock(&timing.lock, old);
}
static NTSTATUS calibrate(HANDLE ad, UINT ordinal, UINT engine, DXGKARG_CALIBRATEGPUCLOCK *p) {
    if (!ad || ordinal || engine || !p)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(p, sizeof *p);
    NTSTATUS st = STATUS_DEVICE_NOT_READY;
    KIRQL old;
    KeAcquireSpinLock(&timing.lock, &old);
    if (!node(ad).stopping && !node(ad).failed && !node(ad).scheduler.resetting && timing.hz && !blocked && map[GMU] &&
        sampleClock(p)) {
        p->GpuFrequency = timing.hz;
        node(ad).trace.clockSamples++;
        st = STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&timing.lock, old);
    return st;
}
static VOID stable(HANDLE ad, const DXGKARG_SETSTABLEPOWERSTATE *a) {
    // The passive worker pins the calibrated boot OPP while requested.
    if (ad && a && !node(ad).stopping)
        InterlockedExchange(&timing.stable, !!a->Enabled);
}
static NTSTATUS history(HANDLE, DXGKARG_FORMATHISTORYBUFFER *a) {
    // No per-draw history is emitted on this node. Never report samples
    // that the DMA buffer did not produce.
    if (!a)
        return STATUS_INVALID_PARAMETER;
    return a->NumTimestamps ? STATUS_NOT_SUPPORTED : STATUS_SUCCESS;
}
