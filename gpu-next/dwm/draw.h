#pragma once
#include "d3d.h"
#include "state.h"
#include "resource_slots.h"
namespace zorn::desktop {
struct Shader {
    Stage stage;
    Module program;
    U attributes, key;
    ResourceSlots slots;
};
struct ShaderState {
    Shader *shader;
    Texture *constants[14];
    BufferRange windows[14];
    D3D10_DDI_SAMPLER_DESC *samplers[16];
    TargetView *images[128];
};
struct Pipeline {
    void *owner;
    HRESULT (*compile)(void *, const Source &, const U *, Module &, ResourceSlots &);
    void (*release)(void *, U);
    HRESULT (*submit)(void *, const Draw &);
    // D3D11 initializes bindings on all stages, even when their shaders
    // are inactive. Only Pixel and Vertex are executable on this path.
    enum : U { Geometry = 2, Hull, Domain, Compute, StageCount };
    ShaderState stages[StageCount];
    TargetView *color;
    Layout *layout;
    D3D10_DDI_RASTERIZER_DESC *raster;
    Blend *blend;
    float factor[4];
    U samples, topology;
    D3D10_DDI_VIEWPORT viewport;
    RECT clip;
    Stream vertices[32], index;
    // When set, retain a private encoding scratch and submit via RenderCb.
    // The compiler must provide immutable ids in this device's namespace.
    Draw *system;
    Draw packet;
    void (*samplerInfo)(void *, U);
    void (*resourceInfo)(void *, const D3D11DDIARG_CREATERESOURCE &, U);
    Source source;
    // One lazy WDDM paging queue per device. The runtime callback table
    // itself is valid only during CreateDevice.
    struct Paging {
        PFND3DDDI_CREATEPAGINGQUEUECB create;
        PFND3DDDI_DESTROYPAGINGQUEUECB destroy;
        PFND3DDDI_MAKERESIDENTCB request;
        PFND3DDDI_WAITFORSYNCHRONIZATIONOBJECTFROMGPUCB gpu;
        PFND3DDDI_WAITFORSYNCHRONIZATIONOBJECTFROMCPUCB cpu;
        D3DKMT_HANDLE queue, sync;
    } paging;
    void (*inspect)(void *, const Inspection &);
    U seen;
    // Uninitialized private buffers only. Hold device-local allocation
    // handles, never runtime-owned DDI pointers, across call boundaries.
    U pending[64], pendingCount;
    U delayed, unused, gpuRequests, gpuObjects, cpuObjects;
    U stagingDeferred, stagingSkipped, stagingRetry;
    U mapNoWait, mapBusy, mapBusyDxgi, mapBusyDdi, mapBusyDynamic;
    PassBudget budget;
    bool forgetPending(U id) {
        for (U i = 0; i < pendingCount; ++i)
            if (pending[i] == id) {
                pending[i] = pending[--pendingCount];
                return true;
            }
        return false;
    }
};
namespace gpu {
struct Backend;
}
void connectDraws(D3D11DDI_DEVICEFUNCS &, Immediate &, Pipeline &, gpu::Backend &);
void registerDraws(D3D11DDI_DEVICEFUNCS &);
} // namespace zorn::desktop
