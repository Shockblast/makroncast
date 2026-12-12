# PLAN — Optimización BSS (investigación + ejecución)

Fecha: 2026-12-12 · Binario: `makroncast_dc_pvr_aica_{debug,release}` (PVR + AICA)
Estado: **A+B+C+D implementados y compilados** (`./mkdc dc` + `./mkdc dc --release` OK,
`./mkdc lint` OK). E diferido por decisión expresa. Cambios **sin commitear**.

---

## 1. Método

- El `.bin` de Dreamcast es el volcado plano del ELF (`objcopy -O binary`,
  `Makefile:398-400`), así que el análisis se hizo sobre
  `build/makroncast_dc_pvr_aica_{debug,release}.elf` (mismos LOAD segments que
  carga KOS en `0x8c010000`; BSS no ocupa fichero pero sí RAM).
- Herramientas: `size`, `readelf -SW/-sW`, `nm -S` (host, multi-arch) + cruce con
  los 188 `.o` de `build/dc/release/pvr_aica/` (atribución TU vía secciones
  `.bss.*`/`.text.*` y vía FILE symbols del ELF final) + `grep` de la definición
  en `src/`. Script de análisis usado: parseo de `readelf -sW` contando
  `OBJECT` por sección (ojo: `readelf` imprime algunos tamaños en hex, p. ej.
  `_cl`; un primer intento decimal los perdía).
- REA (`inspect_binary_layout`) no disponible en este entorno
  (`provider_unavailable`: falta `REA_PWNTOOLS_PYTHON`); además su perfil
  inicial es ELF64 x86-64, no SH-4. No se usó.
- Verificación post-cambio: recompilación completa DC (debug+release) y
  re-ejecución del mismo parseo sobre los ELF nuevos + `nm -S` de símbolos clave.

## 2. Por qué importa el BSS en DC (mapa de memoria)

`src/backends/ram/ram_main.c` (`MEM_InitIslands`, tier 16 MB):

```
pool auditado (ramcast_pool_total) = 16 MB − kernel KOS − BSS del ELF − launcher
HunkPool      = pool − StaticPool(512 KiB) − ManagedHeap(2,5 MiB) − 1 KiB
StaticPool    = globals_island, 512 KiB fijos (~397 KiB reales, ~115 KiB de slack)
ManagedHeap   = heap_size 2 MiB + 512 KiB (Z_Malloc/Z_TagMalloc, MEM_CallocTagged)
```

Consecuencias:

1. **Cada KiB que sale de BSS entra 1:1 en el HunkPool** (los tamaños de isla
   son fijos). El hunk es el recurso apretado: un mapa real llena ~10,6 de
   ~10,9 MiB (`kos_stream.c`, `CIN_HUNK_MARGIN`).
2. Mover un buffer permanente BSS→heap **no ahorra RAM total** salvo que quepa
   en el slack de StaticPool (115 KiB) o en huecos del ManagedHeap: las islas
   ya están carveadas. Lo que sí ahorra siempre: eliminar **duplicados**,
   **alloc/free transitorios** (rare paths) y **caps sobredimensionados**.
3. En DC no hay ROM: `.rodata` y `.data` ocupan la misma RAM que `.bss`, así
   que "mover a rodata" no ahorra nada.

## 3. Inventario ANTES (release, 2026-12-12)

| Sección | Release | Debug |
|---|---:|---:|
| `.text` | 968.644 (946 KiB) | 1.003.836 |
| `.rodata` | 138.560 (135 KiB) | 147.332 |
| `.data` | 87.080 (85 KiB) | 87.084 |
| `.bss` | **1.108.620 (1.083 KiB)** | **1.432.588 (1.399 KiB)** |
| Imagen RAM total | 2.303.392 (2,20 MiB) | 2.671.328 (2,55 MiB) |
| `.bin` en disco | 1.201.108 | 1.242.652 |

