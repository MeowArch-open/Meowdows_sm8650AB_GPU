#include "broker.h"
namespace zorn::desktop::broker {
namespace {
bool pinned(void *owner, const adreno::Program *p) {
    for (auto &slot : static_cast<Scheduler *>(owner)->shaders)
        if (slot.code == p)
            return true;
    return false;
}
#ifndef ZORN_COMPILER_TEST
bool serviceUser() {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || ExGetPreviousMode() != UserMode ||
        PsGetCurrentProcessId() != PsGetProcessId(PsGetCurrentProcess()))
        return false;
    BOOLEAN copy, effective;
    SECURITY_IMPERSONATION_LEVEL level;
    if (auto acting =
            PsReferenceImpersonationToken(PsGetCurrentThread(), &copy, &effective, &level)) {
        PsDereferenceImpersonationToken(acting);
        return false;
    }
    // The virtual account NT SERVICE\ZornIR3, as TokenUser. Administrator
    // rights, a caller-supplied PID or an impersonation token do not suffice.
    struct IdentitySid {
        UCHAR revision, count;
        SID_IDENTIFIER_AUTHORITY authority;
        ULONG values[6];
    };
    static IdentitySid sid{1,
                           6,
                           SECURITY_NT_AUTHORITY,
                           {80, 2372837791u, 3724817814u, 2195449251u, 3182064031u, 3295718862u}};
    auto token = PsReferencePrimaryToken(PsGetCurrentProcess());
    if (!token)
        return false;
    void *info = nullptr;
    NTSTATUS status = SeQueryInformationToken(token, TokenUser, &info);
    bool ok =
        NT_SUCCESS(status) && info && RtlEqualSid(&sid, static_cast<PTOKEN_USER>(info)->User.Sid);
    if (info)
        ExFreePool(info);
    PsDereferencePrimaryToken(token);
    return ok;
}
#else
extern "C" bool isTestCompiler();
bool serviceUser() {
    return isTestCompiler();
}
#endif
} // namespace
U caller279(){
#ifdef ZORN_COMPILER_TEST
    return 0;
#else
    return HandleToULong(PsGetProcessId(PsGetCurrentProcess()));
#endif
}
U compositorPid(U &pid, U &role, U &app) {
    app = 0;
    pid = role = 0;
#ifndef ZORN_COMPILER_TEST
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return 0;
    pid = HandleToULong(PsGetProcessId(PsGetCurrentProcess()));
    PUNICODE_STRING path = nullptr;
    auto status = SeLocateProcessImageName(PsGetCurrentProcess(), &path);
    if (!NT_SUCCESS(status) || !path)
        return 0;
    const UNICODE_STRING names[] = {
        RTL_CONSTANT_STRING(L"\\Windows\\System32\\dwm.exe"),
        RTL_CONSTANT_STRING(L"\\Windows\\System32\\LogonUI.exe"),
        RTL_CONSTANT_STRING(L"\\Windows\\System32\\winlogon.exe"),
        RTL_CONSTANT_STRING(L"\\Windows\\explorer.exe"),
        RTL_CONSTANT_STRING(L"\\LockApp.exe"),
    };
    for (U i = 0; i < RTL_NUMBER_OF(names); ++i)
        if (RtlSuffixUnicodeString(&names[i], path, TRUE)) {
            role = i + 1;
            break;
        }
    // Reuse the existing PASSIVE_LEVEL lookup. Keep role and access logic unchanged.
    app = role;
    if (!app) {
        const UNICODE_STRING extra[] = {
            RTL_CONSTANT_STRING(L"\\msedge.exe"), RTL_CONSTANT_STRING(L"\\msedgewebview2.exe"),
            RTL_CONSTANT_STRING(L"\\planes.exe"), RTL_CONSTANT_STRING(L"\\SystemSettings.exe"),
            RTL_CONSTANT_STRING(L"\\StartMenuExperienceHost.exe")
        };
        for (U i=0; i<RTL_NUMBER_OF(extra); ++i)
            if (RtlSuffixUnicodeString(&extra[i],path,TRUE)) {app=6+i;break;}
    }
    ExFreePool(path);
    if (role == 1)
        return pid;
#endif
    return 0;
}
NTSTATUS serve(Adapter &a, const DXGKARG_ESCAPE &args) {
    if (args.hContext || args.hDevice || args.Flags.Value || !args.pPrivateDriverData ||
        ULONG_PTR(args.pPrivateDriverData) % 8 ||
        (args.PrivateDriverDataSize != sizeof(Poll) && args.PrivateDriverDataSize != sizeof(Work) &&
         args.PrivateDriverDataSize != sizeof(Answer)))
        return STATUS_INVALID_PARAMETER;
    if (!serviceUser())
        return STATUS_ACCESS_DENIED;
    Lock guard(a);
    auto s = static_cast<Scheduler *>(a.scheduler);
    if (!s || !s->catalog || s->failed || a.space.lost)
        return STATUS_DEVICE_NOT_READY;
    if (args.PrivateDriverDataSize == sizeof(Poll)) {
        auto &p = *static_cast<Poll *>(args.pPrivateDriverData);
        if (!correct(p.protocol))
            return STATUS_INVALID_PARAMETER;
        if (p.pending == 0x43504143u)
            InterlockedCompareExchange(&s->capture, 1, 0);
        if (p.pending == 0x374c5044u)
            InterlockedCompareExchange(&s->capture, 2, 0);
        s->servicePolls++;
        p.pending = 0;
        for(U i=0;i<s->catalog->capacity();++i)
            if(s->catalog->at(i).phase == Phase::Queued) {
                p.pending = 1;
                break;
            }
        return STATUS_SUCCESS;
    }
    bool ok = args.PrivateDriverDataSize == sizeof(Work)
                  ? s->catalog->fetch(*static_cast<Work *>(args.pPrivateDriverData))
                  : s->catalog->deliver(*static_cast<Answer *>(args.pPrivateDriverData));
    return ok ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}
