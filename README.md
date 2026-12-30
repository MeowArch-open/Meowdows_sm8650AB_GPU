# Meowdows_sm8650AB_GPU

Adreno 750 shader compiler and WDDM graphics stack for Windows on ARM.

## Redmi K80 · zorn

G280 combines the Adreno 750 WDDM miniport, D3D11 user-mode driver, display controller and panel mode handling. See `gpu-next/dwm/kmd`, `gpu280/display.asl` and `gpu280/zg280.inf`. Numeric directories contain the resolved source includes for this build. Keep their relative paths. ACPI ID ZRN0280 and the matching firmware GPU handoff are required.

With the compiler dependencies below plus Vulkan headers, qemu-aarch64-static and aarch64-linux-gnu-objcopy, run `bash build.sh` for the driver and QEMU submission checks. Run `bash build.sh /path/to/mesa-25.3.6.tar.xz --fetch` for all four unsigned components and the INF in `build/package`. The driver and compiler service must be version matched. The [Vulkan ICD](https://github.com/MeowArch-open/Meowdows_sm8650AB_Vulkan/tree/zorn) is a separate project.

The integrated path uses GPU command submission and display planes. Driver and mock tests alone do not establish zero-copy presentation for all applications. This export contains no phone captures or firmware image.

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

### Windows cross-build

Use a case-sensitive Linux checkout, Bash, Python 3, Clang with clang-cl, LLD, llvm-dlltool and the Windows SDK/WDK 10.0.26100.0 ARM64. Point `WDK_ROOT` and `ZORN_WDK` at the kit directory containing Include and Lib. The scripts default to `/tmp/zwdk/c`. KMDF targets additionally use the 1.15 headers and ARM64 libraries. The helper applications use MinGW headers from `/usr/x86_64-w64-mingw32/include`. ASL checks require iasl.

This repository distributes source only. The build does not sign, install or flash anything. Hardware testing and signing require a separate deployment environment.