Desglose BSS release: 100% contabilizado por símbolos (133 B de padding).
60% `static` privados de fichero (665.780 B sumando `.o`) + 40% globales COMMON
(`-fcommon`, sin inicializador). Top 25 símbolos = 856 KiB (79%); cola de
~1.460 símbolos < 16 KiB suma ~226 KiB.
El debug paga +316 KiB: `mload_table` 160 KiB + `mload_vmubuf` 90 KiB
(`backends/metrics/metrics_load.c:63,577`, `#if ENABLE_METRICS`) + ~63 KiB de
buffers `metrics_*`. Ojo al comparar fps/presión entre binarios en HW.

### Top BSS release (antes)

| KiB | Símbolo | Definición | Nota |
|---:|---|---|---|
| 101,7 | `_cl` | `client/header/client.h:110` | 82,8 KiB = `configstrings[1324][64]` |
| 85,3 | `_sv` | `server/sv_init.c:47` | 97% = su `configstrings` (`server.h:67`) |
| 64,5 ×3 | `_unit.0/.3/.5` | `server/sv_savevmu.c:883,1370,1548` | mismo scratch ×3 funciones |
| 45,6 | `_svs` | `server/sv_init.c:46` | estado servidor |
| 38,0 | `_fs_handles` | `backends/filesystem/fs_api.c:36` | 512 × 76 B |
| 32,1 | `_con` | `client/cl_console.c:31` | `text[32768]` |
| 32,0 | `_pvr_failed` | `backends/video/textures/pvr.c:177` | caché negativa 512×64 |
| 32,0 | `_stream_scratch` | `backends/sound/kos_stream.c:103` | union ya compartida (ok) |
| 32,0 | `_pvr_alloc_table` | `backends/video/pvr/pvr_alloc.c:24` | 4096 × 8 B (tracking VRAM) |
| 32,0 | `_key_lines` | `client/cl_keyboard.c:56` | 32 × 1024 |
| 28,0 | `_pushed` | `game/g_phys.c:593` | scratch física/frame |
| 23,9 | `_vmub` | `game/savegame/savegame_vmubuild.c:43` | solo al construir save VMU |
| 23,0 | `_s_glow_queue` | `backends/video/pvr/pvr_alias.c:207` | 256 × 92 B, por frame |
| 19,0 | `_itemlist` | `game/g_items.c:2622` | permanente (ok) |
| 17,0 | `_r_atlas` | `backends/video/refresh/r_image.c:705` | estado atlas |
| 16,0 | `_frz_buf`/`_frz_packed` | `client/cl_metrics.c:214,219` | solo en `frzreport*` |
| 15,8 | `_values` | `client/cl_screen.c:115` | histórico grafo pantalla |
| 13,5 | `_s_blocklights` | `refresh/r_light.c:487` | caliente (ok) |

`.data` destacada: `r_avertexnormal_dots` 16 KiB (`refresh/r_alias.c:23`,
tabla inicializada; en DC da igual rodata que data). `.text` sana:
`-ffunction-sections -fdata-sections -Wl,--gc-sections` ya activos vía KOS;
clones `.constprop/.isra` = 100 funciones / 57 KiB (normal en -O2).

## 4. Hallazgos y decisiones

### A. `sv_savevmu.c`: scratch VMU duplicado — 225 KiB → 80,5 KiB ✅ hecho
`unit[66.048]` existía en `SV_SaveVMU_f`, `SV_SelfTestVMU_f` y
`SV_VMU_PostSpawn`; `tmp[16K]` en `VMU_StashCurrent` y `cur[16K]` en
`VMU_BuildUnit`. Evidencia de uso secuencial (compartible): los tres `unit`
se llenan con `VMU_BuildUnit(...)` y se consumen síncronamente en el
`VMU_WriteFile` inmediato, en el hilo único del servidor, sin anidación
(el selftest además tiene guarda `vmu_test.active` y tras el write solo
necesita escalares); `tmp`/`cur` se copian al stash en zone antes de retornar
(`memcpy` en `VMU_StashCurrent:149` y `VMU_BuildUnit:856` post-cambio).

### B. Caps PC heredados en DC — hecho ✅
`MAX_HANDLES 512→128`, `CON_TEXTSIZE 32768→8192`, `NUM_KEY_LINES 32→8`,
solo bajo `#ifdef PLATFORM_DC` (el macro viene por línea de comandos en los
flags KOS, disponible en cualquier TU). PC intacto.

