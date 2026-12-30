"""Check D3D11 token to A750 binary compilation with independent slot assertions."""

import os
import struct
import subprocess as sp
import tempfile
from pathlib import Path

from draw import OUT, PIXEL, VERTEX, arguments, compile_ddi, convert, scan


def tokens(src, profile):
    [chunks] = list(scan(convert(src, "-x", "hlsl", "-p", profile, "-b", "dxbc-tpf")))
    return arguments(chunks)


def direct_samples(code):
    """Decode direct A750 cat5 SAM from machine code, independent of IR3 metadata."""
    for (op,) in struct.iter_unpack("<Q", code):
        if op >> 61 == 5 and (op >> 54) & 31 == 3:
            if op & (1 << 51):
                raise ValueError("unexpected indirect sampler")
            yield (op >> 25) & 127, (op >> 21) & 15, (op >> 40) & 15


def decode(blob, cases):
    results = []
    for stage, masks in cases:
        header = struct.unpack_from("<11I", blob)
        gen, kind, words, length, inputs, outputs = header[:6]
        if (gen, kind) != (7, stage) or not inputs or not outputs:
            raise ValueError("missing A750 stage IO")
        if words == 0 or words % 2 or words * 4 > length or length % 128:
            raise ValueError("unexpected aligned code length")
        if header[6:9] != masks:
            raise ValueError("DDI to NIR binding drift")
        if any(header[9:]):
            raise ValueError("unexpected A750 prefetch")
        blob = blob[44:]
        code, blob = blob[:length], blob[length:]
        if len(code) != length or not any(code[: words * 4]):
            raise ValueError("missing A750 machine code")
        if stage == 4:
            expected = (masks[2].bit_length() - 1, masks[1].bit_length() - 1, 15)
            if list(direct_samples(code)) != [expected]:
                raise ValueError("incorrect SAM operands")
            count, components, position, slot, reg, mask, offset = struct.unpack_from(
                "<III4B", blob
            )
            if (count, components, slot, mask, offset) != (1, 2, 1, 3, 0) or max(
                position, reg
            ) >= 252:
                raise ValueError("missing or invalid VS to PS float2 route")
            if any(blob[16:140]):
                raise ValueError("unexpected extra varying")
            blob = blob[140:]
        results.append(code)
    if blob:
        raise ValueError("unexpected compiler output")
    return results


def unpack_layout(data, stage):
    fields = struct.unpack_from("<99I", data)
    info = struct.unpack_from("<11I", data, 396)
    length = 440 + info[3]
    if (
        info[:2] != (7, stage)
        or length > len(data)
        or not any(data[440:length])
        or not fields[0]
    ):
        raise ValueError("invalid A750 code and register metadata")
    primary, extra = fields[42] & 0xffff, fields[42] >> 16
    def invalid(reg):
        return reg >= 512 or (reg & 255) >= 252
    if (stage == 0 and fields[41] >= 252 or
            stage == 4 and (invalid(primary) or (extra and invalid(extra - 1)))):
        raise ValueError("invalid result register")
    if fields[8] != sum(1 << i for i in range(32) if fields[9 + i]):
        raise ValueError("input coverage")
    if fields[60] > 4 or any(fields[61 + fields[60] : 65]):
        raise ValueError("invalid prefetch count")
    for cmd in fields[61 : 61 + fields[60]]:
        tex, samp = (cmd >> 10) & 7, (cmd >> 7) & 7
        if cmd >> 26 != 1 or not info[7] & (1 << samp) or not info[8] & (1 << tex):
            raise ValueError("prefetch index out of range")
    return fields, info, data[length:]


def check_layout(data):
    vs, _, data = unpack_layout(data, 0)
    assert vs[8] == 3 and vs[9] & 15 == vs[10] & 15 == 3 and vs[9] != vs[10]
    for t, s in [(5, 3), (1, 7), (9, 3), (5, 9)]:
        packet = data
        ps, info, data = unpack_layout(packet, 4)
        assert info[7:9] == (1 << s, 1 << t)
        assert not ps[60] and not any(info[9:])
        assert list(direct_samples(packet[440:440 + info[3]])) == [(t, s, 15)]
    assert not data


