// This is a freestanding ARM64 WDK ABI test, never a driver entry point.
// The kernel supplies these symbols in production. Only the test link uses
// stubs.
#include "cb0.h"
#include "fixture.h"
using namespace zorn;
using namespace zorn::wd;
static Adapter adapter;
static Device producer{&adapter}, compositor{&adapter};
static DRIVER_INITIALIZATION_DATA ddi;
static Ledger ledger;
// Mock contiguous RAM for the same four banks used by StartEngine.
static Page peers[3][g267::privatePages * leafEntries];
static U occupied;
static Page roots[1024], pt[tablePages * leafEntries];
static constexpr Page *root = roots + leafEntries;
static U refs, acquires, releases, stalls, resources;
static bool stallTLB;
static U observeLast;
static Hardware hardware;
alignas(8) static ULONG registers[1024];
static PHYSICAL_MEMORY_RANGE ranges[3];
#ifdef ZORN_BRIDGE
constexpr U testHandles = images + 7; // one optional shared coverage mask
#else
constexpr U testHandles = images + 6;
#endif
static HANDLE objects[testHandles], local[images], groups[testHandles];
static HANDLE writer;
#ifdef ZORN_COMMAND_TEST
#include "engine.h"
static Commands commands;
static bool revoked;
static ULONG cp[128];
static U ring[pm4::ringWords];
alignas(4096) static U arena[(pm4::arenaBytes + pageBytes) / 4];
static constexpr Page commandPA = 0x884000000ull;
#endif
static Chain chain;
static Resident resident;
static struct MdlStorage {
    MDL mdl;
    PFN_NUMBER pages[16384 + 3];
} storage;
static Header bgra = {0x53313532, 1440, 3200, 5760, 87, 0, 0, 0, 0};

