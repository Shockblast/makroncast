# Diagnóstico y Plan de Acción BSS

## Estado final — BSS 772,384 bytes (75.6% reducido)

Original: **3,169,972 bytes** → Actual: **772,384 bytes**

## Progreso general

| Componente | Técnica | BSS ahorrado | Estado |
|---|---|---|---|
| Collision.c (10 arrays) | Tier 3 → HunkPool | ~1,092 KB | ✅ |
| `gl_buf` (vertex buffer) | StaticPool | ~640 KB | ✅ |
| `particles` + `r_particles` | Tier 3 c/ `#define MAX_PARTICLES 1` → StaticPool | ~320 KB | ✅ |
| `scrap_texels` + `scrap_allocated` | StaticPool (punteros en gl1_scrap.c) | ~65 KB | ✅ |
| `s_rawsamples[8192]` | StaticPool (sound.c) | 64 KB | ✅ |
| `known_sfx[512]` | StaticPool (sound.c) | 40 KB | ✅ |
| `s_lerped[2048]` | StaticPool (gl1_mesh.c, lazy alloc) | 32 KB | ✅ |
| `cmd_text_buf` + `defer_text_buf` | Tier 3 proxy → StaticPool (4 KB c/u) | 64 KB (efectivo, 64 KB dead code) | ✅ |
| `mod_novis[8192]` | StaticPool (r_model.c) | 8 KB | ✅ |
| `fatpvs[8192]` | Tier 4 (sv_entities.c) | 8 KB | ✅ |
| `decompressed[8192]` | Tier 4 (pvs.c) | 8 KB | ✅ |

## Bugs corregidos durante el proceso

| Bug | Síntoma | Fix |
|---|---|---|
| `CM_InitBoxHull` overflow | Mapa no cargaba, crash impredecible | `+1/+1/+6` extra en allocs de `map_leafbrushes/brushes/brushsides` |
| `box_headnode` stale entre mapas | SIGSEGV intermitente al cambiar de mapa con `headnode` corrupto | `box_headnode = 0` en free old stuff + guardas en `CM_BoxTrace` |
| `s_lerped` lazy alloc en lugar incorrecto | SIGSEGV por `lerp = s_lerped[0]` antes de allocar | Mover alloc perezoso a `R_DrawAliasFrameLerp` antes del acceso |

## Mapa de Islas

### StaticPool (Global) — bump, persistente (~900 KB usado de 2 MB)
| Buffer | Tamaño real | Origen BSS |
|---|---|---|
| `gl_buf` (vtx/tex/clr/idx) | ~304 KB | ~~640 KB~~ |
| `particles[1024]` (simulación) | ~60 KB | ~~240 KB~~ |
| `r_particles[1024]` (render) | ~20 KB | ~~80 KB~~ |
| `pal_*` (paletas) | ~3 KB | — |
| `s_rawsamples[8192]` | 64 KB | ~~64 KB~~ |
| `known_sfx[512]` | 40 KB | ~~40 KB~~ |
| `scrap_texels[256x256]` | 65 KB | ~~65 KB~~ |
| `s_lerped[2048]` | 32 KB | ~~32 KB~~ |
| `mod_novis` | 8 KB | ~~8 KB~~ |
| `fatpvs` | 8 KB | ~~8 KB~~ |
| `decompressed` | 8 KB | ~~8 KB~~ |
| `cmd_text` + `defer_text` | 8 KB | ~~64 KB~~ (64 KB dead code en proxy) |
| Lightstyles + otros | ~272 KB | — |

### HunkPool — bump, por mapa (~1.1 MB)
| Buffer | Tamaño real | Origen BSS |
|---|---|---|
| Collision arrays | ~1.1 MB | ~~1,092 KB~~ |

### BSS remanente (~772 KB)
| Símbolo | Tamaño | Archivo |
|---|---|---|
| `client_t cl` | 104 KB | `yquake2/src/client/cl_main.c` |
| `server_t sv` + `svs` | 131 KB | `yquake2/src/server/sv_main.c` |
| `cmdparser` dead arrays | 64 KB | `src/common/cmdparser.c` (proxy) |
| `cl_parse_entities[1024]` | 84 KB | `yquake2/src/client/cl_main.c` |
| `con` (console ring) | 33 KB | `yquake2/src/client/cl_console.c` |
| `r_entities[128]` | 9 KB | `yquake2/src/client/cl_view.c` |
| Otros (cvars, misc) | ~347 KB | disperso |

## CVARs agregados
| Cvar | Default | Archivo |
|---|---|---|
| `cl_testparticles` | 0 (0\|1) | `cl_view.c` (Tier 3 proxy) |

## Notas técnicas

- **Tier 3 con dead BSS minimizado:** `#define MAX_PARTICLES 1` antes del include yquake2. Los arrays renombrados ocupan ~60 B en vez de 60-320 KB.
- **Tier 4 vs Tier 3:** Tier 4 elimina todo el BSS (sin dead code). Tier 3 deja arrays renombrados en BSS. Preferir Tier 4 para archivos pequeños (<200 líneas).
- **Protección contra headnode stale:** `box_headnode = 0` en free old stuff + `!map_nodes` check en `CM_BoxTrace` + clamp `headnode` si excede `numnodes + 6`.
