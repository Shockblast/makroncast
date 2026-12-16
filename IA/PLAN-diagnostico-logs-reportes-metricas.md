# PLAN — Diagnóstico aislado: logs, reportes y métricas

**Estado:** borrador de trabajo (ronda 2 de lluvia de ideas)
**Fecha:** 2026-12-16
**Ámbito:** `src/common/clientserver.c`, `src/client/cl_metrics.c`,
`src/backends/metrics/*`, `src/backends/system/*`, `src/backends/filesystem/*`,
`src/backends/video/display/metrics_*`, `src/server/sv_savevmu.c`,
herramientas Python de parseo.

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
| `metrics_dump_save` / `metrics_dump_vmu` | sí | `MKMETRnn.txt` | `MKMETR` | debug | `metrics.c:390-404` |
| `frzreport` | sí | — | — | debug+release | `cl_metrics.c:953` |
| `frzreport_save` | sí | `MKFRZnn.txt` | no (ya se quitó) | debug+release | `cl_metrics.c:1100` |
| `loadreport` | sí | — | — | debug | `metrics_load.c:604` |
| `loadreport_save` | sí | `MKLOADnn.txt` | `MKLOAD` | debug | `metrics_load.c:606-658` |
| Crash fatal | sí | `CRASHnn.txt` | `CRASH` | debug+release DC | `cl_metrics.c:1219` |
| Status checkpoints (`cl_status_vmu`) | no | `STATUSnn.txt` | no | debug+release DC | `cl_metrics.c:1268` |
| `savelogs` | sí | `SDLOG.txt` + ring | — | DC | `cl_metrics.c:725` |
| Auto-freeze por stall de PVR | sí | `MKFRZ` vía `FrzReport_Flush` | — | PVR | `pvr_backend.c:230,251,410` |

Notas:

- Todo lo marcado como “VMU actual (a eliminar)” se elimina del
  diagnóstico: el sistema no escribirá en VMU para reportes. Si no hay SD
  disponible, el reporte queda solo en consola/qconsole/serial.
- `cl_status_vmu` es nombre legado: ya escribe en SD; se renombrará.
- `metrics_dump_vmu` es alias engañoso (escribe SD + VMU); desaparece.
- Menú dev: etiquetas “(vmu)” para `frzreport_save`/`loadreport_save` se
  corrigen a SD.

Empaquetado VMS/VMU hoy duplicado:

- `src/backends/metrics/metrics.c:282` (`Metrics_VMUWrite`) → **eliminar** (diagnóstico).
- `src/backends/metrics/metrics_load.c:422` (`MLOAD_VMUWrite`) → **eliminar** (diagnóstico).
- `src/client/cl_metrics.c:972` (`Frz_VMUWrite`) → **eliminar** (diagnóstico).
- `src/server/sv_savevmu.c:443` → **partida**: migrar a `fs_vmu` compartido.

Gestión SD duplicada (a unificar en `fs_sd`):

- `Sys_DCMountSD`, `Sys_DCTrimFATCache`, `Sys_DCIsEmulator`,
  `Sys_DCSCIProbe` en `sys_dc.c`.
- `Metrics_EnsureSDMounted` + `Metrics_WriteTextToSD` en `cl_metrics.c:556-700`.
- `Metrics_SaveLogs_f` (`cl_metrics.c:725`) vuelve a hacer stat/open/write/
  sync de SD y escribe el ring (`Com_LogRingChunks`).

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
  (~80 B/entrada ≈ 160 KiB BSS), `mload_vmubuf[90 KiB]` estático (~92 KiB
  BSS), dedup O(n²), `MLOAD_VMUWrite` con alloc en zone de hasta 90 KiB.
  `MLOAD_Record` no consulta `cl_metrics_profiling`; sus `MLOAD-COUNTER`
  leen métricas que sí dependen de ese cvar.