### C. Transitorios raros a zone — hecho ✅ (decisión: zone, liberar después)
- `vmub` (24 KiB): alloc/free por cada `G_BuildVMUSave`.
- `frz_buf` (16 KiB): lazy en zone; se libera en cada consumidor síncrono
  (`Frz_Report_f`, `Frz_SaveVMU_f`) y en la fase 2 (`FrzReport_Flush`).
  La fase 1 (`FrzReport_AutoHook`) lo retiene hasta el flush. El modo sink
  de `metrics_dump` **no asigna** (streamea línea a línea).
  Nota de diseño original: el buffer era estático a propósito ("heap-free
  incluso bajo heap-leak", `cl_metrics.c` comentarios previos). Con zone,
  si el alloc falla bajo leak el snapshot se pierde **ruidosamente**
  (mensaje `(frz: snapshot lost, heap OOM)`), nunca se vuelca basura.
- `frz_packed` (16 KiB): alloc/free dentro de `Frz_VMUWrite` (solo DC).
- `pvr_failed` (32 KiB): lazy, **persistente** (alloc una vez, nunca free:
  es una caché de por vida del proceso por diseño). OOM ⇒ caché
  deshabilitada y LoadPVR re-sondea el FS, sin cambiar semántica visible.

### D. Caps PVR con degradación elegante — SOLO instrumentado ✅ (medir antes)
`PVR_ALLOC_MAX 4096` (al llenarse, `PVR_VramAlloc` falla limpio y el caller
usa fallback color) y `PVR_ALIAS_GLOW_MAX 256` (el exceso de glows se
descarta) pueden estar sobredimensionados. Sin medición no se tocan.
Instrumentación añadida: peaks persistentes y lectura por consola (§6).

### E. `configstrings` ×2 = 165,5 KiB — DIFERIDO ⏸️
`MAX_CONFIGSTRINGS` = 1324 (`shared.h:1160`: 32+256+256+256+256+4+8 con los
`limits_dc.h`) × 64 B, una copia en `_cl` (`client.h:147`) y otra en `_sv`
(`server.h:67`). Diseño futuro: `char*[]` + copias cortas en hunk por mapa
(liberadas al wipe de cada mapa). Ahorro BSS permanente estimado 80–120 KiB
(las copias residen en hunk jugando). Riesgo medio: toca precacheo CS,
`CL_ParseConfigstring`, `SV_*Configstring*`. No tocar sin test de regresión VMU.

Descartado en la investigación: mover `_cl/_sv/_svs` enteros (referenciados
por dirección en todo el motor; permanentes ⇒ no ahorra RAM), `pushed`,
`s_blocklights`, `stream_scratch` (calientes por frame), `.data`→`.rodata`
(en DC cuesta lo mismo). Sección `.ocram` (KOS, `0x7c001000`) está vacía (0 B):
sin acción (verificar en HW antes de prometer nada).

## 5. Cambios implementados (por fichero)

**A — `src/server/sv_savevmu.c`**
- Nuevos `vmu_unit[66.048]` y `vmu_scratch[16.384]` a nivel de fichero (`:50-51`)
  con comentario del invariante de no-anidación.
- Eliminados los `static unit/tmp/cur` de `VMU_StashCurrent`,
  `VMU_BuildUnit`, `SV_SaveVMU_f`, `SV_SelfTestVMU_f`, `SV_VMU_PostSpawn`;
  todos los usos pasan a los compartidos (`sizeof(vmu_unit)`, etc.).

**B — caps DC**
- `src/backends/filesystem/header/local.h:7` — `MAX_HANDLES 128` en DC.
- `src/client/header/console.h:36` — `CON_TEXTSIZE 8192` en DC
  (bonus: el `char tbuf[CON_TEXTSIZE]` de stack en `cl_console.c` baja de
  32 KiB a 8 KiB en el hilo de juego de 64 KiB).
- `src/client/header/keyboard.h:41` — `NUM_KEY_LINES 8` en DC (sigue siendo
  potencia de dos, como exige el masking `& (NUM_KEY_LINES-1)`).

**C — zone (`Z_TagMalloc` = `MEM_CallocTagged`, ManagedHeap)**
- `src/game/savegame/savegame_vmubuild.c`: `vmub` pasa a puntero
  (`:46`); 108 referencias `vmub.`→`vmub->`. La antigua `G_BuildVMUSave`
  pasa a `static VMU_BuildInner` y el nuevo `G_BuildVMUSave` (`:1421`) hace
  alloc(`TAG_SAVEGAME`) → inner → free, con un único punto de liberación.
  OOM ⇒ retorna 0 (mismo contrato "build failed" no fatal de siempre).
  `Mem_Zero(vmub, sizeof(*vmub))` se mantiene en el inner.
- `src/client/cl_metrics.c`: `frz_buf` puntero lazy con
  `Frz_EnsureBuf()/Frz_FreeBuf()` (`:229,238`, tag `TAG_CLIENT`);
  guards NULL en `Frz_Append`, `Frz_Build` (sin alloc en modo sink),
  `Frz_Report_f`, `Frz_SaveVMU_f`, `FrzReport_AutoHook` (no marca pending
  si no hay buffer) y `FrzReport_Flush`; `Frz_VMUWrite` alloc/free de
  `packed` con salidas por `goto fail/done` (`:674`). Comentarios de diseño
  actualizados (ya no "heap-free").
- `src/backends/video/textures/pvr.c`: `pvr_failed` puntero lazy
  (`:159,187`, tag `TAG_TEXTURE`), `#define PVR_FAILED_MAX 512` a nivel de
  fichero (fuera el `#define/#undef` dentro de la función).

**D — medición de peaks**
- `src/backends/video/pvr/pvr_alloc.c`: `pvr_alloc_peak` (sube en cada append
  a la tabla; reset en `PVR_TexAlloc_Init`) + getters
  `PVR_VramAllocCount()`/`PVR_VramAllocPeak()` (`:138,144`).
  Ojo: `pvr_alloc_count` es high-water de *slots* (los huecos liberados se
  quedan como holes reutilizables), que es exactamente la restricción del cap.
- `src/backends/video/pvr/pvr_alias.c`: `s_glow_peak` (sube tras
  `s_glow_n++` en `PVR_RecordAliasGlow`) + getter `PVR_AliasGlowPeak()` (`:380`).
- Declaraciones en `src/backends/video/pvr/pvr_local.h:332,386-387`.
- Lectura: línea nueva en `pvr_stats`
  (`display/metrics_pvr.c:82`, solo build debug: `METRICS_OBJS` +
  `ENABLE_METRICS`) y línea `allocs=… glowpeak=…` en el freeze report
  (`cl_metrics.c:446`, weak-guarded; `frzreport` existe en release y debug,
  registrado desde `cl_main.c:667`).

## 6. Verificación (ejecutada)

```
./mkdc dc           → OK (debug+release enlazados, .bin copiados al mirror)
./mkdc dc --release → OK (el release no se regenera sin el flag)
./mkdc lint         → vector-types: OK
```

Antes → después (medido con `size`/`nm -S` sobre los ELF nuevos):

| | Release antes | Release ahora | Debug antes | Debug ahora |
|---|---:|---:|---:|---:|
| BSS | 1.108.620 | **791.756** | 1.432.588 | **1.115.724** |
| Imagen (dec) | 2.303.392 | 1.989.584 | 2.671.328 | 2.355.720 |
| `.bin` disco | 1.201.108 | 1.201.988 (+880 B: helpers/getters) | 1.242.652 | 1.243.916 |

ΔBSS = **−316.864 B (−309,5 KiB)** en ambos variantes ⇒ **+~310 KiB de HunkPool**
en DC. Símbolos clave en release (nm): `_vmu_unit` único 66.048,
`_vmu_scratch` único 16.384, `_fs_handles` 9.728, `_con` 8.244 (8.192+52),
`_key_lines` 8.192, `_vmub`/`_frz_buf`/`_pvr_failed` = punteros de 4 B,
`_frz_packed` ausente, `_pvr_alloc_peak`/`_s_glow_peak` = 4 B c/u.

## 7. Cómo medir D (decisión pendiente, en HW o Flycast)

1. Cargar el binario **debug** (donde `pvr_stats` existe) o usar `frzreport`
   en cualquiera de los dos.
2. Jugar los mapas/peores casos habituales (p. ej. `power2`, mapas grandes
   con modelos comunes, escenas con muchos modelos glow) durante un rato.
3. Leer `pvr_stats` (serial, no se pierde) o
   `Cmd_AddCommand frzreport_save` → línea `allocs=N (peak=P) glowpeak=G`
   en el volcado MKFRZ (VMU/SD).
   (`metrics_dump` solo existe en debug y publica *bytes* VRAM vía gauges:
   sirve como cross-check de bytes con `PVR_VramTrackedBytes()`, pero el
   cap se decide con el *conteo* de entradas, que es lo nuevo.)
4. Criterio: si `peak < 2048` con margen ⇒ `PVR_ALLOC_MAX 2048` (−16 KiB,
   fallo limpio ya implementado). Si `glowpeak < 64` ⇒
   `PVR_ALIAS_GLOW_MAX 64` (−17 KiB; exceso descartado con gracia).
   Los peaks son since-boot / since-`PVR_TexAlloc_Init`: reiniciar el
   binario entre sesiones de medición si se quiere por-mapa.

## 8. Tests manuales recomendados en HW/Flycast

- VMU: `savevmu`/`loadvmu` en dos slots, `vmu_selftest` (debe dar PASS),
  transición entre mapas con backtrack (AUTO), guardado en menú.
- Freeze: `frzreport` (consola), `frzreport_save` (VMU + SD si hay),
  disparo del auto-hook de stall si es reproducible, y `metrics_dump`
  (modo sink: no debe asignar ni fallar).
- Texturas: mapa con texturas sin `.pvr` (p. ej. sin glow art): mismo
  comportamiento visible que antes (sin spam de consola por frame) ⇒ la
  caché negativa lazy funciona; OOM de la cache no debe crashear.
- Serial debug: línea `HunkPool: size=… KB` debe crecer ~310 KiB;
  `mem_peaks` sin crecimiento de fugas tras varios save/load y frzreports.

## 9. Estado / notas

- Sin commitear (revisar `git diff`; el worktree ya traía cambios ajenos en
  `IA/investigacion-metricas.md`, `config.mk.example`,
  `backends/video/refresh/r_mcbsp.c`, `client/sound/sound.c` — no tocados aquí).
- PVR/GLdc: los cambios C/D viven en código PVR o compartido compilado en
  ambos renderer DC; el build DC por defecto es PVR. Si se compila GLdc,
  revisar la rama `#ifndef RENDERER_PVR` de `textures/pvr.c` (LoadPVR también
  compila ahí; `Z_TagMalloc` llega por la misma cadena de includes que ya usa
  `pvr_alias.c`).
- E (`configstrings`) queda como trabajo futuro con su propio plan/test.

## 10. Addendum (medicciones HW 2026-12-12, segunda tanda)

`mem_peaks` tras los cambios A+B+C (binario aún con stack de 64 KiB y
`pvr_failed` en zone; peaks monótonos since-boot):

| Sesión | Zone /2560 | Hunk /10734 | Global /512 | GameStack /64K |
|---|---:|---:|---:|---:|
| menú | 2151 | 0 | 413 | 13 KB |
| base1 | 2432 | 5900 | 413 | 14 KB |
| power2 + `give all` | **2543** | 10324 | 413 | 17 KB |
| + unit 1 completado + mapa secreto (train) | **2543** | 10324 | 413 | **21 KB** |

Constantes en las cuatro: KOS static 2464 KB, KOS sbrk headroom 80 KB,
Internal 0–1 KB.

Lecturas:

1. **GameStack 32→13…21**: la bajada inicial es `Con_CheckResize`
   (`cl_console.c:270`, `tbuf[CON_TEXTSIZE]` 32K→8K en DC). Pero el peak
   **sigue subiendo con cada path nuevo ejercitado** (13→14→17→21). La
   cota de la suite antigua (incl. cinemáticas) era 32 KiB con el `tbuf`
   de 32 KiB dominando; sin trayectorias medidas por encima de 21 KiB,
   un stack de 32 KiB dejaría 11 KiB de margen y menguando. **No bajar
   a 32 todavía.**
2. **Zone al límite**: en power2 el ManagedHeap toca 2543/2560 (17 KiB
   libres en el peak) mientras Global conserva 99 KiB de slack
   (413/512) y Hunk 410 KiB. La palanca segura es sacar de Zone lo
   persistente: `pvr_failed` (32 KiB de por vida) no es "transitorio".

Cambios derivados (compilan PVR debug+release y PC release; GLdc aparcado
por prioridad y porque su build ya fallaba en el contenedor antes de estos
cambios — `GL/gl.h` ausente en `vid_kos_dc.c`/`gfx_gl_dc.c`, preexistente):

- `textures/pvr.c`: `pvr_failed` se crea ahora con
  `Mem_BufferCreate(globals_island, "pvr_failed", …)` (StaticPool) con
  fallback al alloc zone anterior si el create devuelve NULL; incluye
  `memory.h` explícito para que la rama GLdc tenga las declaraciones sin
  depender de `pvr_local.h`.
- `backends/os/main_dc.c:254`: stack del hilo de juego **64→48 KiB**
  (frees 16 KiB al ManagedHeap). 48 se eligió por encima de la cota de
  suite antigua (32 KiB incl. cinemáticas) con >16 KiB de margen sobre
  todo lo medido; 32 KiB queda como candidato solo tras medir
  cinemáticas/save-apply en el binario nuevo. La nota de stack en
  `AGENTS.md` ("peak 32 KB, no bajar") queda pendiente de actualizar
  cuando se cierre la suite.

Esperado al re-medir la misma secuencia: Zone peak ≈ 2543−32−16 ≈
2495/2560 (~65 KiB de aire), Global ≈ 445/512, GameStack igual
(13/14/17/21) ahora sobre /48K.

## 11. Addendum 2: stack a 32 KiB con detector de overflow (decisión usuario)

El usuario prefirió bajar el stack a **32 KiB** asumiendo el riesgo,
con detección activa en vez de confiar en el margen:

- `backends/os/main_dc.c`: `game_stack_size = 32 * 1024` (devuelve
  32 KiB más al ManagedHeap respecto a los 64 originales).
- `backends/ram/ram_main.c`: nuevo `MEM_GameStackOverflowed()` — escanea
  el watermark (patrón `0xA5A5A5A5`) vía `MEM_GameStackHighWater()` y
  devuelve 1 cuando el uso entra en el último KiB del stack
  (`used + 1024 >= capacidad`). Un overflow real más allá de la base
  satura el scan a capacidad completa y también dispara.
- `common/frame.c` (`Qcommon_Mainloop`): chequeo tras cada
  `Qcommon_Frame`, solo DC, una sola vez por boot: imprime por
  `Com_Printf` (consola + serie) un `ERROR: game stack overflow risk:
  X KiB used of Y KiB capacity …` con el contexto de `mem_peaks`.
  En PC la función es stub a 0.

Semántica honesta del aviso: es *early warning* a ≥31 KiB usados; si un
único path salta de <31 KiB a más allá de la base en una sola llamada,
la corrupción del heap inferior puede haber ocurrido ya cuando suena —
el mensaje identifica la causa en el log, no la previene (SH-4 no da
página guardable sobre esta región). `mem_peaks` mostrará el peak sobre
`/32 KB` automáticamente (`MEM_GameStackCapacity`).

Cerrado con la medida de cinemáticas (misma sesión, 2026-12-12): el
peak se mantiene en **21 KiB** con cinemáticas — la suite completa
(menú/base1/power2+give all/unit1+train/cinemáticas) queda en ≤21 KiB
sobre el stack de 32 KiB (11 KiB de margen al fondo, 10 KiB hasta el
umbral del aviso a ≥31 KiB). La nota de stack de `AGENTS.md` se ha
actualizado en consecuencia. Si un path futuro dispara el ERROR,
anotar qué path fue (log serie + `mem_peaks` inmediatamente después).
