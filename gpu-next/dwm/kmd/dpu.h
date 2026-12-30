#pragma once
// The display walks a different address space from Adreno. Only the two
// inactive/active frame pairs below can ever refer to VidMm-owned PFNs.
namespace zorn::desktop::mini::dpu {
using Word = unsigned int;
using Pte = unsigned long long;
constexpr Word pages = 4500, stride = 5760, frame = pages * 4096;
constexpr Word low = 0x80000000, gop = 0xfc400000;
constexpr Word displayLayers=8;
constexpr Word alias(Word slot, Word layer) { return 0x20000000 + (slot * displayLayers + layer) * 0x02000000; }
static_assert(alias(1,displayLayers-1)+frame<=0x40000000);
constexpr Word maxPages=4625, leaves=(maxPages+511)/512;
constexpr Word tableCount = 4 + 30 + 2 * displayLayers * leaves;
struct Tables {
    Pte table[tableCount][512];
    Word used, first[2 * displayLayers];
    Pte base;
    bool start(Pte physical) {
        if (physical < low || (physical & 4095) || physical > (1ull << 36) - sizeof(Tables))
            return false;
        base = physical;
        used = 1;
        for (auto &slot : first)
            slot = 0;
        for (auto &page : table)
            for (auto &p : page)
                p = 0;
        return true;
    }
    Pte *descend(Pte &entry) {
        if (!entry) {
            if (used >= tableCount)
                return nullptr;
            entry = (base + 4096 * used++) | 3;
        }
        auto index = (entry - base) >> 12;
        return index < used && index && (entry & 4095) == 3 ? table[index] : nullptr;
    }
    Pte *leaf(Word va) {
        auto a = descend(table[0][va >> 30]);
        return a ? descend(a[(va >> 21) & 511]) : nullptr;
    }
    static constexpr Pte ro = (3ull << 53) | 0xfc3; // XN, nG, AF, ISH, RO, normal NC
    bool identity(Word va) {
        if ((va & 4095) || va < low || va > gop)
            return false;
        for (Word n = 0; n < pages;) {
            Pte *p = leaf(va);
            if (!p)
                return false;
            for (Word i = (va >> 12) & 511; i != 512 && n < pages; ++n, ++i, va += 4096) {
                if (p[i])
                    return false;
                p[i] = Pte(va) | ro;
            }
        }
        return true;
    }
    bool bind(Word va, const Word *pfns, Word count) {
        if (va < alias(0, 0) || va > alias(1, displayLayers-1) || (va & 0x1ffffff) || count > maxPages ||
            (count && !pfns))
            return false;
        for (Word i = 0; i < count; ++i)
            if (pfns[i] < (low >> 12) || pfns[i] >= (1u << 24) ||
                (Pte(pfns[i]) - (base >> 12)) < (sizeof(Tables) + 4095) / 4096)
                return false;
        // Retire by unlinking the ten level-2 entries. Never overwrite a
        // linked table. The caller completes TLBI before the slot is reused.
        auto &start = first[(va - alias(0, 0)) >> 25];
        auto l2 = descend(table[0][va >> 30]);
        if (!l2)
            return false;
        auto links = l2 + ((va >> 21) & 511);
        if (!start) {
            if (used + leaves > tableCount)
                return false;
            start = used;
            used += leaves;
        }
        if (!count) {
            for (Word k = 0; k < leaves; k++)
                links[k] = 0;
            return true;
        }
        for (Word k = 0; k < leaves; k++)
            if (links[k])
                return false;
        // Backing remains reserved per slot, but a narrow layer needs
        // only its own leaves. Unlinked leaves stay inaccessible. Fill
        // every entry of each newly reachable leaf, including its tail.
        const Word needed = (count + 511) / 512;
        for (Word k = 0; k < count; k += 512) {
            auto p = table[start + k / 512];
            for (Word j = 0; j < 512; ++j)
                p[j] = k + j < count ? (Pte(pfns[k + j]) << 12) | ro : 0;
        }
        for (Word k = 0; k < needed; k++)
            links[k] = (base + 4096 * (start + k)) | 3;
        return true;
    }
};
// 194 table pages plus one page of slot metadata, allocated by sizeof.
static_assert(sizeof(Tables) <= 195 * 4096);

// No global SMR/S2CR, CBAR, fault policy, secure or unrelated bank writes.
// Match the K80 nonsecure device-tree stream <0x1c00 2>. A firmware entry
// covering only 0x1c00 is also usable for an identity scan, not for aliases
// if another entry takes the second SID.
template <class IO> bool locate(IO &io, Word &index, Word &bank, Word &match) {
    if (io.gr(0x20) != 0x4c017e6b || io.gr(0x24) != 0x60000047 || (io.gr(0) & 9))
        return false;
    index = 107;
    for (Word i = 0; i < 107; ++i) {
        auto smr = io.gr(0x800 + 4 * i);
        if (!(smr >> 31))
            continue;
        Word mask = (smr >> 16) & 0x7fff;
        if ((smr ^ 0x1c00) & 0x7ffd & ~mask)
            continue;
        auto route = io.gr(0xc00 + 4 * i);
        match = smr;
        if (index != 107 || (smr != 0x80001c00 && smr != 0x80021c00) || route >= 71)
            return false;
        index = i;
        bank = route;
    }
    if (index == 107)
        return false;
    for (Word i = 0; i < 107; ++i) {
        if (i == index || !(io.gr(0x800 + 4 * i) >> 31))
            continue;
        if ((io.gr(0xc00 + 4 * i) & 0x300ff) == bank)
            return false;
    }
    return true;
}

struct Layer {
    Word base, pitch, src, dst, size;
    bool alpha; // Top stage, regardless of which pipe supplies it.
    bool below; // DMA0 below the full-screen VIG pair.
    unsigned short metaPages=0; // flag plane precedes the tiled data
    constexpr Word data() const {return base + Word(metaPages)*4096;}
    constexpr Word flags() const {return metaPages ? (pitch+4095)/4096*64 : 0;}
    constexpr Word format() const {return metaPages ? 0x800237ff : 0x237ff;}
    constexpr Word mode() const {return metaPages ? 0x80000001 : 0x80000000;}
};
// CTL stages 5 and 6, both mixers use global X. Swap only the three
// source fields for an underlay. The split VIG pair remains full-screen.
// One CTL flush includes both mixer updates, the routing and all source pipes.
constexpr Word dmaFlush = (1u << 11) | (3u << 6) | (1u << 17);
constexpr Word inherited = 0x100002d, dual = inherited | (6u << 18);
constexpr Word under = (inherited & ~63u) | 6u | (6u << 3) | (5u << 18);
// Same source stage, second SSPP. validate_split.py executes K80
// sde_hw_ctl_setup_blendstage and sde_hw_ctl_set_fetch_pipe_active.
constexpr Word dma1Flush = 1u << 12;
constexpr Word routing(Layer l, bool pair=false) {
    return (l.below ? under : dual) | (pair ? (l.below ? 5u : 6u) << 21 : 0u);
}
struct Parts {
    Layer left, right;
    bool pair;
};
// Coordinates are global. Keep the same validated read-only alias, source
// stride and pin for both crops. Never add a byte offset to the IOVA.
constexpr Parts parts(Layer l) {
    Word w=l.size&65535, x=l.dst&65535;
    if (w<=720 || x>704 || x+w<736 || x+w>1440)
        return {l,{},false};
    Word cut=720-x;
    Layer a=l, b=l;
    a.size-=w-cut;
    b.src+=cut;
    b.dst+=cut;
    b.size-=cut;
    return {a,b,true};
}
// CTL_FETCH_PIPE_ACTIVE is separate from CTL_LAYER and CTL_FLUSH.
// K80 sde_hw_ctl_set_fetch_pipe_active maps VIG0/1 -> bits 16/17,
// DMA0 -> bit 0. Only accept the inherited pair on entry.
constexpr Word fetch = 0xfc, inheritedFetch = 3u << 16, dualFetch = inheritedFetch | 1;
constexpr Word lowerOp = 0x68, stageOp = 0x80;
// K80 SDE rev a0000000, linear RGB at 1:1. Only DMA0, never the two
// firmware pipes or the shared VBIF. See gpu237/validate_qos.py.
struct FetchPolicy {
    static constexpr Word offsets[] = {0x60,0x64,0x74,0x78,0x134,0x6c};
    static constexpr Word rt[] = {0xffff,0xff00,0x44556666,0x00112233,9,1};
    Word saved[6];
    bool armed;
    template<class IO> void arm(IO &io) {
        if (armed)
            return;
        for (Word i=0; i<6; ++i)
            saved[i]=io.dma(offsets[i]);
        for (Word i=0; i<6; ++i)
            io.dma(offsets[i],rt[i]);
        armed=true;
    }
    template<class IO> Word mismatch(IO &io, bool compressed=false) const {
        Word mask=0;
        for (Word i=0; i<6; ++i)
            if (io.dma(offsets[i])!=(armed ? ((compressed && i==4) ? 15 : rt[i]) : saved[i]))
                mask|=1u<<i;
        return mask;
    }
    template<class IO> void restore(IO &io) {
        if (!armed)
            return;
        for (Word i=6; i; --i)
            io.dma(offsets[i-1],saved[i-1]);
        armed=false;
    }
};
// A validated live frame already owns the mixer and its fetch mask. Only
// source-pipe state changes on a same-layout flip. Coordinates are global.
constexpr bool compatible(Layer a, Layer b) {
    return a.metaPages==b.metaPages && a.pitch==b.pitch && a.size==b.size && a.alpha==b.alpha && a.below==b.below;
}
constexpr Word sources = (1u << 11) | 3;
template<class IO> void update(IO &io, Layer a, Layer b) {
    if (a.size!=b.size) {
        io.dma(0,b.size);
        io.dma(12,b.size);
        for (Word p=0x108; p<=0x128; p+=16)
            io.dma(p,b.size);
    }
    if (a.src!=b.src) io.dma(8,b.src);
    if (a.dst!=b.dst) io.dma(16,b.dst);
    io.dma(20,b.data());
    if (b.metaPages) io.dma(28,b.base);
}
struct Mixer {
    // K80 msm_drm.ko, sde_hw_sspp_setup_pe_config. OPMODE[31]
    // consumes software supplied dimensions, including the alpha plane.
    // Write the override last. All rectangles supported here are 1:1.
    static constexpr Word offsets[] = {0, 8, 12, 16, 20, 36, 48, 52,
        0x100, 0x104, 0x108, 0x110, 0x114, 0x118, 0x120, 0x124, 0x128, 56, 28, 40, 0x44, 0x48};
    static constexpr Word count = sizeof(offsets) / sizeof(Word);
    Word pipe[count], lm[2][2], lower[2][2];
    bool saved, active;
    template <class IO> bool save(IO &io) {
        if (io.dma(0x170) || io.dma(0x70))
            return false;
        for (Word i = 0; i < count; ++i)
            pipe[i] = io.dma(offsets[i]);
        for (Word i = 0; i < 2; ++i) {
            lm[i][0] = io.mix(i, stageOp);
            lm[i][1] = io.mix(i, stageOp + 4);
            lower[i][0] = io.mix(i, lowerOp);
            lower[i][1] = io.mix(i, lowerOp + 4);
            if (lm[i][0] == ~0u || lm[i][1] == ~0u ||
                lower[i][0] == ~0u || lower[i][1] == ~0u)
                return false;
        }
        saved = true;
        return true;
    }
    template <class IO> static void programSource(IO &io, Layer l) {
        Word regs[] = {l.size, l.src, l.size, l.dst, l.data(), l.pitch, l.format(), l.metaPages?0x3010002u:0x3020001u,
                       0, 0, l.size, 0, 0, l.size, 0, 0, l.size, l.mode(),
                       l.metaPages ? l.base : 0, l.flags(), 0x40000000, 0xc0087};
        static_assert(sizeof(regs) == sizeof(pipe));
        for (Word i = 0; i < count; ++i)
            io.dma(offsets[i], regs[i]);
        // CDP must also prefetch the UBWC metadata on this format.
        io.dma(0x134,l.metaPages ? 15 : 9);
    }
    template <class IO> void program(IO &io, Layer l, bool pair=false) {
        programSource(io,l);
        for (Word i = 0; i < 2; ++i) {
            io.mix(i, lowerOp + 4, l.below ? 0xff0000 : lower[i][1]);
            io.mix(i, lowerOp, l.below ? 0x100 : lower[i][0]);
            io.mix(i, stageOp + 4, 0xff0000);
            io.mix(i, stageOp, l.alpha ? 0x600 : 0x100);
            io.ctl(4 * i, routing(l,pair));
        }
        io.ctl(fetch, dualFetch | (pair ? 2u : 0u));
        active = true;
    }
    template <class IO> bool extent(IO &io, Word size) const {
        for (Word p = 0x100; p <= 0x120; p += 0x10)
            if (io.dma(p) || io.dma(p + 4) || io.dma(p + 8) != size)
                return false;
        return true;
    }
    template <class IO> void clear(IO &io) {
        if (!active)
            return;
        for (Word i = 0; i < 2; ++i) {
            io.ctl(4 * i, inherited);
            io.mix(i, lowerOp + 4, lower[i][1]);
            io.mix(i, lowerOp, lower[i][0]);
            io.mix(i, stageOp + 4, lm[i][1]);
            io.mix(i, stageOp, lm[i][0]);
        }
        for (Word i = 0; i < count; ++i)
            io.dma(offsets[i], pipe[i]);
        io.ctl(fetch, inheritedFetch);
        active = false;
    }
};
} // namespace zorn::desktop::mini::dpu
