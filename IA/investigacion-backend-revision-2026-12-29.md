# Revisión de `src/backends` — bugs y optimizaciones (2026-12-29)

Área: `src/backends/` completo (plataforma, filesystem, sonido, refresh, modelos,
texturas, cinemáticos, display y renderers GL/PVR).
Objetivo: auditoría de corrección, seguridad y rendimiento en SH-4/Dreamcast,
con foco en rutas calientes y en validación de datos corruptos de disco/red.

Referencias usadas:
- `/home/daniel/Documents/projects/q2_sourceports/quake2-og` (Quake II original).
- `/home/daniel/Documents/projects/reference/KallistiOS` (APIs y comportamiento KOS).
- `/home/daniel/Documents/projects/reference/sh4zam` (matemática float SH-4).
- `/home/daniel/Documents/projects/ramcast` (estadísticas y locks).

Estado: **cerrado en código (lotes 1–2) — pendientes follow-ups listados al final**.
Se compiló PC y DC (debug/release, PVR+AICA), PC `--mcmd2` y `./mkdc lint`.
Pendiente validación en HW/Flycast de usuario para los cambios de render/audio/input.
Cada hallazgo tiene un ID para cerrarlo uno a uno.

---

## Hoja de ruta — bugs / riesgos

| ID | Tipo | Archivo principal | Resumen | Prioridad | Estado |
|----|------|-------------------|---------|-----------|--------|
| B1 | Bug red DC | `net/net_dc.c` | `NET_Socket` rechaza `PORT_ANY=-1`; el socket cliente de DC nunca se abre | Alta | Hecho |
| B2 | Bug crash DC | `filesystem/fs_api.c` | `feof()` sobre `FILE*` falso (fd+1) en `FS_Read` | Alta | Hecho |
| B3 | Bug memoria | `filesystem/fs_api.c` | Paks de fase 2 cargan todos como protegidos, sin orden y duplicando los no numerados | Alta | Hecho |
| B4 | Bug memoria | `filesystem/fs_api.c` | Lecturas/seeks de miembro PAK sin límite de `file_size` | Alta | Hecho |
| B5 | Bug leak | `filesystem/fs_api.c` | Fallback/archivo vacío deja handles abiertos; short read persistente filtra buffer | Media | Hecho |
| B6 | Bug memoria | `filesystem/fs_api.c` | `alt_path` puede desbordar 2 bytes al sustituir `.bsp`→`.mcbsp`; sufijo bajo `strlen` en `FS_AddPAKFromGamedir` | Media | Hecho |
| B7 | Bug lógico | `filesystem/fs_api.c` | `FS_GetFileByHandle(0)` devuelve el handle 1; `*f` sin inicializar en nombre largo | Media | Hecho |
| B8 | Bug memoria | `filesystem/fs_vmu.c` | Overflow 32-bit de `hdr+dlen` en VMS y eyecatch alto sin validar | Alta | Hecho |
| B9 | Bug validación | `filesystem/files/pak.c`, `pk3.c` | PAK sin validar lecturas/header/dirlen ni overflow de `numFiles`; PK3 publica entradas sin inicializar | Media | Hecho |
| B10 | Bug filesystem DC | `filesystem/fs_sd.c` | `stat` distinto de ENOENT se trata como slot libre; `name` puede truncar path | Baja | Hecho |
| B11 | Bug VMU | `filesystem/fs_vmu.c` | Cola done de PC llena tras ejecutar write/remove; redundantes lecturas de tarjeta | Media | Hecho |
| B12 | Bug OS PC | `os/main_pc.c` | `realpath` puede escribir hasta PATH_MAX en `datadir[MAX_OSPATH]` | Alta | Hecho |
| B13 | Bug red PC | `net/net_pc.c` | `SockadrToNetadr` lee `from` sin inicializar si `recvfrom` falla | Media | Hecho |
| B14 | Bug red | `net/net_dc.c`, `net_pc.c` | Copias loopback sin límite de `MAX_MSGLEN`/`maxsize` | Media | Hecho |
| B15 | Bug input | `input/in_main.c` | `powf` por frame y división por 0 con deadzone=1 | Media | Hecho |
| B16 | Bug input DC | `input/in_maple_dc.c` | Captura IRQ de teclado pierde transiciones (read-then-clear sin máscara) | Media | Hecho |
| B17 | Bug sonido | `sound/aica/aica_dc.c` | Upload PCM estéreo: `samples` ya es total (frames×ch), `AICA_MakePlanar` y `spu_size` leen/alargan 2× | Alta | Hecho |
| B18 | Bug memoria | `sound/AL/al_shared.c` | Sin checks de NULL en `decoded` y `sfxcache_t` | Media | Hecho |
| B19 | Bug memoria | `sound/codecs/adpcm_music.c` | Buffers estáticos sin check de NULL; canal derecho innecesario en mono | Media | Hecho |
| B20 | Bug sonido | `sound/aica/aica_dc.c` | Stop/shutdown sólo paran canal izquierdo en voces estéreo | Media | Hecho |
| B21 | Bug memoria | `sound/kos_stream.c` | Ring de cine en hunk se fuga entre películas y se libera con `Z_Free` en shutdown | Media | Hecho |
| B22 | Bug audio | `sound/kos_stream.c`, `adpcm_music.c` | Callback ADPCM HW ignora count parcial; scratch obsoleto/track corto congela stream | Media | Hecho |
| B23 | Bug lógico | `sound/music/music_main.c` | `skip` reproduce el mismo track; `Music_Info` puede pasar NULL a `%s` | Media | Hecho |
| B24 | Bug sonido | `sound/AL/al_shared.c`, `al_pc.c`, `music_main.c` | `al_music_queued` no baja en `AL_StreamUpdate`; `flush_buffers` borra buffers sin desencolar | Media | Hecho |
| B25 | Bug stack | `client/sound/sound.c` + backends | `cl.frame.num_entities` sin tope desborda `sounds[MAX_EDICTS]` | Alta | Hecho |
| B26 | Bug modelos | `video/models/models.c`, `mcmd2.c` | `mcmd_t::scratch` cachea puntero que queda colgado si crece el scratch global | Alta | Hecho |
| B27 | Bug modelos | `video/refresh/r_model.c` | Fallo de MD2/SP2 devuelve modelo cacheado con `extradata==NULL` | Alta | Hecho |
| B28 | Bug validación | `video/models/models.c` | `Mod_LoadSP2` no valida tamaño/ident/numframes; `Mod_LoadGlowMask` lee counts antes de validar longitud | Media | Hecho |
| B29 | Bug stack | `video/refresh/r_model.c`, `r_mcbsp.c` | `.bsp`→`.mcbsp` puede escribir 2 bytes fuera de `dcname[MAX_QPATH]` | Media | Hecho |
| B30 | Bug stack | `video/refresh/r_warp.c`, `gl/gl_warp.c` | `R_SubdivideSurface`/`R_AddSkySurface` escriben en buffer antes del chequeo de `numverts` | Media | Hecho |
| B31 | Bug validación | `video/refresh/r_bsp.c`, `r_mcbsp.c` | Header/lumps BSP sin validar; MCBSP FindSections overflow 32-bit; caras/leaf/node/submodel sin rangos | Media | Hecho |
| B32 | Bug memoria | `video/models/pvs.c` | `Mod_DecompressVis` sin tope de escritura; `numclusters`/fila sin validar | Media | Hecho |
| B33 | Bug lógico | `video/models/models.c`, `r_mcbsp.c` | `nexttexinfo` sin rango y recorrido de animación sin tope de ciclos | Baja | Hecho |
| B34 | Bug validación | `video/textures/pvr.c`, `dds.c` | `LoadPVR` VQ sin validar POT/dims; DDS sin límites de dimensión/mips/overflow | Media | Hecho |
| B35 | Bug memoria | `video/refresh/r_image.c` | `R_GlowLoad` puede escribir un puntero fuera del array sin newline final | Media | Hecho |
| B36 | Bug UB | `video/refresh/r_shared.h` + renderers | `1 << lnum` con `lnum==31` (bit mask signed) | Media | Hecho |
| B37 | Bug memoria | `video/refresh/r_world.c` | `fatvis` COPIA bytes y OR-ea ints (tail sin inicializar / overread) | Media | Hecho |
| B38 | Bug cinemáticos | `video/cin/cin.c`, `player.c` | Header CIN sin validar; underflow `128K-ss`; allocs sin check/overflow | Media | Hecho |
| B39 | Bug render DC | `video/pvr/pvr_draw.c` | R/B intercambiados en fills 2D y video 8-bit; falta flush de cache en raw upload | Alta | Hecho |
| B40 | Bug render DC | `video/pvr/pvr_sprite.c` | Alpha de sprite siempre 255 y texenv REPLACE ignora fade | Media | Hecho |
| B41 | Bug render DC | `video/pvr/pvr_alias.c` | Glowmask índice sin bounds en segunda pasada; cola de glows gasta slots desplazados | Media | Hecho |
| B42 | Bug render DC | `video/pvr/pvr_draw.c` | Fuga de slot de dither al fallar upload VRAM | Baja | Hecho |
| B43 | Bug render GL | `video/gl/gl_surf.c` | Más de 16 texturas translúcidas se pierden; `texinfo->image` sin NULL check | Media | Hecho |
| B44 | Bug render GL | `video/gl/gl_atlas.c`, `pvr_draw.c` | `sscanf("%s")` sin ancho en buffers fijos | Media | Hecho |
| B45 | Bug render GL | `video/gl/gl_draw.c` | Buffer de cinemático no crece con CIN posterior; DC paletted asume <=512 | Media | Hecho |
| B46 | Bug render GL | `video/gl/gl_flare.c`, `gl_buffer.c` | Blend aditivo de flares/lens sobrescrito por el buffer alias | Media | Hecho |
| B47 | Bug render GL | `video/gl/gl_image.c` | `glDeleteTextures` no-op en PC (fuga); mip loop clampa dims; allocs sin NULL | Media | Hecho |
| B48 | Bug render GL | `video/gl/gl_buffer.c` | Underflow `vertices_num - 2` con <3 vértices | Media | Hecho |
| B49 | Bug sistema | `system/sys_dc.c` | `reboot` no espera escrituras VMU pendientes; `Sys_FloatToString` UB con no finitos | Baja | Hecho |
| B50 | Bug métricas | `metrics/metrics_load.c` | Overflow `bytes*1000` en `MLOAD_RateKBs`; línea summary truncada | Baja | Hecho |
| B51 | Bug red/input | `input/in_sdl_common.c` | Ejes/triggers obsoletos al perder foco/desconectar joystick | Baja | Hecho |