def check():
    if not __debug__:
        raise RuntimeError("checks require assertions")
    windows = OUT / "windows"
    native = [windows / "host/native-probe"]
    shifted = PIXEL.replace(b"t5", b"t1").replace(b"s3", b"s7").replace(b"b2", b"b8")
    samples = [
        (VERTEX, "vs_4_0", (4, 0, 0)),
        (PIXEL, "ps_4_0", (4, 8, 32)),
        (shifted, "ps_4_0", (256, 128, 2)),
        (PIXEL.replace(b"*gain", b"+gain"), "ps_4_0", (4, 8, 32)),
    ]
    cases = []
    data = bytearray()
    for src, profile, expected in samples:
        stream = tokens(src, profile)
        reflection, _ = compile_ddi(stream)  # also runs spirv-val
        assert struct.unpack("<6I", reflection) == (*expected, 0, 0, 0)
        cases.append((0 if profile.startswith("vs") else 4, expected))
        data.extend(stream)
    data *= 2
    cases *= 2
    host = sp.run(native, input=data, stdout=sp.PIPE, check=True, timeout=20).stdout
    generated = decode(host, cases)
    assert generated[:4] == generated[4:] and generated[1] != generated[3]
    bad = bytearray(host)
    # Stale prefetch metadata must be rejected even when SAM is correct.
    struct.pack_into("<I", bad, 44 + len(generated[0]) + 9 * 4, 1 << 5)
    try:
        decode(bad, cases)
    except ValueError as exc:
        if "prefetch" not in str(exc):
            raise
    else:
        raise AssertionError("stale sampler accepted")
    bad = bytearray(host)
    start = 88 + len(generated[0])
    for pos in range(start, start + len(generated[1]), 8):
        (op,) = struct.unpack_from("<Q", bad, pos)
        if list(direct_samples(bad[pos:pos+8])):
            struct.pack_into("<Q", bad, pos, op ^ ((3 ^ 5) << 21))
            break
    try:
        decode(bad, cases)
    except ValueError as exc:
        if "SAM operands" not in str(exc):
            raise
    else:
        raise AssertionError("wrong sampler in machine code accepted")
    first = tokens(VERTEX, "vs_4_0")
    missing = tokens(b"float4 main(float4 p:POSITION):SV_Position{return p;}", "vs_4_0")
    ps = tokens(PIXEL, "ps_4_0")
    unsupported = tokens(PIXEL.replace(b"t5", b"t16"), "ps_4_0")

    expanded = (
        first
        + ps
        + tokens(shifted, "ps_4_0")
        + tokens(PIXEL.replace(b"t5", b"t9"), "ps_4_0")
        + tokens(PIXEL.replace(b"s3", b"s9"), "ps_4_0")
    )
    layout = sp.run(
        [*native, "--layout"], input=expanded, stdout=sp.PIPE, check=True, timeout=20
    ).stdout
    check_layout(layout)

    def negative(execute):
        for vs, fragment in ((first, unsupported), (missing, ps)):
            reference = execute(vs)
            reference.check_returncode()
            rejected = execute(vs + fragment)
            assert rejected.returncode == 3 and rejected.stdout == reference.stdout

    negative(
        lambda raw: sp.run(native, input=raw, check=False, stdout=sp.PIPE, timeout=20)
    )

    with tempfile.TemporaryDirectory() as temp:
        env = dict(
            os.environ,
            WINEPREFIX=str(Path(temp) / "prefix"),
            WINEDEBUG="-all",
            WINEDLLOVERRIDES="mscoree,mshtml,winemenubuilder.exe,winedbg.exe=d",
            DISPLAY="",
            WAYLAND_DISPLAY="",
        )

        def wine(payload, *args):
            return sp.run(
                ["wine", "ir3-probe.exe", *args],
                check=False,
                cwd=windows / "x86_64",
                env=env,
                input=payload,
                stdout=sp.PIPE,
                timeout=60,
            )

        try:
            result = wine(data)
            result.check_returncode()
            assert decode(result.stdout, cases) == generated and result.stdout == host
            result = wine(expanded, "--layout")
            result.check_returncode()
            assert result.stdout == layout
            print(
                "PASS VS attributes, output registers, explicit PS SAM on low and high slots"
            )
            negative(wine)
        finally:
            sp.run(["wineserver", "-w"], env=env, timeout=30, check=False)

    print(
        f"PASS x64 Wine and host DDI to IR3, {len(cases)} A750 outputs, "
        f"{sum(map(len, generated))} aligned bytes. ARM64 linked only. No GPU execution."
    )
    print(
        "PASS t5/s3 and t1/s7 SAM, stale prefetch and injected s5 rejected, arithmetic changed binary, t16 refused."
    )

    print(
        "PASS 6 VS/PS links, float2 location 1 reaches offset 0, missing output refused."
    )


if __name__ == "__main__":
    check()
