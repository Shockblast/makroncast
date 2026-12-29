# Desglose Zone + Hunk (+ Global) — 2026-12-12

> Rama DC/PVR, binario post-BSS-opt (`dc: 32K game stack…` en adelante).
> Sustituye a `IA/archivado/desglose-managed-heap.md` (2026-08-22) y
> `IA/archivado/desglose-hunk-island.md` (2026-08-23), cuyos tamaños de isla
> (heap 4 MB, hunk 11712 KB) ya no aplican. Fuentes: censo estático de
> call-sites (`src/`), parseo de los `.mcbsp` shipped, peaks HW de `mem_peaks`
> de la sesión 2026-12-12. Las cifras marcadas *(est.)* salen de
> `count × sizeof` sobre los headers actuales; las exactas en vivo salen con
> los comandos de §5.

## 1. Reconciliación de los 16 MB

| Pieza | KB | Fuente |
|---|---:|---|
| KOS static (binario + drivers) | 2464 | `mem_peaks` (constante; era ~2774 antes de la opt BSS) |
| StaticPool (Global) cap | 512 | `ram_main.c` tier ≤16 MB |
| ManagedHeap (Zone) cap | 2560 | `ram_main.c` (2 MiB + 512 KiB) |
| HunkPool cap | 10734 | `ramcast_pool_total − 512 − 2560 − 1` |
| Internal ramcast | 32 | `RAMCAST_INTERNAL_KB=32` (comentario en `ram_main.c`) |
| **Suma** | **16302** | vs `Peak KOS sbrk: 16303 KB rel (headroom 80 KB)` ✅ |

El pool auditado crece 1:1 con lo que se recorta de BSS (ver
`IA/PLAN-bss-optimization.md` §2): los −310 KiB de BSS ya están dentro del
10734 de HunkPool.

Peaks medidos en la misma sesión HW (monótonos since-boot):

| Sesión | Zone /2560 | Hunk /10734 | Global /512 |
|---|---:|---:|---:|
| menú (sin mapa) | 2151 | 0 | 413 |
| base1 | 2432 | 5900 | 413 |
| power2 + `give all` | **2543** | 10324 | 413 |
| + unit1 + train | 2543 | 10324 | 413 |

## 2. Zone = ManagedHeap (2560 KiB, malloc/free real con tags)

Tags vivos (`metrics_ram.c`): UI, Temp, Render, RStatic, RTemp, Cin, FB,
FS, Client, Cv, Cmd, Game, Level, Snd, Var, Tex, Libs, Sys + `Other`
(resto sin tag fino, incluye `--wrap` no clasificado y `Mem_Alloc`).

### 2.1 Suelo permanente (boot + menú, antes de mapa)

| Consumidor | Tag | Cálculo | KB (est.) |
|---|---|---|---:|
| `g_edicts` | Game/Sys | 1024 × `edict_t` (~232 B) | ~232 |
| `cls_entities` | Client | 1024 × `centity_t` (280 B: 3×84+32) | ~280 |
| `cls_parse_entities` | Client | 1024 × `entity_state_t` (84 B) | ~84 |
| `svs.client_entities` | Client | SP: 1×16×64 × 84 B | ~84 |
| `svs.clients` | Client | 1 × `client_t` (SP) | ~4 |
| `r_images` | Render | 768 × `image_t` (~180 B con campos PVR) | ~135 |
| `cls_particles` | Client | 2048 × `cparticle_t` (60 B) | ~120 |
| `r_particles` | Client | 2048 × `particle_t` (20 B) | ~40 |
| `cl_lightstyle` | Client | 256 × `clightstyle_t` (80 B) | ~20 |
| scratch alias PVR (`pvr_alias_lerp/clip/scr/colu`)¹ | Render | 2048 verts: 32+32+24+8 | ~96 |
| `r_flares` | Render | 1024 × `mk_flare_entry_t` (~24 B) | ~24 |
| `r_blob_shadows` + `pvr_dlight_trig` | Render | pools pequeños | ~2 |
| buffers ADPCM música | Snd | 4K+4K+16K+16K | ~40 |
| caché SFX decodificada (parcial en menú) | Snd | según precache | variable |
| scratch MCBSP cacheado² | Temp | 64 KiB tras el 1er mapa | 0 en menú → 64 jugado |
| stack hilo de juego | (heap) | `Mem_Alloc(32K)` | 32 |
| cvars (~200) | Cv | ~64 B × n | ~13 |
| FS searchpaths/paks | FS | por path/pak | ~20–50 |
| **Subtotal censado** | | | **~1.470 (menú)** |
| **Medido (peak menú)** | | | **2151** |
| **Resto sin censar** | Libs/Otros | mallocs KOS/libs vía `--wrap`, stacks de threads KOS, buffers stdio, fragmentación interna del heap, misc | **~680** |