---

## Hoja de ruta — optimizaciones

| ID | Tipo | Archivo principal | Resumen | Prioridad | Estado |
|----|------|-------------------|---------|-----------|--------|
| O1 | Optimización DC | `ram/ram_main.c` | `MEM_GameStackOverflowed` recorre ~4 KB de stack cada frame; sólo importan los primeros 1 KB | Alta | Hecho |
| O2 | Optimización debug | `ram/metrics_ram.c` | 6 recorridos completos de ramcast por frame (incluso con overlay off) | Media | Hecho |
| O3 | Optimización DC | `input/in_main.c` | `IN_ApplyExpo` usa `powf` libm y se calcula fuera de gameplay | Media | Hecho |
| O4 | Optimización DC | `input/in_maple_dc.c` | Rumble hace scan de cvars + `strtod` + Maple por cada sonido | Media | Hecho |
| O5 | Optimización GL | `video/gl/gl_warp.c`, `gl_main.c`, `gl_draw.c`, `gl_mesh.c` | Matemática `double` en agua, beam, texto y shading (PR=1/FTRV) | Alta | Hecho |
| O6 | Optimización GL | `video/gl/gl_image.c` | `fflush` por bind y ~10 `Com_Printf` por textura | Alta | Hecho |
| O7 | Optimización GL | `video/gl/gl_mesh.c` | Glow re-realiza `R_LerpVerts` completo para la misma entidad/frame | Media | Hecho |
| O8 | Optimización DC | `video/pvr/pvr_surf.c`, `gl_surf.c` | `BACKFACE_EPSILON` double en cada superficie | Baja | Hecho |
| O9 | Optimización DC | `video/pvr/pvr_surf.c`, `gl/gl_surf.c` | Decode de posición/distancias por luz dentro del loop de dlights Q3 | Media | Hecho |
| O10 | Optimización audio | `sound/aica/aica_dc.c`, `sfx_stream.c` | `VectorLength` duplicado por voz/frame; pan/vol AICA cada frame sin cambio | Media | Hecho |
| O11 | Optimización audio | `sound/sfx_stream.c` | `memset`+`memcpy` de todo el scratch en cada refill | Media | Hecho |
| O12 | Optimización audio | `sound/codecs/adpcm_*.c` | Historial/step por puntero en cada nibble → locales de registro | Media | Hecho |
| O13 | Optimización DC | `filesystem/fs_dc.c` | `snprintf`+buffer 1 KB en cada `IO_FOpen`; doble escaneo de directorio en cache miss | Media | Hecho |
| O14 | Optimización DC | `filesystem/fs_vmu.c` | División/módulo por frame en `FS_VMU_LCDUpdate` | Baja | Hecho |
| O15 | Optimización DC | `filesystem/fs_api.c` | Fase 3 re-escanea directorios ya listados en fase 1 | Baja | Hecho |
| O16 | Optimización hardware | `filesystem/fs_vmu.c` | `FS_VMU_ExistingBlocks` y delete legacy se hacen siempre al guardar | Media | Hecho |
| O17 | Optimización | `video/gl/gl_image.c` | Diagnóstico/log en upload de texturas (incluido sample por píxel) | Baja | Hecho |

