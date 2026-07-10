#!/usr/bin/env python3
"""Config injection: copy build-specific configs from stuff/configs/ to mirror."""

import sys
import shutil
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import config


def cmd_sync_cfg(flags: dict):
    """Inject config files into mirror from stuff/configs/."""
    type_ = flags.get("type", "debug")
    out_dir = config.Q2RELEASE_DIR if type_ == "release" else config.Q2DEBUG_DIR
    baseq2_dir = out_dir / "baseq2"
    baseq2_dir.mkdir(parents=True, exist_ok=True)

    is_debug = type_ == "debug"
    print(f"[CFG] Injecting {'debug' if is_debug else 'release'} configs into {out_dir}...")

    # Map source files
    configs = []
    if is_debug:
        configs = [
            (config.CFG_MKDC_DEV, "mkdc.menu"),
            (config.CFG_MKQ2_DEV, "mkq2.cfg"),
        ]
    else:
        configs = [
            (config.CFG_MKDC_PROD, "mkdc.menu"),
            (config.CFG_MKQ2_PROD, "mkq2.cfg"),
        ]

    for src_rel, dst_name in configs:
        src_path = config.STUFF_DIR / src_rel
        if src_path.exists():
            dst = baseq2_dir / dst_name
            shutil.copy2(str(src_path), str(dst))
            print(f"  [CFG] {src_path.name} → {dst}")
        else:
            print(f"  [WARN] {src_path} not found")

    # maps.lst for debug
    if is_debug:
        maps_lst = config.STUFF_DIR / "maps.lst"
        if maps_lst.exists():
            shutil.copy2(str(maps_lst), str(baseq2_dir / "maps.lst"))
            print(f"  [CFG] maps.lst → {baseq2_dir}")

    # Ensure default.cfg exists
    assets_default = config.ASSETS_DIR / "default.cfg"
    mirror_default = baseq2_dir / "default.cfg"
    if assets_default.exists() and not mirror_default.exists():
        shutil.copy2(str(assets_default), str(mirror_default))
        print(f"  [CFG] default.cfg (from assets)")

    print("[CFG] Done.")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Config Sync")
    parser.add_argument("--type", default="debug", choices=["debug", "release"])
    args = parser.parse_args()
    cmd_sync_cfg(vars(args))


if __name__ == "__main__":
    main()
