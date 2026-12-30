#pragma once
#include "state.h"
#include <vulkan/vulkan_core.h>
namespace zorn::desktop::gpu {
// The owner resolves and pins all handles until the submission retires.
// All transitions happen before the pass. The draw recorder does not map
// images, inspect vertices or end a pass to synchronize with the CPU.
struct Buffer {
    VkBuffer handle;
    VkDeviceSize size;
};
struct Context {
    void *owner;
    VkDevice device;
    VkRenderPass pass;
    VkPipelineCache cache;
    VkShaderModule (*shader)(void *, U);
    Buffer (*buffer)(void *, U);
    VkImageView (*sample)(void *, U);
    VkSampler (*sampler)(void *, const Sampler &);
    bool robustFetch;
    VkPipelineCreateFlags flags;
};
struct Batch {
    VkCommandBuffer cmd;
    VkDescriptorPool pool;
    U target, width, height;
};
struct PipelineKey {
    U vs, ps, topology, cull, ccw;
    Layout layout;
    U strides[32], count, bindings[2 * maxBindings];
    Blend blend;
};
struct Program {
    PipelineKey key;
    VkRenderPass pass;
    VkDescriptorSetLayout set;
    VkPipelineLayout layout;
    VkPipeline handle;
};
bool matches(const Program &, const Draw &, VkRenderPass);
bool build(const Context &, const Draw &, Program &);
void dispose(VkDevice, Program &);
bool record(const Context &, const Batch &, const Program &, const Draw &);
} // namespace zorn::desktop::gpu