---

## Notas de verificación

- Descartado como falso positivo: el supuesto `Key_Event(K_MOUSE1, true, true)`
  duplicado en `in_maple_dc.c` era solapamiento de lectura de rangos, no existe en
  el archivo.
- Los puntos de `MEM_GetIslandUsed/Capacity` mezclando bloques managed con el tag
  de un island son un comportamiento real de `Mem_GetTagStats` de ramcast; se
  documentan como limitación de la API externa (no se cambia el submódulo).

---


---

## Estado de cierre

### Lote 1 — bugs de corrección (2026-12-29)

- **Red/plataforma.** `net_dc`: se acepta `PORT_ANY` en `NET_Socket` (el socket
  cliente de Dreamcast no se abría nunca); loopback con topes `MAX_MSGLEN` en
  DC/PC. `net_pc`: `recvfrom` sobre `sockaddr_storage` zero-inicializado y
  `SockadrToNetadr` sólo tras éxito. `main_pc`: `realpath(path, NULL)` +
  `Q_strlcpy` a `datadir` (evita escritura PATH_MAX en buffer de 256).
  `net_dc`/`net_pc` sin cambios de protocolo.
- **Filesystem.** `FS_Read` deja de llamar `feof()` sobre el fd+1 falso de DC;
  lecturas/seeks de miembros PAK acotados a `file_size`; `FS_GetFileByHandle(0)`
  devuelve NULL y `FS_FCloseFile`/`FS_FRead`/`FS_FSeek` lo toleran; `*f=0` en
  nombre largo; fallback cierra handles (archivo vacío/alternativa fallida);
  short read persistente libera el buffer de zona (no el scratch); `alt_path`
  del fallback comprueba longitud y usa `memcpy`; `FS_AddPAKFromGamedir`
  comprueba longitud antes del sufijo. Búsqueda de paks reescrita: fase 2 sólo
  paks numerados (`pakN.<sufijo>`), ordenados ascendente por número y marcados
  protegidos; fase 3 reutiliza los listados de fase 1 para los no numerados
  (sin duplicar ni re-escanear directorios). `pak.c`: valida lectura de
  cabecera/directorio, `dirofs/dirlen`, `numFiles` y entradas contra el tamaño;
  `pk3.c`: topa `number_entry`, comprueba `unzGetCurrentFileInfo` y publica
  sólo entradas inicializadas. `fs_vmu.c`: `FS_VMU_StripVMS` valida eyecatch
  u16 completo y usa resta sin overflow para `hdr+dlen`; `FS_VMU_LCDUpdate`
  sólo divide cuando vence el frame; `FS_VMU_CardWrite` hace un único
  `FS_VMU_CardScan` (readdir) para obtener bloques existentes y presencia del
  nombre legacy, y sólo llama `vmufs_delete(legacy)` si existe; el scan de
  listado salta ficheros ajenos antes de leer su payload; cola done de PC
  comprobada antes de write/remove. `fs_sd.c`: `stat`
  sólo se considera slot libre con `ENOENT`; rechaza `name` que truncaría path.
  `fs_dc.c`: `IO_FOpen` abre el path directo (sin `snprintf` a buffer de 1 KiB).
