// Compiles tokenized shader requests only. No driver PM4, MMIO, application
// handles, device VAs, framebuffer mapping, adapter locks, or GPU submissions.
#include "exchange.h"
#include <string.h>
#ifdef ZORN_COMPILER_CHECK
#include <stdio.h>
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#endif
#else
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
namespace zorn::desktop::broker {
namespace {
struct Compile {
    ir3_compiler *compiler;
    Work input;
    Answer output;
    static bool finish(void *self, const U *spirv, U words, const Usage &reflection) {
        auto &job = *static_cast<Compile *>(self);
        auto &product = job.output.stage;
        bool vertex = job.input.source.stage == Stage::Vertex;
        a750_stage stage{};
        if (!compile_a750(job.compiler, vertex, spirv, words, &stage))
            return false;
        auto &info = stage.info;
        bool ok = info.bytes && info.bytes <= sizeof(product.code) &&
                  reflection.constants == info.constants && reflection.samplers == info.samplers &&
                  reflection.images[0] == info.images && !reflection.images[1] &&
                  !reflection.images[2] && !reflection.images[3] &&
                  layout_a750(&stage, &product.state);
        if (ok) {
            product.info = info;
            memcpy(product.code, stage.code, info.bytes);
        }
        release_a750(&stage);
        return ok;
    }
    void process() {
        output = {};
        output.protocol = identity;
        output.ticket = input.ticket;
        if (!compiler || !correct(input.protocol) || !input.ticket ||
            input.source.words > requestWords || !validSource(input.source, input.tokens))
            return;
        output.success = translate(input.source, input.tokens, this, finish);
    }
};
static Compile job;
#ifdef ZORN_COMPILER_CHECK
int check() {
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) < 0 || _setmode(_fileno(stdout), _O_BINARY) < 0)
        return 1;
#endif
    job.compiler = open_a750();
    if (!job.compiler)
        return 2;
    while (fread(&job.input, 1, sizeof(job.input), stdin) == sizeof(job.input)) {
        job.process();
        if (fwrite(&job.output, 1, sizeof(job.output), stdout) != sizeof(job.output))
            return 3;
    }
    close_a750(job.compiler);
    return ferror(stdin) || fflush(stdout);
}
#else
// Mirrors the fixed ARM64 and x64 fields in d3dkmthk.h. See exchange_check.cpp.
struct Adapter {
    U handle, low, high, sources, precise;
};
struct Adapters {
    U count;
    Adapter *data;
};
struct Query {
    U adapter, type;
    void *data;
    U size;
};
struct Escape {
    U adapter, device, type, flags;
    void *data;
    U size, context;
};
static_assert(sizeof(Adapter) == 20 && sizeof(Adapters) == 16 && sizeof(Query) == 24 &&
              sizeof(Escape) == 32);
using Enumerate = LONG(WINAPI *)(Adapters *);
using Inspect = LONG(WINAPI *)(const Query *);
using Message = LONG(WINAPI *)(const Escape *);
using Close = LONG(WINAPI *)(const U *);
SERVICE_STATUS_HANDLE service;
HANDLE cancel;
volatile LONG capture;
SERVICE_STATUS state{SERVICE_WIN32_OWN_PROCESS};
void status(DWORD phase, DWORD code = 0) {
    state.dwCurrentState = phase;
    state.dwControlsAccepted =
        phase == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    state.dwWin32ExitCode = code;
    SetServiceStatus(service, &state);
}
void WINAPI stop(DWORD what) {
    if (what == 179 || what == 180)
        InterlockedCompareExchange(&capture, LONG(what), 0);
    if (what == SERVICE_CONTROL_STOP || what == SERVICE_CONTROL_SHUTDOWN)
        SetEvent(cancel);
}
void WINAPI run(DWORD, LPWSTR *) {
    cancel = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!cancel)
        return;
    service = RegisterServiceCtrlHandlerW(L"ZornIR3", stop);
    if (!service) {
        CloseHandle(cancel);
        return;
    }
    status(SERVICE_START_PENDING);
    auto dll = LoadLibraryExW(L"gdi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto enumerate = reinterpret_cast<Enumerate>(GetProcAddress(dll, "D3DKMTEnumAdapters2"));
    auto query = reinterpret_cast<Inspect>(GetProcAddress(dll, "D3DKMTQueryAdapterInfo"));
    auto message = reinterpret_cast<Message>(GetProcAddress(dll, "D3DKMTEscape"));
    auto release = reinterpret_cast<Close>(GetProcAddress(dll, "D3DKMTCloseAdapter"));
    job.compiler = open_a750();
    if (!enumerate || !query || !message || !release || !job.compiler) {
        status(SERVICE_STOPPED, ERROR_PROC_NOT_FOUND);
        return;
    }
    status(SERVICE_RUNNING);
    U handle = 0, delay = 0;
    // A different firmware profile has no ZRN0179. Do not keep a polling
    // service alive after a return to the regular display driver.
    U misses = 0;
    while (WaitForSingleObject(cancel, delay) == WAIT_TIMEOUT) {
        if (!handle) {
            if (++misses > 120)
                break;
            Adapter items[16]{};
            Adapters list{16, items};
            delay = 250;
            if (enumerate(&list) < 0 || list.count > 16)
                continue;
            for (U i = 0; i < list.count; i++) {
                Identity check{};
                auto h = items[i].handle;
                Query q{h, 0, &check, sizeof(check)};
                if (!handle && query(&q) >= 0 && correct(check))
                    handle = h;
                else
                    release(&h);
            }
            if (!handle)
                continue;
        }
        auto exchange = [&](void *obj, U size) {
            Escape e{handle, 0, 0, 0, obj, size, 0};
            return message(&e) >= 0;
        };
        Poll poll{identity};
        const auto command = InterlockedExchange(&capture, 0);
        if (command == 179)
            poll.pending = 0x43504143u;
        else if (command == 180)
            poll.pending = 0x374c5044u; // DPL7, fixed display test, no client pixels
        if (!exchange(&poll, sizeof poll)) {
            release(&handle);
            handle = 0;
            delay = 250;
            continue;
        }
        if (!poll.pending) {
            delay = delay < 16 ? delay + 1 : 16;
            continue;
        }
        job.input.protocol = identity;
        job.input.ticket = 0;
        if (!exchange(&job.input, sizeof(Work))) {
            release(&handle);
            handle = 0;
            delay = 250;
            continue;
        }
        if (!job.input.ticket) {
            delay = delay < 16 ? delay + 1 : 16;
            continue;
        }
        misses = 0;
        job.process();
        if (!exchange(&job.output, sizeof(Answer))) {
            release(&handle);
            handle = 0;
        }
        delay = 0;
    }
    status(SERVICE_STOP_PENDING);
    if (handle)
        release(&handle);
    close_a750(job.compiler);
    FreeLibrary(dll);
    status(SERVICE_STOPPED);
    CloseHandle(cancel);
}
#endif
} // namespace
} // namespace zorn::desktop::broker
int main() {
#ifdef ZORN_COMPILER_CHECK
    return zorn::desktop::broker::check();
#else
    wchar_t name[] = L"ZornIR3";
    SERVICE_TABLE_ENTRYW table[] = {{name, zorn::desktop::broker::run}, {nullptr, nullptr}};
    return StartServiceCtrlDispatcherW(table) ? 0 : 1;
#endif
}
