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

**Reporte VMU del detector (2026-12-12, a petición del usuario):**
power2 carga en emulador pero se niega en HW real; sospecha: el stack
de 32 KiB. Como en HW no hay consola visible, el detector ahora deja
además un reporte en VMU/SD la primera vez que salta:
`Frz_StackOverflowReport()` (`cl_metrics.c`, DC; stub PC) escribe un
slot `MKFRZnn` con cabecera `STACK-OVERFLOW` (used/cap/peak + mapa/
vista vía `Metrics_ViewContext`) usando la misma infraestructura que
`frzreport_save`, y lo espeja a SD como `MKSTKnn`. Disparo único y
best-effort (alloc zone de 1 KiB + `Frz_VMUWrite`; fallos = mensaje, nunca
fatal). Lectura del resultado al probarlo en HW:

- Aparece el slot `STACK-OVERFLOW` (o el `ERROR:` en serie) al intentar
  cargar power2 ⇒ confirmado: el path de carga supera ~31 KiB de stack;
  el mapa/vista del reporte identifica el momento.
- power2 sigue sin cargar **sin** reporte ni `ERROR:` ⇒ no es el stack;
  siguiente sospecha: transitorios de carga en zone (peak 2543/2560) —
  diagnosticar con `mem_stats` tras el intento fallido de vuelta en menú.

**Actualización (misma fecha, decisión de simplificación):** con el
reporte general de crash de §12 en pie, el reporte VMU *específico* de
stack se retiró por redundante — `Frz_CrashReport` ya incluye el
watermark (used/cap/peak) en todo fatal, y un overflow real que llega a
crashear satura ese watermark en el reporte. Se mantiene el detector
preventivo con su `ERROR:` único por serie/consola en
`Qcommon_Mainloop` (sin escritura VMU): si el uso roza el límite sin
crash, la señal vive en el log serie; el único hueco aceptado es
"rozó 31 KiB, no crasheó y nadie miraba la serie" ⇒ sin artefacto VMU,
que es exactamente el caso inofensivo.

## 12. Addendum 3: reporte VMU en cualquier crash fatal (2026-12-12)

Ampliación de §11 a petición del usuario ("que guarde el log en
cualquier crash"): nuevo `Frz_CrashReport(kind, text)` (`cl_metrics.c`,
DC; stub PC) enganchado en los dos únicos puntos fatales del engine:

- `Com_Error` (rama `ERR_FATAL`, `clientserver.c`): tras el shutdown de
  SV/CL y el cierre del logfile, antes de `Sys_Error`, con el `msg` ya
  formateado. Cubre OOMs fatales (`Hunk_Alloc`, etc.), fallos de carga
  fatales y `Com_Error(ERR_FATAL)` de cualquier subsistema.
- `Sys_Error` (`sys_main.c`): red de seguridad para fatales directos
  (incl. el camino recursivo de `Com_Error`, que llama a `Sys_Error`
  sin pasar por el primer gancho).

El reporte (una sola vez por boot, latch interno —la secuencia
Com_Error→Sys_Error no duplica slot—) escribe un `MKFRZnn` con cabecera
`CRASH <kind>` + mensaje formateado + watermark de stack
(used/cap/peak) + usados/caps de las tres islas + mapa/vista, y espejo
a SD como `CRASHnn`. El buffer de texto es `static` (1536 B): en un
crash el heap puede ser el problema y el reporte no debe depender de
allocarlo (sí usa, best-effort, el buffer zone de empaquetado de
`Frz_VMUWrite`; si falla, mensaje y nada más). Referencias débiles
(`__attribute__((weak))`) desde `common/` y `system/`: en builds
dedicated sin `cl_metrics.o` los hooks quedan inertes.

**Alcance honesto:** esto cubre los crashes que llegan al código de
error del engine. **No** cubre excepciones hardware del SH-4
(instrucción ilegal, error de bus/dirección, cuelgue de TA) tomadas por
el handler del kernel KOS: ahí la CPU ya no es del engine, puede haber
una transferencia Maple a medias, y tratar de escribir la VMU desde la
trampa probablemente cuelgue del todo en vez de reportar. Los
`ERR_DROP` recuperables tampoco escriben (no son crashes; llenarían la
VMU en desconexiones normales). El detector preventivo de stack de §11
se mantiene tal cual: es complementario, y su marca queda dentro del
propio reporte de crash vía el watermark.

## 13. Addendum 4: crash en carga de train (4.º mapa) sin reporte VMU

Síntoma HW 2026-12-12: crash al cargar el 4.º mapa (train) sin que el
reporte de §12 llegara a la VMU (los dumps manuales de métricas sí
funcionaban). Hipótesis compatibles, en orden:

1. **Trampa HW / `abort()` de driver KOS** durante la carga (p. ej.
   assert de `pvr_poly_compile` al subir texturas): ningún gancho del
   engine corre; sintomáticamente es lo más probable para "muere en
   carga sin rastro".
2. El gancho de crash **sí corrió** pero `Frz_VMUWrite` falló al
   allocar el buffer de empaquetado (16 KiB zone con la zona a
   ~17 KiB del límite en power2).
3. Muerte en otro hilo (audio/stream) a rebufo de la carga.

Mejoras aplicadas (sin tocar la causa raíz, que queda para el log serie):

- **Empaquetado estático para crash/status**: `Frz_VMUWrite` acepta un
  buffer estático (`frz_crash_packed`, 16,5 KiB BSS) y los paths de
  crash/status ya no dependen de allocar en zone; `frzreport_save`/
  flush siguen con alloc zone. BSS release: 791.756 → 810.828 B.
- **Checkpoints de carga en VMU**: `Frz_StatusReport("load_start"|
  "load_end", level)` desde `SV_Map` (enganchado en `sv_init.c`,
  no-dedicated) escribe un slot por frontera con stack/islas/mapa. Si
  la carga muere por trampa, el último slot es `load_start` sin su
  `load_end` y contiene el estado al entrar en `SV_SpawnServer`.

Lectura al reproducir: slot `CRASH` ⇒ fatal de engine (mensaje =
causa). Solo `STATUS load_start` ⇒ muerte por trampa/abort dentro de
la carga; siguiente paso: checkpoints más finos dentro de
`SV_SpawnServer` (tras collision, tras brush model, tras precache) y/o
la traza de trampa serie de dbgio. Ningún slot nuevo ⇒ la escritura
VMU misma está fallando (buscar `status checkpoint: VMU write failed`
en serie). Compila PVR debug/release + PC release.

## 14. Addendum 5: revisión de `vmu001.vmd` (crash en train, 2026-12-13)

Imagen VMU de 128 KiB volcada por el usuario. Contenido: 9 payloads
`STATUS`, 6 `FRZ-BEGIN`, **0 `CRASH`, 0 `STACK-OVERFLOW`**, directorios
`MKMETR00-02` + `MKFRZ00-08`. Los checkpoints de carga funcionan (la
escritura VMU desde `SV_Map` está probada en HW); el gancho de crash
nunca disparó en esta sesión. La VMU asigna bloques en orden
descendente, así que la cronología real (pares start/end) es:

| Fase | level | stack used/peak | zone used | hunk used |
|---|---|---:|---:|---:|
| boot | idlog.cin start→end | 12/0 → 13/13 | 1711 | 0 |
| 1.er mapa | base1 start→end | 14/13 → 14/14 | 2139 → 2251 | 0 → 756 |
| 2.º | base2 start→end | 17/14 → 17/17 | 2328 → 2334 | 5967 → 647 |
| 3.º | base3 start→end | 17/17 → 19/17 | 2339 → 2365 | 6990 → 798 |
| **4.º** | **train start → CRASH** | **19/19** | **2413** | 7442 |

Lecturas:

- **La muerte es dentro de la carga de train** (hay `load_start` y no
  hay `load_end`, ni `CRASH`, ni `STACK-OVERFLOW`): trampa HW o
  `abort()` de driver en `SV_SpawnServer`/registro de cliente, no un
  fatal de engine (esos dejarían slot `CRASH`) ni stack (19/32 al
  entrar; el detector no sonó).
- **Zone creep entre mapas**: el uso *current* sube 1711→2413 KiB a lo
  largo de la sesión (+48 KiB entre el fin de base3 y la entrada a
  train). Train entra con **147 KiB libres** de zone; los transitorios
  de carga (decode de texturas/modelos) en mapas grandes ya habían
  llevado el peak a 2543/2560. Sospecha principal: **agotamiento de
  zone durante el precache de train ⇒ allocs NULL dereferenciados ⇒
  trampa** (que explica el "4.º mapa" y la ausencia de reporte).
- `hunk used` en `load_end` ≈ solo colisión (756/647/798 KiB ≈
  secciones 1–12 de cada mapa): el brush del renderer se carga
  **después** de `SV_Map`, en el registro de cliente — por eso el
  `load_start` del mapa siguiente muestra el hunk ya lleno.
- Global constante en 445/512 en las 9 muestras (exacto lo predicho
  tras mover `pvr_failed`).

Checkpoints finos añadidos para la siguiente reproducción:
`collision_done` tras `CM_LoadMap` (`sv_init.c`) y
`brush_start`/`brush_end` alrededor de `Mod_ForName` del world
(`r_model.c:R_BeginRegistration`). El último STATUS en la VMU acota
la fase: `load_start` ⇒ muere en spawn server; `collision_done` ⇒ en
registro/cliente previo al brush; `brush_start` ⇒ dentro del loader
MCBSP; `brush_end` sin siguiente `load_start` ⇒ en precache posterior
(modelos/sonidos/texturas de registro). Compila PVR debug/release + PC.

**Segundo volcado (con rejilla de §14 ya activa):** 20 STATUS —
cadenas completas de 5 fases para idlog/base1/base2/base3 y, para
train, `load_start` (zone 2411) → `collision_done` (zone 2373, hunk
710 = solo colisión, stack 19/32) → muerte. Sin `brush_start`, sin
`CRASH`, sin `STACK-OVERFLOW`: la ventana queda en `SV_SpawnServer`
tras `CM_LoadMap` (clear/inline/`SpawnEntities`/`G_RunFrame`/cola),
tal como se acotó en §15. Este volcado es del binario previo a los
checkpoints `clear_done`/`spawn_done` (esos ya están compilados en los
`.bin` del mirror); la siguiente reproducción con la misma secuencia
debe dejar el último STATUS en `collision_done`, `clear_done` o
`spawn_done`, separando las tres subfases restantes.

## 15. Addendum 6: revisión del segundo volcado (`vmu001.vmd`, 2026-12-13)

Con los checkpoints de §14 la secuencia se lee completa por mapa
(start → collision_done → [load_end] → brush_start → brush_end) y el
crash queda acotado:

- **Último STATUS: `collision_done level=train`** (zone 2373/2560 —
  187 KiB libres —, stack used 19/32, hunk 710). Sin `load_end` de
  train ⇒ la muerte está **dentro de `SV_SpawnServer`, tras
  `CM_LoadMap`** y antes de volver a `SV_Map`: ventana =
  `SV_ClearWorld` + bucle inline + `SpawnEntities` + 2×`G_RunFrame` +
  cola de precache. Sin `brush_start` tampoco se llegó al registro de
  cliente. Sin `CRASH` y sin `STACK-OVERFLOW` ⇒ trampa/abort, no
  fatal de engine; el stack en los checkpoints (≤19 KiB) no apoya
  overflow, aunque la profundidad *durante* `SpawnEntities` no está
  medida por los checkpoints someros.
- Zone creep confirmado con more muestras: 1711 (boot) → 2139
  (base1 start) → 2328 (base2 start) → 2339 (base3 start) → 2409
  (train start). Global constante 445/512 en las 20 muestras.
- `hunk used` en `load_end` ≈ sección de colisión del mapa (756/647/
  798 KiB) y el brush aparece entre `load_end` y el siguiente
  `load_start` (4731–5584 KiB) — coherente con que el brush carga en
  el registro de cliente tras `SV_Map`, no en `SpawnServer`.

Checkpoints finos añadidos para la siguiente reproducción:
`clear_done` (tras `SV_ClearWorld` + inline) y `spawn_done` (tras
`SpawnEntities`) en `SV_SpawnServer` (`sv_init.c`). Lectura:
`collision_done` sin `clear_done` ⇒ clear/inline;
`clear_done` sin `spawn_done` ⇒ `SpawnEntities` (spawn funcs/tracking
VMU de train); `spawn_done` sin `load_end` ⇒ `G_RunFrame`/cola de
precache. Compila PVR debug/release + PC. Si la serie está disponible,
su tail (registro de trampa dbgio con PC) sigue siendo la prueba
directa de la causa.

## 16. Addendum 7: experimento stack 32→48 KiB (2026-12-13)

Pregunta del usuario: ¿subimos el gamestack? Aplicado como experimento
discriminante, no como conclusión: `game_stack_size` 32→48 KiB
(`main_dc.c`), resto idéntico, detector armado. Lógica: los checkpoints
VMU muestrean el stack en puntos someros de `SV_SpawnServer` (≤19 KiB
en train); una profundidad >32 KiB *dentro* de `SpawnEntities` no
quedaría muestreada por ellos, así que ni el crash sin reporte ni los
19 KiB descartan el stack en esa ventana. Lectura al reproducir la
secuencia boot→base1→base2→base3→train con el binario de 48 KiB:

- **train carga** ⇒ era profundidad de stack en la ventana; se queda
  48 KiB (o se biseca 32–48 si se quiere recuperar zone) con el
  detector como red.
