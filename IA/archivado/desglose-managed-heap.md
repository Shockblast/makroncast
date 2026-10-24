# Desglose del Managed Heap / Zona - Makroncast

> Documento de referencia de la isla de memoria **Managed Heap** (a.k.a. la
> "zone" clásica de Quake II). Complementa `inventario-buffers-makroncast.md`
> (§1.4), `desglose-hunk-island.md` y el desglose de StaticPool (ver plan de
> islas).
> Fecha: 2026-08-22 - Estado: post-reubicación de buffers de StaticPool.

---

## 1. Naturaleza de la isla

| Propiedad | Valor |
|---|---|
| Creación | `Mem_Init(&config)` en `ram_main.c` (`MemConfig.pool_size` / `heap_size`) |
| Tamaño default | **4 MB** en tier ≤16 MB, **8 MB** en el resto (`ram_main.c`) |
| Allocator | malloc/free **real** con tags (NO es bump allocator como las islands) |
| Equivale a | La "zone" de Quake 2 (todo lo que no va a StaticPool ni HunkPool) |
| Umbral de warning | cvar `cl_metrics_heap_budget` = **2.5 MB** (solo warning, no es cap) |
| Métricas | `RAM_Zone_Used/Cap/Free` (metrics_ram.c), `mem_peaks` |

> ⚠️ La tabla de tiers en el comentario de `ram_main.c` quedó corregida: el
> heap default real es **4 MB (≤16 MB) / 8 MB (resto)**, no 1/4/4 MB. El tier
> de 16 MB se bajó a 4 MB para que los mapas quepan en el hunk (ver sección 5).

## 2. Flujos de entrada al heap

| Fuente | Tag resultante | Dónde |
|---|---|---|
| `--wrap malloc/calloc/realloc` | `TAG_LIBS` (1039) | `wrappers.c:52,77,88` — SDL2, OpenAL, zlib, miniz, stb_vorbis |
| `Z_Malloc` / `Z_Calloc` | `TAG_VAR` (1042) | `memory.h:171-188` — cadenas, cmdparser, fs temporales |
| `Z_TagMalloc` / `Z_TagCalloc` | tag específico | `memory.h:174-178` |
| `Mem_AllocTagged` / `Mem_CallocTagged` directos | varios | ~14 call sites (sección 6) |
| `Mem_BufferCreateDynamic` | su tag | **21 buffers** (sección 6) |

## 3. Residencia por tag

Tags = `RAM_TAG_USER_BASE (1025) + offset` (memory.h). Tamaños orientativos
**32-bit** (SH-4 / DC).

### 3.1 Permanentes (vida de sesión, no se liberan hasta shutdown)

| Tag (nº) | Contenido | Tamaño aprox |
|---|---|---|
| TAG_RENDERER (1047) | `r_images[1024]` (~150 KB, r_image.c:44) + **VBOs GL 304 KB** (gl_vtx 96 / tex0 64 / tex1 64 / clr 32 / idx 48, gl_buffer.c) + `s_lerped` 32 K + scrap 65 K + `r_flares` (MAX_FLARES 1024) + `r_blob_shadows` | **~600-750 KB** |
| TAG_CLIENT (1040) | `cls_parse_entities` 84 K + `r_particles` 40 K + `cls_particles` 120 K + `cl_lightstyle` 68 K (movidos del StaticPool) + `svs.clients` (~12-48 K) + **`svs.client_entities` 84 K SP / 336 K 4 jug** (sv_init.c:518,524) | **~450-600 KB (SP)** |
| TAG_GAME (1043) | `g_edicts` **768×~232 B ≈ 178 KB (DC)** / 1024×232 ≈ 237 KB (PC) + `game.clients` (~2 K) | **~180-240 KB** |
| TAG_SOUND (1036) | sfxcache por SFX (`al_shared.c:93`) + decode buffers (`al_shared.c:60`) + adpcm (4×16 K) | ~100-300 KB |
| TAG_UI (1026) | imágenes de menú | ~50-150 KB |
| TAG_CVAR (1038) | ~200 cvars × ~40 B | ~8-16 KB |
| TAG_FILESYSTEM (1030) | search paths + pak/pk3 metadata (`fs_api.c`, `pak.c`, `pk3.c`) | ~10-50 KB |
| TAG_LIBS (1039) | librerías vía `--wrap` | variable ~100-500 KB |
| TAG_SYSTEM (1046) | misc OS | pequeño |

### 3.2 Por mapa (se libera con `GAME_FreeTags`, g_main.c)

