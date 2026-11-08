# mcbsplab — viewer and fusable-face marker (MCB1 format)

Experiment (not part of the build): opens an `.mcbsp`, lets you fly through
the map, marks candidate faces for fusion and exports the review JSON that
`cook --mcbsp --apply` consumes. Follows the `../mcmd2lab/view.c` pattern
(SDL+GL window, `--shot`/`--frames` headless under xvfb).

## Usage (from the repo root)

```
stuff/experiments/mcbsplab/mcbsplab gamedata/quake2/baseq2/maps/base1.mcbsp \
  --texdir gamedata/assets --bsp gamedata/assets/maps/base1.bsp \
  --outdir /tmp/mcbsplab/base1 --mkdc ./mkdc
```

- `--texdir`: base with `textures/<name>.png` (default is the mirror
  `gamedata/quake2/baseq2`, which ships DDS/PVR: you'll see gray + warning).
- `--bsp`: source .bsp for the JSON checksum (default is the sibling
  of the .mcbsp). Without a valid checksum `cook` rejects the review.
- `--mkdc`: bake command for `f` (default `./mkdc`, runs the lab
  from the repo root).
- `--outdir`: map subfolder (`marks.json`, `trial.mcbsp`).
- `--shot out.ppm`, `--frames N`: headless mode.
- `--pos x y z --yaw d [--pitch d]`: deterministic camera (shots).

## Controls

WASD moves, Q/E down/up, Shift fast, drag = look, wheel = speed. Horizontal
FOV 90 (Quake style). Resizable/maximizable window (frustum and picking
follow the size). Click = mark/unmark face. `n` new group, `m` cycles method
(auto→single→split→off), `c` clears group, `x` clears all.
`f` = save JSON + bake trial + load it. `t` = orig/trial.
`r` = discard trial (back to original). `p` = save JSON (just that).
`TAB` cycles view: texture → edges (showedge style, outlines only) → tris
(full triangulation with diagonals). `v` = textures on/off. `z` = hide/show
triggers (`trig*`). `h` = help. ESC = quit.
Only lightable faces can be marked (no sky nor warp); the rest is ignored.

## Recommended flow

1. Mark groups with click (+`m` for method if not `auto`).
2. `f`: fuse and preview the trial (does not touch the real bake).
3. `t` toggles orig/trial, `TAB` compares edges. If not convinced, `r`.
4. `p` persists `marks.json`; `cook --mcbsp --apply <marks> --name <map>`
   applies it for real (after `--force`, verify in engine).

## Notes

- The viewer draws TRIANGLE_FAN like the engine: what you see is what you get.
- Marks are indices into the loaded map's faces; loading a trial
  hides them (they belong to the original). The checksum invalidates stale marks.
- No light (fullbright): light correctness is validated by the engine with A/B.
