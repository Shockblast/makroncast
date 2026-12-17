# PLAN — Diagnóstico aislado: logs, reportes y métricas

**Estado:** Fases 1 (1a + 1b), 2, 3, 4 y 5 implementadas y compiladas en
PC/DC (incluida la poda de métricas acordada y la verificación de release/
parser/docs); verificación funcional HW/emu pendiente. Fase 0 aparcada por
indicación del usuario (§7 queda como referencia).
**Fecha:** 2026-12-17 (actualizado tras completar Fase 5)
**Ámbito:** `src/common/clientserver.c`, `src/client/cl_metrics.c`,
`src/backends/metrics/*`, `src/backends/system/*`, `src/backends/filesystem/*`,
`src/backends/video/display/metrics_*`, `src/server/sv_savevmu.c`,
herramientas Python de parseo.

---

## Estado de implementación (2026-12-16)

- **Fase 1a — implementada:**
  - `fs_sd.c` centraliza SD (probe SCI/SCIF, mount/adopción, slots `00..99`,
    escritura de reportes en `/sd/quake2/`); API en `filesystem.h`, stub PC.
  - Diagnóstico sin VMU: eliminados `Metrics_VMUWrite`, `MLOAD_VMUWrite`,
    `Frz_VMUWrite`, `metrics_dump_vmu` y la dependencia de `maple`/`vmufs`
    en los TUs de diagnóstico. Reportes solo SD + consola/qconsole/serial.
  - Ruta fatal DC corregida (`Com_Error(ERR_FATAL)`/`Sys_Error`): el mensaje
    fatal se registra antes de cerrar `qconsole.log`, el crash report escribe
    `CRASHnn.txt` en SD y el log se sincroniza/cierra sin reabrirse con `"w"`.
  - El buffer de captura `FRZ` marca explícitamente `FRZ-TRUNCATED (buffer full)`
    al llenarse (ya no trunca en silencio). `fs_sd` no recorta la caché FAT:
    `FS_SD_ProbeFATCache()` solo registra su geometría para `sdinfo` (se
    conserva la caché stock de libkosfat de 8 entradas).
- **Fase 1b — implementada:**
  - `fs_vmu.c` centraliza el empaquetado VMS, `mkvl_crc16`, cálculo de
    bloques, nombres/reservas de slots y transporte (PC sidecar en
    `save/<slot>/MKQ2U`; DC paquete VMS vía `vmufs`).
  - API declarada en **`filesystem.h`** (no se creó `fs_vmu.h`), añadida a
    `PLATFORM_OBJS_` de PC y DC.
  - `sv_savevmu.c` queda como lógica MKVL/MKLU, stash y mensajes de usuario;
    ya no incluye `dc/maple.h` ni `dc/vmufs.h` ni implementa CRC/VMS/slots.
- **Fase 2 — implementada:**
  - Núcleo aislado en `src/backends/diag/`: `diag.c/.h` (callbacks de salida,
    tiempo monotónico y contexto) y `diag_report.c/.h` (registro de tipos de
    reporte, sink de streaming y formateo común de resultados); sin cabeceras
    de Quake ni `Com_Printf` interno.
  - Adaptador `src/client/cl_diag.c`: conecta `emit` con `Com_Printf`,
    contexto con `cl.refdef`/`r_dlight_marked`, almacenamiento con `fs_sd` y
    concentra FRZ/crash/status/savelogs/`Metrics_ViewContext`/comandos.
  - `src/client/cl_metrics.c` queda solo con los overlays.
  - Builders `FRZ`/`MLOAD`/`METRICS` migrados a `Diag_Emit`/`DiagReport_*`
    conservando el texto y nombres de archivo (`MKMETR`, `MKFRZ`, `MKLOAD`,
    `CRASH`, `STATUS`, `SDLOG`). `metrics.c` y `metrics_load.c` ya no acceden
    a `fs_sd` ni a `Com_Printf`.
  - Release limpio real: `DIAG_OBJS_`/`METRICS_OBJS_` solo en `MODE=debug`
    (`diag`, `diag_report`, `cl_diag`, `cl_metrics`, `fs_sd`, `cvars_stub`,
    metrics y bridges). Callsites de release quedan en no-op/gateados
    (`Frz_StatusReport` macro, crash hooks, overlays, auto-Hook PVR,
    `CL_DiagInit`/`FrzReport_Init`).
  - El montaje SD de arranque salió de `fs_sd.c` a `fs_dc.c`
    (`FS_DC_MountSD`/`FS_DC_ProbeFATCache`/`FS_DC_GetSDInfo`), porque
    `Sys_GetWorkDir` lo necesita también en release; `fs_sd.c` queda solo
    como almacenamiento de diagnóstico debug y `sdinfo` es debug-only.
- **Verificación hecha:** `./mkdc pc`, `./mkdc pc --release`, `./mkdc dc` y
  `./mkdc dc --release` compilan y enlazan. En release (PC y DC) `nm`/`strings`
  ya no muestran `Diag*`, `Frz*`, `Metrics_*`, `MLOAD`, `FS_SD_*`,
  `MKMETR`/`MKFRZ`/`MKLOAD`/`frzreport`/`metrics_dump`/`loadreport`/`savelogs`/
  `sdinfo`; el BSS de diagnóstico de release desaparece. `fs_vmu` sigue en
  release porque pertenece a los guardados de partida.
- **Verificación pendiente (HW/emu):** Fase 1 (reportes SD/crash/sin VMU diag;
  savevmu/loadvmu/vmu_check/vmu_dir/vmu_selftest/vmu_continue) y Fase 2
  (comandos `metrics_dump*`/`loadreport*`/`frzreport*`/`savelogs` con la nueva
  salida común, y que release debug no cambie el comportamiento estándar).
- **Fase 3 — implementada:**
  - `Com_Printf`/`Com_DPrintf` preservados como embudo original de Quake;
    eliminados `Com_VPrintf` y `Com_LogFailure`; callsites de fallos de carga
    pasan a `Com_Printf`.
  - `Com_Printf` usa un sink crudo (`OS_ConsoleOutput`) y `Sys_DebugPrintf`
    enruta por `Com_Printf` tras `Com_LogReady()` (boot temprano sigue crudo).
  - `qconsole.log` unificado PC/DC: `logfile 0=off/1=overwrite/2=append`,
    `log_sync 0/1` separado (sin legacy `3`); DC mantiene pending buffer de
    4 KiB desde hilo de juego, sin hilo de fondo ni sync periódica.
  - Ring de 16 KiB solo debug DC; `logflush`/`savelogs`/`sdinfo` debug-only.
  - Banner de build capturado y reemitido al logger al estar listo; `printf`
    de layout de `ram_main` solo debug; hooks vacíos (`Com_LogMapReady`,
    `Com_RequestLogFlush`, `Com_LogFlushTick`) eliminados.
  - Sin timestamps en salida estándar (decisión Fase 3); menú dev actualizado
    a `0-off/1-overwrite/2-append` + toggle `log_sync`.
- **Verificación Fase 3:** `./mkdc pc`, `./mkdc pc --release`, `./mkdc dc`,
  `./mkdc dc --release` y `./mkdc lint-menu` OK; release PC/DC sin símbolos ni
  strings de `diag`/`metrics`/`frz`/`fs_sd`/ring/`logflush`/`savelogs`/`sdinfo`.