¹ `PVR_AliasScratch()` eager en `R_Init` (`pvr_local.h`), no lazy.
² `Mem_GetMCBScratch()` (`memory.c:97`): un único scratch de 64 KiB
compartido colisión↔renderer, asignado en el primer load y **nunca liberado**
(a propósito: el ciclo alloc/free falló en DC tras el precache de cliente).

El resto de ~680 KiB es la caja negra habitual (`TAG_LIBS` + KOS): no hay
caller visible en nuestro código. Desglose exacto por tag en vivo: §5.

### 2.2 Por mapa (se libera al cambiar/killserver)

| Consumidor | Tag | Nota |
|---|---|---|
| `ent->ai_data` + `move_data` por edict spawnado | Level | `monsterinfo_t`+`moveinfo_t` × ents (~300 en power2) ≈ 50–200 KB |
| strings de spawn (map ents parse) | Level | `g_utils.c:494`, `g_spawn.c:107` |
| `game.clients` (1 SP) | Game/Sys | ~2 KB |
| VMU stash (payloads por mapa, cap 8) | Savegame | ≤8 × ≤8 KiB = ≤64 KB, solo tras transiciones/save |

### 2.3 Transitorios de carga / picos (el peak de 2543 probablemente ocurre aquí)

| Consumidor | Tag | Tamaño típico |
|---|---|---:|
| decode de textura (PNG→raw, terrazas PVR/DDS) | Temp/Libs vía `--wrap` | 0,2–1 MB por textura, liberado tras upload a VRAM |
| `FS_LoadFile` de modelo/textura (buffer raw) | FS/Libs | tamaño del fichero, liberado tras copia a hunk/VRAM |
| scratch MCBSP | Temp | 64 KB cacheado (ya en suelo tras 1er mapa) |
| VMU build (`vmub` ahora zone) + payload `cur` | Savegame | 24+16 KB solo al guardar |
| freeze report (`frz_buf`+`packed`) | Client | 32 KB solo en `frzreport*` |
| cinemática RoQ (frames player+decoder) | Cin | variable; mitigado (frames compactos + `GAME_FreeTags(TAG_LEVEL)` al entrar): en la sesión medida **no superó** el peak de power2 |

Lectura del peak 2543: suelo (~2151 en menú, que ya incluye el resto sin
censar) + nivel (~100–200) + transitorio de carga de texturas/modelos del
mapa (~200–400). No es un único consumidor: es la suma en el instante de
carga.

### 2.4 Qué NO está en Zone

- Texturas PVR: VRAM (tracked por `PVR_VramTrackedBytes`, no RAM).
- Pools de frames MCMD: hunk (ver §3).
- Registros/palette/mix: Global (§4).

## 3. HunkPool (10734 KiB, bump por mapa, sin free individual)

Se limpia con `Mem_ClearIsland` en cada carga; los peaks son el working-set
del mapa más grande jugado en la sesión. Parseo propio de los `.mcbsp`
shipped (header MCB1 v2, `mcbsp.h`; secciones 1–12 colisión, 13–25 render):

| Mapa | Fichero | Colisión (fichero) | Render (fichero) | LIGHTDATA | VIS (sec 11) | Peak Hunk medido |
|---|---:|---:|---:|---:|---:|---:|
| base1 | 2696 KiB | 744 KiB | 1888 KiB | 566 KiB | 198 KiB | 5900 KiB |
| base2 | 2766 KiB | 633 KiB | 2068 KiB | 681 KiB | 152 KiB | (no medido esta sesión) |
| power2 | 3941 KiB | 1030 KiB | 2818 KiB | 1055 KiB | 293 KiB | 10324 KiB |

Composición en runtime:

1. **Colisión convertida** (`collision.c`, `Hunk_Alloc` por array):
   `cmodel/csurface/cnode/cbrush/cleaf/cplane/leafbrushes/brushsides/areas/
   areaportals` + VIS + entstring. Los structs runtime llevan campos scratch
   extra (checkcount, floodnum…) a cero: expansión ~1,0–1,3× sobre fichero.
2. **Renderer convertido** (`r_mcbsp.c`): vertexes/edges/surfedges/planes
   ~1,0×; `msurface_t`/`mleaf_t`/`mnode_t` expanden desde las secciones
   `RFACE/RLEAF/RNODE` (~1,5–2×); **LIGHTDATA se queda verbatim** (los
   `surf->samples` apuntan dentro de él; re-cocinar = rework del atlas de
   lightmaps con luz dinámica). La VIS del renderer **comparte** la de
   colisión vía `CM_GetVisibility()` (sec 21 ya ni se escribe en disco:
   0 KiB en los tres mapas parseados).
