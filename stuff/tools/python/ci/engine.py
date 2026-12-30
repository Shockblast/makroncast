#!/usr/bin/env python3
"""Local CI entry point (`./mkdc ci`).

Runs deterministic host checks that do not need Dreamcast hardware:
  - Python tool syntax check
  - repo lints (vector types, guardrails, menus, headers)
  - VMU save codec/world simulator tests (stuff/experiments/vmulab)
  - model validation self-tests (stuff/experiments/mcmd2lab)
  - ADPCM encode/decode roundtrip on a synthetic WAV

Optional build step is only invoked with --build.
"""

from __future__ import annotations

import os
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
MAKRONCAST_PY = ROOT / "stuff/tools/python/makroncast.py"


def _env():
    env = os.environ.copy()
    tools = str(ROOT / "stuff/tools/python")
    env["PYTHONPATH"] = tools + (os.pathsep + env["PYTHONPATH"]
                                if env.get("PYTHONPATH") else "")
    return env


def _run(name: str, cmd: list[str], cwd: Path | None = None) -> bool:
    print(f"=== {name}: {' '.join(cmd)}")
    r = subprocess.run(cmd, cwd=cwd or ROOT, env=_env())
    if r.returncode != 0:
        print(f"FAIL: {name} (exit {r.returncode})")
        return False
    print(f"PASS: {name}")
    return True


def _step_python() -> bool:
    return _run("python-compile", [sys.executable, "-m", "compileall", "-q",
                                   str(ROOT / "stuff/tools/python")])


def _step_lints() -> bool:
    ok = True
    for sub in ("lint", "lint-menu", "lint-headers"):
        ok = _run(sub, [sys.executable, str(MAKRONCAST_PY), sub]) and ok
    return ok


def _step_python_tests() -> bool:
    tests = ROOT / "stuff/tools/python/tests"
    if not tests.is_dir():
        print("SKIP: python tests (missing)")
        return True
    return _run("python-tests", [sys.executable, "-m", "unittest",
                                 "discover", "-s", str(tests)])


def _step_vmulab() -> bool:
    lab = ROOT / "stuff/experiments/vmulab"
    if not lab.is_dir():
        print("SKIP: vmulab (missing)")
        return True
    ok = _run("vmulab-build", ["make", "verify", "simworld"], cwd=lab)
    if not ok:
        return False
    ok = _run("vmulab-verify", ["./verify"], cwd=lab)
    ok = _run("vmulab-simworld", ["./simworld"], cwd=lab) and ok
    return ok


def _step_mcmd2lab() -> bool:
    lab = ROOT / "stuff/experiments/mcmd2lab"
    if not lab.is_dir():
        print("SKIP: mcmd2lab (missing)")
        return True
    ok = _run("mcmd2lab-build", ["make", "validate_check"], cwd=lab)
    if not ok:
        return False
    return _run("mcmd2lab-validate-self", ["./validate_check", "--self"],
                cwd=lab)


def _step_adpcm() -> bool:
    d = ROOT / "stuff/tools/extra/test_audio_wav"
    src = d / "adpcm_tester.c"
    if not src.is_file():
        print("SKIP: adpcm tester (missing)")
        return True
    tmp = Path(tempfile.mkdtemp(prefix="mkdc-ci-"))
    try:
        tester = tmp / "adpcm_tester"
        ok = _run("adpcm-build", ["gcc", "-O2", "-o", str(tester), str(src),
                                  "-lm"])
        if not ok:
            return False
        # Synthetic 16-bit mono 11 kHz tone (no copyrighted asset needed).
        raw = tmp / "input.wav"
        out = tmp / "output.wav"
        with wave.open(str(raw), "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(11025)
            samples = [int(12000 * ((i % 64) / 32.0 - 1.0))
                       for i in range(2205)]
            w.writeframes(struct.pack("<" + "h" * len(samples), *samples))
        ok = _run("adpcm-roundtrip", [str(tester), str(raw), str(out)])
        if ok and (not out.is_file() or out.stat().st_size <= 44):
            print("FAIL: adpcm-roundtrip produced no output")
            return False
        return ok
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def _step_build() -> bool:
    ok = _run("pc-build", [sys.executable, str(MAKRONCAST_PY), "pc",
                           "--arch", "64"])
    ok = _run("dc-build", [sys.executable, str(MAKRONCAST_PY), "dc"]) and ok
    return ok


def cmd_ci(args: list[str]) -> None:
    if args and args[0] in ("--help", "-h"):
        print("Usage: ./mkdc ci [--build]")
        print("  Run host lint/tests (python, guardrails, vmulab, mcmd2lab,")
        print("  ADPCM). --build also compiles PC64 and DC debug.")
        return

    do_build = "--build" in args
    steps = [_step_python, _step_lints, _step_python_tests, _step_vmulab,
             _step_mcmd2lab, _step_adpcm]
    if do_build:
        steps.append(_step_build)

    failed = []
    for step in steps:
        if not step():
            failed.append(step.__name__)
    if failed:
        print(f"\nCI FAILED: {', '.join(failed)}")
        sys.exit(1)
    print("\nCI OK")