extern "C" {
static void stall(ULONG us) {
    if (us != 2)
        __builtin_trap();
    stalls++;
    if (stallTLB || stalls<observeLast)
        return;
    registers[0x7f4 / 4] = 0;
}
static PPHYSICAL_MEMORY_RANGE memoryRanges(PVOID owner, ULONG flags) {
    if (owner || flags || (resources & 1))
        __builtin_trap();
    resources |= 1;
    ranges[0].BaseAddress.QuadPart = 0x880000000ull;
    ranges[0].NumberOfBytes.QuadPart = 0x40000000;
#ifdef ZORN_DESKTOP_TEST
    ranges[1].BaseAddress.QuadPart = 0xc0000000;
    ranges[1].NumberOfBytes.QuadPart = 0x8000000;
#endif
    return ranges;
}
static PVOID allocate(POOL_FLAGS flags, SIZE_T bytes, ULONG tag) {
    if (flags != POOL_FLAG_NON_PAGED || bytes != sizeof ledger || tag != 'tPzZ' || (resources & 2))
        __builtin_trap();
    ledger={}; // ExAllocatePool2 returns zeroed storage on each start.
    resources |= 2;
    return &ledger;
}
static void freePool(PVOID p, ULONG tag) {
    U bit = p == ranges && !tag ? 1 : p == &ledger && tag == 'tPzZ' ? 2 : 0;
    if (!(resources & bit))
        __builtin_trap();
    resources &= ~bit;
}
static PVOID allocateTables(SIZE_T n, PHYSICAL_ADDRESS, PHYSICAL_ADDRESS, PHYSICAL_ADDRESS,
                            MEMORY_CACHING_TYPE type) {
#ifdef ZORN_COMMAND_TEST
    if (n == sizeof arena && type == MmNonCached && !(resources & 8)) {
        resources |= 8;
        return arena;
    }
#endif
    if (n==sizeof peers[0] && type==MmNonCached && (resources&4)) {
        for (U i=0;i<3;++i) if (!(occupied&(1u<<i))) {
            occupied|=1u<<i;
            return peers[i];
        }
        __builtin_trap();
    }
    if (n != sizeof pt || type != MmNonCached || (resources & 4))
        __builtin_trap();
    resources |= 4;
    return pt;
}
static void freeTables(PVOID p, SIZE_T n, MEMORY_CACHING_TYPE type) {
#ifdef ZORN_COMMAND_TEST
    if (p == arena && n == sizeof arena && type == MmNonCached && (resources & 8) &&
        !root[pm4::branchIndex]) {
        resources &= ~8u;
        return;
    }
#endif
    for (U i=0;i<3;++i) if (p==peers[i]) {
        if (!vacantParents(roots) || n!=sizeof peers[i] || type!=MmNonCached || !(occupied&(1u<<i)))__builtin_trap();
        occupied&=~(1u<<i);return;
    }
    if (p != pt || n != sizeof pt || type != MmNonCached || !(resources & 4) || root[firstBranch])
        __builtin_trap();
    resources &= ~4u;
}
static PHYSICAL_ADDRESS physical(PVOID p) {
    PHYSICAL_ADDRESS address = {};
#ifdef ZORN_COMMAND_TEST
    if (p == arena) {
        address.QuadPart = commandPA;
        return address;
    }
#endif
    for (U i=0;i<3;++i) if (p==peers[i]) {
        address.QuadPart=0x8b8000000ull+0x900000ull*i;
        return address;
    }
    if (p != pt)
        __builtin_trap();
    address.QuadPart = 0x880000000ull;
    return address;
}
decltype(&allocate) __imp_ExAllocatePool2 = allocate;
decltype(&freePool) __imp_ExFreePoolWithTag = freePool;
decltype(&allocateTables) __imp_MmAllocateContiguousMemorySpecifyCache = allocateTables;
decltype(&freeTables) __imp_MmFreeContiguousMemorySpecifyCache = freeTables;
decltype(&memoryRanges) __imp_MmGetPhysicalMemoryRangesEx2 = memoryRanges;
decltype(&physical) __imp_MmGetPhysicalAddress = physical;
decltype(&stall) __imp_KeStallExecutionProcessor = stall;
static void take(FAST_MUTEX *lock) {
    if (lock->Count != 1)
        __builtin_trap();
    lock->Count = 0;
}
static void give(FAST_MUTEX *lock) {
    if (lock->Count)
        __builtin_trap();
    lock->Count = 1;
}
static void event(KEVENT *, EVENT_TYPE, BOOLEAN) {}
decltype(&take) __imp_ExAcquireFastMutex = take;
decltype(&give) __imp_ExReleaseFastMutex = give;
decltype(&event) __imp_KeInitializeEvent = event;
ULONG_PTR __security_cookie = 0x4374bd2456ull;
void __security_check_cookie(ULONG_PTR value) {
    if (value != __security_cookie)
        __builtin_trap();
}
}
static void *APIENTRY acquire(const DXGKARGCB_GETHANDLEDATA *get, PDXGKARG_RELEASE_HANDLE held) {
    if (adapter.lock.Count != 1 || get->Type != DXGK_HANDLE_ALLOCATION || refs)
        __builtin_trap();
    *held = &refs;
    ++refs;
    ++acquires;
    if (get->hObject == 100)
        return objects[layer];
    return get->hObject >= 1 && get->hObject <= testHandles ? objects[get->hObject - 1] : nullptr;
}
static void APIENTRY releaseRef(DXGKARGCB_RELEASEHANDLEDATA ref) {
    if (adapter.lock.Count != 1 || ref.ReleaseHandle != &refs ||
        ref.Type != DXGK_HANDLE_ALLOCATION || refs != 1)
        __builtin_trap();
    --refs;
    ++releases;
}
static NTSTATUS open(Device &d, U name, bool readOnly, HANDLE &out) {
    DXGK_OPENALLOCATIONINFO i = {};
    i.hAllocation = name;
    DXGKARG_OPENALLOCATION a = {};
    a.pOpenAllocation = &i;
    a.NumAllocations = 1;
    a.Flags.ReadOnly = readOnly;
    NTSTATUS st = ddi.DxgkDdiOpenAllocation(&d, &a);
    if (!st)
        out = i.hDeviceSpecificAllocation;
    return st;
}
static NTSTATUS close(Device &d, HANDLE h) {
    DXGKARG_CLOSEALLOCATION a = {};
    a.NumAllocations = 1;
    a.pOpenHandleList = &h;
    return ddi.DxgkDdiCloseAllocation(&d, &a);
}
static NTSTATUS map(U index, U first, U offset = 3, U flags = 0, U n = 4500) {
    DXGKARG_BUILDPAGINGBUFFER a = {};
    a.Operation = DXGK_OPERATION_MAP_APERTURE_SEGMENT;
    auto &p = a.MapApertureSegment;
    p.hAllocation = objects[index];
    p.SegmentId = 1;
    p.OffsetInPages = first;
    p.NumberOfPages = n;
    p.pMdl = &storage.mdl;
    p.MdlOffset = offset;
    p.Flags.Value = flags;
    return ddi.DxgkDdiBuildPagingBuffer(&adapter, &a);
}
static NTSTATUS unmap(U index, U first, U n = 4500) {
    DXGKARG_BUILDPAGINGBUFFER a = {};
    a.Operation = DXGK_OPERATION_UNMAP_APERTURE_SEGMENT;
    auto &p = a.UnmapApertureSegment;
    p.hAllocation = objects[index];
    p.SegmentId = 1;
    p.OffsetInPages = first;
    p.NumberOfPages = n;
    p.DummyPage.QuadPart = 0x882000000ull;
    return ddi.DxgkDdiBuildPagingBuffer(&adapter, &a);
}
static NTSTATUS destroy(U i) {
    DXGKARG_DESTROYALLOCATION arg = {};
    arg.NumAllocations = 1;
    arg.pAllocationList = &objects[i];
    arg.Flags.DestroyResource = 1;
    arg.hResource = groups[i];
    return ddi.DxgkDdiDestroyAllocation(&adapter, &arg);
}
static NTSTATUS create(U slot) {
    DXGKARG_CREATEALLOCATION a = {};
    DXGK_ALLOCATIONINFO i = {};
    i.PrivateDriverDataSize = a.PrivateDriverDataSize = sizeof bgra;
    i.pPrivateDriverData = &bgra;
    a.pPrivateDriverData = &bgra;
    a.NumAllocations = 1;
    a.pAllocationInfo = &i;
    a.Flags.Resource = 1;
    NTSTATUS st = ddi.DxgkDdiCreateAllocation(&adapter, &a);
    if (st)
        return st;
    if (i.Size != ((wd::storageBytes(bgra) + 4095) & ~Fence(4095)) || i.FlagsWddm2.Value != 0x8001 || i.PreferredSegment.SegmentId0 != 1 ||
        !i.hAllocation || !a.hResource)
        return STATUS_DATA_ERROR;
    objects[slot] = i.hAllocation;
    groups[slot] = a.hResource;
    DXGKARG_DESCRIBEALLOCATION d = {};
    d.hAllocation = i.hAllocation;
    st = ddi.DxgkDdiDescribeAllocation(&adapter, &d);
    if (st || d.Width != bgra.w || d.Height != bgra.h || d.Format != D3DDDIFMT_A8R8G8B8)
        return STATUS_DATA_ERROR;
    return STATUS_SUCCESS;
}
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x))                                                                                  \
            return (__LINE__ % 254) + 1;                                                           \
    } while (0)