- **Input.** `in_main`: deadzone acotada (sin división por 0), `expo == 1`
  fast-path, cálculo de palanca sólo en `key_game`, `powf` enlazado a
  `shz_powf` en SH-4. `in_maple_dc`: snapshot+clear de flags de teclado bajo
  `irq_disable/irq_restore`; rumble cachea `joy_haptic_magnitude` y rechaza
  volumen/duración nulos antes del lookup. `in_sdl_common`/`in_pc`/`in_sdl_dc`:
  `Key_Event(..., true)` en vez de `Sys_Milliseconds()`; ejes/triggers se
  resetean al perder foco o retirar joystick.
- **Sonido.** `aica_dc`: upload PCM estéreo usa `frames = samples/2` en
  `AICA_MakePlanar` y `spu_size = samples*width` (antes 2× OOB); duración
  `sc->length` dividida por canales (AICA/AL/shared/SFXStream); canal derecho
  estéreo también se para en `AL_StopAllChannels`/`SND_Shutdown`; duplicado
  `VectorLength` eliminado en `AICA_ComputeVolPan` y `voice_spatial`;
  `sfx_stream` cachea último vol/pan y sólo rellena silencio en la cola del
  scratch; `ADPCM` decode con helpers inline e historial/step en locales.
  `al_shared`: checks de NULL en `decoded` y `sfxcache_t`; `al_pc` baja
  `al_music_queued` al desencolar; `flush_buffers` no borra buffers sin
  desencolar y balancea `active_buffers`. `kos_stream`: callback HW respeta
  reads parciales (silencio en cola), track corto no congela el stream
  (padding a quantum), ring de cine en hunk reutilizable con invalidación vía
  hook débil en `Mem_InvalidateHunkBuffers`, y shutdown sólo libera heap.
  `wav.c`: loop/list sin overflow signed. `music_main`: `skip` avanza al
  siguiente track real; `Music_Info` tolera punteros nulos. `sound.c` y los
  3 backends topan `cl.frame.num_entities` a `MAX_EDICTS`.
