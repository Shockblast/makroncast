# Inventario Completo de Buffers — Makroncast

> Documento generado automáticamente. Sirve como referencia para migración al Buffer API de ramcast.
> Fecha: 2026-07-30 — Actualizado tras `6856e0f2` (hunk dinámico) y `6c36e7af` (weak stubs).

---

## Resumen Ejecutivo

| Categoría | Conteo |
|---|---|
| `Mem_IslandAlloc` (islands) | **28** asignaciones |
| `Mem_AllocTagged` (heap con tag) | **30** asignaciones |
| `sizebuf_t` (buffers de red/consola) | **14** instancias distintas |
| `static char[]` >= 256B (BSS) | **27** arrays |
| Stack arrays >= 1024B | **33** arrays |
| Grandes buffers dinámicos | **15** (>16KB) |
| **Total memoria estimada en buffers** | **~4-6 MB (DC) / ~15-20 MB (PC)** |

---

## 1. Asignaciones en Islands (`Mem_IslandAlloc`)

### ⚠️ Cambio reciente: Hunk ahora es dinámico

Desde `6856e0f2`, el tamaño del hunk se calcula como **resto**:
```
hunk_size = total_ram - globals_size - heap_size - 64KB (margin)
```
Ya no son tamaños fijos (5MB/16MB/32MB). Esto significa que el hunk aprovecha toda la RAM sobrante, importante si se migran buffers a `hunk_island` con nombre.

Tiers actuales reales (`ram_main.c:57-85`):
| RAM total | StaticPool | Managed Heap (default) | HunkPool |
|---|---|---|---|
| ≤ 16 MB | 1088 KB | 4 MB | **resto** (~10 MB) |
| ≤ 32 MB | 2 MB | 6 MB | **resto** (~24 MB) |
| > 32 MB (PC) | 4 MB | 12 MB | **resto** (~496 MB @512MB) |

---

### 1.1 `globals_island` (23 asignaciones — permanentes)

| # | Archivo | Línea | Tamaño | Variable | Propósito |
|---|---------|-------|--------|----------|-----------|
| 1 | `ram/ram_main.c` | 114 | `1` (probe) | `stat_probe` | Sonda de validación |
| 2 | `os/main_pc.c` | 168 | `64` (probe) | `test_global` | Sonda de validación (PC) |
| 3 | `os/main_dc.c` | 137 | `256` (padding) | — (descarte) | Padding para índices legacy 1-based |
| 4 | `os/main_dc.c` | 141 | `MEM_KB(256)` | `fs_cache` | Caché del sistema de archivos |
| 5 | `common/cmdparser.c` | 81 | `CMD_BUF_SIZE` (8192) | `cmd_text.data` | Buffer de comandos de consola |
| 6 | `common/cmdparser.c` | 87 | `CMD_BUF_SIZE` (8192) | `defer_text_buf` | Buffer de comandos diferidos (`wait`) |
| 7 | `client/cl_main.c` | 529 | `MAX_PARSE_ENTITIES * sizeof(entity_state_t)` | `cl_parse_entities` | Buffer de entidades de red (cliente) |
| 8 | `client/cl_lights.c` | 61 | `MAX_LIGHTSTYLES * sizeof(clightstyle_t)` | `cl_lightstyle` | Estilos de luz animados |
| 9 | `client/cl_view.c` | 619 | `MAX_PARTICLES * sizeof(particle_t)` | `r_particles` | Partículas del cliente |
| 10 | `client/cl_particles.c` | 38 | `cl_numparticles * sizeof(cparticle_t)` | `particles` | Partículas clásicas |
| 11 | `client/sound/sound.c` | 1671 | `MAX_RAW_SAMPLES * sizeof(portable_samplepair_t)` | `s_rawsamples` | Buffer de mezcla estéreo |
| 12 | `client/sound/sound.c` | 1677 | `MAX_SFX * sizeof(sfx_t)` | `known_sfx` | Registro de efectos de sonido |
| 13 | `server/sv_entities.c` | 389 | `MAX_MAP_LEAFS / 8` | `fatpvs` | PVS "gordo" del servidor |
| 14 | `backends/net/net_dc.c` | 72 | `sizeof(loopback_t) * 2` | `loopbacks` | Interfaces loopback de red |
| 15 | `backends/video/refresh/r_model.c` | 26 | `MAX_MOD_KNOWN * sizeof(model_t)` | `mod_known` | Registro de modelos |
| 16 | `backends/video/refresh/r_model.c` | 34 | `MAX_MAP_LEAFS / 8` | `mod_novis` | PVS por defecto (sin vis) |
| 17 | `backends/video/refresh/r_palette.c` | 31 | `bytes + 31` (dinámico) | `raw` | Bloque de paleta alineado a 32B |
| 18 | `backends/video/models/pvs.c` | 19 | `MAX_MAP_LEAFS / 8` | `decompressed` | PVS descomprimido |
| 19 | `backends/video/gl1/gl1_scrap.c` | 112 | `MAX_SCRAPS * SCRAP_WIDTH * SCRAP_HEIGHT` | `scrap_texels` | Atlas de texturas 2D (GL) |
| 20 | `backends/video/gl1/gl1_scrap.c` | 116 | `MAX_SCRAPS * SCRAP_WIDTH * sizeof(int)` | `scrap_allocated` | Bitmap de asignación del atlas |
| 21 | `backends/video/gl1/gl1_buffer.c` | 51-67 | ~200KB total (5 buffers) | `gl_buf.vtx/tex[0]/tex[1]/clr/idx` | VBO dinámico de GL1 |
| 22 | `backends/video/gl1/gl1_mesh.c` | 149 | `MAX_VERTS * sizeof(vec4_t)` | `s_lerped` | Caché de interpolación de vértices |

