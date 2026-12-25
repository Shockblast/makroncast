# Investigación de métricas — estado y pendientes

Fecha: 2026-12-11. Sesión de auditoría nacida de «quedan métricas pendientes
consumiendo CPU; no recuerdo qué medía cada una (carga de archivos, KOS,
sh4zam)». Este documento es el punto de continuación: lo aplicado, la
evidencia y lo que queda. **Actualizado 2026-12-12** (§8): ronda A/B en
viewpoint fijo con protocolo validado (reset + `sys/game` + VMU completa),
coste del multiply/glow/flares cuantificado, y nota lateral sobre el reset
de TA estilo Katana.

## 1. Mapa del sistema (verificado en código)

- Núcleo: `src/backends/metrics/metrics.c` + `src/common/header/metrics.h`
  (macros Tier-1). Solo se enlaza en `MODE=debug` (`Makefile`, `objs_common.mk`
  `METRICS_OBJS_`); en release todo se expande a no-op. `cvars_stub.c` sí va
  siempre enlazado (punteros NULL en release).
- Cvars: `cl_metrics_profiling` (timers/contadores), `cl_metrics_mem`
  (gauges), `cl_metrics_threshold` (filtro de timers pequeños).
- Inventario de nombres en el árbol: 58 timers `Metrics_Begin/End`,
  21 `Accumulate*` + ~22 contadores por-id (`PVR_MetricCount` y familia),
  31 gauges (RAM 18 incl. KOS 4, VRAM 5, PVR/TA 8). Total ~125 únicos en
  build PVR-DC.
- Bridges con publicación: `metrics_ram.c` (gauges RAM/KOS/SRAM, por frame
  vía dispatcher; peaks siempre), `metrics_vram.c` (event-driven en
  upload/free de texturas), `metrics_pvr.c` (`PVR_RegMs/RndMs/FrameMs/Fps/
  VtxBuf/2D*` desde `pvr_get_stats()` de KOS).
- Salidas en HW/emulador: overlays en `cl_metrics.c`, `metrics_dump`
  (consola/serial) y `metrics_dump_save` (VMU `MKMETR`), freeze-report
  `frzreport[_save]` (`MKFRZ`, auto-hook por stall en `pvr_backend.c`),
  `loadreport[_save]` (VMU `MKLOAD`, Fase 0b, §4).

## 2. Cambios aplicados en esta sesión

### Punto 1 — Gate de grabación (ahorro en builds debug)

`_Metrics_Begin/_End`, `Metrics_AccumulateTime/Count` y `Metrics_CountById`
(`metrics.c`) ahora retornan de inmediato si `cl_metrics_profiling == 0`:
sin escaneo `FindMetric` ni lectura de reloj por callsite (antes pagaban
ambos siempre en debug, overlay apagado incluido). `_Metrics_Begin` apila
un centinela `-1` para mantener emparejado el stack si el cvar cambia a
mitad de frame. `Metrics_SetGauge` queda **sin gate** a propósito (alimenta
`cl_metrics_mem`, no el cvar de profiling).

⚠️ **Cambio semántico**: con profiling apagado ya no se acumulan timers ni
contadores — `metrics_dump`, el freeze-report y los contadores citados por
`loadreport` (MCMD_*, FS_*, TEXCHECK) exigen `cl_metrics_profiling 1`
activo durante la escena medida. Los timers FS ya exigían esto
(`fs_api.c` gatea con `Metrics_Enabled()` desde antes). Confirmado en vivo
por el usuario: dump funciona, overlay a x2 no muestra acumulados (solo
valores del último frame; a x2 son ~47 filas y el propio overlay costaba
4.7 ms/frame en debug).

### Punto 4 — Restos diagnósticos siempre-activos en release, ahora bajo `#if ENABLE_METRICS`

- `pvr2d_quads/verts` (`pvr_draw.c`): incrementos guardados (sin reset en
  release; el reset solo existía en el publisher debug).
- Contadores `lm_c_*` (`pvr_surf.c`, pase de lightmaps): declaraciones,
  incrementos y prints `r_speeds` guardados.
- `steps_decoded++` (`mcmd2.c`): guardado (el lector en `models.c` ya lo
  estaba).
- `fpscr_bad_frames` (`pvr_backend.c`): el contador era mudo (nadie lo
  leía); ahora imprime una línea por boot al detectar PR=1 (el re-assert
  PR=0 no cambia).
- **No tocado a propósito**: `PVR_TAHot()`/`pvr_get_stats()` por frame y
  el detector de stall (ver §5, punto 3).

### Punto 2 — Saturación del registro (confirmada en vivo)

`MAX_METRICS` 96 → **160** (`metrics.c`). Evidencia: en un `metrics_dump`
real de base1 faltaban por completo `MCMD_*` y los sub-timers de alias
(`R_AliasEmit/Xform/Cull/...`) pese a `R_DrawEntities` activo — el registro
se llenaba antes de la primera entidad dibujada y el resto nunca se
registraba (y cada llamada seguía escaneando las 96 entradas). El build
PVR-DC registra ~125 nombres; PC-GL ~74 (cabía). Coste: BSS solo-debug.

