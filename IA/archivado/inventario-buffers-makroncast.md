# Inventario Completo de Buffers - Makroncast

> Documento de referencia del estado actual del Buffer API de ramcast.
> Fecha: 2026-08-07 - Actualizado al estado post-migración: todos los buffers de
> islands usan **`Mem_BufferCreate` con nombre**. Los arrays grandes que vivían en
> stack fueron migrados a `Mem_BufferCreateDynamic`.

---

## Resumen Ejecutivo

| Categoría | Conteo |
|---|---|
| `Mem_BufferCreate` → `globals_island` | **21** buffers con nombre (permanentes) |
| `Mem_BufferCreate` → `hunk_island` | **4** buffers con nombre (por mapa) |
| `Mem_IslandAlloc` residual (sin nombre) | **8** (probes, paddings, cache FS, palette, hunk) |
| `Mem_BufferCreateDynamic` (heap taggable) | **7** buffers |
| **Managed Heap / Zona** (pool general) | **1 MB** (DC) / **4 MB** (PC) - ver §1.4 |
| `Mem_AllocTagged` / `Mem_CallocTagged` | **33** asignaciones |
| `Z_*` wrappers → managed (`Z_Malloc`/`Z_TagMalloc`/…) | **~61** call sites |
| `--wrap` de libc → `TAG_LIBS` | Todo `malloc/free/calloc/realloc` externo |
| `sizebuf_t` (buffers de red/consola) | **14** instancias distintas |
| `static char[]` >= 256B (BSS) | **27** arrays |
| Stack arrays >= 1024B | **29** arrays (los 4 críticos ya migrados) |
| Grandes buffers dinámicos | **15** (>16KB) |
| **Total memoria estimada en buffers** | **~4-6 MB (DC) / ~15-20 MB (PC)** |

---

## 1. Asignaciones en Islands (`Mem_CreateIsland` + `Mem_BufferCreate`)

### Hunk ahora es dinámico

Desde `6856e0f2`, el tamaño del hunk se calcula como **resto**:
```
hunk_size = total_ram - globals_size - heap_size - 64KB (margin)
```
Ya no son tamaños fijos (5MB/16MB/32MB). El hunk aprovecha toda la RAM sobrante.

Tiers actuales reales (`ram_main.c:57-89`):
| RAM total | StaticPool | Managed Heap (default) | HunkPool |
|---|---|---|---|
| ≤ 16 MB | 1088 KB | 1 MB | **resto** (~10 MB) |
| ≤ 32 MB | 2 MB | 4 MB | **resto** (~24 MB) |
| > 32 MB (PC) | 4 MB | 4 MB | **resto** (~496 MB @512MB) |

> ⚠️ Nota: la tabla fue corregida respecto a la anterior - heap default es **1 MB** (≤16MB) y **4 MB** (resto), no 4/6/12 MB. Ver `ram_main.c:61-78`.

---

### 1.1 `globals_island` - 21 buffers con nombre (permanentes)