- **Fase 4 — implementada (incluida poda acordada):**
  - Registro con catálogo declarativo de **123 métricas** tras podar 17
    (`DL_Start`, `DLCALL_N`, `TEXCHECK_N/ONE`, `R_GlowSnapAlloc/Copy/Snap/
    Rebuild`, `PVR_2DQuads/Verts`, `PVR_OpbOver/Max`, `R_WorldLMSurfs/Verts`,
    `R_EntLMSetup/Dyn/Verts`); nombres hasta 64 con aviso explícito (sin
    truncado silencioso); APIs de IDs resueltos (`Metrics_TimerId/CounterId/
    GaugeId`, `BeginId`, `Accumulate*Id`, `SetGaugeId`) + caché hash.
  - `MAX_METRICS` 192→160 (123 catálogo + margen extra); `metrics.o` BSS
    33,596→28,476 B.
  - Corregidos centinela de `_Metrics_Begin` en fallo/overflow, `EndFrame`
    con `DispatchAll` primero, snapshot limpio por frame (sin valores stale),
    gauges actualizados cada frame vía listener (VRAM incluido), `Reset` de
    display/gauges; formateo por unidad (`ms/us/KB-MB/fps/%/count`).
  - Overlays y `Frz_Build` filtran/agrupan por `category` y `unit`; publishers
    unificados con X-macro `metrics_bridges.inc`.
  - `MLOAD` reducido de 2048 a 512 filas (tabla 40 KiB; `metrics_load.o` BSS
    41,404 B); grabación independiente de `cl_metrics_profiling` documentada
    (MLOAD-COUNTER sigue requiriendo profiling).
  - Builds PC/DC debug/release OK; release sigue limpio de diagnóstico.
- **Fase 5 — implementada:**
  - Verificación de release PC/DC (`nm`/`strings`/`size`): sin símbolos
    `Diag_*`/`Metrics_*`/`MLOAD_*`/`Frz_*`/`FS_SD_*`/`diag_report_*`, sin
    strings `MKMETR`/`MKFRZ`/`MKLOAD`/`MLOAD`/`FRZ-`/`frzreport`/
    `metrics_dump`/`loadreport`/`savelogs`/`logflush`/`sdinfo`/`SDLOG`; BSS y
    objetos de diagnóstico solo en debug. `Com_Printf`/`Com_DPrintf`/
    `Com_Error`/`Sys_Error`/`SCR_UpdateScreen` estándar presentes; `fs_vmu`
    sigue en release (guardados).
  - Eliminada la segunda llamada a `Metrics_Init()` en `R_Init()`
    (`gl_main.c`): `Qcommon_Init` ya la ejecuta una vez; volver a llamarla
    borraba métricas de sesión y re-registraba todos los comandos (avisos
    `Cmd_AddCommand: ... already defined` en cada init/vid_restart GL debug).
  - `loadreport.py` actualizado a reportes SD (`/sd/quake2/MKLOADnn.txt`,
    formato con `note=`/`t0`, tope 512 filas/`OVERFLOW`) y verificado con
    salida real de `loadreport` más casos sintéticos (`--check/--waterfall`).
  - Documentación: `AGENTS.md` con punteros a núcleo `diag`/`diag_report`,
    adaptador `cl_diag`, `fs_sd`/`fs_vmu`, logs (`logfile`/`log_sync`),
    catálogo/publishers de métricas, overlays y comandos de `mkdc_dev.menu`.
  - Smokes PC: `logfile 0/1/2` (off no escribe, overwrite trunca a una sesión,
    append acumula), `log_sync`, `metrics_dump`/`loadreport`/`frzreport`/
    `metrics_reset` emiten por qconsole y comandos debug presentes; harness
    C de `diag_report` verifica límite/truncado y cierre; `./mkdc lint-menu`
    OK. Pruebas de interacción visual y HW/emu pendientes por el usuario.

---

## 0. Objetivo y principios acordados

Decisiones tomadas con el usuario:

1. **Release limpio.** El binario release no lleva ni reportes ni métricas
   propias: solo los `Com_*Print` estándar de Quake, consola, `qconsole.log`
   y el contador de fps estándar. Todo el subsistema de diagnóstico se
   compila fuera y sus callsites quedan en no-ops (sin código ni BSS).
2. **Debug aislado tipo librería.** Logs de diagnóstico, reportes y métricas
   viven aislados de Quake. Una capa fina de compatibilidad conecta sus
   salidas con `Com_Printf` (y por tanto con consola/qconsole/serial) y con
   el estado del juego; el núcleo no depende de `cl`, `sv`, `Com_*`, etc.
3. **Formato Quake, texto plano.** Los reportes se imprimen por
   `Com_Printf`/qconsole en texto línea a línea. Nada de JSON (memoria/CPU
   escasos). Se conservan prefijos estructurados (`MLOAD-*`, `FRZ-*`, …)
   porque permiten parseo barato sin coste de memoria.
4. **Diagnósticos SOLO en SD.** No se guardan diagnósticos en VMU: era un
   parche de emergencia (“salir del apuro”). El canal de diagnóstico es SD
   (adaptador serial SCI/SCIF, etc.). Hay que distinguir/detectar el origen
   de la SD (serial vs GDEMU/ODE) — ver §7.
5. **VMU solo para partidas.** Se crea `fs_vmu` como módulo de almacenamiento
   unificado para los guardados de partida (empaquetado VMS/CRC/slots
   compartido con `sv_savevmu.c`), **independiente** del diagnóstico.
   `fs_sd` centraliza el almacenamiento SD usado por reportes/logs debug.
6. **Sin timestamps de reloj de consola.** La fecha de la consola se
   reinicia; si se añade tiempo será monotónico relativo al arranque
   (p. ej. `+12345ms`), no fecha/hora absoluta.
7. **Reducir comandos cuando no aporten**, pero conservar la separación
   funcional: métricas de render/profiling, freeze report (stutter/cuellos
   de botella), load report (tiempos de carga de assets). La unificación va
   por debajo (misma infraestructura), no fusionando conceptos distintos.
8. **Limpieza de métricas obsoletas.** Muchas métricas se crearon para
   investigaciones de IA y ya no aportan; revisar el inventario y podar.
9. **Memoria:** presupuesto de diagnóstico a acordar; el usuario indica que
   en Hunk podría haber hasta ~256 KiB en debug, pero **no está medido en
   power2**. Nada de esto debe existir en release.

---

## 1. Inventario actual (verificado en código)

> **Nota:** este inventario describe el estado previo a Fase 1/2 y se conserva
> como referencia histórica. El estado vigente está en «Estado de implementación»
> arriba.

### 1.1 Pipeline de logging actual

Cadena principal en `src/common/clientserver.c`:

```
Com_Printf / Com_DPrintf / Com_MDPrintf / Com_LogFailure
  └─ Com_VPrintf (formatea, sanitiza, MAXPRINTMSG=1024)
       ├─ Con_Print              (consola de Quake)
       ├─ Sys_ConsoleOutput      (stdout PC / serial DC; gateado por log_serial)
       ├─ logfile                (qconsole.log; DC: IO_* + sync diferido + hilo logflush + ring 16 KiB)
       └─ log_ring               (solo PLATFORM_DC, 16 KiB, RAM)
```

Piezas adicionales:

- `Sys_DebugPrintf` → `OS_DebugPrintf` (`sys_main.c:31`, `sys_dc.c:53`):
  escritura directa a fd 1 en DC, gateada por `DC_DEBUG && WITH_SERIAL`.
  **No pasa** por consola, logfile ni ring.
- `printf`/`fprintf` sueltos: `Qcommon_Buildstring` (`frame.c:103`),
  layout de islas de `ram_main.c:207`, errores de `OS_Error`, etc.
