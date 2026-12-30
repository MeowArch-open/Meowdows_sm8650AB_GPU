"""Build device-free Mesa IR3 probes from pinned sources, in temporary storage."""

import argparse
import hashlib
import json
import os
import shlex
import subprocess as sp
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
DWM = HERE.parent
OUT = Path(os.environ.get("ZORN_DWM_OUT", DWM / "out")).resolve()
CACHE = Path(os.environ.get("ZORN_SHADER_CACHE", "/tmp/zwdk/shader/build")).resolve()
SDK = Path(os.environ.get("ZORN_VKD3D", "/tmp/zwdk/shader/usr")).resolve()
HEADERS = os.environ.get("ZORN_MINGW_HEADERS", "/usr/x86_64-w64-mingw32/include")
MESA = "59217efeac3b64e7ced958324b9db7494f1e0741aeb22d780276514cc1b8f206"
TARGETS = (HERE / "targets.txt").read_text().split()
OPTIONS = """--wrap-mode=nofallback -Dgallium-drivers=[] -Dvulkan-drivers=[]
-Dtools=freedreno -Dplatforms=[] -Dllvm=disabled -Dshared-glapi=disabled
-Dglx=disabled -Dgles1=disabled -Dgles2=disabled -Dopengl=false -Degl=disabled
-Dgbm=disabled -Dzlib=disabled -Dzstd=disabled -Dbuildtype=release -Dshader-cache=disabled"""
DEPS = {
    "mingw-w64-clang-aarch64-crt-14.0.0.r1.gbd663f0e1-1-any.pkg.tar.zst": "01f7d173928cbfd170c3c3c465de149e2e276817009fc9bcca03449719ebb5d6",
    "mingw-w64-clang-aarch64-compiler-rt-23.1.5-1-any.pkg.tar.zst": "7e397ceb8bfcf8b5d0e7eaa192048125a5f62242345042d8e2a23ab279667df0",
}


def run(*args, cwd=None):
    sp.run(args, cwd=cwd, check=True)


def unpack(archive, digest, dest, *args):
    with archive.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != digest:
            raise ValueError(f"wrong digest for {archive}")
    run("tar", "-xf", archive, "-C", dest, *args)


def cross(root, arch):
    arm = arch == "aarch64"
    crt = root / "clangarm64/lib" if arm else Path("/usr/x86_64-w64-mingw32/lib")
    rt = (
        str(crt / "clang/23/lib/windows/libclang_rt.builtins-aarch64.a")
        if arm
        else sp.check_output(
            ["x86_64-w64-mingw32-gcc", "-print-libgcc-file-name"], text=True
        ).strip()
    )
    target = f"--target={arch}-w64-windows-gnu"
    flags = [
        "-D_UCRT",
        "-D__USE_MINGW_ANSI_STDIO=0",
        "-isystem",
        HEADERS,
        "-ffunction-sections",
        "-fdata-sections",
    ]
    links = [
        "-fuse-ld=lld",
        "-nostdlib",
        "-Wl,--gc-sections,--no-insert-timestamp",
        f"-L{crt}",
        str(crt / "crt2.o"),
        "-lmingw32",
        "-lmingwex",
        "-lucrt",
        "-lkernel32",
        "-ladvapi32",
        rt,
    ]
    # Exclude the host's MinGW C++ headers. Keep Clang's standard builtins,
    # including endian.h, after libc++ and before the MinGW UCRT headers.
    # The Meson machine file can deduplicate -isystem, so keep the complete
    # C++ search path in one compiler wrapper.
    wrapper = root / "clang-wrapper"
    wrapper.write_text("""#!/bin/bash
if [[ $1 == clang++ ]]; then
    set -- "$@" -nostdinc -isystem /usr/include/c++/v1 \
        -isystem "$(clang -print-resource-dir)/include" -isystem "$ZORN_IR3_CRT_INCLUDE"
fi
# Omit Meson's ELF-specific option when probing the PE linker.
exec "${@/#-Wl,--allow-shlib-undefined/-Qunused-arguments}"
""")
    wrapper.chmod(0o700)
    os.environ["ZORN_IR3_CRT_INCLUDE"] = HEADERS
    cpp = [
        "-D_UCRT",
        "-D__USE_MINGW_ANSI_STDIO=0",
        "-ffunction-sections",
        "-fdata-sections",
    ]
    path = root / (arch + ".ini")
    path.write_text(f"""[binaries]
c = {[str(wrapper), "clang", target]!r}
cpp = {[str(wrapper), "clang++", target]!r}
ar = 'llvm-ar'
strip = 'llvm-strip'
windres = 'llvm-windres'
pkg-config = 'false'
[properties]
needs_exe_wrapper = true
[host_machine]
system = 'windows'
cpu_family = '{arch}'
cpu = '{"armv8-a" if arm else arch}'
endian = 'little'
[built-in options]
c_args = {flags!r}
cpp_args = {cpp!r}
c_link_args = {links!r}
cpp_link_args = {links!r}
""")
    return path, target, flags, links


