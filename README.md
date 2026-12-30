# Meowdows_sm8650AB_GPU

Adreno 750 shader compiler and WDDM graphics stack for Windows on ARM.

**[Redmi K80 · zorn](https://github.com/MeowArch-open/Meowdows_sm8650AB_GPU/tree/zorn)** · [All branches](https://github.com/MeowArch-open/Meowdows_sm8650AB_GPU/branches)

Use `git switch zorn` after cloning to get the complete device checkout. The branch includes its shared sources.

## Shared code

The common code under `gpu-next/dwm` builds the DXBC translation library, Mesa IR3 compiler and Windows compiler service. `gpu-next/pe178/out/packets.inc` is the pinned text table used by the command encoder. The WDDM miniport and user-mode DDI share the panel limits and boot handoff, so their matching sources live together on the device branch.

### Build the compiler on Linux

Use Clang and LLD, LLVM tools, Meson, Ninja, Python 3 with Mako and PyYAML, Bison, Flex, MinGW headers, SPIR-V headers, and a Mesa 25.3.6 source archive. Set `ZORN_VKD3D` to a vkd3d 2.1 SDK root with `include/vkd3d/vkd3d_shader.h`. Set `ZORN_SHADER_CACHE` to a private build cache. The build verifies the Mesa archive and patches an extracted copy.

```bash
export ZORN_VKD3D=/path/to/vkd3d-sdk
export ZORN_SHADER_CACHE="$HOME/.cache/meowdows/shader"
bash shaders.sh /path/to/mesa-25.3.6.tar.xz --fetch
```

`--fetch` downloads pinned vkd3d and MinGW runtime sources or packages. Omit it when the cache is populated. The outputs are under `gpu-next/dwm/out/windows/aarch64`. Mesa, vkd3d and the toolchain retain their own licenses. See the Mesa patch, checksum checks and vkd3d COPYING file produced by the build.

This repository distributes source only. The build does not sign, install or flash anything. Hardware testing and signing require a separate deployment environment.