- `Sys_DCCaptureOutput` (`sys_dc.c:126-260`): captura dbgio de salidas
  `printf` de ramcast (`MEM_DumpMap/DumpTag/Stats`) en un buffer de 4 KiB y
  las reemite por `Com_Printf`; solo existe en DC y trunca.
- `Com_VPrintf` modifica `msg[]` in-place (quita marcadores de color,
  reemplaza caracteres no imprimibles) antes de escribir al logfile/ring.
- `Com_LogFailure` (`clientserver.c:522`): en DC imprime como `PRINT_ALL`,
  en PC como `PRINT_DEVELOPER` (solo visible con `developer 1`).
- `logfile` (`clientserver.c:41-42`, `engine_cvar.c:47`): cvar por defecto
  `1`; abierto de forma perezosa en la primera llamada a `Com_VPrintf`.
  Semántica distinta por plataforma:
  - PC: `>1` flush por línea, `>2` append.
  - DC: `>2` append, `1` y `2` ambos overwrite.
- En DC hay hilo `Com_LogBgThread` (`clientserver.c:76-135`) y sync
  debounced en `Com_LogFlushTick`, `Com_SyncLog`, `Com_LogMapReady`,
  `Com_RequestLogFlush`, `Com_FlushLog_f`. Se usa `IO_*` y mutex del HAL.
- `log_serial` gatea la llamada a `Sys_ConsoleOutput` también en PC
  (`clientserver.c:421`).

### 1.2 Reportes actuales (histórico; el objetivo es SD y debug-only)

| Comando / ruta | Texto | SD actual | VMU actual (a eliminar) | Build actual | Implementación |
|---|---|---|---|---|---|
| `metrics_dump` | sí, emisor agrupado | — | — | debug | `metrics.c` + `cl_metrics.c` (`Metrics_DumpUnifiedEmit`) |
| `metrics_dump_save` | sí | `MKMETRnn.txt` | — | debug | `metrics.c` |
| `frzreport` | sí | — | — | debug | `cl_diag.c` (antes `cl_metrics.c`) |
| `frzreport_save` | sí | `MKFRZnn.txt` | — | debug | `cl_diag.c` |
| `loadreport` | sí | — | — | debug | `metrics_load.c:604` |
| `loadreport_save` | sí | `MKLOADnn.txt` | — | debug | `metrics_load.c` |
| Crash fatal | sí | `CRASHnn.txt` | — | debug DC | `cl_diag.c` |
| Status checkpoints (`cl_status_vmu`) | no | `STATUSnn.txt` | no | debug DC | `cl_diag.c` |
| `savelogs` | sí | `SDLOG.txt` + ring | — | debug DC | `cl_diag.c` |
| Auto-freeze por stall de PVR | sí | `MKFRZ` vía `FrzReport_Flush` | — | PVR | `pvr_backend.c:230,251,410` |

Notas:

- La columna VMU se eliminó en Fase 1a: el diagnóstico no escribe en VMU.
  Si no hay SD disponible, el reporte queda solo en consola/qconsole/serial.
- `cl_status_vmu` es nombre legado: ya escribe en SD; se renombrará.
- `metrics_dump_vmu` desapareció en Fase 1a; el menú dev ya etiqueta los
  reportes como SD.

Empaquetado VMS/VMU (estado tras Fase 1):

- Diagnóstico (`metrics.c`, `metrics_load.c`, `cl_metrics.c`): las escrituras
  VMU/VMS se eliminaron en Fase 1a.
- Partidas: `src/server/sv_savevmu.c` ya no empaqueta VMS ni llama a `vmufs`;
  usa `fs_vmu.c` (API en `filesystem.h`).

Gestión SD (unificada en `fs_sd`):

- `fs_sd.c` contiene probe SCI/SCIF, mount/adopción, `FS_SD_Ensure`,
  `FS_SD_OpenSlot`/`OpenFixed` y escritura/sync con códigos de error.
- `sys_dc.c` conserva la detección de workdir (`Sys_DCProbeSDBase`) y el
  comando `sdinfo`; `FS_SD_ProbeFATCache` registra la geometría de caché.
- `Metrics_SaveLogs_f` sigue siendo el emisor de `SDLOG.txt`, ahora usando
  `FS_SD_OpenFixed`/`FS_SD_Write`/`FS_SD_Close` (pendiente de simplificar en
  Fase 2/3).

Formato de reportes:

- `MLOAD-*`: parseable, parser `stuff/tools/python/loadreport.py`.
- `FRZ-*` / `MKMETR`: emisor agrupado por prefijos en `Frz_Group`
  (`cl_metrics.c:286`) y `Frz_Build` (`cl_metrics.c:381`).
- `mem_stats`, `mem_peaks`, `mem_map`, `pvr_stats`: texto plano diverso.
- Sin parser unificado para `FRZ`/`MKMETR`/`CRASH`/`STATUS`.

### 1.3 Métricas actuales

- `ENABLE_METRICS`: 0 en release por defecto (`metrics.h:17`), 1 en debug
  (`Makefile:54`). En release las macros `Metrics_*` son no-ops.
- `metrics.c` (debug-only en `METRICS_OBJS_`), `cvars_stub.c` (siempre
  enlazado, registra cvars/comandos solo en debug), `metrics_dispatcher.c`.
- Registro plano: `MAX_METRICS 160`, nombre `char[32]`, búsqueda lineal por
  `strncmp(..., 31)` en cada llamada (`FindMetric`, `metrics.c:416`).
- Tipos:
  - timers `Metrics_Begin/End` (`_Metrics_Begin` / `_Metrics_End`), efímeros
    por frame;
  - persistentes `AccumulateTime` / `AccumulateCount` (frame + lifetime);
  - contadores por id (`Metrics_CounterId` / `Metrics_CountById`);
  - gauges `Metrics_SetGauge`.
- `metric_display_t` (`metrics.h:22-39`): `total_time_ms` se usa como ms
  para timers y como valor crudo para gauges; `frame_value/total_value`,
  `is_timer/is_persistent/is_gauge`; `min_time_ms` es mínimo del frame
  actual y `max_time_ms` es pico de sesión; `frame_start_time` se escribe y
  nunca se lee (`metrics.c:75,439`).
- Publishers: `MEM_PublishMetrics` (`metrics_ram.c`), `PVR_PublishMetrics`
  (`metrics_pvr.c`), `PerfCtr_PublishMetrics` (`metrics_perfctr.c`), VRAM
  event-driven (`metrics_vram.c`).
- Overlays y clasificación:
  - `SCR_DrawProfilingOverlay` / `ShouldDisplayTimer` (`cl_metrics.c:45`)
  - `SCR_DrawMemOverlay` / `ShouldDisplayMemGauge` (`cl_metrics.c:122`)
  - `Frz_Group` (`cl_metrics.c:286`)
  - Listas de prefijos independientes y sensibles al orden.
- `metrics_load.c` (debug-only): tabla propia `mload_table[2048]`
  (~80 B/entrada ≈ 160 KiB BSS), dedup O(n²). `mload_vmubuf` y
  `MLOAD_VMUWrite` ya se eliminaron en Fase 1a. `MLOAD_Record` no consulta
  `cl_metrics_profiling`; sus `MLOAD-COUNTER` leen métricas que sí dependen
  de ese cvar.
