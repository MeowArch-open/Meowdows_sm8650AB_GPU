#include "device.h"
namespace zorn::desktop::adreno {
U encode(void *owner, Fence ns, const Programs &stages, const List &l, const Binding *b,
         const wd::Header *const *headers, U address, volatile U *out, U capacityWords) {
    if (!owner || !ns || !packed(l) || !b || !headers || !stages.count ||
        stages.count > moduleLimit)
        return 0;
    auto &dev = *static_cast<DeviceEncoder *>(owner);
    auto &s = dev.scratch;
    s.list = l;
    auto &q = s.inputs;
    q.objects = l.resources;
    for (U i = 0; i < l.resources; i++) {
        if (!b[i].identity || !b[i].allocation || !b[i].epoch || !headers[i])
            return 0;
        q.addresses[i] = b[i].gpu;
        q.headers[i] = headers[i];
    }
    q.count = stages.count;
    for (U i = 0; i < q.count; i++) {
        auto slot = stages.objects[i];
        if (!slot || slot->owner != ns || !slot->module.id || !slot->code)
            return 0;
        auto &program = *static_cast<const Program *>(slot->code);
        if (!valid(program, slot->stage))
            return 0;
        auto &info = program.binary->info;
        auto &u = slot->module.used;
        if (u.constants != info.constants || u.samplers != info.samplers ||
            u.images[0] != info.images || u.images[1] || u.images[2] || u.images[3])
            return 0;
        q.items[i] = {slot->module.id, program};
    }
    U n = record(s, address, out, capacityWords,dev.cut);
    if (n) {
        dev.batches++;
        dev.draws += l.operations-(dev.cut?dev.cut->skip:0u);
    }
    return n;
}
} // namespace zorn::desktop::adreno
