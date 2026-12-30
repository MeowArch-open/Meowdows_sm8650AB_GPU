// One adapter, one passive writer. A sampled set of counters, not an atomic
// view of the GPU. No source buffers, allocation handles or addresses here.
namespace {
struct CallStats {
    volatile LONG calls, failures, unsupported, lastFailure, detail, lastBadDetail;
};
static CallStats calls[24];
// Wall time includes adapter-lock contention. Keep map/unmap separate.
struct PagingTime {
    volatile LONG calls, totalUs, over100us, over1ms;
};
static PagingTime paging[3];
struct PlacementStats {
    volatile LONG placeholder, concrete, unplaced, invalid, acceptedPlaceholder, hidden;
};
static PlacementStats flips;
template <U Index, typename Ddi> struct Observer;
template <U Index, typename... Args> struct Observer<Index, NTSTATUS(APIENTRY *)(Args...)> {
    inline static NTSTATUS(APIENTRY *next)(Args...);
    template <typename A, typename B, typename... Tail>
    static LONG describe(A a, B b, Tail...) {
        if constexpr (Index == 0) {
            U placement = 0;
            if (b && b->pAllocationList && (b->Flags.Value == 4 || b->Flags.Value == 12)) {
                auto &v = b->pAllocationList[DXGK_PRESENT_SOURCE_INDEX];
                if (v.SegmentId == DXGK_SEGMENT_ID_SYSTEMMEMORY && v.PhysicalAddress.QuadPart == -1) {
                    placement = 1;
                    InterlockedIncrement(&flips.placeholder);
                } else if (v.SegmentId == 1) {
                    placement = 2;
                    InterlockedIncrement(&flips.concrete);
                } else if (!v.SegmentId) {
                    placement = 3;
                    InterlockedIncrement(&flips.unplaced);
                } else {
                    placement = 4;
                    InterlockedIncrement(&flips.invalid);
                }
            }
            return b ? LONG(b->Flags.Value | (a ? 0 : 0x10000) |
                            (b->pDmaBuffer ? 0x20000 : 0) | ((b->NumSrcAllocations & 15u) << 20) |
                            ((b->NumDstAllocations & 15u) << 24) | (placement << 28)) : -1;
        }
        if constexpr (Index == 16) {
            if (b && !b->Flags.Visible)
                InterlockedIncrement(&flips.hidden);
            return b ? LONG(b->Flags.Value) : -1;
        }
        if constexpr (Index == 1)
            return b ? LONG(b->Type) : -1;
        if constexpr (Index == 2)
            return b ? LONG(b->Flags.Value) : -1;
        if constexpr (Index == 3)
            return LONG(b);
        if constexpr (Index == 4)
            return b ? LONG(b->Operation) : -1;
        if constexpr (Index == 5)
            return b ? LONG(b->Visible) : -1;
        return 0;
    }
    static LONG describe(HANDLE) { return 0; }
    static NTSTATUS APIENTRY invoke(Args... args) {
        auto &c = calls[Index];
        InterlockedIncrement(&c.calls);
        const LONG detail = describe(args...);
        if (Index < 6 || Index == 16)
            InterlockedExchange(&c.detail, detail);
        ULONG64 stamp, start;
        if constexpr (Index == 4)
            start = KeQueryInterruptTimePrecise(&stamp);
        const auto status = next(args...);
        if constexpr (Index == 4) {
            auto elapsed = (KeQueryInterruptTimePrecise(&stamp) - start) / 10;
            auto &v = paging[detail == DXGK_OPERATION_MAP_APERTURE_SEGMENT ? 0 :
                             detail == DXGK_OPERATION_UNMAP_APERTURE_SEGMENT ? 1 : 2];
            InterlockedIncrement(&v.calls);
            InterlockedExchangeAdd(&v.totalUs, LONG(elapsed));
            if (elapsed >= 100)
                InterlockedIncrement(&v.over100us);
            if (elapsed >= 1000)
                InterlockedIncrement(&v.over1ms);
        }
        if (Index == 0 && NT_SUCCESS(status) && (U(detail) >> 28) == 1)
            InterlockedIncrement(&flips.acceptedPlaceholder);
        if (!NT_SUCCESS(status)) {
            InterlockedIncrement(&c.failures);
            if (status == STATUS_NOT_SUPPORTED)
                InterlockedIncrement(&c.unsupported);
            InterlockedExchange(&c.lastFailure, status);
            InterlockedExchange(&c.lastBadDetail, detail);
        }
        return status;
    }

};
template <U Index, typename Ddi> void observe(Ddi &ddi) {
    using Hook = Observer<Index, Ddi>;
    if (ddi) {
        Hook::next = ddi;
        ddi = Hook::invoke;
    }
}
void observeCalls(DRIVER_INITIALIZATION_DATA &d) {
    observe<0>(d.DxgkDdiPresent);
    observe<1>(d.DxgkDdiQueryAdapterInfo);
    observe<2>(d.DxgkDdiSetVidPnSourceAddress);
    observe<3>(d.DxgkDdiControlInterrupt);
    observe<4>(d.DxgkDdiBuildPagingBuffer);
    observe<5>(d.DxgkDdiSetVidPnSourceVisibility);
    observe<6>(d.DxgkDdiRender);
    observe<7>(d.DxgkDdiPatch);
    observe<8>(d.DxgkDdiSubmitCommand);
    observe<9>(d.DxgkDdiCreateAllocation);
    observe<10>(d.DxgkDdiOpenAllocation);
    observe<11>(d.DxgkDdiEscape);
    observe<12>(d.DxgkDdiCommitVidPn);
    observe<13>(d.DxgkDdiGetScanLine);
    observe<14>(d.DxgkDdiGetStandardAllocationDriverData);
    observe<15>(d.DxgkDdiSetPointerShape);
    observe<16>(d.DxgkDdiSetPointerPosition);
    observe<17>(d.DxgkDdiPreemptCommand);
    observe<18>(d.DxgkDdiQueryCurrentFence);
    observe<19>(d.DxgkDdiDescribeAllocation);
    observe<20>(d.DxgkDdiUpdateActiveVidPnPresentPath);
    observe<21>(d.DxgkDdiResetFromTimeout);
    observe<22>(d.DxgkDdiCreateContext);
    observe<23>(d.DxgkDdiCreateDevice);
}
struct Record {
    char magic[16];
    Fence time;
    U sequence, size;
    UCHAR data[16348];
    U checksum;
    template <typename T> void append(const T &item) {
        if (size <= sizeof data && sizeof item <= sizeof data - size) {
            RtlCopyMemory(data + size, &item, sizeof item);
            size += sizeof item;
        }
    }
};
static_assert(sizeof(Record) == 16384 && sizeof calls == 576);
static Record lastSample;
constexpr U history = 960;
// Never reopen or truncate a previous boot's log. A servicing restart can
// happen before the first interactive login. Keep up to eight independent
// rings and leave the registry fallback enabled when they are all occupied.
constexpr U historyFiles = 5;
HANDLE openHistory(U &slot) {
    UNICODE_STRING first = RTL_CONSTANT_STRING(L"\\SystemRoot\\ZornDwm280.bin");
    WCHAR second[] = L"\\SystemRoot\\ZornDwm280-2.bin";
    UNICODE_STRING suffix = RTL_CONSTANT_STRING(second);
    static_assert(historyFiles <= 9);
    OBJECT_ATTRIBUTES attr;
    HANDLE file{};
    IO_STATUS_BLOCK io{};
    LARGE_INTEGER bytes{};
    bytes.QuadPart = sizeof(Record) * history;
    NTSTATUS rc = STATUS_OBJECT_NAME_COLLISION;
    while (slot <= historyFiles) {
        second[RTL_NUMBER_OF(second) - 6] = WCHAR(L'0' + slot);
        auto name = slot == 1 ? &first : &suffix;
        InitializeObjectAttributes(&attr, name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, nullptr, nullptr);
        rc = ZwCreateFile(&file, FILE_WRITE_DATA | SYNCHRONIZE, &attr, &io, &bytes,
                          FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_CREATE,
                          FILE_WRITE_THROUGH | FILE_SYNCHRONOUS_IO_NONALERT |
                              FILE_NON_DIRECTORY_FILE, nullptr, 0);
        if (rc != STATUS_OBJECT_NAME_COLLISION)
            break;
        ++slot;
    }
    if (!NT_SUCCESS(rc))
        return nullptr;
    // Extend the file once. The first write zero-fills the intervening pages.
    LARGE_INTEGER last{};
    last.QuadPart = bytes.QuadPart - sizeof(Record);
    RtlZeroMemory(&lastSample, sizeof lastSample);
    rc = ZwWriteFile(file, nullptr, nullptr, nullptr, &io, &lastSample, sizeof lastSample, &last, nullptr);
    if (!NT_SUCCESS(rc) || io.Information != sizeof lastSample || !NT_SUCCESS(ZwFlushBuffersFile(file, &io))) {
        ZwClose(file);
        return nullptr;
    }
    return file;
}
void saveHistory(Node &n) {
    const auto &s = n.scheduler;
    const auto &d = n.display;
    auto &r = lastSample;
    constexpr char magic[16] = "Zorn280.DdiLog2";
    RtlCopyMemory(r.magic, magic, sizeof magic);
    r.time = n.bus.now();
    r.sequence++;
    r.size = 0;
    U waits[] = {d.rejected, d.resumed, d.replaced, d.expired};
    U sampler[] = {s.samplerInfo, s.dwmSamplerInfo};
    U state[] = {U(n.failed), U(s.failed), U(s.servicing), U(d.enabled), U(d.request),
                 d.front, U(d.started), U(!!d.pendingId), n.commands.queue.count, U(n.preempt)};
    static_assert(sizeof(n.trace) + sizeof(n.startup) + sizeof creation + sizeof(s.samples) +
                  sizeof(s.traffic) + sizeof waits + sizeof(d.stats) + sizeof(s.shaderReports) +
                  sizeof(s.resourceReports) + sizeof(s.submissions) + sizeof sampler +
                  sizeof(s.errors) + sizeof calls + sizeof state + sizeof flips +
                  sizeof(s.transfers) + 2 * sizeof(Fence) + sizeof(n.scan) +
                  sizeof(broker::Lifecycle) + sizeof(n.pacing) == 4060);
    r.append(n.trace);
    r.append(n.startup);
    r.append(creation);
    r.append(s.samples);
    r.append(s.traffic);
    r.append(waits);
    r.append(d.stats);
    r.append(s.shaderReports);
    r.append(s.resourceReports);
    r.append(s.submissions);
    r.append(sampler);
    r.append(s.errors);
    // Unused detail words. Allocation and open counts are sampled separately
    // from their peak. Neither contains a cookie or an address.
    auto usage = [](const SlotUse &pool) { return LONG(pool.live | (pool.peak << 16)); };
    calls[6].detail = LONG(s.liveShaders | (s.peakShaders << 16));
    calls[7].detail = LONG(s.slotMisses);
    calls[8].detail = LONG(s.catalogMisses);
    calls[11].detail = LONG(s.deferredPolls);
    calls[12].detail = LONG(s.reservations);
    calls[9].detail = usage(n.adapter.objectUse);
    calls[10].detail = usage(n.adapter.viewUse);
    calls[19].detail = usage(n.adapter.groupUse);
    r.append(calls);
    r.append(state);
    r.append(flips);
    r.append(s.transfers);
    // During the explicit pattern, four otherwise stale transfer records
    // hold the VIG2 readback and the worker counters (60 + 180 bytes).
    static_assert(sizeof s.transfers==240);
    recordPattern(r.data+r.size-sizeof s.transfers);
    r.append(s.bufferCopies);
    r.append(s.bufferCopyBytes);
    // The final seven 32-byte scan samples are replaced in format 266.
    // Keep the live ScanHistory intact and the rest of the record byte-compatible.
    struct {
        SplitTiming split;
        DisplayTiming timing;
        LONG queue[8], header[3];
        LONG counters[13];
    } planes{splitTiming, displayTiming, {queueCounts.published, queueCounts.promoted, queueCounts.peak,
               queueCounts.overlap, queueCounts.collision, queueCounts.full,
               queueCounts.invalid, queueCounts.cancelled},
              {266, mpoAudit.notified, mpoAudit.notifyFailed},
             {updates.requests, updates.single, updates.disables, updates.preserved,
              updates.inherited, updates.accepted, updates.rejected, updates.busy,
              updates.mixed, updates.alpha, updates.removed, updates.lastMask,
              updates.lastFailure}};
    static_assert(sizeof planes == 7 * sizeof(ScanSample));
    // G266 uses the old six saved QoS words for independent UBWC counters.
    // The actual policy restore still owns the complete register snapshot.
    static_assert(sizeof compressionTiming == sizeof planes.timing.saved);
    RtlCopyMemory(planes.timing.saved, &compressionTiming, sizeof compressionTiming);
    r.append(n.scan);
    r.size -= sizeof planes;
    recordPulse(r.data+r.size-sizeof(ScanSample));
    r.append(planes);
    if (s.catalog)
        r.append(s.catalog->lifecycle);
    else
        r.append(broker::Lifecycle{});
    r.append(n.pacing);
    // Do not stall the worker if a flip races a snapshot. Discard the
    // extension on repeated races. The original counters still survive.
    auto &meter = n.recorder;
    auto dst = r.data + r.size;
    bool valid = false;
    for (U i = 0; i < 3; ++i) {
        LONG start = InterlockedCompareExchange(&meter.revision, 0, 0);
        if (start & 1)
            continue;
        RtlCopyMemory(dst, &meter.page, sizeof(Timeline));
        KeMemoryBarrier();
        if (start == InterlockedCompareExchange(&meter.revision, 0, 0)) {
            RtlCopyMemory(dst + 12, &i, sizeof i);
            valid = true;
            break;
        }
    }
    if (!valid)
        RtlZeroMemory(dst, sizeof(Timeline));
    r.size += sizeof(Timeline);
    recordPhases(r.data+r.size);
    r.size+=8192;
    if (r.size != sizeof r.data)
        return;
    U hash = 2166136261u;
    auto p = reinterpret_cast<const UCHAR *>(&r);
    for (U i = 0; i < sizeof r - sizeof r.checksum; ++i)
        hash = (hash ^ p[i]) * 16777619u;
    r.checksum = hash;
    IO_STATUS_BLOCK io{};
    LARGE_INTEGER offset{};
    // Keep the boot prefix and a bounded tail from this boot only.
    const U idx=r.sequence-1, prefix=800;
    static_assert(prefix<history);
    offset.QuadPart = (idx<prefix?idx:prefix+(idx-prefix)%(history-prefix))*sizeof(Record);
    ZwWriteFile(n.history, nullptr, nullptr, nullptr, &io, &r, sizeof r, &offset, nullptr);
}
} // namespace
void NTAPI monitor(void *arg) {
    auto &n = *static_cast<Node *>(arg);
    LARGE_INTEGER timeout{};
    timeout.QuadPart = -10000000;
    U slot = 1;
    PVOID wake[2]={&n.finish,&n.patternEvent};
    Fence until=0;
    for (U i = 0; !n.stopping; i++) {
        if (i < history && !n.history && slot <= historyFiles)
            n.history = openHistory(slot);
        n.burstHistory=n.history && n.bus.now()<until;
        snapshot(n, false);
        // Increase early resolution without increasing registry traffic.
        timeout.QuadPart = n.history && i + 1 < history ? -2500000 : -10000000;
        if (n.burstHistory) timeout.QuadPart=-200000;
        auto why=KeWaitForMultipleObjects(2,wake,WaitAny,Executive,KernelMode,FALSE,&timeout,nullptr);
        if (why==STATUS_WAIT_1) until=n.bus.now()+54000000;
        else if (why!=STATUS_TIMEOUT) break;
    }
    if (n.history) {
        ZwClose(n.history);
        n.history = nullptr;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}
