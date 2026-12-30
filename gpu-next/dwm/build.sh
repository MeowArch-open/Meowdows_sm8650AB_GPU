#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
dir=${ZORN_DWM_OUT:-$PWD/dwm/out}
mkdir -p "$dir"
packets=${ZORN_PACKET_HEADER:-$PWD/pe178/out/packets.inc}
sha256sum -c --quiet <<'SUMS'
fa87d7ff679532f9d14143f46940b61d7992cce27287f53ca73ebe8ac00d1dc7  pe175/panel.h
90b15aad4114acc4dc7df44655ee071b9b0f03c487aea36635bc8e5eac02e54d  scanout.h
SUMS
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
bash dwm/user.sh
compile dwm/path path
llvm-nm --undefined-only "$dir/path.obj" > "$dir/imports.txt"
grep -q __C_specific_handler "$dir/imports.txt"
grep -q ProbeForRead "$dir/imports.txt"
compile dwm/capture capture
compile dwm/context context
compile dwm/kmd/caps mini-caps
compile dwm/kmd/modes mini-modes
compile dwm/control control
compile dwm/a750 a750
compile dwm/device device
compile dwm/ir3/store store
compile dwm/broker broker
compile dwm/broker broker-test /DZORN_COMPILER_TEST
compile dwm/shaders shaders
compile dwm/plane plane
compile dwm/worker worker
compile dwm/path path-test /DZORN_TEST_USER_MEMORY
for file in wddm cb0 engine;do compile "$file" "$file";done
for file in frames backing aperture packets submit;do
    clang-cl "${common[@]}" /W4 /Fo"$dir/$file.obj" "$file.cpp"
done
clang-cl "${common[@]}" /Fo"$dir/crt.obj" dwm/test_crt.cpp
compile test_wddm test /DZORN_COMMAND_TEST /DZORN_DESKTOP_TEST
compile test_wddm bridge /DZORN_COMMAND_TEST /DZORN_DESKTOP_TEST /DZORN_BRIDGE
(
cd "$dir"
lld-link /machine:arm64 /entry:start /nodefaultlib /base:0x400000 /subsystem:native /out:check.exe \
    frames.obj backing.obj aperture.obj wddm.obj cb0.obj packets.obj submit.obj engine.obj path-test.obj mini-caps.obj mini-modes.obj context.obj control.obj broker-test.obj store.obj a750.obj shaders.obj worker.obj plane.obj capture.obj runtime-test.obj transfers.obj resource.obj upload.obj stream.obj test.obj crt.obj
lld-link /machine:arm64 /entry:start /nodefaultlib /base:0x400000 /subsystem:native /out:bridge.exe \
    frames.obj backing.obj aperture.obj wddm.obj cb0.obj packets.obj submit.obj engine.obj path-test.obj mini-caps.obj mini-modes.obj context.obj control.obj broker-test.obj store.obj a750.obj shaders.obj worker.obj plane.obj capture.obj runtime-test.obj transfers.obj resource.obj upload.obj draw.obj present.obj stream.obj adapter.obj device.obj test_draw-system.obj bridge.obj crt.obj
aarch64-linux-gnu-objcopy --gap-fill=0 -O elf64-littleaarch64 bridge.exe bridge.elf
aarch64-linux-gnu-objcopy --gap-fill=0 -O elf64-littleaarch64 check.exe check.elf
ulimit -c 0
qemu-aarch64-static check.elf >resident.bin 3>command.bin
test "$(wc -c <resident.bin)" -eq 128
echo "PASS D3D11 resource allocation, shared open, padded BGRA, 11-level BGRA, buffer, primary, deferred release (mock runtime and VidMm)."
echo "PASS A750 R2D whole mip chain and byte copies, exact edges, 16 MiB bound, overlap, aperture and padding controls (QEMU)."
echo "PASS ARM64 D3D11 ClearRTV, Copy, CopyRegion, Flush -> Render, Patch, SubmitCommand -> PM4. Mock runtime, DXGK, CP and RAM."
echo "PASS three ordered writers, retained output through partial and reordered stamps, DMA completion gates, 2 shared readers before a writer, 32-bit wrap. 3 flips, forced hold, 5 VSync reports, restore and timeout. Simulated registers."
)
(
cd "$dir"
lld-link /machine:arm64 /entry:start /nodefaultlib /base:0x400000 /subsystem:native /out:draw.exe \
    test_draw.obj runtime.obj transfers.obj draw.obj resource.obj upload.obj stream.obj crt.obj
aarch64-linux-gnu-objcopy --gap-fill=0 -O elf64-littleaarch64 draw.exe draw.elf
)