| Tag (nº) | Contenido | Tamaño aprox |
|---|---|---|
| TAG_LEVEL (1044) | `ent->ai_data` + `move_data` por entidad (`g_utils.c:546,553`) + strings de spawn (`g_utils.c:493`, `g_spawn.c:106`) | ~50-200 KB |

### 3.3 Transitorios (pico)

| Tag (nº) | Contenido | Tamaño aprox |
|---|---|---|
| TAG_RENDER_TEMP (1033) | partículas GL por frame (`gl_main.c:469-471,608-609`) + `r_leaftovis`/`r_vistoleaf` 64 K (`models.c:400-401`) + screenshot `w×h×3` (r_misc.c:25) | ~50-200 KB |
| TAG_TEMP (1041) | conversión de texturas (`gl_image.c:956-1414`, hasta 512 K + 128 K temporales) | **pico ~0.5-1 MB** durante loads |
| TAG_CINEMATIC (1035) | RoQ: hnodes 256 K + huff_lut 128 K + comp_buf 128 K + snd_buf 48 K + frames (`cin.c:152-155`, `roq_pc.c:189-190`) | **pico ~600 KB** |
| TAG_FRAMEBUFFER (1032) | (soft renderer removido — prácticamente vacío) | ~0 |

## 4. Picos medidos

| Config | Peak Zone | Nota |
|---|---|---|
| PC 64-bit, 3 mapas (base1→base2→base3) | **3078 KB / 8192 KB** | `mem_peaks` |
| PC 32-bit, 16 MB pool, heap 4 MB, base2 | **2682 KB / 4096 KB** | config DC-like |
| PC 32-bit, 16 MB pool, heap 4 MB, power1 | **2627 KB / 4096 KB** | power1 = más pesado que cabe en 16 MB |
| PC 32-bit, 32 MB pool, power2 | **3337 KB / 8192 KB** | power2 (pico de zona más alto) |

El pico lo dominan: VBOs permanentes (304 KB) + `r_images` + carga de
texturas (TAG_TEMP) + cinematicas (TAG_CINEMATIC) cuando aplica.

## 5. Hallazgos / oportunidades

1. **Heap del tier 16 MB bajado de 8 → 4 MB** (RESUELTO, `ram_main.c`): con 8 MB
   de heap el hunk quedaba en 7 MB y `Hunk_Alloc` fallaba al cargar base1. Con
   4 MB el hunk sube a ~11.4 MB (margen 64 KB). Validado en 32-bit con pool de
   16 MB: base1 8.1 MB / base2 9.6 / base3 10.5 / **power1 11.25 MB** (205 KB
   libres). La zona (pico ~2.7 MB) cabe holgada en 4 MB.
2. **power2 AHORA cabe en 16 MB** (RESUELTO con el MD2 in-place, ver
   `desglose-hunk-island.md`): antes necesitaba ~14 MB de hunk (`Peak Hunk
   14007 KB`) por el doble almacenamiento de modelos. Tras el parseo in-place
   baja a **11081 KB / 11712 KB** (~631 KB de holgura) y juega en el tier de
   16 MB. Su pico de zona es el más alto medido (3261/4096 KB, ~79%).
3. **Hunk dimensionado por pool auditado** (RESUELTO): `hunk_size` ya no usa
   `total_ram - globals - heap - 4 MB` (margen nominal que no servía), sino
   `ramcast_pool_total - globals - heap - 64 KB`. Esto garantiza que las islas
   nunca hagan overcommit del pool real y arregla el crash de DC donde
   `Mem_CreateIsland("HunkPool")` devolvía NULL.
4. **StaticPool bajada a 512 KB (32-bit) / 1 MB (64-bit)** (RESUELTO): su
   residencia real es ~397 KB / ~581 KB. Se eliminó la reserva muerta de
   `fs_cache` (256 KB, nunca referenciada) en `main_dc.c`. En el tier de 16 MB
   el hunk sube de 11.44 a **11.71 MB** → power1 pasa a ~460 KB de holgura.
5. **`MAX_RIMAGES` 1024 → 512** (RESUELTO): el pico medido real de imágenes es
   **389 (power2) / 375 (bench_entities)** en 32-bit. La reserva de 1024 slots
   de `image_t` (164 B c/u en 32-bit) sobredimensionaba ~85-100 KB de la zona.
   Con 512 quedan ~120 slots de holgura. Se eliminó el `#define` duplicado en
   `r_image.c` (redundante con `r_shared.h`). Ahorro medido: **~82 KB de zona
   por mapa** (power2 3261→3179, base2 2642→2560). Todos los mapas cargan
   texturas sin `MAX_RIMAGES exceeded`.
