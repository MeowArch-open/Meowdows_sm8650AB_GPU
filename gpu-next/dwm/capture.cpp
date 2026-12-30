#include <ntifs.h>
extern "C" __declspec(noinline) void copyRenderData(void *dst, const void *src, SIZE_T bytes) {
    RtlCopyMemory(dst, src, bytes);
}
