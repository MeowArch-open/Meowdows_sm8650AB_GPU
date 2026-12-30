// GPU integration test. The only CPU image access is a verification
// readback after the fence. The source texture is made with GPU clears.
#include "../../src/dwm/backend.h"
#include "../../src/dwm/batch.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <array>
using namespace zorn;
using namespace zorn::desktop;
namespace g = zorn::desktop::gpu;
#define MUST(x)                                                                                    \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::fprintf(stderr, "failed %d: %s\n", __LINE__, #x);                                 \
            std::exit(2);                                                                          \
        }                                                                                          \
    } while (0)
#define OK(x) MUST((x) == VK_SUCCESS)
namespace {
VkInstance instance;
VkPhysicalDevice gpu;
VkDevice device;
VkQueue queue;
VkRenderPass pass;
VkCommandPool pool;
VkDescriptorPool descriptors;
VkCommandBuffer cmd;

VkSampler sampler;
VkPhysicalDeviceMemoryProperties memory;
bool offline, native, integrated;
U imageW, imageH, family;
bool erase;
U addresses[9], names[9];
List captured;
alignas(16) unsigned char uploaded[156];
U actual(U id) {
    return integrated ? (id <= 8 ? names[id] : 0) : id;
}
// Test-only mapping between the mock runtime allocations and the fixture.
// Only the no-op A750 recorder receives simulated virtual addresses.
void request() {
    U table[28];
    MUST(fread(table, sizeof table, 1, stdin) == 1 && table[0] == 0x3147505a && table[3] == 8);
    for (U i = 0; i < 8; i++) {
        U id = table[4 + i * 3], va = table[5 + i * 3], size = table[6 + i * 3];
        MUST(id && id <= 8 && !addresses[id] && !(va % 4096) && va >= 0x30000000 &&
             va < 0x40000000 &&
             size == (id <= 2   ? imageW * imageH * 4
                      : id == 3 ? 128
                                : 64));
        names[i + 1] = id;
        addresses[id] = va;
    }
    MUST(names[1] == 1 && fread(&captured, sizeof captured, 1, stdin) == 1 && packed(captured) &&
         captured.resources == 8 && captured.operations == 2);
    MUST(fread(uploaded, sizeof uploaded, 1, stdin) == 1);
}
constexpr U W = 64, H = 48;
struct Image {
    VkImage image;
    VkImageView view;
    VkDeviceMemory mem;
    VkFramebuffer fb;
    U w, h;
} color, source;
struct Storage {
    g::Buffer buffer;
    VkDeviceMemory mem;
} buffers[10];
VkDeviceMemory reserve(const VkMemoryRequirements &r, VkMemoryPropertyFlags need, U id) {
    for (U i = 0; i < memory.memoryTypeCount; i++)
        if ((r.memoryTypeBits & (1u << i)) &&
            (memory.memoryTypes[i].propertyFlags & need) == need) {
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            VkMemoryOpaqueCaptureAddressAllocateInfo replay{
                VK_STRUCTURE_TYPE_MEMORY_OPAQUE_CAPTURE_ADDRESS_ALLOCATE_INFO};
            VkMemoryAllocateFlagsInfo mode{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
            if (native) {
                MUST(id && id <= 8 && addresses[id] && !(addresses[id] % r.alignment) &&
                     r.size <= (id <= 2 ? imageW * imageH * 4 : 4096));
                replay.opaqueCaptureAddress = addresses[id];
                mode.pNext = &replay;
                mode.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT |
                             VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT;
                ai.pNext = &mode;
            }
            ai.allocationSize = r.size;
            ai.memoryTypeIndex = i;
            VkDeviceMemory m;
            OK(vkAllocateMemory(device, &ai, nullptr, &m));
            return m;
        }
    std::abort();
}
void buffer(U id, U bytes, VkBufferUsageFlags usage, const void *data) {
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = bytes;
    ci.usage = usage;
    auto &s = buffers[id];
    s.buffer.size = bytes;
    OK(vkCreateBuffer(device, &ci, nullptr, &s.buffer.handle));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, s.buffer.handle, &req);
    s.mem = reserve(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                    id);
    OK(vkBindBufferMemory(device, s.buffer.handle, s.mem, 0));
    if (data && integrated) {
        U offset = id == 3 ? 0 : id == 4 ? 80 : 92 + (id - 5) * 16;
        MUST(id >= 3 && id <= 8 && bytes <= sizeof uploaded - offset &&
             !memcmp(uploaded + offset, data, bytes));
        data = uploaded + offset;
    }
    if (data && !native) {
        void *p;
        OK(vkMapMemory(device, s.mem, 0, bytes, 0, &p));
        std::memcpy(p, data, bytes);
        vkUnmapMemory(device, s.mem);
    }
}
void createImage(Image &a, U w, U h) {
    a.w = w;
    a.h = h;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.extent = {w, h, 1};
    ci.format = VK_FORMAT_B8G8R8A8_UNORM;
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
               VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkSubresourceLayout plane{};
    VkImageDrmFormatModifierExplicitCreateInfoEXT linear{
        VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT};
    if (native) {
        linear.drmFormatModifierPlaneCount = 1;
        linear.pPlaneLayouts = &plane;
        plane.rowPitch = w * 4;
        ci.pNext = &linear;
        ci.tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
        ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ci.usage &= ~VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    if (integrated && !native && &a == &color)
        ci.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    OK(vkCreateImage(device, &ci, nullptr, &a.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device, a.image, &req);
    if (native) {
        VkImageSubresource sub{VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT, 0, 0};
        VkSubresourceLayout got{};
        vkGetImageSubresourceLayout(device, a.image, &sub, &got);
        MUST(got.rowPitch == 4 * w && !got.offset && req.size == h * got.rowPitch);
    }
    a.mem = reserve(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &a == &color ? 1 : 2);
    OK(vkBindImageMemory(device, a.image, a.mem, 0));
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.image = a.image;
    view.format = ci.format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    OK(vkCreateImageView(device, &view, nullptr, &a.view));
    VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fb.attachmentCount = 1;
    fb.pAttachments = &a.view;
    fb.width = w;
    fb.height = h;
    fb.layers = 1;
    fb.renderPass = pass;
    OK(vkCreateFramebuffer(device, &fb, nullptr, &a.fb));
}
void setup() {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &app;
    OK(vkCreateInstance(&ci, nullptr, &instance));
    U n = 0;
    OK(vkEnumeratePhysicalDevices(instance, &n, nullptr));
    MUST(n);
    std::vector<VkPhysicalDevice> physical(n);
    OK(vkEnumeratePhysicalDevices(instance, &n, physical.data()));
    for (auto dev : physical) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(dev, &props);
        if (offline && (!strstr(props.deviceName, "750") || !strstr(props.deviceName, "Turnip")))
            continue;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU)
            continue;
        std::printf("%s %s\n", offline ? "Record only" : "Execute", props.deviceName);
        gpu = dev;
        break;
    }
    MUST(gpu);
    vkGetPhysicalDeviceMemoryProperties(gpu, &memory);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, nullptr);
    std::vector<VkQueueFamilyProperties> families(n);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, families.data());
    family = 0;
    while (family < n && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
        family++;
    MUST(family < n);
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    const float priority = 1;
    qi.pQueuePriorities = &priority;
    qi.queueFamilyIndex = family;
    qi.queueCount = 1;
    VkPhysicalDeviceFeatures features{};
    features.robustBufferAccess = true;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dc.queueCreateInfoCount = 1;
    dc.pQueueCreateInfos = &qi;
    dc.pEnabledFeatures = &features;
    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR capture{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
    const char *ext[] = {VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME,
                         VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME};
    VkPhysicalDeviceBufferDeviceAddressFeatures bda{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
    if (native) {
        bda.bufferDeviceAddress = bda.bufferDeviceAddressCaptureReplay = true;
        capture.pNext = &bda;
    }
    if (offline) {
        dc.ppEnabledExtensionNames = ext;
        dc.enabledExtensionCount = native ? 2 : 1;
        capture.pipelineExecutableInfo = true;
        dc.pNext = &capture;
    }
    OK(vkCreateDevice(gpu, &dc, nullptr, &device));
    vkGetDeviceQueue(device, family, 0, &queue);
    VkAttachmentDescription attach{};
    attach.format = VK_FORMAT_B8G8R8A8_UNORM;
    attach.samples = VK_SAMPLE_COUNT_1_BIT;
    attach.loadOp = integrated ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    if (integrated)
        attach.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attach.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attach.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attach.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference ref{0, attach.finalLayout};
    VkSubpassDescription sub{};
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    ri.attachmentCount = 1;
    ri.pAttachments = &attach;
    ri.subpassCount = 1;
    ri.pSubpasses = &sub;
    OK(vkCreateRenderPass(device, &ri, nullptr, &pass));
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.queueFamilyIndex = family;
    OK(vkCreateCommandPool(device, &cpi, nullptr, &pool));
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = pool;
    ai.commandBufferCount = 1;
    OK(vkAllocateCommandBuffers(device, &ai, &cmd));
    VkDescriptorPoolSize caps[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4},
                                   {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2},
                                   {VK_DESCRIPTOR_TYPE_SAMPLER, 2}};
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = 2;
    dpi.poolSizeCount = 3;
    dpi.pPoolSizes = caps;
    OK(vkCreateDescriptorPool(device, &dpi, nullptr, &descriptors));
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    OK(vkCreateSampler(device, &si, nullptr, &sampler));
    createImage(color, imageW, imageH);
    createImage(source, integrated ? imageW : 2, integrated ? imageH : 2);
}
void acquire() {
    VkImageMemoryBarrier b[2]{};
    for (U i = 0; i < 2; i++) {
        auto &v = b[i];
        v.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        v.srcQueueFamilyIndex = v.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        v.image = i ? source.image : color.image;
        v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        v.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        v.dstQueueFamilyIndex = family;
        v.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        v.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        v.newLayout =
            i ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        v.dstAccessMask =
            i ? VK_ACCESS_SHADER_READ_BIT
              : VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         0, 0, nullptr, 0, nullptr, 2, b);
}
void restoreBackground() {
    // Simulate the previously initialized primary with a GPU fill.
    // Both the good and intentionally corrupt paths use the same LOAD pass.
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = color.image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, nullptr, 0, nullptr, 1, &b);
    VkClearColorValue bg{};
    bg.float32[2] = erase ? 0.f : 1.f;
    bg.float32[3] = 1;
    vkCmdClearColorImage(cmd, color.image, b.newLayout, &bg, 1, &b.subresourceRange);
    b.oldLayout = b.newLayout;
    b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr,
                         1, &b);
}
void releaseExternal() {
    VkImageMemoryBarrier b[2]{};
    for (U i = 0; i < 2; i++) {
        auto &v = b[i];
        v.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        v.srcQueueFamilyIndex = family;
        v.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        v.image = i ? source.image : color.image;
        v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        v.oldLayout =
            i ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        v.srcAccessMask = i ? VK_ACCESS_SHADER_READ_BIT : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        v.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
}
void begin(const Image &a) {
    VkClearValue clear{};
    clear.color.float32[2] = clear.color.float32[3] = 1;
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = pass;
    bi.framebuffer = a.fb;
    bi.renderArea.extent = {a.w, a.h};
    bi.clearValueCount = 1;
    bi.pClearValues = &clear;
    // The producer writes all four quadrants, its initial contents are
    // irrelevant. Set an explicit initial layout when sharing the LOAD pass.
    if (integrated && &a == &source) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = source.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        b.dstAccessMask =
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &b);
    }
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
}
void end(const Image &a, bool sample) {
    vkCmdEndRenderPass(cmd);
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = a.image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    b.dstAccessMask = sample ? VK_ACCESS_SHADER_READ_BIT : VK_ACCESS_TRANSFER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    b.newLayout =
        sample ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         sample ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                : VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &b);
}
void inspect(VkPipeline pipeline) {
    auto list = reinterpret_cast<PFN_vkGetPipelineExecutablePropertiesKHR>(
        vkGetDeviceProcAddr(device, "vkGetPipelineExecutablePropertiesKHR"));
    auto query = reinterpret_cast<PFN_vkGetPipelineExecutableStatisticsKHR>(
        vkGetDeviceProcAddr(device, "vkGetPipelineExecutableStatisticsKHR"));
    MUST(list && query);
    VkPipelineInfoKHR key{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR, nullptr, pipeline};
    U n = 0;
    OK(list(device, &key, &n, nullptr));
    MUST(n && n < 16);
    std::vector<VkPipelineExecutablePropertiesKHR> props(
        n, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
    OK(list(device, &key, &n, props.data()));
    U mask = 0;
    for (U i = 0; i < n; i++) {
        VkPipelineExecutableInfoKHR which{VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR, nullptr,
                                          pipeline, i};
        U count = 0;
        OK(query(device, &which, &count, nullptr));
        MUST(count && count < 512);
        std::vector<VkPipelineExecutableStatisticKHR> stats(
            count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
        OK(query(device, &which, &count, stats.data()));
        for (auto &v : stats)
            if (!strcmp(v.name, "Instruction Count") &&
                v.format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR && v.value.u64)
                mask |= props[i].stages;
    }
    MUST((mask & 17) == 17);
    std::puts("PASS A750 linked VS+PS. No hardware execution.");
}
void verify(bool negative) {
    VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    s.commandBufferCount = 1;
    s.pCommandBuffers = &cmd;
    VkFence f;
    VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    OK(vkCreateFence(device, &info, nullptr, &f));
    OK(vkQueueSubmit(queue, 1, &s, f));
    OK(vkWaitForFences(device, 1, &f, true, 5000000000ull));
    vkDestroyFence(device, f, nullptr);
    void *p = nullptr;
    OK(vkMapMemory(device, buffers[9].mem, 0, imageW * imageH * 4, 0, &p));
    U wrong = 0, outside = 0, opaque = 0;
    for (U y = 0; y < imageH; y++)
        for (U x = 0; x < imageW; x++) {
            U expected = 0xff0000ff;
            if (integrated) {
                if (x >= 180 && x < 1260 && y >= 240 && y < 2960)
                    expected = 0xff00007f | (x >= 720 ? 0x800000 : 0) | (y >= 1600 ? 0x8000 : 0);
                if (x >= 450 && x < 1170 && y >= 1000 && y < 2200)
                    expected = y < 1600 ? 0xff000000 : 0xff00ff00;
            } else if (x >= 8 && x < 56 && y >= 4 && y < 44)
                expected = 0xff00007f | (x >= 32 ? 0x800000 : 0) | (y >= 24 ? 0x8000 : 0);
            if (!integrated && x >= 20 && x < 52 && y >= 16 && y < 32)
                expected = y < 24 ? 0xff000000 : 0xff00ff00;
            U actual = static_cast<const U *>(p)[y * imageW + x];
            if (integrated && actual != expected) {
                if (x < 180 || x >= 1260 || y < 240 || y >= 2960)
                    outside++;
                if (x >= 450 && x < 1170 && y >= 1000 && y < 2200)
                    opaque++;
            }
            if (expected != actual && !wrong++)
                std::printf("first mismatch %u,%u %08x expected %08x\n", x, y, actual, expected);
        }
    vkUnmapMemory(device, buffers[9].mem);
    if (erase) {
        // The first quad is translucent. Erasing its destination also
        // changes its blend, except where the second opaque quad covers it.
        MUST(outside == imageW * imageH - 1080 * 2720 && !opaque &&
             wrong == imageW * imageH - 720 * 1200);
        std::printf("PASS lost background: %u outside, %u blended, %u opaque mismatches\n", outside,
                    wrong - outside, opaque);
    } else if (negative) {
        MUST(wrong == 512);
        std::printf("PASS stale pixel constants detected at %u pixels\n", wrong);
    } else {
        MUST(!wrong);
        std::printf("PASS %u BGRA pixels, two D3D11 draws, %u verification bytes\n",
                    imageW * imageH, 4 * imageW * imageH);
    }
}
} // namespace
int main(int argc, char **argv) {
    bool link = argc > 1 && !strcmp(argv[1], "--link");
    native = argc > 1 && !strcmp(argv[1], "--native");
    erase = argc > 1 && !strcmp(argv[1], "--erase");
    integrated = native || erase || (argc > 1 && !strcmp(argv[1], "--integrated"));
    imageW = integrated ? 1440 : W;
    imageH = integrated ? 3200 : H;
    if (integrated)
        request();
    offline = native || link || (argc > 1 && !strcmp(argv[1], "--offline"));
    bool negative = argc > 1 && !strcmp(argv[1], "--stale");
    setup();
    g::Compiled modules[2]{};
    g::Cached programs[1]{};
    g::Backend backend{};
    backend.stages = modules;
    backend.capacity = 2;
    backend.programs = programs;
    backend.slots = 1;
    auto &c = backend.context;
    c.device = device;
    c.pass = pass;
    c.robustFetch = true;
    for (U i = 0; i < 2; i++) {
        Source input{};
        MUST(fread(&input, sizeof input, 1, stdin) == 1 && input.words <= maxWords);
        std::vector<U> tokens(input.words);
        MUST(fread(tokens.data(), 4, input.words, stdin) == input.words);
        Module result{};
        MUST(backend.compile(input, tokens.data(), result) && result.id == i + 1);
    }
    if (link) {
        Draw d{};
        d.vs = 1;
        d.ps = 2;
        d.topology = 4;
        d.cull = 1;
        d.blend.mask = 15;
        MUST(fread(&d.layout.count, 4, 1, stdin) == 1 && d.layout.count <= 32);
        U size = 0;
        for (U i = 0; i < d.layout.count; i++) {
            U loc, n;
            MUST(fread(&loc, 4, 1, stdin) == 1 && fread(&n, 4, 1, stdin) == 1 && loc < 32 && n &&
                 n <= 4);
            constexpr U formats[] = {0, 41, 16, 6, 2};
            d.layout.list[i] = {0, size, formats[n], 0, loc};
            size += 4 * n;
        }
        d.vertex[0].stride = size;
        MUST(fgetc(stdin) == EOF);
        for (auto &m : modules) {
            auto add = [&](U bits, Bind type, U base) {
                for (U i = 0; i < 32; i++)
                    if (bits & (1u << i)) {
                        MUST(d.size < 2 * maxBindings);
                        d.bindings[d.size++].binding = binding(m.stage, type, base + i);
                    }
            };
            auto &use = m.module.used;
            add(use.constants, Bind::Constant, 0);
            add(use.samplers, Bind::Sampler, 0);
            for (U i = 0; i < 4; i++)
                add(use.images[i], Bind::Image, i * 32);
        }
        c.flags = VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR;
        c.owner = modules;
        c.shader = [](void *o, U id) { return static_cast<g::Compiled *>(o)[id - 1].handle; };
        g::Program program{};
        MUST(g::build(c, d, program));
        inspect(program.handle);
        g::dispose(device, program);
        MUST(backend.release(1) && backend.release(2));
    } else {
        Draw draws[2];
        if (integrated) {
            Codec reader{captured.payload, 0, false};
            for (auto &d : draws)
                MUST(reader.draw(d));
            MUST(reader.pos == captured.payload.size);
        } else
            MUST(fread(draws, sizeof draws, 1, stdin) == 1);
        MUST(fgetc(stdin) == EOF);
        const float vb[] = {0, 0, 0, 0, -1, 1, 0, 0, 1, 1, 1, 0, -1, -1, 0, 1, 1, -1, 1, 1};
        const unsigned short ib[] = {0, 0, 1, 2, 3, 4};
        buffer(3, sizeof vb, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vb);
        buffer(4, sizeof ib, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, ib);
        constexpr float q = 128.f / 255.f;
        const float constants[][4] = {
            {1, 1, 0, 0}, {q, q, 0, q}, {.5f, .5f, .125f, 0}, {0, 1, 0, 1}};
        for (U i = 0; i < 4; i++)
            buffer(5 + i, 16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, constants[i]);
        if (!native)
            buffer(9, imageW * imageH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, nullptr);

        c.buffer = [](void *, U id) {
            return actual(id) < 10 ? buffers[actual(id)].buffer : g::Buffer{};
        };
        c.sample = [](void *, U id) { return actual(id) == 2 ? source.view : nullptr; };
        c.sampler = [](void *, const Sampler &s) {
            return !s.filter && s.u == 3 && s.v == 3 && s.w == 3 ? sampler : nullptr;
        };
        if (offline)
            c.flags = VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR;
        backend.batch = {cmd, descriptors, 1, imageW, imageH};
        backend.signal = 41;
        auto &program = programs[0].program;
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        OK(vkBeginCommandBuffer(cmd, &bi));
        if (native)
            acquire();
        else {
            begin(source);
            for (U y = 0; y < 2; y++)
                for (U x = 0; x < 2; x++) {
                    VkClearAttachment a{};
                    a.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                    a.clearValue.color.float32[0] = float(x);
                    a.clearValue.color.float32[1] = float(y);
                    a.clearValue.color.float32[3] = 1;
                    U w = source.w / 2, h = source.h / 2;
                    VkClearRect r{{{int(x * w), int(y * h)}, {w, h}}, 0, 1};
                    vkCmdClearAttachments(cmd, 1, &a, 1, &r);
                }
            end(source, true);
            if (integrated)
                restoreBackground();
        }
        begin(color);
        MUST(backend.submit(draws[0]) && g::matches(program, draws[1], pass));
        MUST(!backend.close() && !backend.retire(42));
        auto bad = draws[0];
        bad.cull = 2;
        MUST(!backend.submit(bad)); // single pipeline slot is still in flight
        bad = draws[0];
        bad.ps++;
        MUST(!g::matches(program, bad, pass));
        bad = draws[0];
        bad.bindings[0].allocation = 99;
        MUST(!backend.submit(bad));
        bad = draws[0];
        bad.size--;
        MUST(!backend.submit(bad));
        c.robustFetch = false;
        MUST(!backend.submit(draws[1]));
        c.robustFetch = true;
        if (negative) {
            for (U i = 0; i < draws[1].size; i++)
                if (draws[1].bindings[i].allocation == 8)
                    draws[1].bindings[i].allocation = 6;
        }
        MUST(backend.submit(draws[1]) && backend.created == 1 && backend.reused);
        MUST(backend.release(1) && backend.release(2) && !backend.release(1));
        MUST(!backend.submit(draws[1]) && !backend.close());
        if (native) {
            vkCmdEndRenderPass(cmd);
            releaseExternal();
        } else {
            end(color, false);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {imageW, imageH, 1};
            vkCmdCopyImageToBuffer(cmd, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   buffers[9].buffer.handle, 1, &copy);
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                                 1, &barrier, 0, nullptr, 0, nullptr);
        }
        OK(vkEndCommandBuffer(cmd));
        if (offline) {
            inspect(program.handle);
            std::puts("PASS 2 draws recorded");
            std::fflush(stdout);
            // The no-op DRM recorder terminates after intercepting the
            // submission. Never submit a system input sample here.
            if (std::getenv("ZORN_CAPTURE_SYNTHETIC")) {
                MUST(std::getenv("LD_PRELOAD") &&
                     std::strstr(std::getenv("LD_PRELOAD"), "libfreedreno_noop_drm_shim.so"));
                VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
                submit.commandBufferCount = 1;
                submit.pCommandBuffers = &cmd;
                OK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
                OK(vkQueueWaitIdle(queue));
                MUST(false);
            }
        } else
            verify(negative);
    }
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroyDescriptorPool(device, descriptors, nullptr);
    MUST((link || backend.retire(41)) && backend.close());
    vkDestroySampler(device, sampler, nullptr);
    for (auto &r : buffers)
        if (r.mem) {
            vkDestroyBuffer(device, r.buffer.handle, nullptr);
            vkFreeMemory(device, r.mem, nullptr);
        }
    for (auto a : {source, color}) {
        vkDestroyFramebuffer(device, a.fb, nullptr);
        vkDestroyImageView(device, a.view, nullptr);
        vkDestroyImage(device, a.image, nullptr);
        vkFreeMemory(device, a.mem, nullptr);
    }
    vkDestroyRenderPass(device, pass, nullptr);
    vkDestroyDevice(device, nullptr);
    vkDestroyInstance(instance, nullptr);
}
