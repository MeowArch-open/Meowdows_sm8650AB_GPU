#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
umask 077
export ZORN_DWM_OUT="${ZORN_DWM_OUT:-$PWD/gpu-next/dwm/out}"
d=gpu-next/dwm
mkdir -p build
src=${1:?usage: bash shaders.sh /path/to/mesa-25.3.6.tar.xz [--fetch]}
if [[ ${2:-} == --fetch ]]; then bash "$d/windows-shader.sh" --fetch; else bash "$d/windows-shader.sh"; fi
python3 "$d/ir3/build.py" --mesa "$src" --work "$PWD/build/ir3" -j "${JOBS:-4}"
python3 "$d/ir3/build_service.py" --work "$PWD/build/ir3"