### Relacionados (misma sesión, no son métricas pero salieron de los dumps)

- **Negative cache de `LoadPVR`** (`pvr.c`): `PVR_FAILED_MAX` 64 → 512.
  Un mapa completo acumula ~240 nombres ausentes (twins `_glow` sin arte);
  a 64 se reintentaban en cada resolve (23× el mismo texture en base1).
- **Diagnóstico de `FS_LoadFile`** (`fs_api.c`): prints `Com_DPrintf` del
  motivo de -1 (open / alloc zone|hunk / short read persistido) en rutas
  de carga real. Permanente, solo camino de error.
- **Scratch transitorio en `FS_LoadFile`** (`fs_api.c`): reserva única de
  128 KB asignada en el primer load zone (heap íntegro) que sirve de
  fallback cuando el `Z_Malloc` del buffer falla por fragmentación
  externa. `FS_FreeFile` lo reconoce y no libera. Restricción documentada:
  el consumidor debe ser síncrono (LoadPVR/ADPCM/parsers lo son).
  Pendiente conocido: el sniff de precache carga `.md2` de hasta ~332 KB
  (`soldier/tris.md2` sigue fallando a propósito >128 KB). Subir el
  scratch a 512 KB costaría ~17% del managed heap reservado; alternativa:
  sniff por hunk.
- **Bug `SV_AllocBaseline` (causa del `Illegible server message`)**:
  `Z_Realloc` de crecimiento devolvía NULL en heap fragmentado (restart
  de mapa) y el código seguía con `sv.baselines = NULL`, operando sobre
  `NULL+i*84` (en Flycast no crashea: devuelve floats de lo mapeado ahí).
  Entidades con `number > SHRT_MAX` hacen que `MSG_WriteDeltaEntity`
  retorne tras el byte de comando → stream desincronizado en cliente.
  Fix: si el realloc falla se conserva bloque y capacidad previos; las
  entidades fuera de capacidad quedan sin baseline (fallback NULL ya
  soportado por `SV_EmitPacketEntities`). **Confirmado resuelto en log**
  (0 illegible/bad-cmd tras el fix). El `memset` cacheado en el zero del
  tail (antes `Mem_Zero` SQ) se mantiene como parte del mismo parche.
- **Trazas temporales aún puestas** (retirar tras verificar): `addbaseline`
  (`sv_user.c`), `createbaseline` (`sv_init.c`), `baseline ent=` en
  `CL_ParseBaseline`. El volcado `CL_DumpMessageTail` en illegible
  (`cl_parse.c`) se queda como forense permanente (solo camino de error).

### Análisis de ramcast (sospechoso inicial, exonerado en lo principal)

Revisados los commits 2026-12-10/11 (next-fit `8654e9d`, default `471b6e1`,
híbrido `3e3e9b1`): búsqueda, split, coalesce, cursor y `Mem_Realloc`
correctos a lectura; stress en PC contra `libramcast_debug_pc` imitando
el patrón de baselines (crecer por realloc + churn + liberar ×60...) pasa;
el `Mem_Realloc` instalado en el sysroot DC coincide con el repo;
`Mem_Copy` es el `memcpy` de newlib (cacheado, desensamblado verificado).
Los fallos de alloc >16 KB en precache son OOM por fragmentación según
diseño (best-fit devuelve NULL si el hueco mayor < petición) — de ahí el
scratch. Queda sin ejercitar en PC todo lo SQ/D-cache específico de DC
(`shz_memset8`, `dc_mem_copy_sq`): si en HW real nunca pasó, la parte
SQ del zero de baselines pudo ser divergencia de emulación `movca.l` en
Flycast; el `memset` cacheado lo cubre en ambos mundos.

**Resolución (2026-12-11, a petición del usuario)**: el default de
búsqueda de ramcast vuelve a **first-fit** (el híbrido next-fit queda
opt-in con `-DRAMCAST_NEXT_FIT`). Causa raíz de la cascada de fallos de
alloc del día: la adopción del híbrido el 10–11 dic (commits
`471b6e1`/`3e3e9b1`, instalado 11-dic 05:45, coincidiendo con el
commit de Makroncast `871f9224` que lo hizo enlazar de verdad). En el
pattern de precache del juego (heap gestionado de ~2.5 MB, churn masivo
+ caches retenidas), el cursor errante fragmenta el tail hasta dejar
huecos <14–32 KB en el pico de registro; con first-fit el heap se
empaqueta desde la cabeza y el hueco grande final queda disponible,
como antes de diciembre. Los parches de Makroncast de esta sesión
(scratch precalentados, carga perezosa de sfx, expulsión SRAM,
re-promoción, chequeo de NULL en baselines) se mantienen como defensa
en profundidad independiente del buscador. Verificación A/B pendiente
por el usuario con `mem_analyze` (score + `largest_free_block`) tras
precache en power2/base1/bench_items.

