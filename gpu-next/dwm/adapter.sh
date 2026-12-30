#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
dir=${ZORN_DWM_OUT:-$PWD/dwm/out}
k=${ZORN_WDK:-/tmp/zwdk/c}
i=$k/Include/10.0.26100.0
mkdir -p "$dir/sdk"
python3 ../display/runtime/overlay15.py "$k" > "$dir/overlay.json"
python3 -B dwm/table.py "$i/um/d3d10umddi.h" > "$dir/sdk/slots.inc"
build(){
    local arch=$1 machine=$2 define=$3 dst="$dir/windows/$1" src
    mkdir -p "$dst/objects"
    local -a objects=()
    for src in adapter runtime stream upload transfers present draw resource loader adapter-check resource-check mpo-check;do
        local -a gs=(/GS)
        if [[ $src == *-check ]]; then gs=(/GS-); fi
        clang-cl --target="$arch-pc-windows-msvc" /std:c++17 /c /O2 /Zl /GR- "${gs[@]}" /WX \
            /clang:-ivfsoverlay /clang:"$dir/overlay.json" \
            /clang:-Wno-nonportable-include-path /clang:-Wno-invalid-token-paste \
            /clang:-Wno-ignored-attributes /clang:-Wno-pragma-pack /external:W0 \
            /D"_${define}_" /D"$define" /D_WIN32_WINNT=0x0A00 /DWIN32_LEAN_AND_MEAN /DNOMINMAX \
            /DD3D_UMD_INTERFACE_VERSION=0x5023 /DDXGKDDI_INTERFACE_VERSION=0x5023 \
            /external:I"$dir/sdk" /external:I"$i/shared" /external:I"$i/um" /external:I"$i/km/crt" /external:I"$i/ucrt" \
            /Fo"$dst/objects/$src.obj" dwm/"$src.cpp"
        if [[ $src != *-check ]]; then objects+=("objects/$src.obj"); fi
    done
    (
    cd "$dst"
    printf 'LIBRARY ntdll.dll\nEXPORTS\nmemcmp\nmemcpy\nmemset\nRtlCaptureStackBackTrace\nRtlPcToFileHeader\nRtlImageNtHeader\n' > objects/crt.def
    printf 'LIBRARY kernel32.dll\nEXPORTS\nLoadLibraryExW\nFreeLibrary\nGetProcAddress\nExitProcess\nGetTickCount64\nSleep\n' > objects/base.def
    for src in crt base;do
        lld-link /lib /machine:"$machine" /def:"objects/$src.def" /out:"objects/$src.lib"
    done
    lld-link /nodefaultlib /dll /machine:"$machine" /entry:enter /include:_load_config_used /export:OpenAdapter10_2 /out:ZornDX11.dll "${objects[@]}" objects/crt.lib objects/base.lib
    lld-link /nodefaultlib /machine:"$machine" /entry:start /subsystem:console /out:adapter-check.exe objects/adapter-check.obj objects/{base,crt}.lib
    lld-link /nodefaultlib /machine:"$machine" /entry:start /subsystem:console /out:resource-check.exe objects/resource-check.obj objects/{base,crt}.lib
    lld-link /nodefaultlib /machine:"$machine" /entry:start /subsystem:console /out:mpo-check.exe objects/mpo-check.obj objects/{base,crt}.lib
    llvm-readobj --coff-exports --coff-imports --coff-load-config ZornDX11.dll >adapter-link.txt
    grep -q 'Name: OpenAdapter10_2' adapter-link.txt
    grep -Eq 'SecurityCookie: 0x[1-9A-Fa-f]' adapter-link.txt
    echo "PASS $machine DDI export and load configuration"
    )
}
build aarch64 arm64 ARM64
if [[ ${1:-} == --check ]]; then
    build x86_64 x64 AMD64
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT
    export WINEPREFIX="$tmp/prefix" WINEDEBUG=-all WINEDLLOVERRIDES=mscoree,mshtml,winemenubuilder.exe=d DISPLAY='' WAYLAND_DISPLAY=''
    cd "$dir/windows/x86_64"
    rc=0
    timeout 45 wine adapter-check.exe || rc=$?
    timeout 35 wineserver -w
    if [[ $rc != 0 ]]; then echo "Loader test failed at $rc"; exit "$rc";fi
    echo "PASS x64 Wine DLL load, negotiation, simulated device creation, format, unsupported dispatch and teardown"
fi