- Memoria:
  - `cl_metrics.c` va siempre enlazado (release incluido): `frz_crash_packed`
    16.5 KiB + `frz_panic_log` 2 KiB + estáticos ≈ 20 KiB BSS de diagnóstico
    en release en DC.
  - En debug se suman `metrics_load` (~160 KiB de tabla), arrays de
    métricas/display (~2 × 160 × ~100 B), ring 16 KiB, `mload_*`, etc.
    Los buffers de empaquetado VMS (`metrics_packed`, `frz_crash_packed`),
    `MLOAD_VMUWrite` y `mload_vmubuf` ya desaparecieron en Fase 1a; queda
    podar la tabla `mload_table` (Fase 4).
- Comandos de memoria repartidos según build/plataforma:
  - `mem_snapshot`, `mem_peaks`, `mem_stack`: solo debug (`metrics_ram.c`
    en `METRICS_OBJS_`).
  - `mem_map`, `mem_dumptag`, `mem_stats`: solo DC (`sys_dc.c:323-326`).
  - `mem_analyze`, `mem_check`, `mem_buffers`, `mem_buffer_find`: debug en
    `cvars_stub.c:69-72`; release en `sys_dc.c:328-335` bajo
    `#ifndef DEBUG_BUILD`.
  - `mem_regions`: solo debug.

---

## 2. Hallazgos y bugs concretos

### Logging
1. **Crash fatal DC trunca el log** *(resuelto en Fase 1a)*: `Com_Error(ERR_FATAL)` cierra
   `logfile` y lo pone NULL (`clientserver.c:608-617`), luego llama a
   `Frz_CrashReport` (`clientserver.c:620`) que hace `Com_Printf`
   (`cl_metrics.c:1254`), y `Com_VPrintf` reabre `qconsole.log` con `"w"`
   (`clientserver.c:442`), perdiendo la sesión. Además el mensaje fatal no se
   emite explícitamente al log antes de cerrar (en PC solo va a stderr).
2. **Canales paralelos**: `Sys_DebugPrintf` (arranque, SD, GFX, avisos de
   memoria) no entra en consola/qconsole/ring; `printf`/`fprintf` tampoco;
   `Sys_DCCaptureOutput` es un parche local con truncado a 4 KiB.
3. **Semántica de `logfile` distinta PC/DC** (`clientserver.c:442-479`) y
   `log_serial` afecta también a stdout PC.
4. **`Com_LogFailure` tiene nivel distinto DC/PC** (`clientserver.c:522`).
5. **Sin timestamps, niveles ni componente**; ring de 16 KiB solo DC y solo
   para `Com_Printf`; sin rotación de `qconsole.log`; banner de build fuera
   del log (`printf`, `frame.c:103`).
6. **Dependencias cruzadas**: `common` y `sys_main.c` llaman a
   `Frz_CrashReport` (cliente) vía weak; `cl_metrics.c` (cliente) hace de
   gestor SD/VMU/crash/status/logs; `sys_dc.c` conoce `logfile` externo.
7. `savelogs`: textos en español mezclados con inglés, lógica de SD y log
   duplicada, depende de `extern FILE *logfile` y `logfile_active`.

### Reportes / almacenamiento
8. **3 copias de empaquetado VMS/VMU en diagnóstico** *(resuelto en Fase 1:
   diagnóstico eliminado; partidas en `fs_vmu`)* y 2 caminos de guardado SD;
   divergen en límites, asignación, errores y destinos (menú dice “(vmu)”
   para reportes que solo escriben SD, `cl_status_vmu` escribe SD, etc.).
   `sv_savevmu.c` tenía una cuarta copia para partidas, ya migrada a `fs_vmu`..
9. **Truncado silencioso** en `Frz_Append`, `Metrics_EmitVMU` y
   `MLOAD_EmitVMU` al llenar el buffer. *(Fase 1a: VMU eliminado y `FRZ`
   marca `FRZ-TRUNCATED`; quedan revisar buffers estáticos de
   crash/status/savelogs en Fase 2).*
10. **Presión de memoria**: *(Fase 1a eliminó `MLOAD_VMUWrite`,
    `mload_vmubuf` y los buffers de empaquetado VMS de diagnóstico;
    siguen pendientes la tabla `mload_table` de ~160 KiB y el drenaje de
    `cl_metrics.c`/`fs_sd.o`/`fs_vmu.o` en release)*. La tabla MLOAD sigue
    necesitando poda/streaming (Fase 4).
11. **Formatos ad-hoc sin parser unificado**; `loadreport.py` solo entiende
    `MLOAD`.
12. **Comandos/registro de memoria inconsistentes** entre PC/DC y
    debug/release (ver §1.3).
13. **Comportamiento de build/perfil confuso**: `frzreport` y crash/status
    viven en release aunque el usuario quiere release limpio; métricas y
    `loadreport` son debug-only; la frontera actual es accidental.

### Métricas
14. **Begin/End desemparejado al llenarse el registro**: si `FindMetric`
    devuelve -1 en `_Metrics_Begin` (`metrics.c:543`), no apila centinela;
    el `Metrics_End` posterior hace pop del padre y corrompe tiempos.
15. **Valores stale en overlay/dump**: `Metrics_EndFrame` solo actualiza
    `metrics_display` si `has_data` (`metrics.c:443-530`); una métrica que
    no corre en un frame conserva su último valor indefinidamente.
16. **Campos sobrecargados y ambigüedad** de `metric_display_t`;
    `frame_start_time` muerto; `Metrics_Reset_f` no limpia `metrics_display`
    y deja gauges/counters con semánticas distintas.
17. **Clasificación por prefijos frágil y duplicada** (overlay timer, overlay
    mem, `Frz_Group`). Ejemplo: `"FS Open Time"` tiene espacio, no coincide
    con el prefijo `"FS_"` del modo 1 y cae en `misc`. Nombres duplicados o
    reutilizados en sitios distintos (`R_AliasXform` en dos líneas de
    `pvr_alias.c`; `R_MCMDDecode` en GL y PVR).
18. **Unidades ausentes**: el overlay de memoria imprime como KB también los
    gauges en ms/fps (`metrics_pvr.c` lo documenta como limitación).
19. **Registro limitado y silencioso**: 160 entradas, nombres truncados a 31
    bytes sin aviso, búsqueda lineal, sin validación de duplicados/categoría.
20. **Dos gates**: compile-time (`ENABLE_METRICS`) y runtime
    (`cl_metrics_profiling`/`cl_metrics_mem`); `MLOAD` no respeta el gate
    runtime pero sus contadores sí.
21. **Listas manuales a mantener sincronizadas**:
    `cvars_stub.c`, `metrics_dispatcher.c`, `metrics.h`, cada `metrics_*.c`.

---

## 3. Arquitectura propuesta

Separar en tres módulos pequeños más una capa de almacenamiento, con una
interfaz de compatibilidad con Quake lo más fina posible. El diagnóstico es
debug-only y **solo guarda en SD**.

```
┌─────────────────────────── Engine Quake ───────────────────────────┐
│  Com_Printf / Com_DPrintf / Com_Error / Consola / qconsole.log     │
│  (estándar Quake, siempre presente, también en release)            │
└───────────────▲────────────────────────────────────────────────────┘
                │ adapter (único punto que conoce Com_Printf/cl/sv)
┌───────────────┴────────────────────────────────────────────────────┐
│                    lib diag (debug-only, aislada)                  │
│  diag_log      : niveles/componentes, salida líneas → adapter      │
│  diag_report   : builders de reportes + registro de tipos          │
│  diag_metrics  : registro con metadatos, timers/counters/gauges    │
│  diag_compat   : wrappers para callsites existentes (no-ops en rel)│
└───────────────┬────────────────────────────────────────────────────┘
                │ solo SD para diagnósticos
┌───────────────▼────────────────────────────────────────────────────┐
│  fs_sd (diagnósticos debug: mount/adopt/probe/trim, save, errores) │
└────────────────────────────────────────────────────────────────────┘

Aparte, para partidas (no diagnóstico):
┌────────────────────────────────────────────────────────────────────┐
│  fs_vmu (guardados de partida: VMS/CRC/slots) ← sv_savevmu.c       │
└────────────────────────────────────────────────────────────────────┘
```

