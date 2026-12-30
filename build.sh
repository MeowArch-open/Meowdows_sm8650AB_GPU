#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
umask 077
export ZORN_DWM_OUT="${ZORN_DWM_OUT:-$PWD/gpu-next/dwm/out}"
d=gpu-next/dwm
bash "$d/build.sh"
bash "$d/kmd-build.sh"
bash "$d/adapter.sh"
if [[ $# -gt 0 ]]; then
    bash shaders.sh "$@"
    dst="$PWD/build/package"
    mkdir -p "$dst"
    cp gpu280/zg280.inf "$ZORN_DWM_OUT/ZornDwm280.sys" "$dst"
    cp "$ZORN_DWM_OUT/windows/aarch64/"{ZornIR3.exe,zorn-shader.dll} "$dst"
    cp "$ZORN_DWM_OUT/windows/aarch64/ZornDX11.dll" "$dst/ZornDX280.dll"
    echo "G280 unsigned files in $dst"
fi
