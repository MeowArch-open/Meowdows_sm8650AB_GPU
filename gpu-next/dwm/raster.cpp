#include "raster.h"
namespace zorn::desktop::gpu {
namespace {
VkFormat format(U f) {
    switch (f) {
    case 2:
        return VK_FORMAT_R32G32B32A32_SFLOAT;
    case 6:
        return VK_FORMAT_R32G32B32_SFLOAT;
    case 10:
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    case 16:
        return VK_FORMAT_R32G32_SFLOAT;
    case 28:
        return VK_FORMAT_R8G8B8A8_UNORM;
    case 34:
        return VK_FORMAT_R16G16_SFLOAT;
    case 41:
        return VK_FORMAT_R32_SFLOAT;
    default:
        return VK_FORMAT_UNDEFINED;
    }
}
VkBlendFactor factor(U f, bool alpha) {
    switch (f) {
    case 1:
        return VK_BLEND_FACTOR_ZERO;
    case 2:
        return VK_BLEND_FACTOR_ONE;
    case 3:
        return VK_BLEND_FACTOR_SRC_COLOR;
    case 4:
        return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 5:
        return VK_BLEND_FACTOR_SRC_ALPHA;
    case 6:
        return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 7:
        return VK_BLEND_FACTOR_DST_ALPHA;
    case 8:
        return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case 9:
        return VK_BLEND_FACTOR_DST_COLOR;
    case 10:
        return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case 11:
        return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    case 14:
        return alpha ? VK_BLEND_FACTOR_CONSTANT_ALPHA : VK_BLEND_FACTOR_CONSTANT_COLOR;
    case 15:
        return alpha ? VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA
                     : VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    default:
        return VK_BLEND_FACTOR_MAX_ENUM;
    }
}
VkDescriptorType type(U slot) {
    if (slot >= 320)
        return VK_DESCRIPTOR_TYPE_MAX_ENUM;
    slot %= 160;
    if (slot < 14)
        return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    if (slot < 16)
        return VK_DESCRIPTOR_TYPE_MAX_ENUM;
    return slot < 32 ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
}
bool key(const Draw &d, PipelineKey &out) {
    if (d.size > maxBindings * 2 || d.layout.count > 32 || d.cull < 1 || d.cull > 3 ||
        !basicTopology(d.topology) || !d.vs || !d.ps)
        return false;
    out = {};
    out.vs = d.vs;
    out.ps = d.ps;
    out.cull = d.cull;
    // The legacy host-only pipeline has no non-solid or depth-clamp features.
    if(d.rasterFlags & ~frontCCW)return false;
    out.ccw = d.rasterFlags;
    out.topology = d.topology;
    out.blend = d.blend;
    out.layout = d.layout;
    out.count = d.size;
    for (U i = 0; i < d.size; i++) {
        U slot = d.bindings[i].binding;
        if (type(slot) == VK_DESCRIPTOR_TYPE_MAX_ENUM || (i && out.bindings[i - 1] >= slot))
            return false;
        out.bindings[i] = slot;
    }
    for (U i = 0; i < d.layout.count; i++) {
        auto &a = d.layout.list[i];
        if (a.slot >= 32 || a.location >= 32 || a.perInstance > 1 || !format(a.format))
            return false;
        out.strides[a.slot] = d.vertex[a.slot].stride;
    }
    return true;
}
} // namespace
bool matches(const Program &p, const Draw &d, VkRenderPass pass) {
    PipelineKey current{};
    return p.handle && p.pass == pass && key(d, current) &&
           !__builtin_memcmp(&current, &p.key, sizeof current);
}
void dispose(VkDevice device, Program &p) {
    if (p.handle)
        vkDestroyPipeline(device, p.handle, nullptr);
    if (p.layout)
        vkDestroyPipelineLayout(device, p.layout, nullptr);
    if (p.set)
        vkDestroyDescriptorSetLayout(device, p.set, nullptr);
    p = {};
}
bool build(const Context &c, const Draw &d, Program &out) {
    if (out.handle || out.set || out.layout || !c.device || !c.pass || !c.shader ||
        !key(d, out.key))
        return false;
    auto fail = [&]() {
        dispose(c.device, out);
        return false;
    };
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (U i = 0; i < 2; i++) {
        auto &s = stages[i];
        s.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        s.module = c.shader(c.owner, i ? d.ps : d.vs);
        if (!s.module)
            return false;
        s.stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        s.pName = "main";
    }
    VkDescriptorSetLayoutBinding binds[2 * maxBindings]{};
    for (U i = 0; i < d.size; i++) {
        U slot = d.bindings[i].binding;
        binds[i] = {slot, type(slot), 1,
                    U(slot >= 160 ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT),
                    nullptr};
    }
    VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    si.bindingCount = d.size;
    si.pBindings = binds;
    if (vkCreateDescriptorSetLayout(c.device, &si, nullptr, &out.set) != VK_SUCCESS)
        return fail();
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount = 1;
    li.pSetLayouts = &out.set;
    if (vkCreatePipelineLayout(c.device, &li, nullptr, &out.layout) != VK_SUCCESS)
        return fail();
    VkVertexInputAttributeDescription attrs[32]{};
    VkVertexInputBindingDescription buffers[32]{};
    VkPipelineVertexInputStateCreateInfo vi{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexAttributeDescriptionCount = d.layout.count;
    vi.pVertexAttributeDescriptions = attrs;
    vi.pVertexBindingDescriptions = buffers;
    U touched = 0;
    for (U i = 0; i < d.layout.count; i++) {
        auto &a = d.layout.list[i];
        attrs[i] = {a.location, a.slot, format(a.format), a.offset};
        if (touched & (1u << a.slot))
            continue;
        touched |= 1u << a.slot;
        buffers[vi.vertexBindingDescriptionCount++] = {a.slot, d.vertex[a.slot].stride,
                                                       a.perInstance ? VK_VERTEX_INPUT_RATE_INSTANCE
                                                                     : VK_VERTEX_INPUT_RATE_VERTEX};
    }
    VkPipelineInputAssemblyStateCreateInfo ia{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    constexpr VkPrimitiveTopology primitive[] = {
        VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
        VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP};
    if (!basicTopology(d.topology))
        return false;
    ia.topology = primitive[d.topology - 1];
    ia.primitiveRestartEnable = stripTopology(d.topology);
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.lineWidth = 1;
    rs.cullMode = d.cull - 1;
    rs.frontFace = (d.rasterFlags & frontCCW) ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    VkPipelineMultisampleStateCreateInfo ms{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    auto &b = d.blend;
    blend.colorWriteMask = b.mask;
    if (b.enabled) {
        blend.blendEnable = true;
        blend.srcColorBlendFactor = factor(b.colorSrc, false);
        blend.dstColorBlendFactor = factor(b.colorDst, false);
        blend.srcAlphaBlendFactor = factor(b.alphaSrc, true);
        blend.dstAlphaBlendFactor = factor(b.alphaDst, true);
        if (blend.srcColorBlendFactor == VK_BLEND_FACTOR_MAX_ENUM ||
            blend.dstColorBlendFactor == VK_BLEND_FACTOR_MAX_ENUM ||
            blend.srcAlphaBlendFactor == VK_BLEND_FACTOR_MAX_ENUM ||
            blend.dstAlphaBlendFactor == VK_BLEND_FACTOR_MAX_ENUM || b.colorOp < 1 ||
            b.colorOp > 5 || b.alphaOp < 1 || b.alphaOp > 5)
            return fail();
        blend.colorBlendOp = VkBlendOp(b.colorOp - 1);
        blend.alphaBlendOp = VkBlendOp(b.alphaOp - 1);
    }
    VkPipelineColorBlendStateCreateInfo bc{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    bc.attachmentCount = 1;
    bc.pAttachments = &blend;
    VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                               VK_DYNAMIC_STATE_BLEND_CONSTANTS};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 3;
    dynamic.pDynamicStates = states;
    VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.flags = c.flags;
    pi.stageCount = 2;
    pi.pStages = stages;
    pi.renderPass = c.pass;
    pi.layout = out.layout;
    pi.pVertexInputState = &vi;
    pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vp;
    pi.pRasterizationState = &rs;
    pi.pMultisampleState = &ms;
    pi.pColorBlendState = &bc;
    pi.pDynamicState = &dynamic;
    out.pass = c.pass;
    if (vkCreateGraphicsPipelines(c.device, c.cache, 1, &pi, nullptr, &out.handle) != VK_SUCCESS)
        return fail();
    return true;
}
bool record(const Context &c, const Batch &a, const Program &p, const Draw &d) {
    if (!a.cmd || !a.pool || d.target != a.target || d.width != a.width || d.height != a.height ||
        !d.count || !d.instances || !matches(p, d, c.pass) || !c.buffer || !c.sample || !c.sampler)
        return false;
    // Recognize every resource before recording even the first command.
    Buffer vertex[32]{}, index{};
    if (d.index.id) {
        auto &i = d.index;
        if (!c.robustFetch || (i.stride != 2 && i.stride != 4) || i.offset % i.stride ||
            (Fence(d.first) + d.count) * i.stride + i.offset > i.bytes)
            return false;
        index = c.buffer(c.owner, i.id);
        if (!index.handle || index.size != i.bytes)
            return false;
    }
    for (U j = 0; j < d.layout.count; j++) {
        U i = d.layout.list[j].slot;
        auto &v = d.vertex[i];
        if (vertex[i].handle)
            continue;
        vertex[i] = c.buffer(c.owner, v.id);
        if (!vertex[i].handle || vertex[i].size != v.bytes || v.offset >= v.bytes)
            return false;
    }
    VkDescriptorBufferInfo buffers[maxBindings * 2]{};
    VkDescriptorImageInfo images[maxBindings * 2]{};
    VkWriteDescriptorSet writes[maxBindings * 2]{};
    for (U i = 0; i < d.size; i++) {
        auto &b = d.bindings[i];
        auto &w = writes[i];
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstBinding = b.binding;
        w.descriptorCount = 1;
        w.descriptorType = type(b.binding);
        if (w.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
            auto r = c.buffer(c.owner, b.allocation);
            if (!r.handle || r.size != b.bytes || !b.bytes)
                return false;
            buffers[i] = {r.handle, 0, b.bytes};
            w.pBufferInfo = &buffers[i];
        } else {
            w.pImageInfo = &images[i];
            if (w.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER) {
                images[i].sampler = c.sampler(c.owner, b.sampler);
                if (!images[i].sampler)
                    return false;
            } else {
                if (!b.allocation || b.allocation == d.target)
                    return false;
                images[i].imageView = c.sample(c.owner, b.allocation);
                images[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                if (!images[i].imageView)
                    return false;
            }
        }
    }
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = a.pool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &p.set;
    VkDescriptorSet set;
    if (vkAllocateDescriptorSets(c.device, &ai, &set) != VK_SUCCESS)
        return false;
    for (U i = 0; i < d.size; i++)
        writes[i].dstSet = set;
    vkUpdateDescriptorSets(c.device, d.size, writes, 0, nullptr);
    vkCmdBindPipeline(a.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.handle);
    vkCmdBindDescriptorSets(a.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 0, 1, &set, 0,
                            nullptr);
    for (U i = 0; i < 32; i++)
        if (vertex[i].handle) {
            VkDeviceSize offset = d.vertex[i].offset;
            vkCmdBindVertexBuffers(a.cmd, i, 1, &vertex[i].handle, &offset);
        }
    auto v = d.viewport;
    VkViewport vp{v[0], v[1] + v[3], v[2], -v[3], v[4], v[5]};
    VkRect2D sc{{int(d.scissor.x), int(d.scissor.y)}, {d.scissor.w, d.scissor.h}};
    vkCmdSetViewport(a.cmd, 0, 1, &vp);
    vkCmdSetScissor(a.cmd, 0, 1, &sc);
    vkCmdSetBlendConstants(a.cmd, d.factor);
    if (index.handle) {
        vkCmdBindIndexBuffer(a.cmd, index.handle, d.index.offset,
                             d.index.stride == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(a.cmd, d.count, d.instances, d.first, d.vertexOffset, d.firstInstance);
    } else
        vkCmdDraw(a.cmd, d.count, d.instances, d.first, d.firstInstance);
    return true;
}
} // namespace zorn::desktop::gpu
