#include "backend.h"
namespace zorn::desktop::gpu {
namespace {
Compiled *lookup(Backend &b, U id) {
    if (!id)
        return nullptr;
    for (U i = 0; i < b.capacity; i++)
        if (b.stages[i].module.id == id)
            return b.stages + i;
    return nullptr;
}
bool create(void *context, const U *code, U words, const Usage &use) {
    auto &b = *static_cast<Backend *>(context);
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = words * 4;
    ci.pCode = code;
    for (U i = 0; i < b.capacity; i++) {
        auto &s = b.stages[i];
        if (s.module.id)
            continue;
        VkShaderModule handle;
        if (vkCreateShaderModule(b.context.device, &ci, nullptr, &handle) != VK_SUCCESS)
            return false;
        s.handle = handle;
        s.module = {++b.next, use};
        return true;
    }
    return false;
}
} // namespace
bool Backend::compile(const Source &s, const U *code, Module &out) {
    if (!context.device || !stages || next == ~0u || !translate(s, code, this, create))
        return false;
    auto stage = lookup(*this, next);
    if (!stage)
        return false;
    stage->stage = s.stage;
    out = stage->module;
    return true;
}
bool Backend::release(U id) {
    auto s = lookup(*this, id);
    if (!s)
        return false;
    // Pipelines own their compiled stage state. Module IDs never repeat.
    vkDestroyShaderModule(context.device, s->handle, nullptr);
    *s = {};
    return true;
}
bool Backend::submit(const Draw &d) {
    if (!signal || signal < latest || signal <= retired || !programs || !stages ||
        d.size > 2 * maxBindings || !context.device || !batch.cmd || d.target != batch.target)
        return false;
    auto vs = lookup(*this, d.vs), ps = lookup(*this, d.ps);
    U pos = 0;
    if (!vs || !ps || vs->stage != Stage::Vertex || ps->stage != Stage::Pixel ||
        !consumes(d, vs->module.used, vs->stage, pos) ||
        !consumes(d, ps->module.used, ps->stage, pos) || pos != d.size)
        return false;
    Cached *hit = nullptr, *victim = nullptr;
    for (U i = 0; i < slots; i++) {
        auto &e = programs[i];
        if (matches(e.program, d, context.pass)) {
            hit = &e;
            break;
        }
        if (e.last <= retired && (!victim || e.last < victim->last))
            victim = &e;
    }
    if (!hit) {
        if (!victim)
            return false;
        Context buildContext = context;
        buildContext.owner = this;
        buildContext.shader = [](void *owner, U id) {
            auto s = lookup(*static_cast<Backend *>(owner), id);
            return s ? s->handle : nullptr;
        };
        Program result{};
        if (!build(buildContext, d, result))
            return false;
        if (victim->program.handle)
            dispose(context.device, victim->program);
        victim->program = result;
        hit = victim;
        created++;
    } else
        reused++;
    if (!record(context, batch, hit->program, d))
        return false;
    latest = hit->last = signal;
    return true;
}
bool Backend::retire(Fence completed) {
    if (completed < retired || completed > latest)
        return false;
    retired = completed;
    return true;
}
bool Backend::close() {
    if (retired != latest)
        return false;
    for (U i = 0; i < capacity; i++)
        if (stages[i].module.id)
            return false;
    for (U i = 0; i < slots; i++)
        dispose(context.device, programs[i].program);
    return true;
}
} // namespace zorn::desktop::gpu
