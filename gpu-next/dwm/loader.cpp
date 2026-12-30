// Freestanding Windows 11 PE. The loader seeds the /GS cookie before entry.
// Refuse initialization if it did not process our load configuration.
#include <windows.h>
#include <intrin.h>
extern "C" {
int _fltused = 0;
constexpr ULONG_PTR initial = 0x2b992ddfa232ull;
ULONG_PTR __security_cookie = initial;
void __security_check_cookie(ULONG_PTR cookie) {
    if (cookie != __security_cookie)
        __fastfail(FAST_FAIL_STACK_COOKIE_CHECK_FAILURE);
}
extern const IMAGE_LOAD_CONFIG_DIRECTORY64 _load_config_used = {
    sizeof(IMAGE_LOAD_CONFIG_DIRECTORY64),          0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    reinterpret_cast<ULONG_PTR>(&__security_cookie)};
BOOL WINAPI enter(HINSTANCE, DWORD reason, LPVOID) {
    return reason != DLL_PROCESS_ATTACH || (__security_cookie && __security_cookie != initial);
}
}