### 3.1 Aislamiento y compatibilidad con Quake

- `diag` no incluye cabeceras de `client`/`server`/`renderer` ni llama a
  `Com_Printf` directamente. Recibe callbacks en init:
  - `emit(const char *line)` → implementado por el adapter llamando a
    `Com_Printf("%s", line)` (así todo sale por consola, serial y
    qconsole.log estándar);
  - `now_ms()` → `Sys_Milliseconds`/microsegundos relativos;
  - `context(map/view/entities)` → implementado por el cliente solo si
    existe (en builds sin cliente devuelve "?").
- `diag_compat` expone wrappers finos con los nombres actuales para
  callsites (`Com_Printf` estándar NO se toca; las métricas mantienen
  macros `Metrics_*` que en release son `((void)0)`).
- Release: `MK_DIAGNOSTICS=0` (o `DEBUG_BUILD` como único gate). No se
  enlazan `metrics*.o`, `diag_*.o`, `report_*.o`, `fs_sd.o`; todos los
  comandos/reportes/checkpoints/crash report desaparecen; `cl_metrics.c`
  deja de existir como archivo siempre enlazado. Cero BSS de diagnóstico.
  Se conserva el logging estándar de Quake, fps estándar y `Com_Error`/
  `Sys_Error` estándar (pantalla/serial actuales).
- `fs_vmu` pertenece a partidas (puede enlazarse en release como hoy el
  código de saves); no forma parte de `diag` ni de sus reportes.
- En debug: un solo gate `ENABLE_METRICS`/`MK_DIAGNOSTICS` (decidir nombre)
  para todo el diagnóstico; evitar las combinaciones actuales
  `PLATFORM_DC && RENDERER_PVR && ENABLE_METRICS && DEBUG_BUILD`.

### 3.2 Logging estándar y logs de diagnóstico

- Mantener `Com_Printf`/`Com_DPrintf` originales como embudo estándar de Quake; eliminar `Com_VPrintf` y `Com_LogFailure` (decisión Fase 3).
- Corregir la ruta fatal: el mensaje de `Com_Error`/`Sys_Error` debe
  imprimirse/registrarse antes de cerrar `qconsole.log`; el crash report no
  debe reabrir el log con `"w"`.
- Unificar la semántica de `logfile` (PC/DC): proponer
  `logfile 0=off, 1=overwrite (buffer/flush estándar), 2=append` o mantener
  valores actuales con tabla clara; `log_sync`/`log_serial` separados.
- `Sys_DebugPrintf` temprano solo para antes de que exista `Com_Printf`
  (arranque); después, los diagnósticos de `sys_dc`/`ram_main` pasan por el
  adapter diag/log para que vivan en consola/qconsole/ring. Eliminar el
  hack de captura dbgio (o convertirlo en callback de log de ramcast).
- Timestamps: opcionales relativos al arranque (p. ej. `+12345ms` o
  `mm:ss.mmm`) si se decide; nunca fecha de consola. Considerar nivel y
  componente opcionales solo en debug (`log_level`, `log_component`).
- Ring en RAM: útil para `savelogs`/reportes de crash; si se mantiene, que
  sea debug-only, en ambas plataformas si aporta, y con tamaño acordado
  (propuesta: 8-16 KiB).
- `savelogs`/guardado de logs a SD: pasar por `fs_sd`, sin duplicar
  open/write/sync; si se elimina el comando en favor de export genérico de
  reportes, mejor.

### 3.3 Almacenamiento unificado: `fs_sd` para diagnóstico, `fs_vmu` para partidas

Crear dos módulos de bajo nivel:
`src/backends/filesystem/fs_sd.c` y `src/backends/filesystem/fs_vmu.c`, ambos
con API en `src/backends/filesystem/header/filesystem.h` (no se crea
`fs_vmu.h`; así lo pidió el usuario).

**`fs_sd`** (DC; stub PC):
- Movido desde `sys_dc.c`/`cl_metrics.c`: detección de emulador, probe
  SCI/SCIF, `sd_init_ex`, blockdev por partición, `fs_fat_mount`, adopción de
  `/sd` de DreamShell sin remontar la tarjeta viva. **No** se recorta la caché
  FAT: se conserva la stock de 8 entradas (un trim a 4 encareció cada carga
  ~244 ms en HW); `FS_SD_ProbeFATCache` solo registra su geometría para `sdinfo`.
- Detectar/diferenciar origen de SD: adaptador serial (SCI/SCIF) vs
  GDEMU/ODE (ver §7). Exponer `SD_Init/IsAvailable`, `SD_SaveText` con
  política de slot (`NN`) o nombre fijo, y escritura en streaming para no
  cargar todo el payload en RAM.
- Centralizar errores y diagnóstico de fallos (errno → nombre) que hoy está
  solo en `savelogs`; devolver códigos y dejar el mensaje al adapter.
- Solo se usa para diagnósticos debug; si no hay SD, el reporte queda en
  consola/qconsole/serial y se informa el fallo (sin fallback a VMU).

**`fs_vmu`** (DC; lado PC en el mismo módulo) — **solo partidas** (Fase 1b):
- Implementado en `fs_vmu.c`, API en `filesystem.h` (sin header propio).
- Centraliza empaquetado VMS (cabecera, CRC `mkvl_crc16`, `VMUFS_OVERWRITE`,
  cálculo de bloques, validación/reserva de slots, `FS_VMU_List`) y el
  transporte PC (`save/<slot>/MKQ2U`) / DC (`vmufs`).
- `sv_savevmu.c` ya solo conserva formato MKVL/MKLU, stash y mensajes.
- El código de diagnóstico NO lo enlaza ni lo llama.

**Política de reportes (solo SD en debug):**
- Registro único de tipos: `{ id, prefijo_archivo_SD, descripción,
  destinos(console/sd), max_bytes, comando }`.
- Todos los `*_save` escriben solo en SD (`/sd/quake2/<PREFIJO>nn.txt`)
  usando `fs_sd`; se centraliza la numeración de slots.
- Comandos de área (`metrics_dump`, `loadreport`, `frzreport`) siguen
  existiendo porque miden áreas distintas, pero comparten el mismo emisor,
  builder y sink. Opcionalmente un `report_save <tipo>` genérico con alias.
- Eliminar las escrituras VMU y el empaquetado de diagnóstico
  (`Metrics_VMUWrite`, `MLOAD_VMUWrite`, `Frz_VMUWrite`) y la dependencia
  de `vmu_port`/`maple`/`vmufs` en todo el subsistema de diagnóstico.

### 3.4 Reportes

- Mantener texto plano línea a línea con prefijos existentes para no romper
  `loadreport.py` (o fase de compatibilidad + v2).
- Builder por streaming: una línea a la vez (`char line[128/160]`) hacia el
  emisor y, si aplica, escritura directa/por bloques a SD; sin construir
  todo el reporte en RAM ni empaquetarlo en VMS. Si hubiera límite de
  archivo, marca explícita de truncado.
- Contexto común reutilizable (`map`, `view`, `ent/dl/part`, `stack/zone/
  hunk/global`) para crash, status, freeze y metrics, hoy duplicado en tres
  funciones (`Frz_CrashReport`, `Frz_StatusReportImpl`, `Frz_Build`).
