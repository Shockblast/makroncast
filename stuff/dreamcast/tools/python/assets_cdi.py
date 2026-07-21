#!/usr/bin/env python3
"""CDI packaging: call mkdcdisc to create CDI from mirror."""

import os
import sys
import subprocess
import shutil
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import config


def _find_mkdcdisc() -> str:
    path = shutil.which("mkdcdisc")
    if path:
        return path
    project_path = config.STUFF_DIR / "dreamcast/bin/mkdcdisc"
    if project_path.exists():
        return str(project_path)
    print("Error: mkdcdisc not found")
    print("  Tried: PATH and stuff/dreamcast/bin/mkdcdisc")
    print("  If inside container, ensure SOURCE_ENV adds stuff/dreamcast/bin to PATH")
    sys.exit(1)


def cmd_cdi(flags: dict):
    """Package CDI from mirror directory."""
    type_ = flags.get("type", "debug")
    out_dir = config.Q2RELEASE_DIR if type_ == "release" else config.Q2DEBUG_DIR
    cdi_path = config.CDI_DC_RELEASE if type_ == "release" else config.CDI_DC_DEBUG
    launcher = config.BUILD_DIR / "launcher.elf"

    if not launcher.exists():
        print(f"Error: launcher not found at {launcher}. Run ./mkdc launcher first.")
        sys.exit(1)

    os.makedirs(config.RELEASE_DIR, exist_ok=True)
    cdi_name = str(cdi_path)

    print(f"[CDI] Packaging {cdi_name}...")

    mkdcdisc = _find_mkdcdisc()

    # mkdcdisc needs relative paths
    rel_launcher = os.path.relpath(str(launcher), os.getcwd())
    rel_out_dir = os.path.relpath(str(out_dir), os.getcwd())
    rel_cdi = os.path.relpath(cdi_name, os.getcwd())

    try:
        subprocess.run([
            mkdcdisc,
            "--elf", rel_launcher,
            "--directory-contents", rel_out_dir,
            "--output", rel_cdi,
            "--no-padding"
        ], check=True)
        print(f"Done: {cdi_name}")
    except subprocess.CalledProcessError as e:
        print(f"Error packaging CDI: {e}")
        sys.exit(1)


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast CDI Packager")
    parser.add_argument("--type", default="debug", choices=["debug", "release"])
    args = parser.parse_args()
    cmd_cdi(vars(args))


if __name__ == "__main__":
    main()
