#!/usr/bin/env bash
# Cross-build the vkd3d-shader dependency and a Windows probe. Never install.
set -euo pipefail
umask 077
here=$(cd "$(dirname "$0")" && pwd)
dir=${ZORN_DWM_OUT:-$here/out}
cache=${ZORN_SHADER_CACHE:-/tmp/zwdk/shader/build}
sdk=${ZORN_VKD3D:-/tmp/zwdk/shader/usr}
mingw=${ZORN_MINGW_HEADERS:-/usr/x86_64-w64-mingw32/include}
dest=$(realpath -m "$dir")/windows
mkdir -p "$dest" "$cache"
cd "$cache"
source_file=vkd3d-2.1.tar.xz
crt_file="mingw-w64-clang-aarch64-crt-14.0.0.r1.gbd663f0e1-1-any.pkg.tar.zst"
builtins_file="mingw-w64-clang-aarch64-compiler-rt-23.1.5-1-any.pkg.tar.zst"
if [[ ${1:-} == --fetch ]]; then
    shift
    for name in "$source_file" "$crt_file" "$builtins_file"; do
        base=https://repo.msys2.org/mingw/clangarm64/
        if [[ $name == "$source_file" ]]; then base=https://dl.winehq.org/vkd3d/source/; fi
        if [[ ! -f $name ]]; then
            curl --proto '=https' -fsSL --max-time 90 "$base$name" -o "$name.tmp"
            mv "$name.tmp" "$name"
        fi
    done
fi
[[ $# == 0 || ( $# == 1 && $1 == --x64 ) ]]
sha256sum -c <<SUMS
7510146aff2adfb4ae07ab890701a607e5ff7c66e57100cfc9f630ec92eeda6a  $source_file
01f7d173928cbfd170c3c3c465de149e2e276817009fc9bcca03449719ebb5d6  $crt_file
7e397ceb8bfcf8b5d0e7eaa192048125a5f62242345042d8e2a23ab279667df0  $builtins_file
SUMS
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
tar xf "$source_file" -C "$tmp"
for i in "$crt_file" "$builtins_file"; do tar xf "$i" -C "$tmp" clangarm64; done
cd "$tmp/vkd3d-2.1"
cmp include/vkd3d_shader.h "$sdk/include/vkd3d/vkd3d_shader.h"
cp COPYING "$dest/COPYING.vkd3d"
mkdir gen
ln -s "${ZORN_SPIRV_HEADERS:-/usr/include/spirv}" gen/spirv
for name in preproc hlsl; do
    bison -d -o gen/$name.tab.c libs/vkd3d-shader/$name.y
    flex -o gen/$name.yy.c libs/vkd3d-shader/$name.l
done
echo '#define VKD3D_VCS_ID ""' >gen/vkd3d_version.h
cat >gen/config.h <<'CONFIG'
#define HAVE_ATOMIC_EXCHANGE_N 1
#define HAVE_BUILTIN_ADD_OVERFLOW 1
#define HAVE_BUILTIN_CLZ 1
#define HAVE_BUILTIN_CTZ 1
#define HAVE_BUILTIN_POPCOUNT 1
#define HAVE_SPIRV_UNIFIED1_GLSL_STD_450_H 1
#define HAVE_SPIRV_UNIFIED1_SPIRV_H 1
#define HAVE_SYNC_ADD_AND_FETCH 1
#define HAVE_SYNC_BOOL_COMPARE_AND_SWAP 1
#define HAVE__STRTOD_L 1
#define HAVE__STRTOF_L 1
#define PACKAGE_NAME "vkd3d"
#define PACKAGE_VERSION "2.1"
#define PACKAGE_STRING "vkd3d 2.1"
#define VERSION "2.1"
#define PACKAGE "vkd3d"
CONFIG
build(){
    local arch=$1 crt=$2 rt=$3 target="$1-w64-windows-gnu" output="$dest/$1"
    local common=(--target="$target" -isystem "$mingw" -D_UCRT -D__USE_MINGW_ANSI_STDIO=0
        -O2 -ffunction-sections -fdata-sections -fstack-protector-strong -Iinclude)
    local libs=(-L"$crt" -lmingw32 -lmingwex -lucrt -lkernel32 -ladvapi32 -lssp_nonshared "$crt/libssp.a" "$rt")
    local link=(--target="$target" -nostdlib -fuse-ld=lld "-Wl,--gc-sections,--no-insert-timestamp")
    mkdir -p "$output" "$arch"
    local sources=(libs/vkd3d-common/{debug,error,memory,utf8}.c libs/vkd3d-shader/*.c gen/*.c)
    # The child shell reads the final xargs parameter as its source path.
    # shellcheck disable=SC2016
    printf '%s\0' "${sources[@]}" | xargs -0 -P6 -n1 bash -c '
        obj=$1
        shift
        clang -c "$@" -o "$obj/$(basename "${!#}" .c).obj"
    ' cc "$arch" "${common[@]}" -DLIBVKD3D_SHADER_SOURCE -DVKD3D_DEBUG_ENV=VKD3D_SHADER_DEBUG \
       -Iinclude/private -Ilibs/vkd3d-shader -Igen
    clang "${link[@]}" -shared -Wl,--entry,DllMainCRTStartup "$crt/dllcrt2.o" "$arch"/*.obj \
        "${libs[@]}" -Wl,--out-implib,"$output/zorn-shader.lib" -o "$output/zorn-shader.dll"
    clang++ "${common[@]}" -std=c++17 -fno-exceptions -fno-rtti -c "$here/compiler.cpp" -o "$arch/compiler-client.o"
    clang++ "${common[@]}" -std=c++17 -fno-exceptions -fno-rtti -c "$here/test_compiler.cpp" -o "$arch/client.o"
    clang "${link[@]}" "$crt/crt2.o" "$arch"/*.o "$output/zorn-shader.lib" "${libs[@]}" -o "$output/shader-probe.exe"
    llvm-readobj --coff-imports --coff-exports "$output/zorn-shader.dll" "$output/shader-probe.exe" >"$output/link.txt"
    if [[ $arch == aarch64 ]]; then [[ $(grep -c '^Format: COFF-ARM64$' "$output/link.txt") == 2 ]]; fi
    grep -qi 'Name: zorn-shader.dll' "$output/link.txt"
    for api in compile free_shader_code scan free_scan_descriptor_info serialize_dxbc;do
        grep -q "Symbol: vkd3d_shader_$api " "$output/link.txt"
        grep -q "Name: vkd3d_shader_$api$" "$output/link.txt"
    done
    if grep -Ei 'Name: .*([.]so|libssp|libgcc|libstdc|libwinpthread|vulkan-1)' "$output/link.txt";then exit 1;fi
    echo "PASS $arch Windows shader DLL and probe linked, five imported APIs matched. No device execution."
}
build aarch64 "$tmp/clangarm64/lib" "$tmp/clangarm64/lib/clang/23/lib/windows/libclang_rt.builtins-aarch64.a"
if [[ ${1:-} == --x64 ]]; then
    build x86_64 /usr/x86_64-w64-mingw32/lib "$(x86_64-w64-mingw32-gcc -print-libgcc-file-name)"
fi