6. **`svs.client_entities` sobredimensionado** (`sv_init.c:524`):
   `maxclients × UPDATE_BACKUP(16) × 64 × sizeof(entity_state_t)` = 84 KB SP /
   336 KB 4 jug. El factor ×1024 por cliente es excesivo para SP (MAX_EDICTS 768).
7. **VBOs GL (304 KB) permanentes en RAM.** En PC correcto (asignados una vez,
   nunca liberados, sin fragmentación). En DC candidatos a **VRAM PVR** (3.5 MB
   usados / 8 MB budget) para liberar RAM.
7. **TAG_LIBS es caja negra**: con `--wrap` no hay caller. En PC usar heaptrack
   para granularidad por librería; en DC se asume.
8. **Pico transitorio de 3 MB** del black buffer (`gfx_gl_pc.c:139`) es solo PC
   y se libera al instante — no afecta DC.
9. **Leaks de shutdown consistentes** (companion de debug): tag 1040=84 KB
   (parse_entities), 1047=96 KB (gl_vtx), 1028=8 KB (buffers del hunk),
   1042=muchos 64 B (strings/cvars). No son fugas reales: el motor no libera
   todo al salir.
10. **Cinemática tras power2 (medido + mitigado)**: el footprint RoQ es
    ~2.2 MB de zona (3 frames player 461 K + 2 frames decoder stride-POT
    512 K + codebook/vid_buffer), no solo "3 frames <1 MB". power2 + cinemática
    pico = **3501/4096 K** (85.5%, ~595 K de holgura). **Mitigación A1+B1:**
    - **A1** `roq_stride`/`roq_tex_h` exactos (roq_pc.c:187-188): los frames
      internos del decoder eran POT-padded (512×256) aunque el display usa los
      buffers compactos del player (320×240) → **-205 KB**.
    - **B1** `GAME_FreeTags(TAG_LEVEL)` al entrar en cinemática
      (sv_init.c, path `serverstate != ss_game`): el nivel viejo no se liberaba
      hasta el `SpawnEntities` del mapa siguiente → se libera antes (~50-200 K).
    - Resultado: **3289/4096 K (~807 K de holgura)**. La cinemática no toca el
      hunk (0 K solo; power2 queda residente durante la reproducción porque
      `CM_LoadMap("")` retorna antes de `Mem_ClearIsland` — comportamiento
      correcto, el hunk se limpia al cargar el mapa real).

## 6. Referencias de call-sites por tag

### `Mem_AllocTagged` / `Mem_CallocTagged` directos
- TAG_RENDER_TEMP: `models.c:400-401`, `gl_main.c:469-471,608-609`, `r_misc.c:25`
- TAG_CINEMATIC: `player.c:176,211`
- TAG_RENDERER: `r_image.c:44`

### `Z_TagMalloc` principales
- TAG_CVAR: `cvar.c:242,255`
- TAG_CINEMATIC: `cin.c:62,152-155`, `roq_pc.c:189-190`, `gl_draw.c:453,483`
- TAG_SOUND: `al_shared.c:60,93`, `adpcm_music.c:62`, `cin.c:155`
- TAG_CLIENT: `sv_init.c:518,524`
- TAG_FILESYSTEM: `pak.c:53,73`, `pk3.c:41,63`, `fs_api.c:1714,1776,1847,1915,2142`
- TAG_GAME / TAG_LEVEL: vía `GAME_TagMalloc` (`sv_game.c:421`) — `savegame.c:338,345`, `g_utils.c:493,546,553`, `g_spawn.c:106`
- TAG_RENDERER: `r_flare.c:11`, `gfx_gl_pc.c:139` (black 3 MB temporal)
- TAG_RENDER_TEMP: `gl_image.c:712,714`
- TAG_TEMP: `dds.c:289`, `gl_image.c:956,999,1091,1131,1187,1414`

### `Mem_BufferCreateDynamic` (21 buffers)
- TAG_TEMP: `sv_entities.c:584` (sv_demo_msg 32 K), `sv_save.c:82` (sv_copyfile 64 K), `sv_cmd.c:607` (sv_rec_hdr 32 K)
- TAG_CLIENT: `cl_main.c:64` (cls_parse_entities 84 K), `cl_view.c:55` (r_particles 40 K), `cl_particles.c:45` (cls_particles 120 K), `cl_lights.c:62` (cl_lightstyle 68 K)
- TAG_RENDERER: `gl_buffer.c:58-82` (vtx/tex0/tex1/clr/idx), `gl_mesh.c:210` (s_lerped), `gl_scrap.c:114,120` (scrap_texels/alloc), `r_shadows.c:52` (r_blob_shadows)
- TAG_SOUND: `adpcm_music.c:108,110,112,114`