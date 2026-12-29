# Revisión de `src/client` — bugs y optimizaciones (2026-12-29)

Área: `src/client/` (incluye `client/sound/sound.c`, `client/menu/` y las
rutas de sonido que consume `client/sound`, como `backends/sound/files/wav.c`).
Objetivo: auditoría de corrección, seguridad y rendimiento en SH-4/Dreamcast,
con foco en rutas calientes del cliente (`CL_Frame`, parseo de red, entidades,
partículas/efectos, HUD, predicción, sonido y menús).

Referencias usadas:
- `/home/daniel/Documents/projects/q2_sourceports/quake2-og` (Quake II original).
- `/home/daniel/Documents/projects/q2_sourceports/yquake2` (base Yamagi actual).
- `/home/daniel/Documents/projects/reference/sh4zam` (trig/atan2/floor/etc. float).
- Historial del repo (`1455a693`, `69542998`: FPSCR.PR=0 / trig float-only previos).

Estado: **cerrado en código** — lotes 1–5 aplicados y compilados (PC/DC debug
y release) + `./mkdc lint`; pendiente validación en HW/Flycast de usuario.
Ver *Estado de cierre*. Incluye O4 (cache del statusbar), O6 (scaneo de cheats
por cambio), O8 (endurecimiento del PCX compartido de `refresh`) y la
centralización del bridge matemático en `arch_sh4.h`/`arch_pc.h` (lote 5).

Cada hallazgo tiene un ID (`B*` = bug/riesgo, `O*` = optimización) para ir
cerrándolos uno a uno. Las líneas son las del árbol en el momento de la
revisión y pueden moverse al aplicar cambios.

---

## Hoja de ruta

| ID | Tipo | Archivo principal | Resumen | Prioridad | Estado |
|----|------|-------------------|---------|-----------|--------|
| B1 | Bug crash | `cl_parse.c` | `U_REMOVE` con `oldframe == NULL` desreferencia nulo en `CL_ParsePacketEntities` | Alta | Hecho |
| B2 | Bug memoria | `cl_parse.c` | `len` de `areabits` sin validar sobrescribe `cl.frame` | Alta | Hecho |
| B3 | Bug memoria/red | `cl_download.c` | `CL_ParseDownload`: `size` negativo o mayor que el mensaje → OOB/`fwrite` gigante | Alta | Hecho |
| B4 | Bug memoria | `cl_image.c` | Decoder PCX sin control de overflow de tamaño, `malloc` nulos ni `bytes_per_line` vs ancho | Alta | Hecho |
| B5 | Bug memoria/sonido | `sound.c`, `backends/sound/files/wav.c` | `S_GetStatistics` y `GetWavinfo` leen fuera de rango con WAV cortos/malformados; falta validar `rate`/`samples`/`dataofs` | Alta | Hecho |
| B6 | Bug visual | `cl_entities.c` | `ent` reutilizado entre entidades; el `continue` del viewer deja `alpha`/`skin`/`flags`/`skinnum` sucios para la siguiente | Media | Hecho |
| B7 | Bug memoria/red | `cl_entities.c` | `cl.clientinfo[s1->skinnum & 0xff]` puede salir de `MAX_CLIENTS` (32 PC / 4 DC); `bfg_lightramp[s1->frame]` sin rango | Alta | Hecho |
| B8 | Bug crash/visual | `cl_view.c` | `CL_PrepRefresh`: `mapname[strlen-4] = 0` con nombre corto (underflow) y `CM_InlineModel` sin validar número | Media | Hecho |
| B9 | Bug memoria | `cl_view.c` | `V_AddLightStyle` off-by-one: `style > MAX_LIGHTSTYLES` (debe ser `>=`) | Media | Hecho |
| B10 | Bug memoria | `cl_screen.c` | `pic` con stat negativo indexa `CS_IMAGES + value`; `num` indexa `stats[atoi()]` sin límites | Media | Hecho |
| B11 | Bug crash/input | `cl_keyboard.c` | `Key_Event`/`Key_KeynumToString`/`Key_KeynumToString_Joy` sin límites de `K_LAST`; `CompleteCommand` escribe 1 byte de más con comando máximo | Media | Hecho |
| B12 | Bug memoria/menú | `menu/ui_main.c` | `UI_VMU_DeleteWait_f` usa `slots[idx]` con `idx == -1`; `UI_Key_Event` puede colgarse si no hay ítem seleccionable; fuga de `cvarname` en toggles/bitfields; `UI_ScanDir` deja `names == NULL` con `n > 0` si falla `Z_Realloc` | Media | Hecho |
| B13 | Bug división | `cl_screen.c` | `SCR_DrawDebugGraph`: `% (int)scr_graphheight->value` y división por 0 si cvar < 1 | Baja/Media | Hecho |
| B14 | Bug visual | `cl_entities.c` | `CL_CalcViewValues` en rama predicha usa `cl.lerpfrac` en vez de `lerp` cuando `cl_paused` | Baja | Hecho |
| B15 | Bug float | `cl_tempentities.c` | `CL_AddBeams`/`CL_AddHeatBeams`: división por `steps - 1 == 0` si `d <= model_length` (Inf/NaN) | Baja | Hecho |
| B16 | Bug lógico/limpieza | `cl_tempentities.c` | `CL_AddExplosions`: `Mem_Zero(&ent, sizeof(ent))` borra el puntero, no la entidad | Baja | Hecho |
| B17 | Bug borde | `cl_console.c` | `Con_DrawNotify`: offset negativo de `chat_buffer` si el ancho no deja sitio al prefijo | Baja | Hecho |
| B18 | Bug memoria borde | `cl_image.c` | `SCR_LoadImageWithPalette`: `*palette` sin inicializar en retornos tempranos | Baja | Hecho |
| B19 | Bug UB/red | `cl_network.c` | Lectura `*(int *)net_message.data` sin alineación garantizada; comparar 4 bytes FF es equivalente | Baja | Hecho |
| B20 | Bug entorno | `cl_main.c` | `CL_Setenv_f`: `putenv(buffer)` recibe un buffer de stack (puntero colgante en `environ`) | Baja | Hecho |
| B21 | Bug mención | `cl_parse.c` | Rango de `CS_SOUNDS` usa `MAX_MODELS` en vez de `MAX_SOUNDS` (hoy coinciden: 256) | Baja | Hecho |