- **train crashea igual** (mismo último STATUS) ⇒ stack descartado;
  siguiente hipótesis: alloc NULL por zone en `SpawnEntities`
  (auditar retornos de `Z_TagMalloc`/`GAME_TagMalloc` en
  (`g_spawn.c`/`savegame_vmu*.c`) o trampa de driver en ese tramo.

## 17. Addendum 8: resultado del experimento 48 KiB + dump base3 pesado (2026-12-13)

**Train:** con el stack a 48 KiB el crash es idéntico y en el mismo
sitio — último STATUS `clear_done level=train` (zone 2389/2560, stack
19/48), sin `spawn_done`. **Stack descartado** como causa (la sesión a
64 KiB cargó train con peak total de 21 KiB; a 48 KiB ni se inmuta).
La muerte está dentro de `SpawnEntities` (`g_spawn.c`): spawn funcs y/o
`VMU_SpawnRecord`, con la zone a 171 KiB libres al entrar (alloc NULL
dereferenciado sigue como mecanismo plausible). Checkpoint por entidad
añadido: cada 25 lumps tras spawn+record escribe
`STATUS spawning level=<classname>#<lumpidx>` — el último slot acota
la entidad (+-25) en la siguiente reproducción.

**Base3 pesado (dump con profiling, dos viewpoints):**

| | Viewpoint pesado (1272,1309) | Viewpoint normal (15,1160) |
|---|---:|---:|
| PVR reg / rnd / frame | 19,3 / 19,0 / 33,3 ms | 12,8 / 19,5 / 33,3 ms |
| vtx por frame | 233 KB (max 557) | 129 KB (max 557) |
| R_RenderFrame | 18,4 ms | 11,9 ms |
| R_DrawEntities | 5,14 (max 24,2) | 2,65 |
| R_AliasEmit | 5,25 | 3,31 |
| R_DrawWorld (+LM anidado) | 4,44 (3,86) | 3,35 (3,03) |
| R_DrawViewModel | 1,63 | 1,47 |
| S_Music | ~0,003 (música off en sesión) | ~0,003 |

El sobrecoste del viewpoint pesado (+6,5 ms de reg) se concentra en
`R_RenderFrame` vía entidades/modelos+glow (`R_DrawEntities`,
`R_AliasEmit`, fan/clip de glow), no en el mundo ni en lightmaps.
Datos para el cap de D, consistentes entre mapas: `allocs peak`
380–382 slots (cap 4096), `glowpeak` 23–24 (cap 256) — un cap de
1024/64 dejaría margen ~2,7× sobre todo lo medido. `S_Loops max`
~108–113 ms en ambos dumps: pico esporádico preexistente de
`AICA_AddLoopSounds`, candidato separado si se caza en serie.

## 18. Addendum 9: menús sin pausa temporales para dumps representativos

Problema de método: abrir menú/consola en SP pone `paused=1`
(`cl_console.c:112`, `ui_main.c:117`), así que los dumps de métricas
disparados desde menú capturan frames pausados (vista congelada), no
gameplay. Temporal, hasta cerrar la recolección de datos:

- Nuevo cvar **`cl_unpaused_menus`** (default **1**, archivado;
  `cl_cvar.c` + extern en `client.h`). Con valor 1, abrir consola o el
  primer menú **no** pone `paused=1` ni pausa la música por
  `s_music_pausewithgame` (los sitios de pausa quedan gateados por
  `!cl_unpaused_menus->value`, con guarda NULL).
- **No tocados**: el toggle explícito de pausa (`cl_main.c` CL_Pause),
  la pausa al cargar (`cl_loadpaused`, `cl_network.c`) y la pausa por
  pérdida de foco SDL (`vid_pauseonfocuslost`).
- Reversión: `set cl_unpaused_menus 0` en vivo, o cambiar el default a
  `"0"` en `cl_cvar.c` cuando termine la campaña de medición.
- Compila PVR debug/release + PC release.

## 19. Addendum 10: experimento 48 KiB resuelto + trace por entidad + S_Loops (2026-12-13)

**Train:** con 48 KiB el crash es idéntico (último STATUS
`clear_done`, zone 2389, stack 19/48) ⇒ **stack descartado** (la
sesión a 64 KiB cargó train con peak 21; a 48 ni se inmuta). El
volcado con checkpoints finos acota a lumps 51–75 de `SpawnEntities`
(tras `func_door_rotating#50`): func_timer×2, trigger_counter,
func_wall×3, func_button, light_mine2, speakers/lights/items.
Mecanismo sospechoso: alloc NULL en zone (187 KiB libres al entrar)
dereferenciado sin check, o trap en un spawn func concreto.
Diagnóstico añadido: trace por entidad a slot único `MKSTAT`
(`Frz_StatusReportEx` con `force_name`; `Frz_VMUWrite` acepta nombre
forzado saltando la búsqueda de slot rotativo) tras cvar
`cl_spawn_trace` (default 0, checkpoint *antes* de `ED_CallSpawn`:
el último slot nombra la entidad exacta). Los STATUS de frontera
siguen rotando `MKFRZnn` como hasta ahora.

**Corrección del usuario (2026-12-13): no es crash, es congelación**
— la pantalla se queda en el último frame, sin `CRASH` ni `ERROR`
en serie. Eso reencuadra todo: un cuelgue determinista en la misma
entidad en *todas* las variantes de instrumentación, incluidas las
anteriores a los traces por entidad (volcados 1–2: sin escrituras
dentro del bucle y aun así cuelgue tras `collision_done`/`clear_done`)
⇒ la escritura VMU queda exonerada como causa; el bucle está en código
de juego al procesar la entidad #63 (`trigger_counter`) dentro de
`SpawnEntities`. Descartado también el cocinado: las tres copias de
`train.mcbsp` (mirror/assets/minimal) son idénticas por MD5 y la
entidad #63 es byte-idéntica a la del `.bsp` original, sin bytes
anómalos (comillas/llaves equilibradas). `COM_Parse` es el de Yamagi
sin modificar y sobre esos datos no puede no-avanzar… salvo que el
buffer en runtime difiera del fichero (lectura CD en HW) o que el
cuelgue sea en el allocator al asignar las strings de
`ED_NewString` (heap corrupto acumulado tras 3 mapas — determinista
dada la misma secuencia). Discriminadores sin recompilar:
(1) cargar train en emulador/PC con el binario actual — si cuelga
también, es código/datos determinista y reproducible en casa;
(2) en HW con trace apagado (default actual) — debe colgar igual;
(3) tail de serie durante el cuelgue: spam `is not a field` ⇒ bucle
de parseo; silencio total ⇒ allocator/otro bucle sin prints;
(4) CDI recién recompilado — descarta sector de disco defectuoso.

**Segundo volcado con trace (2026-12-13):** `MKSTAT` =
`parsing lump#57` (zone 2301, stack 19/48) — el crash está entre ese
trace y el de `spawning#57`: `ED_ParseEdict` de la entidad ent#63
(`trigger_counter`, model `*7`, target `t433`, count 13), el filtro
de skill (trivial), o la propia escritura VMU del trace `spawning#57`.
La entidad es byte-idéntica en `.bsp` y `.mcbsp` (el baker solo difiere
en #188) — no es corrupción del cocinado. `SP_light`/
`SP_trigger_counter` son triviales y están guardados;
`VMU_SpawnRecord` chequea cotas. Único deref sin guardia en el camino:
`ED_NewString` (`strcpy` sobre `GAME_TagMalloc` sin check de NULL,
`g_utils.c:494`) — improbable con 258 KiB de zone libre, pero es la
clase de fallo (trampa sin reporte) observada. Experimento
discriminante sin recompilar: reproducir con trace **apagado**
(default actual; quedan los checkpoints rotativos %25): si crashea
igual tras `func_door_rotating#50` ⇒ código de juego en el parse;
si carga ⇒ la escritura del trace #57 es la culpable. El tail de
serie de la trampa (PC dbgio) sigue siendo la prueba directa.

**Base3 pesado (dumps con profiling, semántica corregida):** la
primera columna de los timers FRZ es el **último frame**
(`frame_value`), no una media; `max=` es el peor frame desde reset
(incluye cargas: 1,4–1,7 s). En el viewpoint pesado el frame
capturado es de ~98 ms: `S_Loops` 71 ms domina (`AICA_AddLoopSounds`
carga lazy síncrona por loop audible: `S_LoadSound` = IO disco +
decode + upload SPU, en el hilo principal). Mecanismo de bucle
permanente identificado en código: la rama de fichero inexistente de
`S_LoadSound` (`sound.c:520`) devolvía NULL **sin** marcar
`load_failed` (los fallos de upload sí lo marcan), así que un loop
ambiental con fichero ausente se re-lee del disco *cada frame* mientras
es audible. **Fix aplicado:** latch `load_failed` también en la rama
`!data` (mismo criterio que upload). Si tras el fix el pico persiste,
queda la segunda hipótesis (thrash de evicción en SRAM, con recargas
exitosas) — discriminar con `SRAM_Used` del dump (puente mem activo)
y/o spam `Couldn't load` en serie con `developer 1`. El resto del
frame pesado es render: `R_RenderFrame` 18,4 ms con
`R_DrawEntities`/`R_AliasEmit`+glow por encima del viewpoint normal;
mundo/lightmaps apenas se mueven. `S_Music` ≈0 en estos dumps
(música off en esa sesión).

## 20. Addendum 11: ping-pong de voces stream confirmado en serie + fix (2026-12-13)

El log serie del usuario confirmó la segunda hipótesis de §19 con spam
literal: `SFXStream: stealing voice from world/drip_amb.wav` repetido
por frame en base3. Mecanismo completo (`sfx_stream.c`): hay **3 voces**
de stream para longs; si hay ≥4 loops ambientales audibles a la vez,
`voice_alloc()` robaba la voz loop más vieja ("loops only if forced",
fallback) → al frame siguiente el loop robado volvía a pedir voz y
robaba otra → ping-pong por frame, cada robo con
`voice_release`+`snd_stream_start` (stop/start DMA SPU) y su
`Com_DPrintf` a serie (~ms por robo a 115200 baud). Ese ciclo es el
`S_Loops` ≈70 ms de los dumps.

**Fix:** `voice_alloc(qboolean want_loop)` — un loop **nunca** roba a
otro loop: si las 3 voces son loops, el nuevo loop simplemente no
suena hasta que una se libera (los incumbentes jamás son expulsados;
los one-shots sí conservan el force-steal de último recurso, y el loop
desplazado recupera una voz no-loop al frame siguiente). Tradeoff: con
>3 loops largos simultáneos, los sobrantes quedan mudos en vez de
rotar ~1 frame cada uno (inasuible). Compila PVR debug/release + PC;
lint OK. Esperado: `S_Loops max` colapsa a ms bajos y el spam de
`stealing voice` desaparece salvo robos one-shot legítimos.

## 21. Addendum 12: volcado de emulador (`vmu_save_A1.bin`) — freeze al dump VMU

Sesión Flycast: idlog → demo1.dm2 → base1 → base2 → base3 completos
(81 STATUS rotativos + trace `MKSTAT` hasta el último lump de base3,
`info_player_start#843` = ent#889, el final de la entstring — el trace
por entidad funciona de extremo a extremo). **No hay ningún fichero
dump** (ni `MKMETRnn` ni `MKFRZnn` multibloque): al hacer el metrics
dump VMU en base3 el emulador se congeló antes de escribirlo.

Causa probable, por orden de ejecución en ambos caminos de dump
(`frzreport_save` en `cl_metrics.c` y `metrics_dump_save` en
`metrics.c`): **primero SD, después VMU**. `Metrics_WriteTextToSD`
intenta `sd_init_ex` (SCI y SCIF) + `fs_fat_mount` la primera vez; en
Flycast sin SD configurada ese mount puede colgar el bus Maple de la
emulación, y el dump nunca llega a la escritura VMU. En HW el mismo
código funciona (mount falla rápido sin adaptador; los dumps MKFRZ de
HW lo prueban). Los STATUS no pasan por SD — por eso 81/81 llegaron.

Atajos sin tocar código: en emulador, capturar el dump por **serie**
(`frzreport` imprime el texto completo por Com_Printf sin tocar
SD/VMU; `metrics_dump_save` además ya imprime todo por consola antes
del paso SD). Fix opcional futuro: escribir VMU *antes* que SD en
ambos caminos (la VMU es el fallback garantizado según el propio
comentario) y/o gatear SD tras cvar.

Compila PVR debug/release. La nota de `AGENTS.md` ("now 32 KB")
pendiente de actualizar según el resultado.

## 22. Addendum 13: train acotado a light#56 / trigger_counter — y checkpoints fuera del camino caliente

Reproducción HW con `cl_spawn_trace 1` (volcado `vmu001.vmd` nuevo):
la cadena rotativa llega hasta `spawning func_door_rotating#50` y el
slot único `MKSTAT` marca **`spawning light#56`** (zone 2302, stack
19/48) como última entidad trazada. El trace se escribe *antes* de
`ED_CallSpawn`, así que la muerte está en: el spawn de la luz #56
(ent#62), su `VMU_SpawnRecord`, el parse/`G_Spawn` de la siguiente
entidad (lump57 = `trigger_counter` ent#63, model `*7`), o en la
propia escritura VMU del trace #57. Sin `CRASH` ni `STACK-OVERFLOW`:
sigue siendo trampa, no fatal de engine.

Coste de los checkpoints en carga (queja del usuario, fundada): cada
`STATUS` paga `vmufs_readdir` + escritura síncrona Maple; con trace
activo son ~1000 escrituras por carga de train (1134 entidades) y
~45 con solo los checkpoints %25. Fix aplicado: los checkpoints %25
solo se escriben con el trace **apagado** (con trace hay redundancia
total con MKSTAT); los de frontera (7 por carga) quedan siempre. Se
retiró `set cl_spawn_trace 1` de `mkq2.cfg` (fuente y mirror vía
`sync --cfg`): se reactiva en vivo con `set cl_spawn_trace 1` para
sesiones de diagnóstico. Compila PVR debug/release + PC.

## 23. Addendum 14: estado honesto del congelado de train (2026-12-13)

**El congelado NO está determinado ni tiene fix.** Lo establecido:
ventana = spawn de `light#56` (ent#62) / su `VMU_SpawnRecord` /
parse+spawn de `trigger_counter#57` (ent#63) / la propia escritura
del trace #57. Descartados: stack (48 KiB no cambia nada; checkpoints
a 19/48), fatal de engine (sin slot CRASH), exhaustion de zone como
única explicación (258 KiB libres en ese instante; el crecimiento
timestamps no aplica — determinista en la misma entidad entre
reproducciones apunta a código, no a presión marginal).

Auditoría estática de sospechosos: `SP_light` trivial (style ausente
⇒ 0), `SP_trigger_counter` trivial, `VMU_SpawnRecord` con cotas
chequeadas. Único deref sin guardia visible en el camino:
`G_Strdup` (`g_utils.c:494`) hace `strcpy` sobre el resultado de
`GAME_TagMalloc` sin comprobar NULL — improbable como causa con
258 KiB libres, pero es la clase de fallo que produciría trampa sin
reporte. Instrumentación para la siguiente reproducción: además del
trace previo al spawn, checkpoints `parsing#<lump>` (antes de
`ED_ParseEdict`, solo índice) y `spawned <classname>#<lump>` (tras
spawn+record), ambos a `MKSTAT` y solo con `cl_spawn_trace 1` — el
último slot separa parse vs spawn-func vs record. El tail de serie
de la trampa (PC/registros dbgio → addr2line sobre el ELF debug)
sigue siendo la prueba directa si está disponible. Compila PVR
debug/release + PC. **Sin fix de causa raíz hasta ese dato.**

**Resultado T1/T2 (2026-12-13):** ambos fallan (congelado) en HW —
con defaults (sin escrituras VMU en carga) y también en arranque en
fresco directo a train. Quedan exoneradas las escrituras de
checkpoint/trace y el estado acumulado de sesión; el cuelgue es
intrínseco a cargar train en HW real con este binario/disco.
Discriminadores pendientes (T3): tail de serie durante el cuelgue
(spam `is not a field` ⇒ bucle COM_Parse; silencio ⇒ allocator/otro),
boot desde SD saltando el CD (sectores/LBA del CDI), y reconstruir
el CDI (nuevo layout) como variante de la anterior.

## 24. Addendum 15: HW-only — checkpoints STATUS gateados por cvar (default off)

Aclaración del usuario: el cuelgue es **solo en hardware real** (PC y
emulador cargan train bien). Eso desplaza el ranking: fuera el parseo
de datos (idéntico en las tres plataformas) y el stack (48 KiB no
cambió nada); quedan (a) escrituras VMU síncronas durante la carga —
en emulador son instantáneas, en HW son transacciones Maple con
esperas, y el estado acumulado (ficheros, FAT, heap) crece por mapa
hasta el 4.º — y (b) el allocator DC bajo fragmentación acumulada.

Mitigación aplicada (también discriminador): los checkpoints de
frontera y los %25 quedan tras el nuevo cvar **`cl_status_vmu`
(default 0**, archivado; gate en el wrapper `Frz_StatusReport`).
El trace por entidad (`MKSTAT`) sigue tras `cl_spawn_trace` en sus
call-sites. Toggle en menú dev junto al trace. Sin cvar activo, la
carga de mapas no hace **ninguna** escritura VMU síncrona (solo
quedan el crash-report fatal y el detector de stack, que no escriben
salvo disparo). Si train carga con el default nuevo ⇒ las escrituras
eran (parte de) la causa; si cuelga igual ⇒ queda el allocator/la
lectura CD, y el tail de serie + checkpoint aislado con
`cl_status_vmu 1` vuelven a ser el camino. Compila PVR debug/release
+ PC; `lint-menu` OK; cfg sincronizado al mirror.

## 25. Addendum 16: es cuelgue, no crash — descartes y discriminadores (2026-12-13)

Corrección del usuario: la pantalla se congela sin responder (no
hay trampa ni filas de serie nuevas). Eso explica la ausencia total
de `CRASH`/`STACK-OVERFLOW` en todas las reproducciones y desplaza
el foco a un **bucle infinito sin prints** dentro de
`ED_ParseEdict(ent#63)` (el trace `parsing#57` aterrizó; el siguiente
de `spawning#57` no). Cadena de descartes con evidencia:

- **Escrituras VMU**: exoneradas — los volcados 1–2 (sin escrituras
  dentro del bucle) ya colgaban en la misma ventana, y T1/T2 corrieron
  con todo apagado (verificado: el `config.cfg` de runtime no contiene
  `cl_spawn_trace` ni `cl_status_vmu`).
- **Datos**: las tres copias de `train.mcbsp` son idénticas por MD5;
  la entidad #63 es byte-idéntica a la del `.bsp` y no tiene bytes
  anómalos; `COM_Parse` (Yamagi sin modificar) siempre avanza o
  devuelve `""` con `data=NULL` ⇒ `ED_ParseEdict` sale por `GAME_Error`
  salvo que el buffer en RAM difiera (lectura SD) o el bucle sea en
  otro sitio sin prints.
- **Stack**: descartado (48 KiB no cambia nada; checkpoints a 19/32).
- **Spawn funcs / record VMU**: triviales y con cotas chequeadas.
- **Lectura CD/SD**: `MCB_ReadDirect` chequea `FS_Read == len`
  (lectura corta ⇒ `ERR_DROP`, no cuelgue) y el parseo es sobre la
  copia en RAM ya leída cuando `collision_done` aterrizó.

Hipótesis que quedan: (a) cuelgue del allocator ramcast al asignar en
`ED_NewString` con el heap en el estado exacto tras la secuencia
(HW-only por trayectoria de fragmentación distinta a PC/emulador);
(b) copia en RAM del entstring corrupta por lectura SD marginal en
ese sector (determinista en la misma tarjeta/imagen); (c) interacción
con threads de audio/Maple en HW. Discriminadores sin repetir la
misma prueba: cargar train **directo en Flycast** con trace activo
(si cuelga ahí, es reproducible en casa y un backtrace gdbstub lo
resuelve; si carga, es capa HW — SD/Maple/timing); tail de serie
durante el cuelgue (spam `is not a field` ⇒ bucle de parseo sobre
buffer corrupto; silencio ⇒ allocator/otro bucle mudo); y como
último recurso instrumentado, un hilo heartbeat que vuelque la fase
actual a `MKSTAT` aunque el hilo principal esté colgado.

## 26. Addendum 16: stack restaurado a 32 KiB + revisión BSS-opt vs cuelgue

El experimento de 48 KiB (Addendum 14) no cambió el cuelgue ⇒ no era
profundidad de stack. **Stack restaurado a 32 KiB** (`main_dc.c`),
detector intacto. Compila PVR debug/release.

Revisión de los cambios de la reducción BSS contra la ventana del
cuelgue (`SpawnEntities` → `ED_ParseEdict` ent#63), por si algo
arrastráramos de ahí: ninguno toca ese camino — `fs_handles`
512→128 (sin FS en el parseo; handles secuenciales ≪128 en carga),
`con.text`/`key_lines` (consola), `pvr_failed`→Global (texturas, tras
el spawn), `vmub`→zone (solo en build de save; el stash de transición
corre en `gamemap` *antes* de `SV_Map`, libera el alloc al volver y
sus fallos son graceful con retorno 0), scratch VMU compartido (solo
rutas save/stash), `frz_*` (solo comandos de dump). La única
interacción sistémica es indirecta: la reducción movió los límites
de isla (+310 KiB al pool auditado y +32 KiB de `pvr_failed` a Global),
cambiando el layout de heap del binario — un corruptor latente podría
manifestarse distinto, pero el cuelgue es determinista en la misma
entidad con y sin checkpoints de por medio. Sin evidencia de
regresión por la reducción BSS; el cuelgue queda como estaba antes
de ella en términos de ventana (dentro de `SpawnEntities` en train),
pendiente del tail de serie o del trace con `cl_status_vmu 1` /
`cl_spawn_trace 1` ya disponibles.

## 27. Addendum 17: hipótesis del guard (canary) revisada + build diagnóstico a 64 KiB

Sospecha del usuario: tras la reducción BSS hay contaminación de
memoria y un guard congela el juego al detectarla. Verificado en el
fuente de ramcast (`../ramcast`): el mecanismo existe tal cual —
canary muerto ⇒ `ramcast_debug_panic` (log `PANIC:` + crash dump por
el log serie) ⇒ `abort()` ⇒ en HW sin serie, congelado mudo.
**Pero está inactivo en los binarios actuales**: en ambos ELF
(debug y release) `ramcast_debug_canary_set/verify` y
`ramcast_debug_lifecycle_init` son stubs **débiles (W)** de
`debug_stubs.c`; la librería debug solo se enlaza con
`WITH_RAMCAST_DEBUG=yes` y el default del ejemplo es `no` (sin
`config.mk` local en este worktree). El guard no puede explicar el
congelado de *estos* binarios. Lo que sí puede, con el mismo síntoma
(cuelgue mudo en un alloc de `ED_ParseEdict`): el allocator principal
de ramcast recorriendo una free-list corrupta — corrupción latente
cuyo punto de manifestación depende del layout, que la reducción BSS
y los cambios posteriores han movido varias veces; el sospechoso
concreto más cercano a la ventana sigue siendo un OOB previo en la
carga (conversores MCBSP / strings) o un alloc sin check
(`ED_NewString`).

Preparado para discriminar sin tocar más código: build diagnóstico
con el stack restaurado temporalmente a **64 KiB** (la última
configuración que cargó train en HW). Si train carga ⇒ interacción
layout/stack (se queda 64 o se biseca); si congela igual ⇒ ni stack
ni layout de stack: siguiente paso, build con
`WITH_RAMCAST_DEBUG=yes` (config local gitignored) para que el
canary nombre tag+puntero del bloque corrupto en serie en el momento
exacto del primer alloc tras la corrupción. Compila PVR
debug/release. Sin commitear.

## 28. Addendum 18: stack a 128 KiB como prueba descartable (2026-12-13)

A petición del usuario, el build diagnóstico lleva el stack a
**128 KiB** (el tamaño original pre-reducciones) para zanjar la
cuestión del stack de una vez: si train congela también a 128 KiB,
el tamaño de stack queda definitivamente excluido y la caza pasa a
corrupción de heap (build con canaries, §27); si carga, se biseca
48–128 para el tamaño permanente. Coste conocido: reserva 96 KiB más
de zone que a 32 KiB desde el boot — en power2 el peak de zone
medido (2543/2560 a 64 KiB con `pvr_failed` aún en zone) podría
cruzar el cap con este tamaño diagnóstico; es el precio de la
prueba, no el estado final. Compila PVR debug/release. Sin commitear.

## 29. Addendum 19: 128 KiB tampoco carga — stack descartado; restaurado a 32

Resultado HW del experimento de §28: train **sigue congelándose con
128 KiB**. El tamaño de stack queda definitivamente excluido como
causa (32/48/64/128 idénticos; peaks medidos ≤21 KiB). Restaurado a
**32 KiB** con el detector activo (el peak de suite completa con
cinemáticas fue 21 KiB; margen 11 KiB al fondo, aviso a ≥31 KiB).
Compila PVR debug/release.

El cuelgue queda acotado a `ED_ParseEdict(train ent#63)` o su
allocator inmediato en HW, sin prints ni reporte: la hipótesis de
trabajo pasa a ser corrupción de heap latente (manifestándose como
bucle del allocator) — el build con
`WITH_RAMCAST_DEBUG=yes` (§27) es el siguiente paso diagnóstico: el
canary nombrará tag+puntero en el primer alloc/free tras la
corrupción, o demostrará que no hay corrupción de heap y el bucle es
de parseo puro sobre la copia en RAM. Sin commit todavía.

## 30. Addendum 20: ¿recortó la reducción BSS algo que train necesite? (simulación)

Comparación demanda-real (parseo de los `.mcbsp` shipped) vs cada
tamaño reducido, en la ventana del cuelgue y en la carga:

| Recorte | Valor antes → después | Demanda de train | ¿Cabe? |
|---|---|---|---|
| `fs_handles` | 512 → 128 | Apertura secuencial (loaders abren/cierran por fichero; en `SpawnEntities` no hay FS) | Sí, de sobra |
| `con.text` / `tbuf` stack | 32768 → 8192 | Scrollback de consola; el `tbuf` es copia del mismo tamaño | Sí (solo wrap antes) |
| `key_lines` | 32×1024 → 8×1024 | Historial de entrada | Sí (solo profundidad) |
| `pvr_failed` (isla) | BSS → Global, **misma capacidad 512** | Misses acumulados por sesión ~240/mapa × 4 ≈ 960 > 512: la caché se satura en base3/train y re-sondea FS por textura sin glow *en render* (no en spawn). Preexistente, no regresión; subir a 1024 costaría +32 KiB de Global (445→477 <512, cabe) | Saturada en sesión, inocua para el cuelgue |
| `vmub` / `frz_*` / scratch VMU | BSS → zone / deduplicados | Mismas capacidades por alloc; `vmub` solo en builds de save (stash de transición corre *antes* de `SV_Map` y libera al volver) | Sí |
| Stack | 128→64→48→32 (experimentos) | Profundidad en la ventana ≪32 KiB (cadena parse <1 KiB sobre baseline 19) | Sí; 48/64/128 congelan igual |

Demandas de train simuladas desde su `.mcbsp`: 1134 entidades en
entstring, **1051 spawnadas en hard** (la mayor de la campaña:
base1 607, base2 628, base3 844; power2 1582 sí carga en HW, luego el
volumen de entidades no es el bloqueo), 85 cmodels con refs inline
máx `*84` (dentro), 876 texinfos. Nada de lo reducido tiene una
capacidad que train supere en la ventana del cuelgue; la única
interacción sistémica sigue siendo indirecta (layout/trayectoria del
heap). Plan afinado propuesto (sin serie): **breadcrumb en RAM**
(lump + campo actualizados sin IO desde `ED_ParseEdict`) +
**hilo heartbeat** que durante cargas vuelca `MKSTAT` cada ~2 s con
breadcrumb+stack+islas — si el hilo principal cuelga en un alloc, el
slot nombra el campo exacto sin depender de que sobreviva para
escribir. Pendiente de OK del usuario.

## 30. Addendum 20: binario diagnóstico con canaries listo (2026-12-13)

Preparado y verificado: `makroncast_dc_pvr_aica_debug_canary.bin` en la
raíz del repo (build debug enlazado con `WITH_RAMCAST_DEBUG=yes` vía
`config.mk` local temporal, ya retirado; símbolos canary fuertes `T`
en el ELF — en los binarios normales son stubs débiles `W`). El mirror
queda con los binarios limpios habituales (verificado por `nm`).
Protocolo HW: desplegar ese `.bin` (SD/DreamShell), serie capturando,
reproducir la llegada a train. Salidas posibles:

- **`CANARY DEAD at %p (Tag: N)` + `PANIC`** en serie al congelarse ⇒
  corrupción de heap confirmada; el tag/puntero acota el bloque y el
  momento (primer alloc/free tras el OOB) — con `mem_check` entre
  mapas se puede encontrar en qué carga apareció la primera
  violación.
- **Congela sin `PANIC`** ⇒ el heap no está corrupto en los bloques
  canariados: el bucle es de parseo puro sobre la copia en RAM
  (entonces: copia fresca de `train.mcbsp` a la SD / rebuild CDI
  discriminan sector vs código).

Sin commit todavía (diagnóstico + binario canary en raíz sin trackear
a propósito).

**Resultado de la primera prueba con canary (2026-12-13):** train se
congela **sin mensaje de canarios** (el usuario no tiene captura serie
en este setup CDI/SD, así que un eventual `PANIC` sería invisible;
el dato útil pasa a ser *dónde* congela respecto al binario limpio y
el conteo de `mem_check` entre mapas). Flujo acordado: binario canary
+ toggles `cl_status_vmu`/`cl_spawn_trace` desde el menú dev +
secuencia de campaña con `mem_check` tras cada mapa; el volcado VMU
resultante + los conteos por mapa discriminan corrupción (freeze se
adelanta / conteo >0 en un mapa concreto) de bucle de parseo limpio
(mismo punto que sin canaries, conteos a 0).

**Corrección (2026-12-13):** el usuario ejecuta el CDI desde SD y
**no puede capturar la serie** — el `PANIC` del canary (solo dbgio
serie) no le sirve tal cual; el binario canary queda como referencia
de mecanismo, no como herramienta. La ventana acotada por los tres
volcados, en código, es:

- **Entrada**: trace `parsing#57` aterrizado (`g_spawn.c`, justo
  antes de `ED_ParseEdict` para la entidad lump57 = ent#63
  `trigger_counter`); `G_Spawn` de esa entidad ya completado.
- **Salida que nunca llega**: trace `spawning#57` (inmediatamente
  antes de `ED_CallSpawn`), en un build con ese trace activo.
- **Dentro**: `ED_ParseEdict` de ent#63 — 6 pares clave/valor
  (`model "*7"`, `spawnflags 2049`, `target "t433"`, `count 13`,
  `targetname "goons1"`, `classname "trigger_counter"`; 4 allocs
  `ED_NewString`→`GAME_TagMalloc(TAG_LEVEL)`, 2 `F_INT` por strtol)
  y el bloque de filtro skill/deathmatch (no tomado para sf=2049).
  Con trace apagado (repro T1/T2) no hay escrituras dentro: el
  cuelgue es en este código o en sus allocs, sin prints (sin el spam
  `is not a field` que daría un bucle `COM_Parse` sobre buffer
  corrupto… si hubiera serie que lo mostrara).

Instrumento viable sin serie: breadcrumb en RAM (último lump/campo
parseado, actualizado sin IO) volcado por un hilo heartbeat a
`MKSTAT` cada pocos segundos durante cargas — si el hilo principal
cuelga dentro del parseo, el último slot nombra el campo exacto.
Pendiente de OK del usuario para implementarlo.

## 31. Addendum 21: pvr_failed 512→1024 en Global (aplicado); breadcrumb descartado por ahora

Aplicado a petición del usuario: `PVR_FAILED_MAX` 512→1024 (64 KiB en
StaticPool, fallback zone intacto). Global esperado ~445→477/512 KiB.
Cubre la saturación acumulada por sesión (~240 misses/mapa) que
dejaba re-sondeos FS por frame en render tras base3 — no toca el
cuelgue de train en spawn (anterior a cualquier textura), que sigue
sin causa raíz ni fix. El breadcrumb+heartbeat **no** se implementa:
el usuario prefiere no añadir más instrumentación de métricas/VMU que
mantener; queda como opción documentada si vuelve a hacer falta.
Compila PVR debug/release. Sin commitear.

## 32. Addendum 22: guards que faltaban en la ventana del parseo (2026-12-13)

Pregunta del usuario: el freeze, ¿tiene guard? Auditoría: los loaders
MCBSP sí tienen guard por sección (fallo ⇒ `ERR_DROP`, el mapa no
carga y el juego sigue; lecturas chequeadas `FS_Read == len`) y
`ED_ParseEdict` ya tenía guardas de EOF/llaves vía `GAME_Error`. El
freeze los evade porque ocurre *dentro* de una llamada sin volver:
los dos huecos justo en la ventana eran (1) allocs de strings sin
comprobar (`ED_NewString` y `G_CopyString` hacían `strcpy` sobre el
resultado directo de `GAME_TagMalloc`) y (2) ningún guard de progreso
en el bucle de parseo si la copia en RAM del entstring estuviera
corrupta. **Guards añadidos** (caen a `GAME_Error`/drop limpio):
`ED_NewString` y `G_CopyString` comprueban NULL tras `GAME_TagMalloc`;
`ED_ParseEdict` verifica que el puntero avanza por iteración
(`parser made no progress`). Límite honesto: si el cuelgue es *dentro*
del allocator de ramcast (bucle en la búsqueda de hueco), ningún guard
de juego puede disparar — para eso está el build con canaries de §30
o el heartbeat descartado en §31. Compila PVR debug/release + PC.


## 33. Addendum 23: coste RAM de los canaries (¿sale del hunk?) + binario canary actualizado

Verificado en el fuente de ramcast (`../ramcast/src`): el canary son
**4 B al final de cada bloque del ManagedHeap**, escritos al asignar
(`canary_set`) y verificados al **liberar** (`Mem_Free` →
`canary_verify` → `ramcast_debug_panic`: log + crash dump por serie +
`abort()`). El tracker de debug se asigna desde la **isla interna**
(32 KiB ya reservados en la contabilidad del pool; si no cabe, se
desactiva solo). La librería debug completa añade ~11 KiB de texto
(auditoría: `_canary.bin` 1.253.908 B vs limpio ~1.242.916 B), que
reduce el pool auditado en esa cantidad ⇒ **el cap de HunkPool baja
~11 KiB (10718→~10707)**. El hunk de train (~7,1 MB de peak) conserva
~3,6 MB de margen: los canaries **no** le quitan nada significativo
al hunk. Donde sí cobran es en la **zone**: +4 B (más redondeo) por
bloque vivo — estimado +30–80 KiB en el pico de train (quedan
~100–200 KiB libres al entrar al spawn) y potencialmente sobre el cap
en power2 (peak 2543/2560 sin canaries): en el build diagnóstico eso
puede manifestarse como allocs fallidos antes de tiempo (con los
guards nuevos, drops limpios en vez de trampas). Aceptable para un
binario de diagnóstico.

Preparado esta sesión: `makroncast_dc_pvr_aica_debug_canary.bin` en
raíz (desde el código actual, símbolos canary fuertes `T`
verificados), mirror restaurado a limpio (stubs `W`). Como el usuario
no puede imprimir la serie desde CDI/SD, el protocolo útil sin serie
es: canary ON + `cl_status_vmu 1`/`cl_spawn_trace 1` (toggles del
menú dev) + secuencia a train → si hay corrupción, el freeze se
adelanta al primer free/alloc posterior y el último STATUS lo
bracketa; más `mem_check` entre mapas (nueva entrada en
`perf_reports` del menú dev) cuyo conteo de violaciones se lee en la
consola de la TV. Sin commit todavía.

## 34. Addendum 24: el PANIC del canary también deja reporte en VMU (callback)

A petición del usuario (sin serie disponible en su setup CDI/SD):
registrado un callback de log de ramcast en `MEM_InitIslands`
(`ram_main.c`, solo DC, setter débil — inerte sin la librería debug)
que captura en un ring estático de 2 KiB las líneas del log de debug
de ramcast y, al ver la línea `PANIC:`, dispara
`Frz_CrashReport("canary_panic", ring)` — es decir, un slot VMU
`MKFRZnn` con cabecera `CRASH canary_panic` + líneas capturadas
(incl. `CANARY DEAD at %p`) + contexto habitual (stack/islas/mapa),
antes de que ramcast complete el crash dump y el `abort()`. El latch
de `Frz_CrashReport` (una vez por boot) y el buffer estático hacen el
reentrada-seguro el disparo desde contexto de allocator; el
empaquetado reutiliza `frz_crash_packed` estático (sin alloc zone).
Límites honestos: best-effort (si el allocator está demasiado roto
para las mini-allocs de `vmufs_readdir`, el reporte puede no llegar);
las líneas del crash dump *posteriores* al `PANIC:` no se capturan
(el disparo es en la línea PANIC, que va tras la de `CANARY DEAD`).
Estado de builds: el default actual de `config.mk.example` es
`WITH_RAMCAST_DEBUG := yes` (cambiado por el usuario), así que los
binarios del mirror son **canary builds** hasta revertirlo a `no` y
recompilar. Compila PVR debug/release + PC. Sin commitear.

## 35. Addendum 25: la SD está íntegra (MD5) — queda la capa de lectura en HW

El usuario montó la SD en el PC anfitrión: el
`makroncast_dc_min_pvr_aica.cdi` de la tarjeta es **bit a bit
idéntico** al del repo (`bd9b87338055e07b816e3add726724bf`, 128817353
B en ambos). Los datos *almacenados* están perfectos: no hay sector
corrupto en reposo ni en el contenedor ni (por construcción) en el
`train.mcbsp` interior. Si la corrupción existe, ocurre **al leer en
runtime en la consola**: SD → emulación CDI de DreamShell → driver
CD de KOS → FS del juego, cadena que en emulador/PC es lectura de
fichero perfecta. Discriminadores sin recompilar el juego:
(1) boot desde ficheros sueltos en SD (sin capa CDI) y cargar train;
(2) CDI reconstruido de cero (layout/LBA nuevos) en la misma SD;
(3) si ambos fallan igual, la capa de almacenamiento queda exonerada
y el cuelgue es de código/allocator en HW — ahí el heartbeat de §31
vuelve a ser la opción, a la espera de OK del usuario.

## 35. Addendum 25: con canaries tampoco hay reporte — la lectura SD pasa a sospechosa nº1

Prueba HW del usuario con el binario canary (§30, ya con callback VMU
de §34): train se congela **sin mensaje de canarios y sin slot VMU
nuevo**. Lectura: o el canary nunca disparó (heap limpio para ese
mecanismo ⇒ el bucle no es de allocator corrupto) o su volcado
síncrono también se colgó — pero los checkpoints STATUS de la misma
sesión sí escribían (§22), así que la escritura VMU funciona en
general. Aclaración del usuario: **solo pasa en hardware real**; PC y
emulador cargan train bien con el mismo binario/datos, y todo corre
desde **SD** (CDI en SD vía DreamShell), no desde CD.

Con ese dato, la hipótesis principal pasa a ser la **lectura del
`train.mcbsp` desde la SD**: una copia en RAM del entstring corrupta
a partir de cierto sector haría que `COM_Parse` derivara en la
entidad #63 (p. ej. comilla sin cerrar en el buffer ⇒ vaga por el
hunk como tokens basura, bucle sin prints visibles en plaque de
carga) — determinista (mismo sector en cada carga), solo-HW (PC y
emulador leen la imagen perfecta), y compatible con "otros mapas
cargan" (sus sectores están bien). Tests sin código, en orden:
(1) `md5sum` del `train.mcbsp` en la SD vs repo
(`205815b99cd030e75f3fb61338829810`); (2) copia fresca del fichero a
otra carpeta/clusters de la SD y recarga de train; (3) rebuild del
CDI (layout nuevo); (4) durante el cuelgue, ¿sigue el audio?
(si sigue ⇒ hilo principal girando; si se corta ⇒ stall más abajo).
Solo si la SD queda exonerada tiene sentido el heartbeat de §31.

## 36. Addendum 26: basedir SD preferente `/sd/quake2` (layout consolidado)

A petición del usuario (juego entero en una carpeta de la SD, sin
ficheros en la raíz): `Sys_GetWorkDir` (`sys_dc.c`) ahora sondea
`/pc` → **`/sd/quake2/baseq2`** (basedir `/sd/quake2`) → `/sd`
(layout antiguo, compat hacia atrás) → `/cd`. Los dumps de texto a SD
escriben en `/sd/quake2/<NAME>NN.txt` (con `mkdir` best-effort;
el mount sigue en `/sd`, y el sync de FAT igual). Layout objetivo:
`/sd/quake2/` con el binario y el árbol `baseq2/` dentro (copia del
mirror), booteable desde DreamShell sin pasar por la capa CDI —
precisamente el discriminador SD-vs-CDI de §35. Compila PVR
debug/release + PC. Sin commitear.

## 37. Addendum 27: flujo Deecy T2 (dcload) para discriminar el cuelgue sin HW

Propuesta del usuario: probar en Deecy, que sí permite montar una
carpeta y ejecutar binarios directos. Verificado en
`stuff/tools/python/run/engine.py:328-382`: es el modo **T2/dcload**
de dos terminales —

- T1: `./mkdc rundc --emulator deecy --scif` (Deecy con CDI dcload +
  `--scif`; con `--gdb` arranca pausado esperando).
- T2: `./mkdc rundc --emulator deecy --dcload` (`dc-tool-ser -x
  <mirror>/makroncast_dc_pvr_aica_debug.bin -c <mirror>`: sube el
  `.bin` y monta el mirror como `/pc/` — el engine detecta
  `basedir=/pc` y lee los ficheros sueltos del host, sin CDI ni SD;
  `--gdb` añade servidor GDB con el ELF de `build/`).

Valor para el cuelgue de train: reproduce el entorno DC completo
(allocator ramcast DC, heap de 2,5 MiB) sin la capa de almacenamiento
HW (ni SD ni GD-ROM emulado): si train carga en T2 ⇒ el cuelgue es de
la ruta de lectura en HW (SD/CDI/DreamShell), no del código; si
también cuelga, es reproducible en casa y el SCIF de T1 captura
prints/PANIC en directo. Para probar el build canary en este flujo:
sustituir temporalmente el `.bin` debug del mirror por
`makroncast_dc_pvr_aica_debug_canary.bin` antes del T2 (y restaurar
después). Requisitos: `DEE_BIN`/`DC_TOOL_SER` presentes
(`./mkdc doctor`). Sin cambios de código en esta tanda.
## 36. Addendum 26: el engine ya soporta boot desde SD con ficheros sueltos

Revisión de rutas (`sys_dc.c:466`, `fs_api.c:2358`): `Sys_GetWorkDir`
proeba `/pc` (dcload) → `/sd` → `/cd` y fija `basedir` en el primero
montado; FS construye los searchpaths desde `basedir` (+ `cddir`
`/cd` como fallback en DC). El engine **no** monta la SD por sí mismo
(solo el dump lazy de métricas lo hace): la detección depende de que
DreamShell ya tenga `/sd` montada al lanzar el `.bin` (módulo SD
activo), que es el escenario de boot suelto. Layout necesario en la
SD: `baseq2/` en la raíz con el árbol del mirror (maps, models,
sound, music, textures…), el `.bin` en cualquier carpeta. Verificación
en vivo: cvar `basedir` en consola debe decir `/sd`. Esto habilita el
test SD-vs-CDI de §35 sin cambios de código.

## 37. Addendum 27: el engine monta la SD en el probe de basedir (boot suelto roto)

Síntoma (HW, boot suelto desde SD en ambos layouts): fatal en
`Draw_InitLocal` (`Couldn't load pics/conchars.pcx`) pese a que el
fichero existe en la tarjeta (MD5 idéntico al repo). Causa: el engine
**nunca monta la SD al arrancar** (solo el dump perezoso de métricas lo
hacía); si DreamShell desmonta la SD al lanzar el binario, el probe de
`Sys_GetWorkDir` no ve `/sd`, latcha `basedir=/cd` para siempre y los
searchpaths apuntan al CD ausente en boot suelto. En CDI funciona
porque `/cd` sí existe. Fix (`sys_dc.c`): si el probe inicial no ve
layout SD, montar la SD ahí mismo (`sd_init_ex` SCI→SCIF +
`fs_fat_mount("/sd")`, mismo patrón que el dump) y re-sondear
(`/sd/quake2/baseq2` → `/sd/baseq2` → `/sd` → `/cd`). El mount solo
se intenta si la SD no era visible, así que el boot por CDI no paga
nada. Verificación en HW: en consola, `basedir` debe decir
`/sd/quake2` (layout consolidado) y el juego debe llegar al menú
desde ficheros sueltos. Compila PVR debug/release. Sin commitear.

**Resultado de la primera prueba de boot suelto desde
`/sd/quake2/`:** layout en la tarjeta correcto
(`quake2/baseq2/pics/conchars.pcx` presente y con MD5 idéntico al
repo) y binario actual (mismo MD5 que el mirror, con el probe nuevo),
pero `Draw_InitLocal` muere con `Couldn't load pics/conchars.pcx`.
Sospecha: el probe `opendir("/sd/quake2/baseq2")` de
`Sys_GetWorkDir` falla en el fs_fat de DreamShell/KOS en HW (subdir
anidado en el primer acceso) y `basedir` queda en `/sd`, con lo que el
searchpath apunta a `/sd/baseq2` (inexistente). Discriminadores en
vivo por consola (sin serie): `basedir` debe decir `/sd/quake2`;
`path` lista los searchpaths; `dir pics` prueba el listado anidado.
Si `basedir=/sd`, la mitigación es sondear un solo nivel
(`opendir("/sd/quake2")` + comprobar `baseq2` dentro) o volver al
layout en raíz como workaround.

## 38. Addendum 28: flujo Deecy T1+T2 reparado (rutas + CDI de dcload generado)

Los comandos `rundc --emulator deecy` fallaban por rutas, no por el
flujo: (1) `DC_TOOL_SER` apuntaba a `emu/dc-tool-ser` (inexistente;
el binario copiado por el usuario vive en `stuff/dreamcast/tools/`)
— default corregido en `config.py` a `stuff/dreamcast/tools/dc-tool-ser`
y retirado el symlink provisional; (2) `dcload-serial.cdi` no existía
en ningún sitio — generado desde el checkout kosaio de dcload-serial
(loader ELF en el contenedor + `mkdcdisc` del repo) y dejado en
`stuff/dreamcast/emu/dcload-serial.cdi`. Verificado: `doctor` marca
OK en `emu.deecy`/`emu.dc-tool`/`emu.dcload-cdi`, y smoke test del T1
bajo Xvfb (Deecy inicializa, abre SCIF en `/tmp/deecy/scif` y carga
el CDI de dcload). Nota: `Deecy -g <bin>` NO es la vía directa — lo
trata como disco (`UnknownDiscFormat`, verificado); el mecanismo
"binario directo + carpeta" de Deecy es justamente T2: `dc-tool-ser`
sube el `.bin` por SCIF y sirve el mirror como `/pc/` (chroot). Uso:
T1 `./mkdc rundc --emulator deecy --scif` en una terminal; T2
`./mkdc rundc --emulator deecy --dcload` en otra (usa sudo para el
chroot; `--gdb` añade servidor GDB con el ELF de `build/`).

## 38. Addendum 28: canaries también en DC (verificado) + CDI de reintento en HW

Duda del usuario: el comentario de `WITH_RAMCAST_DEBUG` en
`config.mk.example` menciona solo las libs de PC. Verificado en el
repo de ramcast: **la librería debug es multiplataforma** —
`lib/` contiene `libramcast_debug_dc.a`, el Makefile compila
`src/debug/` para HW con `-DPLATFORM_DREAMCAST` (el único guard
`PLATFORM_LINUX` es el `atexit` de leak-dump, irrelevante en DC), y
nuestro Makefile enlaza `-lramcast_debug_dc` (whole-archive) para DC
con la misma opción. El comentario del example es texto heredado de
la sección PC. Confirmado empíricamente: los ELF DC de esta sesión
llevan los símbolos canary fuertes (`T`) y el panic imprime su dump
por el log de debug de ramcast (serie), que nuestro callback (§34)
intercepta hacia VMU.

Para el reintento en HW se regeneró el CDI mínimo
(`release/makroncast_dc_min_pvr_aica.cdi`, con `--update-bin`):
contiene el binario debug actual (canaries + callback VMU +
checkpoints gateados); strings verificados dentro de la imagen
(`libramcast_debug: enabled`, `Heap buffer overflow detected`,
`canary_panic`). Protocolo: toggles de menú dev activos
(`cl_status_vmu` + `cl_spawn_trace`), secuencia de campaña hasta
train; al congelar, la VMU distingue panic de canary (slot `CRASH
canary_panic` con la línea `CANARY DEAD` y su puntero) de cuelgue
sin corrupción canariada (solo STATUS, último = fase del freeze).
Ojo: con el default actual (`yes` en el example) *todos* los builds
de este worktree enlazan la librería debug — incluidos los del
mirror — hasta revertirlo a `no`. Sin commitear.

## 37. Addendum 27: LAB mínimo KOS+ramcast+SD (sdlab) para aislar la capa de almacenamiento

Propuesta del usuario (2026-12-13): sospecha de que al libramcast/KOS
le dejamos poco espacio y la SD no puede ni iniciar/opens. Creado
`stuff/experiments/sdlab/`: programa KOS mínimo (minifont en pantalla)
que replica el carve de Makroncast (pool 16 MiB, heap 2,5 MiB,
StaticPool 512 KiB, HunkPool resto, stack_margin idéntico), imprime
el headroom sbrk antes/después, sondea `/sd` pre-montaje, repite la
secuencia exacta de `Metrics_WriteTextToSD` (sd_init_ex SCI/SCIF +
fs_fat_mount) con códigos de retorno por paso, prueba directorios
anidados (`quake2/baseq2/pics` y layout en raíz), lee por streaming
con FNV-1a `conchars.pcx` y `train.mcbsp` en ambos layouts (valores
esperados host: conchars 29768/`6c90a255`, train 2936560/`2209b6ff`),
y escribe+verifica un patrón de 8192 B con sync. Compila en el
contenedor KOSAIO (`make` → `sdlab.bin` 224500 B, enlazado con
`-lramcast_dc -lkosfat` y grupo kallisti/libc como el juego).
Pendiente: correrlo en HW desde la SD y cruzar la pantalla con los
valores esperados del README del lab.

## 38. Addendum 28: variante sdlab_big (pool 4 MiB, KOS con >10 MiB de headroom)

A petición del usuario: compilada la variante con espacio de sobra
para KOS (`make big` → `sdlab_big.bin`, pool ramcast 4 MiB / heap
1 MiB en vez de 16 MiB / 2,5 MiB, resto de la sonda idéntica) para
completar ya el test A/B del LAB: si `sdlab_big` monta/lee/escribe
bien y el réplica fiel falla, la inanición de heap de KOS bajo el
carve-out de Makroncast (~80 KiB de headroom medido) es la causa y
el arreglo pasa por reservarle margen al volver de la sesión de
diagnóstico; si ambos fallan igual, el headroom queda exonerado y
la caza vuelve al allocator/parseo (§29–§35). Binario en
`stuff/experiments/sdlab/sdlab_big.bin` (mismo tamaño que el réplica;
el pool es parámetro runtime). Sin commitear.

## 39. Addendum 29: el LAB replica el fallo de mount (no es headroom) — v2 con reintentos

Resultados HW del LAB (ambas variantes):
- Réplica (16 MiB): headroom tras ramcast 80 KiB (= juego); pre-mount
  FAIL; SCI -1, SCIF 0, blockdev 0, fat_init 0, **fs_fat_mount -1**;
  todo lo demás en cascada FAIL.
- Big (4 MiB): headroom 11880 KiB; **mismo fs_fat_mount -1** y misma
  cascada. ⇒ **El headroom de KOS queda exonerado**: el mount falla
  igual con 80 KiB que con 11,8 MiB libres. Tampoco es la flavor de
  libkosfat (hay una sola en el contenedor, la misma del juego).
  
Quedan timing tras `sd_init_ex` (tarjeta aún ocupada al leer el boot
sector si se monta ~100 ms después del init; en el juego el mount de
los dumps ocurre minutos tarde y funciona) y mount fantasma de
DreamShell en `/sd` (opendir previo falla pero el mount puede
conflictuar). LAB v2: secuencia de mount con reintentos (5×500 ms) y,
si persiste, `fs_fat_unmount("/sd")` + reintentos — el rc por intento
en pantalla discrimina settle vs mount fantasma. El fix en
`Sys_DCMountSD` (boot suelto) seguirá el veredicto: sleep/reintentos
o umount previo. Pendiente: correr el LAB v2 en HW.

## 40. Addendum 30: LAB v2 legible en CRT (interlineado 15 px)

El usuario no podía leer la pantalla del LAB en la TV (12 px/línea
con minifont). Ajuste de legibilidad: interlineado 12→15 px desde
y=6 (32 líneas en 480p), listado de entradas por directorio reducido
a un conteo `entries=N` por directorio OK (el nombre individual no
aportaba al diagnóstico y ocupaba la pantalla). Sin cambios de
lógica de prueba. Binarios reconstruidos (`sdlab.bin`/`sdlab_big.bin`).

## 40. Addendum 30: LAB v3 — fallback de mount READONLY (volumen dirty / write-protect)

El header de fs_fat de KOS (`addons/include/fat/fs_fat.h`) documenta
que volúmenes no desmontados limpiamente o sin soporte de escritura
**falla el mount RW (rc=-1) pero monta RO**. Eso encaja con el patrón
del LAB: init/blockdev OK, mount RW -1 siempre, también con 11880 KiB
de headroom (headroom exonerado por el A/B). El LAB lleva ahora tres
hipótesis en una sola corrida secuencial: reintentos con sleep
(settle tras init), `fs_fat_unmount` + reintentos (mount fantasma de
DreamShell) y mount READONLY como último recurso (dirty/WP), tras el
cual dirs/reads deben funcionar y el write-test fallar por diseño.
Si RO monta y lee bien, el arreglo en el juego es el mismo fallback
en `Sys_DCMountSD` del probe de basedir (boot suelto legible aunque
la SD esté dirty/bloqueada). Binarios reconstruidos (232792 B,
ambas variantes). Sin commitear.

## 41. Addendum 31: teoría del mount fantasma de DreamShell (ocupación a nivel VFS, no de dispositivo)

Aportación del usuario: DreamShell emula el GD-ROM desde la SD para
ejecutar aplicaciones; si su executor mantiene la SD ocupada, la app
no podría montarla. Matiz con la evidencia del LAB: `sd_init_ex`
(SCIF) y `sd_blockdev_for_device` devuelven OK en ambas variantes —
el dispositivo de bloques **sí** es accesible para la app; lo que
falla es `fs_fat_mount("/sd")` (rc=-1) tras un `opendir("/sd")`
también fallido. Eso apunta a ocupación en la capa VFS (un nodo de
montaje `/sd` registrado por DreamShell y abandonado al lanzar el
binario suelto: mount presente-pero-muerto ⇒ opendir falla y el
remount kernel choca), no a exclusividad de dispositivo. En boot por
CDI el escenario es distinto (la emulación GD-ROM de DreamShell sigue
activa y el mount de los dumps funciona), lo que explica que el CDI
siempre haya funcionado y el boot suelto no. Discriminador directo:
la rama `fs_fat_unmount` + remount del LAB v3 (§40) — si tras
desmontar el fantasma el mount entra, la teoría queda confirmada y
el fix en `Sys_DCMountSD` es desmontar `/sd` (ignorando error) antes
de montar cuando los probes iniciales fallan. Si ni eso monta,
quedan settle/dirty (§40) como explicaciones.

## 41. Addendum 31: LAB v3 todo-fail — settle corto y mount fantasma fuera; queda timing largo vs estado del adaptador

El usuario corrió el LAB **v3** (reintentos 5×500 ms + `fs_fat_unmount`
+ reintentos + fallback READONLY) en ambas variantes: **todos los
mounts en -1**, dirs/read/write en cascada FAIL, igual que en v1/v2.
Con headroom sobrado (v1-big y v2) y sin mount posible por ninguna
vía, quedan dos explicaciones principales: (a) la tarjeta/adaptador
SCIF necesita mucho más tiempo tras `sd_init_ex` para responder al
boot sector (en el juego, el mount de los dumps funciona minutos
después del boot — mismo código, mismo hardware); (b) el driver de
DreamShell mantiene el dispositivo en un estado que el driver del
kernel no puede reclamar hasta que DreamShell libera del todo, con
independencia del tiempo. Discriminadores pendientes, sin recompilar:
transcribir los `rc` exactos de la secuencia v3 (el de
`fs_fat_unmount` separa "no había nada que desmontar" de "había
fantasma y aun así no monta"), y en el juego por CDI: `frzreport_save`
nada más arrancar vs tras minutos — si el temprano dice
`SD unavailable` y el tardío escribe OK, la ventana de settle queda
acotada entre ambos tiempos y el fix es reintentos largos en
`Sys_DCMountSD`. Si hiciera falta, LAB v4 con reintentos hasta ~30 s.

## 42. Addendum 32: LAB v4 — mount antes/después del carve + sonda LBA0

El LAB v3 dejó el mount en -1 sin discriminar settle vs fantasma vs
cache-OOM. v4 (binarios reconstruidos, misma sonda) reestructura en
una sola corrida: (1) secuencia completa de mount **antes** del
carve ramcast (headroom ~16 MiB) con sonda cruda de LBA0 por blockdev
por delante de cada intento (`rc` de lectura, firma 55AA, bytes/sector,
sectores/cluster → tamaño de caché FAT que el mount va a reservar);
(2) desmontaje; (3) carve réplica de Makroncast; (4) misma secuencia
después (headroom ~80 KiB). Espejo de resultados:
pre OK / post FAIL ⇒ inanición por las allocs de caché del mount en
el headroom reducido ✓fixable devolviendo margen; ambos FAIL en
LBA0 ⇒ estado de tarjeta/driver tras init (settle largo o claim de
DreamShell); LBA0 OK + mount -1 en ambos ⇒ validación BPB o nmmgr.
Pendiente: correr en HW y transcribir líneas `pre/post`.

## 43. Addendum 33: LAB legible en CRT (safe-area de texto)

El usuario no podía leer la pantalla del LAB en la TV (overscan):
margen izquierdo 16→48 px, primera línea y=6→24, corte inferior
474→456 (interlineado 15 px intacto, ~29 líneas visibles). Sin
cambios de lógica. Binarios reconstruidos.

## 42. Addendum 32: LAB v4 monta en ambas fases pero no abre nada anidado — v5 separa raíz/LFN

Resultados HW del LAB v4 (transcripción del usuario): mount OK en
fase pre (headroom 15996) y en fase post (headroom 80 — el mount en
sí funciona con el carve replicado), LBA0 rc=0 con firma, pero
**todos los opendir/read/write anidados en FAIL**. El mount deja de
ser el problema; el fallo está en el *uso* del filesystem montado
(traversal LFN anidado sobre esta SD/adaptador SCIF en el driver del
kernel, mientras que el mount de los dumps en el juego —ficheros en
raíz— sí funcionaba). LAB v5 (reconstruido): probes ordenados
raíz→anidados con `errno` impreso, lectura de cabecera del propio
CDI en raíz, y sonda 8.3 en mayúsculas (`/sd/QUAKE2/BASEQ2/PICS/
CONCHARS.PCX`) para separar fallo de traversal de fallo de lookup
LFN. Pendiente: correr v5 en HW con ambos layouts presentes.

## 43. Addendum 33: el LAB vuelca su log a VMU (sin transcripción de foto)

A petición del usuario (la pantalla de CRT se lee mal), el LAB acumula
cada línea de pantalla en un buffer estático de 16 KiB y lo vuelca a
la VMU (slots `SDLBnn`, mismo paquete VMS de 128 B + CRC que los
freeze reports) tras la fase de mount y al acabar. Así el volcado
`vmu001.vmd` contiene el texto exacto del LAB (rcs, errno, hashes)
sin depender de fotos ni de serie. Sin cambios en el resto de la
sonda. Binarios reconstruidos (`sdlab.bin`/`sdlab_big.bin`). Sin
commitear.

## 44. Addendum 34: el LAB v4 nunca montó (bug de condición) — v5 con sonda de partición + bucle corregido

Los volcados SDLB00/SDLB01 del usuario revelaron un bug del propio
LAB v4: el bucle de mount usaba `rc` (ya 0 tras `fs_fat_init`) como
condición, así que **el mount no se intentó nunca** y el helper
devolvía 0 (falso MOUNTED); el `unmount rc=-1` posterior es
consistente (no había nada montado). Corregido en v5 con variable de
mount separada (`mrc`) y sonda adicional del boot sector de la
partición (LBA0 es el MBR en esta tarjeta: `bps/spc=0` ahí es
esperado; el BPB válido está en el offset de la partición P0, que es
lo que el mount lee de verdad). Los resultados v1–v3 (mount -1 real
con reintentos/umount/RO) siguen siendo válidos. Pendiente: correr
el LAB v5 en HW — las líneas `P0boot` (rc/sig/bps/spc/cache~) separan
lectura de sector vs parseo BPB vs mount-point ocupado antes de
volver a tocar el probe del engine.

## 45. Addendum 35: cómo copia el VMU Manager de DreamShell (y por qué no es comparable)

Revisado en `reference/DreamShell` (a petición del usuario):
`applications/vmu_manager/modules/module.c:copy_save()` copia con
`fs_open/fs_read/fs_write` planos entre `/vmu` (flag `O_META`) y la
ruta destino — **sin montar nada en el momento de copiar**: habla
con el `/sd` que DreamShell montó al arrancar su shell
(`InitSDCard()` → `fs_fat_mount_sd()` en `src/main.c:207`, solo en
HW real), minutos antes de que el usuario pulse copiar, con la
tarjeta ya asentada. Al lanzar apps por los caminos
games_menu/gdplay/isoldr, DreamShell hace `ShutdownDS(true)` →
`ShutdownFS()` (`fs_fat_shutdown()`) antes de saltar al binario;
el LAB y el boot suelto parten por tanto de FS apagado y deben
montar en frío a los ~100 ms del arranque de la app — escenario que
el VMU Manager nunca ejercita. La implementación de
`fs_fat_mount_sd` en sí no es legible en este clon (`lib/fatfs/` es
un submódulo sin inicializar); sí consta que es la fork de SWAT
sobre libkosfat, no necesariamente idéntica a la de addons que
enlacemos nosotros (aunque en el contenedor solo existe una
`libkosfat.a`, la de addons, y es la que usa el juego).

## 46. Addendum 35: LAB v5 corrido en HW sin escrituras VMU/SD — flushes preventivos

El usuario corrió el LAB anterior: "hubo algo" en pantalla pero
**nada llegó ni a la VMU ni a la SD** (ni slots SDLB ni sdtest.bin).
Sin la transcripción de las últimas líneas no se puede separar:
VMU ausente en A1 (flush imposible, se vería `no VMU in A1`),
cuelgue antes del primer flush (mount post-carve), o fallo del
propio `vmufs_write` (se vería `vmu log ... rc=-1`). Mejora aplicada
sin esperar a esa confirmación: flushes adicionales **antes** del
mount post-carve y **antes** del write-test, de modo que un cuelgue
en cualquiera de los dos deja el log hasta ese punto en la VMU.
Binarios reconstruidos. Pendiente del usuario: foto/transcripción de
las últimas líneas en pantalla + si hay VMU física en el slot A1.

## 44. Addendum 34: LAB v6 — el cuelgue va tras el primer contacto SD post-carve

El usuario corrió el LAB (v5) y la pantalla se quedó en
`headroom after ramcast 80 KiB`: la siguiente llamada al dispositivo
(cuelgue en `lab_vmu_flush` recién añadido, en `sd_init_ex` post o en
el primer mount) nunca volvió. Hipótesis de trabajo nueva, que
explica el patrón completo (mount -1 en el LAB con y sin headroom,
mount OK minutos después en el juego): el mount de libkosfat reserva
**8 bloques de caché de un cluster cada uno** (`FAT_CACHE_BLOCKS`,
fatfs.c) desde el heap de KOS — en una FAT32 de 32 GB son ~256 KiB.
En el LAB (sin `--wrap`) los mallocs van al heap de KOS: tras el
carve quedan 80 KiB ⇒ el mount falla por OOM en la fase post; en el
juego los mallocs van por el wrap a la zone (2,5 MiB) ⇒ el mount de
los dumps entra. Que el `big` también fallara en v1 apunta al estado
heredado de la tarjeta tras los intentos del réplica en la misma
sesión de power. LAB v6: fase post **sin re-inicializar** la tarjeta
(`sd_init_ex` se salta si ya se inicializó en pre) y marcadores de
pantalla antes de cada llamada arriesgada (flush/mounting), para que
la última línea visible nombre la llamada que cuelga. Pendiente:
correr v6 en HW (réplica basta) y transcribir desde
`post: flushing log...`.

## 47. Addendum 36: causa raíz del mount -1 en frío — blockdev sin offset de partición

Resultado HW del LAB v6 (transcripción del usuario): fase pre con
intentos reales de mount, todos a -1 (`pre result FAILED`), y
congelamiento en `post: flushing log...` (primera llamada Maple
tras el carve; el flush v6 no dejó nada en VMU). Revisando el
fuente de KallistiOS (`kernel/arch/dreamcast/hardware/sd.c`):
`sd_blockdev_for_device()` fija `start_block=0` (dispositivo
completo), mientras que `sd_blockdev_for_partition(n,…)` fija el
LBA de la partición. libkosfat lee el boot sector en el bloque 0
del blockdev (`bpb.c:fat_read_raw_boot`): con el blockdev de
dispositivo sobre una tarjeta particionada lee **el MBR** como si
fuera el BPB (`bps=0`, justo lo que medía la sonda LBA0 del LAB) y
`fat_read_boot` lo rechaza (`sb->bytes_per_sector != 1<<l_block_size`
→ -EINVAL → mount -1). Todos los ejemplos de KOS usan la variante
de partición. El LAB v1–v6 y **el juego** (`Sys_DCMountSD` en
`sys_dc.c` y `Metrics_WriteTextToSD` en `cl_metrics.c`) usaban la
variante de dispositivo: eso explica el mount -1 con y sin
headroom y el fallo de boot suelto desde SD (`conchars`), sin que
el carve de ramcast tenga culpa en el mount. Correcciones
aplicadas: LAB v7 (blockdev de partición P0 con fallback a
dispositivo para tarjetas sin particionar, sonda `boot0` a través
del blockdev de partición, flush a VMU **antes** del carve y
marcadores dentro del flush —enum/readdir/write— con payload por
snapshot) y el juego en ambos sitios (misma secuencia con
fallback). Builds OK: LAB limpio, `./mkdc dc` debug+release y
`./mkdc lint`. Pendiente en HW: LAB v7 debe dar `pre MOUNTED` con
lecturas/escritura OK; la fase post del LAB puede seguir fallando
por la caché del mount (~256 KiB desde el heap de KOS sin wrap,
80 KiB tras el carve — en el juego el wrap la manda a la zone) y
el cuelgue del flush post-carve de v6 queda aislado por los
marcadores. Después: retest del boot suelto con CDI del juego
arreglado.

## 48. Addendum 37: LAB v7 en HW — partición confirmada (pre MOUNTED); post cuelga tras escribir SDLB01

Reportes rescatados por el usuario en `stuff/experiments/sdlab/`
(SDLB00.vms 512 B, SDLB01.vms 1024 B, copiados desde la SD; el
primer intento falló por suciedad en el láser del lector DC, ya
limpio). Contenido: fase pre **MOUNTED al primer intento**
(`blockdev part0 rc=0 type=0c` = FAT32, `boot0 bps=512 spc=32
cache~128K`, mount try0 rc=0), `pre unmount rc=0`, y el flush
pre-carve completó entero (`enum/readdir/write SDLB00 rc=0`).
SDLB01 (payload hasta `post: flushing log...`, 606 B) prueba que
el flush **post-carve también llegó a escribir** el fichero en la
VMU: el cuelgue de v6/v7 está en `vmufs_write` tras comitear o,
más probablemente, en los intentos de mount post-carve del LAB —
la caché de libkosfat (8 clusters × 16 KiB = 128 KiB) no cabe en
los 80 KiB de heap KOS que deja el carve sin `--wrap`, y la ruta
de fallo de `fat_fs_init` libera punteros `bcache[j]->data` no
inicializados (fatfs.c `out_bcache`) → corrupción del heap del
LAB. En el juego esos `memalign` van por el wrap a la zone
(2,5 MiB), así que no aplica. Queda exonerado el headroom para el
mount del juego; la corrección de partición queda confirmada en
HW. Pendiente: última línea en pantalla del v7 (discriminador
final del cuelgue post) y retest del boot suelto desde SD con el
CDI del juego corregido (binarios ya compilados).

## 49. Addendum 38: juego con pantalla negra tras el fix de partición — LAB v8 lee en pre

El usuario probó Makroncast corregido en HW: **pantalla negra**
(distinta de la roja de fatal error, donde se queda), el CD del
bootloader sigue trabajando sin hacer nada más y el LED del
adaptador SD nunca se enciende. Hipótesis principal: regresión
por la propia corrección — antes el mount fallaba y el juego
caía a `/cd` (menú OK); ahora el mount entra, `basedir` pasa a
`/sd/quake2` y el juego se cuelga leyendo de la SD vía libkosfat,
camino que el LAB nunca verificó (v7 montaba en pre y desmontaba
sin leer; las lecturas solo corrían tras el carve, donde el LAB
cuelga por su artefacto de heap sin wrap). LAB v8: lecturas y
write-test en la fase **pre** (tras el mount, antes del unmount),
con marcadores por operación. Pendiente del usuario: confirmar
método de arranque (CDI nuevo vs .bin suelto desde DreamShell) y,
si puede, A/B con el CDI anterior a 17:03 (b110eca5) — si el viejo
llega al menú y el nuevo no, la cadena mount→basedir→lectura SD
queda confirmada como origen.

## 50. Addendum 39: bin suelto corregido cuelga antes del primer acceso SD — sospecha dbgio/SCIF

El usuario arrancó el bin recompilado suelto desde DreamShell
(no CDI; md5 en la SD `d49b972e…` = debug corregido verificado en
host; el `release.bin` de la SD es viejo, 15:04, no usar):
pantalla negra permanente, CD del bootloader girando sin
actividad y LED de la SD únicamente durante la carga del `.bin`
por DreamShell — el juego se cuelga **antes de su primer acceso
a la SD**, a diferencia del bin anterior que llegaba a la pantalla
roja de `conchars`. Diferencia de contexto LAB↔juego no cubierta
por v8: el juego con `WITH_SERIAL=yes` (defecto actual de
`config.mk.example`) selecciona dbgio `"scif"` y escribe por UART
antes de `sd_init_ex` (`main_dc.c:151-165`); el propio comentario
ahí avisa de que en adaptadores SD por SCIF eso destruye la
comunicación con la tarjeta. El LAB nunca tocaba dbgio. LAB v9
(documentado como variante `serial`): replica ese prefijo
(`dbgio_dev_select("scif")` + líneas `write(1,…)` estilo
`early_puts`) antes de montar, con marcador previo a cada
`sd_init_ex`. A/B en HW: v8 (sin serie) vs v9-serial — si v8
monta/lee/escribe y v9 cuelga o falla en el init, la causa es el
prefijo serie y el arreglo en el juego es bootear SD sin
`WITH_SERIAL` (sin captura serie en ese HW, además). Binarios
`sdlab.bin` y `sdlab_serial.bin` reconstruidos. Pendiente: correr
ambos en HW y rescatar SDLB + comprobar `sdtest.bin` en la SD.

## 51. Addendum 40: LAB v8 y v9-serial en HW — SD lee/escribe perfecto en ambos; serie exonerada

Dump completo de VMU (`sdlab/vmu001.vmd`) y los dos ficheros de
test rescatados por el usuario. Slots SDLB00/01 = restos del v7.
SDLB02/03 = corrida v8 (sin serie): pre MOUNTED, dirs anidados
OK, `conchars.pcx size=29768 fnv=6c90a255` (idéntico al host),
`train.mcbsp size=2936560`, write+verify OK; el flush post-carve
escribió SDLB03 y ahí se cuelga igual que en v6/v7 (artefacto del
LAB sin wrap, pendiente última línea en pantalla). SDLB04/05 =
corrida v9-serial (prefijo dbgio SCIF estilo juego): **resultados
idénticos en todo** — el prefijo serie NO rompe el mount ni las
lecturas/escritura en el LAB. `SDTEST.BIN` y `SDTEST.BIN_SERIAL`
(renombrado por el usuario entre corridas) coinciden byte a byte
con el patrón en el host: la escritura a SD funciona y persiste.
Conclusiones: (1) el arreglo de partición queda verificado en HW
de extremo a extremo en KOS plano; (2) la hipótesis dbgio/SCIF
para la pantalla negra del juego queda muy debilitada; (3) las
diferencias LAB↔juego que quedan: mount **tras** el carve (el
LAB solo lo hace en pre; su post cuelga por heap sin wrap),
malloc/memalign con wrap a ramcast, hilo de juego de 32 KiB y
build debug con canary. El bin de la SD que dio pantalla negra es
el debug corregido (`d49b972e…`, con canary enlazado); el
`release.bin` de la SD era viejo (15:04) — release corregido
reconstruido (`e17b39be…`) para A/B debug↔release en el juego.
Pendiente: última línea en pantalla de v8/v9 en la fase post, y
corre en el juego con el release corregido.

## 52. Addendum 41: LAB v10 — escrituras a SD con slot automático (.bin y .log)

A petición del usuario (tenía que renombrar `sdtest.bin` a mano
entre corridas para no sobrescribir): el test de escritura del LAB
ya no usa ruta fija. `find_sd_slot()` escanea `/sd/quake2/
<prefix>NN<ext>` (mismo patrón que `Metrics_WriteTextToSD`) y cada
corrida deja ficheros nuevos: el patrón de 8192 B va a
`sdtestNN.bin` y, nuevo, el log de pantalla acumulado se escribe
como texto a `sdlabNN.log` con verificación de lectura byte a
byte (`writelog … OK (verify NB)`). Ambas escrituras corren en la
fase pre y en la post. Binarios reconstruidos (`sdlab.bin` v10,
`sdlab_serial.bin` v10-serial). En la SD ya existen de corridas
anteriores `sdtest.bin`/`sdtest.bin_serial` renombrados a mano —
el escaneo de slots solo evita ficheros exactos `sdtestNN.bin`,
así que los nuevos empiezan en `00` sin conflicto.

## 53. Addendum 42: release también en negro — el A/B era inválido (ambos con canary); build sin canary/serie

El usuario probó el bin suelto **release** corregido: pantalla
negra igual que el debug. Los logs LAB v10 copiados a `sdlab/`
prueban que ambas corridas (normal y serial) completaron la fase
pre: `SDLAB00/01.LOG` son el snapshot en la entrada de
`test_write_log` (cortan en `pre-read: write test...` por diseño)
y `SDTEST00/01.BIN` posteriores coinciden con el patrón en el
host — escritura de log y de binario OK en SD en ambos casos.
Corrección al A/B anterior: `strings` sobre los ELF debug y
release de las 18:15 muestra `canary_panic` en ambos, y es que
con `WITH_RAMCAST_DEBUG := yes` (defecto del ejemplo, sin
`config.mk` local) la librería canary se enlaza en las dos
variantes — el release en negro no exoneraba al canary. Nuevo
build de prueba: `config.mk` local (gitignored) con
`WITH_RAMCAST_DEBUG := no` y `WITH_SERIAL := no`, release
reconstruido (md5 `1a2a4ec8…`, 1202812 B, copia en
`build/makroncast_dc_pvr_aica_release_nocanary_noserial.bin`):
`nm` muestra `_ramcast_debug_canary_*` como `W` (stubs, sin
librería) y la cadena serie de arranque desaparece. Si este bin
arranca suelto, el culpable está entre canary y serie (a bisectar
después o aceptar la configuración SD sin ambos); si sigue en
negro, quedan como sospechosos el mount tras el carve con wrap y
el hilo de juego.

## 54. Addendum 43: la fase post no es imposible — variante postfit del LAB

Aclarada la duda del usuario: la fase post-carve del LAB no es
imposible en sí; lo imposible es la réplica exacta sin wrap (80 KiB
de heap KOS < 128 KiB de caché de mount, y la ruta de fallo de
`fat_fs_init` libera punteros sin inicializar y corrompe el heap).
En el juego, el wrap manda los `memalign` de la caché a la zone.
Variante nueva `postfit` (`make postfit` → `sdlab_postfit.bin`):
pool réplica recortado 512 KiB (`SDLAD_CARVE_TRIM_KB=512`) para que
queden ~592 KiB de headroom KOS tras el carve — suficiente para la
caché — y la lógica post completa (mount sin re-init, dirs,
lecturas FNV, writelog/sdtest con slot) pueda verificarse de
extremo a extremo. Es la única desviación frente a la réplica y
simula el espacio que en el juego aporta el wrap. Si postfit
completa en verde, la lógica post queda exonerada y el cuelgue del
juego se concentra en lo que el LAB sigue sin replicar: wrap real
de malloc/memalign a islands, hilo de juego y canary (este último
ya en prueba A/B con el bin nocanary/noserial).

## 55. Addendum 44: logs postfit copiados — evidencia ambigua, falta la fase post

Lo presente en `sdlab/` y en la SD es solo `SDLAB00.LOG` (693 B,
snapshot pre en `pre-read: write test...`, texto idéntico entre la
corrida plain v10 y una hipotética postfit porque la línea
`variant … trim=` se imprime tras el snapshot) y `SDTEST00.BIN`;
los `SDLAB01.LOG`/`SDTEST01.BIN` de la corrida serial ya no están
en ninguno de los dos sitios y no hay ningún `sdlab02+`/`sdtest02+`
(post) en la SD. Sin la línea de pantalla final ni dump de VMU de
la corrida postfit no se puede afirmar si completó la fase post o
colgó como el resto. En la SD sí está ya el release
nocanary/noserial (1202812 B, md5 del build `1a2a4ec8…`) bajo el
nombre `makroncast_dc_pvr_aica_release.bin`. Pendiente: última
línea en pantalla del postfit, dump VMU (los slots SDLB de la
corrida llevan la línea `variant … trim=512` y el progreso post),
y resultado del bin de juego nocanary/noserial.

## 56. Addendum 45: aclaración del usuario — los logs presentes SÍ son del postfit (pre OK, sin salida post)

El usuario confirma que eliminó los logs antiguos antes de la
corrida postfit: `SDLAB00.LOG` (693 B) y `SDTEST00.BIN` en `sdlab/`
y en la SD son las salidas frescas de esa corrida — la fase pre
del postfit escribió log y patrón correctamente (patrón verificado
en host). No existe ningún `sdlab01.log`/`sdtest01.bin` de la fase
post, así que el postfit **no llegó a sus escrituras post**: el
cuelgue sigue entre el flush post-carve y las lecturas/escrituras
post, pese a los ~592 KiB de headroom (la hipótesis de solo-caché
queda insuficiente: puede ser el segundo `fs_fat_init`/mount tras
unmount, el flush Maple post-carve, o la lectura boot0 con el
blockdev antiguo). Siguen faltando los dos discriminadores ya
pedidos: última línea en pantalla del postfit (los marcadores
`post init…`/`boot0`/`fat_init`/`mounting…` lo nombran) y el dump
de VMU de esa corrida (slots SDLB con `trim=512` y el progreso
hasta el cuelgue).

## 57. Addendum 46: causa raíz del cuelgue post (LAB y juego) — vida del blockdev; LAB v11 detallado

El usuario confirmó que el bin del juego sin canary ni serie
también da pantalla negra (ambos exonerados en conjunto) y propuso
seguir solo con el LAB hasta conseguir logs SD fiables en la fase
post, y luego atacar train/power2. Causa encontrada en fuentes de
KOS/libkosfat (sin necesidad de más corridas para identificarla):
(a) `fat_fs_shutdown` llama `bd->shutdown(bd)` = `sdb_shutdown` =
`free(dev_data)` — todo `fs_fat_unmount` y todo mount fallido
libera el `dev_data` del blockdev; (b) `fat_fs_init_ex` guarda
`rv->dev = bd` (puntero, sin copia). En el LAB, el atajo v6
`sd_inited_once` saltaba también la creación del blockdev en post
y reutilizaba el `bd` de pre con `dev_data` liberado (el carve de
16 MiB reutiliza el chunk → `start_block` basura → lectura a un
LBA inexistente → cuelgue en `boot0`). En el juego, `bd` era local
de pila en `Sys_DCMountSD` y en `Metrics_WriteTextToSD`: al
retornar, el fs montado apunta a un frame muerto que la siguiente
llamada a esa profundidad de pila sobrescribe (`Sys_DCProbeSDBase`
tras el mount en el propio boot) — pantalla negra antes del
primer acceso SD útil, con el LED apagado tras la carga por
DreamShell. Correcciones: LAB v11 recrea el blockdev fresco en
cada fase y antes de cada reintento tras un fallo
(`sd_fresh_blockdev`, solo se salta `sd_init_ex`), con marcadores
previos a cada llamada arriesgada y headrooms en el log (a
petición del usuario, log lo más detallado posible); juego: `bd`
`static` en ambos sitios de mount y en métricas se adopta el
mount ya hecho por `Sys_DCMountSD` (stat de `/sd`) en vez de
remontar. Builds OK (LAB plain/serial/postfit; juego debug+
release con el `config.mk` local sin canary/serie; lint OK).
Pendiente HW: LAB v11 postfit debe completar la fase post
(mount fresco + lecturas + writelog/sdtest post en slots nuevos);
con eso, portar la confianza al juego (bin suelto) y retestar el
boot SD; después, train/power2.

## 58. Addendum 47: LAB v11 postfit en HW — FASE POST COMPLETA (mount+read+write tras carve)

Los 4 ficheros rescatados (`SDLAB00.LOG` snapshot pre,
`SDLAB01.LOG` snapshot post de 2742 B, `SDTEST00/01.BIN` ambos
MATCH en host) cierran la fase post del LAB: con blockdev fresco,
`post mount try0 rc=0` tras el carve, dirs anidados OK,
`conchars.pcx fnv=6c90a255`, `train.mcbsp` **completo**
`fnv=2209b6ff` (el esperado del host), alias 8.3 OK, y escrituras
post verificadas (`sdlab01.log` es este mismo fichero;
`sdtest01.bin` coincide en host). Los FAIL errno=2 son las rutas
ausentes esperadas (`/sd/baseq2`, el CDI en raíz). Corrección a
§54: el trim de 512 KiB no tuvo efecto — el log imprime
`headroom after ramcast 80 KiB` y `pool audited 15687 KiB`
idénticos a la réplica, porque `dc_mem_reserve` calcula el pool
desde `_arch_mem_top - stack_margin` ignorando el `pool_size`
pedido; el mount post entró porque la caché de 128 KiB se sirve
de la arena de heap ya liberada por el unmount de pre, no de
headroom nuevo. La causa del cuelgue post era únicamente el
`dev_data` liberado reutilizado (vida del blockdev). Objetivo del
LAB cumplido: logs listos en SD (`sdlabNN.log`) tras carve, listos
para portar la confianza al juego. Siguiente paso: bin del juego
con `bd` static (ya compilado en el mirror) arrancado suelto desde
SD — debe detectar `/sd/quake2`, llegar al menú y poder escribir
dumps SD vía `Metrics_WriteTextToSD` (que ahora adopta el mount
existente). Después se retoma el problema principal train/power2.

## 59. Addendum 48: juego suelto desde SD arranca (menú/demo); cinemática en negro = ruta /cd hardcodeada en roq_dc

El usuario probó el juego suelto desde SD con partición + bd
static: arranca y llega a la demo (antes pantalla roja de
`conchars`) — validación en juego de todo lo anterior. Quedan:
(1) la cinemática intro no renderiza en SD (negro; al
interrumpirla solo suena y se detiene; al completarla pasa a la
demo que sí renderiza) aunque en CDI funciona; (2) train sigue
congelando (problema principal, separado); (3) stutters en demo
probablemente por ancho de banda SD/SCIF frente a CD. Causa de
(1) encontrada en código, no en render: `roq_dc.c:SCR_PlayRoq`
resuelve la ruta del RoQ **hardcodeada a `/cd/...`** porque
dreamroq solo lee ficheros sueltos del disco — en boot suelto el
FS encuentra el vídeo en la SD pero el `fopen` va al CD del
bootloader, falla, y se salta la cinemática en silencio
(`Com_DPrintf`). Corrección: probar primero
`<basedir>/<gamedir>/video/…` (basedir vía cvar; `/sd/quake2` en
suelto, `/cd` en CDI) y mantener los `/cd` como fallback. Builds
OK. Para el test en HW el `ntro.roq` debe existir en
`/sd/quake2/baseq2/video/` (está en el mirror; en el CDI minimal
también). Con la SD ya escribible desde el juego, el plan para
train es el de siempre pero con mejor canal: STATUS/MKSTAT
(`cl_status_vmu`) a VMU/SD al cargar train, y dumps de crash a
`/sd/quake2/*.txt` vía `Metrics_WriteTextToSD` si vuelve el
canary.

## 60. Addendum 49: reportes VMU -> SD (sin stutter de Maple); nota CDI-vs-SD velocidad

Aclaraciones del usuario: ya copió el juego entero a la SD y
arranca suelto sin CDI (correcto; el bin es lo único que se
recompila). Sobre la lentitud de la carpeta suelta frente al CDI
guardado en la misma SD: son dos caminos de driver distintos —
el CDI lo monta DreamShell (isoldr) como GD virtual y sus
lecturas las sirve su propio lector de imagen (ficheros del ISO
colocados contiguos por mkdcdisc, lectura secuencial), mientras
que la carpeta suelta pasa por libkosfat sobre el driver SPI del
SCIF (clusters de 16 KiB, cadenas FAT, coste LFN por apertura, y
fragmentación posible de los ficheros copiados a la FAT). La
lentitud extra en suelto es esperada y no indica bug; mitiga
copiar la carpeta de una vez sobre espacio libre. A petición del
usuario, los reportes diagnósticos dejan de escribir a VMU en
caliente: `Frz_StatusReportEx` (STATUS/MKSTAT de loads y spawns)
ahora escribe solo a SD (`/sd/quake2/<name>NN.txt` vía
`Metrics_WriteTextToSD`), y se elimina la VMU duplicada de
`Frz_SaveVMU_f`/`FrzReport_Flush` (el flush desde el render ya
solo escribe SD). El crash report mantiene SD+VMU: ocurre una
sola vez con el proceso muriendo, sin stutter posible, y la
redundancia cubre el caso de SD no montada. El cvar
`cl_status_vmu` conserva el nombre (menús) pero ahora gatea
reportes a SD. Builds OK (debug+release, lint).

## 61. Addendum 50: train con STATUS+MKSTAT a SD — slot cap a 100 en la entidad 31; MKSTAT pasa a .log append; bench railgun spikes

Logs del usuario en `logs/` (107 ficheros): STATUS00-02 de train
(`load_start`, `collision_done`, `clear_done` — sin `spawn_done`:
el freeze sigue en spawn; zone 2344/2560 KiB ya en `load_start`
por la sesión previa de bench). MKSTAT00-99: la traza por entidad
topó el cap de 100 slots de `Metrics_WriteTextToSD` en **parsing
lump#31** (3 ficheros/entidad), muy antes del ent#63 que la traza
VMU de slot único había señalado — el cambio a fichero-por-llamada
rompió la propiedad útil (último marker siempre) y hay que
corregirlo. Fix: `Metrics_AppendTextToSD` (helper
`Metrics_EnsureSDMounted` compartido; el `bd` pasa a static del
helper) y `Frz_StatusReportEx` con `force_name` (MKSTAT) appende
a un único `/sd/quake2/MKSTAT.log` con sync por línea — secuencia
completa sin tope; STATUS sigue por fichero-slot. Los 4 MKFRZ de
bench_effects (más de los 2 que el usuario esperaba) documentan
el spike de railgun: `PVR_FrameMsMax 249` constante, dos
snapshots con frame de 166/133 ms en el momento del disparo,
partículas activas 1996 y `dl=1` en los cuatro — tarea de
optimización posterior (coste del beam/partículas de railgun a
través del mapa en PVR), anotada y no bloqueante. Builds OK
(DC debug+release, PC release, lint). Binarios mirror:
release `65884a38…`, debug `e1957c77…`. Siguiente corrida train:
borrar `MKSTAT.log` previo en la SD, activar ambos toggles, cargar
train; al congelar, la última línea de MKSTAT.log nombra el paso
exacto — si repite `parsing` en el ent#63, el siguiente instrumento
es breadcrumbs por campo dentro de `ED_ParseEdict`.

## 62. Addendum 51: MKSTAT.log de 0 B en HW — el append no persistió; LAB v12 lo discrimina

Corrida train con el bin append (md5 en SD `65884a38…`
verificado): STATUS00-02 frescos (esta vez `map=?`, carga directa
sin sesión bench previa; zone 2280/2560) y `MKSTAT.LOG` **0 B
también en la SD del host** (no es artefacto de copia: los STATUS
coinciden por md5 entre SD y `logs/`). El fichero se creó (el
`fopen("a")` llegó a crear la entrada) pero ningún append persistió
— ni la primera línea — pese a `fclose` + `fs_fat_sync` por línea,
mientras que los ficheros STATUS por slot (`fopen("w")`) sí
persisten en el mismo load. libkosfat ni siquiera referencia
O_APPEND (fs_fat_open ignora el flag; posición inicial 0), así que
el sospechoso es el camino append en contexto de juego (o el sync
tras append con la caché de clusters en el estado de spawn).
LAB v12: prueba de append aislada (`appendNN.log`: fopen/fwrite/
fclose/sync ×2 con marcador previo a cada sub-paso + readback
esperando `append line1\nappend line2\n`) en pre y en post, dentro
del postfit que ya completa. Si el append del LAB funciona, el
fallo es de contexto de juego y el fallback es MKSTAT en modo "w"
sobrescribiendo un solo fichero (el camino probado por STATUS);
si el append del LAB cuelga o pierde datos, queda confirmado que
libkosfat append no es utilizable en HW y se aplica el fallback.
Pendiente: correr LAB v12 postfit en HW; confirmar además que el
juego se congeló en la carga de train en esta corrida.

## 63. Addendum 52: LAB v12 — libkosfat append pierde datos en silencio (size=0); v13 prueba append manual r+/seek-end

Corrida LAB v12 del usuario (logs en `logs/`): la prueba de
append completó los 11 sub-pasos sin colgarse (fopen/fwrite/
fclose/sync ×2 + readback) pero el readback da `FAIL (size=0)` en
pre, y `APPEND00.LOG`/`APPEND01.LOG` están a 0 B en la SD en
ambas fases — `fopen("a")` en libkosfat crea el fichero y pierde
cada escritura en silencio (coherente con que el fuente ni
referencie O_APPEND). El resto de la corrida v12 siguió verde
(post completo, `train.mcbsp fnv=2209b6ff`, SDTEST01 MATCH).
Conclusión: append nativo inutilizable en HW; no es un problema
de contexto del juego. LAB v13: append emulado a mano sobre el
camino probado — `fopen("r+")` + `fseek(END)` si existe,
`fopen("w+")` si no — con readback de las dos líneas esperado. Si
v13 persiste las dos líneas en pre y post, se porta tal cual a
`Metrics_AppendTextToSD` del juego (MKSTAT.log del train);
fallback si también fallara: overwrite "w" de un solo fichero
(solo último marker, como la VMU antigua).

## 64. Addendum 53: por qué append pierde datos — O_APPEND dentro de O_MODE_MASK (libkosfat), handlers nativos de KOS sí soportan append

Investigando la pregunta del usuario (¿KOS/DreamShell soportan
append o algún r+ propio?) en las fuentes de referencia:
`O_APPEND=0x0008` (newlib `_default_fcntl.h`) cae dentro de
`O_MODE_MASK=0x0f` (KOS `kos/fs.h:225`). Un fd abierto con
`fopen("a")` lleva modo `O_WRONLY|O_APPEND` → enmascarado `0x09`,
y `fs_fat_write` (libkosfat `fs_fat.c:560`) exige
`mode == O_WRONLY(1) || mode == O_RDWR(2)` → EBADF en **cada**
escritura, en silencio si el llamador no comprueba `fwrite`
(nuestro LAB y el juego no lo comprobaban). Además
`fs_fat_open` ni consulta O_APPEND (ptr=0 siempre). Los handlers
nativos de KOS sí lo soportan: `fs_ramdisk.c:349` y
`fs_dcload.c:112` hacen seek-al-final al abrir con O_APPEND. La
fork de DreamShell (`lib/fatfs`, submódulo DC-SWAT/FatFs) no está
inicializada en este clon y no es inspeccionable aquí; consta que
su capa SDL (`SDL_rwops.c:540`) sí pasa `O_WRONLY|O_APPEND`, así
que o la fork corrige la máscara o ese camino también pierde
datos — no verificable localmente. Nosotros enlazamos el
libkosfat de addons (roto para append). El arreglo correcto
upstream sería enmascarar con O_ACCMODE en vez de O_MODE_MASK y
seek-end al abrir con O_APPEND; mientras tanto, la emulación
manual `r+`+`fseek(END)` (LAB v13, modo O_RDWR=2 que sí supera el
chequeo) es el camino correcto sin parchear la librería.

## 65. Addendum 54: LAB v13 — append manual r+/seek-end verificado en HW; portado a Metrics_AppendTextToSD

Corrida LAB v13 del usuario (logs en `logs/`): `APPEND00.LOG` y
`APPEND01.LOG` contienen exactamente `append line1\nappend
line2\n` (26 B) tras dos sesiones de append manual en pre y post,
con readback `append … OK (26 B)` en el snapshot SDLAB01; el
resto de la corrida siguió verde. El append emulado
(`fopen("r+")` + `fseek(END)`, `fopen("w+")` si no existe) queda
verificado en HW en el contexto KOS/libkosfat real. Portado tal
cual a `Metrics_AppendTextToSD` del juego (con chequeo del retorno
de `fwrite`), sustituyendo el `fopen("a")` que perdía todo. Builds
OK (DC debug+release, lint). Siguiente paso: bin del juego nuevo
a la SD (el MKSTAT.LOG de 0 B previo se reutiliza sin problema:
r+ abre y seek-end=0), toggles de status+spawn trace, cargar
train — al congelar, la última línea de `/sd/quake2/MKSTAT.log`
nombra el paso exacto. Si repite el parsing del ent#63, siguiente
instrumento: breadcrumbs por campo dentro de ED_ParseEdict.

## 66. Addendum 55: dumps SD pasan a la HAL IO_* — IO_FWrite nuevo y "a" corregido en fs_dc

A la pregunta del usuario (¿no deberían los reportes usar nuestra
implementación fs_*?): la capa FS del engine es de solo lectura
para assets (search paths/paks) — no sirve para escribir logs en
ruta absoluta; y la HAL IO_* ni siquiera tenía escritura (sin
IO_FWrite, y en DC IO_FOpen devuelve un FILE* falso fd+1
incompatible con fwrite de stdio), por eso los dumps tiraban de
fopen directo. Completada la HAL: IO_FWrite en hal_fs.h +
filesystem.h + fs_pc.c (fwrite) + fs_dc.c (fs_write), y la
traducción de "a" en IO_FOpen de DC ya no pasa O_APPEND al VFS
(bug de máscara de libkosfat): abre O_RDWR|O_CREAT y hace
fs_seek(END) tras abrir — arreglo central para cualquier caller
futuro. Los dumps de cl_metrics (Write slot y Append MKSTAT)
pasan a IO_FOpen/IO_FWrite/IO_FSeek/IO_FClose manteniendo el
append manual r+/seek-end verificado en LAB v13 (mismos flags
O_RDWR probados, ahora vía HAL); mount-adopt y fs_fat_sync siguen
siendo específicos libkosfat en el ensure/dump DC, que es donde
pertenecen. Builds OK (DC debug+release, PC release, lint).

## 67. Addendum 56: ejemplo mínimo para el issue de libkosfat (append-repro)

Para adjuntar al issue upstream, ejemplo independiente del LAB:
`stuff/experiments/append-repro/` (Makefile + main.c, sin ramcast
ni pantalla): monta la SD (partición 0 con fallback), escribe un
control con "w", el caso append con stdio sin buffer y fflush
comprobado, y el workaround manual r+/seek-end; deja el veredicto
en `/sd/append_result.txt` (escrito con "w") además de los logs de
test inspeccionables en el host. Zip listo en
`/tmp/opencode/append-repro.zip`. Esperado con el bug:
write=12, append fwrite=0 size=0, manual size=12 (24 sano).

## 68. Addendum 57: append-repro en HW — fallo reproducido limpio (fwrite=0, size=0; w y manual OK)

El usuario corrió el repro mínimo en HW y copió la salida a
`stuff/experiments/append-repro/`: `append_result.txt` =
`write-mode: fwrite=12 size=12`, `append-mode: fwrite=0 fflush=0
size=0`, `manual r+: fwrite=12 fflush=0 size=12`. Es decir: el
control "w" escribe, append pierde todo (fwrite devuelve 0 con
stdio sin buffer — el EBADF llega directo), y el workaround r+
escribe su línea en el mismo fichero corrupto-por-append
(append_test.log = 12 B solo manual; sano serían 24). Repro
listo para subir al issue upstream con esta salida medida.

## 69. Addendum 58: logs del repro idénticos por diseño — payloads distintos por etapa (v2)

El usuario señaló los propios logs (`write_test.log` y
`append_test.log` adjuntos): ambos contienen la misma línea
(`append line\n`, 12 B, mismo md5) — correcto, pero el repro v1
usaba el mismo payload para las tres etapas, así que por contenido
solo no se distingue qué etapa escribió la línea de
append_test.log (la evidencia por etapas está en
append_result.txt: tras append size=0, tras manual size=12; la
única línea es del manual). Defecto de diseño del ejemplo,
corregido en v2: payloads distintos de igual longitud por etapa
(`w-mode-line\n`, `a-mode-line\n`, `r-mode-line\n`), de modo que
con el bug append_test.log contiene solo `r-mode-line` y sano
contendría ambas — evidencia auto-contenida en los logs. Binario
recompilado y zip regenerado. Pendiente: re-correr en HW para
adjuntar esa salida al issue.

## 70. Addendum 59: repro simplificado a un solo data.txt (sin etapa manual ni dos logs)

El usuario señaló la confusión de la v2: dos ficheros de test con
payloads idénticos y la etapa manual escribiendo en el mismo
fichero del append hacían parecer que "el caso malo sí escribió".
Repro v3: un único `/sd/data.txt` — cabecera + línea write-mode
con "w", y la línea append-mode debería añadirla el append; con
el bug falta esa línea (data.txt termina en write-mode) y
`append_result.txt` lo cuantifica (fwrite=0, size sin cambiar).
Sin etapa manual; el programa borra data.txt y los antiguos
write_test.log/append_test.log al arrancar, y se retiraron las
copias de esos dos logs del directorio del experimento en el
repo. Binario recompilado y zip regenerado.

## 71. Addendum 60: train — MKSTAT.log completo hasta parsing lump#57 (ordinal 63 trigger_counter); traza por campo para ese ordinal

Corrida del usuario con toggles activados (logs en `logs/`):
`MKSTAT.LOG` 32077 B con la secuencia completa 0..57 sin huecos
(175 bloques STATUS: 64 parsing, 57 spawning, 54 spawned) y
STATUS00-02 hasta `clear_done` como siempre. La última línea es
`parsing lump#57` sin su `spawning`. Aclaraciones de lectura:
(1) el `lumpidx` del log no es el ordinal de entstring — los
inhibidos por skill hacen `continue` sin incrementarlo (64
markers parsing para 58 valores); el ordinal real del último es
57+6=63, verificado en el host contra `train.bsp`: ordinal 63 =
trigger_counter (model *7, spawnflags 2049, target t433, count
13, targetname goons1, classname trigger_counter), idéntico a la
evidencia VMU histórica. (2) Los `spawned` ausentes de light#55/56
(lumpidx) son correctos: SP_light libera la entidad sin targetname
(G_FreeEdict → inuse=0) y el marker spawned exige inuse.
Conclusión: el freeze está dentro de ED_ParseEdict del
trigger_counter, o en el append del marker spawning siguiente
(ambiguo con la traza actual; 175 appends previos funcionaron).
Instrumento nuevo: traza por campo solo para el ordinal 63
(contador ed_parse_ordinal reseteado en SpawnEntities; markers
field/fielddone por campo en ED_ParseEdict + parsed al retornar,
gateados por cl_spawn_trace, ~13 appends). Si el último es
fielddone de un campo sin el siguiente field, el cuelgue está en
la asignación de ese campo (strings por ED_NewString/TAG_LEVEL);
si aparece parsed sin spawning, está en el marker/bloque skill.
Builds OK (DC debug+release, PC release, lint). Pendiente HW:
bin nuevo, borrar MKSTAT.log previo en la SD, mismos toggles,
cargar train y leer la cola del log.

## 72. Addendum 61: train — traza por campo sitúa el cuelgue en ED_ParseField("count"); sub-traza pf-* para el paso exacto

Corrida con traza por campo (logs en `logs/`, MKSTAT.LOG 33312 B):
la secuencia llega a parsing lump#57 y dentro del ordinal 63
registra field/fielddone de model, spawnflags y target, y se
corta en `field count` sin su fielddone. El cuelgue está en
ED_ParseField("count","13",ent) o en el append del fielddone
inmediato (este último improbable: con trazas off el freeze
histórico también caía en el parse de esta entidad). Datos de
la tabla: "count" es F_INT (entfields.h:48) sobre un `short` del
edict (local.h:1114) — la escritura int pisa short+padding, y el
strtol anterior (spawnflags "2049") funcionó, así que el paso
exacto dentro de ED_ParseField necesita subdivisión: markers
pf-enter/pf-temp(hit/miss)/pf-found(type)/pf-done gateados por
ed_parse_trace_active (solo ordinal 63, ~24 appends extra).
Interpretación de la próxima corrida: pf-enter sin pf-temp =
búsqueda spawntemp; pf-temp sin pf-found = FindSpawnfield;
pf-found sin pf-done = switch/strtol/asignación; pf-done de
count sin fielddone = el append (descartable); parsed presente
sin spawning = fuera del parse. Builds OK (DC x2, PC, lint).

## 73. Addendum 62: corrección de §72 — builds tras mover la declaración de ed_parse_trace_active

El primer build de §72 falló (declaración de
ed_parse_trace_active después de ED_ParseField, que la usa);
movidas ambas statics antes de ED_ParseField, DC debug+release,
PC release y lint pasan. Binarios mirror nuevos: release
`a4a51001…`, debug `e5e399ae…`. La traza pf-* queda lista para
la corrida HW.

## 74. Addendum 63: train — causa raíz: store F_INT desalineado a edict.count (short a 2 mod 4) trap en SH-4

La sub-traza pf-* sitúa el cuelgue tras `pf-found count type0`
sin `pf-done`: dentro del switch F_INT de ED_ParseField. El
strtol queda exonerado (spawnflags "2049" F_INT funcionó en la
misma entidad). Cálculo de layout ILP32 de edict_t hasta count:
todos los paddings dan offsetof(count) ≡ 2 (mod 4) (short tras
el byte sounds en 484). `*(int*)b` emite un store de palabra a
dirección 2-mod-4 → trap de alineamiento SH-4 (handler del kernel
KOS, invisible sin serie, sin crash report) — determinista,
solo HW, primer campo F_INT sobre short desalineado que aparece
en la carga de train (ordinal 63). En PC/x86 el store
desalineado pasa inadvertido, por eso PC/Flycast cargaban.
Otros F_INT sobre short/byte verificados alineados: dmg (476≡0),
sounds (484≡0), mass (380≡0), health (456≡0); spawntemp int
alineados. Fix en ED_ParseField: store byte a byte del int_val
(4 bytes, misma semántica de spill a padding que en x86),
alignment-safe en todo target. La traza pf-* queda gateada por
cl_spawn_trace para la corrida de confirmación y se retirará tras
validar. Builds OK (DC x2, PC, lint). Pendiente HW: con el bin
nuevo, cargar train debe pasar del ordinal 63 (fielddone count,
parsed, spawning trigger_counter#57) y completar la carga.

## 75. Addendum 64: power2 completa con zone a 3 KiB del tope; OOM previo y errores brush_start/POWER2.bsp

Logs de la corrida power2 del usuario (`logs/`, MKSTAT.LOG 711 KiB,
3967 bloques): STATUS load_start(zone 2370/2560) → collision_done
(hunk 1047) → clear_done → **spawn_done (zone 2554)** →
**load_end (zone 2557)**. Power2 completó la carga esta vez; el
MKSTAT termina en `spawning light#1581` (última entidad; sin
spawned por G_FreeEdict de SP_light, correcto). El error previo
`ED_NewString: out of memory (6 bytes)` es el guard nuevo
disparando al tocar el tope de zone (ManagedHeap 2 MiB+512 KiB =
2560 KiB, ram_main.c:123) durante el spawn: esta corrida acabó a
3 KiB del límite, así que con otro estado de sesión (p.ej. train
cargado antes en la misma sesión) el alloc de 6 B ya no cupo.
Riesgo abierto: presión de zone en mapas grandes — discriminar
entre fuga entre cargas vs. sizing justo medido con la secuencia
fresh-boot→power2 (ok, 2554) vs fresh-boot→train→power2 (repro
esperado del OOM) comparando zone en load_start; arreglo
potencial: rebalancear ManagedHeap a costa de Hunk (quedan
~9,6 MiB libres ahí en power2) o cazar la fuga. Errores menores
de esta corrida: (1) `status checkpoint: SD write failed (phase
brush_start)` — faltan los STATUS de brush_start/brush_end sin
consumir slot (clear_done tomó el 02): fallo transitorio de la
escritura de diagnóstico en la ventana de carga del brush, sin
efecto en la carga; causa no acotada (ventana de lecturas mcbsp
en la misma SD), prioridad baja. (2) `Mod_ForName:
maps/POWER2.bsp not found`: el intento con nombre en mayúsculas
probó el fallback .mcbsp vía FS y el .bsp clásico, ambos fallan
contra el LFN en minúsculas en disco (power2.mcbsp); con el
nombre en minúsculas del menú cargó completo (esta misma
traza). Cosmético de entrada de usuario, no del loader.

## 76. Addendum 65: limpieza post-train — fuera traza por entidad/campo, logs solo en fronteras vía metrics

Con train cargando (fix F_INT/alineamiento) y power2 cargando con
zone al límite, se consolida el trabajo del periodo: (1) eliminada
la instrumentación invasiva de spawn (markers parsing/spawning/
spawned por entidad, field/fielddone por campo y pf-* dentro de
ED_ParseField, contadores ed_parse_ordinal y el toggle
cl_spawn_trace del menú dev) — queda el fix permanente de
alineamiento y los guards de OOM/progreso del parser; (2)
`Frz_StatusReportEx`+append eliminados: los logs de juego quedan
centralizados en la capa metrics — crash reports (SD+VMU, una vez
al morir), dumps de stall/save (SD), dumps periódicos de métricas
y checkpoints de frontera de carga (load_start/collision_done/
clear_done/spawn_done/load_end, brush_start/brush_end) vía el
único `Frz_StatusReport` gateado por cl_status_vmu, siempre SD;
(3) cl_unpaused_menus vuelve a default 0 (el TEMP era para la
recolección de datos ya terminada). Cambios commiteados agrupados
por módulo (hal, dc, metrics, client, game, sound, pvr, cin,
config, tools, menus, lab sdlab, docs). `logs/` generado no se
commitea. Pendiente abierto: presión de zone en power2
(2557/2560 en load_end; repro train→power2 en la misma sesión
contra fuga/rebalanceo del carve) y spikes de railgun en bench.

## 77. Addendum 66: railgun — atribución por pase y presupuesto de partículas del trail

Mapas bench: seis independientes (simple=sala vacía, effects=simple+
target_splash, overlap=250 caras, enemies=25 monstruos, items=94
ítems, entities=141). La prueba de railgun se hizo en bench_simple
(MKMETR00). Atribución del disparo: R_DrawParticles 0.6 -> **21 ms**
(max), R_BeginFrame **100.6 ms** (incluye pvr_wait_ready: cola de
TA/autosort del frame anterior, miles de quads TR), frame máx 168 ms.
CL_RailTrail genera ~2 partículas por unidad (bucle 1: len; bucle 2:
len iteraciones avanzando 0.75), así que un disparo de 1000+ unidades
satura MAX_PARTICLES=2048: el beam queda truncado y sin presupuesto
para otros efectos. Fix DC (PC intacto, stride=1 cuando len<=budget):
presupuesto fijo repartido sobre el haz, RAIL_MAX_SPARKS 224 +
RAIL_MAX_CORE 112 (576 partículas, 28% del pool), paso helicoidal
por distancia (i*stride*0.1) para mantener el aspecto. Builds OK.
Pendiente HW: repetir con metrics reset tras la carga + disparos y
comparar max de R_DrawParticles/R_BeginFrame. Si sigue habiendo
pico, bajar presupuesto (96/48) o pasar el haz a ribbon (1 quad por
segmento en vez de partículas).

## 78. Addendum 67: railgun resuelto — presupuesto de trail + quad como strip (medido en HW)

Medición en bench_simple (MKMETR00 con profiling, tras reset, con
disparos): R_DrawParticles max 20.95 -> **4.17 ms**, R_BeginFrame
max 100.60 -> **26.58 ms**, R_RenderFrame max 25.55 -> **9.30 ms**,
PVR_FrameMsMax 168 -> **99** (arrastra el pico de carga: los gauges
no los resetea metrics_reset), PVR_FpsMin 5 -> **10**. Dos
aclaraciones de lectura: (1) R_BeginFrame ~23.7 ms en régimen
estable es la espera de vblank del cap a 30 fps (frame=33.3 ms
exactos), no trabajo; (2) el MKFRZ00 de la misma sesión lo generó
el detector de stall tras un tirón de 1510 ms (CL_Frame max), que
es el propio fs_fat_sync del volcado a SD sobre SPI bloqueando
~1.5 s: el PVR sigue completando frames pero el juego no envía, y
el detector de frame_count lo interpreta como render stall.
Diagnóstico, no gameplay. Contenido: presupuesto de partículas del
trail (224+112) y quad de partícula como un único strip de 4
vértices (A,B,D,C para conservar winding), con fallback al clipper
de triángulos si cruza el near plane. Commits c8fcea2e y e44e7dc3.
Queda como opción futura (B): haz texturado en cinta (8-16 quads)
si se quiere coste casi nulo; el target_splash de bench_effects
(1996 partículas legítimas) seguiría pesando, por diseño del mapa.
