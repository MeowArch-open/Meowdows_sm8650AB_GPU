#pragma once
#include "frames.h"
namespace zorn::pm4 {
// One private 2 MiB CB0 branch, separate from the firmware and VidMm.
// Offsets in this header are bytes. Ring and IB lengths are DWORDs.
constexpr U base = 0x24000000, branchIndex = base >> 21;
constexpr U slotStart = 0x40000, stride = 0x80000, primary = 0x1000;
constexpr U secondary = 0x20000, state = 0x48000, recordSize = 0x800;
constexpr U milestones = slotStart + slots * stride, arenaBytes = milestones + 4096;
constexpr U planeBytes = 1440 * 3200 * 4;
constexpr U slotBase(U i) {
    return slotStart + i * stride;
}
static_assert(arenaBytes <= 0x200000 && secondary + maxOps * recordSize <= state &&
              state + maxOps * recordSize <= stride && primary + maxOps * 312 * 4 <= secondary);
struct Program {
    volatile U *cpu;
    U width, height;
};
// Fresh cleared storage only. The common data must stay resident for the
// lifetime of the hardware context, including CP_SET_AMBLE references.
bool initialize(Program &, volatile U *storage, U w, U h);
// The default texture is va[layer]. Additional sources are pinned and checked
// by the owner of the queue. One private descriptor per texture per flight.
struct Inputs {
    U count;
    U addresses[textureLimit];
    struct Extent {
        U w, h, pitch;
    } sizes[1 + textureLimit]{};
    // Trusted KMD allocation formats. Bit 0 is the destination, then sources.
    U rgbaMask = 0;
    // A homogeneous A8 transfer has no RGBA lane bits. Keep the embedded
    // queue layout identical across driver and firmware diagnostics.
    static constexpr U alphaBit = 1u << 31;
    bool alphaOnly() const { return rgbaMask == alphaBit; }
};
static_assert(sizeof(Inputs) == 84 && textureLimit < 30);
// Encode using trusted, pinned device addresses. No addresses in Edit.
U encode(const Program &, U index, const U (&imagesVA)[images], const Batch &,
         const Inputs &inputs = {}, const Change *update = nullptr);
// A system command names one output, zero or more immutable inputs, and
// no private swapchain or scratch storage. Only the kernel resolves VAs.
U encodeSurface(const Program &, U slot, U target, const Inputs &, const Op *, U count);
} // namespace zorn::pm4

namespace zorn::pm4 {
// Share only the calibrated 3D pass setup/resolve and the global amble with
// the panel path. The caller owns the complete dynamic state and draw list.
constexpr U passHead = 136, passWords = 312;
bool graphicsPass(volatile U *packet, U entry, U target, U pitch, U width, U height, U nestedWords,
                  U format = 87);
} // namespace zorn::pm4

// The KMD has already validated both byte ranges and pinned disjoint objects.
namespace zorn::pm4 {
U bufferBlit(volatile U *out, U room, U dst, U src, U bytes);
}