- Emitir siempre al console adapter (→ `Com_Printf` → qconsole.log) y, si el
  reporte lo pide, guardar copia SD vía `fs_sd`.
- En crash: escribir a SD si está montada con buffers estáticos pequeños
  (sin allocar en heap y sin VMU); si SD no está, solo consola/serial.

### 3.5 Métricas

- Metadatos declarativos por métrica:
  `{ id, name, kind(timer/counter/gauge), unit(us/ms/bytes/count/fps/%),
  category(game/render/ui/sound/mem/fs/hw/...), persistent }`.
  Nombres sin límite de 31 chars o validación en registro (error/warn en
  debug, nunca truncado silencioso).
- Resolución de IDs una vez (ampliar el patrón de `Metrics_CounterId` a
  timers/gauges) para eliminar el escaneo lineal por llamada.
- Corregir:
  - sentinel en `_Metrics_Begin` cuando falla el registro (o el overflow);
  - `EndFrame` limpia/oculta valores no actualizados; separar campos
    last-frame / lifetime / peak / count;
  - `Metrics_Reset_f` resetea display y define qué gauges son de sesión;
  - overlay y `Frz_Group` agrupan por `category`/`unit`, no por prefijos;
  - formateo por unidad (KB/MB/ms/fps/%).
- Publishers con registro único (o tabla X-macro) en vez de tres listas
  manuales; cada bridge implementa init/publish.
- Definir un único gate de debug; decidir si `MLOAD` se gatea con
  `cl_metrics_profiling` o es independiente y documentarlo.
- Auditar y podar métricas históricas que ya no aportan (la lista concreta
  se hará con el usuario en una pasada dedicada).

---

## 4. Presupuesto de memoria (actualizado 2026-12-17, medido en DC PVR/AICA debug 32-bit)

Medido con `size`/`nm -S` sobre los objetos debug de DC (BSS; `clientserver.o`
incluye además la cola estándar de log, no solo diagnóstico):

| Componente | Release | Debug medido |
|---|---:|---:|
| `diag` core + report + `cl_diag` + overlays + cvars/fs_sd (`diag.o`, `diag_report.o`, `cl_diag.o`, `cl_metrics.o`, `cvars_stub.o`, `fs_sd.o`) | 0 | **7,208 B** BSS (~7.0 KiB): diag 16 + report 96 + cl_diag 7,088 (buffers estáticos de crash/status/savelogs/FRZ) + cvars 12 + fs_sd 8; overlays 0 BSS. Cumple el objetivo ≤24 KiB |
| Registro/display de métricas + bridges (`metrics.o` + `metrics_ram/pvr/vram/perfctr.o`) | 0 | **28,616 B** BSS (~27.9 KiB): `metrics.o` 28,476 (160 slots registro/display + caché + stack; catálogo de 123 métricas ~2.5 KiB en rodata) + bridges 140. Queda ~3.9 KiB sobre el objetivo previo de 24 KiB; se puede recortar más slots/caché si se necesita |
| Ring de log | 0 | **16,384 B** (dentro de `clientserver.o`; solo debug DC) |
| Buffer pendiente de qconsole (log estándar, no diagnóstico) | 4 KiB | 4 KiB + `log_early` 2 KiB (banner) |
| Buffer de empaquetado VMS de diagnóstico | 0 | 0 (eliminado; `fs_vmu` es de partidas) |
| `MLOAD` tabla + buffers (`metrics_load.o`) | 0 | **41,404 B** BSS: tabla `512 × 80 B = 40,960 B` + estado/reportes; objetivo 40-48 KiB cumplido |
| Buffer de reportes FRZ | 0 | `frz_buf` 16 KiB en zona (asignación perezosa, liberada tras uso); sin `mload_vmubuf` de 90 KiB |

- Objetivo release: **0 bytes de código/BSS/comandos de diagnóstico**
  (verificado: release PC/DC sin símbolos ni strings de diagnóstico; BSS
  total release DC ~805.6 KB frente a ~904.9 KB debug, diferencia que incluye
  ring/pending/métricas/MLOAD y otros BSS debug).
- Hunk 256 KiB ya no es necesario para `MLOAD`: la tabla compacta de 40 KiB
  cumple sin scratch en Hunk; el ahorro frente a los 160 KiB previos es
  ~120 KiB de BSS debug.
- `fs_vmu` pertenece a saves; su presupuesto es el de partidas, no el de
  diagnóstico.
- Tras la poda acordada: catálogo 123, `MAX_METRICS 160`; registro/display
  quedó en ~27.9 KiB BSS (vs 32.9 KiB antes). Si se quiere bajar de 24 KiB,
  recortar caché (128→64) y/o `MAX_METRICS` (~144) en otra pasada; medir
  `power2` en HW cuando se pruebe en consola.

---

## 5. Fases de implementación

### Fase 0 — Contrato y poda (APLAZADA por indicación del usuario)
- Cerrar decisiones abiertas de §7.
- Lista concreta de comandos/reportes/métricas a conservar, unificar o
  eliminar.
- Definir nombres de archivos/slots SD y nivel de log; documentar `logfile`.

### Fase 1 — Almacenamiento (`fs_sd` + limpieza VMU; `fs_vmu` para saves) — IMPLEMENTADA

Estado: 1a y 1b implementadas en código (2026-12-16). Falta verificación
HW/emu y build/link completo. Los bullets de 1a se conservan como registro
del alcance implementado y de las pruebas pendientes.

**Fase 1a — SD único para diagnóstico + crash path (primera verificación)**
- Crear `fs_sd.c` (API en `header/filesystem.h`) moviendo desde `sys_dc.c`/`cl_metrics.c`:
  detección de emulador, probe SCI/SCIF, `sd_init_ex`, mount/adopción de
  `/sd`, trim de caché FAT, política de slots (`00..99`) y arquitectura de
  errores (enum + errno/descripción; sin `Com_Printf` dentro del módulo).
- Migrar `Metrics_WriteTextToSD` y `Metrics_SaveLogs_f` a `fs_sd`; mantener
  nombres actuales (`MKMETR`, `MKFRZ`, `MKLOAD`, `CRASH`, `STATUS`, `SDLOG`)
  para no romper hábitos.
- Eliminar del diagnóstico toda escritura VMU/empaquetado VMS:
  - borrar `Metrics_VMUWrite` (`metrics.c`), `MLOAD_VMUWrite`
    (`metrics_load.c`), `Frz_VMUWrite` (`cl_metrics.c`);
  - borrar alias/comando `metrics_dump_vmu` y etiquetas “(vmu)” del menú;
  - quitar includes/dependencias `maple.h`/`vmufs.h`/`vmu_port` de los TUs
    de diagnóstico (`metrics.c`, `metrics_load.c`, `cl_metrics.c`);
  - `metrics_dump_save`, `loadreport_save`, `frzreport_save`, crash y status
    escriben solo SD (y consola/qconsole); si no hay SD, avisan y queda el
    texto en consola/serial.
- Corregir la ruta fatal:
  - en `Com_Error(ERR_FATAL)`, emitir el mensaje fatal por `Com_Printf`
    (consola + logfile), ejecutar el reporte de crash (SD, sin VMU) y
    **después** cerrar/sincronizar `logfile`; nunca reabrir `qconsole.log`
    con `"w"` desde el crash report;
  - en `Sys_Error`, hacer el reporte (latch único) y `flush`/cierre del
    logfile antes de `OS_Error`;
  - quitar `frz_crash_packed` y el buffer de empaquetado VMU (el crash
    escribe líneas directamente a SD con buffer estático pequeño).