static bool output(ULONG_PTR fd, const void *data, ULONG_PTR bytes) {
    register ULONG_PTR result __asm__("x0") = fd;
    register const void *src __asm__("x1") = data;
    register ULONG_PTR count __asm__("x2") = bytes;
    __asm__ volatile("mov x8, #64\nsvc #0" : "+r"(result) : "r"(src), "r"(count) : "x8", "memory");
    return result == bytes;
}
static bool exportFrame(const Resident &r, const Edit (&edits)[3]) {
    Fixture f = {};
    f.w = r.bound.chain->width;
    f.h = r.bound.chain->height;
    f.pitch = r.bound.storage[0]->bytes / f.h;
    for (U i = 0; i < images; i++)
        f.base[i] = r.gpu[i];
    for (U i = 0; i < 3; i++)
        f.edits[i] = edits[i];
    return output(1, &f, sizeof f);
}
#ifdef ZORN_DESKTOP_TEST
#include "../gpu267/authorize.h"
#include "../gpu267/timeout.h"
#include "dwm/test.inc"
#endif
static U test() {
    initialize(adapter, acquire, releaseRef);
    registerMemory(ddi);
    DXGK_SEGMENTDESCRIPTOR4 desc4 = {};
    segment(desc4);
    CHECK(desc4.BaseAddress.QuadPart == window && desc4.Flags.Aperture &&
          !desc4.Flags.CacheCoherent);
    constexpr U fw = 0xc0800000;
    Engine engine = {fw,
                     registers,
                     root,
                     nullptr,
                     [](void *) { return true; },
                     [](void *) { return true; },
                     [](void *, U p) { return p == 0x883000; }};
    CHECK(startMemory(adapter, hardware, engine) == PageResult::Invalid && !resources);
#ifdef ZORN_WIDE_APERTURE
    roots[0] = (fw + 137 * 4096) | 3;
#endif
    root[128] = (fw + 138 * 4096) | 3;
    root[136] = (fw + 193 * 4096) | 3;
    registers[0] = 0x1127;
    registers[0x20 / 4] = fw + 136 * 4096;
    registers[0x30 / 4] = 0x803520;
    registers[0x38 / 4] = 0x04ff44;
    registers[0x7f4 / 4] = 1;
    registers[0x610 / 4] = registers[0x7f0 / 4] = ~0u;
    CHECK(startMemory(adapter, hardware, engine) == PageResult::Ok && resources == 7);
#ifdef ZORN_WIDE_APERTURE
    observeLast=501;
    registers[0x7f4/4]=1;
    CHECK(adapter.space.hw.sync(&hardware) && stalls==observeLast);
    observeLast=0;
    CHECK(isolateMemory(hardware) && occupied==7 && ledger.domains.log.banks==4);
    CHECK(parentValid(adapter.space.hw) && desc4.Size == 0x80000000ull);
#endif
    CHECK(stalls == 501 && !registers[0x610 / 4] && !registers[0x7f0 / 4]);
#ifdef ZORN_COMMAND_TEST
    Ring hwRing = {cp, ring, [](void *) { return revoked; }};
    cp[0] = 0x10020000;
    cp[2] = 0x20c;
    cp[4] = 0x10030000;
    cp[0x13c / 4] = 11;
    using pm4::Result;
    root[pm4::branchIndex] = 3;
    CHECK(startCommands(commands, hardware, hwRing, 1440, 3200) == PageResult::Busy &&
          resources == 7);
    root[pm4::branchIndex] = 0;
    CHECK(startCommands(commands, hardware, hwRing, 1440, 3000) == PageResult::Unsupported &&
          resources == 7);
    CHECK(startCommands(commands, hardware, hwRing, 1440, 3200) == PageResult::Ok &&
          resources == 15);
    CHECK(stopMemory(hardware) == PageResult::Busy);
    CHECK(root[pm4::branchIndex] == commandPA + pm4::arenaBytes + 3);
    auto l3 = reinterpret_cast<volatile Page *>(arena + pm4::arenaBytes / 4);
    CHECK((l3[0] & 4095) == 0xf43 && (l3[5] & 4095) == 0xfc3);
    CHECK((l3[pm4::slotStart / 4096] & 4095) == 0xfc3 &&
          (l3[pm4::milestones / 4096] & 4095) == 0xf43);
    CHECK(!l3[pm4::arenaBytes / 4096]);
#endif
    CHECK(init(chain, 1440, 3200));
    bgra.pitch = 5764;
    CHECK(create(0) == STATUS_NOT_SUPPORTED);
    bgra.w = 4096;
    bgra.pitch = 16384;
    bgra.h = 4097;
    CHECK(create(0) == STATUS_NOT_SUPPORTED);
    bgra.h = 4096;
    CHECK(create(0) == STATUS_SUCCESS);
    storage.mdl.Size = CSHORT(sizeof storage);
    storage.mdl.MdlFlags = MDL_PAGES_LOCKED;
    storage.mdl.ByteCount = (16384 + 2) * pageBytes;
    for (U i = 0; i < 16384; ++i)
        storage.pages[3 + i] = 0x890000 + i;
    CHECK(map(0, 20000, 3, 0, 16384) == STATUS_INVALID_PARAMETER);
    storage.mdl.ByteCount += pageBytes;
    CHECK(map(0, 20000, 3, 0, 16384) == STATUS_SUCCESS);
    CHECK(unmap(0, 20000, 16384) == STATUS_SUCCESS);
    CHECK(destroy(0) == STATUS_SUCCESS);
    bgra.w = 1440;
    bgra.pitch = 5760;
    bgra.h = 3200;
    storage.mdl.Size = CSHORT(sizeof(MDL) + 4503 * sizeof(PFN_NUMBER));
    storage.mdl.ByteCount = 4503 * pageBytes;
    storage.mdl.MdlFlags = MDL_PAGES_LOCKED;
    CHECK(storage.mdl.Size < 0);
    for (U i = 0; i < images; i++) {
#ifdef ZORN_DESKTOP_TEST
        bgra.flags = i < 3 ? 8 : 0;
#endif
        CHECK(create(i) == STATUS_SUCCESS);
        CHECK(open(compositor, i + 1, i == layer, local[i]) == STATUS_SUCCESS);
    }
    CHECK(!pin(compositor, local, chain, resident));
    CHECK(open(producer, 100, false, writer) == STATUS_SUCCESS);
    HANDLE invalid = nullptr;
    CHECK(open(producer, 999, false, invalid) == STATUS_INVALID_HANDLE && !invalid);
    CHECK(close(compositor, writer) == STATUS_INVALID_HANDLE);
    CHECK(!refs && acquires == releases);
#ifdef ZORN_DESKTOP_TEST
    // Keep the exclusion for firmware pages even when the OS reports the
    // entire low range as RAM. Refill all PFNs before the valid mapping.
    for (U j = 0; j < 4500; ++j)
        storage.pages[j + 3] = 0xc0000 + j;
    CHECK(map(0, 0) == STATUS_INVALID_PARAMETER);
#endif
    for (U i = 0; i < images; i++) {
        for (U j = 0; j < 4500; j++)
            storage.pages[j + 3] = 0x890000 + i * 5000 + (j * 17) % 4500;
#ifdef ZORN_DESKTOP_TEST
        if (i == 1 || i == 2)
            for (U j = 0; j < 4500; j++)
                storage.pages[j + 3] = 0xc2000 + (i - 1) * 0x2000 + j;
#endif
        if (!i) {
            CHECK(map(0, 0, 4) == STATUS_INVALID_PARAMETER);
            CHECK(map(0, 0, 3, 1) == STATUS_NOT_SUPPORTED);
            Page save = storage.pages[3];
#ifdef ZORN_COMMAND_TEST
            storage.pages[3] = commandPA >> 12;
            CHECK(map(0, 0) == STATUS_INVALID_PARAMETER);
            storage.pages[3] = (commandPA + pm4::arenaBytes) >> 12;
            CHECK(map(0, 0) == STATUS_INVALID_PARAMETER);
#endif
            storage.pages[3] = 0x883000;
            CHECK(map(0, 0) == STATUS_INVALID_PARAMETER);
            storage.pages[3] = 0x88000;
            CHECK(map(0, 0) == STATUS_INVALID_PARAMETER);
            storage.pages[3] = save;
            storage.mdl.ByteCount -= 1;
            CHECK(map(0, 0) == STATUS_INVALID_PARAMETER);
            storage.mdl.ByteCount += 1;
            storage.mdl.MdlFlags = MDL_IO_SPACE | MDL_PAGES_LOCKED;
            CHECK(map(0, 0) == STATUS_INVALID_PARAMETER);
            storage.mdl.MdlFlags = MDL_PAGES_LOCKED;
        }
        CHECK(map(i, i * 5000) == STATUS_SUCCESS);
    }
    // The producer and compositor refer to the same backing even though
    // their Dxgkrnl handles differ. Neither can borrow the other's open.
    CHECK(adapter.views[ULONG_PTR(writer) & 4095].object ==
          adapter.views[ULONG_PTR(local[layer]) & 4095].object);
    HANDLE saved = local[layer];
    local[layer] = writer;
    CHECK(!pin(compositor, local, chain, resident));
    local[layer] = local[0];
    local[0] = saved;
    CHECK(!pin(compositor, local, chain, resident));
    local[0] = local[layer];
    local[layer] = saved;
    CHECK(unmap(layer, layer * 5000) == STATUS_SUCCESS);
    CHECK(!pin(compositor, local, chain, resident));
    CHECK(map(layer, 30000) == STATUS_SUCCESS);
    CHECK(pin(compositor, local, chain, resident) && resident.generation[layer] == 3);
    CHECK(resident.gpu[layer] == window + 30000 * pageBytes);
    CHECK(resident.gpu[0] == window && adapter.space.livePages == 22500);
    Edit edits[] = {{Kind::Fill, {0, 0, 1440, 3200}, 0, 0, 0xff005577},
                    {Kind::Over, {32, 8, 128, 64}, 2, 3, 0},
                    {Kind::Scroll, {40, 16, 124, 60}, 32, 8, 0}};
#ifdef ZORN_COMMAND_TEST
    resident.generation[layer]--;
    CHECK(!connect(commands, resident, 100));
    resident.generation[layer]++;
    cp[0] = 0;
    CHECK(!connect(commands, resident, 100));
    cp[0] = 0x10020000;
    for (U image = 0; image < images; image++) {
        resident.generation[image]--;
        CHECK(!connect(commands, resident, 100));
        resident.generation[image]++;
        resident.gpu[image] += 4096;
        CHECK(!connect(commands, resident, 100));
        resident.gpu[image] -= 4096;
    }
    CHECK(connect(commands, resident, 100) && !unpin(resident));
    HANDLE extra = nullptr, readonly = nullptr;
    CHECK(create(images) == STATUS_SUCCESS);
    CHECK(open(compositor, images + 1, false, extra) == STATUS_SUCCESS);
    CHECK(open(compositor, images + 1, true, readonly) == STATUS_SUCCESS);
    for (U j = 0; j < 4500; j++)
        storage.pages[j + 3] = 0x8a0000 + j;
    CHECK(map(images, 35000) == STATUS_SUCCESS);
    CHECK(!replaceScratch(commands, producer, extra));
    CHECK(!replaceScratch(commands, compositor, readonly));
    CHECK(!replaceScratch(commands, compositor, local[layer]));
    CHECK(!replaceScratch(commands, compositor, local[0]));
    CHECK(submit(commands, 0, edits, 3, 1) == Result::Ready);
    CHECK(!replaceScratch(commands, compositor, extra));
    CHECK(chain.pending.count == 4 && exportFrame(resident, edits));
    CHECK(cp[7] == pm4::step && ring[5] == 312 * 2 + 272 * 2);
    auto job = arena + pm4::slotStart / 4;
    auto secondary = job + pm4::secondary / 4;
    auto copies = job + pm4::primary / 4 + 312 * 2;
    CHECK(job[4] == resident.gpu[layer] && secondary[15] == resident.gpu[0]);
    CHECK(secondary[pm4::recordSize / 4 + 14] == resident.gpu[0]);
    CHECK(copies[250] == resident.gpu[0] && copies[259] == resident.gpu[scratch]);
    CHECK(copies[272 + 250] == resident.gpu[scratch] && copies[272 + 259] == resident.gpu[0]);
    CHECK(submit(commands, 1, edits + 1, 2, 2) == Result::Ready && chain.pending.repairs == 1);
    CHECK(submit(commands, 2, edits + 1, 2, 3) == Result::Ready && chain.pending.repairs == 1);
    CHECK(cp[7] == pm4::step * 3 && commands.queue.count == 3);
    CHECK(output(3, ring, 3 * pm4::step * 4) && output(3, arena, pm4::arenaBytes));
    CHECK(poll(commands, 4) == Result::Pending && !disconnect(commands) && !unpin(resident));
    CHECK(!displayReleased(commands, 0, 1) && stopCommands(commands) == PageResult::Busy);
#else
    auto b = prepare(chain, 0, edits, 3);
    CHECK(b && b->count == 4 && exportFrame(resident, edits));
    CHECK(b && accept(chain, b->signal) && !unpin(resident));
#endif
    CHECK(close(producer, writer) == STATUS_SUCCESS &&
          close(producer, writer) == STATUS_INVALID_HANDLE);
    CHECK(close(compositor, saved) == STATUS_SUCCESS);
    CHECK(unmap(layer, 30000) == STATUS_DEVICE_BUSY && destroy(layer) == STATUS_DEVICE_BUSY);
#ifdef ZORN_COMMAND_TEST
    cp[6] = cp[7];
    for (U i = 1; i < 9; i++) {
        auto packet = ring + (i / 3) * pm4::step;
        U offset = packet[17 + (i % 3) * 5] - pm4::base;
        CHECK(offset >= pm4::milestones && offset < pm4::arenaBytes);
        arena[offset / 4] = packet[19 + (i % 3) * 5];
    }
    Published first{}, second{};
    CHECK(!publishImage(commands, 0, 1, first));
    CHECK(poll(commands, 5) == Result::Pending && !chain.complete);
    CHECK(ring[17] == pm4::base + pm4::milestones + 64);
    arena[(ring[17] - pm4::base) / 4] = ring[19];
    CHECK(poll(commands, 6) == Result::Ready && chain.complete == 3 && !disconnect(commands));
    CHECK(publishImage(commands, 0, 1, first) && publishImage(commands, 1, 2, second));
    CHECK(!publishImage(commands, 0, 2, first));
    for (U i = 0; i < 3; i++)
        CHECK(displayReleased(commands, i, i + 1));
    CHECK(replaceScratch(commands, compositor, extra));
    CHECK(commands.queue.gpu[scratch] == window + 35000 * pageBytes);
    CHECK(unmap(images, 35000) != STATUS_SUCCESS);
    CHECK(replaceScratch(commands, compositor, local[scratch]));
    CHECK(!unpin(resident) && disconnect(commands) && unpin(resident));
    static Chain consumer;
    HANDLE next[images] = {};
    HANDLE src2 = nullptr, bad = nullptr;
    CHECK(open(producer, 3, false, next[0]) == STATUS_SUCCESS);
    CHECK(open(producer, 4, false, next[1]) == STATUS_SUCCESS);
    CHECK(open(producer, 5, false, next[2]) == STATUS_SUCCESS);
    CHECK(open(producer, 6, false, next[3]) == STATUS_SUCCESS);
    CHECK(open(producer, 1, true, next[4]) == STATUS_SUCCESS);
    CHECK(open(producer, 2, true, src2) == STATUS_SUCCESS);
    CHECK(open(producer, 2, false, bad) == STATUS_SUCCESS);
    CHECK(init(consumer, 1440, 3200) && pin(producer, next, consumer, resident));
    Import reads[2] = {{next[4], first}, {src2, second}};
    reads[1].version.signal--;
    CHECK(!connect(commands, resident, 100, reads, 2));
    reads[1].version = second;
    reads[1].version.epoch += 2;
    CHECK(!connect(commands, resident, 100, reads, 2));
    reads[1].version = second;
    reads[1].readView = bad;
    CHECK(!connect(commands, resident, 100, reads, 2));
    reads[1].readView = local[1];
    CHECK(!connect(commands, resident, 100, reads, 2));
    reads[1].readView = src2;
    CHECK(connect(commands, resident, 100, reads, 2));
    CHECK(commands.queue.inputs.addresses[1] == window + 5000 * pageBytes &&
          unmap(1, 5000) != STATUS_SUCCESS);
    CHECK(!replaceScratch(commands, producer, bad));
    Write update{
        &compositor, local[1], second, {1, 1, {{Kind::Fill, {11, 17, 64, 22}, 0, 0, 0xff443322}}}};
    update.expected.signal++;
    CHECK(submit(commands, 0, edits, 1, 7, &update) == Result::Invalid);
    update.expected = second;
    update.writable = local[0];
    CHECK(submit(commands, 0, edits, 1, 7, &update) == Result::Invalid);
    update.writable = src2;
    CHECK(submit(commands, 0, edits, 1, 7, &update) == Result::Invalid);
    update.writable = local[1];
    update.patch.fills[0].to.x = ~0u;
    CHECK(submit(commands, 0, edits, 1, 7, &update) == Result::Invalid);
    update.patch.fills[0].to.x = 11;
    CHECK(submit(commands, 0, edits, 1, 7, &update) == Result::Ready && consumer.issued == 4);
    CHECK(submit(commands, 1, edits, 1, 8, &update) == Result::Busy && !disconnect(commands));
    CHECK(cp[7] == 4 * pm4::step);
    auto tagged = ring + 3 * pm4::step;
    cp[6] = cp[7];
    for (U j = 0; j < 3; j++) {
        CHECK(poll(commands, 8) == Result::Pending && commands.version[1].signal == 2);
        arena[(tagged[17 + j * 5] - pm4::base) / 4] = tagged[19 + j * 5];
    }
    CHECK(poll(commands, 9) == Result::Ready && commands.version[1].signal == 4 &&
          !commands.pendingWrite);
    CHECK(submit(commands, 1, edits, 1, 10, &update) == Result::Invalid);
    CHECK(displayReleased(commands, 0, 4));
    CHECK(close(producer, src2) == STATUS_SUCCESS && close(producer, bad) == STATUS_SUCCESS);
    CHECK(disconnect(commands) && unpin(resident));
    for (U i = 0; i < images; i++)
        CHECK(close(producer, next[i]) == STATUS_SUCCESS);
    CHECK(unmap(images, 35000) == STATUS_SUCCESS);
    CHECK(close(compositor, extra) == STATUS_SUCCESS &&
          close(compositor, readonly) == STATUS_SUCCESS);
    CHECK(destroy(images) == STATUS_SUCCESS);
#ifdef ZORN_DESKTOP_TEST
    if (U error = proof::run())
        return error;
#endif
    CHECK(stopCommands(commands) == PageResult::Busy && resources == 15);
    revoked = true;
    CHECK(stopCommands(commands) == PageResult::Ok && resources == 7 && !root[pm4::branchIndex]);
#else
    CHECK(completed(chain, b->signal) && !unpin(resident));
    CHECK(release(chain, 0, b->signal) && unpin(resident));
#endif
    CHECK(!resident.adapter && !resident.gpu[layer]);
    for (U i = 0; i < images; i++) {
        if (i != layer)
            CHECK(close(compositor, local[i]) == STATUS_SUCCESS);
        CHECK(unmap(i, i == layer ? 30000 : i * 5000) == STATUS_SUCCESS);
        if (!i) {
            HANDLE group = groups[i];
            groups[i] = groups[1];
            CHECK(destroy(i) == STATUS_INVALID_HANDLE);
            groups[i] = group;
        }
        CHECK(destroy(i) == STATUS_SUCCESS && destroy(i) == STATUS_INVALID_HANDLE);
    }
    HANDLE stale = objects[0];
    CHECK(create(0) == STATUS_SUCCESS && stale != objects[0]);
    DXGKARG_DESCRIBEALLOCATION desc = {};
    desc.hAllocation = stale;
    CHECK(ddi.DxgkDdiDescribeAllocation(&adapter, &desc) == STATUS_INVALID_HANDLE);
    CHECK(ledger.domains.log.switches && ledger.domains.log.drained &&
          !ledger.domains.log.faults && ledger.domains.log.inserts==ledger.domains.log.revoked &&
          ledger.domains.log.mappedPages==ledger.domains.log.removedPages);
    CHECK(ledger.domains.roots.installed==3 && ledger.domains.roots.switched &&
          ledger.domains.roots.attempts==ledger.domains.roots.switched &&
          !ledger.domains.roots.invalid && !ledger.domains.roots.postFailures &&
          !ledger.domains.roots.writeFailures);
    CHECK(destroy(0) == STATUS_SUCCESS && stopMemory(hardware) == PageResult::Ok && !occupied);
    CHECK(registers[0x20/4]==fw+136*pageBytes && !registers[0x24/4] && vacantParents(roots));
    CHECK(!refs && acquires == releases && !resources);
#ifdef ZORN_COMMAND_TEST
    // A timeout after unlink is ambiguous. A stale translation could
    // still reference this memory. The harness exits with the pins held.
    CHECK(startMemory(adapter, hardware, engine) == PageResult::Ok);
    CHECK(startCommands(commands, hardware, hwRing, 3200, 1440) == PageResult::Ok);
    stallTLB = true;
    registers[0x7f4 / 4] = 1;
    CHECK(stopCommands(commands) == PageResult::Lost && adapter.space.lost);
    CHECK(resources == 15 && commands.hardware == &hardware && !root[pm4::branchIndex]);
    CHECK(stopMemory(hardware) == PageResult::Lost && stalls == 1001);
#endif
    return 0;
}
extern "C" void start() {
    U code = test();
    // Linux user-mode QEMU runner for a statically linked test only.
    __asm__ volatile("mov w0, %w0\nmov x8, #93\nsvc #0" ::"r"(code) : "x0", "x8", "memory");
    __builtin_unreachable();
}

#if defined(ZORN_DESKTOP_TEST) && !defined(ZORN_BRIDGE)
extern "C" bool isTestCompiler() {return false;}
extern "C" void (*__imp_Sleep)(ULONG)=[](ULONG){__builtin_trap();};
#endif
