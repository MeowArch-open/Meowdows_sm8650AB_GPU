#pragma once
typedef struct {
    ULONG goal, error, detail, gx, busy, fence, fsr, gf, fault, intno, protect;
    ULONG shadow, wcp, wrb, clean, rp, wp, status, irq, draws, cycles, valid;
    ULONG hash, center, corner, ticks,phase;
    ULONG pixels[256*256];
} RESULT131;