| ID | Tipo | Archivo principal | Resumen | Prioridad | Estado |
|----|------|-------------------|---------|-----------|--------|
| O1 | Optimización SH-4 | `cl_view.c`, `cl_entities.c`, `cl_particles.c`, `cl_effects.c`, `cl_screen.c` | Matemática `double` en rutas por frame/partícula (FPSCR.PR y coste SH-4): `CalcFov` (tan/atan), `AdaptFov` (tanf/atanf libm), `sin` del tracker, `*0.001` por partícula, división `1.0/...`, `cos` en `CL_TrackerTrail`, `PARTICLE_GRAVITY*0.2`, `45.0*ratio`, etc. | Alta | Hecho |
| O2 | Optimización CPU | `cl_prediction.c` | `atof(cl.configstrings[CS_AIRACCEL])` en cada `CL_PredictMovement` (cada renderframe): cachear al llegar el configstring | Media | Hecho |
| O3 | Optimización CPU | `cl_entities.c` | `strcmp(game->string, "rogue")` por entidad con color shell; cachear bool una vez por frame | Baja | Hecho |
| O4 | Optimización CPU | `cl_screen.c` | `SCR_ExecuteLayoutString` re-parsea todo el statusbar (COM_Parse/strtol/strcmp) **cada frame** de HUD; cache de comandos pre-parseados por cambio de statusbar | Media | Hecho |
| O5 | Optimización mem/CPU | `cl_download.c` | `CL_DownloadFilter` hace `strdup`/`strtok`/`free` por cada fichero incluso con `cl_nodownload_list` vacía; evitar alloc si vacía o recorrer tokens con buffer de stack | Media | Hecho |
| O6 | Optimización CPU | `cl_main.c` | `CL_FixCvarCheats` recorre `cheatvars` con `strcmp` cada frame en multijugador y compara el configstring `MAXCLIENTS` cada frame aun en single player; fast-path + serial de cambios de cvars | Baja | Hecho |
| O7 | Optimización CPU | `cl_view.c` | `CalcFov` se recalcula cada frame aunque `fov_x/width/height` no cambien; cachear por clave es visualmente neutro | Baja/Media | Hecho |
| O8 | Bug memoria/seguridad | `backends/video/textures/pcx.c` | Copia del decoder PCX de `cl_image.c` sin el endurecimiento de B4; `GetPCXInfo` lee `pcx_t` sin comprobar longitud | Media | Hecho |

---

## Estado de cierre

### Lote 1 — bugs de red / memoria / sonido (2026-12-29)

- **B1 — Hecho.** `CL_ParsePacketEntities` tolera `oldframe == NULL` en
  `U_REMOVE` (`!oldframe || oldindex >= oldframe->num_entities`).
- **B2 — Hecho.** `CL_ParseFrame` valida `len` de `areabits` contra
  `sizeof(cl.frame.areabits)` y contra los bytes restantes del mensaje;
  si no, `Com_Error(ERR_DROP)`.
- **B3 — Hecho.** `CL_ParseDownload` valida `size >= 0` y
  `size <= cursize - readcount`, y `percent` en `0..100`; en error cierra
  `cls.download` y hace `Com_Error(ERR_DROP)`. Se mantiene el caso `-1`.
- **B4 — Hecho.** `cl_image.c` `PCX_Decode`: tamaño en `size_t`, límite
  8192×8192 / 64 MiB y comprobación de overflow; cobertura de
  `bytes_per_line` para 1/2/4 bpp; todos los `malloc` (línea, paleta)
  comprobados con limpieza de `*pic`/`*palette`; líneas a cero antes del
  RLE; paleta zero-initialized antes de copiar; `Mem_Set`/limpieza añadida.
- **B5 — Hecho.** `wav.c` reescrito con escaneo acotado de chunks (fmt,
  cue, LIST, data), validación de `channels/rate/width`, sin lecturas de
  4 bytes fuera del buffer, `data_len` acotado a `wavlength`.
  En `sound.c`: `S_IsShortSilence` sin división por 0/overflow;
  `S_GetStatistics` con bucles acotados y `sound_max` `int` (sin leer
  `sound_end`/antes de `data`); `S_LoadSound` valida
  `dataofs/samples/loopstart/width` contra `data_size` y `rate/channels`
  antes de los helpers PCM; `S_LoadADPCM` devuelve el tamaño validado.
- **B8/B9/B10/B11/B12/B13** — fixes de bordes descritos abajo.
- **B17/B18/B19/B20/B21** — fixes menores en consola/imagen/red/main/parse.

### Lote 2 — bugs de entidades/HUD/menú (2026-12-29)

- **B6/B7 — Hecho.** `CL_AddPacketEntities` resetea `alpha/skin/skinnum/
  flags` por entidad al inicio de la iteración (cubre el `continue` del
  viewer), acota el índice de `cl.clientinfo` a `MAX_CLIENTS` y
  `bfg_lightramp` a `0..5`.
- **B8/B9 — Hecho.** `CL_PrepRefresh` valida longitud de `mapname` (`<=4`
  → `ERR_DROP`) y valida el número de `CM_InlineModel` como en
  `CL_ParseConfigString`; `V_AddLightStyle` usa `style >= MAX_LIGHTSTYLES`.
- **B10 — Hecho.** `SCR_ExecuteLayoutString`: `pic` rechaza `value < 0`;
  `num` valida `index` en `0..MAX_STATS`. Además `DrawHUDStringScaled`
  acota la copia a `sizeof(line)-1`; `SCR_CenterPrint` escanea la copia
  truncada `scr_centerstring`.
- **B11 — Hecho.** `Key_Event` retorna si `key` queda fuera de
  `0..K_LAST-1` tras la normalización; `Key_KeynumToString` y
  `Key_KeynumToString_Joy` acotan `gamepadbtns`/`gpbtns_*`; `Key_Bind_f`
  valida `b`; `CompleteCommand` no escribe el NUL fuera de `key_lines`
  con comando máximo; `Key_SetBinding` comprueba `Z_Malloc`.
- **B12 — Hecho.** `UI_VMU_DeleteWait_f` retorna si `idx < 0`;
  `UI_Key_Event` acota la búsqueda vertical a `nitems` (sin bucle
  infinito con menú todo deshabilitado); `UI_FreeItem` libera `cvarname`
  de `MTYPE_TOGGLE`/`MTYPE_BITFIELD` (sin tocar el `itemnames` estático);
  `UI_ScanDir` usa temporal en `Z_Realloc` y comprueba `UI_CopyString`;
  `Parse_Toggle` acota el bit a `0..30`.
- **B13/B14/B15/B16 — Hecho.** `SCR_DrawDebugGraph` sale si graphheight
  <1; `CL_CalcViewValues` usa `lerp` en la rama predicha; beams con
  `steps > 1` para `len` (sin div/0); eliminado `Mem_Zero(&ent, sizeof(ent))`
  de `CL_AddExplosions`.

### Lote 3 — optimizaciones float/SH-4 y CPU (2026-12-29)

- **O1 — Hecho.** `CalcFov` y `AdaptFov` en float (`shz_tanf`/`shz_atanf`
  en DC, `tanf/atanf` en PC); tracker `shz_sinf/sinf`; partículas
  `*0.001f`; `CL_TrackerTrail` `shz_cosf/cosf`; todas las expresiones
  runtime double de `CL_CalcViewValues`/`CL_AddEntities`/`cl_effects`
  (alpha/alphavel/colores/constantes de spawn) pasadas a float con
  sufijo `f`; `SCR_DrawCenterString` `0.35f`; `cl_screen` constantes;
  `cl_prediction` `1.0f`; `cl_tempentities` `shz_sqrtf` en DC. Se
  mantienen las ramas `#else` PC con `cos/sin` donde sólo corre en PC
  (fuera de SH-4); no hay `double` en rutas por-frame DC del cliente.
- **O2 — Hecho.** Nuevo campo `float air_accel` en `client_state_t`
  (zero en `CL_ClearState`), actualizado en `CL_ParseConfigString` al
  recibir `CS_AIRACCEL` con `strtod`; `CL_PredictMovement` ya no llama a
  `atof()` cada renderframe.
