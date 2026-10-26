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


def _copy_cfg(src_path, dst, dry: bool = False):
    if not src_path.exists():
        print(f"  [WARN] {src_path} not found")
        return
    if dry:
        print(f"  [CFG] Would inject {src_path.name} → {dst}")
        return
    _normalize_line_endings(src_path, dst)
    print(f"  [CFG] {src_path.name} → {dst}")


def cmd_sync_cfg(flags: dict = {}, out_dir=None, dry: bool = False):
    # B1: out_dir override for from-sources stage builds (sync/cdi.py).
    # None preserves the legacy behavior (mirror).
    if out_dir is None:
        out_dir = config.cfg.QUAKE2_DIR
    baseq2_dir = out_dir / "baseq2"
    if not dry:
        baseq2_dir.mkdir(parents=True, exist_ok=True)

    print(f"[CFG] {'Would inject' if dry else 'Injecting'} configs into {out_dir}...")

    all_configs = [
        (config.cfg.CFG_MKDC_DEV, "mkdc_dev.menu"),
        (config.cfg.CFG_MKDC_PROD, "mkdc.menu"),
        (config.cfg.CFG_MKQ2, "mkq2.cfg"),
        (config.cfg.CFG_EDITOR, "editor.cfg"),
    ]

    for src_path, dst_name in all_configs:
        _copy_cfg(src_path, baseq2_dir / dst_name, dry=dry)

    assets_default = get_resolver().default_cfg()
    mirror_default = baseq2_dir / "default.cfg"
    if assets_default.exists() and not mirror_default.exists():
        _copy_cfg(assets_default, mirror_default, dry=dry)
        if not dry:
            print(f"  [CFG] default.cfg (from assets)")
    elif mirror_default.exists() and not dry:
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
