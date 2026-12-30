// Internal check only. Reads local D3D11 DDI inputs from the test harness.
// Windows and the Linux reference call the same direct, device-free compiler.
#include "../program.h"
#include "compile.h"
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
namespace {
using namespace zorn;
using namespace zorn::desktop;
struct Job {
    ir3_compiler *compiler;
    Stage stage;
    bool individual, layout;
    a750_stage vs{}, ps{};
    ~Job() {
        release_a750(&ps);
        release_a750(&vs);
    }
};
static_assert(sizeof(binary_info) == 44 && sizeof(a750_link) == 140);
bool generate(void *opaque, const U *words, U n, const Usage &expected) {
    auto &job = *static_cast<Job *>(opaque);
    bool vertex = job.stage == Stage::Vertex;
    auto &stage = vertex ? job.vs : job.ps;
    release_a750(&stage);
    if (!compile_a750(job.compiler, vertex, words, n, &stage))
        return false;
    auto &info = stage.info;
    if (expected.constants != info.constants || expected.samplers != info.samplers ||
        expected.images[0] != info.images || expected.images[1] || expected.images[2] ||
        expected.images[3])
        return false;
    a750_link link{};
    if (!job.individual && !vertex && !link_a750(&job.vs, &job.ps, &link))
        return false;
    if (job.layout) {
        a750_layout out{};
        if (!layout_a750(&stage, &out) || fwrite(&out, sizeof(out), 1, stdout) != 1)
            return false;
    }
    return fwrite(&info, sizeof info, 1, stdout) == 1 &&
           fwrite(stage.code, 1, info.bytes, stdout) == info.bytes &&
           (job.individual || vertex || fwrite(&link, sizeof link, 1, stdout) == 1);
}
bool run(ir3_compiler *c, bool individual, bool layout) {
    Job job{c, Stage::Vertex, individual, layout};
    Source src{};
    static U tokens[maxWords];
    unsigned total = 0;
    for (;;) {
        size_t got = fread(&src, 1, sizeof src, stdin);
        if (!got)
            return total && !ferror(stdin) && !fflush(stdout);
        if (got != sizeof src || !src.words || src.words > maxWords ||
            fread(tokens, 4, src.words, stdin) != src.words)
            return false;
        job.stage = src.stage;
        if (!translate(src, tokens, &job, generate))
            return false;
        total++;
    }
}
} // namespace
int main(int argc, char **argv) {
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--individual") && strcmp(argv[1], "--layout")))
        return 1;
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) < 0 || _setmode(_fileno(stdout), _O_BINARY) < 0)
        return 1;
#endif
    auto c = open_a750();
    if (!c)
        return 2;
    bool ok = run(c, argc == 2, argc == 2 && !strcmp(argv[1], "--layout"));
    close_a750(c);
    return ok ? 0 : 3;
}