| # | Buffer (nombre real) | Archivo | Línea | Tamaño | Propósito |
|---|----------------------|---------|-------|--------|-----------|
| 1 | `cmd_text` | `common/cmdparser.c` | 83 | `CMD_BUF_SIZE` (8192) | Buffer de comandos de consola |
| 2 | `cmd_defer` | `common/cmdparser.c` | 90 | `CMD_BUF_SIZE` (8192) | Comandos diferidos (`wait`) |
| 3 | `cl_lightstyle` | `client/cl_lights.c` | 62 | `MAX_LIGHTSTYLES * sizeof(clightstyle_t)` (~20 KB) | Estilos de luz animados |
| 4 | `cls_parse_entities` | `client/cl_main.c` | 564 | `MAX_PARSE_ENTITIES * sizeof(entity_state_t)` (~96 KB) | Entidades de red del cliente |
| 5 | `r_particles` | `client/cl_view.c` | 621 | `MAX_PARTICLES * sizeof(particle_t)` (~40 KB) | Partículas del renderer |
| 6 | `cls_particles` | `client/cl_particles.c` | 39 | `MAX_PARTICLES * sizeof(cparticle_t)` (~120 KB) | Partículas clásicas |
| 7 | `audio_mix` | `client/sound/sound.c` | 1676 | `MAX_RAW_SAMPLES * sizeof(portable_samplepair_t)` (64 KB) | Buffer de mezcla estéreo |
| 8 | `sfx_registry` | `client/sound/sound.c` | 1680 | `MAX_SFX * sizeof(sfx_t)` (~40 KB) | Registro de efectos de sonido |
| 9 | `fatpvs` | `server/sv_entities.c` | 391 | `MAX_MAP_LEAFS / 8` (8 KB) | PVS "gordo" del servidor |
| 10 | `loopbacks` | `backends/net/net_dc.c` | 73 | `sizeof(loopback_t) * 2` | Interfaces loopback de red |
| 11 | `model_registry` | `backends/video/refresh/r_model.c` | 41 | `MAX_MOD_KNOWN * sizeof(model_t)` (~200 KB) | Registro de modelos (512 slots) |
| 12 | `mod_novis` | `backends/video/refresh/r_model.c` | 50 | `MAX_MAP_LEAFS / 8` (8 KB) | PVS por defecto (sin vis) |
| 13 | `pvs_decompressed` | `backends/video/models/pvs.c` | 20 | `MAX_MAP_LEAFS / 8` (8 KB) | PVS descomprimido |
| 14 | `gl_s_lerped` | `backends/video/gl/gl_mesh.c` | 210 | `MAX_VERTS * sizeof(vec4_t)` (32 KB) | Caché de interpolación de vértices |
| 15 | `gl_vtx` | `backends/video/gl/gl_buffer.c` | 56 | `8192 * 3 * sizeof(GLfloat)` (96 KB) | VBO de vértices |
| 16 | `gl_tex0` | `backends/video/gl/gl_buffer.c` | 62 | `8192 * 2 * sizeof(GLfloat)` (64 KB) | VBO de texcoords 0 |
| 17 | `gl_tex1` | `backends/video/gl/gl_buffer.c` | 68 | `8192 * 2 * sizeof(GLfloat)` (64 KB) | VBO de texcoords 1 |
| 18 | `gl_clr` | `backends/video/gl/gl_buffer.c` | 74 | `8192 * 4 * sizeof(GLubyte)` (32 KB) | VBO de colores |
| 19 | `gl_idx` | `backends/video/gl/gl_buffer.c` | 80 | `8192 * 3 * sizeof(GLushort)` (48 KB) | VBO de índices |
| 20 | `gl_scrap_texels` | `backends/video/gl/gl_scrap.c` | 114 | `MAX_SCRAPS * SCRAP_WIDTH * SCRAP_HEIGHT` (64 KB) | Atlas de texturas 2D |
| 21 | `gl_scrap_alloc` | `backends/video/gl/gl_scrap.c` | 119 | `MAX_SCRAPS * SCRAP_WIDTH * sizeof(int)` (1 KB) | Bitmap de asignación del atlas |

**Memoria total en `globals_island`:** ~1.0 MB (incluyendo GL; en DC GL no se enlaza, ver abajo).

#### Restantes directos en `globals_island` (`Mem_IslandAlloc`)

| Archivo | Línea | Tamaño | Variable | Propósito |
|---------|-------|--------|----------|-----------|
| `ram/ram_main.c` | 118 | `1` | `stat_probe` | Sonda de validación |
| `os/main_pc.c` | 168 | `64` | `test_global` | Sonda de validación (PC) |
| `os/main_dc.c` | 137 | `256` | - (descarte) | Padding índices legacy 1-based |
| `backends/video/refresh/r_palette.c` | 31 | `bytes + 31` | `raw` | Paleta alineada a 32B |

> ⚠️ La reserva `fs_cache` (256 KB) de `main_dc.c` fue **eliminada**: era código
> muerto (puntero local descartado, nadie lo referenciaba). Su remoción permitió
> bajar la StaticPool a 512 KB y entregar el espacio al hunk.

---

### 1.2 `hunk_island` - buffers con nombre (por mapa) + misc

> 📄 Desglose completo y actualizado: [`desglose-hunk-island.md`](./desglose-hunk-island.md).
> ⚠️ Los 4 buffers `sw_*` que listaba esta tabla pertenecían al renderer
> software (removido) — ya no existen. El hunk hoy solo tiene 2 buffers con
> nombre, ambos scratch map-scoped re-creados lazy:

| # | Buffer (nombre real) | Archivo | Línea | Tamaño | Propósito |
|---|----------------------|---------|-------|--------|-----------|
| 1 | `fatpvs` | `server/sv_entities.c` | 400 | `MAX_MAP_LEAFS / 8` (8 KB) | PVS "gordo" del servidor, lazy en `SV_FatPVS` |
| 2 | `pvs_decompressed` | `backends/video/models/pvs.c` | 29 | `MAX_MAP_LEAFS / 8` (8 KB) | PVS descomprimido, lazy en `Mod_DecompressVis` |

**Directos en `hunk_island`:**

| Archivo | Línea | Tamaño | Variable | Propósito |
|---------|-------|--------|----------|-----------|
| `ram/ram_main.c` | 119 | `1` | `hunk_probe` | Sonda de validación |
| `os/main_pc.c` | 167 | `64` | `test_hunk` | Sonda de validación (PC) |
| `os/main_dc.c` | 138 | `256` | - (descarte) | Padding índices legacy |
| `common/memory.c` | 45 | `0` (marcador) | - | `Hunk_Begin_f()` - snapshot bump pointer |
| `common/memory.c` | 53 | `ALIGN_UP(size,32)` | `ptr` | `Hunk_Alloc_f()` - datos de mapa |