## 3. Evidencia de los dumps (qué se estaba midiendo y para qué)

| Bloque | Qué medía | Para qué / resolución |
|---|---|---|
| `FS Open/Seek/Read Time`, `FS_Stat`, `FS Read Bytes` | Coste GD-ROM por tipo de operación en precache | Tormenta de precache: seeks 150–300 ms/ud en HW real. FS Open lifetime en base1: 1991 ms/7353 ud; Read 1398 ms/448 ud (5.7 MB). |
| `TEXCHECK_ONE/N`, `DL_Start`, `DLCALL_N` | Loop de chequeo de texturas del precache | 637 checks; en frío costó 73.4 s en el estudio Fase 0b. |
| `RAM_KOS_Used/Sbrk/Headroom/Static` + peaks | sbrk de KOS vs islas ramcast en 16 MB | Dimensionado de islas; `mem_peaks` tras jugar. |
| `PVR_RegMs` vs `PVR_RndMs`, `PVR_FrameMs/Fps`, `PVR_VtxBuf`, `pvr_stats`, `pvr_tareg`, `pvr_testtri` | Submit CPU (SQ) vs render TA: fill-bound vs vertex-bound | Diagnóstico pantalla negra/hang TA: era lib KOS obsoleta (`eb8a0243`); strips vacíos cuelgan la TA. Nota: en Flycast `vtx_buffer_used` vale 0 (el registro `PVR_TA_VERTBUF_POS` no se modela; el propio KOS lo comenta) → `PVR_TAHot()` nunca se activa bajo emulador. |
| `R_AliasXform` vs `R_AliasEmit` (shade/emit) | Transform FTRV vs emisión en alias | Hoists + FSRRA del plan sh4zam (emit submit/SQ-bound). |
| `MCMD_Cold/Resume/Hit/PoolHit/Evict/Steps` | Trabajo de decode MCMD y aciertos de pool | Decisión pool=12 slots (Fase 5); sin pool eran ~60 ms/frame en escenas densas. |
| `R_GlowSnapAlloc/Copy`, `R_GlowSnap/Rebuild` | Coste del snapshot de glow | Pool de glow y fast-paths posteriores. |
| Split `SCR_Crosshair/HUDLayout/Speed` | Bisect de un 8.5 ms en UI | Atribución del coste de HUD. |
| `peak_time` de sesión en timers | Espigas sin cazar el frame exacto | Picos tipo `S_Music` (I/O); `CL_Frame max=4574 ms` en el dump = la propia carga del mapa. `metrics_reset` por escena A/B. |
| Freeze-report `MKFRZ` + auto-hook | Foto del estado ante stall de render | Consolida PVR TA + grupos de métricas + contexto de vista en VMU. |

## 4. Fase 0b — medición de carga de assets (campaña cerrada, código desactivado)

`metrics_load.{c,h}` + parser `stuff/tools/python/loadreport.py` (se
conserva siempre). Ventana `MLOAD_Reset` (precache) → `MLOAD_FinishMap`
(`R_EndRegistration`). Kinds: TEX (load real por textura), MODEL
(registro, incl. fila `:sniff`), SND (solo cargas frescas), MCB (sección
MCBSP: split GD-ROM vs SH-4), LM (bake+seal), MAP (total), PHASE
(`cmclient/envcheck/texcheck/sounds/refresh/endreg/sky` + breadcrumbs
`at-*`). Todos los callsites bajo `#if ENABLE_METRICS` (verificado).

Resultado ya aplicado (`IA/mapload-plan.md`): base1 en HW real 82.9 s →
17.4 s (glow.list pre-bakeada −59.6 s; bounds-from-grids −5.8 s). El
waterfall atribuyó el grueso a `texcheck` en frío y al sniff de modelos.
**Pendiente formal**: hito M5 de `IA/PLAN-sh4der-pvr.md` — verificar el
binario release «sin rastro» (`nm`/`strings` buscando MLOAD/MKMETR;
ojo: `frzreport` **sí** está en release a propósito, `cl_metrics.c` va
siempre enlazado con ~32 KB de BSS en DC).

## 5. Pendiente / siguientes pasos

- [x] **Punto 3 aplicado**: `pvr_get_stats()` se pide una vez por
  frame en `PVR_BeginFrame` (tras `pvr_wait_ready`) y se cachea para
  el stall-detector y `PVR_TAHot()` (antes: llamada por entidad).
  El publisher por frame de `metrics_pvr.c` conserva su lectura
  (una por frame, despreciable).
- [x] **Dump unificado frame+freeze**: un solo emisor agrupado
  (`Metrics_DumpUnifiedEmit` en `cl_metrics.c`, weak en `metrics.c`
  con fallback plano para builds sin cliente): cabecera de contexto
  + línea PVR + grupos por subsistema (con grupo `hw-counters`
  nuevo) + sección de lifetimes. Lo usan `metrics_dump`,
  `metrics_dump_save`, `frzreport[_save]` y el auto-hook de stall.