void cancel(Scheduler &s, Context &c) {
    if (!s.catalog || !c.request)
        return;
    if (auto e = s.catalog->find(c.request))
        s.catalog->release(*e);
    c.request = 0;
}
// No waiting for the compiler inside a kernel DDI or under any lock.
// UMD polls outside Escape. Context/rundown owns exactly one waiter.
NTSTATUS registerSource(Scheduler &s, Context &c, Control &r, const Register *src) {
    if (!s.catalog || c.lastModule == ~U(0))
        return STATUS_DEVICE_NOT_READY;
    if (src) {
        if (c.request)
            return STATUS_DEVICE_BUSY;
        auto e = s.catalog->request(src->source, src->tokens, &s, pinned);
        if (!e) {
            ++s.catalogMisses;
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        c.request = e->ticket;
        r.serial = c.request;
    }
    if (!r.serial || r.serial != c.request)
        return STATUS_INVALID_HANDLE;
    auto e = s.catalog->find(c.request);
    if (!e)
        return STATUS_INVALID_HANDLE;
    if (r.action == Action::Abandon) {
        cancel(s, c);
        return STATUS_SUCCESS;
    }
    r.module = {};
    if (e->phase == Phase::Compiling || e->phase == Phase::Queued)
        return STATUS_SUCCESS;
    // Count final replies only. The key identifies a token stream, not its signature.
    for (auto &item : s.shaderReports) {
        if (item.count && (item.key != e->key || item.stage != U(e->source.stage) ||
                           item.words != e->source.words || item.rejection != e->rejection))
            continue;
        if (!item.count)
            item = {e->key, U(e->source.stage), e->source.words, e->rejection, 0, 0};
        item.count++;
        item.dwmCount += c.compositor != 0;
        break;
    }
    cancel(s, c);
    if (e->phase != Phase::Ready)
        return STATUS_NOT_SUPPORTED;
    const auto &h = e->binary.info;
    Module m{c.lastModule + 1, {h.constants, h.samplers, {h.images, 0, 0, 0}}};
    if (!publishShader(s, c, e->source.stage, m, &e->program))
        return STATUS_INSUFFICIENT_RESOURCES;
    r.module = m;
    return STATUS_SUCCESS;
}
} // namespace zorn::desktop::broker