> ⚠️ Los scratch de carga MCBSP (`mcb_scratch`/`mcbr_scratch`, ~445-513 K)
> **se movieron a la zona** (`TAG_TEMP`) y se liberan al terminar el load: el
> hunk es bump allocator (sin free individual) y antes quedaban muertos todo
> el mapa (ver `desglose-hunk-island.md` hallazgo #1).

---

### 1.3 `Mem_BufferCreateDynamic` (heap taggable, 7 buffers)

| # | Nombre | Archivo | Línea | Tamaño | Propósito |
|---|--------|---------|-------|--------|-----------|
| 1 | `sv_copyfile` | `server/sv_save.c` | 82 | 65,536 | `CopyFile()` - copia de archivos (ex-stack) |
| 2 | `sv_rec_hdr` | `server/sv_cmd.c` | 607 | 32,768 | Header de demo (ex-stack) |
| 3 | `sv_demo_msg` | `server/sv_entities.c` | 575 | 32,768 | Snapshot de entidades demo (ex-stack) |
| 4 | `adpcm_buf` | `sound/codecs/adpcm_music.c` | 108 | 4,096 | Canal izq ADPCM (ex-stack) |
| 5 | `adpcm_buf_r` | `sound/codecs/adpcm_music.c` | 110 | 4,096 | Canal der ADPCM (ex-stack) |
| 6 | `adpcm_dec` | `sound/codecs/adpcm_music.c` | 112 | `8192*sizeof(int16_t)` (16 KB) | Decoder ADPCM canal L |
| 7 | `adpcm_dec_r` | `sound/codecs/adpcm_music.c` | 114 | `8192*sizeof(int16_t)` (16 KB) | Decoder ADPCM canal R |

> ✅ Fase D (migración de stack críticos a heap) **completada** - los 4 arrays que vivían en stack (65KB CopyFile, 32KB×2 demo, 16KB ADPCM) ya son `Mem_BufferCreateDynamic`.

---

### 1.4 Managed Heap / Zona (pool general, NO es island)

> 📄 Desglose completo y actualizado: [`desglose-managed-heap.md`](./desglose-managed-heap.md).

El managed heap no es una `Mem_CreateIsland`: es el pool de propósito general creado por
`Mem_Init` en `ram_main.c` con `heap_size`. Recibe **todo lo que no se asigna
explícitamente a `globals_island` ni a `hunk_island`**.

| RAM total | Managed Heap (default real) |
|---|---|
| ≤ 16 MB | **8 MB** |
| ≤ 32 MB | **8 MB** |
| > 32 MB (PC) | **8 MB** |

> ⚠️ El default real del código es **8 MB en todos los tiers** (`ram_main.c`,
> `heap_size=0` → `MEM_MB(8)`). La tabla anterior (1/4/4 MB) era stale.

> **Diferencia clave vs islands:** las islands usan bump allocator (nunca se liberan
> individualmente, solo `Mem_ClearIsland`), mientras que el managed heap usa
> malloc/free reales con tags. Es el equivalente del clásico "zone" de Quake 2.

#### Fuentes de entrada al managed heap

| Fuente | Dónde | Tags usados |
|---|---|---|
| `Z_Malloc` / `Z_TagMalloc` / `Z_Realloc` | `memory.h:159-171` → `MEM_CallocTagged` | ~61 call sites |
| `--wrap` de libc (`malloc/free/calloc/realloc`) | `wrappers.c:52,77,88,95` | `TAG_LIBS` |
| `Mem_AllocTagged` / `Mem_CallocTagged` directos | 33 llamadas (sección 2) | variados |
| `Mem_BufferCreateDynamic` | 7 buffers (sección 1.3) | `TAG_TEMP`/`TAG_SOUND` |

#### Contenido por tag (residentes principales)

| Categoría | Tag | Principales residentes |
|---|---|---|
| **Juego** | `TAG_GAME` (→`MK_TAG_GAME`) | `g_edicts` (768×edict_t DC), `game.clients` - el bloque más grande del heap |
| **Nivel** | `TAG_LEVEL` (→`MK_TAG_LEVEL`) | `ent->ai_data`/`move_data`, strings de spawn (se libera con `GAME_FreeTags`, g_main.c:102) |
| **Servidor** | `TAG_CLIENT` | `svs.clients` (maxclients × client_t), `svs.client_entities` (sv_init.c:518-524) |
| **Filesystem** | `TAG_FILESYSTEM` | search paths (`fsSearchPath_t`), `fsPack_t`/`fsPackFile_t` de PAK/PK3 |
| **Renderer soft** | `TAG_FRAMEBUFFER`/`TAG_RENDERER`/`TAG_UI`/`TAG_TEMP` | framebuffer, LUTs, r_images, colormap (sección 2) |
| **Renderer temp** | `TAG_RENDER_TEMP` | screenshot, leaftovis, partículas GL (por frame) |
| **Sonido** | `TAG_SOUND` | `sfxcache_t` por SFX, buffers ADPCM (al_shared.c:60,93) |
| **Cinematic** | `TAG_CINEMATIC` | Huffman RoQ, `vid_buffer_indexed` (gl_draw.c:443), frames (cin.c:152-155) |
| **CVAR** | `TAG_CVAR` | `cvar_guarded_t` |
| **Librerías externas** | `TAG_LIBS` | TODO lo que llame `malloc` (SDL, OpenAL, zlib, miniz, KOS) |

#### Ciclo de vida en el managed heap

| Ciclo | Tags | Liberación |
|---|---|---|
| Por mapa | `TAG_LEVEL` | `GAME_FreeTags` (g_main.c:102-103) |
| Por conexión/sesión | `TAG_GAME`, `TAG_CLIENT` | al salir de partida |
| Permanente | `TAG_CVAR`, `TAG_FILESYSTEM` | toda la sesión |
| Por frame | `TAG_RENDER_TEMP`, `TAG_TEMP` | alloc/free cada frame |

> **Nota:** `metrics_ram.c:50-57` documenta la misma residencia de tags (la "zona") -
> el inventario aquí es el espejo en forma de tabla de esa lista.

---

## 2. Asignaciones en Heap con Tag (`Mem_AllocTagged` / `Mem_CallocTagged`)

Total: **33** llamadas (incluye `TAG_LIBS` en `wrappers.c`).

### 2.1 `TAG_FRAMEBUFFER` - 11 asignaciones (permanentes, soft renderer)

| # | Archivo | Línea | Tamaño | Variable | Propósito |
|---|---------|-------|--------|----------|-----------|
| 1 | `soft/sw_main.c` | 2323 | `height*width*sizeof(pixel_t)` (77KB–307KB) | `swap_buffers` | Doble buffer del framebuffer |
| 2 | `soft/sw_main.c` | 2330 | `(width+CYCLE)*sizeof(int)` (2.3KB) | `sintable` | Tabla de senos |
| 3 | `soft/sw_main.c` | 2331 | `(width+CYCLE)*sizeof(int)` (2.3KB) | `intsintable` | Senos enteros |
| 4 | `soft/sw_main.c` | 2332 | `(width+CYCLE)*sizeof(int)` (2.3KB) | `blanktable` | Tabla de blanks |
| 5 | `soft/sw_main.c` | 2343 | `width*sizeof(edge_t*)` (1.3KB) | `newedges` | Edges activos |
| 6 | `soft/sw_main.c` | 2344 | `width*sizeof(edge_t*)` (1.3KB) | `removeedges` | Edges a eliminar |
| 7 | `soft/sw_main.c` | 2346 | `(height+AMP2*2)*sizeof(byte*)` (1KB) | `warp_rowptr` | Punteros de fila warp |
| 8 | `soft/sw_main.c` | 2347 | `(width+AMP2*2)*sizeof(int)` (1.3KB) | `warp_column` | Índices de columna warp |
| 9 | `soft/sw_main.c` | 2362 | `height*width*sizeof(pixel_t)` (77KB–307KB) | `r_warpbuffer` | Buffer de warp (agua) |
| 10 | `soft/sw_main.c` | 2373 | `width*height*sizeof(zpixel_t)` (307KB–1.2MB) | `d_pzbuffer` | **Z-buffer** - el más grande |
| 11 | `soft/sw_main.c` | 2375 | `sizeof(espan_t)*(height+1)` (3.9KB) | `vid_polygon_spans` | Spans de polígonos |

### 2.2 `TAG_RENDER_TEMP` - 8 asignaciones (por frame, temporal)

| # | Archivo | Línea | Tamaño | Variable | Propósito |
|---|---------|-------|--------|----------|-----------|
| 12 | `video/models/models.c` | 347 | `MAX_MAP_LEAFS*sizeof(int)` (~32KB) | `r_leaftovis` | Mapeo leaf→vis |
| 13 | `video/models/models.c` | 348 | `MAX_MAP_LEAFS*sizeof(int)` (~32KB) | `r_vistoleaf` | Mapeo vis→leaf |
| 14 | `video/refresh/r_misc.c` | 25 | `w*h*3` (dinámico) | `buffer` | Buffer RGB de screenshot |
| 15 | `gl/gl_main.c` | 392 | `3*num_particles*6*sizeof(GLfloat)` | `vtx` | Vértices de partículas (quad) |
| 16 | `gl/gl_main.c` | 393 | `2*num_particles*6*sizeof(GLfloat)` | `tex` | Texcoords de partículas |
| 17 | `gl/gl_main.c` | 394 | `4*num_particles*6*sizeof(GLubyte)` | `clr` | Colores de partículas |
| 18 | `gl/gl_main.c` | 531 | `3*r_newrefdef.num_particles*sizeof(GLfloat)` | `vtx` | Vértices de partículas (punto) |
| 19 | `gl/gl_main.c` | 532 | `4*r_newrefdef.num_particles*sizeof(GLubyte)` | `clr` | Colores de partículas (punto) |

### 2.3 `TAG_RENDERER` - 6 asignaciones (permanentes)

| # | Archivo | Línea | Tamaño | Variable | Propósito |
|---|---------|-------|--------|----------|-----------|
| 20 | `refresh/r_image.c` | 44 | `MAX_RIMAGES*sizeof(image_t)` (~128KB) | `r_images` | Registro de imágenes unificado |
| 21 | `soft/sw_image.c` | 557 | `r_images_size * sizeof(image_t)` (~128KB) | `big_block` | Registro de imágenes (software) |
| 22 | `soft/sw_lut.c` | 84 | `tables_size` (~164KB) | `tables_block` | LUTs R5G5B5/G6 |
| 23 | `soft/sw_lut.c` | 105 | `0x10000` (64KB) | `d_16to8table` | Tabla RGB565→8bit |
| 24 | `soft/sw_lut.c` | 137 | `32768` (32KB) | `d_32768to8table` | Tabla RGB555→8bit |
| 25 | `soft/sw_main.c` | 466 | `colormap_size + MEM_KB(64)` (~82KB) | `vid_colormap` | Colormap + alphamap |

### 2.4 Otros tags - 8 asignaciones

| # | Archivo | Línea | Tag | Propósito |
|---|---------|-------|-----|-----------|
| 26 | `soft/sw_image.c` | 208 | `TAG_UI` | Pixeles de imágenes UI |
| 27 | `soft/sw_image.c` | 426 | `TAG_UI` | Mipmaps de UI |
| 28 | `soft/sw_image.c` | 304 / 345 / 384 | `TAG_TEMP` | Buffers temporales de conversión (3) |
| 29 | `soft/sw_lut.c` | 130 | `TAG_TEMP` | Tabla 16to8 temporal |
| 30 | `cin/cin.c` | 62,152-155 | `TAG_CINEMATIC` / `TAG_SOUND` | Huffman, LUT y buffers de audio RoQ (`Z_TagMalloc`) |
| 31 | `cin/player.c` | 176 / 211 | `TAG_CINEMATIC` | Pixeles/planos de video |
| 32 | `wrappers.c` | 52 / 77 | `TAG_LIBS` | `malloc`/`calloc` externo vía --wrap |
| 33 | `os/main_pc.c` | 166 | `TAG_CVAR` | Sonda de validación |

> Nota: `cin/player.c` usa `Mem_AllocTagged` y `cin/cin.c` usa `Z_TagMalloc` (RoQ), ambos con tag `TAG_CINEMATIC`. Las asignaciones de `TAG_LIBS` son del `--wrap` de libc.

---

## 3. Buffers `sizebuf_t` (Red / Consola)

### 3.1 Globales / Permanentes

| # | Variable | Dónde | Backing | Tamaño | Propósito |
|---|----------|-------|---------|--------|-----------|
| 1 | `net_message` | `netchan.c:91` | `net_message_buffer[MAX_MSGLEN]` (BSS) | **1,400 B** | Paquete de red entrante |
| 2 | `cmd_text` | `cmdparser.c:83` | **Buffer `cmd_text` en `globals_island`** | **8,192 B** | Buffer de comandos de consola |

### 3.2 Por servidor / estáticos

| # | Variable | Dónde | Backing | Tamaño | Propósito |
|---|----------|-------|---------|--------|-----------|
| 3 | `sv.multicast` | `server.h:70` | `multicast_buf[MAX_MSGLEN]` (en struct) | **1,400 B** | Multicast por frame |
| 4 | `svs.demo_multicast` | `server.h:144` | `demo_multicast_buf[MAX_MSGLEN]` (en struct) | **1,400 B** | Demo multicast |

### 3.3 Por conexión

| # | Variable | Dónde | Backing | Tamaño | Propósito |
|---|----------|-------|---------|--------|-----------|
| 5 | `client->netchan.message` | `server.h:116` | `message_buf[MAX_MSGLEN-16]` | **1,384 B** | Mensajes fiables server→cliente |
| 6 | `cls.netchan.message` | `client.h:197` | `message_buf[MAX_MSGLEN-16]` | **1,384 B** | Mensajes fiables cliente→server |
| 7 | `client->datagram` | `server.h:107` | `datagram_buf[MAX_MSGLEN]` | **1,400 B** | Datagrama no fiable |

### 3.4 Stack temporales

| # | Variable | Dónde | Backing | Tamaño | Propósito |
|---|----------|-------|---------|--------|-----------|
| 8 | `send` (OOB) | `netchan.c:100` | `send_buf[1400]` | **1,400 B** | Paquete out-of-band |
| 9 | `send` (transmit) | `netchan.c:194` | `send_buf[1400]` | **1,400 B** | Ensamblaje final |
| 10 | `msg` (datagram) | `sv_send.c:450` | `msg_buf[1400]` | **1,400 B** | Datagrama por cliente |
| 11 | `buf` (cl_input) | `cl_input.c:720` | `data[128]` | **128 B** | Comando de movimiento |
| 12 | `buf` (cl_record) | `cl_main.c:167` | `buf_data[1400]` | **1,400 B** | Header de demo (cliente) |
| 13 | `buf` (sv_recorddemo) | `sv_entities.c:575` | **Dynamic `sv_demo_msg` (buffer)** | **32,768 B** | Snapshot entidades demo ✔ migrado |
| 14 | `buf` (sv_serverrecord) | `sv_cmd.c:607` | **Dynamic `sv_rec_hdr` (buffer)** | **32,768 B** | Header de demo ✔ migrado |

---

## 4. Arrays Estáticos en BSS (>= 256 bytes)

| # | Archivo | Línea | Nombre | Tipo | Tamaño | Propósito |
|---|---------|-------|--------|------|--------|-----------|
| 1 | `soft/sw_alias.c` | 45 | `r_lightcache` | `lightcache_t [NUMVERTEXNORMALS]` | **1,944 B** | Caché de iluminación alias |
| 2 | `gl/gl_light.c` | 31 | `s_blocklights` | `float [34*34*3]` | **13,872 B** | Acumulador de lightmaps |
| 3 | `gl/gl_light.c` | 33 | `minlight` | `byte [256]` | **256 B** | Luz ambiente mínima |
| 4 | `gl/gl_image.c` | 86 | `intensitytable` | `byte [256]` | **256 B** | Intensidad/dimming |
| 5 | `cin/cin.c` | 11 | `numhnodes1` | `int [256]` | **1,024 B** | Huffman RoQ |
| 6 | `cin/cin.c` | 12 | `h_count` | `int [512]` | **2,048 B** | Frecuencias Huffman |
| 7 | `cin/cin.c` | 16 | `heap` | `int [512]` | **2,048 B** | Heap Huffman |
| 8 | `refresh/r_warp.c` | 14 | `r_turbsin` | `float [WARP_CYCLE]` | **1,024 B** | Seno warp de agua |
| 9 | `gl/gl_mesh.c` | 32 | `r_avertexnormals` | `float [NUMVERTEXNORMALS][3]` | **1,944 B** | Normales de vértices alias |
| 10 | `gl/gl_mesh.c` | 37 | `r_avertexnormal_dots` | `float [SHADEDOT_QUANT][256]` | **~16 KB** | Dot products precalculados |
| 11 | `AL/al_pc.c` | 285 | `ReverbPresetsNames` | `char [][32]` | **~960 B** | Nombres de presets reverb |
| 12 | `common/crc.c` | 68 | `chktbl` | `byte [1024]` | **1,024 B** | Tabla CRC (solo lectura) |
| 13 | `common/cmdparser.c` | 62 | `cmd_args` | `char [2048]` | **2,048 B** | Argumentos parseados |
| 14 | `common/cmdparser.c` | 547 | `expanded` | `char [2048]` | **2,048 B** | Expansión de variables |
| 15 | `common/shared/shared.c` | 987 | `string` | `char [1024]` | **1,024 B** | String temporal |
| 16 | `common/movemsg.c` | 1103 | `string` | `char [2048]` | **2,048 B** | Mensajes de movimiento |
| 17 | `common/movemsg.c` | 1130 | `string` | `char [2048]` | **2,048 B** | Segundo buffer de mensajes |
| 18 | `common/cvar.c` | 735 | `info` | `char [512]` | **512 B** | Info string del servidor |
| 19 | `common/netchan.c` | 120 | `string` | `char [1396]` | **1,396 B** | String de netchan |
| 20 | `common/clientserver.c` | 249 | `msg` | `char [MAXPRINTMSG]` | **~2 KB** | Mensaje de print |
| 21 | `server/sv_main.c` | 95 | `status` | `char [1384]` | **1,384 B** | Status de jugador |
| 22 | `system/sys_dc.c` | 73 | `buffer` | `char [2048]` | **2,048 B** | Formateo de errores |
| 23 | `system/sys_pc.c` | 192 | `text` | `char [256]` | **256 B** | Texto de error |
| 24 | `system/sys_main.c` | 40 | `string` | `char [1024]` | **1,024 B** | String de error del sistema |
| 25 | `client/menu/ui_script.c` | 11 | `buf` | `char [1024]` | **1,024 B** | Parseo de scripts de menú |
| 26 | `client/cl_screen.c` | 157 | `scr_centerstring` | `char [1024]` | **1,024 B** | Center-print |
| 27 | `client/cl_keyboard.c` | 56 | `key_lines` | `char [32][1024]` | **32,768 B** | Historial de consola |

---

## 5. Arrays en Stack >= 1024 bytes (⚠️ riesgo en Dreamcast)

### 5.1 Críticos (>8KB) - ⚠️ YA MIGRADOS a `Mem_BufferCreateDynamic`

| Antes | Ahora | Estado |
|-------|-------|--------|
| `sv_save.c CopyFile()` 65,536 B stack | `sv_copyfile` buffer dynamic | ✅ |
| `sv_entities.c SV_RecordDemoMessage()` 32,768 B | `sv_demo_msg` buffer dynamic | ✅ |
| `sv_cmd.c SV_ServerRecord_f()` 32,768 B | `sv_rec_hdr` buffer dynamic | ✅ |
| `adpcm_music.c dec` 16,384 B | `adpcm_dec/_r` dynamic | ✅ |

> No quedan arrays de >8 KB en stack.

### 5.2 Altos (4KB–8KB)

| # | Archivo | Línea | Variable | Tamaño | Contexto |
|---|---------|-------|----------|--------|----------|
| 1 | `video/soft/sw_image.c` | 617 | `buffer` | **4,096 B** | Carga de imágenes |
| 2 | `video/gl/gl_surf.c` | 439 | `temp` | messy **4,624 B** | Lightmap dinámico temporal |
| 3 | `common/collision.c` | 1067 | `leafs` | **4,096 B** | Point-in-leaf testing |

### 5.3 Moderados (1KB–4KB)

| # | Archivo | Variable | Tamaño | Contexto |
|---|---------|----------|--------|----------|
| 4–29 | `sv_send.c` (4x), `sv_conless.c`, `sv_game.c` (4x), `cl_console.c` (2x), `cl_network.c` (2x), `cl_inventory.c` (2x), `cl_keyboard.c` (2x), `game/g_main.c` (2x), `game/g_cmds.c` (3x), `game/player/hud.c` (2x), `common/cmdparser.c` (2x), `cl_screen.c` | `char [1024-2048]` | 1–2 KB | Strings temporales varios |

---

## 6. TOP 15 Buffers Más Grandes

| Rank | Buffer | Tamaño aprox (PC 640×480) | Tipo | Isla/Tag | Migrable |
|------|--------|---------------------|------|----------|----------|
| **1** | `d_pzbuffer` (Z-buffer) | **1,228,800 B** | Dinámico | `TAG_FRAMEBUFFER` (heap) | ✅ Alta prioridad |
| **2** | `lightmap_buffer[]` (GL) | Hasta **8,388,608 B** | Dinámico | Heap | ✅ Alta prioridad |
| **3** | `g_edicts` | **~1,000,000 B** | Dinámico | `TAG_GAME` | ✅ Media |
| **4** | `sw_surface_cache` | **~1,000,000 B** | Hunk named | `hunk_island` | ✅ Ya en island |
| **5** | `r_warpbuffer` | **307,200 B** | Tagged | `TAG_FRAMEBUFFER` | ✅ |
| **6** | `vid_buffer` | **307,200 B** | Global | `TAG_FRAMEBUFFER` | ✅ |
| **7** | `swap_buffers` | **307,200 B** | Tagged | `TAG_FRAMEBUFFER` | ✅ |
| **8** | `gl_buf.vtx` | **262,144 B** (GL) | Named | `globals_island` | ✅ Ya en island |
| **9** | `edge_basespans` | **~327,680 B** | Hunk | `hunk_island` | ✅ |
| **10** | `vid_buffer_indexed` (GL) | **262,144 B** | Dinámico | `TAG_CINEMATIC` | ✅ |
| **11** | `vid_colormap_pre_*` (3 LUTs) | **245,760 B** | Tagged | `TAG_RENDERER` | ✅ |
| **12** | `r_edges` | **~200–400 KB** | Hunk | `hunk_island` | ✅ |
| **13** | `lsurfs` | **~100–300 KB** | Hunk | `hunk_island` | ✅ |
| **14** | `vid_colormap_combined` | **163,840 B** | Tagged | `TAG_RENDERER` | ✅ |
| **15** | `model_registry` | **~200 KB** | Named | `globals_island` | ✅ (persiste vid_restart) |
| **16** | `cls_particles` | **~120 KB** | Named | `globals_island` | ✅ |
| **17** | `cls_parse_entities` | **~96 KB** | Named | `globals_island` | ✅ |
| **18** | `gl_s_lerped` / `gl_tex0` | **32–64 KB** | Named | `globals_island` | ✅ |
| **19** | `sw_lut tables_block` | **~164 KB** | Tagged | `TAG_RENDERER` | ✅ |
| **20** | `sv_copyfile` | **65,536 B** | Dynamic | heap `TAG_TEMP` | ✅ migrado |

---

## 7. Clasificación por Ciclo de Vida

### Permanentes (alloc una vez, viven todo el runtime)
- `globals_island` (21 named buffers)
- `TAG_FRAMEBUFFER` (11, soft renderer)
- `TAG_RENDERER` (6)
- `TAG_UI` (2)
- `TAG_GAME` (`g_edicts`)
- BSS arrays (27 items)
- `net_message`, `cmd_text` (buffer), `key_lines`

### Por mapa (viven durante un nivel, se liberan en cambio de mapa)
- `hunk_island` (4 named buffers + `Hunk_Alloc_f`)
- `TAG_LEVEL`

### Por conexión
- `client->netchan.message`, `client->datagram`
- `cls.netchan.message`

### Por frame (alloc/free cada frame)
- `TAG_RENDER_TEMP` (8)
- `TAG_TEMP` (4, soft)
- Stack `sizebuf_t`: `msg` (sv_send), `buf` (cl_input)
- `sv.multicast`, `svs.demo_multicast` (se limpian, no se liberan)

### Ephemeral stack
- Stack `sizebuf_t`: `send` OOB, `send` transmit
- Stack arrays >= 1KB (29 items)

---

## 8. Estado de la Migración al Buffer API (post-migración)

| Fase | Descripción | Estado |
|------|-------------|--------|
| **A** | Wrappers Buffer API en `hal_ram.h` + `ram_pc.c`/`ram_dc.c` | ✅ Implementado (`MEM_BufferCreate/Data/Find/Destroy/...`) |
| **B** | `globals_island` → buffers con nombre | ✅ Hecho: 21 buffers nombrados |
| **C** | `TAG_FRAMEBUFFER` → buffers con nombre | ⏳ Abierto (siguen como `Mem_AllocTagged`) |
| **D** | Stack arrays grandes → `Mem_BufferCreateDynamic` | ✅ Hecho: 7 dynamic buffers (`sv_copyfile`, `sv_rec_hdr`, `sv_demo_msg`, `adpcm_*`) |
| **E** | `sizebuf_t` → buffers con nombre | ⏳ Pendiente (la red sigue con `sizebuf_t` clásico) |

### Hallazgos de la revisión

1. **La migración principal ya ocurrió.** Todos los buffers de islands usan `Mem_BufferCreate` con nombre - no quedan `Mem_IslandAlloc` funcionales salvo probes/paddings/palette (8).
2. **Los 4 arrays críticos de stack desaparecieron**: `CopyFile` (65 KB), `SV_RecordTestMessage` (32 KB), `SV_ServerRecord_f` (32 KB) y `adcm_S` se movieron a `Mem_BufferCreateDynamic`.
3. **`model_registry` debe permanecer en `globals_island`**: sobrevive el `vid_restart` a propósito (ver `r_model.c:28-35` - re-inicializarlo provoca re-parse del BSP y fuga de la copia anterior).
4. **`mod_novis` NO se mueve al hunk (decisión firme, documentada en `r_model.c`):** `mod_novis` se crea dentro del bloque one-shot de `Mod_Init()` (guard `mod_inited`, solo llamado desde `R_Init`/gl_main.c), y el hunk se limpia en cada mapa (`Mem_ClearIsland`). Si viviera en el hunk, el primer cambio de mapa lo borraría y `Mod_Init` nunca lo recrearía -> `Mod_ClusterPVS` (r_model.c:288) devolvería un puntero a memoria reclamada. Moverlo requeriría invalidar el handle en cada clear Y recrearlo en el punto de uso, para ahorrar solo 8 KB: no vale la pena.

5. **Caso B ajustado tras crash en el 3er mapa (lección aprendida):** en la primera iteración del plan, `cls_parse_entities`, `r_particles` y `cls_particles` se movieron a `hunk_island`, pero eso provocó un **SIGSEGV en `AL_AddLoopSounds` (al_pc.c:783) al tercer cambio de mapa**: durante una transición en vivo, `cls.state` sigue `ca_active`, `S_BuildSoundList` lee `cl_parse_entities` con el puntero stale (memoria del hunk reclamada y reescrita por el mapa nuevo) -> índices de sonido basura -> `cl.sound_precache[basura]` fuera de rango. **Los buffers de estado del cliente consumidos por frame NO pueden vivir en el hunk** (se limpia por mapa). Decisión final:
   - **Managed heap** (`Mem_BufferCreateDynamic`, persistente): `cls_parse_entities`, `r_particles`, `cls_particles`, `cl_lightstyle` + todo el grupo renderer (`gl_vtx/tex0/tex1/clr/idx`, `gl_s_lerped`, `gl_scrap_*`).
   - **`hunk_island`** (scratch, re-creación lazy en el punto de uso): solo `fatpvs` y `pvs_decompressed`, con `Mem_InvalidateHunkBuffers()` en los 3 sitios de `Mem_ClearIsland(hunk_island)` (sv_main.c:768, collision.c:3037/3055).
   - **StaticPool**: `model_registry`, `mod_novis`, `cmd_text/defer`, `audio_mix`, `sfx_registry`, `loopbacks`, palette (~397 KB reales en 32-bit, ~581 KB en 64-bit). La reserva muerta `fs_cache` (256 KB) se eliminó. Tier: **512 KB (32-bit) / 1 MB (64-bit)**.