### 1.2 `hunk_island` (8 asignaciones — por mapa)

| # | Archivo | Línea | Tamaño | Variable | Propósito |
|---|---------|-------|--------|----------|-----------|
| 23 | `ram/ram_main.c` | 115 | `1` (probe) | `hunk_probe` | Sonda de validación |
| 24 | `os/main_pc.c` | 167 | `64` (probe) | `test_hunk` | Sonda de validación (PC) |
| 25 | `os/main_dc.c` | 138 | `256` (padding) | — (descarte) | Padding para índices legacy |
| 26 | `common/memory.c` | 45 | `0` (marcador) | — | `Hunk_Begin_f()` — snapshot del bump pointer |
| 27 | `common/memory.c` | 53 | `ALIGN_UP(size, 32)` (dinámico) | `ptr` | `Hunk_Alloc_f()` — datos de mapa |
| 28 | `backends/video/soft/sw_bsp.c` | 567 | `sizeof(mvertex_t) * MAX_BMODEL_VERTS` | `bverts` | Vértices de colisión BSP |
| 29 | `backends/video/soft/sw_bsp.c` | 568 | `sizeof(bedge_t) * MAX_BMODEL_EDGES` | `bedges` | Aristas de colisión BSP |
| 30 | `backends/video/soft/sw_edge.c` | 1164 | `sizeof(surf_t *) * MAX_SURFACES` | `sorted_surfaces` | Superficies ordenadas (edge rasterizer) |
| 31 | `backends/video/soft/sw_surf.c` | 342 | `size + 64` (512KB+) | `sc_base_unaligned` | Surface cache del renderer software |

---

## 2. Asignaciones en Heap con Tag (`Mem_AllocTagged`)

### 2.1 `TAG_FRAMEBUFFER` — 11 asignaciones (permanentes, soft renderer)

