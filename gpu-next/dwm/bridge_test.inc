// This translation unit is ONLY linked to bridge.elf, never a driver.
// The other end of fd 2 is a local offline compiler harness. Pass 1 reports
// the mappings selected by the simulated VidMm. Pass 2 uses those addresses
// again with the captured private state. No real ring, BO, or control port.
static Context *drawing;
static Device *owner;
extern "C" U systemDraws();
extern "C" bool endStream();
extern "C" HANDLE createGraphics(RuntimeBuffers *result) {
    DXGKARG_CREATECONTEXT ctx{};
    ctx.EngineAffinity = 1;
    ctx.Flags.VirtualAddressing = 1;
    if (ddi.DxgkDdiCreateContext(owner, &ctx) != STATUS_NOT_SUPPORTED)
        return nullptr;
    ctx.Flags.Value = 0;
    if (ddi.DxgkDdiCreateContext(owner, &ctx))
        return nullptr;
    const auto &info = ctx.ContextInfo;
    if (!ctx.hContext || info.DmaBufferPrivateDataSize != sizeof priv ||
        info.DmaBufferSize < sizeof(List) || info.AllocationListSize != limit ||
        info.PatchLocationListSize != limit)
        return nullptr;
    static Fence last;
    drawing = static_cast<Context *>(ctx.hContext);
    if (drawing->namespaceId <= last)
        return nullptr;
    last = drawing->namespaceId;
    *result = buffers;
    return drawing;
}
extern "C" bool destroyGraphics(HANDLE ctx) {
    if (ctx != drawing || ddi.DxgkDdiDestroyContext(ctx))
        return false;
    drawing = nullptr;
    return true;
}
extern "C" bool deliverGraphics(HANDLE h, U n) {
    return h == drawing && n == 8 && packed(command) && command.operations == 2 &&
           accept(*drawing, 1, false, n);
}
static bool readExact(void *dst, U bytes) {
    auto p = static_cast<unsigned char *>(dst);
    while (bytes) {
        register ULONG_PTR result __asm__("x0") = 0;
        register void *buf __asm__("x1") = p;
        register ULONG_PTR n __asm__("x2") = bytes;
        __asm__ volatile("mov x8, #63\nsvc #0" : "+r"(result) : "r"(buf), "r"(n) : "x8", "memory");
        if (!result || result > bytes)
            return false;
        p += result;
        bytes -= U(result);
    }
    return true;
}
static HANDLE pending;
extern "C" bool queuePresent(HANDLE ctx, U name) {
    if (ctx != drawing || name != 1 || pending || scheduler.jobs[scheduler.next].state != 2 ||
        scheduler.jobs[scheduler.next].meta.bindings[0].allocation != objects[1])
        return false;
    pending = objects[1];
    return true;
}
struct Upload {
    alignas(16) unsigned char data[80];
    bool writing, published;
    U size;
};
static Upload inputs[6];
extern "C" void *startWrite(U name) {
    if (name < 3 || name > 8)
        return nullptr;
    auto &v = adapter.views[ULONG_PTR(opens[name - 1]) & 4095].object->image;
    auto &u = inputs[name - 3];
    if (!u.size || v.leased || u.writing)
        return nullptr;
    u.writing = true;
    u.published = false;
    return u.data;
}
extern "C" bool endWrite(U name) {
    if (name < 3 || name > 8 || !inputs[name - 3].writing)
        return false;
    auto &u = inputs[name - 3];
    u.writing = false;
    u.published = true;
    return true;
}
// The original bridge pre-opened two BGRA primaries before UMD creation.
// Route an A8 source through the real allocation, paging and open DDIs.
static constexpr U maskSlot = images + 6;
static bool maskActive;
extern "C" bool allocateCoverage(const void *data, U size) {
    if (!data || size != sizeof(Header))
        return false;
    auto h = *static_cast<const Header *>(data);
    if (h.format == 87)
        return true;
    if (maskActive || h.format != 65 || h.w != 32 || h.h != 32 || h.pitch != 64)
        return false;
    DXGKARG_CREATEALLOCATION a{};
    DXGK_ALLOCATIONINFO info{};
    a.NumAllocations = 1;
    a.Flags.Resource = 1;
    a.pAllocationInfo = &info;
    a.PrivateDriverDataSize = info.PrivateDriverDataSize = size;
    a.pPrivateDriverData = info.pPrivateDriverData = &h;
    if (ddi.DxgkDdiCreateAllocation(&adapter, &a) || info.Size != 4096)
        return false;
    objects[maskSlot] = info.hAllocation;
    groups[maskSlot] = a.hResource;
    storage.pages[3] = 0x8b0006;
    if (map(maskSlot, 41066, 3, 0, 1) || close(*owner, opens[1]) ||
        open(*owner, maskSlot + 1, true, opens[1]))
        return false;
    scheduler.osImports = true;
    maskActive = true;
    return true;
}
static bool visible(void *, const Binding &binding, U bytes) {
    if (maskActive && binding.allocation == objects[maskSlot])
        return bytes == 2048 || bytes == 4096;
    for (U i = 0; i < 6; i++) {
        const auto &u = inputs[i];
        if (binding.allocation == objects[images + i])
            return u.published && !u.writing && u.size == bytes;
    }
    return false;
}
// In this harness the retained objects carry shader inputs. The independent
// recorder recompiles exactly the bytes retrieved through these references.
struct Stored {
    Source src;
    U tokens[maxWords];
};
static Stored stages[2];
// Test catalog is supplied only by the independent host compiler.
static Module authorized;
static const void *lookupStage(void *, const Source &src, const U *words, Usage &used) {
    if (!authorized.id || authorized.id > 2)
        return nullptr;
    auto &store = stages[authorized.id - 1];
    store.src = src;
    __builtin_memcpy(store.tokens, words, 4 * src.words);
    used = authorized.used;
    return &store;
}
// In the service test the only response bytes are independent, freshly
// compiled stages. They never pass through the application escape path.
static broker::Catalog bank;
static broker::Work request;
static broker::Answer answer;
static bool privileged;
extern "C" bool isTestCompiler() {
    return privileged;
}
extern "C" void enableService() {
    scheduler.catalog = &bank;
    scheduler.lookup = nullptr;
}
static void nextRequest(ULONG n) {
    if (n != 1 || !scheduler.catalog || adapter.lock.Count != 1)
        __builtin_trap();
    request.protocol = broker::identity;
    request.ticket = 0;
    DXGKARG_ESCAPE msg{};
    msg.pPrivateDriverData = &request;
    msg.PrivateDriverDataSize = sizeof request;
    if (ddi.DxgkDdiEscape(&adapter, &msg) != STATUS_ACCESS_DENIED)
        __builtin_trap();
    privileged = true;
    broker::Poll poll{broker::identity};
    msg.pPrivateDriverData = &poll;
    msg.PrivateDriverDataSize = sizeof poll;
    if (ddi.DxgkDdiEscape(&adapter, &msg) || !poll.pending)
        __builtin_trap();
    msg.pPrivateDriverData = &request;
    msg.PrivateDriverDataSize = sizeof request;
    if (ddi.DxgkDdiEscape(&adapter, &msg) || !request.ticket ||
        !output(1, &request, sizeof request) || !readExact(&answer, sizeof answer) ||
        answer.ticket != request.ticket)
        __builtin_trap();
    msg.pPrivateDriverData = &answer;
    msg.PrivateDriverDataSize = sizeof answer;
    answer.ticket++;
    if (!ddi.DxgkDdiEscape(&adapter, &msg))
        __builtin_trap();
    answer.ticket--;
    if (ddi.DxgkDdiEscape(&adapter, &msg) || !ddi.DxgkDdiEscape(&adapter, &msg))
        __builtin_trap();
    privileged = false;
}
static ULONGLONG testTicks() {
    static ULONGLONG t;
    return ++t;
}
extern "C" ULONGLONG (*__imp_GetTickCount64)() = testTicks;
extern "C" void (*__imp_Sleep)(ULONG) = nextRequest;
extern "C" bool sendControl(HANDLE ctx, Control *packet, U bytes, const Module *program) {
    DXGKARG_ESCAPE args{};
    args.hContext = ctx;
    args.hDevice = &adapter;
    args.pPrivateDriverData = packet;
    args.PrivateDriverDataSize = bytes;
    if (!drawing || ctx != drawing || ddi.DxgkDdiEscape(&adapter, &args) != STATUS_INVALID_HANDLE)
        return false;
    args.hDevice = owner;
    if (packet->action == Action::Register) {
        if (!program)
            return false;
        authorized = *program;
        packet->module.id = 999;
        packet->module.used.images[0] = 0xffffffff;
        args.PrivateDriverDataSize--;
        if (!ddi.DxgkDdiEscape(&adapter, &args))
            return false;
        args.PrivateDriverDataSize++;
    }
    if (packet->action == Action::Poll) {
        auto serial = packet->serial;
        packet->serial = ~Fence(0);
        if (!ddi.DxgkDdiEscape(&adapter, &args))
            return false;
        packet->serial = serial;
    }
    auto ok = !ddi.DxgkDdiEscape(&adapter, &args);
    authorized = {};
    if (!ok)
        return false;
    if (packet->action == Action::Forget) {
        Lock guard(adapter);
        if (!drawing->queued || collectShader(scheduler, drawing->namespaceId, packet->module.id))
            return false;
    }
    if (packet->action == Action::Snapshot && !packet->serial)
        return false;
    return true;
}
static U emitted, entryVA, entryWords, injection;
static U offlineEncode(void *, Fence ns, const Programs &programs, const List &l,
                       const Binding *bindings, const Header *const *headers, U va, volatile U *dst,
                       U capacityWords) {
    if (!drawing || ns != drawing->namespaceId || drawing->queued != 1 || l.resources != 8 ||
        l.operations != 2 || emitted++ || !packed(l) || va < pm4::base ||
        capacityWords != (pm4::stride - pm4::primary) / 4)
        return 0;
    // Compiling must not block the adapter. Exercise real paging callbacks
    // in this window and reject a second consumer of the same private slot.
    if (adapter.lock.Count != 1 || service(scheduler, 24) || !scheduler.servicing ||
        detach(scheduler) || startWrite(3) || unmap(images, 41000, 1) != STATUS_DEVICE_BUSY ||
        (maskActive ? unmap(maskSlot, 41066, 1) : unmap(0, 0)) != STATUS_DEVICE_BUSY ||
        stopCommands(commands) != PageResult::Busy)
        return 0;
    U query[4 + 8 * 3] = {0x3147505a, va, capacityWords, l.resources};
    for (U i = 0; i < 8; i++) {
        U name = names[i].hAllocation;
        if (!name || name > 8 || !bindings[i].epoch || !bindings[i].identity)
            return 0;
        auto &a = adapter.views[ULONG_PTR(opens[name - 1]) & 4095].object->image;
        if (!a.leased || bindings[i].identity != a.id ||
            bindings[i].gpu != window + pageBytes * a.first)
            return 0;
        query[4 + i * 3] = name;
        query[5 + i * 3] = bindings[i].gpu;
        query[6 + i * 3] = headers[i]->pitch * headers[i]->h;
    }
    if (!output(2, query, sizeof query) || !output(2, &l, sizeof l))
        return 0;
    for (auto &u : inputs)
        if (!u.published || u.writing || !output(2, u.data, u.size))
            return 0;
    if (programs.count != 2)
        return 0;
    if (scheduler.catalog) {
        static adreno::DeviceEncoder engine;
        if (bank.requests != 2 || bank.consumed != 2 || bank.rejected || bank.hits ||
            !drawing->issued)
            return 0;
        entryVA = va;
        if (!(entryWords = adreno::encode(&engine, ns, programs, l, bindings, headers, va, dst,
                                          capacityWords)) ||
            engine.batches != 1 || engine.draws != 2 ||
            !output(2, const_cast<U *>(dst), capacityWords * 4))
            return 0;
        return entryWords;
    }
    for (U i = 0; i < 2; i++) {
        auto &slot = *programs.objects[i];
        if (slot.module.id != i + 1 || slot.code != &stages[i] || !slot.closing ||
            U(slot.state) != ((1u << 30) | 1u))
            return 0;
        auto &store = *static_cast<const Stored *>(slot.code);
        if (!output(2, &store.src, sizeof store.src) ||
            !output(2, store.tokens, 4 * store.src.words))
            return 0;
    }
    U n;
    if (!readExact(&injection, sizeof injection)) {
        __asm__ volatile("mov x0, #79\nmov x8, #93\nsvc #0" ::: "x0", "x8", "memory");
        __builtin_unreachable();
    }
    entryVA = va;
    if (injection >= 4 && injection <= 7) {
        injection -= 4;
        static adreno::DeviceEncoder engine;
        static adreno::Binary binaries[2];
        static U code[2][8192];
        static adreno::Program objects[2];
        static ShaderSlot owned[2];
        Programs inputs{};
        for (U i = 0; i < 2; i++) {
            auto &h = binaries[i];
            if (!readExact(&h, sizeof h) || h.info.bytes > sizeof(code[i]) ||
                !readExact(code[i], h.info.bytes))
                return 0;
            objects[i] = {&h, code[i], h.info.bytes};
            owned[i] = *programs.objects[i];
            owned[i].code = &objects[i];
            inputs.objects[inputs.count++] = &owned[i];
        }
        auto submit = [&]() {
            return adreno::encode(&engine, ns, inputs, l, bindings, headers, va, dst,
                                  capacityWords);
        };
        owned[0].owner++;
        if (submit())
            return 0;
        owned[0].owner--;
        owned[1].module.used.constants ^= 1;
        if (submit())
            return 0;
        owned[1].module.used.constants ^= 1;
        if (!(entryWords = submit()) || engine.batches != 1 || engine.draws != 2)
            return 0;
        if (!output(2, const_cast<U *>(dst), capacityWords * 4))
            return 0;
    } else {
        if (!readExact(&n, sizeof n) || !n || n > capacityWords ||
            !readExact(&entryWords, sizeof entryWords) || !entryWords || entryWords > n)
            return 0;

        if (!readExact(const_cast<U *>(dst), 4 * n) || !output(2, const_cast<U *>(dst), 4 * n))
            return 0;
    }
    // These corruptions happen in isolated negative runs only, after the
    // slot is filled but before the adapter is locked for publication.
    if (injection == 1)
        adapter.views[ULONG_PTR(opens[1]) & 4095].object->image.epoch += 2;
    if (injection == 2)
        inputs[0].published = false;
    if (injection == 3)
        cp[0] ^= 1;
    return entryWords;
}
static U setupGraphics() {
    // The six input allocations acquire data through the user driver's
    // upload path. No fabricated producer fence on a CPU-written buffer.
    DXGKARG_CREATEDEVICE dev{};
    dev.hDevice = &owner;
    CHECK(!ddi.DxgkDdiCreateDevice(&adapter, &dev));
    owner = static_cast<Device *>(dev.hDevice);
    CHECK(!open(*owner, 2, false, opens[0]));
    CHECK(!open(*owner, 1, true, opens[1]));
    CHECK(ddi.DxgkDdiDestroyDevice(owner) == STATUS_DEVICE_BUSY);
    const U sizes[] = {80, 12, 16, 16, 16, 16};
    for (U i = 0; i < 6; i++) {
        Header h{resourceMagic, sizes[i], 1, (sizes[i] + 63) & ~63u, 0, 0, bufferData, 0, 0};
        DXGKARG_CREATEALLOCATION a{};
        DXGK_ALLOCATIONINFO info{};
        a.NumAllocations = 1;
        a.Flags.Resource = 1;
        a.pAllocationInfo = &info;
        a.PrivateDriverDataSize = info.PrivateDriverDataSize = sizeof h;
        a.pPrivateDriverData = info.pPrivateDriverData = &h;
        CHECK(!ddi.DxgkDdiCreateAllocation(&adapter, &a) && info.Size == 4096);
        objects[images + i] = info.hAllocation;
        groups[images + i] = a.hResource;
        storage.pages[3] = 0x8b0000 + i;
        CHECK(!map(images + i, 41000 + 11 * i, 3, 0, 1));
        CHECK(!open(*owner, images + i + 1, false, opens[2 + i]));
        inputs[i].size = sizes[i];
        CHECK(!inputs[i].published);
    }

    scheduler.lookup = lookupStage;
    scheduler.encode = offlineEncode;
    scheduler.visible = visible;
    if (U err = systemDraws())
        return err;
    CHECK(drawing && ddi.DxgkDdiDestroyContext(drawing) == STATUS_DEVICE_BUSY);
    return 0;
}
static bool finishGraphics() {
    {
        Lock guard(adapter);
        for (U i = 0; i < 2; i++) {
            if (scheduler.shaders[i].code || drawing->finished != drawing->issued)
                return false;
        }
        // Reuse both slots and try the old job's tickets. No old ticket
        // may acquire the replacement, even at the identical slot address.
        priv.command.magic = graphics; // restore the deliberate post-Submit overwrite
        if (!packed(priv.command) || priv.modules != 2)
            return false;
        for (U i = 0; i < 2; i++) {
            Module next{i + 3, {}};
            auto stage = i ? Stage::Pixel : Stage::Vertex;
            if (!publishShader(scheduler, *drawing, stage, next, &stages[i]) ||
                (priv.keys[i] & shaderMask) != i || scheduler.shaders[i].code != &stages[i])
                return false;
        }
        if (retainShaders(scheduler, priv))
            return false;
        for (U i = 0; i < 2; i++)
            if (!releaseShader(scheduler, drawing->namespaceId, i + 3) ||
                collectShader(scheduler, drawing->namespaceId, i + 3) != &stages[i])
                return false;
    }
    if (!endStream() || drawing || close(*owner, opens[0]) || close(*owner, opens[1]))
        return false;
    for (U i = 0; i < 6; i++)
        if (close(*owner, opens[2 + i]) || unmap(images + i, 41000 + 11 * i, 1) ||
            destroy(images + i))
            return false;
    if (maskActive && (unmap(maskSlot, 41066, 1) || destroy(maskSlot)))
        return false;
    return !ddi.DxgkDdiDestroyDevice(owner);
}
