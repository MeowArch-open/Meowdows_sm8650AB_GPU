#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
dir=${ZORN_DWM_OUT:-$PWD/dwm/out}
k=${ZORN_WDK:-/tmp/zwdk/c}
i=$k/Include/10.0.26100.0
# Isolate the two C headers from the host C library during cross-compilation.
mkdir -p "$dir/sdk/vulkan"
vk=${ZORN_VULKAN_HEADERS:-/usr/include}
cp "$vk"/vulkan/{vulkan_core.h,vk_platform.h} "$dir/sdk/vulkan/"
mkdir -p "$dir/sdk/vk_video"
cp "$vk"/vk_video/*.h "$dir/sdk/vk_video/"
python3 -B dwm/table.py "$i/um/d3d10umddi.h" > "$dir/sdk/slots.inc"
for variant in ir3/exchange_check adapter runtime runtime-test stream upload transfers present draw compiler test_draw test_draw-system raster backend dispatch resource; do
    flags=(/external:I"$dir/sdk")
    mkdir -p "$dir/ir3"
    src=${variant%-system}
    if [[ $variant == adapter ]];then flags+=(/DZORN_NO_OS_UNWIND);fi
    if [[ $variant == test_draw-system ]];then flags+=(/DZORN_BRIDGE);fi
    if [[ $variant == compiler ]];then flags+=(/external:I"${ZORN_VKD3D:-/tmp/zwdk/shader/usr}/include/vkd3d");fi
    if [[ $variant == runtime-test ]];then flags+=(/DZORN_UMD_TEST);fi
clang-cl "${flags[@]}" --target=aarch64-pc-windows-msvc /std:c++17 /c /O2 /Zl /GR- /GS /WX \
    /clang:-ivfsoverlay /clang:"$dir/overlay.json" \
    /clang:-Wno-nonportable-include-path /clang:-Wno-invalid-token-paste \
    /clang:-Wno-ignored-attributes /clang:-Wno-pragma-pack /external:W0 \
    /D_ARM64_ /DARM64 /D_WIN32_WINNT=0x0A00 /DWIN32_LEAN_AND_MEAN /DNOMINMAX \
    /DD3D_UMD_INTERFACE_VERSION=0x5023 /DDXGKDDI_INTERFACE_VERSION=0x5023 \
    /external:I"$i/shared" /external:I"$i/um" /external:I"$i/km/crt" /external:I"$i/ucrt" \
    /Fo"$dir/$variant.obj" dwm/"${src%-test}".cpp
done