- Memoria:
  - `cl_metrics.c` va siempre enlazado (release incluido): `frz_crash_packed`
    16.5 KiB + `frz_panic_log` 2 KiB + estáticos ≈ 20 KiB BSS de diagnóstico
    en release en DC.
  - En debug se suman `metrics_load` (~256 KiB BSS), `metrics_packed`
    (~16.5 KiB), arrays de métricas/display (~2 × 160 × ~100 B), ring 16 KiB,
    `mload_*`, etc. Al eliminar VMU de diagnóstico desaparecen los buffers
    de empaquetado VMS (`metrics_packed`, `frz_crash_packed` y el alloc de
    90 KiB de `MLOAD_VMUWrite`) y `mload_vmubuf` puede quedarse en streaming
    SD o resumen pequeño.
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
1. **Crash fatal DC trunca el log**: `Com_Error(ERR_FATAL)` cierra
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
8. **3 copias de empaquetado VMS/VMU en diagnóstico** (a eliminar) y 2
   caminos de guardado SD; divergen en límites, asignación, errores y
   destinos (menú dice “(vmu)” para reportes que solo escriben SD,
   `cl_status_vmu` escribe SD, etc.). `sv_savevmu.c` tiene una cuarta copia
   para partidas que se migrará a `fs_vmu`.
9. **Truncado silencioso** en `Frz_Append`, `Metrics_EmitVMU` y
   `MLOAD_EmitVMU` al llenar el buffer.
10. **Presión de memoria**: `MLOAD_VMUWrite` aloca hasta 90 KiB en zone
    (`metrics_load.c:480`); `mload_table` + `mload_vmubuf` ≈ 256 KiB BSS
    debug; `cl_metrics.c` deja ~20 KiB BSS en release. Al quitar VMU de
    diagnóstico se reduce bastante, pero MLOAD sigue necesitando poda.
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

- Mantener `Com_Printf`/`Com_VPrintf` como columna estándar de Quake.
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

Crear dos módulos de bajo nivel (propuesta de ubicación:
`src/backends/filesystem/fs_sd.c` (declaraciones en `header/filesystem.h`) y `fs_vmu.c/.h`, o
`src/backends/storage/` si preferís separarlos del FS de Quake):

**`fs_sd`** (DC; stub PC):
- Mover desde `sys_dc.c`/`cl_metrics.c`: detección de emulador, probe
  SCI/SCIF, `sd_init_ex`, blockdev por partición, `fs_fat_mount`, trim de
  caché FAT, adopción de `/sd` de DreamShell sin remontar la tarjeta viva.
- Detectar/diferenciar origen de SD: adaptador serial (SCI/SCIF) vs
  GDEMU/ODE (ver §7). Exponer `SD_Init/IsAvailable`, `SD_SaveText` con
  política de slot (`NN`) o nombre fijo, y escritura en streaming para no
  cargar todo el payload en RAM.
- Centralizar errores y diagnóstico de fallos (errno → nombre) que hoy está
  solo en `savelogs`; devolver códigos y dejar el mensaje al adapter.
- Solo se usa para diagnósticos debug; si no hay SD, el reporte queda en
  consola/qconsole/serial y se informa el fallo (sin fallback a VMU).

**`fs_vmu`** (DC; stub PC) — **solo partidas**:
- Centraliza el empaquetado VMS (cabecera, CRC `mkvl_crc16`,
  `VMUFS_OVERWRITE`, cálculo de bloques, slots) que hoy vive en
  `sv_savevmu.c` y deja el camino listo para reutilizar en otros saves.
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

## 4. Presupuesto de memoria (propuesta inicial)

| Componente | Release | Debug objetivo |
|---|---:|---:|
| `diag` core + métricas (registro/display) | 0 | ≤ 24 KiB BSS |
| Ring de log | 0 | 8-16 KiB BSS |
| Buffer de empaquetado VMS de diagnóstico | 0 | 0 (eliminado; solo `fs_vmu` para partidas) |
| `MLOAD` tabla + buffers | 0 | Tabla compacta (~40-48 KiB para 512 filas) o scratch en Hunk debug ≤ 128-256 KiB, a medir en power2 |
| Buffers de reporte | 0 | Línea en stack + streaming SD; sin `mload_vmubuf` de 90 KiB |

- Objetivo release: **0 bytes de código/BSS/comandos de diagnóstico**
  (el BSS actual ~20 KiB de `cl_metrics.c` desaparece).
- Hunk 256 KiB solo debug es aceptable como techo si se mide en power2 y si
  falla el alloc degrada con aviso (nunca crash). Recomendación: reducir
  `MLOAD` a tabla compacta + streaming SD para no necesitar 256 KiB; dejar
  el espacio de hunk para lo que realmente se mida.
- `fs_vmu` pertenece a saves; su presupuesto es el de partidas, no el de
  diagnóstico.

---

## 5. Fases de implementación