- No tocar `sv_savevmu.c` ni `fs_vmu` en 1a (aislar el riesgo de saves);
  quedó migrado después en Fase 1b.

**Verificación de Fase 1a**
1. En dev (PC): `gcc -fsyntax-only` sobre los TUs PC-compilables tocados
   (`fs_sd.c`, `cl_metrics.c`, `clientserver.c`, `sv_savevmu.c`, `fs_vmu.c`;
   `sys_dc.c` no compila en PC por KOS; revisar aparte). Build PC debug/release
   completo pendiente en entorno con toolchain/config (`./mkdc pc`).
2. En DC (usuario):
   - build debug: ejecutar `metrics_dump_save`, `loadreport_save`,
     `frzreport_save`, `savelogs` con SD y comprobar que aparecen
     `MKMETRnn.txt`/`MKLOADnn.txt`/`MKFRZnn.txt`/`SDLOG.txt` en
     `/sd/quake2`; `loadreport.py` sigue parseando `MKLOADnn.txt`.
   - comprobar que **no** se escribe nada en VMU por diagnósticos (solo
     deben funcionar los guardados de partida normales).
   - sin SD (o en emulador): los comandos informan fallo y el texto sale
     por consola/qconsole/serial, sin tocar VMU.
   - crash fatal de prueba (si hace falta se añade temporalmente un comando
     dev): `qconsole.log` conserva la sesión y no se trunca; aparece
     `CRASHnn.txt` en SD si hay tarjeta.
   - build release: confirmar que nada de `fs_sd`/crash VMU se ha colado;
     el drenaje total de release se verifica en Fase 5.
3. Criterio de salida 1a: un solo código SD para diagnósticos, cero
   escrituras VMU de diagnóstico, crash no trunca `qconsole.log`, y los
   reportes SD actuales siguen siendo consumibles por las mismas
   herramientas.

**Fase 1b — `fs_vmu` para partidas — IMPLEMENTADA**
- `fs_vmu.c` con empaquetado VMS/CRC/slots compartido; API en
  `filesystem.h` (sin `fs_vmu.h`) y añadida a `objs_pc.mk`/`objs_dreamcast.mk`.
- `sv_savevmu.c` migrado: ya no usa `maple.h`/`vmufs.h` directamente;
  conserva formato MKVL/MKLU, stash y mensajes de usuario.
- Verificación pendiente con `vmu_check`, `vmu_selftest`, `vmu_dir`,
  `savevmu`/`loadvmu`/`vmu_continue` en HW/emulador.

### Fase 2 — Librería de diagnóstico y reportes — IMPLEMENTADA
- Implementado `src/backends/diag/diag.c/.h` (adapter de Quake por callbacks
  emit/now_ms/context + contexto común) y `diag_report.c/.h` (streaming,
  registro de tipos, sink storage/SD y formateo común de resultados).
- `cl_metrics.c` quedó solo con overlays; `cl_diag.c` es el adaptador Quake y
  concentra FRZ/crash/status/savelogs + comandos + `Metrics_ViewContext`.
- Diagnóstico debug-only real: `DIAG_OBJS_` + `METRICS_OBJS_` solo en
  `MODE=debug`; release ya no enlaza `diag`, `diag_report`, `cl_diag`,
  `cl_metrics`, `metrics`, `metrics_load`, `cvars_stub`, bridges
  `metrics_*` ni `fs_sd`. `fs_sd` de diagnóstico quedó fuera de release; el
  mount SD de arranque vive en `fs_dc.c` (`FS_DC_*`) porque `Sys_GetWorkDir`
  lo usa en release.
- Builders `FRZ`/`MLOAD`/`METRICS` migrados a `Diag_Emit`/`DiagReport_*`
  conservando texto y nombres de archivo para los parsers/consumidores.

### Fase 3 — Limpieza de logs — IMPLEMENTADA

Decisiones tomadas:

- **Embudo único `Com_Printf`/`Com_DPrintf` originales**: preservar las dos
  APIs de Quake; eliminar la API pública `Com_VPrintf` y `Com_LogFailure`.
  - `Com_Printf`: formatea, aplica `rd_target`, `Con_Print`, sanitización,
    `Sys_ConsoleOutput` crudo, `qconsole.log` y ring (debug).
  - `Com_DPrintf`: forma original (`developer` gate + formato a buffer +
    `Com_Printf("%s", msg)`).
  - `R_Printf` (`backends/video/utils/common.c`) deja de usar `Com_VPrintf`:
    formatea y llama a `Com_Printf` o `Com_DPrintf` según `level`.
  - Reemplazar todos los callsites de `Com_LogFailure` por `Com_Printf`
    (los fallos de carga pasan a verse también en PC con `developer 0`).
- **Sink físico separado del embudo**: `Com_Printf` escribe por una salida
  cruda (`OS_ConsoleWriteRaw`/`Sys_ConsoleOutput` raw), no por
  `Sys_DebugPrintf`; `Sys_DebugPrintf` antes del logger va directo a
  `OS_DebugPrintf` y después del logger (`FS_InitFilesystem` +
  `Engine_Cvar_Init`) enruta a `Com_Printf`, sin recursión.
- **Unificar `qconsole.log` PC/DC** con una capa común:
  - `logfile`: `0=off, 1=overwrite (buffered, default), 2=append (buffered)`.
    Sin valor legacy `3`.
  - `log_sync`: `0=buffered` (default), `1=flush/sync por línea` (opt-in,
    caro en DC; documentar).
  - `log_serial`: solo controla el eco serial/stdout, independiente de
    `logfile`.
  - PC: `Q_fopen`/`fprintf`/`fflush`; DC: buffer pendiente de 4 KiB desde el
    hilo de juego (sin hilo de fondo, sin sync periódica de FAT; `IO_FSync`
    solo en explícito/fatal/salida).
  - Actualizar menú dev (`0-off`, `1-overwrite`, `2-append`, toggle
    `log_sync`) y documentar la tabla.
- **Sin timestamps por defecto** (la Dreamcast no tiene reloj con batería y la
  fecha se repite). No añadir niveles/componentes al `Com_Printf` estándar
  para no romper parsers (`^MLOAD`, etc.). Si en el futuro se añade soporte PC,
  será cvar opt-in `log_timestamps` default off con tiempo monotónico relativo
  (`+12345ms`), nunca fecha/hora de consola, y actualizando los parsers para
  aceptar el prefijo opcional.
- **Ring y comandos**: ring de 16 KiB **solo debug** en DC (sin BSS en
  release); `savelogs` ya es debug-only y sigue sobre `DiagReport`/`fs_sd`;
  `logflush` pasa a **debug-only**; `sdinfo` ya es debug-only.
- **Boot y `printf` sueltos**:
  - Banner de `Qcommon_Buildstring` se captura/intenta reemitir por el
    logger cuando está listo (alternativa: mover la llamada después de
    `Engine_Cvar_Init`/`FS_InitFilesystem`; conservar orden visible en serial).
  - `Sys_DebugPrintf` de runtime (`fs_dc`, `gfx_*`, `net_dc`, `gl_image`, etc.)
    pasa por el pipeline una vez listo el logger; solo queda early print crudo
    antes de `FS_InitFilesystem`/`Engine_Cvar_Init`.
  - `ram_main.c` `fprintf(stderr)` de layout de islas a `Sys_DebugPrintf` o
    solo debug; mantener `OS_Error`/crash handlers crudos a propósito.
  - `Sys_Cap*` de `sys_dc.c` para `mem_*` queda solo para comandos de memoria
    debug y con marcador de truncado explícito (no se puede llamar a
    `Com_Printf` bajo el lock de ramcast).
