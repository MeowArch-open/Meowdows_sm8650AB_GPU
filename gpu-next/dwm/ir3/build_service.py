"""Link the standalone shader worker and its non-service ABI test."""

import argparse
import os
from pathlib import Path

from build import HERE, OUT, TARGETS, cross, run


def build(root, arch):
    folder = root / arch
    dest = OUT / "windows" / arch
    _, target, flags, links = cross(root, arch)
    for name, defines in (
        ("ZornIR3", []),
        ("compiler-check", ["-DZORN_COMPILER_CHECK"]),
    ):
        run(
            "clang++",
            target,
            *flags,
            "-std=c++17",
            "-O2",
            "-fno-exceptions",
            "-fno-rtti",
            *defines,
            "-c",
            HERE / "service.cpp",
            "-o",
            name + ".o",
            cwd=folder,
        )
        run(
            "clang",
            target,
            "driver.o",
            name + ".o",
            "compiler.o",
            dest / "zorn-shader.lib",
            *TARGETS,
            *links,
            "-lsynchronization",
            "-luser32",
            "-lws2_32",
            "-lbcrypt",
            "-lshell32",
            "-lpsapi",
            "-o",
            dest / (name + ".exe"),
            cwd=folder,
        )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    os.umask(0o077)
    os.environ["PATH"] = "/usr/bin:/bin"
    build(args.work.resolve(), "aarch64")
    if args.check:
        build(args.work.resolve(), "x86_64")
