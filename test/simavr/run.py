#!/usr/bin/env python3
"""Build and run the production FlySky firmware under SimAVR."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import time
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / ".pio" / "simavr"
SIMAVR_VERSION = "1.10800.0"


def run(command: list[str], **kwargs) -> subprocess.CompletedProcess:
    return subprocess.run(command, cwd=ROOT, check=True, **kwargs)


def pio_executable() -> str:
    executable = shutil.which("pio")
    if executable:
        return executable
    candidate = Path.home() / ".platformio" / "penv" / "bin" / "pio"
    if candidate.exists():
        return str(candidate)
    raise RuntimeError("PlatformIO (pio) not found")


def install_simavr(pio: str) -> None:
    package = ROOT / ".pio" / "tools" / "tool-simavr"
    if (package / "lib" / "libsimavr.a").exists():
        return
    storage = package.parent
    storage.mkdir(parents=True, exist_ok=True)
    run([
        pio, "pkg", "install", "--global", "--tool",
        f"platformio/tool-simavr@{SIMAVR_VERSION}",
        "--storage-dir", str(storage), "--no-save",
    ])


def install_libelf() -> None:
    library = ROOT / ".pio" / "libelf" / "lib" / "libelf.a"
    if library.exists():
        return
    brew = shutil.which("brew")
    if not brew:
        raise RuntimeError("Homebrew is needed to fetch libelf into .pio (nothing is installed globally)")
    cache = ROOT / ".pio" / "homebrew-cache"
    destination = ROOT / ".pio" / "libelf"
    cache.mkdir(parents=True, exist_ok=True)
    destination.mkdir(parents=True, exist_ok=True)
    environment = os.environ.copy()
    environment["HOMEBREW_CACHE"] = str(cache)
    run([brew, "fetch", "libelf"], env=environment)
    archive = Path(subprocess.check_output(
        [brew, "--cache", "libelf"], cwd=ROOT, env=environment, text=True
    ).strip())
    with tarfile.open(archive) as bottle:
        for member in bottle.getmembers():
            parts = Path(member.name).parts
            if len(parts) < 3:
                continue
            member.name = str(Path(*parts[2:]))
            bottle.extract(member, destination, filter="data")


def avr_nm() -> str:
    executable = shutil.which("avr-nm")
    if executable:
        return executable
    candidate = Path.home() / ".platformio" / "packages" / "toolchain-atmelavr" / "bin" / "avr-nm"
    if candidate.exists():
        return str(candidate)
    raise RuntimeError("avr-nm not found")


def symbol_address(elf: Path, nm: str, symbol: str) -> int:
    output = subprocess.check_output([nm, "-S", str(elf)], cwd=ROOT, text=True)
    for line in output.splitlines():
        fields = line.split()
        if len(fields) == 4 and fields[3] == symbol:
            address = int(fields[0], 16)
            return address - 0x800000 if address >= 0x800000 else address
    raise RuntimeError(f"{symbol} symbol not found in firmware.elf")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--futaba", action="store_true", help="run the Futaba receiver smoke test")
    parser.add_argument("tests", nargs="*", help="test names (default: all for the selected receiver)")
    args = parser.parse_args()
    environment = "megaatmega2560_futaba" if args.futaba else "megaatmega2560_flysky"

    WORK.mkdir(parents=True, exist_ok=True)
    pio = pio_executable()
    install_simavr(pio)
    install_libelf()

    run([pio, "run", "-e", environment])
    runner = WORK / "sim_runner"
    simavr = ROOT / ".pio" / "tools" / "tool-simavr"
    libelf = ROOT / ".pio" / "libelf" / "lib" / "libelf.a"
    compiler = shutil.which("clang++") or shutil.which("g++")
    if not compiler:
        raise RuntimeError("A C++ compiler is required")
    runner_source = ROOT / "test" / "simavr" / "sim_runner.cpp"
    if not runner.exists() or runner_source.stat().st_mtime > runner.stat().st_mtime:
        run([
            compiler, "-std=c++17", "-O2", "-Wall", "-Wextra",
            f"-I{simavr / 'include' / 'simavr'}", str(runner_source),
            str(simavr / "lib" / "libsimavr.a"), str(libelf),
            "-o", str(runner),
        ])

    build = ROOT / ".pio" / "build" / environment
    nm = avr_nm()
    address = symbol_address(build / "firmware.elf", nm, "control_mode")
    raw_base = symbol_address(build / "firmware.elf", nm, "receiver_pulses")
    # Capture slots are D48, D49, D3, D2 and D18. The required fourth input varies by receiver.
    raw_addresses = [raw_base + 2 * slot for slot in (0, 1, 2, 3 if args.futaba else 4)]
    names = subprocess.check_output([str(runner), "--list"], text=True).splitlines()
    names = [name for name in names if name.startswith("futaba_") == args.futaba]
    requested = set(args.tests)
    unknown = requested.difference(names)
    if unknown:
        raise RuntimeError(f"Unknown tests: {', '.join(sorted(unknown))}")
    if requested:
        names = [name for name in names if name in requested]

    suite = ET.Element("testsuite", name=environment, tests=str(len(names)))
    failures = 0
    for name in names:
        started = time.monotonic()
        result = subprocess.run(
            [str(runner), str(build / "firmware.hex"), hex(address), name,
             *(hex(raw_address) for raw_address in raw_addresses)],
            cwd=ROOT, text=True, capture_output=True,
        )
        duration = time.monotonic() - started
        output = (result.stdout + result.stderr).strip()
        print(output)
        case = ET.SubElement(suite, "testcase", name=name, time=f"{duration:.3f}")
        if result.returncode != 0:
            failures += 1
            failure = ET.SubElement(case, "failure", message=output)
            failure.text = output
    suite.set("failures", str(failures))
    report = WORK / ("results-futaba.xml" if args.futaba else "results.xml")
    ET.ElementTree(suite).write(report, encoding="utf-8", xml_declaration=True)

    print(f"\n{len(names)} tests, {failures} failures")
    print(f"Report: {report}")
    return 1 if failures else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (RuntimeError, subprocess.CalledProcessError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        sys.exit(2)
