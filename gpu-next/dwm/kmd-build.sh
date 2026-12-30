#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
dir=${ZORN_DWM_OUT:-$PWD/dwm/out}
mkdir -p "$dir"
packets=${ZORN_PACKET_HEADER:-$PWD/pe178/out/packets.inc}
sha256sum -c --quiet <<'SUMS'
c1926225bd859d3e59f9963dfb79c4bfcebf1935c106170eda2431ebe90f8794  pe177/out/handoff.inc
fa87d7ff679532f9d14143f46940b61d7992cce27287f53ca73ebe8ac00d1dc7  pe175/panel.h
90b15aad4114acc4dc7df44655ee071b9b0f03c487aea36635bc8e5eac02e54d  scanout.h
SUMS
# KMD needs the HFI doorbells and the RBBM interrupt mask and W1C registers.
# Keep the verified cold-boot mapping for every other register and PE build.
sed 's/i==MEM||i==CB/i==GMU||i==MEM||i==CB||i==RBBM/;s@#include "../../../stable152/src/engine.h"@#include "zorn_engine.h"@' pe177/out/handoff.inc >"$dir/dwm_handoff.inc"
grep -q 'i==GMU||i==MEM||i==CB||i==RBBM' "$dir/dwm_handoff.inc"
printf '#include "%s/../stable152/src/engine.h"\n' "$PWD" >"$dir/zorn_engine.h"
cp "$packets" "$dir/packets.inc"
(cd "$dir"; echo "34ea44bd8d71f415cf599f2295421930693b29304eaba79c5377fcd676b57d04  packets.inc" | sha256sum -c -)
k=${ZORN_WDK:-/tmp/zwdk/c}
i=$k/Include/10.0.26100.0
python3 ../display/runtime/overlay15.py "$k" > "$dir/overlay.json"
common=(--target=aarch64-pc-windows-msvc /std:c++17 /c /O2 /Zl /kernel /GR- /GS /WX)
common+=(/I"$dir" /DZORN_WIDE_APERTURE)
compile(){
    local file=$1 name=$2
    shift 2
    clang-cl "${common[@]}" /clang:-ivfsoverlay /clang:"$dir/overlay.json" \
        /clang:-Wno-nonportable-include-path /clang:-Wno-invalid-token-paste \
        /clang:-Wno-sizeof-array-div /clang:-Wno-ignored-attributes /clang:-Wno-pragma-pack \
        /clang:-Wno-ignored-pragma-intrinsic \
        /external:W0 /D_ARM64_ /DARM64 /D_KERNEL_MODE /DNTDDI_VERSION=0x0A00000C /D_WIN32_WINNT=0x0A00 \
        /DDXGKDDI_INTERFACE_VERSION=0x5023 /external:I"$i/km" /external:I"$i/shared" /external:I"$i/km/crt" /external:I"$i/um" \
        "$@" /Fo"$dir/$name.obj" "$file.cpp"
}
for unit in "${@:-caps}"; do compile "dwm/kmd/$unit" "mini-$unit";done
if [[ $# != 0 ]];then exit 0;fi
for unit in engine entry modes; do compile "dwm/kmd/$unit" "mini-$unit";done
compile engine engine /DZORN_DWM_VERIFIED_CB0
l=$k/Lib/10.0.26100.0/km/ARM64
cd "$dir"
objs=(mini-{caps,engine,entry,modes}.obj {frames,backing,aperture,wddm,cb0,packets,submit,engine,path,context,control,broker,store,a750,shaders,worker,plane,capture,device}.obj)
lld-link /tsaware:no /driver /base:0x180000000 /filealign:4096 /release /subsystem:native,10.00 /machine:arm64 /entry:GsDriverEntry /nodefaultlib /out:ZornDwm280.sys "${objs[@]}" /libpath:"$l" displib.lib aux_klib.lib ntoskrnl.lib libcntpr.lib hal.lib bufferoverflowfastfailk.lib
llvm-nm "${objs[@]}" > mini-symbols.txt
if grep -E 'GLOBAL__sub_I|_Init_thread|isTestCompiler|__imp_Sleep|offlineEncode' mini-symbols.txt; then exit 1;fi
llvm-readobj --coff-load-config --coff-imports ZornDwm280.sys > mini-link.txt
grep -E 'DxgkInitialize|SecurityCookie: 0x[1-9A-Fa-f]' mini-link.txt
