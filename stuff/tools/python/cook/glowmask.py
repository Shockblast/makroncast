"""Glow-triangle mask baker: alias models -> .glowmask sidecars.

For each staged model (.mcmd2 or raw .md2) with a `<stem>_glow.png` twin
resolved from each skin name (mirroring GetGlowImage, including skins that
live in another folder, e.g. player view-weapon models sharing
models/weapons/g_*), walks the glcmd stream (exact emitter decomposition,
see glow_coverage.decompose_glcmds) and bakes the UV bbox test into a
GLMS v1 sidecar next to the model.
The engine loads it hunk-resident (Mod_LoadGlowMask) and re-emits only
the glowing tris in the TR pass (P3, see IA/PLAN-glow-optimization.md).

Geometry tables are verbatim MD2 copies inside .mcmd2, so both containers
bake the same mask. When both exist .mcmd2 is preferred, mirroring the
engine's load preference; raw .md2 models (static models and any model
where the container would expand, or builds that drop .mcmd2) are baked
directly.

Usage:
    ./mkdc cook --glowmask [--jobs N] [--force] [--name SUBSTR] [--remove]
"""

import argparse
import multiprocessing
import os
import sys

from lib import report
from model.glow_coverage import (
    bake_model,
    parse_model,
    skin_glow_path,
    GLMS_MAGIC,
)


def _twin_mtimes(model_path, skins, assets_root):
    times = []
    for skin in skins:
        gp = skin_glow_path(model_path, skin, assets_root)
        if gp is not None:
            try:
                times.append(os.path.getmtime(gp))
            except OSError:
                pass
    return times


def _bake_worker(task):
    src, assets_root = task
    try:
        res = bake_model(src, 8, assets_root)
    except Exception as e:  # noqa: BLE001 - worker reports, dispatcher prints
        return {'src': src, 'ok': False, 'err': str(e)}
    if res is None:
        return {'src': src, 'ok': False, 'err': 'no glow twin'}
    sidecar, nskins, ntris = res
    try:
        size = os.path.getsize(sidecar)
    except OSError:
        size = 0
    return {'src': src, 'ok': True, 'sidecar': sidecar,
            'ntris': ntris, 'size': size}


def _remove_glowmask(staging, name_filter):
    count = total = 0
    for dirpath, dirnames, files in os.walk(staging):
        dirnames.sort()
        for entry in sorted(files):
            if not entry.lower().endswith('.glowmask'):
                continue
            path = os.path.join(dirpath, entry)
            rel = os.path.relpath(path, staging)
            if name_filter and name_filter.lower() not in rel.lower():
                continue
            try:
                total += os.path.getsize(path)
                os.remove(path)
                count += 1
            except OSError:
                pass
    print(f"[GLOWMASK] Removed {count} files "
          f"({total / 1048576:.1f} MB) from staging.")


def cmd_cook_glowmask(flags: dict):
    import config
    remove = flags.get('remove', False)
    force = flags.get('force', False)
    jobs = flags.get('jobs')
    name_filter = flags.get('name')

    staging = flags.get('dir') or str(config.cfg.ASSETS_DIR)
    if not os.path.isdir(staging):
        print(f"Error: staging dir not found: {staging}")
        sys.exit(1)

    if remove:
        _remove_glowmask(staging, name_filter)
        return

    tasks = []
    for dirpath, dirnames, files in os.walk(staging):
        dirnames.sort()
        has_mcmd2 = {f[:-len('.mcmd2')].lower()
                     for f in files if f.lower().endswith('.mcmd2')}
        for entry in sorted(files):
            low = entry.lower()
            if low.endswith('.md2') and entry[:-len('.md2')].lower() in has_mcmd2:
                continue  # cooked container wins, like the engine
            if not (low.endswith('.mcmd2') or low.endswith('.md2')):
                continue
            src = os.path.join(dirpath, entry)
            rel = os.path.relpath(src, staging)
            if name_filter and name_filter.lower() not in rel.lower():
                continue
            dst = os.path.splitext(src)[0] + '.glowmask'
            if not force and os.path.exists(dst):
                try:
                    m = parse_model(src)
                    deps = ([os.path.getmtime(src)]
                            + _twin_mtimes(src, m['skins'], staging))
                    if os.path.getmtime(dst) >= max(deps):
                        print(report.conv_skip(rel, 'MDL', 'glowmask up to date'))
                        continue
                except Exception:  # noqa: BLE001 - fall through to bake
                    pass
            tasks.append((src, staging))

    if not tasks:
        print("[GLOWMASK] Nothing to do.")
        return

    workers = jobs or multiprocessing.cpu_count()
    workers = max(1, min(workers, len(tasks)))
    print(f"[GLOWMASK] Baking {len(tasks)} model(s) with {workers} worker(s)...")

    if workers == 1:
        results = [_bake_worker(t) for t in tasks]
    else:
        with multiprocessing.Pool(processes=workers) as pool:
            results = pool.map(_bake_worker, tasks)

    ok = skip = 0
    tot_tris = tot_bytes = 0
    for r in results:
        rel = os.path.relpath(r['src'], staging)
        if r['ok']:
            ok += 1
            tot_tris += r['ntris']
            tot_bytes += r['size']
            print(f"  {rel} | GLOWMASK {report.human_size(r['size'])} "
                  f"({r['ntris']} tris)")
        else:
            skip += 1
            print(f"  [GLOWMASK] SKIP {rel}: {r['err']}")
    print(f"[GLOWMASK] {ok} baked, {skip} skipped: "
          f"{tot_tris} glow tris, {report.human_size(tot_bytes)} sidecars")


def main():
    ap = argparse.ArgumentParser(description='Bake glow-triangle masks')
    ap.add_argument('--dir', default=None)
    ap.add_argument('--jobs', '-j', type=int, default=None)
    ap.add_argument('--force', action='store_true')
    ap.add_argument('--name', default=None)
    ap.add_argument('--remove', action='store_true')
    args = ap.parse_args()
    cmd_cook_glowmask({'dir': args.dir, 'jobs': args.jobs,
                       'force': args.force, 'name': args.name,
                       'remove': args.remove})


if __name__ == '__main__':
    main()