3. **Modelos residentes**: contenedores MCMD vía `FS_LoadFileHunk` +
   arrays de parseo (groups/framedir/escalas, `mcmd2.c`) + materiales de
   frames decodificados (slot pools) + MD2/SP2 in-place. Es el grueso de la
   diferencia peak − fichero: base1 ≈ 5900 − ~3600 (brush convertido est.)
   ≈ **2,3 MB**; power2 ≈ 10324 − ~5200 ≈ **5,1 MB** (precache de modelos
   comunes del mapa).
4. **Glow pool PVR**: buffer nombrado en HunkPool (`pvr_glow_pool`,
   16 slots × verts_máx_glow × 16 B; máx teórico 512 KiB, típico 150–300 KiB
   *(est.)*), recreado por registro de modelos; si el create falla, fallback
   a malloc por snapshot.
5. `fatpvs` + `pvs_decompressed`: 8 KiB c/u (`MAX_MAP_LEAFS/8`), recreados
   lazy tras cada clear (`Mem_InvalidateHunkBuffers`).

Regla de oro vigente (del doc de agosto, sigue valiendo): al hunk solo
map-scoped o recreado lazy; load-time-only va a zone y se libera. El scratch
de streaming ya cumple (64 KiB cacheado en zone).

## 4. Global = StaticPool (512 KiB; medido 413, ahora ~445 con `pvr_failed`)

Buffers nombrados bump/persistentes (`Mem_BufferCreate(globals_island,…)` +
`Mem_IslandAlloc` de palette). Lista viva con `mem_buffers static`:

| Buffer | Tamaño (est.) | Origen |
|---|---:|---|
| `model_registry` | ~197 KiB | 512 × `model_t` (~394 B) (`r_model.c:47`) |
| `mod_novis` | 8 KiB | `MAX_MAP_LEAFS/8` (`r_model.c:66`) |
| `audio_mix` (`s_rawsamples`) | 64 KiB | 8192 × samplepair 8 B (`sound.c:1890`) |
| `sfx_registry` | ~42 KiB | 512 × `sfx_t` (84 B) (`sound.c:1897`) |
| `pvr_failed` | 32 KiB | 512×64 (`textures/pvr.c`) — **nuevo tras esta sesión** |
| `cmd_text` + `cmd_defer` | 16 KiB | 2 × `CMD_BUF_SIZE` 8192 (`cmdparser.c:83,90`) |
| `loopbacks` | ~11 KiB | 2 × `loopback_t` (4 × ~1404 B) (`net_dc.c:76`) |
| palette (5 tablas + custom) | ~10–20 KiB | `Mem_IslandAlloc` (`r_palette.c:29`) |
| probes/headers/misc | resto | |
| **Total** | **413 medido (445 esperado ahora)** | slack restante ~67 KiB |

## 5. Cómo obtener los números exactos en vivo (HW)

Los peaks por isla ya los da `mem_peaks`. Corrección sobre una versión
anterior de esta sección: los gauges por tag (`RAM_TAG_*`) **ya no se
publican** (`metrics_ram.c` los retiró; el detalle fino vive en los
comandos de ramcast). Receta en power2, tras jugar un rato:

```
set cl_metrics_mem 1      (el puente RAM solo publica con este cvar)
... esperar unos segundos de gameplay ...
frzreport_save            (o metrics_dump en debug)
mem_dumptag <tag>         (bloques vivos de un tag, p. ej. client/render/temp)
mem_snapshot              (deltas por tag entre mapas)
mem_buffers static | hunk (buffers nombrados con tamaño)
mem_regions               (solo debug: regiones/buffers de ramcast)
mem_stats                 (snapshot ramcast)
```

El volcado de freeze incluye `RAM_Zone_Used/Free`, `RAM_Hunk_Used/Free` y
`RAM_Global_Used/Free` (valores *actuales*, no peaks).

## 6. Observaciones (sin tocar código en esta tanda)

1. **El suelo de Zone en menú (2151 KiB) es el dato a vigilar**: de él, ~1,47 MB
   están censados arriba y ~0,68 MB son Libs/KOS/fragmentación sin atribuir.
   El dump de §5 lo reparte por tag en una sesión.
2. Candidatos estructurales si hiciera falta aire en Zone: `cls_entities`
   (~280 KiB, 1024 slots para partidas SP de ≤1024 edicts reales),
   `r_images` (reserva 768 slots vs pico real de imágenes ~390 medido en
   su día), caché SFX decodificada (variable por mapa).
3. El peak de Zone se juega en el **instante de carga** (decode de texturas +
   buffers de fichero coinciden con el suelo ya alto); en gameplay estable
   el uso corriente es menor — `frzreport` en gameplay parado lo confirmaría.
4. Hunk en power2: 410 KiB de aire sobre 10734; el grueso no es el brush
   (fichero 3,9 MB) sino modelos residentes (~5 MB est.). Ahí manda el
   precache por mapa, no el formato MCB1.
