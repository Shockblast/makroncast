# Desglose del Managed Heap / Zona - Makroncast

> Documento de referencia de la isla de memoria **Managed Heap** (a.k.a. la
> "zone" clásica de Quake II). Complementa `inventario-buffers-makroncast.md`
> (§1.4) y el desglose de StaticPool (ver plan de islas).
> Fecha: 2026-08-22 - Estado: post-reubicación de buffers de StaticPool.

---

## 1. Naturaleza de la isla

| Propiedad | Valor |
|---|---|
| Creación | `Mem_Init(&config)` en `ram_main.c` (`MemConfig.pool_size` / `heap_size`) |
| Tamaño default | **8 MB** (`heap_size=0` → `MEM_MB(8)` en las 3 ramas de `MEM_InitIslands`, `ram_main.c:72-85`) |
| Allocator | malloc/free **real** con tags (NO es bump allocator como las islands) |
| Equivale a | La "zone" de Quake 2 (todo lo que no va a StaticPool ni HunkPool) |
| Umbral de warning | cvar `cl_metrics_heap_budget` = **2.5 MB** (solo warning, no es cap) |
| Métricas | `RAM_Zone_Used/Cap/Free` (metrics_ram.c), `mem_peaks` |

> ⚠️ La tabla de tiers en el comentario de `ram_main.c` quedó corregida: el
> heap default real es **8 MB** en todos los tiers, no 1/4/4 MB.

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
| PC 64-bit, 2 mapas | 2756-2791 KB | |
| 32-bit (DC) | ~2.2-2.5 MB est. | punteros/padding a la mitad |

El pico lo dominan: VBOs permanentes (304 KB) + `r_images` + carga de
texturas (TAG_TEMP) + cinematicas (TAG_CINEMATIC) cuando aplica.

## 5. Hallazgos / oportunidades

1. **Colchón de 8 MB vs pico 3.1 MB (64-bit).** Hay ~5 MB libres. En DC 16 MB
   el hunk está famélico (~3.2 MB); bajar `heap_size` a **4 MB** liberaría
   **+4 MB al hunk** (`ram_main.c`). ⚠️ Requiere medir el pico real en DC con
   config completa (sonido + cinemática + descargas) antes de decidir.
2. **`svs.client_entities` sobredimensionado** (`sv_init.c:524`):
   `maxclients × UPDATE_BACKUP(16) × 64 × sizeof(entity_state_t)` = 84 KB SP /
   336 KB 4 jug. El factor ×1024 por cliente es excesivo para SP (MAX_EDICTS 768).
3. **VBOs GL (304 KB) permanentes en RAM.** En PC correcto (asignados una vez,
   nunca liberados, sin fragmentación). En DC candidatos a **VRAM PVR** (3.5 MB
   usados / 8 MB budget) para liberar RAM.
4. **TAG_LIBS es caja negra**: con `--wrap` no hay caller. En PC usar heaptrack
   para granularidad por librería; en DC se asume.
5. **Pico transitorio de 3 MB** del black buffer (`gfx_gl_pc.c:139`) es solo PC
   y se libera al instante — no afecta DC.
6. **Leaks de shutdown consistentes** (companion de debug): tag 1040=84 KB
   (parse_entities), 1047=96 KB (gl_vtx), 1028=8 KB (buffers del hunk),
   1042=muchos 64 B (strings/cvars). No son fugas reales: el motor no libera
   todo al salir.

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