#include "../../src/packets.h"
#include "../../src/fixture.h"
#include <cstdio>
#include <cassert>
#include <vector>
#include <cstring>

using namespace zorn;
using namespace zorn::pm4;

// The independent recording uses its own packing. Python relocates only
// the known address fields before comparing every word including padding.
int main(int argc, char **argv) {
    assert(argc == 3);
    Fixture f = {};
    auto in = fopen(argv[1], "rb");
    assert(in && fread(&f, sizeof f, 1, in) == 1);
    fclose(in);
    std::vector<U> arena(arenaBytes / 4);
    Program prog = {};
    assert(initialize(prog, arena.data(), f.w, f.h));
    auto &e = f.edits[0];
    Batch b = {};
    b.count = 1;
    b.ops[0] = {e.kind, 0, e.kind == Kind::Copy ? 1u : layer, e.to, e.sx, e.sy, e.rgba};
    const U k = 2;
    U words = encode(prog, k, f.base, b);
    assert(words);
    auto out = fopen(argv[2], "wb");
    assert(out);
    assert(fwrite(&words, 4, 1, out) == 1);
    assert(fwrite(arena.data(), 1, arenaBytes, out) == arenaBytes);
    fclose(out);
}
