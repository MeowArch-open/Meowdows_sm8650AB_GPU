#include "../../src/dwm/batch.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
using namespace zorn;
using namespace zorn::desktop;
int main() {
    Draw d{}, scratch{};
    PassBudget budget{};
    d.vs = 3;
    d.ps = 4;
    d.target = 123;
    d.width = d.height = 256;
    d.scissor = {7, 6, 222, 199};
    d.count = 4;
    d.instances = 1;
    d.cull = 1;
    d.topology = 5;
    d.layout.count = 2;
    d.layout.list[0] = {31, 0, 16, 0, 0};
    d.layout.list[1] = {31, 8, 16, 0, 1};
    d.vertex[31] = {765, 64, 0, 16};
    d.size = 2;
    d.bindings[0] = {2, 886, 16, {}};
    d.bindings[1] = {197, 26, 0, {}};
    wd::Header target{wd::resourceMagic, 256, 256, 1024, 87, 0, 0, 0, 0};
    wd::Header vertex{wd::resourceMagic, 64, 1, 64, 0, 0, wd::bufferData, 0, 0};
    wd::Header cb{wd::resourceMagic, 16, 1, 64, 0, 0, wd::bufferData, 0, 0};
    const wd::Header *headers[limit] = {&target, &vertex, &cb, &target};
    constexpr U expected[] = {0, 9, 2, 3, 4, 6, 0};
    for (U i = 0; i <= 6; ++i) {
        Builder candidate{};
        auto v = d;
        v.topology = i;
        assert(a750Primitive(i) == expected[i]);
        assert(stripTopology(i) == (i == 3 || i == 5));
        bool accepted = append(candidate, v, scratch, budget) == Added::Ok &&
                        validateDraws(candidate.list, headers, scratch);
        assert(accepted == (i >= 1 && i <= 5));
    }
    Builder b{};
    auto emit = [&](const Draw &v) { return append(b, v, scratch, budget); };
    assert(emit(d) == Added::Ok && validateDraws(b.list, headers, scratch));
    assert(scratch.vertex[31].id == 2 && scratch.bindings[1].allocation == 4 &&
           d.vertex[31].id == 765);
    // Validate the SRV against independently resolved VidMm geometry.
    wd::Header mip{wd::resourceMagic, 1024, 3, 4096, 87, 11, wd::mipImage, 0, 0};
    headers[3] = &mip;
    assert(!validateDraws(b.list, headers, scratch));
    for (U count = 1; count <= 9; ++count) {
        auto tex = d;
        tex.bindings[1].range = {0, 3, count};
        Builder view{};
        assert(append(view, tex, scratch, budget) == Added::Ok);
        assert(validateDraws(view.list, headers, scratch) == (count <= 8));
        headers[3] = &target;
        assert(!validateDraws(view.list, headers, scratch));
        headers[3] = &mip;
    }
    headers[3] = &target;
    auto valid = b.list;
    for (U i = 0; i < valid.payload.size; i++) {
        auto cut = valid;
        cut.payload.size = i;
        assert(!validateDraws(cut, headers, scratch));
    }
    for (U i = 0; i < valid.payload.size; i++) {
        for (U bit = 0; bit < 8; bit++) {
            auto bad = valid;
            bad.payload.data[i] ^= 1u << bit;
            if (validateDraws(bad, headers, scratch))
                assert(scratch.target == 1);
        }
    }
    auto bad = d;
    // Fetch overrun is defined by the IA. Never extend the hardware limit.
    Builder bounded{};
    bad.count++;
    assert(append(bounded, bad, scratch, budget) == Added::Ok &&
           validateDraws(bounded.list, headers, scratch) && scratch.vertex[31].bytes == 64);
    bad = d;
    bad.vertex[31].offset = 68;
    assert(emit(bad) == Added::Invalid);
    bad.vertex[31].id = 0;
    assert(emit(bad) == Added::Invalid);
    bad = d;
    bad.layout.list[1].offset = 9;
    assert(emit(bad) == Added::Invalid);
    bad = d;
    bad.layout.list[1].perInstance = 1;
    assert(emit(bad) == Added::Invalid);
    bad = d;
    bad.first = ~0u;
    assert(emit(bad) == Added::Invalid);
    bad = d;
    bad.index = {234, 8, 0, 2};
    bad.first = 1;
    assert(emit(bad) == Added::Invalid);
    bad = d;
    bad.bindings[1].allocation = d.target;
    assert(emit(bad) == Added::Invalid);
    bad = d;
    bad.target++;
    assert(emit(bad) == Added::Flush);
    U n = 0;
    while (emit(d) == Added::Ok) {
        assert(++n < maxEdits && validateDraws(b.list, headers, scratch));
    }
    assert(n && b.list.resources == 4 && b.list.operations == n + 1 &&
           validateDraws(b.list, headers, scratch));
    // Exercise the compact tail, including multi-byte values, all cut
    // points, altered length fields, and corrupt allocation references.
    assert(n >= 7 && n < drawLimit && (b.list.payload.data[Codec::tagAt] & 64));
    for (U size = 0; size < b.list.payload.size; ++size) {
        auto cut = b.list;
        cut.payload.size = size;
        assert(!validateDraws(cut, headers, scratch));
    }
    for (U i = valid.payload.size; i < b.list.payload.size; ++i)
        for (U bit = 0; bit < 8; ++bit) {
            auto other = b.list;
            other.payload.data[i] ^= 1u << bit;
            if (validateDraws(other, headers, scratch))
                assert(scratch.target == 1);
        }
    for (U size : {0u, 1u, 255u, 256u, 65535u, 65536u, 0xffffffffu}) {
        Payload buf{};
        buf.size = sizeof(buf.data);
        U a[] = {size, ~size, 0x80000000, 99, size};
        U copy[5]{};
        Codec enc{buf, 0, true, true};
        assert(enc.bytes(a, sizeof a));
        buf.size = enc.pos;
        Codec dec{buf, 0, false, true};
        assert(dec.bytes(copy, sizeof copy) && !memcmp(a, copy, sizeof a) && dec.pos == enc.pos);
    }
    std::printf("PASS %u draws in %u bytes, truncation, mutations and 32-bit roundtrip\n",
                b.list.operations, b.list.payload.size);
    {
        PassBudget cap{};
        Builder pass{};
        auto v = d;
        for (U i = 0; i < 4; ++i) {
            v.vs = 1 + 2*i;
            v.ps = 2 + 2*i;
            assert(append(pass, v, scratch, cap) == Added::Ok);
        }
        auto saved = pass;
        v.vs = 9;
        assert(append(pass, v, scratch, cap) == Added::Flush && cap.count == 8 &&
               !memcmp(&pass, &saved, sizeof pass));
        v.vs = 1;
        assert(append(pass, v, scratch, cap) == Added::Ok && validateDraws(pass.list, headers, scratch));
        // Forge a ninth ID in the fifth record. The KMD must count again.
        auto &payload = pass.list.payload;
        payload.data[saved.list.payload.size + 1] = 9;
        assert(!validateDraws(pass.list, headers, scratch));
        auto malformed = valid;
        malformed.payload.data[Codec::tagAt] |= 128;
        assert(!validateDraws(malformed, headers, scratch));
        v.size = v.layout.count = 0;
        pass = {};
        for (U i = 0; i < drawLimit; ++i)
            assert(append(pass, v, scratch, cap) == Added::Ok);
        assert(validateDraws(pass.list, headers, scratch));
        assert(append(pass, v, scratch, cap) == Added::Flush);
        std::puts("PASS 12 draws, 8 binary budget, forged ninth and reserved tag rejected");
    }
    Builder before = b;
    d.bindings[1].allocation++;
    assert(emit(d) == Added::Flush && b.list.payload.size == before.list.payload.size &&
           b.list.resources == 4 && !memcmp(b.handles, before.handles, sizeof b.handles) &&
           !memcmp(b.list.payload.data, before.list.payload.data, before.list.payload.size));
    b = {};
    d.size = 15;
    for (U i = 0; i < d.size; i++)
        d.bindings[i] = {32 + i, 1000 + i, 0, {}};
    assert(emit(d) == Added::Invalid && !b.list.operations && !b.list.resources);
    d.size = 14;
    assert(emit(d) == Added::Ok && b.list.resources == limit);
    for (U i = 2; i < limit; i++)
        headers[i] = &target;
    assert(validateDraws(b.list, headers, scratch));
    d.bindings[0].allocation++;
    d.bindings[13].allocation += 10;
    assert(emit(d) == Added::Flush && b.list.resources == limit &&
           validateDraws(b.list, headers, scratch));
    std::puts("PASS D3D11 packet bounds, truncated draws, field mutations, 16 resource slots and "
              "batch split.");
}