### Fase 0 — Contrato y poda (esta ronda)
- Cerrar decisiones abiertas de §7.
- Lista concreta de comandos/reportes/métricas a conservar, unificar o
  eliminar.
- Definir nombres de archivos/slots SD y nivel de log; documentar `logfile`.

### Fase 1 — Almacenamiento (`fs_sd` + limpieza VMU; `fs_vmu` para saves)

Se parte en dos entregas para verificar primero un cambio acotado y de bajo
riesgo sin tocar el guardado de partidas:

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
- No tocar todavía `sv_savevmu.c` ni `fs_vmu` (se aísla el riesgo de saves).

**Verificación de Fase 1a**
1. En dev (PC): `gcc -fsyntax-only` sobre los TUs PC-compilables tocados
   (`fs_sd.c`, `clientserver.c`, `cl_metrics.c`, `sys_dc.c` no compila en
   PC por KOS; revisar aparte) y build PC debug/release (`./mkdc pc`).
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

**Fase 1b — `fs_vmu` para partidas**
- Implementar `fs_vmu` con el empaquetado VMS/CRC/slots compartido y migrar
  `sv_savevmu.c`; sin relación con diagnóstico.
- Verificar con los comandos existentes de savegame (`vmu_check`,
  `vmu_selftest`, guardar/cargar partida) en HW/emulador; se puede hacer en
  una entrega separada para no mezclar con la verificación de SD.

### Fase 2 — Librería de diagnóstico y reportes
- Crear `diag` (adaptador Quake + tipos de reporte + contexto común) y
  `diag_report` (streaming, registro de tipos, guardado SD).
- Sacar de `cl_metrics.c` todo lo que no sea overlay: crash/status/reportes/
  guardado pasan a `diag`/`report`.
- Hacer que todo el diagnóstico sea debug-only real; en release compilar
  fuera `diag`, `metrics`, `report`, `fs_sd`, etc.
- Migrar los builders `FRZ`/`MLOAD`/`METRICS` al emisor común sin cambiar
  texto (compatibilidad de parsers).

### Fase 3 — Limpieza de logs
- Pipeline único de log; adapter diag → `Com_Printf`; enrutar
  `Sys_DebugPrintf`/diagnósticos de `sys_dc`/`ram_main`/GFX al mismo bus
  (dejando solo un early print mínimo pre-init).
- Arreglar semántica `logfile`, `log_serial`, `Com_LogFailure`; decidir
  timestamps relativos/niveles/componentes y ring.
- Banner de build al log; eliminar o encapsular captura dbgio.
- Guardado/export de logs por `fs_sd` (debug) sin lógica duplicada.

### Fase 4 — Métricas con metadatos y poda
- Nuevo registro con metadatos, IDs resueltos, fixes de Begin/End,
  display/Reset, categorías/unidades y publishers unificados.
- Migrar overlays y `Frz_Build` a metadatos.
- Podar métricas obsoletas con el usuario; ajustar `mload` a tabla compacta
  + hunk/streaming.

### Fase 5 — Cierre de release y herramientas
- Verificar con `nm`/`strings`/tamaño que release no tiene símbolos,
  strings ni BSS de diagnóstico; que solo quedan fps/prints estándar.
- Actualizar `loadreport.py`/parser genérico si cambia algo; documentar
  comandos de debug y `AGENTS.md` (punteros, no inventarios).
- Pruebas en PC (sintaxis/build + smokes de log/truncado/métricas) y
  verificación HW/emu por el usuario.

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
4. **Logs**: ¿formato de timestamp relativo (`+12345ms`), nivel y
   componente? ¿Ring solo debug (propuesto)? ¿`logfile` 2 significa flush
   o append?
5. **Métricas**: confirmar lista de métricas a conservar/podar; ¿algún
   gauge mínimo en release? (acordado: no). ¿Nombres actuales con espacios
   se renombran o se mantiene compatibilidad?
6. **Memoria**: validar techo de Hunk 256 KiB debug en power2 (medir con
   `mem_peaks` en power2 + `mem_analyze`); decidir tabla MLOAD compacta vs
   scratch en Hunk.
7. **Crash report en release**: con “release limpio”, se elimina también de
   release (dejando solo `Com_Error`/`Sys_Error` estándar con pantalla/serial
   de error actual). Confirmar.
8. **`fs_vmu`**: ¿migrar ya `sv_savevmu.c` a `fs_vmu` en la Fase 1 o dejarlo
   para una fase posterior de saves, para no mezclar con diagnóstico?
