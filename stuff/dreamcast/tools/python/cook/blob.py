import shutil
import os

import config
from model.paths import get_resolver


def cmd_cook_blob():
    src = get_resolver().blob_shadow_src()
    dst = get_resolver().blob_shadow_dst()

    if not src.exists():
        print(f"Error: blob shadow assets not found at {src}")
        sys.exit(1)

    dst.mkdir(parents=True, exist_ok=True)
    for f in src.iterdir():
        if f.is_file():
            shutil.copy2(str(f), str(dst / f.name))
            print(f"  [CP] {f.name}")

    print(f"[BLOB] Copied to {dst}")