- **O3 — Hecho.** `rogue` cacheado una vez por `CL_AddPacketEntities`.
- **O5 — Hecho.** `CL_DownloadFilter` evita `strdup`/`strtok`/`free`
  cuando `cl_nodownload_list` está vacía (default), y comprueba el
  `strdup` si no lo está.
- **O7 — Hecho.** Cache de `CalcFov` por `(fov_x,width,height)` en
  `V_RenderView` (`R_RenderFrame`).
- **O4/O6/O8 — Hecho.** Aplicados en el lote 4 (ver abajo).

### Lote 4 — seguimiento post-revisión (2026-12-29)

- **O4 — Hecho.** `cl_screen.c`: cache de opcodes del statusbar (ver arriba);
  el estado de caché se valida por contenido (`strcmp` contra `layout_src`),
  por lo que un `svc_configstring` que cambie `CS_STATUSBAR` recompila en el
  siguiente frame. Se corrigió en revisión el bug de detección de tipo
  `cstring`/`string` (el tipo se guarda antes de parsear el argumento) y los
  saltos de `if` se resuelven al `endif` textual siguiente para replicar al
  parser original incluso con anidamiento/índices inválidos.
- **O6 — Hecho.** `common/cvar.c`/`common/header/common.h`: nuevo
  `unsigned int cvar_change_serial` visible al cliente, incrementado en
  `Cvar_AddToList`, `Cvar_SetVar` (normal y latch), `Cvar_FullSet` y
  `Cvar_GetLatchedVars`; `CL_FixCvarCheats` solo recorre `cheatvars` si
  cambió un cvar o `CS_MAXCLIENTS`. En single player limpia
  `last_cheat_maxclients` para no saltarse el primer pase al volver a
  multijugador.
- **O8 — Hecho.** `backends/video/textures/pcx.c`: `PCX_Decode` sincronizado
  con el endurecido de `cl_image.c` + `GetPCXInfo` con comprobación de
  tamaño. (Verificación de no regresión: harness PCX de B4 cubre el decoder
  compartido; pendiente prueba de carga de paleta/colormap en HW.)
- **Verificación del lote 4**: `./mkdc lint` OK; `./mkdc pc`,
  `./mkdc pc --release`, `./mkdc dc`, `./mkdc dc --release` OK. Harness
  diferencial temporal de layout (fuera del repo): 1200 casos original vs
  cacheado (`ok=1200 fail=0`), incluyendo statusbars single/dm, todos los
  comandos, `client`/`ctf`, `if` anidados, índices inválidos y cambios de
  layout entre frames.

### Lote 5 — consolidación del bridge matemático (2026-12-29)

- **Problema:** había muchos `#ifdef PLATFORM_DC` en código compartido para
  elegir entre `shz_sinf`/`shz_sqrtf`/etc. y la libm float, aunque
  `arch_sh4.h` ya existe justamente para mapear las funciones estándar.
- **Bridge:**
  - `arch_sh4.h` amplía el shadowing de libm float a `sinf`, `cosf`, `tanf`,
    `asinf`, `acosf`, `atanf`, `atan2f`, `ceilf`, `floorf`, `fmodf`
    (además de `sqrtf`/`fabsf` ya presentes) usando los drop-in de SH4ZAM.
  - Se añade el par `mk_sincos_t` + `MK_Sincosf(x)`: en SH-4 es
    `shz_sincos_t`/`shz_sincosf` (un solo FSCA); en PC es un struct con
    `sinf`/`cosf` float.
- **Limpieza:** eliminados los `#ifdef PLATFORM_DC` redundantes en
  `common/shared/shared.c` (`AngleVectors2`), `cl_tempentities.c`,
  `cl_view.c`, `cl_entities.c`, `cl_effects.c` (pares sin/cos y `sinf`),
  `game/player/weapon.c`, `game/player/view.c`,
  `backends/video/refresh/r_light.c` y `backends/video/gl/gl_light.c`.
  El código compartido vuelve a usar llamadas float estándar.
- **Se mantienen a propósito** los `#ifdef PLATFORM_DC` de algoritmos
  específicos, no de alias matemáticos: `shz_inv_sqrtf`/`shz_mag_sqr3f`
  en `VectorNormalize`/`VectorLength`/`VectorLengthSquared` (FSRRA/FIPR
  con precisión/rendimiento propios), `shz_invf` en `r_light.c`
  (recíproco aproximado) y el presupuesto de partículas de `CL_RailTrail`.
- **Verificación:** `./mkdc lint`, `./mkdc pc`, `./mkdc dc`,
  `./mkdc pc --release` y `./mkdc dc --release` → OK. En DC los macros
  conservan las mismas rutinas sh4zam que antes; en PC el único cambio
  funcional es que los pares trigonométricos de efectos pasan a `sinf`/
  `cosf` float (ya sin `double` en rutas de partículas).

### Verificación del lote

- `./mkdc lint` → OK.
- `./mkdc pc` (debug PC64 GL) y `./mkdc pc --release` → OK.
- `./mkdc dc` (debug PVR+AICA) y `./mkdc dc --release` → OK.
  (`gldc`/`aldc` no instalados en el contenedor, omitidos como indica
  AGENTS.md.)
- Harness temporal de `GetWavinfo` (fuera del repo): 56 `.wav` de
  `gamedata/baseq2` coinciden con `wave` de Python (rate/width/channels/
  samples/loopstart/dataofs); corpus de WAV malformados (truncados,
  `fmt` corto, canales/rate/bits inválidos, chunk gigante) sin crash y
  con campos rechazables por `S_LoadSound`.
- Harness temporal de `SCR_LoadImageWithPalette`/`PCX_Decode`: 407 `.pcx`
  de `gamedata` cargan (`ok=407 fail=0`); PCX malformados (dimensiones
  gigantes, scanline corta en 1/2 bpp, truncados) devuelven `NULL` sin
  crash.
- Pendiente de usuario: prueba en juego PC/HW/Flycast de red/descarga,
  HUD/statusbar, entidades viewer+efectos, tracker/partículas/beams,
  menús/VMU, y dumps A/B de `CL_Frame`/`SCR_HUDLayout`/`R_DrawParticles`
  para medir O1/O2/O7 en hardware real.

---

## Bugs y riesgos

### B1. `U_REMOVE` sin `oldframe` en `CL_ParsePacketEntities`
- `src/client/cl_parse.c:449-474`.
- `oldframe` es `NULL` cuando el frame es no comprimido (`deltaframe <= 0`).
  En la rama `bits & U_REMOVE` se hace `oldindex++` y luego se evalúa
  `if (oldindex >= oldframe->num_entities)` sin comprobar `oldframe`.
- Un servidor/demo malformado puede enviar un `U_REMOVE` en un frame
  no comprimido (`oldnum = 99999`): `newnum` no es 0 → entra en la rama y
  desreferencia `NULL`. También evita el `continue` mientras el loop
  consume el resto del mensaje.
- Propuesta: usar un helper de avance que tolere `oldframe == NULL` (o
  `oldcount = oldframe ? oldframe->num_entities : 0`) y, si no hay `oldframe`,
  ignorar el `U_REMOVE` con log de error de protocolo.

