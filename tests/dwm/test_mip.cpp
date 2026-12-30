// Independent check against local Turnip running on the A750 DRM shim.
// No queue submission. Relocate the dummy image VA using the base-level view.
#include "../../src/dwm/mip.h"
#include "../../src/dwm/state.h"
#include <vulkan/vulkan.h>
#include <cassert>
#include <cstdio>
#include <algorithm>
using namespace zorn;
int main() {
    VkInstance instance;
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ic.pApplicationInfo = &app;
    assert(!vkCreateInstance(&ic, nullptr, &instance));
    VkPhysicalDevice pd;
    U n = 1;
    assert(!vkEnumeratePhysicalDevices(instance, &n, &pd));
    float priority = 1;
    VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    q.queueCount = 1;
    q.pQueuePriorities = &priority;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dc.queueCreateInfoCount = 1;
    dc.pQueueCreateInfos = &q;
    const char *ext = VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME;
    dc.enabledExtensionCount = 1;
    dc.ppEnabledExtensionNames = &ext;
    VkDevice d;
    assert(!vkCreateDevice(pd, &dc, nullptr, &d));
    auto get = PFN_vkGetDescriptorEXT(vkGetDeviceProcAddr(d, "vkGetDescriptorEXT"));
    assert(get);
    for (U f : {0u, 1u, 4u, 5u, 16u, 17u, 20u, 21u}) {
        VkSamplerCreateInfo cfg{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        cfg.magFilter = f & 4 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        cfg.minFilter = f & 16 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        cfg.mipmapMode = f & 1 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        cfg.addressModeU = cfg.addressModeV = cfg.addressModeW =
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        cfg.minLod = 1.5f;
        cfg.maxLod = 9.25f;
        VkSampler samp;
        assert(!vkCreateSampler(d, &cfg, nullptr, &samp));
        U ref[16]{};
        VkDescriptorGetInfoEXT desc{VK_STRUCTURE_TYPE_DESCRIPTOR_GET_INFO_EXT};
        desc.type = VK_DESCRIPTOR_TYPE_SAMPLER;
        desc.data.pSampler = &samp;
        get(d, &desc, sizeof ref, ref);
        desktop::Sampler s{f, 3, 3, 3, 0, 0, (384u << 20) | (2368u << 8)};
        assert(s.valid() && ref[0] == s.word0() && ref[1] == s.word1() && ref[2] == s.word2() &&
               !ref[3]);
        vkDestroySampler(d, samp, nullptr);
    }
    U cases = 0;
    for (U format : {87u, 28u})
    for (const VkExtent3D size : {VkExtent3D{1024, 3, 1},
                                  {1024, 512, 1},
                                  {1025, 677, 1},
                                  {1440, 3200, 1},
                                  {63, 32, 1},
                                  {1, 2048, 1},
                                  {8192, 1, 1}}) {
        VkImageCreateInfo c{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        c.imageType = VK_IMAGE_TYPE_2D;
        c.format = format == 87 ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
        c.extent = size;
        c.mipLevels = 32 - __builtin_clz(std::max(size.width, size.height));
        c.arrayLayers = 1;
        c.samples = VK_SAMPLE_COUNT_1_BIT;
        c.tiling = VK_IMAGE_TILING_LINEAR;
        c.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
        VkImage image;
        assert(!vkCreateImage(d, &c, nullptr, &image));
        wd::Header h{wd::resourceMagic,
                     size.width,
                     size.height,
                     wd::mipPitch(size.width),
                     format,
                     c.mipLevels,
                     wd::mipImage,
                     0,
                     0};
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(d, image, &req);
        assert(wd::validHeader(h) && wd::storageBytes(h) == req.size);
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = __builtin_ctz(req.memoryTypeBits);
        VkDeviceMemory mem;
        assert(!vkAllocateMemory(d, &alloc, nullptr, &mem));
        assert(!vkBindImageMemory(d, image, mem, 0));
        Fence base = 0;
        U invalid[16]{};
        assert(!desktop::adreno::mipDescriptor(invalid, h, 0, 1, c.mipLevels));
        assert(!desktop::adreno::mipDescriptor(invalid, h, 0xfffff000, 0, c.mipLevels));
        for (U i = 0; i < c.mipLevels; ++i) {
            VkSubresourceLayout sub;
            VkImageSubresource f{VK_IMAGE_ASPECT_COLOR_BIT, i, 0};
            vkGetImageSubresourceLayout(d, image, &f, &sub);
            auto m = wd::level(h.w, h.h, i);
            assert(sub.offset == m.offset && sub.rowPitch == m.pitch);
            for (U count = 1; count <= h.stride - i; ++count) {
                VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
                vc.image = image;
                vc.viewType = VK_IMAGE_VIEW_TYPE_2D;
                vc.format = c.format;
                vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, i, count, 0, 1};
                VkDescriptorImageInfo info{};
                info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                assert(!vkCreateImageView(d, &vc, nullptr, &info.imageView));
                VkDescriptorGetInfoEXT desc{VK_STRUCTURE_TYPE_DESCRIPTOR_GET_INFO_EXT};
                desc.type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                desc.data.pSampledImage = &info;
                U ref[16]{}, actual[16]{};
                get(d, &desc, sizeof ref, ref);
                Fence address = (Fence(ref[5] & 0x1ffffu) << 32) | ref[4];
                if (i == 0 && count == 1)
                    base = address;
                assert(!(base & 4095) && address >= base && address - base < req.size);
                ref[4] = U(address - base);
                ref[5] &= ~0x1ffffu;
                assert(desktop::adreno::mipDescriptor(actual, h, 0, i, count));
                for (U j = 0; j < 16; ++j)
                    if (ref[j] != actual[j]) {
                        fprintf(stderr, "%ux%u first=%u count=%u word%u TU=%08x ours=%08x\n", h.w,
                                h.h, i, count, j, ref[j], actual[j]);
                        return 1;
                    }
                ++cases;
                vkDestroyImageView(d, info.imageView, nullptr);
            }
        }
        vkDestroyImage(d, image, nullptr);
        vkFreeMemory(d, mem, nullptr);
    }
    vkDestroyDevice(d, nullptr);
    vkDestroyInstance(instance, nullptr);
    printf(
        "PASS 8 samplers and %u A750 linear BGRA + RGBA mip SRVs, layouts, all 16 descriptor words vs Turnip\n",
        cases);
}
