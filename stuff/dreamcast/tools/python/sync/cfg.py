import shutil

import config
from model.paths import get_resolver


def cmd_sync_cfg(flags: dict = {}):
    out_dir = config.cfg.QUAKE2_DIR
    baseq2_dir = out_dir / "baseq2"
    baseq2_dir.mkdir(parents=True, exist_ok=True)

    print(f"[CFG] Injecting configs into {out_dir}...")

    all_configs = [
        (config.cfg.CFG_MKDC_DEV, "mkdc_dev.menu"),
        (config.cfg.CFG_MKQ2_DEV, "mkq2_dev.cfg"),
        (config.cfg.CFG_MKDC_PROD, "mkdc.menu"),
        (config.cfg.CFG_MKQ2_PROD, "mkq2.cfg"),
    ]

    for src_path, dst_name in all_configs:
        if src_path.exists():
            dst = baseq2_dir / dst_name
            shutil.copy2(str(src_path), str(dst))
            print(f"  [CFG] {src_path.name} → {dst}")
        else:
            print(f"  [WARN] {src_path} not found")

    maps_lst = config.cfg.STUFF_DIR / "maps.lst"
    if maps_lst.exists():
        shutil.copy2(str(maps_lst), str(baseq2_dir / "maps.lst"))
        print(f"  [CFG] maps.lst → {baseq2_dir}")

    assets_default = get_resolver().default_cfg()
    mirror_default = baseq2_dir / "default.cfg"
    if assets_default.exists() and not mirror_default.exists():
        shutil.copy2(str(assets_default), str(mirror_default))
        print(f"  [CFG] default.cfg (from assets)")

    print("[CFG] Done.")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Config Sync")
    parser.parse_args()
    cmd_sync_cfg()


if __name__ == "__main__":
    main()