### B2. `areabits` sin acotar en `CL_ParseFrame`
- `src/client/cl_parse.c:816-818`.
- `len = MSG_ReadByte(&net_message)` puede ser `-1` (EOF) o `> 32`
  (`sizeof(cl.frame.areabits)` = `MAX_MAP_AREAS/8` = 32).
  `MSG_ReadData()` escribe `len` bytes con un bucle sin comprobar
  `sizeof(areabits)`: un byte `len=255` pisa campos siguientes de
  `cl.frame.playerstate` dentro de `cl` (corrupción de estado; `-1` no
  escribe pero deja el mensaje desincronizado).
- Propuesta: validar `len >= 0 && len <= (int)sizeof(cl.frame.areabits)`;
  si no, `Com_Error(ERR_DROP, ...)` (o consumir y marcar frame inválido).

### B3. `CL_ParseDownload` sin validar `size`
- `src/client/cl_download.c:1010-1068`.
- `size = MSG_ReadShort(...)`: solo se trata el caso `-1`. Cualquier otro
  valor `< -1` o `> bytes restantes del mensaje` pasa a:
  - `fwrite(net_message.data + readcount, 1, size, cls.download)`:
    `size` negativo se convierte a `size_t` enorme; `size` grande lee
    fuera de `net_message_buffer` (1400 B).
  - `net_message.readcount += size` deja el parser desincronizado (incluso
    retrocediendo).
- Propuesta: tras leer `percent`, validar
  `size >= 0 && size <= net_message.cursize - net_message.readcount`
  (y rechazar `percent < 0`? `MSG_ReadByte` devuelve -1 en EOF; validar
  rango `0..100` o al menos `>=0`). En error `Com_Error(ERR_DROP, ...)` y
  cerrar/liberar `cls.download` si estaba abierto. Mantener el `-1`
  (server does not have this file) antes de la validación.

### B4. Decoder PCX de `cl_image.c` sin robustez
- `src/client/cl_image.c:84-366` (`PCX_Decode`).
- Riesgos con un `.pcx` malformado (p. ej. descargado o venido de assets):
  - `pcx_width = xmax - xmin` y `pcx_height = ymax - ymin` pueden ser
    hasta 65535; `full_size = (h+1)*(w+1)` en `int` puede desbordar
    (p. ej. 65536×65536 → 0) y `malloc` devuelve un bloque diminuto
    mientras los bucles escriben `full_size` lógico gigante: heap overflow.
    Con `color_planes` 3/4 y bpp 8 se multiplica por 4 sin control.
  - `line = malloc(...)` no se comprueba en ninguna rama (1bpp, 8bpp,
    2/4bpp, rgb): si falla, `PCX_RLE_Decode`/lecturas sobre `NULL`.
  - 1bpp: se lee `line[i * bytes_per_line + (x >> 3)]` sin comprobar
    que `bytes_per_line * 8` cubra `pcx_width + 1`; 2/4bpp: `line[x/div]`
    sin comprobar `bytes_per_line * div` cubra el ancho. Un `bytes_per_line`
    pequeño provoca OOB read.
  - `SCR_LoadImageWithPalette` (`:369-408`) no inicializa `*palette` en
    todos los retornos tempranos (ver B18).
- Propuesta: calcular tamaños en `size_t` con comprobación de overflow y
  límites razonables (p. ej. rechazar > 8192 por lado o producto que no
  entre en `size_t`/presupuesto), validar cobertura de `bytes_per_line`,
  comprobar todos los `malloc` (line y palette), limpiar `*pic` y salir sin
  corrupción. El decoder duplicado de `backends/video/textures/pcx.c` tiene
  el mismo patrón (fuera de `client/`, anotado para otra pasada).

### B5. WAV/estadísticas de sonido con buffers malformados
- `src/backends/sound/files/wav.c` (`FindNextChunk`, `GetWavinfo`) y
  `src/client/sound/sound.c:257-442, 610-644` (`S_GetVolume`,
  `S_GetStatistics`, `S_LoadSound`).
- `GetWavinfo` lee chunks de 4 bytes sin comprobar que queden 4 bytes,
  `last_chunk` puede apuntar fuera del buffer (Longs negativos ya se
  rechazan, pero `iff_chunk_len` enorme no), y no valida el tamaño del
  chunk `data` contra `wavlength`; `info.samples` puede quedar mayor que
  los datos reales, y `info.rate` puede ser 0.
- `S_IsShortSilence` (`sound.c:139-204`) divide por `info->rate` (0 → SIGFPE)
  y multiplica `samples*1000` en `int`.
- `S_GetStatistics` (`sound.c:292-442`) usa `do { *sound_data; sound_data++; }
  while (...)` en el delay y en attack: si el delay consume todos los
  samples (silencio inicial), el ataque lee un sample más allá de
  `sound_end`. En el barrido de fade hace `sound_data--` antes de
  comprobar `sound_data > fade_data`: con `sound_length == 0` o si
  `sound_data == fade_data` lee antes del inicio del buffer. `sound_max`
  es `short`: un sample `-32768` (`abs == 32768`) desborda el `short` al
  asignarlo.
- `S_LoadSound` llama a `S_GetVolume`/`S_GetStatistics` con
  `data + info.dataofs` e `info.samples` sin comprobar que
  `dataofs + samples * width <= tamaño del fichero` (para PCM). Un `.wav`
  malformado descargado puede provocar OOB read.
- Propuesta: reescribir los bucles de `S_GetStatistics` con `while` y
  punteros acotados (`sound_length <= 0` → longitudes 0), usar `int` para
  `sound_max`, validar `GetWavinfo` (tamaños de chunk, `rate > 0`,
  `channels 1..2`, `width 1..2`, `samples >= 0`, `dataofs` y bytes de
  `data` dentro de `wavlength`) y validar en `S_LoadSound` el tamaño
  devuelto por WAV/ADPCM (`S_LoadADPCM` debería devolver/validar el
  tamaño). `S_GetStatistics` y `S_GetVolume` solo se usan para PCM;
  ADPCM ya queda fuera.

### B6. `ent` con estado sucio entre entidades en `CL_AddPacketEntities`
- `src/client/cl_entities.c:40-649`.
- `entity_t ent = {0};` se declara una sola vez fuera del bucle. Al final de
  cada entidad normal se resetean `skin`, `skinnum`, `flags` y `alpha`
  (`:437-440`), pero la rama del jugador local (`s1->number ==
  cl.playernum + 1`) hace `continue` (`:339`) **sin** resetearlos.
- Si el jugador local tiene `RF_TRANSLUCENT`, `EF_BFG`/`EF_PLASMA`/
  `EF_SPHERETRANS` (o un `EF_COLOR_SHELL`), su `alpha`/`flags`/`skin`
  quedan en `ent` para la siguiente entidad del frame; las entidades
  siguientes que no fijen `alpha` heredan ese valor (p. ej. el modelo
  justo después del jugador puede salir translúcido). Es un bug visual
  dependiente del orden del paquete.
- Propuesta: resetear al inicio de cada iteración (después de obtener
  `cent`) los campos que no se asignan siempre: `ent.alpha = 0;
  ent.skin = NULL; ent.skinnum = 0; ent.flags = 0;` (y opcionalmente
  `ent.model = NULL`). Barato y visualmente idéntico para el caso normal.

