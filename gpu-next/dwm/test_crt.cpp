// Freestanding QEMU test only. No OS import library is linked into the ELF.
using Size = unsigned long long;
extern "C" void *memset(void *dst, int c, Size n) {
    auto d = static_cast<volatile unsigned char *>(dst);
    while (n--)
        *d++ = static_cast<unsigned char>(c);
    return dst;
}
extern "C" void *memcpy(void *dst, const void *src, Size n) {
    auto d = static_cast<volatile unsigned char *>(dst);
    auto s = static_cast<const unsigned char *>(src);
    while (n--)
        *d++ = *s++;
    return dst;
}
