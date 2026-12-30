#include "adapter.h"
namespace zorn::desktop::mini {
namespace {
template <class T> T *output(const DXGKARG_QUERYADAPTERINFO &r) {
    if (!r.pOutputData || r.OutputDataSize < sizeof(T))
        return nullptr;
    return static_cast<T *>(r.pOutputData);
}
NTSTATUS answer(HANDLE h, const DXGKARG_QUERYADAPTERINFO &r) {
    switch (r.Type) {
    case DXGKQAITYPE_UMDRIVERPRIVATE: {
        auto p = output<broker::Identity>(r);
        if (!p)
            return STATUS_BUFFER_TOO_SMALL;
        *p = broker::identity;
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_DRIVERCAPS: {
        auto p = output<DXGK_DRIVERCAPS>(r);
        if (!p)
            return STATUS_BUFFER_TOO_SMALL;
        *p = {};
        p->HighestAcceptableAddress.QuadPart = 0xaffffffffull;
        p->MaxAllocationListSlotId = limit - 1;
        p->ApertureSegmentCommitLimit = clientPages * pageBytes;
        p->MaxQueuedFlipOnVSync = 1;
        p->FlipCaps.FlipOnVSyncMmIo = 1;
        p->FlipCaps.FlipIndependent = 1;
        p->SupportDirectFlip = TRUE;
        if (mixerReady) {
            InterlockedIncrement(&mixerReports);
            p->SupportMultiPlaneOverlay = TRUE;
            p->MaxOverlayPlanes = extendedReady ? 8 : 2;
        }
        p->SchedulingCaps.MultiEngineAware = 1;
        p->SchedulingCaps.VSyncPowerSaveAware = 1;
        p->PresentationCaps.NoScreenToScreenBlt = 1;
        p->PresentationCaps.NoOverlapScreenBlt = 1;
        p->PresentationCaps.NoCacheCoherentApertureMemory = 1;
        p->GpuEngineTopology.NbAsymetricProcessingNodes = 1;
        p->SupportNonVGA = TRUE;
        p->SupportSmoothRotation = TRUE;
        p->WDDMVersion = DXGKDDI_WDDMv2;
        p->PreemptionCaps.GraphicsPreemptionGranularity =
            D3DKMDT_GRAPHICS_PREEMPTION_DMA_BUFFER_BOUNDARY;
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_QUERYSEGMENT4: {
        auto p = output<DXGK_QUERYSEGMENTOUT4>(r);
        if (!p)
            return STATUS_BUFFER_TOO_SMALL;
        if (r.InputDataSize >= sizeof(DXGK_QUERYSEGMENTIN4) && r.pInputData &&
            static_cast<DXGK_QUERYSEGMENTIN4 *>(r.pInputData)->PhysicalAdapterIndex)
            return STATUS_INVALID_PARAMETER;
        if (p->pSegmentDescriptor) {
            if (p->NbSegment < 1 || p->SegmentDescriptorStride < sizeof(DXGK_SEGMENTDESCRIPTOR4))
                return STATUS_BUFFER_TOO_SMALL;
            auto &d = *reinterpret_cast<DXGK_SEGMENTDESCRIPTOR4 *>(p->pSegmentDescriptor);
            segment(d);
            // VidMm counts only DirectFlip segments. This aperture is pinned
            // for scanout by the same page ownership path as the primary.
            d.Flags.DirectFlip = 1;
            d.Size = d.CommitLimit = clientPages * pageBytes;
        }
        p->NbSegment = 1;
        p->PagingBufferSegmentId = 0;
        p->PagingBufferSize = pageBytes;
        p->PagingBufferPrivateDataSize = sizeof(Metadata);
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_PHYSICALADAPTERCAPS: {
        using Input = DXGK_QUERYPHYSICALADAPTERCAPSIN;
        if (!r.pInputData || r.InputDataSize < sizeof(Input) ||
            static_cast<const Input *>(r.pInputData)->PhysicalAdapterIndex)
            return STATUS_INVALID_PARAMETER;
        // dxgkrnl asks for 20 bytes. The final four bytes of the WDK
        // structure are ARM64 tail padding, not part of the 2.0 reply.
        using Caps = DXGK_PHYSICALADAPTERCAPS;
        constexpr U bytes = __builtin_offsetof(Caps, Flags) + sizeof(Caps::Flags);
        static_assert(bytes == 20 && sizeof(Caps) == 24);
        if (!r.pOutputData || r.OutputDataSize < bytes)
            return STATUS_BUFFER_TOO_SMALL;
        Caps caps;
        RtlZeroMemory(&caps, sizeof caps);
        caps.NumExecutionNodes = 1;
        // The input h belongs to the miniport (AddDevice). VidMm uses
        // the port driver's handle (StartDevice) to look up the PnP key.
        const auto device = node(h).os.DeviceHandle;
        if (!device)
            return STATUS_DEVICE_NOT_READY;
        caps.DxgkPhysicalAdapterHandle = device;
        RtlCopyMemory(r.pOutputData, &caps, r.OutputDataSize < sizeof caps ? bytes : sizeof caps);
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION:
    case DXGKQAITYPE_64BITONLYCAPS: {
        static_assert(sizeof(DXGK_DISPLAY_DRIVERCAPS_EXTENSION) == sizeof(U));
        auto p = output<U>(r);
        if (!p)
            return STATUS_BUFFER_TOO_SMALL;
        *p = 0;
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_HISTORYBUFFERPRECISION: {
        if (!r.pInputData || r.InputDataSize < sizeof(U) ||
            *static_cast<const U *>(r.pInputData))
            return STATUS_INVALID_PARAMETER;
        auto p = output<DXGKARG_HISTORYBUFFERPRECISION>(r);
        if (!p)
            return STATUS_BUFFER_TOO_SMALL;
        p->PrecisionBits = 64;
        return STATUS_SUCCESS;
    }
    default:
        return STATUS_NOT_SUPPORTED;
    }
}
NTSTATUS APIENTRY query(HANDLE h, const DXGKARG_QUERYADAPTERINFO *arg) {
    if (!h || !arg)
        return STATUS_INVALID_PARAMETER;
    auto &n = node(h);
    U index = U(InterlockedIncrement(reinterpret_cast<volatile LONG *>(&n.trace.queries))) - 1;
    auto rc = answer(h, *arg);
    if (index < RTL_NUMBER_OF(n.startup.query))
        n.startup.query[index] = {U(arg->Type), arg->InputDataSize, arg->OutputDataSize, U(rc)};
    return rc;
}
// The OS can ask for this during a hang or bug check. Only sample resident
// counters. Do not wait, touch registers or try to write the registry here.
NTSTATUS APIENTRY debugInfo(HANDLE h, const DXGKARG_COLLECTDBGINFO *arg) {
    if (!h || !arg || (!arg->pBuffer && arg->BufferSize))
        return STATUS_INVALID_PARAMETER;
    const auto &n = node(h);
    struct Report {
        U tag, reason;
        Trace trace;
        Startup startup;
    };
    if (arg->BufferSize < 2 * sizeof(U))
        return STATUS_BUFFER_TOO_SMALL;
    const Report report{0x3338315a, arg->Reason, n.trace, n.startup};
    RtlCopyMemory(arg->pBuffer, &report,
                  arg->BufferSize < sizeof report ? arg->BufferSize : sizeof report);
// Append to the old Z183 report only when the whole extension fits.
// The passive checkpoint owns publication. No MMIO, OS calls, pointers,
// mutexes or new waits in the timeout path. No fabricated fence values.
    static_assert(sizeof(Report)==488);
    constexpr U oldBytes=sizeof(Report);
    auto dst=static_cast<UCHAR*>(arg->pBuffer);
    using Flight=g267::FlightLog::Record;
    if(arg->BufferSize>=oldBytes+sizeof(Flight)){
        Flight f{};
        if(n.history267.collect(arg->Reason,&f,sizeof f))
            RtlCopyMemory(dst+oldBytes,&f,sizeof f);
        else
            RtlZeroMemory(dst+oldBytes,sizeof f);
    }
    // Scalar snapshot, not an atomic transaction with the ring above.
    constexpr U at=oldBytes+sizeof(Flight);
    if(arg->BufferSize>=at+64){
        const auto &d=n.display;
        const auto &s=n.scheduler;
        const auto &t=n.timeout267.log;
        const U words[16]={
            0x3537325a,64,U(t.phase),U(t.reason),U(t.requests),U(t.restarted),
            U(n.adapter.space.lost)|(faultSite275<<16),U(n.adapter.space.withdrawn),
            U(s.failed),U(s.resetting),U(d.request),U(d.started),
            U(!!d.pendingId),U(d.rejected),U(d.resumed),U(d.replaced)
        };
        RtlCopyMemory(dst+at,words,sizeof words);
    }
    return STATUS_SUCCESS;
}
NTSTATUS APIENTRY metadata(HANDLE, UINT ordinal, DXGKARG_GETNODEMETADATA *m) {
    if (!m || ordinal)
        return STATUS_INVALID_PARAMETER;
    *m = {};
    m->EngineType = DXGK_ENGINE_TYPE_3D;
    constexpr WCHAR label[] = L"Adreno 750 3D";
    RtlCopyMemory(m->FriendlyName, label, sizeof label);
    return STATUS_SUCCESS;
}
NTSTATUS APIENTRY standard(HANDLE h, DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA *p) {
    if (!h || !p)
        return STATUS_INVALID_PARAMETER;
    node(h).trace.resourceQueries++;
    if (!p->pAllocationPrivateDriverData && !p->pResourcePrivateDriverData) {
        p->AllocationPrivateDriverDataSize = p->ResourcePrivateDriverDataSize = sizeof(Header);
        return STATUS_SUCCESS;
    }
    if (!p->pAllocationPrivateDriverData || !p->pResourcePrivateDriverData ||
        p->AllocationPrivateDriverDataSize < sizeof(Header) ||
        p->ResourcePrivateDriverDataSize < sizeof(Header))
        return STATUS_BUFFER_TOO_SMALL;
    Header v{resourceMagic};
    v.format = 87;
    auto set = [&](U w, U h, D3DDDIFORMAT format) {
        if (!w || !h || w > 8192 || h > 8192 ||
            (format != D3DDDIFMT_A8R8G8B8 && format != D3DDDIFMT_X8R8G8B8))
            return false;
        v.w = w;
        v.h = h;
        v.pitch = (4 * w + 63) & ~63u;
        v.flags = w % 16 ? paddedImage : 0;
        return Fence(v.pitch) * h <= wd::maxStorage;
    };
    if (!p->pCreateSharedPrimarySurfaceData)
        return STATUS_INVALID_PARAMETER;
    switch (p->StandardAllocationType) {
    case D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE: {
        auto &t = *p->pCreateSharedPrimarySurfaceData;
        if (t.VidPnSourceId || !g266::outputSize(t.Width,t.Height) ||
            !set(t.Width, t.Height, t.Format))
            return STATUS_NOT_SUPPORTED;
        v.flags = primaryImage;
        if(t.Width==1440 && t.Height==3200)v.stride=1;
        v.refreshN = t.RefreshRate.Numerator;
        v.refreshD = t.RefreshRate.Denominator;
        break;
    }
    case D3DKMDT_STANDARDALLOCATION_SHADOWSURFACE: {
        auto &t = *p->pCreateShadowSurfaceData;
        if (!set(t.Width, t.Height, t.Format))
            return STATUS_NOT_SUPPORTED;
        t.Pitch = v.pitch;
        break;
    }
    case D3DKMDT_STANDARDALLOCATION_STAGINGSURFACE: {
        auto &t = *p->pCreateStagingSurfaceData;
        if (!set(t.Width, t.Height, D3DDDIFMT_A8R8G8B8))
            return STATUS_NOT_SUPPORTED;
        t.Pitch = v.pitch;
        break;
    }
    case D3DKMDT_STANDARDALLOCATION_GDISURFACE: {
        auto &t = *p->pCreateGdiSurfaceData;
        if (!set(t.Width, t.Height, t.Format))
            return STATUS_NOT_SUPPORTED;
        t.Pitch = v.pitch;
        break;
    }
    default:
        return STATUS_NOT_SUPPORTED;
    }
    if (!validHeader(v))
        return STATUS_INVALID_PARAMETER;
    RtlCopyMemory(p->pAllocationPrivateDriverData, &v, sizeof v);
    RtlCopyMemory(p->pResourcePrivateDriverData, &v, sizeof v);
    return STATUS_SUCCESS;
}
} // namespace
void registerCaps(DRIVER_INITIALIZATION_DATA &d) {
    d.DxgkDdiCollectDbgInfo = debugInfo;
    d.DxgkDdiGetStandardAllocationDriverData = standard;
    d.DxgkDdiQueryAdapterInfo = query;
    d.DxgkDdiGetNodeMetadata = metadata;
}
} // namespace zorn::desktop::mini