### B7. Índices de `clientinfo` y `bfg_lightramp` sin acotar
- `src/client/cl_entities.c:205-211` y `:445-456`:
  `ci = &cl.clientinfo[s1->skinnum & 0xff];`.
  `s1->skinnum` viene de red (byte/long); el índice puede ser hasta 255,
  pero `MAX_CLIENTS` es 32 en PC y 4 en DC. `clientinfo` está dentro de
  `cl`; una lectura fuera de rango puede leer datos adyacentes y usar
  punteros `skin`/`model`/`weaponmodel` como si fueran válidos → crash
  en renderer. Ocurre en `modelindex == 255` (jugador custom) y en
  `modelindex2 == 255` (arma custom).
- `src/client/cl_entities.c:572-585`: `bfg_lightramp[s1->frame]` con
  `s1->frame` venido de red (int) sin validar 0..5.
- Propuesta: helper/validación `int ci_idx = s1->skinnum & 0xff; if
  (ci_idx >= MAX_CLIENTS) ci_idx = 0;` y usar `ci`/`baseclientinfo`;
  para `bfg_lightramp`: `(s1->frame >= 0 && s1->frame < 6) ? s1->frame : 0`.

### B8. `CL_PrepRefresh`: nombre de mapa corto e inline model sin validar
- `src/client/cl_view.c:341-342`:
  ```c
  Q_strlcpy(mapname, cl.configstrings[CS_MODELS + 1] + 5, sizeof(mapname));
  mapname[strlen(mapname) - 4] = 0; /* cut off ".bsp" */
  ```
  Si el configstring mide < 5 tras `"maps/"` (o el servidor/demo manda un
  nombre raro), `strlen(mapname)` puede ser 0..3 y `mapname[len-4]`
  escribe antes del buffer de stack. Si `CS_MODELS+1` es más corto que 5,
  `+5` se sale de la cadena (aunque dentro de la matriz de configstrings).
- `:382-384`: `cl.model_clip[i] = CM_InlineModel(name)` para cualquier
  modelo que empiece por `*`, sin validar el número (`CM_InlineModel` en
  `CL_ParseConfigString` sí lo hace). Un modelo `*999` en precache puede
  indexar la lista de inline models fuera de rango.
- Propuesta: validar longitud (mínimo `sizeof("maps/x")`/`len > 4` y
  sufijo `.bsp`; si no, `Com_Error(ERR_DROP)` o abortar el prep) y reutilizar
  la misma validación `model_num > 0 && model_num < CM_NumInlineModels()`
  para el modelo inline.

### B9. `V_AddLightStyle` off-by-one
- `src/client/cl_view.c:145-150`:
  `if ((style < 0) || (style > MAX_LIGHTSTYLES))` permite
  `style == MAX_LIGHTSTYLES` y escribe `r_lightstyles[MAX_LIGHTSTYLES]`
  fuera del array (también `Com_Error` tras el if no retorna en todos los
  casos; añadir `return`). Debe ser `style >= MAX_LIGHTSTYLES`.
  `CL_AddLightStyles` solo itera `i < MAX_LIGHTSTYLES`, pero el API es
  público dentro del cliente y cualquier otro llamador puede dispararlo.

### B10. Layout del HUD: `pic` negativo y `num` sin índice acotado
- `src/client/cl_screen.c:1233-1242`: `value = stats[index]`; solo se
  comprueba `value >= MAX_IMAGES`. Un valor negativo (stats son `short`
  con signo) hace `cl.configstrings[CS_IMAGES + value]` indexar antes de
  `CS_IMAGES` (memoria de `cl`, podría leerse como cadena y usarse en
  `Draw_GetPicSize`/`Draw_PicScaled`).
- `:1369-1378`: `value = cl.frame.playerstate.stats[(int)strtol(token,...)]`
  sin comprobar que el índice esté en `0..MAX_STATS` (a diferencia de
  `pic`/`stat_string`). Un layout malformado o servidor hostil indexa
  fuera de `stats` (lectura de memoria del `player_state_t` o antes).
- Propuesta: `(value < 0) || (value >= MAX_IMAGES)` en `pic`; en `num`
  parsear `index`, validar `(index < 0) || (index >= MAX_STATS)` y
  `Com_DPrintf`+`continue` si es inválido, como en el resto de comandos.

### B11. `cl_keyboard.c`: límites de teclas y `CompleteCommand`
- `src/client/cl_keyboard.c:1395-1441` (`Key_Event`): tras normalizar
  backtick/`~`/`^` y `toggleconsole`, hace `keydown[key] = down;` y
  `key_repeats[key]++` sin comprobar `key < 0 || key >= K_LAST`. Un
  backend/entrada con código desconocido (o `Key_Event(-1,...)` desde
  monkey/consola) escribe fuera de `keydown[]`/`key_repeats[]` (arrays
  contiguos en BSS; corrupción grave). `keybindings[key]` también se lee
  en `:1502` sin rango.
- `Key_KeynumToString` (`:913-916`): `if (keynum >= K_JOY_FIRST_BTN)
  return gamepadbtns[keynum - K_JOY_FIRST_BTN];` sin comprobar el extremo
  superior (un `keynum` corrupto o `K_LAST` lee fuera de
  `gamepadbtns[]`). `Key_KeynumToString_Joy` indexa `gpbtns_*` con
  `lbl_style` sin validar `0..2` y con `key` sin límite superior.
- `Key_Bind_f` (`:1056-1079`): comprueba `b == -1` pero luego indexa
  `keybindings[b]` y llama `Key_SetBinding`; `Key_StringToKeynum` puede
  devolver un `char` negativo o > `K_LAST` para bytes no ASCII; añadir
  `b < 0 || b >= K_LAST`.
- `CompleteCommand` (`:408-418`): copia el comando en
  `key_lines[edit_line]+1` con tamaño `MAXCMDLINE-1`, luego como máximo
  `key_linepos = strlen(cmd)+1` (≤ `MAXCMDLINE-1`) y si
  `Cmd_IsComplete(cmd)` añade un espacio e incrementa → puede valer
  `MAXCMDLINE`; la escritura final `key_lines[...][key_linepos] = '\0'`
  queda 1 byte fuera de `key_lines[edit_line]` (si el comando llena la
  línea). Propuesta: limitar la copia a `sizeof-2` y comprobar
  `key_linepos < MAXCMDLINE - 1` antes de añadir espacio/null.
- `Key_SetBinding` (`:995-998`): no comprueba `Z_Malloc` antes de
  `memcpy`; verificar si `Z_Malloc` es fatal (si no, devolver).

### B12. Menú: OOB en borrado VMU, bucle infinito y fugas
- `src/client/menu/ui_main.c:977-1023` (`UI_VMU_DeleteWait_f`):
  `idx = UI_VMU_SlotIndex(slot)` puede devolver `-1` (cualquier texto que
  no sea `SLOT0..7`, p. ej. desde consola). En el fallback síncrono
  (`:1011-1014`) hace `scan.slots[idx].listed` con `idx == -1` (lee antes
  de `slots`, solapando `auto_slot`). Validar `if (idx >= 0)` antes de
  indexar y de fijar `ui_vmu_delete_pending`.
