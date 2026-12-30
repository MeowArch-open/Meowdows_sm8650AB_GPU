#pragma once
#include <windows.h>
#include <winternl.h>
#include <d3d9.h>
#include <d3dumddi.h>
#include <d3d10umddi.h>
#include "runtime.h"
namespace zorn::desktop {
HRESULT flush(Builder &, RuntimeBuffers &, U, U, HANDLE, HANDLE, PFND3DDDI_RENDERCB);
constexpr bool linearColor(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM;
}
constexpr bool linearSurface(DXGI_FORMAT f) {
    return linearColor(f) || f == DXGI_FORMAT_A8_UNORM || f == DXGI_FORMAT_R8_UNORM;
}
struct Texture {
    U allocation, width, height;
    DXGI_FORMAT format;
    bool readOnly;
    U bytes = 0; // For buffers only
    HANDLE runtime = nullptr;
    U pitch = 0;
    HANDLE owner = nullptr;
    bool presentable = false;
    bool ubwc266 = false;
    U usage = 0;
    bool mapped = false;
    U levels = 1, mapAccess = 0, mappedSub = 0;
    bool shared = false, privateIA = false;
    unsigned char mapKind = 0;
    bool uploaded = false; // lifetime of this DDI view, never content equality
};
struct TargetView {
    Texture *surface;
    U format = 0, first = 0, elements = 0;
};
struct Immediate {
    Builder commands;
    RuntimeBuffers buffers;
    U width, height;
    HANDLE runtime, context;
    PFND3DDDI_RENDERCB render;
    D3D10DDI_HRTCORELAYER core;
    PFND3D10DDI_SETERROR_CB error;
    HRESULT status;
    struct Pipeline *pipeline;
    PFND3DDDI_ALLOCATECB allocate;
    PFND3DDDI_DEALLOCATECB deallocate;
    PFNDDXGIDDI_PRESENTCB present;
    PFND3DDDI_LOCKCB lock;
    PFND3DDDI_UNLOCKCB unlock;
    U writers;
    PFND3DDDI_DESTROYCONTEXTCB destroy;
    void (*stats)(Immediate &, U, U, U);
    U site;
    U stagingMaps, reportedImages;
    // Bound 11.1 state only. Fits the existing AArch64 tail padding.
    U forcedSamples;
};
// A subset of DDI 11.0. Not an adapter entry point or a declaration
// of device capabilities. Only linear, single-sample RGBA8 and BGRA8, including sampled mip chains.
bool drain(Immediate &);
// The builder owns allocation IDs, never deferred Texture pointers. A
// private allocation outside the current read/write set cannot alias a
// queued transfer or draw. Shared/opened and display resources can.
inline bool needsDrain(const Builder &b, const Texture &t) {
    if (!b.list.operations)
        return false;
    if (t.shared || t.presentable || !b.list.resources || b.list.resources > limit)
        return true;
    for (U i = 0; i < b.list.resources; ++i)
        if (b.handles[i] == t.allocation)
            return true;
    return false;
}
HRESULT closeMap(Immediate &, Texture &, U sub);
constexpr U siteHash(const char *name, U line) {
    U key = 0;
    for (auto p = name; *p; p++)
        key = key * 33u + U(*p);
    return ((key & 0x7ffffu) << 12) | (line & 4095);
}
void fail(Immediate &, HRESULT = E_INVALIDARG, const char *fn = __builtin_FUNCTION(),
          U line = __builtin_LINE());
HRESULT createStream(Immediate &, const D3DDDI_DEVICECALLBACKS &, const DXGI_DDI_BASE_CALLBACKS &);
HRESULT destroyStream(Immediate &);
HRESULT upload(Immediate &, Texture &, const void *, U, U);
HRESULT uploadChain(Immediate &, Texture &, const D3D10_DDIARG_SUBRESOURCE_UP *);
HRESULT uploadTile(Immediate &, Texture &, Rect, const void *, U);
HRESULT uploadRows(Immediate &, Texture &, const void *, U, U, U, U, U, U sub = 0, bool initial = false);
HRESULT prepareBatch(Immediate &);
HRESULT ensurePaging(Immediate &, bool cpu);
HRESULT waitPaging(Immediate &, UINT64 fence, bool cpu);
HRESULT makeResident(Immediate &, U allocation, bool cpu);
void registerUploads(D3D11DDI_DEVICEFUNCS &);
void registerPresentation(DXGI1_3_DDI_BASE_FUNCTIONS &);
void registerResources(D3D11DDI_DEVICEFUNCS &);
void APIENTRY clearView(D3D10DDI_HDEVICE, D3D11DDI_HANDLETYPE, void *, const FLOAT[4],
                        const D3D10_DDI_RECT *, U);
void registerTransfers(D3D11DDI_DEVICEFUNCS &);
} // namespace zorn::desktop