- [x] **Bridge de contadores hardware SH-4** (`metrics_perfctr.c`,
  PRFC1 libre de KOS; PRFC0 queda para el timer de KOS): rota 6
  eventos (misses de caché D/I, freezes de pipeline por miss,
  FPU, branches) cada ~300 frames publicando `HW_*` como
  contadores acumulativos. Gauges `PVR_OpbOver[Max]` añadidos desde
  `pvr_stats_t`. En Flycast los PMCR pueden no modelarse (ceros);
  en HW son exactos.
- [x] **M5 verificado**: binario release sin símbolos
  `_Metrics_/_MLOAD_/_PerfCtr` ni strings `MLOAD-/MKMETR/MKLOAD`
  (solo quedan los stubs de cvars y el esqueleto de freeze-report
  siempre enlazado en `cl_metrics.c`, por diseño).
- [ ] **Sniff >128 KB**: `soldier/tris.md2` (332 KB) sigue fallando el
  alloc en precache → sus skins no se precargan por esa ruta. Decidir:
  scratch mayor vs sniff por hunk.
- [x] **Modelos no visualizados en primera carga (proceso fresco),
  visibles en la segunda**: causa raíz hallada y parche aplicado
  (pendiente de verificación del usuario). `PVR_AliasScratch()`
  asignaba sus 4 buffers (~96 KB) perezosamente en el primer draw;
  tras el churn del precache el hueco mayor del zone no daba para
  32 KB y devolvía falso en silencio → skip de TODO modelo alias
  durante la primera sesión. Al cambiar de mapa se liberan bloques
  (baselines/configstrings) y la reasignación ya cabe. Fix: alloc
  eager en `R_Init` tras `PVR_Backend_Init` + aviso único si falla.
  Confirmado por descarte en log: sin `ALIAS SKIP` (el skip por
  `pvr_vram` NULL no se tomaba; era el de scratch, sin print).
  Ojo espejo en GL: `gl_mesh.c` asigna `s_lerped_buf` perezoso y sin
  guarda — en GLdc un fallo ahí sería crash, no skip silencioso.
- [x] **Lightmaps no cargaban (solo vertexlight)**: tres fallos
  encadenados según el mapa, todos por presión de zone en el registro:
  (1) el temp de empaquetado del atlas (32 KB transitorio en
  `PVR_LM_UploadAtlas`) fallaba al sellar → fix: pack buffer
  precalentado en `PVR_LM_PrewarmScratch` (mismo patrón que el pack
  dinámico y el scratch de atlas RAM); (2) el alloc temporal del sort
  de superficies (`R_LMSortLitSurfaces`, ~64 KB) fallaba en silencio →
  `nsorted=0`, bake vacío, 1 atlas vacío sellado → fix: sort directo
  sobre el array del caller (sin tmp) + fallback sin sort en
  `r_mcbsp.c`/`r_bsp.c` si el array del caller también falla;
  (3) `PVR_LM_MAX_ATLAS=32` corto para power2 (1055 KB de lightdata)
  → fix: 64. Prints de diagnóstico en cada rama (pack/VRAM/slot y
  fallback sin sort). Verificación del usuario en curso.
