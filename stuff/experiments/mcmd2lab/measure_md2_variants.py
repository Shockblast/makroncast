#!/usr/bin/env python3
"""Measure power2 hunk peak on PC32 with MD2-for-monsters/weapons variants.

Creates a hardlink mirror (gamedata/quake2_md2test), runs the PC32 debug GL
binary with r_model_pool=0, maps power2, waits, mem_peaks + modellist, then
restores/cleans up. Does not modify gamedata/quake2.

Usage: python3 stuff/experiments/mcmd2lab/measure_md2_variants.py
Requires DISPLAY with working 32-bit OpenGL (e.g. DISPLAY=:0 on the dev box).
"""
import glob, os, re, shutil, subprocess, time
from pathlib import Path

root = Path(__file__).resolve().parents[3]
base = root / 'gamedata/quake2/baseq2'
assets = root / 'gamedata/assets'
mirror = root / 'gamedata/quake2'
tmp = root / 'gamedata/quake2_md2test'
tb = tmp / 'baseq2'

def rel_mcmds():
    return sorted(os.path.relpath(f, base) for f in glob.glob(f'{base}/**/*.mcmd2', recursive=True))

def main():
    if tmp.exists():
        shutil.rmtree(tmp)
    subprocess.run(['cp', '-al', str(mirror), str(tmp)], check=True)
    for f in ('config.cfg', 'qconsole.log'):
        p = tb / f
        if p.exists(): p.unlink()
    lines = ['set logfile 1', 'set developer 1', 'set s_initsound 0',
             'set r_model_pool 0', 'map power2'] + ['wait'] * 400 + \
            ['mem_peaks', 'modellist', 'quit']
    (tb / 'test_power2.cfg').write_text('\n'.join(lines) + '\n')

    allm = rel_mcmds()
    mon = [r for r in allm if r.startswith('models/monsters/')]
    weap = [r for r in allm if r.startswith('models/weapons/') or
            (r.startswith('players/') and
             (os.path.basename(r).startswith('w_') or
              os.path.basename(r) in ('weapon.mcmd2', 'a_grenades.mcmd2')))]
    variants = [('base', []), ('monsters', mon), ('weapons', weap),
                ('both', mon + weap), ('all', allm)]
    cur = []
    try:
        for name, rels in variants:
            for r in cur:
                md2 = tb / (r[:-6] + '.md2')
                if md2.exists(): md2.unlink()
                dst = tb / r
                if dst.exists(): dst.unlink()
                os.link(base / r, dst)
            cur = list(rels)
            for r in cur:
                dst = tb / r
                if dst.exists(): dst.unlink()
                shutil.copyfile(assets / (r[:-6] + '.md2'), tb / (r[:-6] + '.md2'))
            for f in ('qconsole.log', 'config.cfg'):
                p = tb / f
                if p.exists(): p.unlink()
            out = open(f'/tmp/opencode/md2_{name}.out', 'wb')
            t0 = time.time()
            p = subprocess.run(['./makroncast_pc32_gl_debug', '+set', 'basedir',
                                str(tmp), '+set', 'vid_ref', 'gl', '+set',
                                'r_model_pool', '0', '+exec', 'test_power2.cfg'],
                               cwd=tmp, env={**os.environ, 'DISPLAY': os.environ.get('DISPLAY', ':0')},
                               stdout=out, stderr=subprocess.STDOUT, timeout=45)
            out.close()
            q = (tb / 'qconsole.log').read_text(errors='replace') if (tb / 'qconsole.log').exists() else ''
            def last(pat):
                m = re.findall(pat, q)
                return m[-1] if m else None
            print(f"{name:9s} rc={p.returncode} {time.time()-t0:.1f}s "
                  f"PeakHunk={last(r'\\[RAM\\] Peak Hunk:\\s+(\\d+) KB')} KB "
                  f"MCMD={last(r'MCMD:\\s+(\\d+) model\\(s\\),\\s+(\\d+) bytes')} "
                  f"MD2={last(r'MD2:\\s+(\\d+) model\\(s\\),\\s+(\\d+) bytes')} "
                  f"total={last(r'Total resident:\\s+(\\d+) bytes')}")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

if __name__ == '__main__':
    main()