- **Limpieza de hooks**: eliminar o dejar sin uso `Com_LogMapReady`,
  `Com_RequestLogFlush`, `Com_LogFlushTick` y los callsites de
  `Com_RequestLogFlush` asociados a los antiguos `Com_LogFailure`.

Estado: implementada y compilada en PC/DC debug/release. Release conserva
`Com_Printf`/`Com_DPrintf` + `qconsole.log` estándar y ya no contiene
ring/savelogs/logflush ni diagnóstico propio. Verificación funcional HW/emu
pendiente.

### Fase 4 — Métricas con metadatos y poda — IMPLEMENTADA
- Registro con catálogo declarativo de 123 métricas (`kind`, `unit`,
  `category`, `persistent`) y validación/aviso en registro (sin truncado
  silencioso); IDs resueltos (`Metrics_TimerId/CounterId/GaugeId`, `*Id`) con
  caché hash.
- Corregidos: sentinela en `_Metrics_Begin` ante fallo de registro/overflow;
  `EndFrame` despacha publishers primero, limpia/oculta valores no
  actualizados y separa frame/lifetime/peak/count; `Metrics_Reset_f` limpia
  display y gauges; gauges se publican cada frame (VRAM añadido al dispatcher
  X-macro); formato por unidad.
- Overlays (`cl_metrics.c`) y `Frz_Build` (`cl_diag.c`) migrados a
  categoría/unidad; publishers con `metrics_bridges.inc` (una sola lista).
- `MLOAD`: tabla compacta de 512 filas (~40 KiB; antes ~160 KiB); MLOAD es
  independiente de `cl_metrics_profiling` (documentado; MLOAD-COUNTER sigue
  requiriendo profiling).
- Poda realizada (17 entradas acordadas): `DL_Start`, `DLCALL_N`,
  `TEXCHECK_N`, `TEXCHECK_ONE`, `R_GlowSnapAlloc`, `R_GlowSnapCopy`,
  `R_GlowSnap`, `R_GlowRebuild`, `PVR_2DQuads`, `PVR_2DVerts`, `PVR_OpbOver`,
  `PVR_OpbOverMax`, `R_WorldLMSurfs`, `R_WorldLMVerts`, `R_EntLMSetup`,
  `R_EntLMDyn`, `R_EntLMVerts`. Candidatos extra revisados por historial
  (`FS_Stat`, `R_Strip*`, `R_Flare*`, `R_Alias*`, `R_Brush*`, `R_EntLMUp`,
  `SCR_*`) se conservan por ahora; `MEM_*` se mantiene como gauges individuales
  por legibilidad (el ahorro real vendría de bajar `MAX_METRICS`/catálogo).

### Fase 5 — Cierre de release y herramientas — IMPLEMENTADA
- Verificar con `nm`/`strings`/tamaño que release no tiene símbolos,
  strings ni BSS de diagnóstico; que solo quedan fps/prints estándar.
- Actualizar `loadreport.py`/parser genérico si cambia algo; documentar
  comandos de debug y `AGENTS.md` (punteros, no inventarios).
- Pruebas en PC (sintaxis/build + smokes de log/truncado/métricas) y
  verificación HW/emu por el usuario.

Estado: implementada (2026-12-17). Builds PC/DC debug+release compilan y
enlazan; release verificado con `nm`/`strings`/`size`; `loadreport.py`
actualizado y probado con salida real/sintética; `AGENTS.md` actualizado;
smokes PC de `logfile`/`log_sync` 0/1/2, `metrics_dump`/`loadreport`/
`frzreport`/`metrics_reset` y harness de `diag_report` (límite/truncado)
OK. Queda la verificación funcional en HW/emulador por el usuario
(partidas `vmu_*`, reportes SD, crash/status, overlays y logs).

---

## 6. Criterios de aceptación

- Release: `nm`/`strings` sin `Metrics_`, `MLOAD`, `Frz_`, `diag_`,
  `fs_sd`, `MKMETR`/`MKFRZ`/`MKLOAD`; BSS de diagnóstico = 0; `Com_Printf`
  y fps estándar intactos; `Com_Error`/`Sys_Error` estándar.
- Debug: todos los reportes actuales disponibles a través de una única ruta
  de almacenamiento SD; sin ninguna escritura VMU desde diagnóstico; sin
  escrituras duplicadas de SD; crash fatal conserva `qconsole.log` y escribe
  reporte SD si está habilitado (si no hay SD, solo consola/serial).
- Partidas: VMU sigue funcionando vía `fs_vmu`, sin regresión.
- Métricas: `Begin/End` no corrompe con registro lleno; overlay/dump no
  muestran valores stale; gauges con unidades correctas; añadir una métrica
  solo requiere declararla en un sitio.
- Logs: consola/qconsole/serial coherentes; sin `printf` sueltos de
  diagnóstico fuera del pipeline; semántica de `logfile` documentada e
  igual en PC/DC.

---

## 7. Decisiones abiertas / lluvia de ideas

> **Nota:** estas decisiones están aparcadas por indicación del usuario
> (no bloquean Fase 1/2; retomar antes de cerrar Fases 3-4).

1. **Origen de SD**: ¿cómo distinguir en runtime SD por serial
   (adaptador SCI/SCIF) vs SD de GDEMU/ODE? No hay GDEMU para probar.
   ¿Basta con que `fs_sd` detecte/use solo la SD montable por serial y, si
   corre desde GDEMU sin adaptador, reporte “SD no disponible” sin intentar
   remontar nada?
2. **Comandos**: ¿mantener `metrics_dump`, `frzreport`, `loadreport` y sus
   `_save`, o unificar el guardado en `report_save <tipo>` conservando
   alias? ¿Qué comandos `mem_*` deben quedar (solo debug)?
3. **Nombres de archivo SD**: `MKMETRnn.txt`, `MKFRZnn.txt`,
   `MKLOADnn.txt`, `CRASHnn.txt`, `STATUSnn.txt`, `SDLOG.txt` — ¿se
   conservan o se renombran a algo más descriptivo? ¿Se borra
   `metrics_dump_vmu` y etiquetas “(vmu)”?
4. **Logs**: decidido en Fase 3 — sin timestamps (la DC no tiene RTC con
   batería; futuro opt-in PC sería monotónico relativo); `logfile`
   `0=off/1=overwrite/2=append` y `log_sync` separado, sin legacy `3`; ring
   16 KiB solo debug DC; `logflush` debug-only; se preservan `Com_Printf` /
   `Com_DPrintf` y se eliminan `Com_VPrintf` y `Com_LogFailure`.
5. **Métricas**: confirmar lista de métricas a conservar/podar; ¿algún
   gauge mínimo en release? (acordado: no). ¿Nombres actuales con espacios
   se renombran o se mantiene compatibilidad?
6. **Memoria**: validar techo de Hunk 256 KiB debug en power2 (medir con
   `mem_peaks` en power2 + `mem_analyze`); decidir tabla MLOAD compacta vs
   scratch en Hunk.
7. **Crash report en release**: con “release limpio”, se elimina también de
   release (dejando solo `Com_Error`/`Sys_Error` estándar con pantalla/serial
   de error actual). Confirmar.
8. **`fs_vmu`**: resuelto en Fase 1b — `sv_savevmu.c` ya está migrado a
   `fs_vmu.c` con la API en `filesystem.h` (sin header propio).