- `:3652-3670` (`UI_Key_Event`, navegación vertical en menú de una
  columna): los `do { cursor... } while (!UI_IsItemSelectable(...))`
  dan vueltas para siempre si el menú no tiene ningún ítem seleccionable
  (p. ej. todos `QMF_GRAYED/QMF_DISABLED`, como un layout con solo
  placeholders); `nitems == 0` se salva por el `>= 0`/`< nitems` del
  final, pero con items no seleccionables no. Acotar el número de pasos a
  `nitems` y salir si no hay ninguno.
- `ui_script.c:996-1064` (`UI_FreeItem`): `Parse_Toggle` crea
  `MTYPE_TOGGLE`/`MTYPE_BITFIELD` con `cvarname = UI_CopyString(...)`,
  pero el `switch` de liberación no incluye esos tipos → fuga de una
  cadena por cada toggle/bitfield cada vez que se recarga/limpia el menú.
  Añadir `case MTYPE_TOGGLE: case MTYPE_BITFIELD:` liberando `cvarname`
  (no `itemnames`, que es estático `yes_no`).
- `ui_main.c:1659-1693` (`UI_ScanDir`): en el crecimiento
  `names = Z_Realloc(names, ...)`, si falla deja `names == NULL` con
  `n > 0`; el `break` solo sale del bucle interno y la siguiente
  iteración de `for (dir...)` vuelve a entrar con `for (k=0;k<n;k++)
  strcmp(names[k]...)` → NULL deref. Usar un temporal `grown` y salir
  limpiamente (o conservar `names` original).
- `UI_ScanDir` tampoco comprueba `UI_CopyString` nulo antes de asignar
  `names[n++]` (si `CopyString` puede devolver NULL en OOM, revisar).
- `UI_VMU_PollScan`/`UI_VMU_DeleteWait_f`: el estado `ui_vmu_delete_pending`
  solo debe contener `0..7` o `-1`.

### B13. `SCR_DrawDebugGraph`: división/módulo por cero
- `src/client/cl_screen.c:126-163`.
- `scr_graphheight` es cvar de usuario (default 48, sin mínimo). Si se
  pone `0` (o negativo) y `scr_netgraph`/`scr_timegraph`/`scr_debuggraph`
  está activo: `h = (int)v % (int)scr_graphheight->value` → SIGFPE; además
  `-v / scr_graphheight->value` y alturas negativas. Propuesta: leer
  `int gh = (int)scr_graphheight->value; if (gh < 1) return;` y usar `gh`
  en todos los cálculos (y `Draw_Fill` con altura `gh`).

### B14. `CL_CalcViewValues`: `lerp` vs `cl.lerpfrac` en pausa
- `src/client/cl_entities.c:782-803`.
- La rama predicha calcula `backlerp = 1.0f - lerp;` (donde `lerp = 1.0f`
  si `cl_paused->value`) pero interpola `viewoffset` con
  `cl.lerpfrac`, no con `lerp`. En pausa la vista queda a medio interpolar
  offsets mientras el error de predicción usa `backlerp = 0`; el resto de
  ramas usan `lerp`. Propuesta: sustituir `cl.lerpfrac` por `lerp` en
  `:801`.

### B15. División por `steps - 1 == 0` en beams
- `src/client/cl_tempentities.c:1320-1323` (`CL_AddBeams`) y
  `:1484-1486` (`CL_AddHeatBeams`).
- `steps = CL_Ceilf(d / model_length)`: para `0 < d <= model_length`
  vale `1`; `len = (d - model_length) / (steps - 1)` divide por cero →
  `-Inf`/NaN en `org` (se añade una entidad con posición ya calculada,
  luego el bucle termina, pero es UB de FP y deja NaN en `org`).
  Propuesta: `if (steps < 2) len = 0.0f; else len = ...;`.

### B16. `CL_AddExplosions`: `Mem_Zero` al puntero
- `src/client/cl_tempentities.c:1525`: `Mem_Zero(&ent, sizeof(ent));`
  con `entity_t *ent` borra el puntero local (4/8 bytes), no la entidad
  (además `ent` se reasigna en el bucle). Es un resto inocuo pero confuso;
  eliminar o cambiar por inicialización de `*ent` si se quería eso.
  (Las explosiones se inicializan con `Mem_Zero` en `CL_AllocExplosion`.)

### B17. `Con_DrawNotify`: offset negativo del chat
- `src/client/cl_console.c:655-670`.
- `s = chat_buffer; if (chat_bufferlen > (viddef.width >> 3) - (skip + 1)) s += chat_bufferlen - ((viddef.width >> 3) - (skip + 1));`
  Si `(viddef.width >> 3) - (skip + 1)` es negativo (ventana muy
  estrecha o `viddef.width < 48`), `s` apunta antes de `chat_buffer`;
  luego `while (s[x]) x++` lee memoria previa y `Draw_StringRow` dibuja
  basura. Acotar `maxchars = (viddef.width >> 3) - (skip + 1); if
  (maxchars < 0) maxchars = 0; if (chat_bufferlen > maxchars) s +=
  chat_bufferlen - maxchars;` (o no dibujar si no cabe).

### B18. `SCR_LoadImageWithPalette`: `*palette` sin inicializar
- `src/client/cl_image.c:369-391`.
- Al principio inicializa `*pic = NULL`, pero no `*palette = NULL`; si
  `!raw || len <= 0` o `len <= sizeof(int)` retorna sin fijar la paleta.
  El llamador (`backends/video/cin/player.c:181`) puede recibir
  `pal_in` sin inicializar si el fichero falta/es corto. Inicializar
  `if (palette) *palette = NULL;` al inicio (como hace `LoadPCX`).

### B19. Lectura no alineada del prefijo connectionless
- `src/client/cl_network.c:805`: `if (*(int *)net_message.data == -1)`.
- `net_message.data` es `byte *` (`net_message_buffer`, BSS) y no hay
  garantía de alineación a 4 bytes; en SH-4 una carga alineada no
  garantizada puede fallar/trampa según configuración/toolchain, y el
  compilador puede asumir alineación. Además lee 4 bytes aunque el
  paquete sea menor que 4.
- Propuesta: comprobar explícitamente
  `cur_size >= 4 && data[0] == 0xFF && data[1] == 0xFF && data[2] == 0xFF && data[3] == 0xFF`
  (equivalente a `-1` en little endian y sin UB). `MSG_BeginReading`/
  `MSG_ReadLong` ya leen byte a byte.

### B20. `CL_Setenv_f` y `putenv` con buffer de stack
- `src/client/cl_main.c:327-367`.
- `char buffer[1000]; ... putenv(buffer);` POSIX `putenv` almacena el
  puntero al string (no copia). Al salir de la función, `environ` apunta
  a stack reutilizado: cualquier `getenv` posterior lee basura; puede
  corromper `environ` si se llama varias veces. Propuesta: usar
  `setenv(nombre, valor, 1)` (newlib/KOS y glibc lo soportan) o memoria
  persistente (STATIC/heap) y no liberar; `setenv` es preferible y copia.
- Es un comando de consola raro; prioridad baja, pero es un bug claro.

### B21. `CS_SOUNDS` acotado con `MAX_MODELS`
- `src/client/cl_parse.c:1228`: `(i < CS_SOUNDS + MAX_MODELS)` en vez de
  `MAX_SOUNDS`. Hoy `MAX_MODELS == MAX_SOUNDS == 256` en ambas
  plataformas (`limits_*.h`), así que no es explotable, pero si algún
  día se separan las constantes el rango queda incorrecto. Cambiar a
  `MAX_SOUNDS` (y de paso revisar `CS_PLAYERSKINS` etc. ya usan su
  constante correcta).