| # | Archivo | Tamaño | Variable | Propósito |
|---|---------|--------|----------|-----------|
| 1 | `soft/sw_main.c:2313` | `height * width * sizeof(pixel_t)` (77KB–307KB) | `swap_buffers` | Doble buffer del framebuffer |
| 2 | `soft/sw_main.c:2320` | `(width+CYCLE) * sizeof(int)` (2.3KB) | `sintable` | Tabla de senos para edge raster |
| 3 | `soft/sw_main.c:2321` | `(width+CYCLE) * sizeof(int)` (2.3KB) | `intsintable` | Tabla de senos enteros |
| 4 | `soft/sw_main.c:2322` | `(width+CYCLE) * sizeof(int)` (2.3KB) | `blanktable` | Tabla de blanks |
| 5 | `soft/sw_main.c:2333` | `width * sizeof(edge_t *)` (1.3KB) | `newedges` | Lista de edges activos |
| 6 | `soft/sw_main.c:2334` | `width * sizeof(edge_t *)` (1.3KB) | `removeedges` | Lista de edges a eliminar |
| 7 | `soft/sw_main.c:2336` | `(height+AMP2*2) * sizeof(byte *)` (1KB) | `warp_rowptr` | Punteros de fila para warp |
| 8 | `soft/sw_main.c:2337` | `(width+AMP2*2) * sizeof(int)` (1.3KB) | `warp_column` | Índices de columna para warp |
| 9 | `soft/sw_main.c:2352` | `height * width * sizeof(pixel_t)` (77KB–307KB) | `r_warpbuffer` | Buffer de warp (agua) |
| 10 | `soft/sw_main.c:2363` | `width * height * sizeof(zvalue_t)` (307KB–1.2MB) | `d_pzbuffer` | **Z-buffer** — el más grande |
| 11 | `soft/sw_main.c:2365` | `sizeof(espan_t) * (height + 1)` (3.9KB) | `vid_polygon_spans` | Spans de polígonos |

### 2.2 `TAG_RENDER_TEMP` — 8 asignaciones (por frame, temporal)

| # | Archivo | Tamaño | Variable | Propósito |
|---|---------|--------|----------|-----------|
| 12 | `models/models.c:347` | `MAX_MAP_LEAFS * sizeof(int)` (~32KB) | `r_leaftovis` | Mapeo leaf→vis temporal |
| 13 | `models/models.c:348` | `MAX_MAP_LEAFS * sizeof(int)` (~32KB) | `r_vistoleaf` | Mapeo vis→leaf temporal |
| 14 | `refresh/r_misc.c:25` | `w * h * 3` (dinámico) | `buffer` | Buffer RGB de screenshot |
| 15 | `gl1/gl1_main.c:382` | `3*num_particles*6*sizeof(GLfloat)` | `vtx` | Vértices de partículas (quad) |
| 16 | `gl1/gl1_main.c:383` | `2*num_particles*6*sizeof(GLfloat)` | `tex` | Texcoords de partículas |
| 17 | `gl1/gl1_main.c:384` | `4*num_particles*6*sizeof(GLubyte)` | `clr` | Colores de partículas |
| 18 | `gl1/gl1_main.c:521` | `3*r_newrefdef.num_particles*sizeof(GLfloat)` | `vtx` | Vértices de partículas (punto) |
| 19 | `gl1/gl1_main.c:522` | `4*r_newrefdef.num_particles*sizeof(GLubyte)` | `clr` | Colores de partículas (punto) |

### 2.3 `TAG_RENDERER` — 6 asignaciones (permanentes)

| # | Archivo | Tamaño | Variable | Propósito |
|---|---------|--------|----------|-----------|
| 20 | `refresh/r_image.c:34` | `sizeof(image_t) * MAX_RIMAGES` (~128KB) | `r_images` | Registro de imágenes unificado |
| 21 | `soft/sw_image.c:557` | `sizeof(image_t) * MAX_RIMAGES` (~128KB) | `big_block` | Registro de imágenes (software) |
| 22 | `soft/sw_lut.c:84` | `(pre_size*4) + 81920*2 + 256` (~164KB) | `tables_block` | LUTs de colormap R5G5B5/G6 |
| 23 | `soft/sw_lut.c:105` | `0x10000` (64KB) | `d_16to8table` | Tabla RGB565→8bit |
| 24 | `soft/sw_lut.c:137` | `32768` (32KB) | `d_32768to8table` | Tabla RGB555→8bit |
| 25 | `soft/sw_main.c:465` | `colormap_size + MEM_KB(64)` (~82KB) | `vid_colormap` | Colormap + alphamap |