- [x] **Sonidos ambiente mudos**: la SRAM del AICA (2 MB vía
  `snd_mem_malloc` de KOS) se llenaba subiendo TODOS los sfx en
  `S_EndRegistration` (el set de un mapa supera la pool útil);
  `snd_sfx_load_raw_buf` devolvía inválido en silencio desde
  `items/damage.wav` en adelante (battle*, water, fan, hums...) y
  esos sfx quedaban sin cache para siempre. Fix (solo AICA): no
  precargar en registro; carga perezosa en el primer uso (one-shots
  ya lo hacían vía `S_LoadSound`; loops vía `AICA_AddLoopSounds`
  que ahora llama `S_LoadSound` si `!cache`). ALDC/PC conservan la
  precarga. Aun así quedaban ~6 sonidos por SRAM en tiempo de
  reproducción (amb4, spark2, rg_hum...): segunda línea aplicada —
  si `snd_sfx_load_raw_buf` falla, `AL_UploadSfx` deriva el sonido
  al pool de stream (`SFXStream_Load`, arena residente de 256 KB;
  se eliminó su guarda de longitud mínima, que era solo para largos).
  Tercera línea (la definitiva, tras medir 760 `stealing voice` en un
  log: los loops derivados se robaban las 3 voces de stream entre sí
  y se atascaban): **expulsión LRU de buffers estáticos** en
  `AL_UploadSfx` — ante SRAM llena se expulsa el buffer estático más
  antiguo que no esté sonando (tracking con back-pointer a `sfx_t`)
  y se reintenta la subida estática; la derivación a stream queda
  como último recurso tras agotar víctimas. Cuarta línea (tras
  medir 2919 `stealing voice` en un log: los loops derivados se
  degradaban permanentemente a stream y se robaban las 3 voces en
  bucle): **re-promoción periódica** en `S_LoadSound` — si la cache
  es stream, cada >3 s (global) se suelta y se recarga, con lo que
  la subida reintenta estática+expulsión cuando la SRAM ya tiene
  hueco. Quinta línea (refino de la cuarta): `snd_sfx_load_raw_buf`
  de KOS puede fallar también por su tmp interno en RAM
  (`aligned_alloc`), no solo por falta de hueco SPU; expulsar
  buffers SPU no ayuda en ese caso y solo destruye caché. Ahora la
  expulsión solo corre mientras `snd_mem_available()` (hueco SPU
  mayor) < necesario, con UN reintento tras expulsar; y la
  re-promoción exige además `AL_GetTotalBytes() < 1.5 MB` para no
  ciclar derivaciones (spark2 se re-derivaba cada 3 s). Diagnóstico
  definitivo (sonda en el momento del fallo): `probe=0x0` siempre,
  `zone_largest` clavado en 13568/15136 B y `zone_free` total en
  11–28 KB durante todo el gameplay — el zone está genuinamente
  lleno y el tmp interno de KOS (`aligned_alloc`, que acaba en zone
  vía `--wrap=memalign`) no cabe. Solución aplicada: **subida
  manual sin tmp** (`AICA_UploadDirect`): `snd_mem_malloc` +
  `spu_memload_sq` desde el buffer del llamante, con efecto
  fabricado espejo de `snd_sfxmgr.c` (verificado en el ELF:
  `snd_sfx_unload` termina en `__wrap_free` de ramcast, y el
  `LIST_REMOVE` se neutraliza con le_prev autosink). Orden final
  aplicado: para ADPCM mono la subida manual es el **primer**
  intento (con expulsión propia si `snd_mem_malloc` falla), KOS
  queda de respaldo y el stream (arena en hunk vía `SFXStream_Load`)
  como último recurso; los >65534 samples siguen a stream por
  límite físico del canal AICA. **Decisión final (medido por el
  usuario)**: precarga restaurada en `S_EndRegistration` para todos
  los backends — el set completo precargado mide **0.95 MB / 185
  sonidos**, sobrado en la SRAM de 2 MB, así que el lazy load queda
  revertido (sin hitches de primer uso en gameplay) y la subida
  manual + expulsión quedan como red de seguridad. El resumen
  `S_EndRegistration: N/M sfx static resident, KB tracked` se
  mantiene como medición en cada carga.
- [ ] **FPS bajos en bench_items**: separar coste real de instrumentación
  debug (overlay x2 = 4.7 ms medidos; scans de registro con profiling
  activo) con un `metrics_dump` en gameplay. *Estado 2026-12-12*: coste
  del overlay cuantificado en viewpoint fijo — modo `all` 5.15–5.51 ms,
  modo `sys/game` 0.43 ms (graba igual con el gate ≠0 y apenas dibuja;
  ver §8). El dump en bench_items sigue pendiente; es la siguiente
  medición acordada (decide si el cuello allí es `reg`/CPU o `rnd`/TA).
- [x] **Trazas temporales retiradas** (`addbaseline`, `createbaseline`,
  `baseline ent=`, `ALIAS SKIP`, `ENT SKIP`) tras confirmar las
  resoluciones en logs. Se quedan como diagnóstico permanente solo
  los avisos de camino de error: volcado de illegible
  (`CL_DumpMessageTail`), fallos de `FS_LoadFile` (open/alloc/short
  read), fallo de upload de atlas/lightmap, fallo de subida SFX sin
  ninguna vía viable, fallback de bake sin sort, y el resumen de una
  línea de `S_EndRegistration`.
- [x] **M5 Fase 0b**: verificado sobre el ELF release — sin símbolos
  `_Metrics_/_MLOAD_/_PerfCtr` ni strings `MLOAD-/MKMETR/MKLOAD`
  (solo stubs de cvars y el esqueleto de freeze-report siempre
  enlazado en `cl_metrics.c`, por diseño).
- [ ] (Menor) `tesla.wav`/`disrupthit.wav` no existen en ningún stage
  (ni wav ni adpcm): hueco de unpack/cook, no del engine.

## 6. Estado de verificación

- Cambios de esta sesión: sintaxis PC verificada por TU
  (`gcc -fsyntax-only`); builds DC ejecutados por el usuario.
- Confirmado en log por el usuario: illegible/bad-cmd a 0 tras el fix de
  baselines; alloc-fails de FS_LoadFile reducidos a 1 (soldier 332 KB).
- Bug de baselines: confirmado resuelto en log (0 illegible/bad-cmd,
  `addbaseline` sano en restart). Modelos invisibles: causa raíz
  localizada (scratch de alias), fix aplicado, verificación en Flycast
  pendiente. FPS en bench_items: sin diagnosticar (pedir `metrics_dump`
  en gameplay; sospecha: coste debug + uploads reales post-scratch).

## 7. Cierre de la sesión 2026-12-11 (para continuar en otro chat)

