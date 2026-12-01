"""Glow allowlist baker: staging *_glow.* -> textures/glow.list.

Scans the staging textures/models/players/sprites trees for glow twins
(<stem>_glow.<ext>, any extension: staged source or cooked artifact) and
emits the sorted query set the engine consults in GetGlowImage before
touching FS (see R_GlowAllowed in refresh/r_image.c).

Format (text, platform-independent logical names):
    glowlist v1
    models/items/adrenal/skin_glow.wal
    textures/e1u1/support1_1_glow.wal
    ...

One entry per twin: "<reldir>/<file-without-ext>.wal", lowercased with
forward slashes -- exactly the query string the engine builds (it
normalizes case/separators the same way before lookup). A twin whose
entry is absent (stale list) only loses its glow; a listed twin missing
on disc only costs one legacy probe. Both directions fail safe.

Usage:
    ./mkdc cook --glowlist [--force] [--name SUBSTR] [--remove]
"""

import argparse
import os
import sys

from lib import report

GLOWLIST_MAGIC = "glowlist v1"
GLOWLIST_RELPATH = os.path.join("textures", "glow.list")
SCAN_DIRS = ("textures", "models", "players", "sprites")


def _collect_entries(staging, name_filter=None):
    """Walk SCAN_DIRS, return sorted logical query strings."""
    entries = set()
    newest = 0
    for sub in SCAN_DIRS:
        root = os.path.join(staging, sub)
        if not os.path.isdir(root):
            continue
        for dirpath, dirnames, files in os.walk(root):
            dirnames.sort()
            for entry in sorted(files):
                low = entry.lower()
                if "_glow." not in low:
                    continue
                src = os.path.join(dirpath, entry)
                rel = os.path.relpath(src, staging)
                if name_filter and name_filter.lower() not in rel.lower():
                    continue
                stem, _ = os.path.splitext(rel)
                entries.add(stem.replace(os.sep, "/").lower() + ".wal")
                try:
                    m = os.path.getmtime(src)
                    if m > newest:
                        newest = m
                except OSError:
                    pass
    return sorted(entries), newest


def cmd_cook_glowlist(flags: dict):
    import config
    remove = flags.get('remove', False)
    force = flags.get('force', False)
    name_filter = flags.get('name')

    staging = flags.get('dir') or str(config.cfg.ASSETS_DIR)
    if not os.path.isdir(staging):
        print(f"Error: staging dir not found: {staging}")
        sys.exit(1)

    dst = os.path.join(staging, GLOWLIST_RELPATH)

    if remove:
        try:
            os.remove(dst)
            print(f"  [GLOWLIST] Removed {GLOWLIST_RELPATH}")
        except OSError:
            print("  [GLOWLIST] Nothing to remove.")
        return

    entries, newest = _collect_entries(staging, name_filter)

    if name_filter is not None:
        # Preview only: writing a filtered subset would silently drop
        # every other map/model glow from the global file.
        print(f"  [GLOWLIST] {len(entries)} entries match '{name_filter}':")
        for e in entries[:20]:
            print(f"    {e}")
        if len(entries) > 20:
            print(f"    ... ({len(entries) - 20} more)")
        return

    if not force and os.path.exists(dst):
        try:
            if name_filter is None and os.path.getmtime(dst) >= newest:
                print(report.conv_skip(GLOWLIST_RELPATH, 'TXT',
                                       'glowlist up to date'))
                return
        except OSError:
            pass

    os.makedirs(os.path.dirname(dst), exist_ok=True)
    with open(dst, "w", encoding="ascii") as f:
        f.write(GLOWLIST_MAGIC + "\n")
        for e in entries:
            f.write(e + "\n")

    size = os.path.getsize(dst)
    print(f"  {GLOWLIST_RELPATH} | GLOWLIST {report.human_size(size)} "
          f"({len(entries)} entries)")


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--dir', default=None)
    p.add_argument('--force', action='store_true')
    p.add_argument('--remove', action='store_true')
    p.add_argument('--name', default=None)
    args = p.parse_args()
    cmd_cook_glowlist({'dir': args.dir, 'force': args.force,
                       'remove': args.remove, 'name': args.name})


if __name__ == '__main__':
    main()