### 2.4 `TAG_TEMP` / `TAG_UI` / `TAG_LIBS` / `TAG_CVAR` — 5 asignaciones

| # | Archivo | Tag | Tamaño | Propósito |
|---|---------|-----|--------|-----------|
| 26 | `soft/sw_image.c:208` | `TAG_UI` | `full_size` (dinámico) | Pixeles de imágenes UI |
| 27 | `soft/sw_image.c:426` | `TAG_UI` | `new_width*new_height` | Mipmaps de UI |
| 28 | `soft/sw_image.c:304,345,384` | `TAG_TEMP` | Variable | Buffers temporales de conversión |
| 29 | `soft/sw_lut.c:130` | `TAG_TEMP` | `0x10000` (64KB) | Tabla 16to8 temporal |
| 30 | `os/main_pc.c:166` | `TAG_CVAR` | `64` (probe) | Sonda de validación |

---

## 3. Buffers `sizebuf_t` (Red / Consola)

### 3.1 Globales / Permanentes

| # | Variable | Dónde | Backing | Tamaño | Propósito |
|---|----------|-------|---------|--------|-----------|
| 1 | `net_message` | `netchan.c:91` | `net_message_buffer[MAX_MSGLEN]` (BSS) | **1,400 B** | Paquete de red entrante |
| 2 | `cmd_text` | `cmdparser.c:63` | `Mem_IslandAlloc(globals_island)` | **8,192 B** | Buffer de comandos de consola |

### 3.2 Por servidor / estáticos

| # | Variable | Dónde | Backing | Tamaño | Propósito |
|---|----------|-------|---------|--------|-----------|
| 3 | `sv.multicast` | `server.h:70` | `multicast_buf[MAX_MSGLEN]` (en struct) | **1,400 B** | Multicast por frame |
| 4 | `svs.demo_multicast` | `server.h:144` | `demo_multicast_buf[MAX_MSGLEN]` (en struct) | **1,400 B** | Demo grabación multicast |

### 3.3 Por conexión

| # | Variable | Dónde | Backing | Tamaño | Propósito |
|---|----------|-------|---------|--------|-----------|
| 5 | `client->netchan.message` | `server.h:116` | `message_buf[MAX_MSGLEN-16]` (en struct) | **1,384 B** | Mensajes fiables server→cliente |
| 6 | `cls.netchan.message` | `client.h:197` | `message_buf[MAX_MSGLEN-16]` (en struct) | **1,384 B** | Mensajes fiables cliente→server |
| 7 | `client->datagram` | `server.h:107` | `datagram_buf[MAX_MSGLEN]` (en struct) | **1,400 B** | Datagrama no fiable por frame |

### 3.4 Stack temporales

| # | Variable | Dónde | Backing | Tamaño | Propósito |
|---|----------|-------|---------|--------|-----------|
| 8 | `send` (OOB) | `netchan.c:100` | `send_buf[1400]` stack | **1,400 B** | Paquete out-of-band |
| 9 | `send` (transmit) | `netchan.c:194` | `send_buf[1400]` stack | **1,400 B** | Ensamblaje final de paquete |
| 10 | `msg` (datagram) | `sv_send.c:450` | `msg_buf[1400]` stack | **1,400 B** | Datagrama por cliente por frame |
| 11 | `buf` (cl_input) | `cl_input.c:720` | `data[128]` stack | **128 B** | Comando de movimiento del cliente |
| 12 | `buf` (cl_record) | `cl_main.c:167` | `buf_data[1400]` stack | **1,400 B** | Header de demo (cliente) |
| 13 | `buf` (sv_recorddemo) | `sv_entities.c:563` | `buf_data[32768]` stack | **32,768 B** | ⚠️ Snapshot de entidades demo |
| 14 | `buf` (sv_serverrecord) | `sv_cmd.c:558` | `buf_data[32768]` stack | **32,768 B** | ⚠️ Header de demo (servidor) |

