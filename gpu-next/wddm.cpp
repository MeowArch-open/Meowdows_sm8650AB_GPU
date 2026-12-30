#include "wddm.h"
#include "../gpu266/modes266.h"

namespace zorn::wd {
namespace {
// Use distinct typed, never-reissued cookies. No resolution of user pointers
// or D3DKMT handles from an escape or command stream.
template <class T, U N> T *find(T (&items)[N], HANDLE h) {
    U slot = U(ULONG_PTR(h) & 0xfff);
    return h && slot < N && items[slot].handle == h ? &items[slot] : nullptr;
}
template <class T, U N> T *reserve(Adapter &a, T (&items)[N], SlotUse &pool) {
    static_assert(N == 4096 && sizeof(Fence) == 8);
    if (a.nextHandle >= (~Fence(0) >> 12) || pool.full == ~Fence(0))
        return nullptr;
    const U word = __builtin_ctzll(~pool.full);
    auto &used = pool.used[word];
    if (used == ~Fence(0))
        return nullptr;
    const U bit = __builtin_ctzll(~used);
    const U slot = word * 64 + bit;
    if (items[slot].handle)
        return nullptr;
    used |= Fence(1) << bit;
    if (used == ~Fence(0))
        pool.full |= Fence(1) << word;
    const U count = pool.live + 1;
    pool.live = count;
    if (count > pool.peak)
        pool.peak = count;
    items[slot].handle = HANDLE((++a.nextHandle << 12) | slot);
    return &items[slot];
}
// Only called after ownership and lifetime checks, or to unwind a reserve.
template <class T> void releaseSlot(T &item, SlotUse &pool) {
    const U slot = U(ULONG_PTR(item.handle) & 4095);
    item = {};
    pool.used[slot / 64] &= ~(Fence(1) << (slot % 64));
    pool.full &= ~(Fence(1) << (slot / 64));
    pool.live = pool.live - 1;
}
bool header(Header &s, const void *p, U size) {
    if (!p || size != sizeof s)
        return false;
    RtlCopyMemory(&s, p, sizeof s);
    return validHeader(s);
}
bool allocateStorage(Allocation &a, Fence &next, const Header &s) {
    if (s.format == 87 && s.flags != paddedImage && s.flags != mipImage &&
        (s.flags != primaryImage || s.pitch == s.w * 4))
        return describe(a, next, s.w, s.h, s.pitch, s.format);
    // RGBA, textures with padded rows and byte buffers are not tight
    // scan targets. Leave image geometry zero so no legacy blit accepts one.
    if (a.id || next == ~Fence(0))
        return false;
    U bytes = U(storageBytes(s));
    a = {0, 0, bytes, (bytes + 4095) / 4096, ++next, 0, 0, false, false};
    return true;
}
NTSTATUS APIENTRY create(HANDLE handle, DXGKARG_CREATEALLOCATION *args) {
    auto ad = static_cast<Adapter *>(handle);
    if (!ad || !args || !args->pAllocationInfo || args->NumAllocations != 1 ||
        args->Flags.Value > 1 || args->hResource)
        return STATUS_NOT_SUPPORTED;
    auto &i = *args->pAllocationInfo;
    Header s, group;
    if (!header(s, i.pPrivateDriverData, i.PrivateDriverDataSize) ||
        !header(group, args->pPrivateDriverData, args->PrivateDriverDataSize) ||
        !sameHeader(s, group))
        return STATUS_INVALID_PARAMETER;
    if ((s.pitch & 63) || storageBytes(s) > maxStorage)
        return STATUS_NOT_SUPPORTED;
    Lock lock(*ad);
    if (ad->space.lost)
        return STATUS_DEVICE_HARDWARE_ERROR;
    auto obj = reserve(*ad, ad->objects, ad->objectUse);
    if (!obj)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (!allocateStorage(obj->image, ad->nextImage, s)) {
        releaseSlot(*obj, ad->objectUse);
        return STATUS_INVALID_PARAMETER;
    }
    if (args->Flags.Resource) {
        auto res = reserve(*ad, ad->groups, ad->groupUse);
        if (!res) {
            releaseSlot(*obj, ad->objectUse);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        args->hResource = obj->group = res->handle;
        res->allocation = obj->handle;
    }
    // One physical layout for the entire lifetime of this resource.
    if(renderOnly(s))obj->image.pages=attachmentPages(s);
    obj->header = s;
    i.hAllocation = obj->handle;
    i.Alignment = PAGE_SIZE;
    i.Size = obj->image.pages * pageBytes;
    i.AllocationPriority = D3DDDI_ALLOCATIONPRIORITY_NORMAL;
    i.FlagsWddm2.Value = 0;
    i.FlagsWddm2.AccessedPhysically = 1;
    i.FlagsWddm2.CpuVisible = !renderOnly(s); // No CPU writes behind the compressed view.
    i.PreferredSegment.Value = 0;
    i.PreferredSegment.SegmentId0 = 1;
    i.SupportedReadSegmentSet = i.SupportedWriteSegmentSet = 1;
    i.PitchAlignedSize = i.HintedBank.Value = i.PhysicalAdapterIndex = i.EvictionSegmentSet = 0;
    i.pAllocationUsageHint = nullptr;
    return STATUS_SUCCESS;
}
NTSTATUS APIENTRY describeImage(HANDLE handle, DXGKARG_DESCRIBEALLOCATION *args) {
    auto ad = static_cast<Adapter *>(handle);
    if (!ad || !args)
        return STATUS_INVALID_PARAMETER;
    Lock lock(*ad);
    auto obj = find(ad->objects, args->hAllocation);
    if (!obj)
        return STATUS_INVALID_HANDLE;
    auto &s = obj->header;
    args->Width = s.w;
    args->Height = s.h;
    args->Format = s.flags == bufferData ? D3DDDIFMT_UNKNOWN :
                   s.format == 103 ? D3DDDIFORMAT(0x3231564e) :
                   s.format == 61 ? D3DDDIFMT_R8 :
                   s.format == 65 ? D3DDDIFMT_A8 :
                   colorOrder(s.format) == 28 ? D3DDDIFMT_A8B8G8R8 : D3DDDIFMT_A8R8G8B8;
    args->MultisampleMethod.NumSamples = 1;
    args->MultisampleMethod.NumQualityLevels = 0;
    args->RefreshRate.Numerator = s.refreshN;
    args->RefreshRate.Denominator = s.refreshD ? s.refreshD : 1;
    return STATUS_SUCCESS;
}
NTSTATUS APIENTRY openImage(HANDLE handle, const DXGKARG_OPENALLOCATION *args) {
    auto d = static_cast<Device *>(handle);
    if (!d || !d->adapter || !args || args->NumAllocations != 1 || !args->pOpenAllocation ||
        args->Flags.Value > 3 || args->SubresourceIndex)
        return STATUS_INVALID_PARAMETER;
    auto &a = *d->adapter;
    if (!a.acquire || !a.release)
        return STATUS_NOT_SUPPORTED;
    auto &i = *args->pOpenAllocation;
    if (!i.hAllocation)
        return STATUS_INVALID_HANDLE;
    DXGKARGCB_GETHANDLEDATA request = {};
    request.Type = DXGK_HANDLE_ALLOCATION;
    request.hObject = i.hAllocation;
    DXGKARGCB_RELEASEHANDLEDATA ref = {};
    ref.Type = request.Type;
    HANDLE kmd = a.acquire(&request, &ref.ReleaseHandle);
    if (!ref.ReleaseHandle)
        return STATUS_INVALID_HANDLE;
    auto status = STATUS_INVALID_HANDLE;
    {
        Lock lock(a);
        if (a.space.lost)
            status = STATUS_DEVICE_HARDWARE_ERROR;
        else if (auto obj = find(a.objects, kmd)) {
            status = STATUS_INSUFFICIENT_RESOURCES;
            if (auto v = reserve(a, a.views, a.viewUse)) {
                v->owner = d;
                v->object = obj;
                v->readOnly = args->Flags.ReadOnly != 0;
                obj->opens++;
                i.hDeviceSpecificAllocation = v->handle;
                status = STATUS_SUCCESS;
            }
        }
    }
    a.release(ref);
    return status;
}
template <class T> bool unique(T *list, U index) {
    for (U i = 0; i < index; i++)
        if (list[i] == list[index])
            return false;
    return true;
}
NTSTATUS APIENTRY closeImage(HANDLE handle, const DXGKARG_CLOSEALLOCATION *args) {
    auto d = static_cast<Device *>(handle);
    if (!d || !d->adapter || !args || !args->NumAllocations || args->NumAllocations > openLimit ||
        !args->pOpenHandleList)
        return STATUS_INVALID_PARAMETER;
    auto &a = *d->adapter;
    Lock lock(a);
    auto list = args->pOpenHandleList;
    for (U i = 0; i < args->NumAllocations; i++) {
        auto v = find(a.views, list[i]);
        if (!v || v->owner != d || !unique(list, i))
            return STATUS_INVALID_HANDLE;
    }
    for (U i = 0; i < args->NumAllocations; i++) {
        auto v = find(a.views, list[i]);
        v->object->opens--;
        releaseSlot(*v, a.viewUse);
    }
    return STATUS_SUCCESS;
}
NTSTATUS APIENTRY destroy(HANDLE handle, const DXGKARG_DESTROYALLOCATION *args) {
    auto ad = static_cast<Adapter *>(handle);
    if (!ad || !args || args->NumAllocations > objectLimit ||
        (args->NumAllocations && !args->pAllocationList))
        return STATUS_INVALID_PARAMETER;
    Lock lock(*ad);
    if (ad->space.lost)
        return STATUS_DEVICE_HARDWARE_ERROR;
    auto group = args->Flags.DestroyResource ? find(ad->groups, args->hResource) : nullptr;
    if (args->Flags.DestroyResource && !group)
        return STATUS_INVALID_HANDLE;
    auto list = args->pAllocationList;
    for (U i = 0; i < args->NumAllocations; i++) {
        auto obj = find(ad->objects, list[i]);
        if (!obj || !unique(list, i))
            return STATUS_INVALID_HANDLE;
        if (obj->opens || obj->image.leased || (obj->image.epoch & 1))
            return STATUS_DEVICE_BUSY;
    }
    // Allocation-only destruction may precede release of its resource.
    if (group && group->allocation && (args->NumAllocations != 1 || list[0] != group->allocation))
        return STATUS_INVALID_HANDLE;
    if (group && !group->allocation && args->NumAllocations)
        return STATUS_INVALID_HANDLE;
    for (U i = 0; i < args->NumAllocations; i++) {
        auto obj = find(ad->objects, list[i]);
        if (auto parent = find(ad->groups, obj->group))
            parent->allocation = nullptr;
        releaseSlot(*obj, ad->objectUse);
    }
    if (group)
        releaseSlot(*group, ad->groupUse);
    return STATUS_SUCCESS;
}
NTSTATUS result(PageResult r) {
    switch (r) {
    case PageResult::Ok:
        return STATUS_SUCCESS;
    case PageResult::Busy:
        return STATUS_DEVICE_BUSY;
    case PageResult::Unsupported:
        return STATUS_NOT_SUPPORTED;
    case PageResult::Lost:
        return STATUS_DEVICE_HARDWARE_ERROR;
    default:
        return STATUS_INVALID_PARAMETER;
    }
}
NTSTATUS APIENTRY page(HANDLE handle, DXGKARG_BUILDPAGINGBUFFER *args) {
    auto ad = static_cast<Adapter *>(handle);
    if (!ad || !args)
        return STATUS_INVALID_PARAMETER;
    Lock lock(*ad);
    if (ad->space.lost)
        return STATUS_DEVICE_HARDWARE_ERROR;
    if (args->Operation == DXGK_OPERATION_UNMAP_APERTURE_SEGMENT) {
        const auto &m = args->UnmapApertureSegment;
        auto obj = find(ad->objects, m.hAllocation);
        if (!obj)
            return STATUS_INVALID_HANDLE;
        const auto old = InterlockedCompareExchange(&obj->scan, 0, 1);
        if (old >= 2)
            return STATUS_DEVICE_BUSY;
        auto rc = remove(ad->space, obj->image, m.SegmentId, m.OffsetInPages, m.NumberOfPages,
                         Page(m.DummyPage.QuadPart));
        if (rc == PageResult::Ok)
            InterlockedExchange(&ad->scanBase[obj - ad->objects], 0);
        else if (old == 1)
            InterlockedExchange(&obj->scan, 1);
        return result(rc);
    }
    if (args->Operation != DXGK_OPERATION_MAP_APERTURE_SEGMENT)
        return STATUS_NOT_SUPPORTED;
    const auto &m = args->MapApertureSegment;
    if (!m.hAllocation)
        return STATUS_NOT_SUPPORTED; // Not the DMA buffer path.
    auto obj = find(ad->objects, m.hAllocation);
    if (!obj)
        return STATUS_INVALID_HANDLE;
    PMDL mdl = m.pMdl;
    if (!mdl || mdl->Next || !(mdl->MdlFlags & (MDL_PAGES_LOCKED | MDL_SOURCE_IS_NONPAGED_POOL)) ||
        (mdl->MdlFlags & (MDL_IO_SPACE | MDL_PARTIAL)) || MmGetMdlByteOffset(mdl))
        return STATUS_INVALID_PARAMETER;
    static_assert(sizeof(PFN_NUMBER) == sizeof(Page));
    // VidMm supplies a locked MDL. Size is opaque and cannot describe
    // a 4096x4096 atlas in 16 bits. Count only whole pages in the described
    // buffer. install checks MdlOffset + NumberOfPages before reading PFNs.
    const U entries = MmGetMdlByteCount(mdl) / pageBytes;
    MapRange range = {m.SegmentId,  m.OffsetInPages,        m.NumberOfPages,
                      m.MdlOffset,  MmGetMdlByteCount(mdl), MmGetMdlByteOffset(mdl),
                      m.Flags.Value};
    auto rc = install(ad->space, obj->image, range, MmGetMdlPfnArray(mdl), entries);
    // DirectFlip may use the redirected image itself. Only the native,
    // tightly packed BGRA layout can feed the managed GPU copy.
    const auto &v = obj->header;
    if (rc == PageResult::Ok && (v.flags == primaryImage || !v.flags || v.flags==paddedImage) &&
        v.format==87 && g266::outputSize(v.w,v.h) && v.pitch==g266::strideFor(v.w) &&
        scanBacking(v,obj->image.pages)) {
        InterlockedExchange(&ad->scanBase[obj - ad->objects], LONG(obj->image.first + 1));
        InterlockedExchange(&obj->scan, 1);
    } else if (rc == PageResult::Ok && (v.format == 87 || v.format == 28 || v.format == 103) &&
               (!v.flags || v.flags == paddedImage || v.flags == primaryImage) &&
               scanBacking(v,obj->image.pages)) {
        // Eligible only as an MPO foreground, never as an address-only primary.
        InterlockedExchange(&obj->scan, 1);
    }
    return result(rc);
}
} // namespace
void initialize(Adapter &a, DXGKCB_ACQUIREHANDLEDATA acquire, DXGKCB_RELEASEHANDLEDATA release) {
    a.acquire = acquire;
    a.release = release;
    ExInitializeFastMutex(&a.lock);
}
void registerMemory(DRIVER_INITIALIZATION_DATA &d) {
    d.DxgkDdiCreateAllocation = create;
    d.DxgkDdiDescribeAllocation = describeImage;
    d.DxgkDdiOpenAllocation = openImage;
    d.DxgkDdiCloseAllocation = closeImage;
    d.DxgkDdiDestroyAllocation = destroy;
    d.DxgkDdiBuildPagingBuffer = page;
}
bool pin(Device &d, const HANDLE (&handles)[images], Chain &c, Resident &r) {
    if (!d.adapter || r.adapter)
        return false;
    auto &a = *d.adapter;
    Lock lock(a);
    View v[images];
    U gpu[images];
    for (U i = 0; i < images; i++) {
        auto binding = find(a.views, handles[i]);
        if (!binding || binding->owner != &d)
            return false;
        auto &image = binding->object->image;
        if (!address(a.space, image, gpu[i]))
            return false;
        // Snapshot residency at submission, not at OpenAllocation. Opens
        // can precede the first map and can outlive eviction.
        v[i] = openView(image, &d, binding->readOnly);
    }
    if (!bind(r.bound, c, &d, v))
        return false;
    r.adapter = &a;
    r.owner = &d;
    for (U i = 0; i < images; i++) {
        r.gpu[i] = gpu[i];
        r.generation[i] = v[i].epoch;
    }
    return true;
}
bool unpin(Resident &r) {
    if (!r.adapter)
        return false;
    Lock lock(*r.adapter);
    if (r.inQueue || r.adapter->space.lost || !unbind(r.bound))
        return false;
    r = {};
    return true;
}
} // namespace zorn::wd
