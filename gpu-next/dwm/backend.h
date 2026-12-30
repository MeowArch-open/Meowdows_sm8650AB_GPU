#pragma once
#include "raster.h"
namespace zorn::desktop::gpu {
struct Compiled {
    Module module;
    Stage stage;
    VkShaderModule handle;
};
struct Cached {
    Program program;
    Fence last;
};
struct Backend {
    Context context;
    Compiled *stages;
    U capacity, next;
    Cached *programs;
    U slots;
    Fence latest, retired;
    // The caller has transitioned all images and started a matching pass.
    // Its descriptor pool and all resolved allocations live until signal.
    Batch batch;
    Fence signal;
    U created, reused;
    bool compile(const Source &, const U *, Module &);
    bool release(U id);
    bool submit(const Draw &);
    bool retire(Fence);
    bool close();
};
} // namespace zorn::desktop::gpu
