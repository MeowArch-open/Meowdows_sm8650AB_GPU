#include "broker.h"
#include "control.h"
namespace zorn::desktop {
// Called under the adapter lock. An accepted Render is not necessarily at
// SubmitCommand yet. Hold the client bit through its last retired use.
void reap(Scheduler &s, Context &c) {
    if (!c.closing)
        return;
    for (auto &slot : s.shaders) {
        if (!slot.code || slot.owner != c.namespaceId || !slot.closing ||
            slot.lastRead > c.finished)
            continue;
        auto id = slot.module.id;
        releaseShader(s, c.namespaceId, id);
        if (collectShader(s, c.namespaceId, id) && !--c.closing)
            return;
    }
}
NTSTATUS APIENTRY escape(HANDLE handle, const DXGKARG_ESCAPE *args) {
    auto a = static_cast<Adapter *>(handle);
    if (a && args && !args->hDevice && !args->hContext)
        return broker::serve(*a, *args);
    if (!a || !args || !args->hDevice || !args->hContext || !args->pPrivateDriverData ||
        args->PrivateDriverDataSize < sizeof(Control) || args->Flags.Value ||
        ULONG_PTR(args->pPrivateDriverData) % alignof(Control))
        return STATUS_INVALID_PARAMETER;
    auto &r = *static_cast<Control *>(args->pPrivateDriverData);
    const auto size = args->PrivateDriverDataSize;
    const auto expected = r.action == Action::Maps ? sizeof(MapReport)
                          : r.action == Action::Origin         ? sizeof(Origin)
                          : r.action == Action::Inspect        ? sizeof(Observation)
                          : r.action == Action::ResourceInfo ? sizeof(ResourceInfo)
                                                             : sizeof(Control);
    if (r.signature != controlVersion || (r.action != Action::Register && size != expected))
        return STATUS_NOT_SUPPORTED;
    U caller = 0, role = 0, app279 = 0;
    auto pid = (r.action == Action::Register || r.action == Action::ClientError ||
                r.action == Action::Inspect || r.action == Action::SamplerInfo ||
                r.action == Action::ResourceInfo || r.action == Action::Origin)
                   ? broker::compositorPid(caller, role, app279)
                   : 0;
    Lock guard(*a);
    auto s = static_cast<Scheduler *>(a->scheduler);
    if (!s || s->failed || a->space.lost)
        return STATUS_DEVICE_NOT_READY;
    Context *ctx = nullptr;
    for (auto p = &s->clients; p && !ctx; p = p->next) {
        // Match membership before dereferencing the supplied handle.
        const auto start = ULONG_PTR(p->contexts);
        const auto delta = ULONG_PTR(args->hContext) - start;
        if (delta >= sizeof(p->contexts) || delta % sizeof(Context))
            continue;
        auto &c = p->contexts[delta / sizeof(Context)];
        if (c.device == args->hDevice && !c.system && c.namespaceId)
            ctx = &c;
    }
    if (!ctx)
        return STATUS_INVALID_HANDLE;
    if (caller && app279 && (r.action == Action::Origin || r.action == Action::Register ||
                              r.action == Action::ResourceInfo))
        source279(caller).app = app279;
    if (r.action == Action::Register && role < 6)
        ++renderAudit.registration[role];
    if (pid)
        ctx->compositor = s->dwmPid = pid;
    auto life = s->catalog ? &s->catalog->lifecycle : nullptr;
    if (life && !life->firstDevicePid && caller && !pid && r.action == Action::Register) {
        life->firstDevicePid = caller;
        life->firstDeviceRole = role;
    }
    switch (r.action) {
    case Action::Planes:
        if (r.serial >= U(PlaneEvent::Count))
            return STATUS_INVALID_PARAMETER;
        ++planeEvents[r.serial];
        return STATUS_SUCCESS;
    case Action::Origin: {
        const auto &o = *static_cast<const Origin *>(args->pPrivateDriverData);
        if (!o.count || o.count > 24 || o.category >= 11)
            return STATUS_INVALID_PARAMETER;
        for (U i = 0; i < o.count; i++)
            if (o.frames[i].offset >= o.frames[i].imageSize)
                return STATUS_INVALID_PARAMETER;
        for (U i = 0; i < 4; i++) {
            auto &v = broker::origins[o.category * 4 + i];
            if (v.count && v.pid == caller)
                break;
            if (!v.count || (i == 3 && (o.category >= 7 ? (pid && v.role != 1) : (role == 4 && v.role != 4)))) {
                v = {caller, role, o.category, o.count};
                for (U j = 0; j < o.count; j++)
                    v.frames[j] = o.frames[j];
                break;
            }
        }
        return STATUS_SUCCESS;
    }
    case Action::ResourceInfo: {
        const auto &v = *static_cast<const ResourceInfo *>(args->pPrivateDriverData);
        // Five rejection buckets, then first successful RGBA, staging and mip
        // geometry. Counts denote device reports, not number of resources.
        const U kind = v.flags >> 30;
        if (kind == 3 && v.format != 28)
            return STATUS_INVALID_PARAMETER;
        if (kind == 1) {
            const U geometry = v.flags & 0x3fffffff;
            U i = 0;
            for (; i < 31; ++i)
                if (!broker::staging[i].reports || broker::staging[i].pid == caller)
                    break;
            auto &b = broker::staging[i];
            if (!b.reports && i < 31)
                b = {caller, role, geometry};
            b.panelSize += geometry == ((3199u << 13) | 1439u);
            b.differentSize += i < 31 && geometry != b.geometry;
            ++b.reports;
        }
        if (kind) {
            auto &e = s->resourceReports[kind == 3 ? 5 : 5 + kind];
            if (!e.count || (!e.dwmCount && ctx->compositor)) {
                e = {v.dimension, v.format, v.usage, v.bind, v.map, v.misc, v.samples,
                     v.stride, v.mips, v.arrays, v.flags, e.count, e.dwmCount};
            }
            e.count++;
            e.dwmCount += ctx->compositor != 0;
            return STATUS_SUCCESS;
        }
        for (U i = 0; i < 5; ++i) {
            auto &e = s->resourceReports[i];
            if (e.count && (e.dimension != v.dimension || e.format != v.format ||
                            e.usage != v.usage || e.bind != v.bind || e.map != v.map ||
                            e.misc != v.misc || e.samples != v.samples || e.stride != v.stride ||
                            e.mips != v.mips || e.arrays != v.arrays || e.flags != v.flags))
                continue;
            if (!e.count)
                e = {v.dimension, v.format, v.usage,  v.bind,  v.map, v.misc, v.samples,
                     v.stride,    v.mips,   v.arrays, v.flags, 0,     0};
            e.count++;
            e.dwmCount += ctx->compositor != 0;
            break;
        }
        return STATUS_SUCCESS;
    }
    case Action::SamplerInfo:
        if (r.serial > 0x7fffff)
            return STATUS_INVALID_PARAMETER;
        if (!s->samplerInfo)
            s->samplerInfo = U(r.serial);
        if (ctx->compositor && !s->dwmSamplerInfo)
            s->dwmSamplerInfo = U(r.serial);
        return STATUS_SUCCESS;
    case Action::ClientError:
        if (life && !life->firstErrorPid) {
            life->firstErrorPid = caller;
            life->firstErrorRole = role;
        }
        for (auto &e : s->errors) {
            if (e.count && (e.site != U(r.serial) || e.status != r.done))
                continue;
            e.site = U(r.serial);
            e.status = r.done;
            e.count++;
            e.dwmCount += ctx->compositor != 0;
            break;
        }
        s->lastFailure = r.done;
        if (!s->umdErrors)
            s->firstErrorSite = U(r.serial);
        if (ctx->compositor && !s->firstDwmFailure)
            s->dwmErrorSite = U(r.serial);
        s->umdErrors++;
        if (ctx->compositor && !s->firstDwmFailure)
            s->firstDwmFailure = r.done;
        return STATUS_SUCCESS;
    case Action::Inspect: {
        const auto v = static_cast<const Observation *>(args->pPrivateDriverData)->value;
        if (v.kind == 18) {
            if (v.values[0] >= U(DxSlot::Count))
                return STATUS_INVALID_PARAMETER;
            auto &record = dxResults[v.values[0]];
            if (v.values[2] && !record.clients++) {
                record.firstPid = caller;
                record.firstRole = role;
            }
            if ((v.values[1] >> 31) && !record.failed++) {
                record.pid = caller;
                record.role = role;
                record.hr = v.values[1];
            }
            return STATUS_SUCCESS;
        }
        if (v.kind == 14) {
            ++broker::residency[0];
            for (U i = 0; i < 14; ++i)
                broker::residency[i+1] += v.values[i];
            return STATUS_SUCCESS;
        }
        if (v.kind == 17) {
            ++renderAudit.movingClients;
            return STATUS_SUCCESS;
        }
        if (v.kind == 13 || v.kind == 15) {
            auto &record = broker::issues[v.kind == 15];
            if (!record.devices) {
                record.pid = caller;
                record.role = role;
                for (U i = 0; i < 14; ++i)
                    record.values[i] = v.values[i];
            }
            ++record.devices;
            return STATUS_SUCCESS;
        }
        if (v.kind == 11 || v.kind == 12) {
            if (life) {
                auto &e = v.kind == 11 ? life->closedMap : life->empty;
                auto x = v.values;
                if (!e.reports)
                    e = {0, caller, role, x[0], x[1], x[2], x[3], x[4], x[5], x[6], x[7]};
                ++e.reports;
            }
            return STATUS_SUCCESS;
        }
        if (!v.kind || v.kind > 10)
            return STATUS_INVALID_PARAMETER;
        auto &first = v.kind <= 8 ? s->samples[!!ctx->compositor][v.kind - 1]
                                  : s->transfers[!!ctx->compositor][v.kind - 9];
        if (!first.kind)
            first = v;
        return STATUS_SUCCESS;
    }
    case Action::Maps: {
        const auto &m = *static_cast<const MapReport *>(args->pPrivateDriverData);
        Fence count = 0;
        for (U v : m.modes)
            count += v;
        if (!count || count > 64 || count != r.done || r.serial > count * wd::maxStorage)
            return STATUS_INVALID_PARAMETER;
        for (U i = 0; i <= U(!!ctx->compositor); ++i) {
            s->traffic[i][0].bytes += r.serial;
            s->traffic[i][0].calls += count;
            ++mapGroups[i][0];
            for (U j = 0; j < 5; ++j)
                mapGroups[i][j + 1] += m.modes[j];
        }
        s->uploadBytes += r.serial;
        return STATUS_SUCCESS;
    }
    case Action::BufferUploads:
        if (!r.done || r.done > 64 || r.serial < r.done ||
            r.serial > Fence(r.done) * wd::maxStorage)
            return STATUS_INVALID_PARAMETER;
        for (U i = 0; i <= U(!!ctx->compositor); ++i) {
            auto &cell = s->traffic[i][1];
            cell.bytes += r.serial;
            cell.calls += r.done;
        }
        s->uploadBytes += r.serial;
        return STATUS_SUCCESS;
    case Action::Repeated279:
    case Action::Upload: {
        const bool grouped = r.action == Action::Repeated279;
        const U count = grouped ? r.done : 1u, bucket = grouped ? 2u : r.done;
        const U profile = r.module.id;
        const Fence size279 = r.serial;
        if (bucket >= 4 || size279 > wd::maxStorage || profile >= 128 ||
            (grouped && (!count || count > maxReports279 || !repeat279(profile, size279))))
            return STATUS_INVALID_PARAMETER;
        const Fence total = size279 * count;
        if (bucket >= 2) {
            caller = broker::caller279();
            auto &src = source279(caller);
            src.bytes += total;
            src.calls += count;
            ++src.reports;
            if (grouped) src.grouped += count;
            if ((profile & 3u)==1u) src.whole += total;
            if (profile & 32u) src.repeated += total;
            if (size279==262144) src.tiles += count;
        }
        for (U i = 0; i <= U(!!ctx->compositor); ++i) {
            if (bucket >= 2) {
                const U mask = (1u << (profile & 3u)) | ((profile >> 2) << 4);
                for (U j = 0; j < 9; ++j)
                    if (mask & (1u << j)) {
                        auto &v = uploadKinds[i][j];
                        v.bytes += total;
                        v.calls += count;
                    }
            }
            auto &cell = s->traffic[i][bucket];
            cell.bytes += total;
            cell.calls += count;
        }
        s->uploadBytes += total;
        return STATUS_SUCCESS;
    }
    case Action::Register: {
        if ((!s->catalog && !s->lookup) || ctx->lastModule == ~U(0))
            return STATUS_NOT_SUPPORTED;
        if (size < sizeof(Control) + sizeof(Source) || size > sizeof(Register))
            return STATUS_INVALID_PARAMETER;
        const auto &entry = *static_cast<const Register *>(args->pPrivateDriverData);
        const auto &src = entry.source;
        if (src.words > maxWords || size != sizeof(Control) + sizeof(Source) + src.words * 4 ||
            !validSource(src, entry.tokens))
            return STATUS_INVALID_PARAMETER;
        if (s->catalog)
            return broker::registerSource(*s, *ctx, r, &entry);
        // Only a driver-owned immutable catalog can return a program. Caller
        // supplies tokenized source, never code addresses, masks or module ids.
        Module m{ctx->lastModule + 1};
        const void *code = s->lookup(s->encoder, src, entry.tokens, m.used);
        if (!code)
            return STATUS_NOT_SUPPORTED;
        if (!publishShader(*s, *ctx, src.stage, m, code))
            return STATUS_INSUFFICIENT_RESOURCES;
        r.module = m;
        return STATUS_SUCCESS;
    }
    case Action::Abandon:
    case Action::Compiled:
        return broker::registerSource(*s, *ctx, r, nullptr);
    case Action::Forget:
        for (auto &slot : s->shaders)
            if (slot.code && slot.owner == ctx->namespaceId && slot.module.id == r.module.id &&
                !slot.closing) {
                slot.closing = true;
                ++ctx->closing;
                reap(*s, *ctx);
                return STATUS_SUCCESS;
            }
        return STATUS_INVALID_HANDLE;
    case Action::Snapshot:
        r.serial = ctx->issued;
        return STATUS_SUCCESS;
    case Action::Poll:
        if (r.serial > ctx->issued)
            return STATUS_INVALID_PARAMETER;
        r.done = r.serial <= ctx->finished;
        return STATUS_SUCCESS;
    default:
        return STATUS_NOT_SUPPORTED;
    }
}
} // namespace zorn::desktop
