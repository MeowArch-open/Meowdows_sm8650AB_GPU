#pragma once
// Host-only readback and an independent, single-canvas reference. Never link
// this executable or the Vulkan test backend into the Windows driver.
#include "vk_graphics.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>

using namespace zorn;
using Canvas = std::vector<U>;

static void reference(Canvas &out, U pitch, const Edit &e) {
    auto r = e.to;
    if (e.kind == Kind::Scroll) {
        Canvas prev = out;
        for (U y = 0; y < r.h; y++)
            for (U x = 0; x < r.w; x++)
                out[(r.y + y) * pitch + r.x + x] = prev[(e.sy + y) * pitch + e.sx + x];
        return;
    }
    for (U y = 0; y < r.h; y++)
        for (U x = 0; x < r.w; x++) {
            U &pixel = out[(r.y + y) * pitch + r.x + x];
            if (e.kind == Kind::Fill) {
                U c = e.rgba;
                pixel = (c & 0xff00ff00u) | ((c & 255u) << 16) | ((c >> 16) & 255u);
                continue;
            }
            assert(e.kind == Kind::Over);
            U a = 85 * (((x + e.sx) / 7 + (y + e.sy) / 5) % 4);
            auto channel = [&](U from, U shift) {
                return (from + (((pixel >> shift) & 255) * (255 - a) + 127) / 255) << shift;
            };
            pixel = channel(a / 17, 0) | channel(a / 5, 8) | channel(a, 16) | channel(a, 24);
        }
}

struct Verifier {
    VkGraph &g;
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    VkFence done{};
    VkDeviceSize bytes;
    explicit Verifier(VkGraph &gpu) : g(gpu), bytes(4ull * g.extent.width * g.extent.height) {
        VkBufferCreateInfo b = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        b.size = slots * bytes;
        b.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        CHECK_VK(vkCreateBuffer(g.device, &b, nullptr, &buffer));
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(g.device, buffer, &req);
        memory =
            g.allocate(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        CHECK_VK(vkBindBufferMemory(g.device, buffer, memory, 0));
        VkFenceCreateInfo f = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        CHECK_VK(vkCreateFence(g.device, &f, nullptr, &done));
    }
    ~Verifier() {
        vkDestroyFence(g.device, done, nullptr);
        vkDestroyBuffer(g.device, buffer, nullptr);
        vkFreeMemory(g.device, memory, nullptr);
    }
    void check(Chain &chain, const Canvas expected[slots], bool inject) {
        U detected = 0;
        auto cmd = g.begin(slots);
        for (U i = 0; i < slots; i++) {
            assert(chain.storage[i].held);
            g.transition(cmd, i, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            VkBufferImageCopy c = {};
            c.bufferOffset = bytes * i;
            c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            c.imageExtent = {g.extent.width, g.extent.height, 1};
            vkCmdCopyImageToBuffer(cmd, g.image[i].handle, g.image[i].state, buffer, 1, &c);
        }
        VkMemoryBarrier barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                             &barrier, 0, nullptr, 0, nullptr);
        g.send(cmd, done);
        CHECK_VK(vkWaitForFences(g.device, 1, &done, VK_TRUE, 10000000000ull));
        assert(completed(chain, g.last));
        void *data;
        CHECK_VK(vkMapMemory(g.device, memory, 0, bytes * slots, 0, &data));
        for (U slot = 0; slot < slots; slot++) {
            auto actual = static_cast<const U *>(data) + slot * (bytes / 4);
            Fence version = chain.storage[slot].version;
            for (U i = 0; i < bytes / 4; i++)
                if (actual[i] != expected[slot][i]) {
                    // Slot 0 repairs from the incomplete slot 1. Slot 2 still
                    // has the correct original pixel from frame 3.
                    if (inject && ((version == 4 && slot == 1) || (version == 5 && slot == 0)) &&
                        i == bytes / 4 - 3 && actual[i] == 0xff003366 &&
                        expected[slot][i] == 0xff322010) {
                        ++detected;
                        continue;
                    }
                    fprintf(stderr, "FAIL frame %llu slot %u at %u,%u got %08x expected %08x\n",
                            version, slot, i % chain.width, i / chain.width, actual[i],
                            expected[slot][i]);
                    exit(1);
                }
            assert(release(chain, slot, version));
        }
        assert(detected == (inject ? 2u : 0u));
        vkUnmapMemory(g.device, memory);
        assert(drained(chain));
        CHECK_VK(vkResetFences(g.device, 1, &done));
        CHECK_VK(vkResetCommandPool(g.device, g.pool, 0));
    }
};
