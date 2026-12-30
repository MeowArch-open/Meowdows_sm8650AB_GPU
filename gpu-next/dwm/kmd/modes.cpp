#include "adapter.h"
// Panel output remains native. Smaller sources are scaled into the
// inactive private scan buffer by the Adreno R2D engine.
namespace zorn::desktop::mini {
namespace {
using V = D3DKMDT_HVIDPN;
using Path = D3DKMDT_VIDPN_PRESENT_PATH;
using Src = D3DKMDT_VIDPN_SOURCE_MODE;
using Dst = D3DKMDT_VIDPN_TARGET_MODE;
void timing(D3DKMDT_VIDEO_SIGNAL_INFO &out, U hz) {
    out = {};
    out.VideoStandard = D3DKMDT_VSS_OTHER;
    out.TotalSize = out.ActiveSize = {width, height};
    out.VSyncFreq = {hz, 1};
    out.HSyncFreq = {hz * height, 1};
    out.PixelRate = hz * height * width;
    out.ScanLineOrdering = D3DDDI_VSSLO_PROGRESSIVE;
}
bool supported(const Src &mode) {
    auto &g = mode.Format.Graphics;
    U w=g.PrimSurfSize.cx,h=g.PrimSurfSize.cy;
    return mode.Type == D3DKMDT_RMT_GRAPHICS && g266::outputSize(w,h) &&
           g.Stride == g266::strideFor(w) && g.VisibleRegionSize.cx == w &&
           g.VisibleRegionSize.cy == h &&
           (g.PixelFormat == D3DDDIFMT_A8R8G8B8 || g.PixelFormat == D3DDDIFMT_X8R8G8B8) &&
           g.PixelValueAccessMode == D3DKMDT_PVAM_DIRECT;
}
bool supported(const Dst &mode, U hz) {
    auto &v = mode.VideoSignalInfo;
    return v.ActiveSize.cx == width && v.ActiveSize.cy == height && v.VSyncFreq.Denominator &&
           v.VSyncFreq.Numerator == Fence(hz) * v.VSyncFreq.Denominator;
}
// The primary path is portrait-first. Offset rotations belong to secondary
// clone targets. DWM normally supplies an already oriented primary.
bool angle(D3DKMDT_VIDPN_PRESENT_PATH_ROTATION r) {
    return r>=D3DKMDT_VPPR_IDENTITY && r<=D3DKMDT_VPPR_ROTATE270;
}
void setAngle(Node &n, const Path &p) {
    auto r=p.ContentTransformation.Rotation;
    if(angle(r)){
        InterlockedExchange(&n.scheduler.orientation,LONG(r)-1);
        InterlockedIncrement(&n.scheduler.rotationLog.selected[U(r)-1]);
    }
}
bool route(const Path &p) {
    auto &t = p.ContentTransformation;
    return !p.VidPnSourceId && !p.VidPnTargetId &&
           (angle(t.Rotation) || t.Rotation == D3DKMDT_VPPR_NOTSPECIFIED ||
            t.Rotation == D3DKMDT_VPPR_UNINITIALIZED || t.Rotation == D3DKMDT_VPPR_UNPINNED) &&
           (t.Scaling == D3DKMDT_VPPS_STRETCHED || t.Scaling == D3DKMDT_VPPS_IDENTITY || t.Scaling == D3DKMDT_VPPS_NOTSPECIFIED ||
            t.Scaling == D3DKMDT_VPPS_UNINITIALIZED || t.Scaling == D3DKMDT_VPPS_UNPINNED);
}
template <class Mode, class Key, class API, class F> NTSTATUS add(Key key, const API *api, F fill) {
    Mode *mode = nullptr;
    NTSTATUS rc = api->pfnCreateNewModeInfo(key, &mode);
    if (!NT_SUCCESS(rc))
        return rc;
    fill(*mode);
    rc = api->pfnAddMode(key, mode);
    if (!NT_SUCCESS(rc))
        api->pfnReleaseModeInfo(key, mode);
    return rc == STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET ? STATUS_SUCCESS : rc;
}
template <class Key, class API, class Mode, class Get, class Drop, class Create, class Assign,
          class Valid, class Fill>
NTSTATUS modes(V v, bool pivot, bool commit, Get get, Drop drop, Create create, Assign assign,
               Valid valid, Fill fill) {
    Key key{};
    const API *api = nullptr;
    auto rc = get(v, 0, &key, &api);
    if (!NT_SUCCESS(rc))
        return rc;
    const Mode *pinned = nullptr;
    rc = api->pfnAcquirePinnedModeInfo(key, &pinned);
    if (pinned) {
        if (!valid(*pinned))
            rc = STATUS_GRAPHICS_INVALID_VIDPN;
        api->pfnReleaseModeInfo(key, pinned);
    }
    auto release = drop(v, key);
    if (!NT_SUCCESS(rc))
        return rc;
    if (!NT_SUCCESS(release))
        return release;
    if (pinned)
        return STATUS_SUCCESS;
    if (commit)
        return STATUS_GRAPHICS_INVALID_VIDPN;
    if (pivot)
        return STATUS_SUCCESS;
    rc = create(v, 0, &key, &api);
    if (!NT_SUCCESS(rc))
        return rc;
    rc = fill(key, api);
    if (NT_SUCCESS(rc))
        rc = assign(v, 0, key);
    if (!NT_SUCCESS(rc))
        drop(v, key);
    return rc;
}
NTSTATUS inspect(Node &n, V v, const DXGKARG_ENUMVIDPNCOFUNCMODALITY *r, bool commit) {
    if (!v)
        return STATUS_INVALID_PARAMETER;
    const DXGK_VIDPN_INTERFACE *i = nullptr;
    auto rc = n.os.DxgkCbQueryVidPnInterface(v, DXGK_VIDPN_INTERFACE_VERSION_V1, &i);
    if (!NT_SUCCESS(rc))
        return rc;
    D3DKMDT_HVIDPNTOPOLOGY top{};
    const DXGK_VIDPNTOPOLOGY_INTERFACE *t = nullptr;
    rc = i->pfnGetTopology(v, &top, &t);
    if (!NT_SUCCESS(rc))
        return rc;
    SIZE_T count = 0;
    rc = t->pfnGetNumPaths(top, &count);
    if (!NT_SUCCESS(rc) || !count)
        return rc;
    if (count != 1)
        return STATUS_GRAPHICS_INVALID_VIDPN_TOPOLOGY;
    const Path *path = nullptr;
    rc = t->pfnAcquireFirstPathInfo(top, &path);
    if (!NT_SUCCESS(rc))
        return rc;
    Path copy = *path;
    t->pfnReleasePathInfo(top, path);
    if (!route(copy))
        return STATUS_GRAPHICS_INVALID_VIDPN_PRESENT_PATH;
    if (!commit && !r)
        return STATUS_SUCCESS;
    auto pivot = r ? r->EnumPivotType : D3DKMDT_EPT_NOPIVOT;
    U srcW=0,srcH=0;
    rc = modes<D3DKMDT_HVIDPNSOURCEMODESET, DXGK_VIDPNSOURCEMODESET_INTERFACE, Src>(
        v, pivot == D3DKMDT_EPT_VIDPNSOURCE, commit, i->pfnAcquireSourceModeSet,
        i->pfnReleaseSourceModeSet, i->pfnCreateNewSourceModeSet, i->pfnAssignSourceModeSet,
        [&](const Src &a) {
            srcW=a.Format.Graphics.PrimSurfSize.cx;srcH=a.Format.Graphics.PrimSurfSize.cy;
            return supported(a);
        },
        [](auto key, auto api) {
            const D3DDDIFORMAT formats[] = {D3DDDIFMT_A8R8G8B8, D3DDDIFMT_X8R8G8B8};
            for (U w:g266::widths) for (auto format : formats) {
                auto code = add<Src>(key, api, [&](Src &m) {
                    m.Type = D3DKMDT_RMT_GRAPHICS;
                    auto &g = m.Format.Graphics;
                    g.PrimSurfSize = g.VisibleRegionSize = {w, w*20/9};
                    g.Stride = g266::strideFor(w);
                    g.PixelFormat = format;
                    g.ColorBasis = D3DKMDT_CB_SCRGB;
                    g.PixelValueAccessMode = D3DKMDT_PVAM_DIRECT;
                });
                if (!NT_SUCCESS(code))
                    return code;
            }
            return STATUS_SUCCESS;
        });
    if (!NT_SUCCESS(rc))
        return rc;
    U hz = n.trace.sourceHz;
    rc = modes<D3DKMDT_HVIDPNTARGETMODESET, DXGK_VIDPNTARGETMODESET_INTERFACE, Dst>(
        v, pivot == D3DKMDT_EPT_VIDPNTARGET, commit, i->pfnAcquireTargetModeSet,
        i->pfnReleaseTargetModeSet, i->pfnCreateNewTargetModeSet, i->pfnAssignTargetModeSet,
        [&](const Dst &a) {
            auto &rate=a.VideoSignalInfo.VSyncFreq;
            hz=g266::exactHz(rate.Numerator,rate.Denominator);
            return hz && supported(a,hz) && (panelAssigned || hz==n.trace.sourceHz);
        },
        [&](auto key, auto api) {
            for(U rate:g266::rates){
                if(!panelAssigned && rate!=hz)continue;
                auto code=add<Dst>(key,api,[&](Dst &m){
                    timing(m.VideoSignalInfo,rate);
                    m.Preference=rate==inheritedHz?D3DKMDT_MP_PREFERRED:D3DKMDT_MP_NOTPREFERRED;
                });
                if(!NT_SUCCESS(code))return code;
            }
            return NTSTATUS(STATUS_SUCCESS);
        });
    if (!NT_SUCCESS(rc))return rc;
    if(commit){
        if(!srcW || !srcH || !hz || n.failed || n.stopping)return STATUS_DEVICE_NOT_READY;
        if(hz!=n.trace.sourceHz){
            if(!panelAssigned)return STATUS_DEVICE_HARDWARE_ERROR;
            LARGE_INTEGER gateTimeout{};
            gateTimeout.QuadPart=-500000;
            InterlockedIncrement(&rateWaiters266);
            auto acquired=KeWaitForSingleObject(&panelGate266,Executive,KernelMode,FALSE,&gateTimeout);
            InterlockedDecrement(&rateWaiters266);
            if(acquired!=STATUS_SUCCESS)
                return STATUS_DEVICE_BUSY;
            bool ok=g266::setRate(n.bus,hz);
            if(ok)n.trace.sourceHz=hz;
            KeSetEvent(&panelGate266,IO_NO_INCREMENT,FALSE);
            if(!ok)return STATUS_DEVICE_HARDWARE_ERROR;
            ++panelStats.rateChanges;
        }
        setAngle(n,copy);
        InterlockedIncrement(&n.scheduler.rotationLog.commits);
        panelStats.logicalW=srcW;panelStats.logicalH=srcH;panelStats.hz=hz;
        return STATUS_SUCCESS;
    }
    auto &x = copy.ContentTransformation;
    bool update = false;
    if (pivot != D3DKMDT_EPT_SCALING && x.Scaling == D3DKMDT_VPPS_UNPINNED) {
        x.ScalingSupport = {};
        x.ScalingSupport.Identity = !srcW || srcW==width;
        x.ScalingSupport.Stretched = !srcW || srcW!=width;
        update = true;
    }
    if (pivot != D3DKMDT_EPT_ROTATION && x.Rotation == D3DKMDT_VPPR_UNPINNED) {
        x.RotationSupport = {};
        x.RotationSupport.Identity = 1;
        x.RotationSupport.Rotate90 = 1;
        x.RotationSupport.Rotate180 = 1;
        x.RotationSupport.Rotate270 = 1;
        x.RotationSupport.Offset0 = 1;
        update = true;
    }
    return update ? t->pfnUpdatePathSupportInfo(top, &copy) : STATUS_SUCCESS;
}
} // namespace
void registerModes(DRIVER_INITIALIZATION_DATA &d) {
    d.DxgkDdiGetScanLine = [](HANDLE h, DXGKARG_GETSCANLINE *p) -> NTSTATUS {
        if (!h || !p || p->VidPnTargetId)
            return STATUS_INVALID_PARAMETER;
        auto &n = node(h);
        if (n.stopping || n.failed || !n.bus.base[screen::iface])
            return STATUS_DEVICE_NOT_READY;
        // SM8650 command mode. The DSI TE read pointer starts at VSYNC_INIT,
        // not zero. The upper 16 bits of INT_COUNT_VAL are the frame number.
        U start = n.bus.read(screen::iface, 0x294) & 0xffff;
        U sample = n.bus.read(screen::iface, 0x298);
        n.startup.scanRequests++;
        n.startup.rawLine = sample;
        n.startup.initLine = start;
        U line = ((sample & 0xffff) - start) & 0xffff;
        p->InVerticalBlank = line >= height;
        p->ScanLine = p->InVerticalBlank ? 0 : line;
        return STATUS_SUCCESS;
    };
    d.DxgkDdiIsSupportedVidPn = [](HANDLE h, DXGKARG_ISSUPPORTEDVIDPN *p) -> NTSTATUS {
        node(h).startup.checks++;
        p->IsVidPnSupported = FALSE;
        if (!p->hDesiredVidPn)
            return STATUS_SUCCESS;
        auto rc = inspect(node(h), p->hDesiredVidPn, nullptr, false);
        node(h).startup.lastModeStatus = rc;
        p->IsVidPnSupported = NT_SUCCESS(rc);
        return rc == STATUS_GRAPHICS_INVALID_VIDPN_TOPOLOGY ||
                       rc == STATUS_GRAPHICS_INVALID_VIDPN_PRESENT_PATH
                   ? STATUS_SUCCESS
                   : rc;
    };
    d.DxgkDdiEnumVidPnCofuncModality = [](HANDLE h,
                                          const DXGKARG_ENUMVIDPNCOFUNCMODALITY *r) -> NTSTATUS {
        node(h).startup.enumerations++;
        auto rc = inspect(node(h), r->hConstrainingVidPn, r, false);
        node(h).startup.lastModeStatus = rc;
        return rc;
    };
    d.DxgkDdiCommitVidPn = [](HANDLE h, const DXGKARG_COMMITVIDPN *r) -> NTSTATUS {
        if (r->Flags.PathPoweredOff)
            return STATUS_SUCCESS;
        auto rc = inspect(node(h), r->hFunctionalVidPn, nullptr, true);
        node(h).startup.lastModeStatus = rc;
        if (NT_SUCCESS(rc))
            node(h).trace.commits++;
        return rc;
    };
    d.DxgkDdiRecommendFunctionalVidPn = [](HANDLE,
                                           const DXGKARG_RECOMMENDFUNCTIONALVIDPN *) -> NTSTATUS {
        return STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN;
    };
    d.DxgkDdiSetVidPnSourceVisibility = [](HANDLE h,
                                           const DXGKARG_SETVIDPNSOURCEVISIBILITY *p) -> NTSTATUS {
        if (p->VidPnSourceId && p->VidPnSourceId != D3DDDI_ID_ALL)
            return STATUS_INVALID_PARAMETER;
        node(h).trace.visible = p->Visible;
        return STATUS_SUCCESS;
    };
    d.DxgkDdiUpdateActiveVidPnPresentPath =
        [](HANDLE h, const DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH *r) -> NTSTATUS {
        if(!h || !r)return STATUS_INVALID_PARAMETER;
        const auto &p=r->VidPnPresentPathInfo;
        if(!route(p))return STATUS_GRAPHICS_INVALID_VIDPN_PRESENT_PATH;
        setAngle(node(h),p);
        InterlockedIncrement(&node(h).scheduler.rotationLog.updates);
        return STATUS_SUCCESS;
    };
    d.DxgkDdiRecommendMonitorModes = [](HANDLE h,
                                        const DXGKARG_RECOMMENDMONITORMODES *r) -> NTSTATUS {
        for(U hz:g266::rates){
            if(!panelAssigned && hz!=node(h).trace.sourceHz)continue;
            auto rc=add<D3DKMDT_MONITOR_SOURCE_MODE>(
                r->hMonitorSourceModeSet,r->pMonitorSourceModeSetInterface,[&](auto &m){
                    timing(m.VideoSignalInfo,hz);
                    m.ColorBasis=D3DKMDT_CB_SRGB;
                    m.ColorCoeffDynamicRanges={8,8,8,0};
                    m.Origin=D3DKMDT_MCO_DRIVER;
                    m.Preference=hz==inheritedHz?D3DKMDT_MP_PREFERRED:D3DKMDT_MP_NOTPREFERRED;
                });
            if(!NT_SUCCESS(rc))return rc;
        }
        return STATUS_SUCCESS;
    };
    d.DxgkDdiQueryVidPnHWCapability = [](HANDLE, DXGKARG_QUERYVIDPNHWCAPABILITY *p) -> NTSTATUS {
        p->VidPnHWCaps = {};
        p->VidPnHWCaps.DriverScaling = 1;
        p->VidPnHWCaps.DriverRotation = 1;
        return STATUS_SUCCESS;
    };
}
} // namespace zorn::desktop::mini