**Commits** (Makroncast): `530010df` metrics gate+registro ·
`42097146` fs scratch · `3a392992` negative cache 512 ·
`39e6e10e` server baselines NULL · `3971ea91` pvr load-time allocs ·
`e0f34b8e` sound subida manual/expulsión/re-promoción ·
`6c4e9e6f` volcado illegible · `a315c675` este doc ·
`fb5c988` *(repo ramcast)* first-fit default ·
`2184db30` caché stats TA por frame · `33b294ea` dump unificado ·
`98676282` bridge perfctr + OPB gauges · `66296e8a` pico de frame de
sesión · `aec9bf30` menús (gates debug + fuera grid testfx) ·
`89f976e0` rate-limit fault TA · `e296727f` clamp pico de frame ·
`f445c364` dumps espejo a SD · `5b79ef09` faults contados en silencio ·
`4a736a59` gate `log_serial` · `579fc436` toggle profiling en menú prod ·
`0deb0656` SD por SCI · `83b76dfe` prefetch siguiente superficie.

**Confirmado en HW por el usuario**: illegible resuelto; modelos
visibles desde la primera carga; lightmaps funcionan (bench y, tras el
fix de pack+sort+MAX_ATLAS, por verificar visual en power2); ambientes
audibles con la subida manual (sin `stealing` masivo); precarga medida
0.95 MB/185 sfx. Datos HW de referencia (base1, dumps VMU): frame
33.28 ms vsync-locked, `reg` 10.6–12.6 ms (submit, sospecha de stalls
por caché D), `rnd` 17–22 ms (TA, cuello principal), `HW_DCMiss`
~184K/frame, vtx overview 0 errores de VRAM (2.3 MB/5.6 MB), zone
casi llena en gameplay (`zone_free` 11–28 KB medido con sonda).

**Pendiente de verificación/continuación** (orden sugerido):
1. Confirmar lightmaps visuales en power2 y el efecto del prefetch de
   superficie sobre `HW_DCMiss`/`PVR_RegMs` en el mismo punto de base1
   (perfiling activo ~30 s antes de dumpear; comparar con 184K/frame).
   *Estado 2026-12-12*: ronda en viewpoint fijo completada (§8) —
   `HW_DCMiss` LM-on en viewpoint fijo = 73.3K/publish (solo la ventana
   de rotación completa, slot 00); el baseline de 184K era de sesión
   completa pre-prefetch con mezcla de escenas, así que el prefetch
   **no queda aislado** (faltaría el mismo viewpoint con binario
   pre-prefetch). `FrzDC` en viewpoint fijo = ~1.65M ciclos/frame,
   invariante entre estados. Power2 visual: sigue pendiente.
2. FPS bajos en bench_items: `metrics_dump` en gameplay (secciones
   `R_AliasEmit/R_MCMDDecode/SCR_UpdateScreen` + `HW_*`).
   *Estado 2026-12-12*: protocolo validado en base1 (§8); dump en
   bench_items = siguiente medición acordada.
3. ISP_OOM correlacionado con fogonazo/chaingun y cambios de zona
   (sin artefacto visual, solo conteo `PVR_ErrISP`); discriminadores
   pendientes: armas concretas, `r_glow 0`, `r_flare 0`.
   *Estado 2026-12-12*: discriminadores corridos en viewpoint quieto
   (glow/flare/LM toggles) — **0 errores ISP nuevos** en toda la
   sesión (los 26 de `PVR_ErrISP` son previos al primer dump; el
   contador es de sesión y `metrics_reset` no lo toca). Falta la
   escena de combate (chaingun/fogonazo) para reproducirlo.
4. Presión de zone en gameplay (solo 11–28 KB libres medidos): revisar
   con `mem_analyze` qué retiene el heap en power2 y si alguna reserva
   permanente puede bajar o salir de zone.
5. Sniff del soldier (332 KB > scratch FS de 128 KB): con first-fit
   puede que ya no falle; comprobar en log.
6. `tesla.wav`/`disrupthit.wav` ausentes de todos los stages (cook).

## 8. Actualización 2026-12-12 — ronda A/B en viewpoint fijo

Dos tandas de dumps nuevos en la raíz del repo (sin trackear):
`NEWMKMETR00/01.vms` (sesión solo-vertexlight) y **`vmu001.vmd`**
(VMU completa Flycast, 128 KB). Los `.vms` individuales son tediosos;
la imagen entera se parsea con el script ya existente
`stuff/tools/python/vmu_extract.py` (raíz en bloque 255, directorio
hacia atrás desde `dir_loc` — en esta imagen bloque 253 —, FAT en
254; dirent: `firstblk` u16 en +2, nombre en +4, bloques en +24).
Los 5 payloads quedaron extraídos en `IA/dumps-20261212/MKMETR0{0..4}.txt`.
Ojo: la imagen contiene además 2 payloads stale (bloques 133/146,
bloques free) de sesiones anteriores — fuera de ninguna cadena FAT.

### Lección de la tanda vertex (`NEWMKMETR00/01`)

