#include "test_canvas.h"
static void run(U w, U h, bool capture, bool inject = false) {
    VkGraph graph(w, h, capture);
    // Record-only Turnip will stop on first submission. No host-visible
    // allocations are needed in that submission.
    Chain chain = {};
    assert(init(chain, w, h));
    constexpr U order[] = {0, 1, 2, 1, 0, 2, 2, 1, 0, 2, 0, 1, 0, 2, 1};
    Canvas current(w * h), expected[slots];
    U draws = 0, copies = 0, firstUse = 0, barriers = 0;
    Fence repairPixels = 0;
    constexpr U background = 0xff663300u;
    Rect previous = {};
    for (U frame = 0; frame < sizeof(order) / sizeof(order[0]); frame++) {
        Edit edits[8] = {};
        U n = 0;
        auto fill = [&](Rect r, U color) { edits[n++] = {Kind::Fill, r, 0, 0, color}; };
        if (!frame)
            fill({0, 0, w, h}, background);
        else
            fill(previous, background);
        // Moving translucent layer with texture subrect, including all four edges.
        U ww = w / 3, wh = h / 4;
        Rect window = {((frame * 3) % 8) * (w - ww) / 7, ((frame * 5) % 8) * (h / 2 - wh) / 7, ww, wh};
        edits[n++] = {Kind::Over, window, 3 + frame, 7, 0};
        previous = window;
        // Overlapping scrolls and fresh markers below the window.
        U left = w / 5, top = h * 2 / 3;
        fill({left + 4, top + 4, 11, 9}, 0xff113355 + frame * 0x50201);
        U dx = frame % 2 ? 0 : 3, dy = frame % 3 ? 2 : 0;
        edits[n++] = {
            Kind::Scroll, {left + dx, top + dy, w / 2, h / 5}, left + 3 - dx, top + 2 - dy, 0};
        fill({w - 1 - frame, h - 1, 1, 1}, 0xff102030 + frame);
        U slot = order[frame];
        auto batch = prepare(chain, slot, edits, n, PriorRead::Barrier);
        assert(batch);
        barriers += batch->waitReader != 0;
        if (inject && frame == 3) {
            // Negative control: omit exactly the last pixel written in frame 3.
            Batch missing = *batch;
            U i = 0;
            for (; i < missing.repairs; i++) {
                auto r = missing.ops[i].to;
                if (r.x == w - 3 && r.y == h - 1 && r.w == 1 && r.h == 1)
                    break;
            }
            assert(i < missing.repairs);
            --missing.repairs;
            --missing.count;
            for (; i < missing.count; i++)
                missing.ops[i] = missing.ops[i + 1];
            graph.submit(missing);
        } else {
            graph.submit(*batch);
        }
        if (capture) {
            fprintf(stderr, "capture shim did not record first submission\n");
            exit(1);
        }
        assert(accept(chain, batch->signal));
        for (U i = 0; i < batch->count; i++) {
            auto &o = batch->ops[i];
            if (o.kind == Kind::Copy)
                copies++;
            else
                draws++;
            if (i < batch->repairs) {
                if (o.to.w == w && o.to.h == h)
                    firstUse++;
                repairPixels += o.to.w * o.to.h;
            }
        }
        for (U i = 0; i < n; i++)
            reference(current, w, edits[i]);
        expected[slot] = current;
        if ((frame + 1) % slots == 0) {
            Verifier check(graph);
            check.check(chain, expected, inject && frame == 5);
            if (inject && frame == 5) {
                puts("PASS negative control: one omitted repair detected at (190,126) in frames 4 and "
                     "5");
                return;
            }
        }
    }
    assert(firstUse == slots - 1 && barriers > 0);
    printf("PASS %llu frames %llu exact BGRA pixels, %u draws + layer, %u GPU copies, %llu repair "
           "pixels (%u full), %u reader dependencies, %llu verification bytes\n",
           graph.last, graph.last * w * h, draws, copies, repairPixels, firstUse, barriers,
           graph.last * w * h * 4);
}
int main(int argc, char **argv) {
    // Generate independent per-operation recordings for the offline build.
    if (argc == 3 && !strcmp(argv[1], "--op")) {
        Fixture f = {};
        FILE *file = fopen(argv[2], "rb");
        assert(file && fread(&f, 1, sizeof(f), file) == sizeof(f) && fgetc(file) == EOF);
        fclose(file);
        assert((f.w == 1440 && f.h == 3200) || (f.w == 3200 && f.h == 1440));
        auto e = f.edits[0];
        assert(e.kind == Kind::Fill || e.kind == Kind::Over || e.kind == Kind::Copy);
        assert(e.to.w && e.to.h && e.to.w <= f.w && e.to.h <= f.h && e.to.x <= f.w - e.to.w &&
               e.to.y <= f.h - e.to.h && e.sx <= f.w - e.to.w && e.sy <= f.h - e.to.h);
        VkGraph graph(f.w, f.h, true, &f);
        Batch b = {};
        b.signal = 1;
        b.count = 1;
        b.ops[0] = {e.kind, 0, e.kind == Kind::Copy ? 1u : layer, e.to, e.sx, e.sy, e.rgba};
        graph.submit(b);
        return 1;
    }
    if (argc == 3 && !strcmp(argv[1], "--wdk")) {
        Fixture f = {};
        FILE *file = fopen(argv[2], "rb");
        assert(file && fread(&f, 1, sizeof(f), file) == sizeof(f) && fgetc(file) == EOF);
        fclose(file);
        assert(f.w == 1440 && f.h == 3200);
        Chain c = {};
        assert(init(c, f.w, f.h));
        auto batch = prepare(c, 0, f.edits, 3);
        assert(batch && batch->count == 4);
        VkGraph graph(f.w, f.h, true, &f);
        graph.submit(*batch);
        return 1; // Recording shim exits from queue submit.
    }
    bool capture = argc == 2 && !strcmp(argv[1], "--record");
    if (argc > 1 && !capture)
        return 2;
    run(193, 127, capture);
    run(193, 127, false, true);
    run(1440, 3200, false);
    run(3200, 1440, false);
}
