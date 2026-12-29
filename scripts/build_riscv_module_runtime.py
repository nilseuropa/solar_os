#!/usr/bin/env python3
"""Build position-independent C archives for the ESP32 RISC-V native ELF ABI."""
import argparse
import concurrent.futures
import fcntl
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
GCC_TAG = "esp-15.2.0_20251204"
GCC_COMMIT = "0dbf584943ac179894690b389f3a37926bb4cd33"
NEWLIB_TAG = "esp-4.5.0_20251204"
NEWLIB_COMMIT = "3791bbda4f4720c53cede3f1df710548aa81e346"
# Both MCU families support this subset, including earlier P4 revisions.
FLAGS = ("-march=rv32imafc_zicsr_zifencei", "-mabi=ilp32f", "-mno-relax",
         "-Os", "-g0", "-fPIC", "-ffunction-sections", "-fdata-sections")
SOFTFP = ("adddf3 divdf3 eqdf2 gedf2 ledf2 muldf3 negdf2 subdf3 unorddf2 "
          "fixdfdi fixdfsi fixunsdfdi fixunsdfsi floatdidf floatsidf floatundidf floatunsidf "
          "extendsfdf2 truncdfsf2 addtf3 divtf3 eqtf2 getf2 letf2 multf3 negtf2 subtf3 "
          "unordtf2 fixtfdi fixtfsi fixunstfdi fixunstfsi floatditf floatsitf floatunditf "
          "floatunsitf extendsftf2 extenddftf2 trunctfdf2 trunctfsf2").split()


def run(*args, **kwargs):
    subprocess.run([str(arg) for arg in args], check=True, **kwargs)


def checkout(repository, tag, commit, dest, sparse=()):
    options = ["--filter=blob:none", "--sparse"] if sparse else []
    run("git", "clone", "--depth", "1", "--branch", tag, *options, repository, dest)
    actual = subprocess.check_output(["git", "-C", str(dest), "rev-parse", "HEAD"], text=True).strip()
    if actual != commit:
        raise ValueError(f"toolchain source revision mismatch: {actual} (expected {commit})")
    if sparse:
        run("git", "-C", dest, "sparse-checkout", "set", *sparse)


def build_newlib(source, build, env, jobs):
    build.mkdir()
    env = dict(env, CFLAGS_FOR_TARGET=" ".join(FLAGS))
    run(source / "configure", "--target=riscv32-esp-elf", "--disable-multilib",
        "--disable-newlib-supplied-syscalls", "--enable-newlib-reent-small",
        "--enable-newlib-reent-binary-compat", "--enable-newlib-retargetable-locking",
        "--enable-newlib-io-c99-formats", "--enable-newlib-io-long-long",
        "--enable-newlib-io-pos-args", "--enable-newlib-nano-malloc",
        "--enable-newlib-iconv", "--enable-newlib-atexit-dynamic-alloc",
        "--enable-newlib-use-gdtoa", "--disable-newlib-wide-orient", "--disable-nls",
        cwd=build, env=env)
    run("make", "-j", jobs, "all-target-newlib", cwd=build, env=env)
    return build / "riscv32-esp-elf/newlib"


def build_softfp(gcc, output, compiler, jobs):
    source = gcc / "libgcc/soft-fp"
    flags = (*FLAGS, "-fvisibility=hidden", "-I" + str(gcc / "libgcc/config/riscv"),
             "-I" + str(gcc / "include"), "-I" + str(source))
    def compile_one(name):
        obj = output / (name + ".o")
        run(compiler, *flags, "-c", source / (name + ".c"), "-o", obj)
        return obj
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        objects = list(pool.map(compile_one, SOFTFP))
    run(compiler.with_name("riscv32-esp-elf-ar"), "rcs", output / "libsoftfp.a", *objects)
    for obj in objects:
        obj.unlink()


def runtime_directory(compiler, cache=None):
    compiler = Path(compiler).resolve()
    machine = subprocess.check_output([compiler, "-dumpmachine"], text=True).strip()
    version = subprocess.check_output([compiler, "-dumpfullversion"], text=True).strip()
    compiler_release = subprocess.check_output([compiler, "--version"], text=True).splitlines()[0]
    if machine != "riscv32-esp-elf" or version != "15.2.0" or GCC_TAG not in compiler_release:
        raise ValueError(f"PIC runtime requires {GCC_TAG}, got {machine} {compiler_release}")
    signature = hashlib.sha256(Path(__file__).read_bytes() + str(compiler).encode()
                               + compiler_release.encode()).hexdigest()[:16]
    cache = Path(cache or ROOT / ".pio/native-riscv-runtime").resolve()
    cache.mkdir(parents=True, exist_ok=True)
    output = cache / signature
    archives = ("libc.a", "libm.a", "libsoftfp.a")
    with (cache / (signature + ".lock")).open("w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if all((output / name).is_file() for name in archives):
            return output
        jobs = max(1, min(24, os.cpu_count() or 1))
        env = dict(os.environ, PATH=str(compiler.parent) + os.pathsep + os.environ.get("PATH", ""))
        with tempfile.TemporaryDirectory(prefix="build-", dir=cache) as temporary:
            work = Path(temporary)
            newlib = work / "newlib"
            gcc = work / "gcc"
            stage = work / "archives"
            stage.mkdir()
            checkout("https://github.com/espressif/newlib-esp32.git", NEWLIB_TAG, NEWLIB_COMMIT, newlib)
            checkout("https://github.com/espressif/gcc.git", GCC_TAG, GCC_COMMIT, gcc,
                     ("libgcc/soft-fp", "libgcc/config/riscv", "include"))
            built = build_newlib(newlib, work / "newlib-build", env, jobs)
            for name in ("libc.a", "libm.a"):
                shutil.copyfile(built / name, stage / name)
            build_softfp(gcc, stage, compiler, jobs)
            if output.exists():
                shutil.rmtree(output)
            stage.rename(output)
    return output


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", type=Path, required=True)
    parser.add_argument("--cache", type=Path)
    args = parser.parse_args()
    print(runtime_directory(args.cc, args.cache))
