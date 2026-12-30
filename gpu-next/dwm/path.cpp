#include "../../gpu273/policy273.h"
#include "kmd/adapter.h"
#include "../../gpu266/plan.h"
namespace zorn::desktop {
StopGate266 stopGate266{};
namespace {
// VidMm may omit Patch entirely for an already resident packet. Only
// explicit Patch knows its fence in advance. Submit supplies the final ID.
constexpr U accepted = 0x33434d44;
constexpr U prepatched = 0x32434d44, seal = 0x31434d44;
struct Marker {
    U magic, count, address[limit];
};
static_assert(sizeof(Marker) == 72 && sizeof(Metadata) < 2048);
Scheduler *scheduler(Adapter *a) {
    return a ? static_cast<Scheduler *>(a->scheduler) : nullptr;
}
Open *view(Adapter &a, Device *d, HANDLE h) {
    U k = U(ULONG_PTR(h) & 4095);
    if (!h || k >= openLimit)
        return nullptr;
    auto &v = a.views[k];
    return v.handle == h && v.owner == d && v.object ? &v : nullptr;
}
Object *resolve(Adapter &a, const Binding &b) {
    U k = U(ULONG_PTR(b.allocation) & 4095);
    if (!b.allocation || k >= objectLimit)
        return nullptr;
    auto &o = a.objects[k];
    return o.handle == b.allocation && o.image.id == b.identity ? &o : nullptr;
}
// Shared by Render, Present (via Render) and explicit Patch. The OS value
// must agree with the mapped allocation. Never program an OS address directly.
// No device-register walk per resource. The worker revalidates the epoch,
// pins every mapping and checks engine ownership before publishing the IB.
bool place(Adapter &a, const DXGK_ALLOCATIONLIST &entry, const Object &obj, Binding &b, U stage) {
    const auto &image = obj.image;
    U offset{}, gpu{};
    auto reject = [stage](U reason) {
        ++locationFailures[stage][reason]; // caller holds adapter lock
        return false;
    };
    if (entry.SegmentId != 1)
        return reject(0);
    if (!segmentOffset(Page(entry.PhysicalAddress.QuadPart), offset))
        return reject(1);
    // VidMm supplies the last segment address even when our MapAperture
    // packet has not run yet. Render must prepatch all nonzero segment IDs.
    // An even epoch is an unresolved hint only. Patch can replace it. Direct
    // execution requires the very next mapping, same identity and exact VA.
    if (!stage && !(image.epoch & 1)) {
        if (!a.space.attached || a.space.lost || !image.id || image.leased ||
            !image.pages || image.pages > segmentPages - offset / pageBytes ||
            image.epoch >= ~Fence(0) - 1)
            return reject(3);
        b.epoch = image.epoch;
        b.gpu = window + offset;
        InterlockedIncrement(&earlyPlacement);
        return true;
    }
    if (offset != image.first * pageBytes)
        return reject((image.epoch & 1) ? 2 : 3);
    if (!mappedAddress(a.space, image, gpu))
        return reject(4);
    b.epoch = image.epoch;
    b.gpu = gpu;
    return true;
}
// Keep the memory access itself in a separate translation unit. LLVM
// may hoist intrinsic memcpy out of the SEH scope on ARM64.
extern "C" void copyRenderData(void *, const void *, SIZE_T);
bool snapshot(void *dst, const void *p, SIZE_T bytes) {
    if (!p || !bytes)
        return false;
#ifndef ZORN_TEST_USER_MEMORY
    __try {
        if (ULONG_PTR(p) < MmUserProbeAddress)
            ProbeForRead(const_cast<void *>(p), bytes, 1);
        copyRenderData(dst, p, bytes);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
#else
    copyRenderData(dst, p, bytes);
#endif
    return true;
}
// Render is passive. Capture the command once; derive the patch list from the
// validated indices instead of trusting user-supplied offsets or addresses.
NTSTATUS invalidRender(volatile LONG &count) {
    InterlockedIncrement(&count);
    return STATUS_INVALID_PARAMETER;
}
static NTSTATUS buildDma(HANDLE ctx, DXGKARG_RENDER *r, U turns) {
    auto c = static_cast<Context *>(ctx);
    if (!c || !c->device || !r || !r->pDmaBuffer || !r->pDmaBufferPrivateData ||
        !r->pPatchLocationListOut || !r->pAllocationList || r->MultipassOffset ||
        r->CommandLength != sizeof(List))
        return invalidRender(renderAudit.arguments);
    auto s = scheduler(c->device->adapter);
    if (!s || s->failed || s->resetting)
        return STATUS_DEVICE_NOT_READY;
    if (r->DmaSize < sizeof(Marker) || r->DmaBufferPrivateDataSize < sizeof(Metadata))
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    auto m = static_cast<Metadata *>(r->pDmaBufferPrivateData);
    *m = {};
    m->turns = static_cast<unsigned char>(turns);
    auto &l = m->command;
    if (!snapshot(&l, r->pCommand, sizeof l))
        return invalidRender(renderAudit.command);
    const bool draw = packed(l);
    if (draw && (!s->encode || !c->namespaceId || c->system))
        return STATUS_NOT_SUPPORTED;
    if (!draw && !validBytes(l) && !validList(l, 8192, 8192))
        return invalidRender(renderAudit.list);
    if (l.resources > r->PatchLocationListOutSize)
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    if (l.resources != r->PatchLocationListInSize || !r->pPatchLocationListIn)
        return invalidRender(renderAudit.patchCount);
    D3DDDI_PATCHLOCATIONLIST input[limit];
    if (!snapshot(input, r->pPatchLocationListIn, l.resources * sizeof input[0]))
        return invalidRender(renderAudit.patchRead);
    auto &a = *c->device->adapter;
    const Header *headers[limit]{};
    Marker marker{l.magic, l.resources, {}};
    bool resident = true;
    Lock guard(a);
    if (a.space.lost)
        return STATUS_DEVICE_HARDWARE_ERROR;
    for (U i = 0; i < l.resources; i++) {
        U k = l.indices[i];
        if (k >= r->AllocationListSize)
            return invalidRender(renderAudit.allocation);
        const auto &in = input[i];
        if (in.AllocationIndex != k || in.AllocationOffset || in.SplitOffset ||
            in.PatchOffset != offsetof(List, indices) + 4 * i)
            return invalidRender(renderAudit.patch);
        auto &entry = r->pAllocationList[k];
        auto v = view(a, c->device, entry.hDeviceSpecificAllocation);
        if (!v || (!i && (v->readOnly || !entry.WriteOperation)))
            return STATUS_INVALID_HANDLE;
        auto &b = v->object->image;
        headers[i] = &v->object->header;
        if (bool(entry.WriteOperation) != (i == 0))
            return invalidRender(renderAudit.access);
        if (!draw && l.magic != byteCopy && headers[i]->flags == bufferData)
            return STATUS_NOT_SUPPORTED;
        for (U j = 0; j < i; j++)
            if (m->bindings[j].identity == b.id)
                return invalidRender(renderAudit.alias);
        m->bindings[i] = {v->object->handle, b.id, 0, 0};
        if (!entry.SegmentId) {
            resident = false;
        } else {
            if (!place(a, entry, *v->object, m->bindings[i], 0)) {
                InterlockedIncrement(&s->submissions.invalidLocation);
                return invalidRender(renderAudit.placement);
            }
            marker.address[i] = m->bindings[i].gpu;
        }
        // Emit every patch location even for a fully resident list. VidMm
        // can move a resource and ask for a second placement before Submit.
        D3DDDI_PATCHLOCATIONLIST out{};
        out.AllocationIndex = k;
        out.PatchOffset = offsetof(Marker, address) + 4 * i;
        r->pPatchLocationListOut[i] = out;
    }
    if (!draw && !validTransfers(l, headers, turns))
        return invalidRender(renderAudit.transfer);
    if (draw && !validateDraws(l, headers, s->scratch))
        return invalidRender(renderAudit.draw);
    if (!draw && l.magic != byteCopy) {
        const auto &dst = *headers[0];
        for (U j = 0; j < l.operations; ++j) {
            const auto &op = l.ops[j];
            if (op.kind == Kind::Fill && (op.to.w != dst.w || op.to.h != dst.h)) {
                if (dst.format == 28)
                    ++renderAudit.partialRGBA;
                else if (dst.format == 87)
                    ++renderAudit.partialBGRA;
                else
                    ++renderAudit.partialA8;
                break;
            }
        }
    }
    m->namespaceId = c->namespaceId;
    if (draw && !resolveShaders(*s, *m))
        return invalidRender(renderAudit.shaders);
    if (c->issued == ~Fence(0))
        return STATUS_DEVICE_NOT_READY;
    s->renderCalls++;
    s->drawCalls += draw;
    if (c->compositor && draw) {
        s->dwmBatches++;
        s->dwmReads += l.resources - 1;
    }
    m->serial = ++c->issued;
    for (U i = 0; i < m->modules; i++)
        s->shaders[m->keys[i] & shaderMask].lastRead = m->serial;
    m->context = ctx;
    if (resident) {
        m->prepared = prepatched;
        InterlockedIncrement(&s->submissions.resident);
    } else {
        InterlockedIncrement(&s->submissions.deferred);
    }
    RtlCopyMemory(r->pDmaBuffer, &marker, sizeof marker);
    r->pDmaBuffer = static_cast<UCHAR *>(r->pDmaBuffer) + sizeof(Marker);
    r->pDmaBufferPrivateData = m + 1;
    r->pPatchLocationListOut += l.resources;
    return STATUS_SUCCESS;
}
NTSTATUS APIENTRY render(HANDLE ctx, DXGKARG_RENDER *r) {
    return buildDma(ctx,r,0);
}
// K80 dxgkrnl!SubmitPresentMultiPlaneOverlays3 (0x2f1ca4, 0x2f2068,
// 0x2f229c, 0x2f27a0). This union member is a counted plane list.
// The OS owns it for this call only. No DMA submission or scan lease here.
// SetVidPnSourceAddressWithMultiPlaneOverlay2 validates the final objects,
// placement and geometry and acquires scan leases at the actual flip.
static NTSTATUS validateOverlayFlip(HANDLE ctx, const DXGKARG_PRESENT &p) {
    auto &m = mpoAudit;
    InterlockedIncrement(&m.calls);
    auto fail = [](volatile LONG &field, NTSTATUS status = STATUS_INVALID_PARAMETER) {
        InterlockedIncrement(&field);
        return status;
    };
    if ((p.Flags.Value != 0x1004 && p.Flags.Value != 0x100c) || p.pDmaBuffer ||
        p.MultipassOffset || p.PrivateDriverDataSize || p.NumSrcAllocations || p.NumDstAllocations)
        return fail(m.shape, STATUS_NOT_SUPPORTED);
    // Count and Z indices are independent. A delta can update just layer 5.
    static_assert(g266::maxLayers <= 32);
    const bool extended = mini::extendedReady;
    const U capacity = extended ? g266::maxLayers : 2;
    auto list = p.pPresentMultiPlaneOverlayInfo;
    if (!list || list->VidPnSourceId || !list->pPlaneList || !list->PlaneListCount ||
        list->PlaneListCount > capacity)
        return fail(m.list);
    U seen = 0, count = 0;
    DXGK_ALLOCATIONLIST entries[g266::maxLayers]{};
    for (U i = 0; i < list->PlaneListCount; ++i) {
        const auto &item = list->pPlaneList[i];
        if (item.LayerIndex >= capacity || (seen & (1u << item.LayerIndex)))
            return fail(m.entry);
        seen |= 1u << item.LayerIndex;
        if (!item.Enabled)
            continue;
        HANDLE token = item.hDeviceSpecificAllocation;
        if (!token)
            return fail(m.entry);
        for (U j = 0; j < count; ++j)
            if (entries[j].hDeviceSpecificAllocation == token)
                return fail(m.entry);
        auto &e = entries[count++];
        e.hDeviceSpecificAllocation = token;
        // The WDDM 2 physical path packs USHORT_MAX into five bits. It
        // deliberately skips VidMmGetPinnedAllocationInfo. Never map -1.
        if (item.SegmentId == DXGK_SEGMENT_ID_SYSTEMMEMORY && item.PhysicalAddress.QuadPart == -1) {
            InterlockedIncrement(&m.deferred);
            continue;
        }
        U offset = 0;
        if (item.SegmentId > 1 || (item.SegmentId == 1 &&
            !segmentOffset(Page(item.PhysicalAddress.QuadPart), offset)))
            return fail(m.placement);
        e.SegmentId = item.SegmentId;
        e.PhysicalAddress = item.PhysicalAddress;
    }
    // A disable-only delta has no allocation. Set resolves its untouched
    // layers under the display publication lock.
    if (!count && list->PlaneListCount != 1)
        return fail(m.entry);
    if (ctx) {
        auto c = static_cast<Context *>(ctx);
        auto s = c->device ? scheduler(c->device->adapter) : nullptr;
        if (!s || s->failed || s->resetting)
            return fail(m.owner, STATUS_DEVICE_NOT_READY);
        auto &a = *c->device->adapter;
        Lock guard(a);
        if (a.space.lost)
            return fail(m.owner, STATUS_DEVICE_HARDWARE_ERROR);
        Object *resolved[g266::maxLayers]{};
        for (U i = 0; i < count; ++i) {
            const auto &e = entries[i];
            auto opened = view(a, c->device, e.hDeviceSpecificAllocation);
            if (!opened)
                return fail(m.owner, STATUS_INVALID_HANDLE);
            // Different open handles can refer to the same underlying allocation.
            for (U j = 0; j < i; ++j)
                if (resolved[j] == opened->object)
                    return fail(m.owner, STATUS_INVALID_HANDLE);
            auto &obj = *opened->object;
            resolved[i] = &obj;
            const auto &h = obj.header;
            if (!validHeader(h) || (h.format != 87 && !(extended && (h.format == 28 || h.format == 103))) ||
                h.w > (extended ? 1920u : 1440u) || h.h > 3200 ||
                (h.flags && h.flags != primaryImage && h.flags != paddedImage) ||
                h.pitch < h.w * (h.format==103 ? 1u : 4u) || (h.pitch & 63) || h.pitch > 65535 ||
                !scanBacking(h,obj.image.pages) ||
                storageBytes(h) > Fence(obj.image.pages) * pageBytes || primary(*s, obj.image))
                return fail(m.surface);
            Binding checked{};
            if (e.SegmentId && !place(a, e, obj, checked, 1))
                return fail(m.placement);
        }
    } else {
        // The OS can omit hContext for MMIO flips. There is no open table
        // to follow here. The address DDI always checks the adapter handles.
        InterlockedIncrement(&m.noContext);
    }
    InterlockedIncrement(&m.accepted);
    return STATUS_SUCCESS;
}

// MMIO flips carry no draw and consume no DMA, patches, or private bytes.
// SubmitPresent uses slot 1 of the physical list. PrepareIndependentFlipToken
// uses a counted array starting at slot 0, with a different element stride.
// Neither call grants a scan lease. Only SetVidPnSourceAddress can do that.
static NTSTATUS validateFlip(HANDLE ctx, const DXGKARG_PRESENT &p) {
    if (p.pDmaBuffer || p.MultipassOffset || p.PrivateDriverDataSize ||
        p.NumDstAllocations || p.NumSrcAllocations > 1)
        return STATUS_NOT_SUPPORTED;
    DXGK_ALLOCATIONLIST source{};
    if (p.Flags.RedirectedFlip) {
        if (p.Flags.Value != 0x2000 || p.NumSrcAllocations != 1 || !p.pAllocationInfo)
            return STATUS_NOT_SUPPORTED;
        const auto &in = p.pAllocationInfo[0];
        if (in.PhysicalAdapterIndex || in.SegmentId > 1)
            return STATUS_INVALID_PARAMETER;
        source.hDeviceSpecificAllocation = in.hDeviceSpecificAllocation;
        source.PhysicalAddress = in.PhysicalAddress;
        source.SegmentId = in.SegmentId;
    } else {
        if ((p.Flags.Value != 4 && p.Flags.Value != 12) || !p.pAllocationList)
            return STATUS_NOT_SUPPORTED;
        if (p.pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].hDeviceSpecificAllocation)
            return STATUS_INVALID_PARAMETER;
        source = p.pAllocationList[DXGK_PRESENT_SOURCE_INDEX];
    }
    // DXGCONTEXT::SubmitPresent on WDDM 2 (K80 0x313fe0..0x314010)
    // deliberately writes USHORT_MAX and -1 instead of calling VidMm for
    // pinned placement. Five segment bits survive the physical-list pack.
    // Do not turn this exact pair into an address, even for a live open.
    const bool deferred = !p.Flags.RedirectedFlip &&
        source.SegmentId == DXGK_SEGMENT_ID_SYSTEMMEMORY && source.PhysicalAddress.QuadPart == -1;
    if (!source.hDeviceSpecificAllocation || source.WriteOperation ||
        (!deferred && source.SegmentId > 1))
        return STATUS_INVALID_PARAMETER;
    U offset{};
    if (source.SegmentId && !deferred &&
        !segmentOffset(Page(source.PhysicalAddress.QuadPart), offset))
        return STATUS_INVALID_PARAMETER;
    // The K80 OS can deliberately pass a null context for non-blits. Never
    // infer an owner or use the token as a pointer in that case. The address
    // callback separately validates the live object's identity and placement.
    if (!ctx)
        return STATUS_SUCCESS;
    auto c = static_cast<Context *>(ctx);
    auto s = c->device ? scheduler(c->device->adapter) : nullptr;
    if (!s || s->failed || s->resetting)
        return STATUS_DEVICE_NOT_READY;
    auto &a = *c->device->adapter;
    Lock guard(a);
    if (a.space.lost)
        return STATUS_DEVICE_HARDWARE_ERROR;
    auto opened = view(a, c->device, source.hDeviceSpecificAllocation);
    if (!opened)
        return STATUS_INVALID_HANDLE;
    auto &obj = *opened->object;
    auto &h = obj.header;
    // Only a redirected video queue can pass here with an NV12 surface.
    // An actual scanout still needs MPO validation and a pinned VIG layer.
    const bool video = p.Flags.RedirectedFlip && h.format == 103 &&
                       validHeader(h) && scanBacking(h, obj.image.pages);
    const bool panel = h.format == 87 && validHeader(h) && g266::outputSize(h.w,h.h) &&
                       h.pitch == g266::strideFor(h.w);
    if ((!panel && !video) || primary(*s, obj.image))
        return STATUS_INVALID_PARAMETER;
    Binding checked{};
    if (source.SegmentId && !deferred && !place(a, source, obj, checked, 1))
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}
// Physical present DMA. DXGK owns the three handles (slot 0 is reserved).
// Translate only in-bounds rectangular moves. Present flips use the
// independent MMIO source-address DDI and do not submit a second draw.
NTSTATUS APIENTRY present(HANDLE ctx, DXGKARG_PRESENT *p) {
    if (p && p->Flags.FlipWithMultiPlaneOverlay)
        return validateOverlayFlip(ctx, *p);
    if (p && (p->Flags.Flip || p->Flags.RedirectedFlip))
        return validateFlip(ctx, *p);
    if (!p || !p->pAllocationList || p->MultipassOffset || p->PrivateDriverDataSize ||
        (p->Flags.Value != 1 && p->Flags.Value != 2 && p->Flags.Value != 0x81) || (p->SubRectCnt && !p->pDstSubRects) ||
        p->SubRectCnt > maxEdits)
        return STATUS_NOT_SUPPORTED;
    const bool blt = p->Flags.Blt;
    // Only a Rotate Blt is in logical desktop coordinates. Snapshot once
    // here, so a later mode switch cannot redirect an already queued job.
    U turns=0;
    Scheduler *rotator=nullptr;
    if(p->Flags.Rotate){
        auto c=static_cast<Context *>(ctx);
        auto s=c && c->device ? scheduler(c->device->adapter) : nullptr;
        if(!s)return STATUS_INVALID_PARAMETER;
        rotator=s;
        InterlockedIncrement(&s->rotationLog.requested);
        turns=U(InterlockedCompareExchange(&s->orientation,0,0));
        if(turns>3)return STATUS_INVALID_PARAMETER;
    }
    auto valid = [turns](const RECT &r) {
        return r.left >= 0 && r.top >= 0 && r.left < r.right && r.top < r.bottom &&
               r.right <= ((turns&1)?3200:1440) && r.bottom <= ((turns&1)?1440:3200);
    };
    const auto &dst = p->DstRect;
    const auto &src = p->SrcRect;
    if (!valid(dst) || (blt && (!valid(src) || dst.right - dst.left != src.right - src.left ||
                                dst.bottom - dst.top != src.bottom - src.top)))
        return STATUS_NOT_SUPPORTED;
    List l{};
    l.magic = api;
    l.resources = blt ? 2 : 1;
    l.operations = p->SubRectCnt ? p->SubRectCnt : 1;
    l.indices[0] = DXGK_PRESENT_DESTINATION_INDEX;
    l.indices[1] = DXGK_PRESENT_SOURCE_INDEX;
    for (U k = 0; k < l.operations; k++) {
        auto &r = p->SubRectCnt ? p->pDstSubRects[k] : dst;
        if (!valid(r) || r.left < dst.left || r.top < dst.top || r.right > dst.right ||
            r.bottom > dst.bottom)
            return STATUS_INVALID_PARAMETER;
        auto &op = l.ops[k];
        op.to = {U(r.left), U(r.top), U(r.right - r.left), U(r.bottom - r.top)};
        if (blt) {
            op.kind = Kind::Copy;
            op.src = layer;
            op.sx = U(src.left + r.left - dst.left);
            op.sy = U(src.top + r.top - dst.top);
        } else {
            op.kind = Kind::Fill;
            op.rgba = (p->Color & 0xff00ff00) | ((p->Color & 255) << 16) | ((p->Color >> 16) & 255);
        }
    }
    D3DDDI_PATCHLOCATIONLIST patches[2]{};
    for (U k = 0; k < l.resources; k++) {
        patches[k].AllocationIndex = l.indices[k];
        patches[k].PatchOffset = offsetof(List, indices) + 4 * k;
    }
    DXGKARG_RENDER r{};
    r.pCommand = &l;
    r.CommandLength = sizeof l;
    r.pDmaBuffer = p->pDmaBuffer;
    r.DmaSize = p->DmaSize;
    r.pDmaBufferPrivateData = p->pDmaBufferPrivateData;
    r.DmaBufferPrivateDataSize = p->DmaBufferPrivateDataSize;
    r.pAllocationList = p->pAllocationList;
    r.AllocationListSize = DXGK_PRESENT_MAX_INDEX + 1;
    r.pPatchLocationListIn = patches;
    r.PatchLocationListInSize = l.resources;
    r.pPatchLocationListOut = p->pPatchLocationListOut;
    r.PatchLocationListOutSize = p->PatchLocationListOutSize;
    auto rc = buildDma(ctx, &r, turns);
    if(rotator){
        if(NT_SUCCESS(rc))InterlockedIncrement(&rotator->rotationLog.submitted);
        else InterlockedIncrement(&rotator->rotationLog.refused);
    }
    if (NT_SUCCESS(rc)) {
        static_cast<Metadata *>(p->pDmaBufferPrivateData)->present = true;
        p->pDmaBuffer = r.pDmaBuffer;
        p->pDmaBufferPrivateData = r.pDmaBufferPrivateData;
        p->pPatchLocationListOut = r.pPatchLocationListOut;
    }
    return rc;
}
template <typename T> Metadata *region(const T &r) {
    auto first = r.DmaBufferPrivateDataSubmissionStartOffset;
    auto off = r.DmaBufferSubmissionStartOffset;
    if (!r.pDmaBufferPrivateData || first % alignof(Metadata) || off % 4 ||
        r.DmaBufferPrivateDataSubmissionEndOffset > r.DmaBufferPrivateDataSize ||
        r.DmaBufferPrivateDataSubmissionEndOffset < first ||
        r.DmaBufferPrivateDataSubmissionEndOffset - first != sizeof(Metadata) ||
        r.DmaBufferSubmissionEndOffset > r.DmaBufferSize || r.DmaBufferSubmissionEndOffset < off ||
        r.DmaBufferSubmissionEndOffset - off != sizeof(Marker))
        return nullptr;
    return reinterpret_cast<Metadata *>(static_cast<UCHAR *>(r.pDmaBufferPrivateData) + first);
}
// Present is a scheduling flag, not an allocation capability. The system
// can schedule a kernel-built present blit as ordinary DMA. Only Present()
// sets m.present after validating and copying the rectangles. Do not infer
// the origin from the patch list or accept a render packet as a present.
static bool ordinaryBlt(const Metadata &m, const DXGKARG_PATCH &r) {
    const auto &l = m.command;
    if (!m.present || r.Flags.Value || r.AllocationListSize != DXGK_PRESENT_MAX_INDEX + 1 ||
        l.magic != api || l.resources != 2 || !l.operations || l.operations > maxEdits ||
        l.indices[0] != DXGK_PRESENT_DESTINATION_INDEX ||
        l.indices[1] != DXGK_PRESENT_SOURCE_INDEX)
        return false;
    for (U i = 0; i < l.operations; ++i)
        if (l.ops[i].kind != Kind::Copy || l.ops[i].src != layer)
            return false;
    return true;
}
// Physical segment model. Resolve the current VidMm placement, not a VA
// remembered at Render. A later eviction invalidates the captured epoch.
NTSTATUS APIENTRY patch(HANDLE adapter, const DXGKARG_PATCH *r) {
    auto a = static_cast<Adapter *>(adapter);
    auto s = scheduler(a);
    if (!s || !r || s->failed || s->resetting || (r->Flags.Value & ~6u) || r->EngineOrdinal || !r->pDmaBuffer ||
        !r->pAllocationList || !r->pPatchLocationList)
        return STATUS_NOT_SUPPORTED;
    auto m = region(*r);
    if (!m)
        return STATUS_INVALID_PARAMETER;
    // The new location list supersedes the entire pre-patch, even on failure.
    m->prepared = 0;
    m->patchedBlt = false;
    const bool asDma = ordinaryBlt(*m, *r);
    if (m->present != bool(r->Flags.Present || r->Flags.RedirectedPresent) && !asDma)
        return STATUS_INVALID_PARAMETER;
    const auto &l = m->command;
    auto start = r->PatchLocationListSubmissionStart;
    if ((l.magic != api && !validBytes(l) && !packed(l)) || l.resources > limit || !l.resources ||
        r->hContext != m->context || !m->context || start > r->PatchLocationListSize ||
        r->PatchLocationListSubmissionLength != l.resources ||
        l.resources > r->PatchLocationListSize - start)
        return STATUS_INVALID_PARAMETER;
    auto c = static_cast<Context *>(m->context);
    if (!c->device || c->device->adapter != a || c->namespaceId != m->namespaceId)
        return STATUS_INVALID_HANDLE;
    Marker marker{l.magic, l.resources, {}};
    Lock guard(*a);
    for (U i = 0; i < l.resources; i++) {
        auto &loc = r->pPatchLocationList[start + i];
        U k = loc.AllocationIndex;
        if (k != l.indices[i] || k >= r->AllocationListSize || loc.AllocationOffset ||
            loc.PatchOffset !=
                r->DmaBufferSubmissionStartOffset + offsetof(Marker, address) + 4 * i)
            return STATUS_INVALID_PARAMETER;
        auto &entry = r->pAllocationList[k];
        auto &b = m->bindings[i];
        auto obj = resolve(*a, b);
        auto v = view(*a, c->device, entry.hDeviceSpecificAllocation);
        if (!obj || !v || v->object != obj || bool(entry.WriteOperation) != (i == 0) ||
            (!i && (v->readOnly || !entry.WriteOperation)))
            return STATUS_INVALID_HANDLE;
        const bool early = b.gpu && !(b.epoch & 1);
        if (!place(*a, entry, *obj, b, 2)) {
            InterlockedIncrement(&s->submissions.invalidLocation);
            return STATUS_INVALID_PARAMETER;
        }
        if (early)
            InterlockedIncrement(&correctedPlacement);
        marker.address[i] = b.gpu;
    }
    RtlCopyMemory(static_cast<UCHAR *>(r->pDmaBuffer) + r->DmaBufferSubmissionStartOffset, &marker,
                  sizeof marker);
    m->fence = r->SubmissionFenceId;
    m->patchedBlt = asDma;
    m->prepared = seal;
    InterlockedIncrement(&s->submissions.patched);
    return STATUS_SUCCESS;
}
// Dispatch level: no allocation, fast mutex, waits or user pointers.
// Fixed nonpaged slots; a single node has an ordered submission stream.
NTSTATUS APIENTRY submitCommand(HANDLE adapter, const DXGKARG_SUBMITCOMMAND *r) {
    auto s = scheduler(static_cast<Adapter *>(adapter));
    if (!s || !r || s->failed || s->resetting || (r->Flags.Value & ~0x86u) || r->NodeOrdinal || r->EngineOrdinal)
        return STATUS_NOT_SUPPORTED;
    auto m = region(*r);
    // Resubmissions may be repatched or may keep the original validated
    // private data. A failed Patch clears prepared and invalidates both.
    const bool replay = r->Flags.Resubmission;
    const bool reused = replay && m && m->prepared == accepted;
    const bool direct = m && m->prepared == prepatched;
    // A flagless blit must have passed explicit Patch for this same fence.
    const bool asDma = m && (reused || m->prepared == seal) && m->patchedBlt && !(r->Flags.Value & 6u);
    if (!m || (m->present != bool(r->Flags.Present || r->Flags.RedirectedPresent) && !asDma) ||
        m->context != r->hContext ||
        (!direct && !reused && (m->prepared != seal || m->fence != r->SubmissionFenceId))) {
        InterlockedIncrement(&s->submissions.invalidSubmit);
        return STATUS_INVALID_PARAMETER;
    }
    auto c = static_cast<Context *>(m->context);
    if (!c || !c->device || c->device->adapter != adapter || c->namespaceId != m->namespaceId)
        return STATUS_INVALID_HANDLE;
    auto status = STATUS_DEVICE_BUSY;
    {
        // Nonpageable. No callback, adapter mutex, wait or allocation under this lock.
        Scheduler::Tickets guard(*s);
        // The reset DDI may have closed admission while we waited for tickets.
        if (s->failed)
            return STATUS_DEVICE_HARDWARE_ERROR;
        if (stopGate266.closing || s->resetting) {
            InterlockedIncrement(&stopGate266.rejected);
            return STATUS_DEVICE_NOT_READY;
        }
        InterlockedExchange(&s->entering, 1);
        // A repatched copy can have a new WDDM fence but an identical
        // render serial. The producer publishes the immutable ticket under
        // this lock. Ignore mutable context pointers during worker retirement.
        bool duplicate=false;
        if(c->queued)for(const auto &active:s->jobs){
            if(active.state && active.meta.namespaceId==m->namespaceId &&
               active.meta.serial==m->serial){duplicate=true;break;}
        }
        if (duplicate || !c->admit(m->namespaceId,m->serial,replay)) {
            InterlockedIncrement(&s->boundary.rejected);
            InterlockedExchange(&s->entering, 0);
            return STATUS_INVALID_PARAMETER;
        }
        const U ticket=c->find(m->serial);
        if(ticket<c->parkedCount && !g273::replay(c->done[ticket],c->partial[ticket],
                m->command.resources?m->bindings[0].identity:0,m->command.operations)){
            InterlockedIncrement(&s->boundary.rejected);
            InterlockedExchange(&s->entering,0);
            return STATUS_INVALID_PARAMETER;
        }
        auto &job = s->jobs[U(s->tail)];
        if (!InterlockedCompareExchange(&job.state, 1, 0)) {
            if (!retainShaders(*s, *m)) {
                InterlockedExchange(&job.state, 0);
                InterlockedExchange(&s->entering, 0);
                return STATUS_INVALID_HANDLE;
            }
            job.meta = *m;
            job.meta.fence = r->SubmissionFenceId;
            if (direct) {
                InterlockedIncrement(&s->submissions.direct);
                if (m->present)
                    InterlockedIncrement(&s->submissions.directPresent);
            } else {
                InterlockedIncrement(&s->submissions.afterPatch);
            }
            InterlockedIncrement(&s->submissions.queued);
            InterlockedIncrement(&c->queued);
            job.signal = 0;
            job.skip = ticket<c->parkedCount ? c->done[ticket] : 0;
            job.cut = 0;
            if (ticket < c->parkedCount) {
                c->reissued |= 1u << ticket;
                InterlockedIncrement(&s->boundary.resumed);
            }
            m->prepared = accepted;
            InterlockedIncrement(&s->outstanding);
            s->tail = LONG((U(s->tail) + 1) % capacity);
            InterlockedExchange(&job.state, 2);
            status = STATUS_SUCCESS;
        }
        InterlockedExchange(&s->entering, 0);
    }
    if (status == STATUS_SUCCESS)
        s->wake(s->owner);
    return status;
}
NTSTATUS APIENTRY queryFence(HANDLE adapter, DXGKARG_QUERYCURRENTFENCE *r) {
    auto s = scheduler(static_cast<Adapter *>(adapter));
    if (!s || !r || r->NodeOrdinal || r->EngineOrdinal)
        return STATUS_INVALID_PARAMETER;
    r->CurrentFence = U(InterlockedCompareExchange(&s->completed, 0, 0));
    return STATUS_SUCCESS;
}
struct Interrupt {
    WindowsCallbacks *cb;
    U id;
    bool success, vertical;
    volatile LONG *failed;
};
BOOLEAN NTAPI deliver(void *ctx) {
    auto &v = *static_cast<Interrupt *>(ctx);
    // Recheck after DxgkCbSynchronizeExecution acquired the interrupt lock.
    // Only a successful DMA completion is gated. Faults must still get out.
    if (v.failed && *v.failed)
        return FALSE;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA data{};
    if (v.vertical) {
        data.InterruptType = DXGK_INTERRUPT_CRTC_VSYNC;
        data.CrtcVsync.VidPnTargetId = 0;
        data.CrtcVsync.PhysicalAddress.QuadPart = v.id;
    } else if (v.success) {
        data.InterruptType = DXGK_INTERRUPT_DMA_COMPLETED;
        data.DmaCompleted.SubmissionFenceId = v.id;
    } else {
        // WDDM 2. No proven faulting GPU packet. Do not implicitly retire
        // the submitted fence, including when a replay fails before WPTR.
        data.InterruptType = DXGK_INTERRUPT_DMA_PAGE_FAULTED;
        auto &f=data.DmaPageFaulted;
        f.PageFaultFlags=DXGK_PAGE_FAULT_FLAGS(DXGK_PAGE_FAULT_FENCE_INVALID |
                                               DXGK_PAGE_FAULT_ADAPTER_RESET_REQUIRED);
        f.FaultedPrimitiveAPISequenceNumber=~UINT64(0); // DXGK_PRIMITIVE_API_SEQUENCE_NUMBER_UNKNOWN
        f.FaultedPipelineStage=DXGK_RENDER_PIPELINE_STAGE_UNKNOWN;
        f.FaultedBindTableEntry=~UINT(0); // DXGK_BIND_TABLE_ENTRY_UNKNOWN
        f.FaultErrorCode.IsDeviceSpecificCode=1;
        f.FaultErrorCode.DeviceSpecificCode=0x273;
    }
    v.cb->interrupt(v.cb->handle, &data);
    v.cb->dpc(v.cb->handle);
    return TRUE;
}
} // namespace
static bool sendInterrupt(void *owner, U id, bool success, bool vertical,
                          volatile LONG *failed = nullptr) {
    auto cb = static_cast<WindowsCallbacks *>(owner);
    if (!cb || !cb->sync || !cb->interrupt || !cb->dpc)
        return false;
    Interrupt i{cb, id, success, vertical, failed};
    BOOLEAN ran = FALSE;
    return NT_SUCCESS(cb->sync(cb->handle, deliver, &i, 0, &ran)) && ran;
}
bool notifyWindows(void *owner, U id, bool success) {
    return sendInterrupt(owner, id, success, false);
}
bool notifyCompletion(WindowsCallbacks &cb, U id, volatile LONG &failed) {
    return sendInterrupt(&cb, id, true, false, &failed);
}
bool notifyVertical(void *owner, U offset) {
    return sendInterrupt(owner, offset, true, true);
}
void registerPath(DRIVER_INITIALIZATION_DATA &ddi) {
    registerContexts(ddi);
    ddi.DxgkDdiControlInterrupt = controlInterrupt;
    ddi.DxgkDdiSetVidPnSourceAddress = setSource;
    ddi.DxgkDdiRender = render;
    ddi.DxgkDdiPresent = present;
    ddi.DxgkDdiPatch = patch;
    ddi.DxgkDdiSubmitCommand = submitCommand;
    ddi.DxgkDdiQueryCurrentFence = queryFence;
}
} // namespace zorn::desktop