---

## Optimizaciones

### O1. Matemática `double` en rutas calientes del cliente (SH-4)
Contexto: `AGENTS.md` → *SH-4 / Dreamcast Pitfalls* (FPSCR.PR=1 +
FTRV/FIPR) y commits previos `69542998`/`1455a693` ya pasaron a float/FSCA
parte de `cl_effects.c` y `sound.c`. Quedan sitios por-frame o por-partícula:

1. **`cl_view.c:448-466` `CalcFov`** — `tan(fov_x/360*M_PI)` y
   `atan(height/x)` en `double` (libm con constantes `double`), llamado
   **cada renderframe** desde `V_RenderView`: `cl.refdef.fov_y = CalcFov(...)`.
   Impacto doble: coste de libm double y riesgo de modo PR si el compilador
   reordena alrededor de operaciones inline asm/sh4zam en el mismo TU/ruta
   (aunque `CalcFov` no ejecute FTRV directamente, el patrón del proyecto es
   eliminar double de rutas de render). Propuesta: `float` + `shz_tanf`/
   `shz_atanf` en DC (`tanf`/`atanf` en PC) con `(float)M_PI`, y cachear
   por `(fov_x,width,height)` (O7) para no recalcular si no cambia.
2. **`cl_entities.c:732-749` `AdaptFov`** — usa `tanf/atanf` (float, OK para
   precisión) pero podía usar `shz_tanf`/`shz_atanf` en DC para evitar libm;
   además `V_RenderView` llama a `CalcFov` cada frame aunque `horplus` esté
   activo y `fov_x` sea constante.
3. **`cl_entities.c:614` `EF_TRACKERTRAIL`** — `sin(cl.time / 500.0f)`
   llama a `double sin()` **por entidad por frame** (efecto activo de
   tracker/rail). Usar `sinf` en PC y `shz_sinf` en DC con `float t =
   (float)cl.time * 0.002f`.
4. **`cl_entities.c:810, 818-820` `CL_CalcViewValues`** — `* 0.01` y
   `* 0.125` con literal double en expresiones runtime por frame
   (`cl.predicted_step * (100-delta) * 0.01`, `pmove.origin[i] * 0.125`
   ×3). Pasar a `0.01f`/`0.125f` (y `1.0f` en `1.0 - ...`).
5. **`cl_particles.c:209` `CL_AddParticles`** — `time = (cl.time - p->time)
   * 0.001;` **por partícula viva por frame** (hasta 2048): además de
   double, es una promoción de toda la expresión a double por partícula.
   Usar `0.001f`. También `CL_ParticleEffect` (`:104`) tiene
   `-1.0 / (0.5 + frandk() * 0.3)` con literales double en el spawn;
   pasar a `f`.
6. **`cl_effects.c`** — quedan literales/operaciones double dentro de
   bucles de spawn/sustain por frame:
   - `:883` `p->alphavel = -1.0 / (1.0 + frandk() * 0.3)` (Logout).
   - `:920` `p->accel[2] = -PARTICLE_GRAVITY * 0.2` (ItemRespawn).
   - `:1250` `dec = 0.5` (constante, menor).
   - `:1805, 1814` `count = (int)n * 162 / 20000.0` (FlyEffect).
   - `:2338` `frandk() > 0.3`, `:2349` `-1.0f / (3.0 + ... 0.5f)`.
   - `:2603` `self->magnitude * 0.1 * crandk()` (`ParticleSteamEffect2`).
   - `:2616` `alphavel = -1.0 / (0.5 + frandk() * 0.3)`.
   - **`:2668` `CL_TrackerTrail`: `VectorMA(move, 8 * cos(dist), up, p->org)`**
     → `double cos()` por partícula por frame (Tracker activo). Usar
     `cosf`/`shz_cosf`.
   - `:2792` `45.0 * ratio`, `:2832` `200.0 * ratio`,
     `:2865-2866` `45.0`/`40.0` en `CL_WidowSplash` (spawn bursts).
   - `:163,178` `cl.time + 0.1`; `:247` `cl.time + 1.0`; `:171`
     `0.05` como argumento (convertir a `f`).
   - `cl_entities.c:606-644` colores literales double en llamadas a
     `V_AddLight` (conversión a float en parámetro, menor, pero alinear a `f`).
7. **`cl_screen.c:419`** — `y = (viddef.height * 0.35) / scale;` en
   `SCR_DrawCenterString` (pantalla de centerprint, cada frame mientras
   esté visible); pasar a `0.35f`.
8. **`cl_view.c:690`** — `cl.refdef.time = cl.time * 0.001;` (rama paused
   stereo); `:635-637,686-688` `1.0/16` (constantes, usar `0.0625f`/
   `1.0f/16.0f`); `:639` ya usa `0.001f`.
9. **`cl_prediction.c:182`** — `t.fraction < 1.0` → `1.0f` (menor, pero
   evitar promoción en función de predicción que corre cada renderframe).
10. **Menú `ui_main.c:1561, 2193`** — `fabs(atof(...) - v) < 0.001f`
    en `SpinControl_Draw/Keydown` (solo con menú abierto): `atof` devuelve
    double y se parsea cada frame en `Draw` para listas numéricas; pasar a
    `fabsf((float)atof(...) - v)` o mejor parsear una vez/cachear; no es
    crítico de gameplay pero está en el render de menú.

Propuesta de lote: sustituir todo lo anterior por `float` + `f` y usar
`shz_sincosf`/`shz_sinf`/`shz_cosf`/`shz_atanf`/`shz_tanf` en DC (en PC
`sinf/cosf/atanf/tanf`). Mantener los valores visuales lo más cerca posible
(los radios/ángulos son los mismos; sólo cambia la precisión float ya usada
en el resto de efectos).

### O2. `pm_airaccelerate` recalculado con `atof()` cada renderframe
- `src/client/cl_prediction.c:286`:
  `pm_airaccelerate = atof(cl.configstrings[CS_AIRACCEL]);`
  `CL_PredictMovement()` se ejecuta en cada `renderframe` (no sólo packet
  frame): parsea el configstring con `atof` (double) todos los frames. En
  DC además `atof`/`strtod` ya se usa en otros sitios (cvar), pero aquí el
  coste es por frame.
- Propuesta: añadir `float airaccel` a `client_state_t` (se pone a 0 en
  `Mem_Zero(&cl)` de `CL_ClearState`), actualizarlo en
  `CL_ParseConfigString` cuando `i == CS_AIRACCEL` con
  `cl.airaccel = (float)strtod(cl.configstrings[i], NULL)` (una vez por
  mapa/cambio), y en `CL_PredictMovement` usar `pm_airaccelerate =
  cl.airaccel;`. Comportamiento idéntico (mismo parser, mismo valor 0 si
  falta el configstring).