def compile_probe(build, arch, output, toolchain):
    # Keep the exact Mesa target's configuration and generated ABI headers.
    entries = json.loads((build / "compile_commands.json").read_text())
    command = shlex.split(
        next(row["command"] for row in entries if row["file"].endswith("/ir3_shader.c"))
    )
    run(
        *command[: command.index("-MD")],
        "-c",
        HERE / "compile.c",
        "-o",
        "driver.o",
        cwd=build,
    )
    common = [
        "-std=c++17",
        "-O2",
        "-fno-exceptions",
        "-fno-rtti",
        f"-I{SDK}/include/vkd3d",
    ]
    if arch == "host":
        run(
            "c++",
            *common,
            HERE / "probe.cpp",
            DWM / "compiler.cpp",
            "driver.o",
            "-Wl,--start-group",
            *TARGETS,
            "-Wl,--end-group",
            "-lSPIRV-Tools",
            "-lpthread",
            "-lm",
            "-ldl",
            f"-L{SDK}/lib",
            f"-Wl,-rpath,{SDK}/lib",
            "-lvkd3d-shader",
            "-o",
            output / "native-probe",
            cwd=build,
        )
        return
    _, target, flags, links = toolchain
    for src in (HERE / "probe.cpp", DWM / "compiler.cpp"):
        run(
            "clang++",
            target,
            *flags,
            *common,
            "-c",
            src,
            "-o",
            src.stem + ".o",
            cwd=build,
        )
    exe = output / "ir3-probe.exe"
    run(
        "clang",
        target,
        "driver.o",
        "probe.o",
        "compiler.o",
        output / "zorn-shader.lib",
        *TARGETS,
        *links,
        "-lsynchronization",
        "-luser32",
        "-lws2_32",
        "-lbcrypt",
        "-lshell32",
        "-lpsapi",
        "-o",
        exe,
        cwd=build,
    )
    imports = sp.check_output(["llvm-readobj", "--coff-imports", exe], text=True)
    fmt = "COFF-ARM64" if arch == "aarch64" else "COFF-x86-64"
    if (
        f"Format: {fmt}" not in imports
        or "Name: zorn-shader.dll" not in imports
        or "vulkan-1.dll" in imports.lower()
        or ".so" in imports.lower()
    ):
        raise RuntimeError("unexpected PE format or dependencies")
    (output / "ir3-link.txt").write_text(imports)


def build(root, archive, archs, jobs):
    tree = root / "mesa"
    seal = root / "inputs.sha256"
    record = hashlib.sha256(
        (HERE / "mesa-25.3.6.patch").read_bytes() + Path(__file__).read_bytes()
    ).hexdigest()
    if tree.exists():
        if not seal.is_file() or seal.read_text() != record:
            raise ValueError(
                "Choose a fresh private build directory after changing build inputs"
            )
    else:
        prepare(root, archive, tree)
        seal.write_text(record)
    for arch in archs:
        folder = root / arch
        dest = OUT / "windows" / arch
        dest.mkdir(parents=True, exist_ok=True)
        toolchain = None if arch == "host" else cross(root, arch)
        args = ["--cross-file", toolchain[0]] if toolchain else []
        if not (folder / "build.ninja").is_file():
            run("meson", "setup", folder, tree, *args, *OPTIONS.split(), cwd=root)
        run("ninja", "-C", folder, f"-j{jobs}", *TARGETS)
        compile_probe(folder, arch, dest, toolchain)
        print(f"PASS {arch} offline IR3 compiler linked, no GPU execution.", flush=True)


def prepare(root, archive, tree):
    tree.mkdir()
    unpack(archive, MESA, tree, "--strip-components=1")
    run(
        "patch",
        "--batch",
        "--fuzz=0",
        "-p1",
        "-i",
        HERE / "mesa-25.3.6.patch",
        cwd=tree,
    )
    for name, digest in DEPS.items():
        unpack(CACHE / name, digest, root, "clangarm64")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check", action="store_true", help="also build and compare x64 Wine and host"
    )
    parser.add_argument("--mesa", type=Path, help="pinned Mesa 25.3.6 .tar.xz")
    parser.add_argument("-j", type=int, default=8)
    parser.add_argument(
        "--work", type=Path, help="retain libraries in a private build directory"
    )
    parser.add_argument("--host-only", action="store_true")
    args = parser.parse_args()
    os.umask(0o077)
    os.environ["PATH"] = "/usr/bin:/bin"
    archive = args.mesa
    if not archive:
        parser.error("specify --mesa /path/to/mesa-25.3.6.tar.xz")
    archs = ["aarch64", "x86_64", "host"] if args.check else ["aarch64"]
    if args.host_only:
        if args.check:
            parser.error("select either --host-only or --check")
        archs = ["host"]
    for arch in archs:
        if arch != "host":
            for name in ("zorn-shader.lib", "zorn-shader.dll"):
                if not (OUT / "windows" / arch / name).is_file():
                    parser.error("build dwm/windows-shader.sh --x64 first")
    if args.j < 1:
        parser.error("invalid job count")
    if args.work:
        root = args.work.resolve()
        root.mkdir(mode=0o700, exist_ok=True)
        if root.stat().st_uid != os.getuid() or root.stat().st_mode & 0o077:
            parser.error("expected an owner-only build directory")
        build(root, archive.resolve(), archs, args.j)
    else:
        with tempfile.TemporaryDirectory(prefix="zorn-ir3-") as temp:
            build(Path(temp), archive.resolve(), archs, args.j)
    if args.check:
        run("/usr/bin/python3", "-B", DWM / "validate_ir3.py")


if __name__ == "__main__":
    main()
