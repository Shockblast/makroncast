import shutil

import config
from model.paths import get_resolver


def _normalize_line_endings(src_path, dst):
    """Copy a config file normalizing line endings to LF (\\n).

    Mixed CRLF/LF configs are harmless to the engine parser, but normalizing
    guarantees every cfg/menu written to the mirror is consistent and avoids
    stray \\r bytes ending up in commands or key names.
    """
    with open(str(src_path), "rb") as f:
        data = f.read()

    data = data.replace(b"\r\n", b"\n").replace(b"\r", b"\n")

    with open(str(dst), "wb") as f:
        f.write(data)


def _copy_cfg(src_path, dst):
    if not src_path.exists():
        print(f"  [WARN] {src_path} not found")
        return
    _normalize_line_endings(src_path, dst)
    print(f"  [CFG] {src_path.name} → {dst}")


def cmd_sync_cfg(flags: dict = {}):
    out_dir = config.cfg.QUAKE2_DIR
    baseq2_dir = out_dir / "baseq2"
    baseq2_dir.mkdir(parents=True, exist_ok=True)

    print(f"[CFG] Injecting configs into {out_dir}...")

    all_configs = [
        (config.cfg.CFG_MKDC_DEV, "mk_dev.menu"),
        (config.cfg.CFG_MKQ2_DEV, "mkq2_dev.cfg"),
        (config.cfg.CFG_MKDC_PROD, "mk.menu"),
        (config.cfg.CFG_MKQ2_PROD, "mkq2.cfg"),
    ]

    for src_path, dst_name in all_configs:
        _copy_cfg(src_path, baseq2_dir / dst_name)

    assets_default = get_resolver().default_cfg()
    mirror_default = baseq2_dir / "default.cfg"
    if assets_default.exists() and not mirror_default.exists():
        _copy_cfg(assets_default, mirror_default)
        print(f"  [CFG] default.cfg (from assets)")
    elif mirror_default.exists():
        # Keep the existing default.cfg (e.g. from pak0.pak), but normalize
        # its line endings so the mirror is always LF-consistent.
        _normalize_line_endings(mirror_default, mirror_default)
        print(f"  [CFG] default.cfg (normalized to LF)")

    print("[CFG] Done.")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Config Sync")
    parser.parse_args()
    cmd_sync_cfg()


if __name__ == "__main__":
    main()