- **Modelos/refresh.** MCMD: scratch compartido resuelto por decode
  (`MCMD_ScratchGet`) y no cacheado por modelo; fallo de carga MD2/SP2 limpia
  el nombre y devuelve NULL; `Mod_LoadSP2` valida tamaño/ident/versión/
  numframes/tabla y termina el nombre; `Mod_LoadGlowMask` valida longitud antes
  de counts; `Mod_GetModelMemory` deja de duplicar `lightdata_filelen`.
  `.bsp`→`.mcbsp` acotado a `MAX_QPATH`. `R_SubdivideSurface`/
  `R_AddSkySurface` comprueban `numverts` antes de copiar. `pvs.c` acota
  escrituras y fila a `MAX_MAP_LEAFS/8`; `r_world` inicializa `fatvis` y copia
  words sin overread/unaligned; `r_image` dimensiona `r_glow_idx` con `n+1`.
  BSP clásico valida header y todos los lumps contra `modfilelen`; `r_bsp` y
  `r_mcbsp` validan `lightofs`, clusters/leafs, planos, children, rangos de
  caras/edges y submodelos; `Mod_LoadNodes`/`Mod_LoadVisibility` validan
  planes/children/numclusters; `Mod_LoadTexinfo` valida `nexttexinfo`, corta
  ciclos y NUL-termina nombres; `MCBR_FindSections` usa resta sin overflow y
  rechaza offsets dentro de cabecera/directorio. `dlightbits` pasa a
  `uint32_t` y shifts a `1u <<` (sin UB en bit 31). Texturas `pvr.c` valida
  dims/fmt y VQ square-POT; `dds.c` limita dims/mips y calcula tamaños sin
  overflow. Cinemáticos `cin.c`/`player.c` validan cabecera CIN, stream
  Huffman, `ss` sin underflow, `sz+ss`, allocs y tamaño de frame.
- **Render GL/PVR.** PVR: R/B corregido en `PVR_Draw2DFill` y en video 8-bit
  (`PVR_RGB565FromPal`); `CPU_FlushCache` + `sq_wait` en raw upload; sprite
  respeta alpha con `MODULATEALPHA`; glowmask valida índice en la 2ª pasada;
  cola de glows reutiliza el slot desplazado; `PVR_SubmitLitPolyA` recorre la
  cadena de polys; dither reutiliza el slot si falla el upload VRAM; `sscanf`
  con ancho. GL: `glDeleteTextures` vuelve a ser real en PC (sin macro de
  remapeo), `fflush` eliminado de `R_Bind`, logs de upload a `Com_DPrintf`,
  mips dejan de clamplear dims por separado, allocs de `temp_data`/`m_data`/
  `s_lerped` con check, buffer cinemático 8-bit redimensionable, `sscanf` con
  ancho, `R_DrawAlphaSurfaces` con overflow chain y NULL-check, `buf_flare`
  dedicado para blend aditivo, `vertices_num < 3` rechazado, glow reutiliza
  `s_lerped` sin re-lerpear, y matemática float-only en agua/beam/texto/
  shading/backface.
