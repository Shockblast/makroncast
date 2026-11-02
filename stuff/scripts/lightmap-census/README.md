# lightmap-census (reference script, not wired into `mkdc`)

Static census of animated-lightmap load per map. Reads `SEC_RFACE`
from each shipped `.mcbsp` (MCB1 container, no emulator needed) and
reports lit vs animated faces/luxels.

Usage (from the repo root):

    python3 stuff/scripts/lightmap-census/lightmap_census.py

Animated = any face style in 1..11 (multi-char patterns in
`src/game/g_spawn.c`; style 0 and 63 are single-char static, 12..62
are unset). Only lit, non-warped faces count (`lightofs != -1`,
extents < 16384).

Why it exists: animated styles force per-frame dynamic-atlas rebuild
+ full VRAM re-upload (`PVR_AllocDynamic` / `PVR_UploadDynamic`).
The ranking tells which maps stress that path (top: base3, city1,
power1, train) before touching the renderer. See Fase 11 in
`IA/PLAN-metricas-timers-vs-acumulados.md`.
