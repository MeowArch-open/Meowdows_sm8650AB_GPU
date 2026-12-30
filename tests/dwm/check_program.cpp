// Validate the compiler's single --layout record with the KMD's own A750 checks.
#include "../../src/dwm/a750.h"
#include <cstdio>
using namespace zorn::desktop;
int main() {
    adreno::Binary b{};
    unsigned code[8192];
    if (fread(&b, sizeof b, 1, stdin) != 1 || !b.info.bytes || b.info.bytes > sizeof(code) ||
        fread(code, b.info.bytes, 1, stdin) != 1 || getchar() != EOF || (b.info.stage != 0 && b.info.stage != 4))
        return 2;
    adreno::Program p{&b, code, b.info.bytes};
    return adreno::valid(p, b.info.stage == 0 ? Stage::Vertex : Stage::Pixel) ? 0 : 1;
}
