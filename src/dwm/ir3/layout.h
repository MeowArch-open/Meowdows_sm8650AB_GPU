#pragma once
#include <stdint.h>
// Address-independent information kept beside a compiled A750 stage.
// Hardware fields here are derived by the compiler, not by a DDI caller.
struct a750_layout {
    uint32_t instructions, constants, private_bytes, immediate_words;
    // flags[31:16] identify typed buffer SRVs reflected by the compiler.
    uint32_t full_regs, half_regs, branches, flags;
    uint32_t attributes, fetch[32]; // VFD writes for each D3D input location
    // PS color holds RT0 in bits 0..15 and (RT1 + 1) in bits 16..31.
    // Zero in the upper half preserves the old single-output layout.
    uint32_t position, color, vertex, instance, coord, face;
    uint32_t ij[7], bary, varyings, clip, cull, clip_reg[2];
    uint32_t prefetch_count, prefetch[4];
    // Low four bits are the enabled components. Bits 8..15 carry a VS
    // register or a PS input offset. Bit 16 records flat interpolation.
    uint32_t interface_slots[32];
    uint32_t sysval_count, point_size;
};
enum a750_feature {
    A750_MERGED = 1,
    A750_DOUBLE = 2,
    A750_EARLY = 4,
    A750_LOD = 8,
    A750_KILL = 16,
    A750_QUAD_END = 32,
    A750_COORD = 64
};