---

## 4. Arrays Estáticos en BSS (>= 256 bytes)

| # | Archivo | Línea | Nombre | Tipo | Tamaño | Propósito |
|---|---------|-------|--------|------|--------|-----------|
| 1 | `soft/sw_alias.c` | 45 | `r_lightcache` | `lightcache_t [162]` | **1,944 B** | Caché de iluminación de vértices alias |
| 2 | `gl1/gl1_light.c` | 31 | `s_blocklights` | `float [34*34*3]` | **13,872 B** | Acumulador de lightmaps |
| 3 | `gl1/gl1_light.c` | 33 | `minlight` | `byte [256]` | **256 B** | Nivel mínimo de luz ambiente |
| 4 | `gl1/gl1_image.c` | 86 | `intensitytable` | `byte [256]` | **256 B** | Intensidad/dimming |
| 5 | `cin/cin.c` | 11 | `numhnodes1` | `int [256]` | **1,024 B** | Huffman para RoQ |
| 6 | `cin/cin.c` | 12 | `h_count` | `int [512]` | **2,048 B** | Frecuencias Huffman |
| 7 | `cin/cin.c` | 16 | `heap` | `int [512]` | **2,048 B** | Heap Huffman |
| 8 | `refresh/r_warp.c` | 14 | `r_turbsin` | `float [256]` | **1,024 B** | Seno para warp de agua |
| 9 | `gl1/gl1_mesh.c` | 32 | `r_avertexnormals` | `float [162][3]` | **1,944 B** | Normales de vértices alias |
| 10 | `gl1/gl1_mesh.c` | 37 | `r_avertexnormal_dots` | `float [16][256]` | **~16 KB** | Dot products precalculados |
| 11 | `sound/AL/al_pc.c` | 285 | `ReverbPresetsNames` | `char [][32]` | **~960 B** | Nombres de presets de reverb |
| 12 | `common/crc.c` | 68 | `chktbl` | `byte [1024]` | **1,024 B** | Tabla CRC (solo lectura) |
| 13 | `common/cmdparser.c` | 62 | `cmd_args` | `char [2048]` | **2,048 B** | Argumentos de comando parseados |
| 14 | `common/cmdparser.c` | 547 | `expanded` | `char [2048]` | **2,048 B** | Expansión de variables |
| 15 | `common/shared/shared.c` | 987 | `string` | `char [1024]` | **1,024 B** | String temporal |
| 16 | `common/movemsg.c` | 1103 | `string` | `char [2048]` | **2,048 B** | Formateo de mensajes de movimiento |
| 17 | `common/movemsg.c` | 1130 | `string` | `char [2048]` | **2,048 B** | Segundo buffer de mensajes |
| 18 | `common/cvar.c` | 735 | `info` | `char [512]` | **512 B** | Info string del servidor |
| 19 | `common/netchan.c` | 120 | `string` | `char [1396]` | **1,396 B** | String de netchan |
| 20 | `common/clientserver.c` | 249 | `msg` | `char [MAXPRINTMSG]` | **~2 KB** | Mensaje de print |
| 21 | `server/sv_main.c` | 95 | `status` | `char [1384]` | **1,384 B** | Status de jugador |
| 22 | `system/sys_dc.c` | 73 | `buffer` | `char [2048]` | **2,048 B** | Formateo de errores |
| 23 | `system/sys_pc.c` | 192 | `text` | `char [256]` | **256 B** | Texto de error |
| 24 | `system/sys_main.c` | 40 | `string` | `char [1024]` | **1,024 B** | String de error del sistema |
| 25 | `client/menu/ui_script.c` | 11 | `buf` | `char [1024]` | **1,024 B** | Parseo de scripts de menú |
| 26 | `client/cl_screen.c` | 157 | `scr_centerstring` | `char [1024]` | **1,024 B** | String de center-print |
| 27 | `client/cl_keyboard.c` | 56 | `key_lines` | `char [32][1024]` | **32,768 B** | Historial de líneas de consola |

