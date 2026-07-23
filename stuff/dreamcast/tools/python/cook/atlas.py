import os
import sys
import subprocess
import glob

import config
from model.paths import get_resolver
from lib import report


def cmd_cook_atlas(flags: dict):
    if flags.get("--remove"):
        output_dir = str(config.cfg.ASSETS_DIR / "pics")
        for f in glob.glob(os.path.join(output_dir, "ui_atlas_*")):
            os.remove(f)
            print(f"  [CLEAN] Removed {os.path.basename(f)}")
        print("[ATLAS] Atlas files cleaned.")
        return

    atlas_path = get_resolver().atlas_script()
    if not atlas_path.exists():
        print(f"Error: atlas_pack.py not found at {atlas_path}")
        sys.exit(1)

    output_dir = str(config.cfg.ASSETS_DIR / "pics")
    if not os.path.isdir(output_dir):
        print(f"Error: directory '{output_dir}' not found. Run unpack + cook --png first.")
        sys.exit(1)

    atlas_size = int(flags["--atlas-size"]) if flags["--atlas-size"] else 512

    cmd = [sys.executable, str(atlas_path),
           "--input", output_dir,
           "--output", output_dir,
           "--atlas-size", str(atlas_size),
           "--preset", "menu"]
    print(f"[ATLAS] Running atlas_pack (size={atlas_size})...")
    result = subprocess.run(cmd)
    if result.returncode != 0:
        sys.exit(result.returncode)

    total = 0
    count = 0
    for f in sorted(glob.glob(os.path.join(output_dir, "ui_atlas_*"))):
        sz = os.path.getsize(f)
        total += sz
        count += 1
        name = os.path.basename(f)
        ext = os.path.splitext(name)[1].lstrip(".").upper() or "FILE"
        print(f"    {name} | {ext} {report.human_size(sz)}")
    if count:
        print(f"    Total: {count} files | {report.human_size(total)}")
