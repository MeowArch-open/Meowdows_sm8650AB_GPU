// Host-only linkage and recording with the production A750 encoder.
// Input is a pair of private compiler layout records. Nothing is submitted.
#include "../../src/dwm/a750.h"
#include <cstdio>
#include <initializer_list>
using namespace zorn;
using namespace zorn::desktop;
using namespace zorn::desktop::adreno;
static Scratch s;
static U storage[(pm4::stride - pm4::primary) / 4];
static U code[2][8192];
int main() {
    Binary bins[2]{};
    auto &q = s.inputs;
    Draw d{};
    d.vs = 1;
    d.ps = 2;
    d.target = 1;
    d.width = 1440;
    d.height = 3200;
    d.viewport[2] = 1440;
    d.viewport[3] = 3200;
    d.viewport[5] = 1;
    d.scissor = {0, 0, 1440, 3200};
    d.count = 4;
    d.instances = 1;
    d.cull = 1;
    d.topology = 5;
    d.blend = {1, 2, 6, 1, 2, 6, 1, 15};
    bool typed = false;
    for (U i = 0; i < 2; i++) {
        auto st = i ? Stage::Pixel : Stage::Vertex;
        auto &v = bins[i];
        if (fread(&v, sizeof(v), 1, stdin) != 1 || !v.info.bytes || v.info.bytes > sizeof code[i] ||
            fread(code[i], v.info.bytes, 1, stdin) != 1)
            return 2;
        auto &item = q.items[q.count++];
        item = {i + 1, {&v, code[i], v.info.bytes}};
        if (!valid(item.program, st))
            return 3;
        for (U j = 0; j < 32; j++)
            if (!i && (v.state.attributes & (1u << j))) {
                d.layout.list[d.layout.count++] = {0, 16 * j, 2, 0, j};
                d.vertex[0] = {2, 4096, 0, 512};
            }
        for (auto k : {Bind::Constant, Bind::Sampler, Bind::Image}) {
            U mask = k == Bind::Constant  ? v.info.constants
                     : k == Bind::Sampler ? v.info.samplers
                                          : v.info.images;
            for (U j = 0; j < 32; j++)
                if (mask & (1u << j)) {
                    if (d.size == 2 * maxBindings)
                        return 4;
                    auto &b = d.bindings[d.size++];
                    b.binding = binding(st, k, j);
                    if (k == Bind::Sampler)
                        b.sampler = {0x14, 3, 3, 3};
                    else if (k == Bind::Constant) {
                        b.allocation = 3;
                        b.bytes = 4096;
                    } else if ((v.state.flags >> 16) & (1u << j)) {
                        typed = true;
                        b.allocation = 3;
                        b.bytes = 4096;
                        b.range = {2, 3, 253};
                    } else
                        b.allocation = 4;
                }
        }
    }
    U count = 0, stride = 0, capacity = 0;
    if (fread(&count, sizeof(U), 1, stdin)) {
        if (!count || count > 9 || !fread(&stride, 4, 1, stdin) || !fread(&capacity, 4, 1, stdin))
            return 11;
        d.layout.count = count;
        for (U j = 0; j < count; ++j) {
            U values[2];
            if (fread(values, 4, 2, stdin) != 2)
                return 12;
            d.layout.list[j] = {0, values[0], values[1], 0, j};
        }
        d.vertex[0] = capacity ? Stream{2, capacity, 0, stride} : Stream{};
    }
    if (getchar() != EOF)
        return 5;
    if (!connect(s.routes, bins[0].state, bins[1].state))
        return 6;
    wd::Header out{wd::resourceMagic, 1440, 3200, 5760, 87, 0, wd::primaryImage, 120, 1};
    wd::Header cb{wd::resourceMagic, 4096, 1, 4096, 0, 0, wd::bufferData, 0, 0};
    wd::Header image{wd::resourceMagic, 137, 27, 576, 87, 0, wd::paddedImage, 0, 0};
    auto vb = cb;
    if (capacity) {
        vb.w = capacity;
        vb.pitch = (capacity + 63) & ~63u;
    }
    const wd::Header *objects[] = {&out, &vb, &cb, &image};
    const U offsets[] = {0, 0x1200000, 0x1201000, 0x1202000};
    Builder b{};
    PassBudget budget{};
    if (append(b, d, s.draw, budget) != Added::Ok)
        return 7;
    s.list = b.list;
    q.objects = b.list.resources;
    for (U i = 0; i < q.objects; i++) {
        U index = b.handles[i] - 1;
        if (index >= 4)
            return 8;
        q.headers[i] = objects[index];
        q.addresses[i] = 0x30000000 + offsets[index];
    }
    if (!validateDraws(s.list, q.headers, s.draw))
        return 9;
    if (record(s, 0x24041000, storage, sizeof(storage) / 4) != pm4::passWords)
        return 10;
    bool buffer = false, found = false;
    for (U k = 0; k + 5 < sizeof(storage) / 4; k++) {
        auto m = storage + k;
        if (m[0] == 0x20806880 && m[1] == 253 && m[2] == 0x80030010 && m[4] == 0x31201000)
            buffer = true;
        if ((m[0] & 0xf7ffff7f) == 0x40a01003 && !m[2]) {
            if (capacity && m[1] == 0x31200000 && m[3] == capacity)
                found = true;
            else if (!capacity && m[3] == 16 && m[1] >= 0x24041000 &&
                     m[1] - 0x24041000 < sizeof(storage) - 16) {
                auto data = storage + (m[1] - 0x24041000) / 4;
                found = !(data[0] | data[1] | data[2] | data[3]);
            }
        }
    }
    if (typed && !buffer)
        return 13;
    return count && !found ? 14 : 0;
}