- **RAM/OS/métricas.** `MEM_GameStackOverflowed` escanea sólo los primeros
  1 KiB + 1 word; `MEM_GetIslandStats`/`MEM_GetManagedStats` reducen de 6 a 3
  recorridos de ramcast por frame en `MEM_PublishMetrics`; `OS_Reboot` espera
  `FS_VMU_WaitWrites`; `Sys_FloatToString` maneja NaN/±Inf; `MLOAD_RateKBs` a
  64 bits y línea de summary a 256 bytes.

### Lote 2 — optimizaciones restantes (2026-12-29)

- **O9 — Hecho.** `PVR_DrawDlightsQ3` (mundo y brush entities) y
  `R_RenderDlightsQ3` (GL): `side`/backface/`perp`/`modulate` y el color de
  vértice son constantes por superficie+luz (la superficie es plana); se
  calculan una vez por luz, se saltan superficies backface/fuera de radio sin
  decodificar vértices, y el color se rellena desde un único ARGB/float4 por
  vértice. Se elimina el dot contra la normal por vértice.
- **O2 — Hecho.** `MEM_GetMetricsPoolStats` (`ramcast.c`) obtiene islas
  global/hunk y heap gestionado en un único bloqueo/recorrido de islas y
  bloques; `MEM_PublishMetrics` pasa de 3 recorridos a 1 por frame (antes 6).
- **O13 — Hecho.** `fs_dc.c`: en un miss con slot libre (o tras desalojar el
  LRU) se escanea el directorio una sola vez directo a la cola libre del pool;
  el camino viejo de contar+ensure+reescanear sólo queda como fallback si la
  cola no alcanza o el escaneo falla.
- **O16 — Hecho.** (junto a B11) un solo `FS_VMU_CardScan` alimenta bloques
  existentes y presencia del nombre legacy; el delete legacy sólo se ejecuta si
  existe.
- **O4 — Hecho.** Cache de cvar y salida temprana antes del lookup; se verificó
  en KOS que `maple_enum_type` es un scan de 4×6 punteros en RAM, no una
  operación de bus Maple.

### Verificación del lote

- `./mkdc lint` → OK.
- `./mkdc pc` (debug+release) → OK.
- `./mkdc dc` (PVR+AICA debug+release) → OK.
- `./mkdc pc --mcmd2` → OK (compila rama MCMD2 + `MCMD_ScratchGet`).
- Base2 carga en emulador (validación de submodelos con `firstnode` hoja negativa).
- Pendiente validación HW/Flycast de usuario (especialmente PVR/Dreamcast:
  red cliente, saves VMU, audio estéreo/largo, dither/sprites, texturas VQ,
  cinemáticos y mapas clásicos de bench).

### Plan de commits aplicado (revisión de código antes de compilar)