Ambos dumps eran **la misma acumulación**: lifetimes idénticos al
entero entre uno y otro (1363 frames de diferencia solo en la línea
`FRZ-PVR`). Causa: el profiling se apagó desde la UI entre dumps
(overlay `all` ilegible sobre el menú) y el gate `cl_metrics_profiling
!= 0` apaga también la grabación (§2, Punto 1). Síntoma diagnóstico
para futuras tandas: si el segundo dump no difiere en lifetimes, no
hubo acumulación entre medias. Tampoco hubo `metrics_reset` (FS
lifetime desde boot). Aun así la sesión dejó: `rnd` 21.49 → ~13.6 ms
en el mismo viewpoint (techo del modo vertex, confirmado por el
usuario: sesión solo-vertexlight), y la primera aparición de
`HW_FrzDC/FrzIC/FPU/BrTaken` en lifetimes (885.9M/600 = 1.48M
ciclos de freeze por frame-ventana en mezcla de escenas).

### Protocolo validado (viewpoint fijo, `vmu001.vmd`)

Viewpoint idéntico en los 5 slots: base1 `(688 452 −222)` ángulos
`(2 145 0)`, `ent=5` en todos. Disco debug fresco
(`cdi --minimal --update-bin` sin `--release`), menú dev, profiling
en **`sys/game`** (graba con gate ≠0 dibujando pocas filas:
`SCR_Overlay` 0.43 ms medido, vs 5.15–5.51 con `all`), `metrics_reset`
por estado, ~30–60 s quietos en partida, dump a VMU. Limpieza
verificable: `FRZ-LIFE FS *` ≈ 0 calls por ventana. Los gauges
`RAM_*/VRAM_*` no aparecen (publisher gateado por `cl_metrics_mem`,
que iba off) — sin coste para esta ronda.

Slots por contenido (el orden ejecutado fue A, flare-off, LM-off,
glow-off, A — B y D cruzados respecto a la numeración pedida, sin
consecuencia porque el contenido los identifica):

| Slot | Estado | Evidencia |
|---|---|---|
| `MKMETR00` | A baseline (ventana rotación completa) | LM+glow+flares on |
| `MKMETR01` | D `r_flare 0` | `R_Flares 0.003`, sin `FlareQuads` en lifetime |
| `MKMETR02` | C `pvr_lightmaps 0` | `R_WorldLightmap 0.359`, sin `WorldLMSurfs` |
| `MKMETR03` | B `r_glow 0` | `R_GlowEmit 0.005`, sin contadores glow |
| `MKMETR04` | A repetido | control de reproducibilidad |

Reproducibilidad A vs A₂: `reg` 13.155/13.158, `rnd` 22.068/21.949,
timers ±0.02 ms. Single-sample de `reg`/`rnd` de cabecera: ruido
~±0.1 ms en `rnd` (A/A₂) pero ±1 ms visto en D (muestra globalmente
ligera, `reg` y `rnd` bajan juntos).

### Resultados (viewpoint fijo, baseline = media A/A₂)

| Variable | Δ `rnd` (TA) | Δ `reg` | Δ CPU (timers) | Veredicto |
|---|---|---|---|---|
| Multiply LM (A→C) | **22.01 → 14.97 (−7.0 ms, −32 %)**; frame 33.3 → 16.6 ms / 60 fps | 13.16 → 13.71 (≈0) | wash: base lit +3.84 ≈ LM −3.44; `RenderFrame` 11.88 → 12.44 | El multiply cuesta fragmentos TA, no CPU neta |
| Glow (A→B) | 22.01 → 21.99 (nil) | ≈0 | **0.22 ms total** (`GlowEmit` .114 + `WorldGlow` .060 + record .04) | Cerrado; ~2 % aquí (1 ent/frame, 2 tris) |
| Flares (A→D) | −0.98 (muestra ruidosa, ≤1 ms) | −1.10 (misma muestra) | **−1.07 ms** (`R_Flares` 1.069 → 0.003; ~9 quads + ~21 trazas LOS/frame) | CPU recuperable más grande de esta vista |

Corrección a la sesión anterior: el `R_WorldLightmap 7.605` del
freeze `MKMETR00` (2026-12-11) era un **frame-hitch** (el dump era el
auto-hook de stall); en viewpoint fijo el timer LM vale **3.80 ms**
(216 surfs/frame × 5.82 verts). La estimación «vertex ahorra 4.4 ms de
CPU de mundo» de aquella comparación era artefacto de ese frame.

HW (tasas por frame en ventana del evento = lifetime/publishes;
ventanas cortas sin fase DCMiss salvo M00 — rotación de 6 eventos
cada 300 frames):

| Estado | DCMiss | ICMiss | FrzDC | FrzIC | FPU |
|---|---|---|---|---|---|
| A | 73 316 | 25 086 | 1 696 784 | 660 663 | 348 416 |
| A₂ | — | 23 287 | 1 648 078 | 475 988 | — |
| B glow-off | — | 22 676 | 1 678 228 | 653 763 | 397 375 |
| C LM-off | — | — | 1 509 232 | 533 695 | 491 670 |
| D flare-off | — | 20 295 | 1 652 302 | 583 359 | 313 219 |

