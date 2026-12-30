#pragma once
#include "batch.h"
#include "../packets.h"
#include "../scheduler/slice.h"
#include "ir3/compile.h"
namespace zorn::desktop::adreno {
// This interface is private to the trusted compiler and command worker.
// The rendering DDI never carries a pointer to a Binary or a device VA.
struct Binary {
    a750_layout state;
    binary_info info;
};
static_assert(sizeof(Binary) == 440);
constexpr bool exportRegister(U id) { return id < 512 && (id & 255) < 252; }
constexpr bool secondExport(const a750_layout &ps) {
    return exportRegister((ps.color >> 16) - 1);
}
struct Program {
    const Binary *binary;
    const U *code;
    U bytes;
};
struct Inputs {
    U objects;
    const wd::Header *headers[limit];
    U addresses[limit];
    U count;
    struct Item {
        U id;
        Program program;
    } items[16];
};
struct PixelInputs {
    U control, interp, face, ijDisable;
};
// A7xx SP_PS_CNTL_1 counts live scalar destinations after register
// allocation. IR3 sysval_in includes inputs subsequently optimized away.
constexpr PixelInputs pixelInputs(const a750_layout &p) {
    constexpr U invalid = 252;
    U count = (p.face != invalid) + 4u * (p.coord != invalid);
    U interp = p.coord == invalid ? 0 : 15u << 6;
    constexpr U indices[] = {0, 2, 1, 4, 5, 6}; // center RHW is rejected by valid()
    for (U i = 0; i < 6; i++) {
        if (p.ij[indices[i]] != invalid) {
            interp |= 1u << i;
            count += 2;
        }
    }
    return {0x300u | count, interp, p.face == invalid ? 0u : 4u,
            p.ij[0] == invalid ? 8u : 0u};
}
struct Routes {
    U n, components, psize;
    U outputs[16], offsets[8], occupied[4], flat[8];
};
struct Scratch {
    List list;
    Draw draw;
    Inputs inputs;
    U uploaded[16];
    Routes routes;
};
bool connect(Routes &, const a750_layout &, const a750_layout &);
bool valid(const Program &, Stage);
U record(Scratch &, U entry, volatile U *dest, U words,const g267::Cut *cut=nullptr);
} // namespace zorn::desktop::adreno
