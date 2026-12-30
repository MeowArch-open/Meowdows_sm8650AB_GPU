#pragma once
#include "../scanout.h"

namespace screen {
using namespace zorn;
constexpr U gop = 0xfc400000, iface = 0, ctl = 1, pipe0 = 2;
constexpr U blocks[4] = {0x0ae36000, 0x0ae16000, 0x0ae05000, 0x0ae07000};
// Fixed G154 geometry. No changes to timing, SMMU, routing or panel power.
template <class Bus> struct Panel {
    Bus &bus;
    U pa[slots];
    U current = gop, submittedAt = 0, latchedAt = 0, armed = 0;
    bool pending = false, touched = false;
    U read(U id, U offset) { return bus.read(id, offset); }
    U counter() { return read(iface, 0xac); }
    bool route(U address,bool compressed=false,bool posted=false,U logical=0) {
        if(logical && logical!=720 && logical!=1080)return false;
        const U w=logical?logical:1440,h=w*20/9,half=w/2;
        const U size=(h<<16)|half, flags=((w+1023)/1024)*64;
        const U meta=(flags*((h+63)/64)*16+4095)&~4095u;
        const U pitch=compressed?((w*4+255)&~255u):((w*4+63)&~63u);
        auto refresh = read(iface, 0x2b4);
        if ((posted ? refresh != 1 : (refresh < 0x80000001 || refresh > 0x80000004)) ||
            read(iface, 0x60) != 0x1111 ||
            read(iface, 0x284) != 9 || read(iface, 0x288) != 0x180031 ||
            read(iface, 0x28c) != 0xfffffff0 || read(ctl, 0xf4) != 2 || read(ctl, 0x14) != 0xf0020000 ||
            read(ctl, 0xfc) != 0x30000 || read(ctl, 0x18))
            return false;
        for (U i = 0; i < 2; i++) {
            U p = pipe0 + i;
            if (read(ctl, 4 * i) != 0x100002d || read(ctl, 0x40 + 4 * i) || read(ctl, 0x70 + 4 * i) ||
                read(ctl, 0xa0 + 4 * i) || read(ctl, 0xb8 + 4 * i) || read(p, 0) != size ||
                read(p, 8) != half * i || read(p, 12) != size || read(p, 16) != half * i ||
                read(p,20)!=address+(compressed?meta:0u) ||
                read(p,36)!=pitch ||
                read(p,48)!=(compressed?0x800237ffu:0x237ffu) ||
                read(p,52)!=(compressed?0x3010002u:0x3020001u) ||
                read(p,56)!=(compressed?0x80000001u:0x80000000u) ||
                (compressed && (read(p,28)!=address || read(p,40)!=flags ||
                    read(p,0x44)!=0x40000000 || read(p,0x48)!=0xc0087)))
                return false;
        }
        return true;
    }
    bool settle(U from) {
        auto start = bus.now();
        for (;;) {
            U v = counter();
            if (!read(ctl, 0x18) && v != from) {
                if (v - from > 32 || !route(current))
                    return false;
                latchedAt = v;
                pending = false;
                return true;
            }
            if (bus.now() - start >= 1500000)
                return false;
            bus.sleep();
        }
    }
    bool arm(U count) {
        if (count < 2 || count > slots || touched || pending || current != gop)
            return false;
        for (U i = 0; i < count; i++) {
            if (pa[i] < 0x80000000 || pa[i] > gop - 0x1194000 || (pa[i] & 4095))
                return false;
            for (U j = 0; j < i; j++)
                if (pa[i] < pa[j] + 0x1194000 && pa[j] < pa[i] + 0x1194000)
                    return false;
        }
        if (!route(gop) || !settle(counter()))
            return false;
        armed = count;
        return true;
    }
    void flush(U next) {
        bus.barrier();
        bus.write(pipe0, 20, next);
        bus.write(pipe0 + 1, 20, next);
        bus.barrier();
        bus.write(ctl, 0x18, 3);
        bus.barrier();
        submittedAt = counter();
        current = next;
        pending = touched = true;
    }
    bool begin(U from, U next) {
        if (!armed || pending || next >= armed || from > slots || from == next || !pa[next] ||
            current != (from == slots ? gop : pa[from]) || !route(current))
            return false;
        flush(pa[next]);
        return true;
    }
    bool latch(U next) { return next < slots && pending && current == pa[next] && settle(submittedAt); }
    bool restore() {
        if (!touched)
            return true;
        if (pending && !settle(submittedAt)) {
            // A stalled frame counter need not prevent a return to the
            // original bases. Require a drained flush and the exact route.
            if (!route(current))
                return false;
            pending = false;
        }
        if (!route(current))
            return false;
        if (current != gop)
            flush(gop);
        return (!pending || settle(submittedAt)) && route(gop);
    }
};
} // namespace screen