`FrzDC` ≈ **1.65M ciclos/frame invariante** entre estados (LM-off
−9 %): los stalls vienen del streaming base común (walk por imagen
hacia superficies dispersas, gather de polys, alias), no de las
pasadas extra.
Quitar el multiply arregla la TA, no la caché; en LM-off el frame
cabe en 16.7 ms *a pesar* de los stalls. `FPU` sube 41 % en vertex
(matematica de `PVR_LightVertex`). `PVR_ErrISP` = 26 en los cinco
dumps (contador de sesión, no reseteado por `metrics_reset`): cero
errores nuevos en toda la tanda. `PVR_OpbOver` instantáneo ~12.8 KB
LM-on vs 7.8 KB LM-off (máx. sesión 31.9 KB, previo).

### Prioridad acordada (con bench_items como desempate)

1. **TA / multiply — decisión de producto**: `rnd` 22 ms es el único
   bloque que separa de 60 fps en vista tranquila; el multiply son
   7.0 ms de él y no son recuperables conservando LM (single-texture).
   Opciones: vertex por defecto en DC, auto-degradación con histéresis
   sobre el `pvr_frame_stats` ya cacheado por frame en
   `PVR_BeginFrame`, o aceptar 30 fps bloqueados con LM.
2. **Streaming / `FrzDC` (`reg`)**: siguiente muro (13.2 ms = 79 % del
   presupuesto 60 fps en vista tranquila). Ataque: lista compacta de
   superficies visibles grabada en el walk base + sub-timers D4 para
   dimensionar antes de construir replay. **Previo**: dump en
   bench_items (mismo protocolo) para saber si allí manda `reg` —
   si sí, esto pasa a prioridad 1.
3. **Flares LOS**: caché por flare con histéresis de movimiento;
   quick win aislado (~1 ms aquí).
4. Fuera de lista: glow (cerrado), MCMD (resuelto), memoria (sana).

### Nota lateral (2026-12-12): reset de TA estilo Katana

Comentario de Discord rescatado por el usuario: el SDK oficial de
Sega (Katana) exponía `kmSetTimeOutCount()` (timeout de render en
VBlanks, chequeado desde el callback de vsync) y resets separados
`kmyResetTA()` / `kmyResetRenderer()` / `kmResetRenderer()` +
`kmyAbortDMA()`. Correspondencia en KOS/PVR2: no hay API, pero los
registros existen — `PVR_RESET_TA` (0x1) y `PVR_RESET_ISPTSP` (0x2)
en `PVR_RESET` (`pvr_regs.h:225-226`, incluso comentados en el init
de KOS, `pvr_misc.c:166`); `pvr_wait_ready` ya devuelve timeout a
~100 unidades pero deja `ta_busy` pegado (ver comentario en
`pvr_backend.c:37-38`: sin DONE, cada espera agota timeout para
siempre). Nosotros ya detectamos mejor que Katana (doble detector:
`wait_ready < 0` + `frame_count` parado 30 frames, `pvr_backend.c:87,
214-262`, con forense MKFRZ) pero **no recuperamos**: hoy un wedge de
TA en HW = reinicio de consola. Diseño esbozado (parked tras perf):
pulso `RESET_TA|ISPTSP` en `PVR_BeginFrame` tras stall confirmado,
saltando el `PVR_EndFrame` de la escena abandonada, una vez por
episodio con re-armado por progreso + gauge `PVR_TAReset`; matiz —
la detección Katana vivía en IRQ de vblank porque un wedge a mitad
de escena puede bloquear el hilo en `sq_lock`/`pvr_dr_commit` sin
llegar nunca a `BeginFrame`. Validación en HW con el probe ya
existente `pvr_testtri empty` (`metrics_pvr.c`, wedge deliberado).
`kmyAbortDMA` no aplica (SQ, `dma_enabled=0`). Revisados además los
18 ejemplos PVR de KOS: ninguno usa reset ni comprueba `wait_ready`;
robables menores: `pvrmark*` como sonda de techo de throughput TA
en HW, `strided_texture` (`X32_STRIDE`, valor bajo hoy con VRAM al
26 %), `cheap_shadow`/modifier volumes como feature reservada.

**Cómo retomar**: leer este fichero (sobre todo §8) + `git log
--oneline -15` en ambos repos. Dumps de la ronda en
`IA/dumps-20261212/` (extraíbles de cualquier VMU completa con
`stuff/tools/python/vmu_extract.py`), `vmu001.vmd` en la raíz.
El sistema de métricas actual: timers/contadores gateados por
`cl_metrics_profiling`, gauges por bridges (RAM/VRAM/PVR/perfctr),
dump unificado a consola/VMU (`MKMETR`) con espejo a SD (`/sd`), y
`loadreport` (MKLOAD) intacto como herramienta de cargas debug-only.
Siguiente paso acordado: dump en bench_items; después, profundizar
en lightmaps (coste del multiply: TA sí, CPU en lavado).