| # | Commit | Hash | Contenido |
|---|--------|------|-----------|
| 1 | `filesystem: harden VFS and pak loading` | `97cf4f1a` | B2–B7/B9/B10 (VFS/PAK/PK3/fs_dc/fs_sd), O13 |
| 2 | `fs: harden VMU parsing and cut card I/O` | `9d79cb0f` | B8/B11/O14/O16 |
| 3 | `net: fix DC client port and harden packet paths` | `26040bc5` | B1/B13/B14 |
| 4 | `platform: fix PC realpath and DC reboot/float formatting` | `27c94fe7` | B12/B49 |
| 5 | `input: cache haptics, fix deadzone/powf and SDL/Maple events` | `74d70f7b` | B15/B16/B51, O3/O4 |
| 6 | `metrics: fix load rate overflow and summary size` | `05f4d895` | B50 |
| 7 | `ram: optimize stack check and pool metrics snapshot` | `80e9ffb5` | O1/O2 |
| 8 | `sound: fix stereo uploads, fades, stops and music commands` | `1a634881` | B17/B18/B20/B23/B24/B25 |
| 9 | `sound: harden ADPCM/SFX streaming and cinema ring` | `29540b0b` | B19/B21/B22, O10/O11/O12 |
| 10 | `models: fix MCMD scratch lifetime and harden model loading` | `65608191` | B26–B28/B32/B33 |
| 11 | `refresh: validate geometry/map loaders and shared render paths` | `8756e760` | B29–B31/B35–B37, O8 |
| 12 | `video: validate PVR/DDS textures and CIN streams` | `39446061` | B34/B38 |
| 13 | `pvr: fix colour, sprite, dither, glow and alpha paths` | `b44fbb64` | B36/B39–B42 |
| 14 | `pvr: optimize Q3 dlight vertex/light work` | `ccd8f29e` | O9 (PVR) |
| 15 | `gl: fix flare blend, cinematic buffers, alpha buckets and buffer safety` | `6b392d0e` | B36/B43–B46/B48 |
| 16 | `gl: harden texture upload and trim diagnostic path` | `d7267572` | B47, O6 |
| 17 | `gl: optimize float math, bind paths and glow redraw` | `268fc62b` | O5/O7 |
| 18 | `gl: optimize Q3 dlight vertex/light work` | `f5699077` | O9 (GL) |
| 19 | `docs: record backend review and follow-ups` | actual | este documento |

Revisión de código previa a compilar (correcciones hechas durante la revisión):
- #1: `FS_LoadPAK` rechaza `IO_FTell() < 0`; `FS_NumberedPakIndex` exige dígito inicial.
  Errata posterior (`b1df143b`): el pak0 stock de `gamedata/quake2` tiene 4340
  entradas (>4096); se subió `MAX_FILES_IN_PACK` a 65536 en `files.h` y
  `filesystem/header/local.h` para no rechazar paks reales.
- #7: `MEM_GetMetricsPoolStats` procesa el heap gestionado una sola vez (`managed_seen`).
- #8: `MUS_Update` balancea `active_buffers` al encolar buffers de música.
- #10/#11: validaciones de hijos de nodo usan aritmética `long` para evitar overflow con `INT_MIN`;
  `R_MarkLeaves` tolera `vis == NULL` antes de copiar.
- #11: se validó además la carga de `base2` (submodelos con `firstnode` hoja negativo) y los
  53 `.mcbsp` de `gamedata` con un chequeo cruzado de rangos.
- Release LTO (posteriores): `game.h` declara `g_edicts` como `void *` en la vista del
  server (el game conserva `edict_t *` con `GAME_INCLUDE`) para eliminar el
  `-Wlto-type-mismatch` entre las dos definiciones de `struct edict_s`, y el enlace LTO
  pasa `-fno-strict-aliasing`. Los `.elf`/`.bin` se escriben a `.tmp` y se renombran,
  de modo que un enlace interrumpido no deje un ELF vacío que objcopy luego rechace.

Todos los commits se compilaron incrementalmente en PC y DC (debug) + `./mkdc lint`; al cerrar
se recompiló release PC/DC y `./mkdc pc --mcmd2`.

### Follow-ups abiertos (no bloqueantes)

- `fs_dc.c`: el cache de directorio usa clave parcial (hash+len+extremos);
  una colisión entre dos nombres distintos devolvería el dentry equivocado
  (probabilidad muy baja; validar nombre completo requeriría guardar strings).
- `r_mcbsp.c`: `ERR_DROP` durante la carga no cierra `FS_FCloseFile(f)` ni
  limpia `mcbr_scratch` (el mapa cae y se recarga, pero queda handle/estado).
- `models.c`/`model_validate.c`: offsets/stride MD2 sin validación de
  alineación (%2/%4) para accesos directos en SH-4.
- `os_sig_pc.c`: handler de señal no es async-signal-safe (`printf`/backtrace);
  PC-only, no afecta DC.
- `metrics.c`: valores/overlay aún con `double` (`%f`/soft-float en DC debug);
  no afecta release.
- `gl_image.c`: `gl_state.d_16to8table` no se libera antes de un `vid_restart`.
- `gfx_gl_pc.c`: textura reservada con ID fijo 999999 y copia 1024²; sólo PC.
- `in_maple_dc.c`: `maple_enum_type` se dejó sin cachear: en KOS es sólo un
  recorrido de la matriz 4×6 de punteros en RAM (sin tráfico de bus Maple), y
  cachear punteros exigiría invalidación por hotplug.