### O3. `strcmp(game->string, "rogue")` dentro del bucle de entidades
- `src/client/cl_entities.c:386-430`: en cada entidad con
  `EF_COLOR_SHELL` se hacen hasta dos `strcmp(game->string, "rogue")`
  (uno por `RF_SHELL_HALF_DAM`/`RF_SHELL_DOUBLE`). `game` es cvar estable
  durante el frame. Cachear `qboolean rogue = (strcmp(game->string,
  "rogue") == 0);` una vez al inicio de `CL_AddPacketEntities` y usar
  `rogue` (el `static const cvar_t *game` ya se resuelve una sola vez).

### O4. Cache del layout del HUD (`SCR_ExecuteLayoutString`)
- `src/client/cl_screen.c:1150-1560`, llamado cada renderframe de juego
  vía `SCR_DrawStats` (`:1567-1570`) con
  `cl.configstrings[CS_STATUSBAR]` (~1 KB de texto).
- Cada frame se hace `COM_Parse` por token (copiando a `com_token`),
  `strtol` por número y `strcmp` por comando: decenas de tokens/strcmps
  por frame de HUD, más aún en layouts mod. `statusbar` cambia sólo
  cuando el servidor manda `svc_configstring` de `CS_STATUSBAR..END` o al
  cargar mapa.
- **Implementado (O4):** `SCR_CompileLayout` pre-tokeniza el source en
  `layout_cmds[]` (tipo enum + `arg[6]`), copia las cadenas de
  `string`/`cstring`/`picn` a un pool estático y `SCR_ExecuteLayoutCached`
  recorre esa lista sin `COM_Parse`/`strtol`/`strcmp`. El caché se valida
  por contenido del source (`layout_src`); cualquier cambio recompila. Si
  un layout es demasiado grande o tiene `client`/`ctf` inválidos (donde el
  parser original consumiría tokens distinto), cae al parser original
  `SCR_ExecuteLayoutString`. `SCR_DrawLayout` (cl.layout dinámico) sigue
  con el parser original. Verificado con harness diferencial de 1200 casos
  (mismo trace de dibujo que el parser sin caché).

### O5. `CL_DownloadFilter`: evitar `strdup`/`free` por fichero
- `src/client/cl_download.c:784-841`.
- Cada comprobación de fichero (precache de modelos/sounds/pics/skins/texturas
  en servidores remotos; también `download` de consola) hace
  `strdup(cl_nodownload_list->string)`, `strtok` y `free`. Con la lista
  vacía (default) malgasta allocador/ramcast en cada archivo; en DC el
  allocador es el managed heap.
- Propuesta: si `cl_nodownload_list->string[0] == '\0'`, saltar directamente
  el bloque de filtro. Si no está vacía, recorrer tokens en un buffer de
  stack (p. ej. `char list[256]` con `Q_strlcpy`; o parsear por delimitadores
  ' ' in-situ sobre una copia acotada) sin `strdup`/`free` por fichero.
  Mantener el orden de comprobaciones (`..`, extensiones, lista, exists)
  y el mismo comportamiento de match (`Q_strcasestr`).

### O6. `CL_FixCvarCheats`: coste por frame en multiplayer
- `src/client/cl_main.c:772-803`.
- Se llama desde `CL_Frame` en cada packet/render frame. En single player
  sale pronto con `strcmp(cl.configstrings[CS_MAXCLIENTS], "1")` (barato
  pero cada frame); en multiplayer recorre `cheatvars` (16 entradas) y
  hace `strcmp` de cada cvar contra su valor esperado cada frame.
- **Implementado (O6):** fast-path `maxclients[0]=='1' && maxclients[1]=='\0'`
  (o vacío); en multijugador se salta el barrido si ni `CS_MAXCLIENTS` ni
  `cvar_change_serial` cambiaron desde el último pase. El serial se
  incrementa en todas las escrituras de cvars de `cvar.c`. Al entrar en
  single player se limpia `last_cheat_maxclients` para forzar el pase
  completo al volver a multijugador. Comportamiento de reset de cheats
  equivalente al original (difiere sólo el frame exacto ya que el scan
  ocurre al cambiar un cvar).

### O7. Cache de `CalcFov`
- `src/client/cl_view.c:697-698` `cl.refdef.fov_y = CalcFov(cl.refdef.fov_x,
  cl.refdef.width, cl.refdef.height)` se ejecuta cada `V_RenderView`.
- `fov_x` depende de `fov`, `horplus`, resolución y pausa; en el caso común
  (90 grados, 4:3/16:9 fijo) es constante durante toda la sesión.
- Propuesta: guardar `last_fov_x/last_w/last_h/last_fov_y` estáticos y solo
  recalcular si cambia alguno. Visualmente idéntico (misma función), ahorra
  la trig por frame incluso tras pasar `CalcFov` a float/sh4zam.

### O8. Observación fuera de `client/`: `backends/video/textures/pcx.c`
- El decoder `LoadPCX`/`GetPCXInfo` de `src/backends/video/textures/pcx.c`
  contiene el mismo `PCX_Decode` copiado que `cl_image.c` (mismos riesgos
  de B4) y `GetPCXInfo` lee `pcx_t` sin comprobar longitud del fichero.
- **Implementado (O8):** `PCX_Decode` de `pcx.c` igualado al endurecido de
  `cl_image.c` (límites 8192x8192/64 MiB, `size_t`, scanlines cortas,
  `malloc` nulos, limpieza de `*pic`/`*palette`, líneas/paletas a cero) y
  `GetPCXInfo` valida `len >= sizeof(pcx_t)` (usa `LittleShort` para
  `xmax`/`ymax`) antes de leer el header.

---

## Verificación prevista

- `./mkdc lint` (auditoría de macros vectoriales SH-4; debe seguir OK).
- `./mkdc pc` y `./mkdc pc --release` (debug + release PC).
- `./mkdc dc` y `./mkdc dc --release` (PVR + AICA; GLdc/ALDC no instalados
  en el contenedor según AGENTS.md).
- Pruebas funcionales en PC/DC/Flycast/HW pendientes del usuario:
  - Parseo de red: frames con `U_REMOVE` (si es posible demo/servidor
    hostil o test unitario), descarga UDP/HTTP de PCX/WAV malformados,
    `statusbar` con stats negativos/índices raros.
  - Render: entidades con viewer + efectos (BFG/plasma/translúcido),
    tracker activo, partículas, centerprint, HUD/Layout, pausa con
    predicción y `horplus`.
  - Sonido: WAV/ADPCM normales y malformados (si se prueba), `soundlist`.
  - Menú: navegación con todos los ítems deshabilitados, recarga con
    `menu_load` (medir fugas), borrado VMU con slot inválido.
  - Métricas A/B (si se dispone de dump): `CL_Frame`, `SCR_HUDLayout`,
    `SCR_Stats`, `R_AliasEmit`, `R_DrawParticles` antes/después de O1/O2/O4/O6.
- Harness diferencial de layout O4 (hecho en PC): 1200 casos original vs
  cacheado con trace idéntico (`ok=1200 fail=0`).

---

## Notas de implementación

- Aplicar por lotes pequeños y compilar después de cada uno; mantener
  cambios visualmente neutros en O1/O2/O3/O7 y validar O4 con el harness
  diferencial antes de llevarlo a HW.
- Respetar estilo del proyecto: locales al inicio de la función (sin
  bloques anónimos), `Mem_Zero`/`Mem_Set`/`Mem_Copy` en vez de `memset`/
  `memcpy` donde aplique, y no introducir `double` en rutas SH-4.
