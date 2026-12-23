# mcmd2lab — MCMD2 format test bench

Standalone mini-project, separate from makroncast, to validate the MCMD2
container (Makroncast Compressed MD2, spec in `SPEC.md`) before touching
the engine.

## Pieces

| File | Role | Dependencies |
|---|---|---|
| `SPEC.md` | v1 container spec | — |
| `enc_mcmd2.py` | MD2 → MCMD2 encoder | python3 |
| `mcmd2.h` / `mcmd2.c` | **decoder; the one that enters `src/` one day** | libc only |
| `verify.c` | CLI: decode + bit-exact memcmp vs MD2 | mcmd2.c |
| `view.c` | SDL2+GL viewer: 10 Hz playback, lerp like the engine, glcmds, PCX, fullbright/wireframe, md2-vs-mcmd2 selfcheck per frame | SDL2, GL |

## Usage

```
make                       # verify + view
python3 enc_mcmd2.py a.md2 # -> a.mcmd2 v1 (+ ratio)
python3 enc_mcmd2.py --q a.md2 # -> best of v1/v2 per file
./verify a.mcmd2 a.md2      # v1: 0 = bit-exact; v2: world error vs cap
./view a.md2 --skin s.pcx --mcmd2 a.mcmd2
make smoke                  # encode male + verify + 60 frames under xvfb
```

Viewer keys: space pause · n/p group · [ ] or ,/. frame step ·
t md2/mcmd2 · w wireframe · f fullbright · +/− zoom · q quit ·
r auto-rotation on/off · drag mouse to orbit (turns auto off) · wheel zoom.
`--frames N` renders N frames and exits; `--shot f.ppm` saves a capture.
`--at N` fixed frame, `--angle G` fixed angle (comparisons).
`--skin` accepts PCX (embedded palette) and PNG/JPG/TGA (via `stb_image.h`,
same approach as makroncast); mirror .dds/.pvr files are not valid.

## Status (2026-10-21)

- m0 spec: done (`SPEC.md` v1).
- m1 encoder: done; baseq2 catalog 16.23 → ~10.7 MB (−33.9%).
- m2 decoder + verify: **198/198 bit-exact models**. Found and fixed
  a real bug (non-contiguous groups, e.g. `attak` in boss3/rider:
  groups are contiguous runs, SPEC § Groups).
- m3 viewer: 10 Hz playback + lerp + glcmds + PCX/PNG; selfcheck maxdiff=0.
  Both sources loop within the group (the MD2 derives its
  groups with the same rule as the encoder). Note: the glcmd s,t come
  already normalized (engine: `gl_mesh.c:161-162`); do not divide by skin.
- m4 diff vs makroncast renderer: pending (gold, optional).

Notes: lighting is not mimicked in the viewer (the LNI is covered by
`verify`); `mcmd_decode` integrates from the group head (O(distance), not
thread-safe, documented in `mcmd2.h`).

## fanstrip bench (glcmd fan -> strip rewrite)

`fanstrip_verify.c` + `Makefile` target `fanstrip-check`: builds the REAL
engine file (`src/backends/video/models/fanstrip.c`, `r_fanstrip`) with
libc stubs and runs `Mod_ConvertFanStrips` over every baseq2 MD2+MCMD2.
The engine's own lockstep validator already proves triangle-identity per
model (any mismatch aborts loud and keeps the legacy stream); the bench
adds TA-vertex accounting (`fan n -> 3*(n-2)` vs `strip n -> n`) so the
win is measurable. Exit status = models that failed validation (0 = all
green; `kept-legacy (no fans)` is not a failure).

`fanstrip_diff.py` + `Makefile` target `fanstrip-diff`: differential test
between the C engine converter (via `fanstrip_verify --dump`) and the
cook port (`cook/fanstrip.py`), byte-for-byte over the corpus plus
hand-built edge cases (huge fans/strips over the 64-vert chunk cap,
degenerate prims, unterminated/trailing-garbage streams, closed rings,
UV seams). Any divergence fails loudly. Run it after touching either
implementation.

## P2 load-validation bench

`validate_check.c` compiles the REAL engine
`src/backends/video/models/model_validate.c` (libc-only, same pattern as
`fanstrip_verify`) and checks MD2/MCMD2 load validation:
- `make validate-check`: runs `validate_check --self` (synthetic valid
  MD2/MCMD v1/v2 plus corrupt mutations: short files, bad ident/version,
  section/offset spans, framesize, glcmd overrun/no terminator/bad vertex
  index, MCMD group/framedir/record/nbits errors) and validates every
  `.md2`/`.mcmd2` under `$(Q2)` and `$(ASSETS)` (all shipped models must
  be accepted). Nonzero exit = failure.
- The bench covers the loader rules only; the shell-path normal clamp is
  in the engine draw code and is checked with engine/ASAN runs.