---

## 5. Arrays en Stack >= 1024 bytes (⚠️ riesgo en Dreamcast)

### 5.1 Críticos (>8KB — riesgo de stack overflow en DC)

| # | Archivo | Línea | Variable | Tamaño | Contexto |
|---|---------|-------|----------|--------|----------|
| 1 | `server/sv_save.c` | 79 | `buffer` | **65,536 B** | `CopyFile()` — copia de archivos |
| 2 | `server/sv_entities.c` | 564 | `buf_data` | **32,768 B** | `SV_RecordDemoMessage()` |
| 3 | `server/sv_cmd.c` | 557 | `buf_data` | **32,768 B** | `SV_ServerRecord_f()` |
| 4 | `sound/codecs/adpcm_music.c` | 121 | `dec` | **16,384 B** | Decodificación ADPCM música |

### 5.2 Altos (4KB–8KB)

| # | Archivo | Línea | Variable | Tamaño | Contexto |
|---|---------|-------|----------|--------|----------|
| 5 | `sound/codecs/adpcm_music.c` | 102 | `buf` | **4,096 B** | Canal izquierdo ADPCM |
| 6 | `sound/codecs/adpcm_music.c` | 109 | `buf_r` | **4,096 B** | Canal derecho ADPCM |
| 7 | `video/soft/sw_image.c` | 617 | `buffer` | **4,096 B** | Carga de imágenes |
| 8 | `video/gl1/gl1_surf.c` | 439 | `temp` | **4,624 B** | Lightmap dinámico temporal |
| 9 | `common/collision.c` | 1067 | `leafs` | **4,096 B** | Point-in-leaf testing |

### 5.3 Moderados (1KB–4KB)

| # | Archivo | Variable | Tamaño | Contexto |
|---|---------|----------|--------|----------|
| 10–33 | `sv_send.c` (4x), `sv_conless.c`, `sv_game.c` (4x), `cl_console.c` (2x), `cl_network.c` (2x), `cl_inventory.c` (2x), `cl_keyboard.c` (2x), `game/g_main.c` (2x), `game/g_cmds.c` (3x), `game/player/hud.c` (2x), `common/cmdparser.c` (2x), `cl_screen.c` | `char [1024-2048]` | 1–2 KB | Strings temporales varios |

---

## 6. TOP 15 Buffers Más Grandes

| Rank | Buffer | Tamaño (PC 640×480) | Tipo | Isla/Tag | Migrable |
|------|--------|---------------------|------|----------|----------|
| **1** | `d_pzbuffer` (Z-buffer) | **1,228,800 B** | Dinámico | `TAG_FRAMEBUFFER` | ✅ Alta prioridad |
| **2** | `lightmap_buffer[]` (GL) | Hasta **8,388,608 B** | Dinámico | Heap | ✅ Alta prioridad |
| **3** | `black` texture init (GL) | **3,145,728 B** | Temporal | `TAG_RENDERER` | ⚠️ Se libera inmediatamente |
| **4** | `g_edicts` | **~1,000,000 B** | Dinámico | `TAG_GAME` | ✅ Media prioridad |
| **5** | `sc_base` surface cache | **~1,000,000 B** | Hunk | `hunk_island` | ✅ Ya en island |
| **6** | `r_warpbuffer` | **307,200 B** | Dinámico | `TAG_FRAMEBUFFER` | ✅ |
| **7** | `vid_buffer` | **307,200 B** | Global | `TAG_FRAMEBUFFER` | ✅ |
| **8** | `swap_buffers` | **307,200 B** | Dinámico | `TAG_FRAMEBUFFER` | ✅ |
| **9** | `edge_basespans` | **~327,680 B** | Hunk | `hunk_island` | ✅ |
| **10** | `vid_buffer_indexed` (GL) | **262,144 B** | Dinámico | `TAG_CINEMATIC` | ✅ |
| **11** | `vid_colormap_pre_*` (3 LUTs) | **245,760 B** | Dinámico | `TAG_RENDERER` | ✅ |
| **12** | `gl_buf` (VBO GL1) | **~200,000 B** | Island | `globals_island` | ✅ Ya en island |
| **13** | `r_edges` | **~200–400 KB** | Hunk | `hunk_island` | ✅ |
| **14** | `lsurfs` | **~100–300 KB** | Hunk | `hunk_island` | ✅ |
| **15** | `vid_colormap_combined` | **163,840 B** | Dinámico | `TAG_RENDERER` | ✅ |

