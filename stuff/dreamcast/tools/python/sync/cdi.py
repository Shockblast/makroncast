import os
import sys
import subprocess
import shutil
from pathlib import Path

import config
from model.paths import get_resolver


def _find_mkdcdisc() -> str:
    path = shutil.which("mkdcdisc")
    if path:
        return path
    project_path = config.cfg.BIN_DIR / "mkdcdisc"
    if project_path.exists():
        return str(project_path)
    print("Error: mkdcdisc not found")
    print("  Tried: PATH and stuff/dreamcast/bin/mkdcdisc")
    print("  If inside container, ensure SOURCE_ENV adds stuff/dreamcast/bin to PATH")
    sys.exit(1)


def cmd_cdi(flags: dict = {}):
    out_dir = config.cfg.QUAKE2_DIR
    cdi_path = config.cfg.CDI_DC
    launcher = get_resolver().launcher_elf()

    if not launcher.exists():
        print(f"Error: launcher not found at {launcher}. Run ./mkdc launcher first.")
        sys.exit(1)

    os.makedirs(config.cfg.RELEASE_DIR, exist_ok=True)
    cdi_name = str(cdi_path)

    print(f"[CDI] Packaging {cdi_name}...")

    mkdcdisc = _find_mkdcdisc()

    rel_launcher = os.path.relpath(str(launcher), os.getcwd())
    rel_out_dir = os.path.relpath(str(out_dir), os.getcwd())
    rel_cdi = os.path.relpath(cdi_name, os.getcwd())

    try:
        subprocess.run([
            mkdcdisc,
            "--main-elf", rel_launcher,
            "--directory-contents", rel_out_dir,
            "--output", rel_cdi,
            "--disable-data-track-padding",
            "--allow-overwrite"
        ], check=True)
        print(f"Done: {cdi_name}")
    except subprocess.CalledProcessError as e:
        print(f"Error packaging CDI: {e}")
        sys.exit(1)


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast CDI Packager")
    parser.parse_args()
    cmd_cdi()


if __name__ == "__main__":
    main()
