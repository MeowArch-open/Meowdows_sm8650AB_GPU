// Validate the signed KMD's encoder in the QEMU fixture. Verify the complete
// command stream independently against Turnip with validate_blit.py.
static U testBufferCommand() {
    static Builder b{};
    static U words[23000];
    constexpr U capacity = 16u << 20;
    constexpr U src = window, dst = window + capacity;
    Header h{resourceMagic, capacity, 1, capacity, 0, 0, bufferData, 0, 0};
    Header smaller = h;
    const Header *headers[] = {&smaller, &h};
    auto &l = b.list;
    CHECK(b.begin(7));
    CHECK(b.add(Kind::Copy, {12, 0, 16396, 1}, 8, 4, 0, 0) == Added::Ok);
    l.magic = byteCopy;
    CHECK(validBytes(l) && validTransfers(l, headers));
    CHECK(!encodeBufferCopy(words, 230, l, headers, dst, src) && !words[0]);
    CHECK(!encodeBufferCopy(words, 231, l, headers, dst, dst));
    CHECK(!encodeBufferCopy(words, 231, l, headers, src + pageBytes, src));
    CHECK(!encodeBufferCopy(words, 231, l, headers, window + pageBytes * segmentPages, src));
    CHECK(!encodeBufferCopy(words, 231, l, headers, dst, src + 4));
    CHECK(encodeBufferCopy(words, 231, l, headers, dst, src) == 231);
    CHECK(words[207] == 0x50004b && words[209] == src && words[214] == dst &&
          words[218] == 3 && words[219] == 4101 && words[221] == 256);
    smaller.w = 16404;
    smaller.pitch = 16448;
    CHECK(!validTransfers(l, headers));
    smaller = h;
    auto &op = l.ops[0];
    op.to.x = op.sx = 0;
    constexpr U observed[] = {210, 3030};
    for (U len : observed) {
        op.to.w = len;
        CHECK(encodeBufferCopy(words, 231, l, headers, dst, src) == 231);
        CHECK(words[207] == 0x500003 && words[208] == 0x8000 + len && words[218] == 0 &&
              words[219] == len - 1 && words[222] == ((len - 1) << 8) && words[225] == 0x702c0001);
    }
    op.sx = 3;
    op.to.x = 30;
    op.to.w = 17001;
    CHECK(encodeBufferCopy(words, 252, l, headers, dst, src) == 252);
    CHECK(words[219] == 16383 && words[230] == src + 0x3fc0 && words[235] == dst + 0x4000 &&
          words[239] == 0 && words[240] == 646 && words[242] == (37u << 8));
    op.sx = op.to.x = 0;
    op.to.w = capacity;
    CHECK(encodeBufferCopy(words, 23000, l, headers, dst, src) == 205 + 64 * 21);
    op.to.w--;
    op.sx = 1;
    U n = encodeBufferCopy(words, 23000, l, headers, dst, src);
    CHECK(n > 21000 && n < 23000 && words[n - 1] == 0x20 &&
          !encodeBufferCopy(words, n - 1, l, headers, dst, src));
    op.to.x = 4;
    CHECK(!validBytes(l));
    op.to.x = ~3u;
    CHECK(!validBytes(l));
    smaller = h = {resourceMagic, 1024, 3, 4096, 87, 11, mipImage, 0, 0};
    op.to.x = op.sx = 0;
    op.to.w = 20480;
    CHECK(encodeBufferCopy(words, 23000, l, headers, dst, src) == 226);
    CHECK(!encodeBufferCopy(words, 23000, l, headers, src + 4 * pageBytes, src));
    smaller.stride = 10;
    CHECK(!validTransfers(l, headers));
    smaller = h;
    op.to.w--;
    CHECK(!validTransfers(l, headers));
    return 0;
}
