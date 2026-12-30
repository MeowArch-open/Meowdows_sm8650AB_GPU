// Host only. Compile one independently supplied stage under the existing
// offline A750 target. No queue submission, pipeline cache or binary export.
#include <vulkan/vulkan.h>
#include <spirv/unified1/spirv.hpp>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <vector>
#include <map>
#include <set>
#include <cstdlib>

using U = uint32_t;
[[noreturn]] static void stop(int line, int status) {
    std::fprintf(stderr, "stage failed at %d status %d\n", line, status);
    std::exit(1);
}
#define REQUIRE(x)                                                                                 \
    do {                                                                                           \
        if (!(x))                                                                                  \
            stop(__LINE__, -1);                                                                    \
    } while (0)
#define VKOK(x)                                                                                    \
    do {                                                                                           \
        VkResult status = (x);                                                                     \
        if (status != VK_SUCCESS)                                                                  \
            stop(__LINE__, int(status));                                                           \
    } while (0)
namespace {
struct Input {
    std::vector<U> code;
    VkShaderStageFlagBits stage{};
    std::vector<VkDescriptorSetLayoutBinding> bindings;
};
// The input already passed spirv-val. Limit this path to the default
// vkd3d single-set mapping used by the desktop VS/PS sample.
Input parse() {
    Input in;
    U value;
    while (fread(&value, sizeof(value), 1, stdin) == 1) {
        REQUIRE(in.code.size() < 1024 * 1024);
        in.code.push_back(value);
    }
    auto &c = in.code;
    REQUIRE(c.size() >= 5 && c[0] == spv::MagicNumber);
    std::map<U, U> binding, sets, variables, pointers;
    std::map<U, VkDescriptorType> types;
    for (size_t i = 5; i < c.size();) {
        auto w = &c[i];
        U n = w[0] >> 16;
        REQUIRE(n && n <= c.size() - i);
        switch (w[0] & 0xffff) {
        case spv::OpEntryPoint:
            REQUIRE(n >= 4 && !in.stage);
            REQUIRE(w[1] == spv::ExecutionModelVertex || w[1] == spv::ExecutionModelFragment);
            in.stage = w[1] == spv::ExecutionModelVertex ? VK_SHADER_STAGE_VERTEX_BIT
                                                         : VK_SHADER_STAGE_FRAGMENT_BIT;
            break;
        case spv::OpDecorate:
            REQUIRE(n >= 3);
            if (w[2] == spv::DecorationBinding || w[2] == spv::DecorationDescriptorSet) {
                REQUIRE(n == 4);
                (w[2] == spv::DecorationBinding ? binding : sets).emplace(w[1], w[3]);
            }
            break;
        case spv::OpVariable:
            REQUIRE(n >= 4);
            variables[w[2]] = w[1];
            break;
        case spv::OpTypePointer:
            REQUIRE(n == 4);
            pointers[w[1]] = w[3];
            break;
        case spv::OpTypeSampler:
            REQUIRE(n == 2);
            types[w[1]] = VK_DESCRIPTOR_TYPE_SAMPLER;
            break;
        case spv::OpTypeImage:
            REQUIRE(n >= 9 && w[7] == 1);
            types[w[1]] = w[3] == spv::DimBuffer ? VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER
                                                 : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            break;
        case spv::OpTypeSampledImage:
            REQUIRE(n == 3);
            types[w[1]] = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            break;
        case spv::OpTypeStruct:
            REQUIRE(n >= 2);
            types[w[1]] = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            break;
        default:
            break;
        }
        i += n;
    }
    REQUIRE(in.stage);
    std::set<U> unique;
    for (auto [id, num] : binding) {
        REQUIRE(sets.count(id) && !sets.at(id) && unique.insert(num).second && num < 320);
        REQUIRE(variables.count(id) && pointers.count(variables.at(id)));
        U type = pointers.at(variables.at(id));
        REQUIRE(types.count(type));
        in.bindings.push_back({num, types.at(type), 1, in.stage, nullptr});
    }
    return in;
}
} // namespace
int main() {
    auto input = parse();
    auto stage = input.stage;
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ic.pApplicationInfo = &app;
    VkInstance instance;
    VKOK(vkCreateInstance(&ic, nullptr, &instance));
    U n = 1;
    VkPhysicalDevice physical;
    VKOK(vkEnumeratePhysicalDevices(instance, &n, &physical));
    REQUIRE(n == 1);
    VkPhysicalDeviceProperties info;
    vkGetPhysicalDeviceProperties(physical, &info);
    REQUIRE(strstr(info.deviceName, "Turnip") && strstr(info.deviceName, "750"));
    float priority = 1;
    VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    q.queueCount = 1;
    q.pQueuePriorities = &priority;
    const char *ext[] = {"VK_EXT_graphics_pipeline_library", "VK_KHR_pipeline_library",
                         "VK_KHR_pipeline_executable_properties"};
    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR stats{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
    stats.pipelineExecutableInfo = true;
    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT gpl{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT, &stats};
    gpl.graphicsPipelineLibrary = true;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &gpl};
    dc.pQueueCreateInfos = &q;
    dc.queueCreateInfoCount = 1;
    dc.ppEnabledExtensionNames = ext;
    dc.enabledExtensionCount = 3;
    VkDevice d;
    VKOK(vkCreateDevice(physical, &dc, nullptr, &d));
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = U(input.bindings.size());
    setInfo.pBindings = input.bindings.data();
    VkDescriptorSetLayout set;
    VKOK(vkCreateDescriptorSetLayout(d, &setInfo, nullptr, &set));
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount = 1;
    li.pSetLayouts = &set;
    VkPipelineLayout layout;
    VKOK(vkCreatePipelineLayout(d, &li, nullptr, &layout));
    VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    moduleInfo.codeSize = input.code.size() * 4;
    moduleInfo.pCode = input.code.data();
    VkShaderModule module;
    VKOK(vkCreateShaderModule(d, &moduleInfo, nullptr, &module));
    VkAttachmentDescription color{};
    color.format = VK_FORMAT_B8G8R8A8_UNORM;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference ref{0, color.finalLayout};
    VkSubpassDescription sub{};
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    ri.subpassCount = 1;
    ri.pSubpasses = &sub;
    ri.attachmentCount = 1;
    ri.pAttachments = &color;
    VkRenderPass pass;
    VKOK(vkCreateRenderPass(d, &ri, nullptr, &pass));
    VkPipelineShaderStageCreateInfo si{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    si.stage = stage;
    si.pName = "main";
    si.module = module;
    VkViewport vp{0, 0, 1440, 3200, 0, 1};
    VkRect2D rect{{0, 0}, {1440, 3200}};
    VkPipelineViewportStateCreateInfo vs{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vs.viewportCount = vs.scissorCount = 1;
    vs.pViewports = &vp;
    vs.pScissors = &rect;
    VkPipelineRasterizationStateCreateInfo rs{
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.lineWidth = 1;
    VkPipelineDepthStencilStateCreateInfo ds{
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineMultisampleStateCreateInfo ms{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkGraphicsPipelineLibraryCreateInfoEXT parts{
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT};
    VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &parts};
    pi.flags = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR | VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR;
    pi.layout = layout;
    pi.renderPass = pass;
    pi.stageCount = 1;
    pi.pStages = &si;
    if (stage == VK_SHADER_STAGE_VERTEX_BIT) {
        parts.flags = VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT;
        pi.pViewportState = &vs;
        pi.pRasterizationState = &rs;
    } else {
        parts.flags = VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT;
        pi.pMultisampleState = &ms;
        pi.pDepthStencilState = &ds;
    }
    VkPipeline pipeline;
    VKOK(vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &pi, nullptr, &pipeline));
    auto list = reinterpret_cast<PFN_vkGetPipelineExecutablePropertiesKHR>(
        vkGetDeviceProcAddr(d, "vkGetPipelineExecutablePropertiesKHR"));
    auto query = reinterpret_cast<PFN_vkGetPipelineExecutableStatisticsKHR>(
        vkGetDeviceProcAddr(d, "vkGetPipelineExecutableStatisticsKHR"));
    REQUIRE(list && query);
    VkPipelineInfoKHR key{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR, nullptr, pipeline};
    VKOK(list(d, &key, &n, nullptr));
    REQUIRE(n && n < 16);
    std::vector<VkPipelineExecutablePropertiesKHR> props(
        n, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
    VKOK(list(d, &key, &n, props.data()));
    uint64_t instructions = 0;
    for (U i = 0; i < n; i++)
        if (props[i].stages & stage) {
            VkPipelineExecutableInfoKHR which{VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR,
                                              nullptr, pipeline, i};
            U count = 0;
            VKOK(query(d, &which, &count, nullptr));
            REQUIRE(count && count < 512);
            std::vector<VkPipelineExecutableStatisticKHR> result(
                count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
            VKOK(query(d, &which, &count, result.data()));
            for (auto &item : result) {
                if (std::getenv("ZORN_STAT_NAMES"))
                    std::fprintf(stderr, "%s %d\n", item.name, int(item.format));
                if (!strcmp(item.name, "Instruction Count") &&
                    item.format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR)
                    instructions += item.value.u64;
            }
        }
    REQUIRE(instructions);
    std::printf("%s %u %llu\n", stage == VK_SHADER_STAGE_VERTEX_BIT ? "vs" : "ps",
                setInfo.bindingCount, (unsigned long long)instructions);
    vkDestroyPipeline(d, pipeline, nullptr);
    vkDestroyRenderPass(d, pass, nullptr);
    vkDestroyShaderModule(d, module, nullptr);
    vkDestroyPipelineLayout(d, layout, nullptr);
    vkDestroyDescriptorSetLayout(d, set, nullptr);
    vkDestroyDevice(d, nullptr);
    vkDestroyInstance(instance, nullptr);
}
