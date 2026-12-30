"""Replay only the token stream and fields visible to the D3D11.0 DDI."""

import os
import struct
import subprocess as sp
import tempfile
from collections import Counter
from pathlib import Path

def scan(data, *, full=False):
    def word(i):
        return struct.unpack_from("<I", data, i)[0]

    pos = 0
    while (base := data.find(b"DXBC", pos)) >= 0:
        pos = base + 4
        if len(data) - base < 32 or word(base + 20) != 1:
            continue
        size, n = word(base + 24), word(base + 28)
        if size > len(data) - base or size < 32 + 4 * n or n > 128:
            continue
        chunks = {}
        for i in range(n):
            at = base + word(base + 32 + 4 * i)
            if at < base + 32 + 4 * n or at + 8 > base + size:
                break
            length = word(at + 4)
            if length > base + size - at - 8:
                break
            chunks[data[at : at + 4]] = data[at + 8 : at + 8 + length]
        else:
            yield (chunks, data[base : base + size]) if full else chunks
            pos = base + size


HERE = Path(__file__).resolve().parent
OUT = Path(os.environ.get("ZORN_DWM_OUT", HERE / "out")).resolve()
SDK = Path(os.environ.get("ZORN_VKD3D", "/tmp/zwdk/shader/usr"))


def convert(data, *args):
    env = dict(os.environ, LD_LIBRARY_PATH=str(SDK / "lib"))
    return sp.run(
        [SDK / "bin/vkd3d-compiler", *args],
        input=data,
        stdout=sp.PIPE,
        check=True,
        env=env,
    ).stdout


def arguments(chunks):
    tokens = chunks.get(b"SHDR") or chunks[b"SHEX"]
    version, n = struct.unpack_from("<2I", tokens)
    if len(tokens) != 4 * n or not 3 <= n <= 65536:
        raise ValueError("token count")
    fields = [version >> 16, n]
    for tag in (b"ISGN", b"OSGN"):
        chunk = chunks[tag]
        count, start = struct.unpack_from("<2I", chunk)
        if count > 64 or start + 24 * count > len(chunk):
            raise ValueError("signature")
        fields.append(count)
        for i in range(count):
            _, _, system, _, reg, mask = struct.unpack_from(
                "<6I", chunk, start + 24 * i
            )
            fields.extend((system, reg, mask & 15))
        fields.extend([0] * (3 * (64 - count)))
    return struct.pack("<388I", *fields) + tokens


def compile_ddi(raw):
    result = sp.run([OUT / "compile"], check=True, input=raw, stdout=sp.PIPE).stdout
    code = result[24:]
    sp.run(["spirv-val", "--target-env", "vulkan1.2", "-"], input=code, check=True)
    return result[:24], code


VERTEX = b"""
cbuffer Position:register(b2){float4 transform;}
struct Out {float4 position:SV_Position; float2 uv:TEXCOORD0;};
Out main(float2 pos:POSITION,float2 uv:TEXCOORD0){
    Out o;
    o.position=float4(pos*transform.xy+transform.zw,0,1);
    o.uv=uv;
    return o;
}
"""
PIXEL = b"""
cbuffer Color:register(b2){float4 gain;}
Texture2D<float4> picture:register(t5);
SamplerState texel:register(s3);
float4 main(float4 pos:SV_Position,float2 uv:TEXCOORD0):SV_Target {
    return picture.Sample(texel,uv)*gain;
}
"""


