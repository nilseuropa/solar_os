#!/usr/bin/env python3
"""Compile ABI probes, check loader compatibility, and reject unsupported C."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys

from build import HERE, ROOT, CACHE, run


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--riscv-gcc", type=Path, help="also validate the RV32 native ELF writer")
    args = parser.parse_args()
    pin = json.loads((HERE / "upstream.json").read_text())
    source = CACHE / "source" / ("tinycc-" + pin["revision"])
    if not (CACHE / "solar-tcc").exists():
        raise SystemExit("run build.py first")
    includes = [HERE / "sdk", source / "include", ROOT / "include",
                ROOT / "modules/examples/hello-library/main"]
    sys.path.insert(0, str(ROOT / "modules/espdl"))
    from verify import verify
    report = {"revision": pin["revision"], "production_validator_pass": True, "artifacts": {}, "rejected": []}
    probes = {name: HERE / "examples" / (name + ".c") for name in ("library_probe", "scalar_probe")}
    probes.update({name: ROOT / "modules/examples" / name / "main" /
                   (name.replace("-", "_") + ".c") for name in ("hello-library", "library-user")})
    for name, path in probes.items():
        obj, elf = CACHE / (name + ".o"), CACHE / (name + ".elf")
        run(CACHE / "solar-tcc", path, obj, *includes)
        run(CACHE / "module", obj, elf, "main")
        run(CACHE / "elf-check", elf)
        imports = verify(elf, {"solar_os_native_host_v1", "solar_os_native_job_host_v1",
                               "solar_os_native_library_host_v1"})
        report["artifacts"][name] = {"bytes": elf.stat().st_size, "imports": imports,
                                     "sha256": hashlib.sha256(elf.read_bytes()).hexdigest()}
    if args.riscv_gcc:
        obj = CACHE / "riscv-writer-probe.o"
        elf = CACHE / "riscv-writer-probe.elf"
        run(args.riscv_gcc, "-march=rv32imafc", "-mabi=ilp32f", "-c",
            HERE / "differential/riscv_writer_probe.S", "-o", obj)
        objcopy = args.riscv_gcc.with_name(args.riscv_gcc.name.removesuffix("gcc") + "objcopy")
        # The restricted compiler writer understands allocated program sections.
        run(objcopy, "--remove-section=.riscv.attributes", obj)
        run(CACHE / "module", obj, elf, "main")
        run(CACHE / "elf-check", "--riscv", elf)
        imports = verify(elf, {"solar_os_native_host_v1"}, machine=243)
        report["artifacts"]["riscv-writer-probe"] = {"bytes": elf.stat().st_size,
            "imports": imports, "sha256": hashlib.sha256(elf.read_bytes()).hexdigest()}

        invalid = CACHE / "riscv-writer-soft-float.o"
        data = bytearray(obj.read_bytes())
        struct.pack_into("<I", data, 36, struct.unpack_from("<I", data, 36)[0] & ~6)
        invalid.write_bytes(data)
        result = subprocess.run([CACHE / "module", invalid, invalid.with_suffix(".elf"), "main"],
                                capture_output=True, text=True, timeout=15)
        if result.returncode != 1 or "ILP32F" not in result.stderr:
            raise RuntimeError(f"RV32 writer accepted a soft-float object: {result.stderr}")
        report["rejected"].append("riscv-soft-float")
    rejected = {
        "vla": "int f(int n) { int a[n]; a[n-1]=1; return a[n-1]; }",
        "computed_goto": "int f(void) { void *p=&&done; goto *p; done:return 0; }",
        "asm": 'int f(void) { asm("nop"); return 0; }',
        "syntax": "int f(void) { return missing + ; }",
    }
    negative = CACHE / "negative"; negative.mkdir(exist_ok=True)
    for name, text in rejected.items():
        path = negative / (name + ".c"); path.write_text(text)
        result = subprocess.run([str(CACHE / "solar-tcc"), str(path), str(path.with_suffix(".o")),
                                 *map(str, includes)], capture_output=True, text=True, timeout=15)
        if result.returncode <= 0 or "error:" not in result.stderr:
            raise RuntimeError(f"unsupported case did not fail cleanly: {name}: {result.stderr}")
        report["rejected"].append(name)
    (CACHE / "checks.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