---

## 7. Clasificación por Ciclo de Vida

### Permanentes (alloc una vez, viven todo el runtime)
- Todos los de `globals_island` (23 items)
- `TAG_FRAMEBUFFER` (11 items, soft renderer)
- `TAG_RENDERER` (6 items)
- `TAG_UI` (2 items)
- `TAG_GAME` (`g_edicts`)
- BSS arrays (27 items)
- `net_message`, `cmd_text`, `key_lines`

### Por mapa (viven durante un nivel, se liberan en cambio de mapa)
- `hunk_island` (8 items)
- `TAG_LEVEL`

### Por conexión (viven mientras el cliente está conectado)
- `client->netchan.message`, `client->datagram`
- `cls.netchan.message`

### Por frame (alloc/free cada frame)
- `TAG_RENDER_TEMP` (8 items)
- `TAG_TEMP` (4 items, soft renderer)
- Stack `sizebuf_t`: `msg` (sv_send), `buf` (cl_input)
- `sv.multicast`, `svs.demo_multicast` (se limpian, no se liberan)

### Ephemeral stack (vida de una función)
- Stack `sizebuf_t`: `send` OOB, `send` transmit, `buf` record
- Stack arrays >= 1KB (33 items)

---

## 8. Recomendaciones de Migración al Buffer API

### Fase A: Wrappers (riesgo cero)
Añadir declaraciones `MEM_Buffer*` en `hal_ram.h` + implementaciones en `ram_pc.c` / `ram_dc.c`.

**Nota sobre weak stubs:** Desde `6c36e7af`, `wrappers.c` ya usa `__attribute__((weak))` para `Mem_DebugCheck/CanaryReport/LeakReport/CrashDump`. Las nuevas funciones `MEM_BufferDestroy/Resize` no necesitan stubs — solo existen si el Buffer API está enlazado. Pero para safety, se pueden añadir stubs weak de `Mem_BufferCreate`/`Mem_BufferCreateDynamic` que retornen NULL cuando la libramcast no tenga Buffer API.

### Fase B: `globals_island` → buffers con nombre (riesgo bajo)
Las 23 asignaciones en `globals_island` son candidatas directas. Cada una obtendría:
- Nombre descriptivo (ej. `"cmd_text"`, `"mod_known"`, `"gl_buf.vtx"`)
- Magic check en cada acceso
- `Mem_DumpBuffers(globals_island)` para debug

### Fase C: `TAG_FRAMEBUFFER` → buffers dinámicos con nombre (riesgo medio)
Los 11 buffers del soft renderer se allocan una vez. Nombrarlos permite rastrearlos.

### Fase D: Stack arrays grandes → buffers reusables (riesgo alto en DC)
Los 4 arrays críticos en stack (65KB, 32KB×2, 16KB) deben moverse a heap de inmediato. Un pool de buffers temporales reusables (`Mem_BufferCreateDynamic`) evitaría alloc/free por frame.

### Fase E: `sizebuf_t` → buffers con nombre (riesgo alto)
Requiere refactor de la API de red. Los 14 `sizebuf_t` se beneficiarían de:
- `Mem_BufferData()` en vez de `buf->data`
- `Mem_BufferResize()` en vez de `SZ_GetSpace()` + `SZ_Write()`
- `Mem_BufferZero()` en vez de `SZ_Clear()`
