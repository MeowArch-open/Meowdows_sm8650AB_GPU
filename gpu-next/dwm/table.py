"""Expand the actual D3D11.0 ABI, omitting optional software rasterizer entries."""

import re
import sys
from pathlib import Path

s = Path(sys.argv[1]).read_text()
s = s.split("typedef struct D3D11DDI_DEVICEFUNCS\n{", 1)[1].split(
    "} D3D11DDI_DEVICEFUNCS;", 1
)[0]
s = re.sub(r"#ifdef D3D10PSGP.*?#endif", "", s, flags=re.DOTALL)
fields = re.findall(r"^\s*PFN\w+\s+(pfn\w+);", s, re.MULTILINE)
if (
    len(fields) != len(set(fields))
    or not fields
    or fields[-1] != "pfnRecycleDestroyCommandList"
):
    raise ValueError("unrecognized D3D11.0 function table")
print("#ifdef ZORN_MODERN")
for index, field in enumerate(fields,1):
    print(f"inherit<{index}>(f.{field}, old.{field});")
print("#else")
print(f"static_assert(sizeof(f)=={len(fields)} * sizeof(void*));")
for index, field in enumerate(fields,1):
    print(f"ZORN_DDI({index},f.{field});")

print("#endif")
