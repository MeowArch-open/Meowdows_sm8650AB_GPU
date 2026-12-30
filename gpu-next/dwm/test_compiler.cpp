// Standalone Windows smoke-test client. Carries no shader data on disk.
#include "program.h"
#include <stdio.h>
#include <io.h>
#include <fcntl.h>

int main() {
    using namespace zorn;
    using namespace zorn::desktop;
    if (_setmode(_fileno(stdin), _O_BINARY) < 0 || _setmode(_fileno(stdout), _O_BINARY) < 0)
        return 3;
    Source src{};
    static U tokens[maxWords];
    for (;;) {
        auto got = fread(&src, 1, sizeof src, stdin);
        if (!got)
            break;
        if (got != sizeof src)
            return 1;
        if (!src.words || src.words > maxWords || fread(tokens, 4, src.words, stdin) != src.words)
            return 1;
        if (!translate(src, tokens, nullptr, [](void *, const U *code, U n, const Usage &u) {
                return fwrite(&n, sizeof n, 1, stdout) == 1 &&
                       fwrite(&u, sizeof u, 1, stdout) == 1 &&
                       fwrite(code, sizeof(U), n, stdout) == n;
            }))
            return 2;
    }
    return ferror(stdin) || fflush(stdout) ? 3 : 0;
}
