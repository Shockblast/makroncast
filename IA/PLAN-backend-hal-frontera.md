# Plan: frontera backend/HAL, linker y endurecimiento de ingeniería

**Fecha:** 2026-12-30
**Estado:** propuesta, sin cambios aplicados
**Alcance:** Makroncast completo (`src/`, `Makefile`, `objs_*.mk`, `stuff/tools/python/`, CI)
**Origen:** revisión de código posterior a los comentarios de Claude sobre linking,
VMU, tests/CI, archivos grandes, cadenas inseguras y la discusión sobre `Q_fopen`.

---

## 0. Objetivo y principios

El objetivo principal es que **los backends de `src/backends/` sean la única
fuente de verdad de la interacción con el sistema y las APIs externas**. El motor
(`common/`, `client/`, `server/`, `game/`, `editor/`) debe consumir únicamente
interfaces HAL/engine (`hal_*.h`, `shared.h`, `common.h`, `refimport_t`, etc.).

Reglas propuestas (se documentarán también en `AGENTS.md` al terminar):

1. Fuera de `src/backends/` no se incluyen headers de plataforma/SO:
   `<kos.h>`, `<dc/...>`, `<windows.h>`, `<sys/stat.h>`, `<malloc.h>` de
   plataforma, headers de SDL/GL/KOS/ramcast internos, etc.
2. Fuera de `src/backends/` no se llama directamente a APIs de sistema:
   `fopen/fclose/fread/fwrite/fseek/ftell/fflush/fprintf/fputs/fgets`,
   `stat/fstat`, `mkdir/rmdir/remove/rename`, `getenv/setenv`,
   `time/localtime`, `pvr_*`, `fs_*`, `thd_*`, `mutex_*`, etc.
3. El código común no debe tener ramas `#ifdef PLATFORM_PC/PLATFORM_DC` para
   implementar I/O, memoria, CPU, tiempo o entorno. Las diferencias de
   plataforma se expresan como capacidades/HAL o se implementan en el backend.
   Las diferencias puramente de producto/UI (p. ej. un menú de VMU o un preview
   de modelo PC) pueden seguir siendo `#ifdef`, pero sin contener APIs de sistema.
4. Una sola definición por símbolo global. No se usa
   `-Wl,--allow-multiple-definition`.
5. Los cambios se hacen por fases, cada una compilando todas las variantes y con
   verificación mínima (lint, labs, y prueba manual/HW cuando aplique).
6. Preferir helpers acotados (`Q_strlcpy`, `Q_strlcat`, `Com_sprintf`) y
   errores explícitos; no introducir nuevas APIs inseguras.

No objetivos:

- No reescribir el motor ni el renderer.
- No partir archivos heredados solo por tamaño.
- No cambiar el formato de assets, guardados o red.

---

## 1. Inventario inicial

### 1.1 Duplicados reales que oculta `--allow-multiple-definition`

Escaneo de objetos compilados con `nm` (PC64 debug y DC debug PVR+AICA):

| Símbolo | Implementación A | Implementación B | Ganador actual | Acción |
|---|---|---|---|---|
| `Q_fopen` | `common/shared/shared.c:1435` (check `stat` de archivo regular) | `backends/filesystem/fs_pc.c:66` (`IO_FOpen`) | `fs_pc.c` (va antes en `PLATFORM_OBJS_`) | Unificar en backend; eliminar de `shared.c` (ver F1/F2) |
| `qGL_ClearTextureMap` | `backends/video/gl/gl_image.c:114` (limpia `tex_map[]`) | `backends/video/display/gfx_gl_pc.c:335` (no-op) | `gfx_gl_pc.c` (no-op) | Eliminar la no-op; conservar la real (ver F1.2) |
| `Display_SwapBuffers` | `backends/video/display/vid_kos_common.c:25` (vacía) | `backends/video/display/vid_pvr_dc.c:35` (vacía) | común (vacía) | Guardar la común con `#ifndef RENDERER_PVR` (ver F1.3) |

Nota: las variables `common` (`gl_stereo`, `r_worldmodel`, `s_active`,
`maxclients`, etc.) se fusionan por `-fcommon` (`BASE_CFLAGS`) y no dependen de
este flag.

`-Wl,--allow-multiple-definition` está en `Makefile:103` (PC) y
`Makefile:172` (DC).

### 1.2 Fugas de interacción con el sistema fuera de backends

Inventario detectado (líneas aproximadas, pueden variar tras editar):

| Archivo | Qué hace hoy | Propuesta |
|---|---|---|
| `src/common/shared/shared.c` | `Q_fopen` con `_WIN32`/`<windows.h>`/`<sys/stat.h>`; `PLATFORM_DC` + `shz_inv_sqrtf`/`shz_mag_sqr3f` en `VectorNormalize/VectorLength/VectorLengthSquared` | Mover `Q_fopen` a backends y luego eliminarlo; mover matemática SH-4 a `arch_sh4.h`/HAL CPU |
| `src/common/clientserver.c` | `#include <kos.h>`; 14 bloques `PLATFORM_DC`; log en DC con `IO_*` y en PC con `Q_fopen`+stdio; `fputs(stdout)` | Mover el sink de log a backend de filesystem/OS; common solo formatea/bufferiza |
| `src/common/cvar.c` | `Cvar_WriteVariables`: rama DC `IO_FOpen/IO_FWrite/IO_FClose` vs PC `Q_fopen/fprintf/fclose`; incluye `hal_fs.h` desde common | Helper único de append de archivo en backend; sin `#ifdef` |
| `src/common/frame.c` | `log_stats` con ruta distinta DC/PC y `Q_fopen/fprintf/fclose`; `#include <ramcast/ramcast_debug.h>` directo en debug | Helper de stats-log en backend; wrapper de diagnóstico ramcast tras HAL/interfaz |
| `src/common/memory.c` | Incluye `<malloc.h>`, `<kos.h>`, `<dc/sq.h>`; hook débil `KOS_Stream_InvalidateHunkRing`; `PLATFORM_PC` para regiones | Mover KOS/SQ/hook y regiones a `backends/ram` detrás de `hal_ram` |
| `src/common/collision.c` | `#ifdef PLATFORM_PC` para `Mem_RegionClear/Mem_RegionCreate` (debug) | Stubs no-op en la API de memoria; sin `ifdef` en common |
| `src/client/cl_diag.c` | `#include <dc/pvr.h>`, `<sys/stat.h>`; `stat("/sd")`, `stat("/sd/quake2")`, `pvr_get_stats`, `pvr_mem_available` | `FS_SD_*` para estado de SD; stats PVR vía backend/métricas |
| `src/client/cl_main.c` | `setenv/getenv` directos en `CL_Setenv_f` | `Sys_GetEnv/Sys_SetEnv` en backend OS |
| `src/common/engine_cvar.c`, `src/client/cl_console.c`, `src/server/sv_save.c`, `src/game/g_misc.c` | `time(NULL)`/`localtime()` directos | `Sys_Timestamp`/`Sys_LocalTime` en backend OS |
| ~21 archivos de `common/`, `client/`, `server/`, `game/`, `editor/` | ~111 usos de stdio sobre `FILE*` (`fclose/fread/fwrite/fseek/ftell/fflush/fprintf/fputs/fgets`) | Migrar a `IO_*` (`hal_fs.h`) y eliminar `Q_fopen` (F2) |
| `src/client/sound/sound.c` | 11 bloques `PLATFORM_DC/PC` con AICA/SFXStream, límites de voces, etiquetas ADPCM | Exponer capacidades/operaciones en backend de sonido; sacar `ifdefs` de policy AICA (F3.6) |
| `src/server/sv_savevmu.c` | 6 bloques `PLATFORM_DC` | Evaluar `FS_VMU_*` con implementación PC no-op; puede quedar como diferencia de producto documentada |
| `src/client/menu/ui_main.c` | 8 bloques `PLATFORM_PC/DC` (preview PC, scans VMU asíncronos) | Mantener si son producto/UI; solo mover llamadas de sistema |
| `src/client/cl_effects.c` | 5 bloques `PLATFORM_DC/PC` (límites de partículas) | Tuning de producto; no requiere cambio por esta regla |

Archivos con `FILE*`/stdio a migrar (inventario inicial):

- **Log/config/stats:** `common/clientserver.c`, `common/cvar.c`, `common/frame.c`.
- **Guardado/demos/servidor:** `server/sv_save.c`, `server/sv_main.c`,
  `server/sv_cmd.c`, `server/sv_entities.c`, `server/sv_init.c`,
  `game/savegame/savegame.c`, `game/g_svcmds.c`.
- **Cliente:** `client/cl_main.c`, `client/cl_download.c`,
  `client/cl_parse.c`, `client/cl_network.c`, `client/cl_view.c`,
  `client/cl_keyboard.c`, `client/cl_console.c`.
- **Otros:** `common/collision.c`, `editor/ed_json.c`.

Los headers de plataforma detectados fuera de backends son:

- `src/common/memory.c`: `<kos.h>`, `<dc/sq.h>`, `<malloc.h>`
- `src/common/clientserver.c`: `<kos.h>`
- `src/client/cl_diag.c`: `<dc/pvr.h>`, `<sys/stat.h>`
- `src/common/shared/shared.c`: `<windows.h>`, `<sys/stat.h>`

### 1.3 Externs manuales de VMU (`savegame_vmu*.c`)

- `src/game/savegame/savegame_vmuapply.c`: 42 `extern` manuales (líneas 21-67).
- `src/game/savegame/savegame_vmubuild.c`: 8 `extern`.
- `src/game/savegame/savegame_vmu.c`: 3 `extern`.
- `local.h` incluye `savegame/tables/gamefunc_decs.h` y `spawnfunc_decs.h`
  solo bajo `#if DEBUG`, y el build no define `DEBUG` (define `DEBUG_BUILD`).
  Por tanto las 42 firmas de `vmuapply` (y las demás) no se verifican contra sus
  definiciones en ningún build normal.
- 7 funciones usadas en `vmuapply` no están en `gamefunc_decs.h`:
  `target_laser_on`, `target_laser_off`, `Move_Calc`, `AngleMove_Calc`,
  `door_use_areaportals`, `monster_start_go`, `target_earthquake_restore`.

### 1.4 Cadenas inseguras

- ~106 líneas con `strcpy`/`strcat`/`sprintf`/`vsprintf`/`gets` en `src/`.
- `src/server/` concentra 18 usos en 5 archivos:
  - `sv_init.c`: `strcpy` de `server` a `sv.configstrings[CS_NAME]`/`sv.name`
    (345 y 362 duplican la copia), `sprintf` de `CS_AIRACCEL`, `strcat` sobre
    `msg[32]` en `SV_ClearGamemodeCvar`.
  - `sv_save.c`: construcción de rutas y extensión `.sv2`, copias de cvars.
  - `sv_main.c:122`, `sv_game.c:223`, `sv_cmd.c:206/556` ya tienen chequeos
    previos en la mayoría de los casos, pero conviene uniformar con
    `Q_strlcpy`/`Q_strlcat`.
- También hay usos en `game/` (`savegame_vmubuild.c:327`, `g_utils.c:499`,
  `hud.c:318/334`, `player/client.c:1850`) y en otros subsistemas.

### 1.5 Tests y CI

- No hay `.github/workflows` ni otra configuración de CI.
- No hay suite de tests del engine en `src/`.
- Sí existen verificadores manuales reutilizables:
  - `stuff/experiments/vmulab/`: `verify` y simulador de mundo (codec MKVL/saves).
  - `stuff/experiments/mcmd2lab/`: `verify`, `validate_check`,
    `fanstrip_verify` y targets `smoke`/`fanstrip-check`.
  - `stuff/tools/extra/test_audio_wav/`: `adpcm_tester.c` + `test_runner.py`.
  - `vmu_selftest` en el engine (`src/server/sv_cmd.c:972`,
    `src/server/sv_savevmu.c:1068`, `G_VMU_TestSetup/Verify`).
  - Lints y comprobaciones: `./mkdc lint`, `lint-menu`, `lint-headers`,
    `./mkdc doctor`.

### 1.6 Archivos grandes

- `src/common/collision.c`: 3854 líneas (mayoría herencia Quake II/Yamagi).
- `src/client/menu/ui_main.c`: 3801 líneas.
- Otros: `cl_effects.c` 3090, `g_func.c` 3066, `savegame_vmuapply.c` 2914,
  `cl_screen.c` 2897, `g_misc.c` 2764, `g_items.c` 2753.

---

## 2. Plan por fases

Cada fase se entrega en commits `area: descripción`, compilando la matriz
disponible y sin mezclar refactors no relacionados.

### Fase 0 — Preparación

- [ ] Confirmar que las APIs HAL existentes (`hal_fs.h`, `hal_ram.h`,
      `hal_system.h`, `hal_cpu.h`, `hal_sound.h`, `hal_input.h`,
      `hal_video.h`, `hal_gfx.h`) son los puntos de entrada canónicos.
- [ ] Documentar el contrato en `AGENTS.md` (sección de reglas de backend/HAL)
      cuando el inventario esté cerrado.
- [ ] Guardar baseline de builds: PC64/PC32 debug/release y DC PVR+AICA
      debug/release; anotar si `gldc`/`aldc` están disponibles.
- [ ] Crear un script auxiliar de auditoría (temporal o dentro de `lint/`) para
      reportar:
  - símbolos globales fuertes duplicados entre `.o`;
  - headers/APIs de sistema fuera de `src/backends/`;
  - usos de `#ifdef PLATFORM_*` fuera de backends;
  - usos de `strcpy/strcat/sprintf/vsprintf/gets`.

### Fase 1 — Duplicados y eliminación de `--allow-multiple-definition`

**Objetivo:** enlazar sin el flag y corregir los dos casos con comportamiento
distinto.

- [ ] **F1.1 `Q_fopen` (paso transitorio de frontera)**
  - Implementar `Q_fopen` en `src/backends/filesystem/fs_pc.c` conservando la
    comprobación `stat` de archivo regular de `shared.c` (y usando `IO_FOpen`).
  - Implementar `Q_fopen` en `src/backends/filesystem/fs_dc.c` con el `fopen`
    real actual (documentar por qué no se usa `IO_FOpen` directo: devuelve
    fd desplazado casteado a `FILE*` y los callers usan stdio).
  - Borrar el bloque `Q_fopen` completo de `src/common/shared/shared.c`
    (incluidas ramas `_WIN32`/POSIX/DC).
  - Mantener el prototipo en `shared.h` hasta completar F2 (o moverlo a
    `hal_fs.h` si se decide que es API de filesystem).
  - Verificar que `Q_fopen` no sea llamado con expectativas distintas entre PC y
    DC; anotar excepciones para F2.

- [ ] **F1.2 `qGL_ClearTextureMap`**
  - Eliminar la no-op de `src/backends/video/display/gfx_gl_pc.c:335`.
  - Conservar la implementación real de `src/backends/video/gl/gl_image.c:114`.
  - Usar declaración compartida (p. ej. en `gl/header/local.h` o
    `display/header/hal_gfx.h`) y quitar el `extern` suelto.
  - Revisar el orden de `GFX_Shutdown()` vs liberación de texturas GL para
    evitar doble borrado/uso tras liberar contexto. Probar salida normal de PC.

- [ ] **F1.3 `Display_SwapBuffers` (DC)**
  - En `src/backends/video/display/vid_kos_common.c`, envolver la definición en
    `#ifndef RENDERER_PVR` para que PVR use solo `vid_pvr_dc.c` y GLdc mantenga
    la común.
  - Verificar compilación PVR y GLdc (si está disponible).

- [ ] **F1.4 Quitar el flag y verificar**
  - Borrar `-Wl,--allow-multiple-definition` de `Makefile` (PC y DC).
  - Compilar/enlazar: `pc --arch 64`, `pc --arch 32`, `dc` (PVR+AICA) en
    debug y release; si el contenedor tiene las libs, `gldc`/`aldc`.
  - Re-ejecutar el escáner de duplicados sobre los `.o` de cada variante.
  - Criterio de aceptación: link limpio sin el flag y cero duplicados fuertes
    nuevos en los objetos del proyecto.

### Fase 2 — Backend único para I/O de archivos

**Decisión arquitectónica:** el destino final es que todo el código común use
`IO_*` (`hal_fs.h`) con handles opacos del backend, y **eliminar `Q_fopen` por
completo**. En DC `IO_FOpen` ya resuelve `O_APPEND` y la exclusión del VFS; en PC
`IO_*` envuelve stdio. Los callers no deben mezclar `FILE*` de stdio con `IO_*`
en DC.

- [ ] **F2.1 Backend de log (`clientserver.c`)**
  - Definir API de sink en backend (p. ej. `FS_LogOpen/FS_LogWrite/FS_LogFlush/
    FS_LogClose`, o `Sys_Log*`), implementada en `fs_pc.c`/`fs_dc.c` (o archivos
    nuevos de backend) y usando `IO_*`/`fs_sd` según corresponda.
  - Mantener en `clientserver.c` solo: formateo, ring de diagnóstico, buffer
    temprano, semántica de `logfile/log_sync/log_serial` y callbacks.
  - Eliminar `<kos.h>`, `hal_fs.h` y los 14 `#ifdef PLATFORM_DC` de
    `clientserver.c`.
  - Preservar el comportamiento DC (buffer 4 KiB, sin hilo de fondo, sync solo
    en paths explícitos/fatales/salida, fallback `/sd/quake2/qconsole.log`).
  - Prueba: log normal, `log_sync`, `logflush`, cierre fatal, salida limpia,
    boot desde SD y desde CDI/HW.

- [ ] **F2.2 Config append (`cvar.c`)**
  - Implementar helper único de append de texto (en backend/filesystem) y usarlo
    para `Cvar_WriteVariables` en ambas plataformas.
  - Aceptar un buffer/line callback o hacer que el backend reciba el texto ya
    formateado; construir cada línea con `snprintf` y escribir con `IO_FWrite`.
  - Eliminar `#ifdef PLATFORM_DC` y el include de `hal_fs.h` en `cvar.c`.

- [ ] **F2.3 Stats log (`frame.c`)**
  - Unificar la ruta del archivo de stats (decidir si backend resuelve
    `FS_Gamedir()/stats.log` o si se usa una API `FS_WriteStatsLine`).
  - Usar el handle/IO del backend; eliminar `#ifdef PLATFORM_DC` de `log_stats`.
  - Mover el uso de `ramcast_debug.h` detrás de un wrapper de diagnóstico en el
    backend de RAM/métricas si no es una API pública del wrapper de memoria.
  - Prueba: activar/desactivar `log_stats` en PC y DC, abrir/cerrar archivo,
    contenido igual al actual.

- [ ] **F2.4 Migrar el resto de callers de `Q_fopen`/stdio a `IO_*`**
  - Crear helpers si hacen falta:
    - escritura de texto formateado a buffer + `IO_FWrite`;
    - lectura de línea con buffer acotado (reemplazo de `fgets`);
    - comprobación de tamaño/seek (`IO_FSeek/IO_FTell`);
    - append/truncado con la misma semántica en PC y DC.
  - Migrar por bloques, un commit por grupo:
    - [ ] guardado clásico/servidor: `sv_save.c`, `sv_main.c`, `sv_cmd.c`,
          `sv_entities.c`, `sv_init.c`, `savegame.c`, `g_svcmds.c`;
    - [ ] cliente: `cl_main.c` (demos/stats), `cl_download.c`,
          `cl_parse.c`, `cl_network.c`, `cl_view.c`;
    - [ ] consola/historial: `cl_keyboard.c`, `cl_console.c`;
    - [ ] otros: `common/collision.c`, `editor/ed_json.c`;
    - [ ] `fs_vmu.c` y cualquier caller restante dentro de backends.
  - En cada grupo:
    - sustituir `Q_fopen` por `IO_FOpen` y las operaciones stdio por
      `IO_FRead/IO_FWrite/IO_FSeek/IO_FTell/IO_FClose`;
    - conservar exactamente el formato binario/texto y los mensajes de error;
    - compilar PC y DC en debug/release.
  - Al terminar: eliminar `Q_fopen` de `shared.h` y cualquier resto en
    `fs_pc.c`/`fs_dc.c`.
  - Criterio de aceptación: `grep` de stdio de archivo y `Q_fopen` fuera de
    `src/backends/` = 0 (salvo excepciones documentadas y justificadas).

### Fase 3 — Backends de OS, memoria y CPU; quitar APIs directas

- [ ] **F3.1 `memory.c` → `backends/ram`**
  - Sacar de `src/common/memory.c` los includes `<kos.h>`, `<dc/sq.h>`,
    `<malloc.h>` si no son necesarios en common.
  - Mover el hook `KOS_Stream_InvalidateHunkRing` a una API de HAL/ram
    (p. ej. callback registrado por el backend de stream o función en
    `backends/ram`), sin símbolo weak de KOS en common.
  - Mover `MEM_ZoneRegionTrack/Untrack` (ramas `PLATFORM_PC`) a
    `backends/ram/ram_main.c` o `metrics_ram.c` detrás de `hal_ram`.
  - Verificar `mem_stats`, `mem_regions`, `mem_peaks` y el arranque de mapas en
    16 MB.

- [ ] **F3.2 `shared.c` → CPU HAL**
  - Mover las ramas `PLATFORM_DC` con `shz_inv_sqrtf`/`shz_mag_sqr3f` de
    `VectorNormalize`, `VectorLength`, `VectorLengthSquared` a
    `backends/cpu/arch_sh4.h`/un helper `CPU_*` (o reutilizar el mapeo de
    `arch_sh4.h` si ya existe).
  - Dejar `shared.c` sin `#ifdef PLATFORM_DC/PC` de matemáticas y sin
    `#include <windows.h>`/`<sys/stat.h>`.

- [ ] **F3.3 `cl_diag.c` → backends de FS/SD y display/métricas**
  - Añadir en el backend de filesystem (p. ej. `fs_sd.c`/header) una API para
    consultar montaje/estado de SD (`FS_SD_GetStatus`, stats de `/sd` y
    `/sd/quake2`) sin exponer `stat` ni `errno` de plataforma.
  - Añadir en `backends/video`/métricas una función para stats PVR
    (`pvr_get_stats`, `pvr_mem_available`) ya encapsulada.
  - Eliminar `<dc/pvr.h>`, `<sys/stat.h>` y llamadas directas de `cl_diag.c`.
  - Prueba: `sdinfo`, `sdlog`, `status`, crash report en DC debug y consola PC.

- [ ] **F3.4 Entorno y tiempo → backend de sistema (`hal_system`/`sys_*`)**
  - Añadir `Sys_GetEnv/Sys_SetEnv` y `Sys_LocalTime`/`Sys_Timestamp` (firmas
    concretas a definir en `hal_system.h`) implementadas en `sys_pc.c` y
    `sys_dc.c`.
  - Reemplazar `getenv/setenv` en `cl_main.c` (`CL_Setenv_f`).
  - Reemplazar `time/localtime` en `cl_console.c`, `sv_save.c`, `g_misc.c`,
    `engine_cvar.c` (qport puede usar tiempo/RNG del backend; conservar
    comportamiento esperado).
  - Añadir fallback/no-op en DC para comandos solo-PC si corresponde.

- [ ] **F3.5 `collision.c` → API de memoria sin `#ifdef`**
  - Exponer `MEM_RegionClear`/`MEM_RegionCreate` como no-op en la capa común
    para plataformas sin métricas, o mediante macro/inline en `hal_ram.h`.
  - Quitar los `#ifdef PLATFORM_PC` de `collision.c`.

- [ ] **F3.6 `sound.c` → capacidades del backend de sonido**
  - Sacar la lógica AICA/SFXStream (voces, streams >65534 samples, formato
    4-bit nativo, etiquetas de stats) a una interfaz de capacidades del backend
    (`SND_BackendCaps` / funciones `SND_*`), implementada en `aica/` y en el
    backend OpenAL/ALDC.
  - Dejar en `sound.c` solo la lógica común del motor de sonido.
  - Eliminar los `#ifdef PLATFORM_DC/PLATFORM_PC` de `sound.c` que sean de
    backend, no de producto.
  - Prueba: SFX corto/largo, música, streaming, stats, cambio de mapa,
    `s_*` cvars en PC/DC.

- [ ] **F3.7 `sv_savevmu.c` / `ui_main.c` / `cl_effects.c` (revisión de ifdefs)**
  - Clasificar cada `#ifdef PLATFORM_DC/PC` restante fuera de backends como:
    - **(a) mover a backend/capacidad** si toca API de sistema o duplica lógica;
    - **(b) permitido como diferencia de producto/UI** y documentarlo.
  - `sv_savevmu.c`: evaluar si los 6 bloques pueden ir detrás de una API
    `FS_VMU_*` común con no-op PC.
  - `ui_main.c`: preview PC y scan async VMU pueden quedar como UI si llaman
    solo a APIs de engine/FS_VMU; no mover estética a backend.
  - `cl_effects.c`: límites de partículas DC/PC son tuning; dejar.
  - `savegame.c`: `OSTYPE_1`/`ARCH_1` son strings de compatibilidad de saves;
    simplificar si se puede usar `YQ2OSTYPE`/`YQ2ARCH` sin romper saves viejos.

### Fase 4 — Externs de VMU y verificación de firmas

- [ ] Crear un header para las funciones del juego usadas por los saves VMU
      (p. ej. `src/game/header/vmu_funcs.h`) o incorporarlas a
      `src/game/header/local.h` (todos los `.c` del juego ya lo incluyen).
- [ ] Incluir explícitamente las 7 funciones que faltan en
      `gamefunc_decs.h`: `target_laser_on`, `target_laser_off`, `Move_Calc`,
      `AngleMove_Calc`, `door_use_areaportals`, `monster_start_go`,
      `target_earthquake_restore` (y cualquier otra usada por los VMU).
- [ ] Eliminar los bloques `extern` manuales de `savegame_vmuapply.c` (42),
      `savegame_vmubuild.c` (8) y `savegame_vmu.c` (3); incluir el header común.
- [ ] Verificar que los `.c` que definen esas funciones ven el mismo header y
      que no hay conflictos de tipos en debug/release.
- [ ] Opcional: añadir a un target debug `-Wmissing-prototypes` (o una lista de
      warnings) para detectar futuras funciones sin declaración.
- [ ] Prueba: compilar PC/DC, ejecutar `vmu_selftest` y roundtrip de guardado.

### Fase 5 — Endurecer cadenas inseguras

- [ ] **F5.1 Servidor primero** (`src/server/`):
  - `sv_init.c`: sustituir `strcpy` de `server` a `configstrings`/`sv.name` por
    `Q_strlcpy` (eliminar la copia duplicada de `sv.name` en 345/362 si es
    redundante sin cambiar efecto), `sprintf` de `CS_AIRACCEL` por
    `Com_sprintf`/`snprintf`, `strcat(msg, name)` de
    `SV_ClearGamemodeCvar` por `Q_strlcat` con tamaño explícito.
  - `sv_save.c`: construir `name/name2` con `Com_sprintf`/`Q_strlcpy` y
    comprobar longitudes antes de recortar la extensión `.sv2`; copias de cvars
    con `Q_strlcpy`.
  - `sv_main.c`, `sv_game.c`, `sv_cmd.c`: cambiar los `strcpy` ya acotados por
    `Q_strlcpy` para uniformidad.
  - Criterio: cero `strcpy/strcat/sprintf` sin bound en `src/server/`.
- [ ] **F5.2 Resto del engine**:
  - `game/`: `savegame_vmubuild.c:327` (`spawnpoint`), `g_utils.c:499`,
    `hud.c:318/334`, `player/client.c:1850`; revisar `savegame.c`,
    `g_svcmds.c`.
  - `client/`: `cl_console.c`, `cl_keyboard.c`, `cl_main.c`,
    `cl_download.c`, `cl_parse.c`, `cl_view.c`, `cl_screen.c`; `backends/`
    solo donde sea código de API/archivo.
  - Revisar cada reemplazo por truncado/errores: no perder datos silenciosamente
    en rutas/configs; donde el truncado cambie comportamiento, loguear error.

- [ ] **F5.3 Lint de cadenas**
  - Añadir `stuff/tools/python/lint/unsafe_c.py` (o equivalente) que detecte
    `strcpy`, `strcat`, `sprintf`, `vsprintf`, `gets` en `src/**/*.c`.
  - Integrar en `./mkdc lint` con allowlist inicial de las líneas existentes;
    el CI falla si aparece una nueva sin justificar.
  - Bajar la allowlist por fases hasta dejar vacío `src/server/` y, si se
    puede, el resto.

### Fase 6 — Tests automáticos y CI

- [ ] **F6.1 Comando local `./mkdc ci`**
  - Implementar en `stuff/tools/python/` un comando que ejecute:
    - `python3 -m compileall stuff/tools/python`;
    - `./mkdc lint`, `lint-menu`, `lint-headers`;
    - auditoría de duplicados y de APIs de sistema fuera de backends;
    - `vmulab`: `verify` + simulador de mundo;
    - `mcmd2lab`: `verify`/`validate_check`/`fanstrip-check` con fixtures
      pequeños propios;
    - `test_audio_wav`: `adpcm_tester` + `test_runner.py`;
    - tests de cookers Python con fixtures sintéticos (WAL/PNG/ADPCM/MD2/
      MCBSP mínimos) y comparación contra hashes dorados;
    - si hay contenedor/entorno: build PC/DC debug+release.
  - Debe devolver código de salida distinto de 0 ante cualquier fallo.

- [ ] **F6.2 Fixtures y tests de guardado/carga**
  - Reutilizar `stuff/experiments/vmulab` para roundtrip de `MKVL/MKLU`,
    corrupción, presupuesto de bloques y casos límite; documentar como
    `test` de referencia.
  - Añadir tests de regresión para los bugs ya corregidos (p. ej. `vmuapply`
    drops/toggles/estilos, `sed` seed DPCM de RoQ si aplica).
  - No incluir assets con copyright en fixtures.

- [ ] **F6.3 Workflow de CI**
  - Añadir `.github/workflows/ci.yml` con job de host (Python/lints/labs que no
    requieren KOSAIO) y, si se dispone de imagen/runner con KOSAIO, job de
    compilación PC+DC y link sin `--allow-multiple-definition`.
  - Publicar/consumir una imagen o pasos reproducibles para que el job de
    compilación no dependa de un contenedor local mágico.
  - `./mkdc ci` debe ser el mismo punto de entrada usado por CI y por
    desarrolladores.

### Fase 7 — Archivos grandes (oportunista, no bloqueante)

- [ ] No hacer refactor masivo por número de líneas.
- [ ] `collision.c`: mantener el core Quake II; si se toca, extraer solo las
      adiciones Makroncast (carga MCBSP) a `collision_mcbsp.c` con commit
      separado y verificación de checksum/carga de mapas.
- [ ] `ui_main.c`: separar por responsabilidad solo si el cambio en curso toca
      una zona claramente separable (p. ej. menú VMU vs base); no mover
      funciones sin pruebas.
- [ ] Cualquier split debe ser mecánico, sin cambio de comportamiento, y
      compilado en PC/DC + smoke de menús.

### Fase 8 — Guardrails y limpieza final

- [ ] Ampliar `./mkdc lint` para rechazar:
  - headers de plataforma fuera de `src/backends/`;
  - llamadas de sistema/I/O directas fuera de `src/backends/`;
  - nuevos `strcpy/strcat/sprintf` sin allowlist;
  - nuevos `#ifdef PLATFORM_*` en `common/` que no sean de producto permitido
    (reportar, no necesariamente fallar al inicio).
- [ ] Actualizar `AGENTS.md` con la regla de frontera HAL/backend y la lista de
      APIs permitidas; actualizar `docs/` si cambia el setup o alguna API.
- [ ] Confirmar que `-Wl,--allow-multiple-definition` no está en `Makefile` y
      que todos los backends compilan/enlazan en las variantes disponibles.
- [ ] Revisar `git grep` de TODO/FIXME nuevos y dejar el plan marcado.

---

## 3. Orden recomendado de entrega

1. **F1** (duplicados + quitar flag): bajo riesgo, arregla bug real de
   `qGL_ClearTextureMap` y valida la matriz de link.
2. **F4** (externs VMU): cambio pequeño y elimina riesgo de firmas desync.
3. **F2** (I/O a `IO_*`): mayor volumen; empezar por log/config/stats y luego
   saves/demos/cliente.
4. **F3** (OS/memoria/CPU/sonido): por bloques independientes; `memory.c` y
   `cl_diag.c` primero, `sound.c` al final por riesgo funcional.
5. **F5** (cadenas): servidor primero; luego resto.
6. **F6 y F8** (CI + lint/guardrails): en paralelo desde F1, y cerrar con
   allowlist vacía o justificada.
7. **F7** (archivos grandes): solo cuando surja un cambio que lo justifique.

Commits sugeridos (uno por unidad revisable):

- `fs: move Q_fopen into platform backends`
- `gl: keep only the real qGL_ClearTextureMap implementation`
- `display: avoid duplicate DC Display_SwapBuffers`
- `build: drop --allow-multiple-definition`
- `log: move qconsole sink to filesystem backend`
- `cvar: unify archived config append through backend`
- `stats: route log_stats writes through backend`
- `fs: migrate server/client file I/O to IO_*` (por subgrupos)
- `ram: move KOS hooks and mem regions into ram backend`
- `diag: move SD stat and PVR stats into backends`
- `sys: add env and local-time HAL helpers`
- `sound: expose backend capabilities to sound engine`
- `game: centralize VMU game function declarations`
- `server: replace unbounded string copies`
- `ci: add ./mkdc ci and GitHub workflow`
- `lint: guard backend boundaries and unsafe string APIs`

---

## 4. Matriz de verificación

Por cada fase que toque compilación o comportamiento:

```sh
# PC
./mkdc pc --arch 64
./mkdc pc --release --arch 64
./mkdc pc --arch 32
./mkdc pc --release --arch 32

# DC (variantes disponibles en el contenedor)
./mkdc dc
./mkdc dc --release
# si el contenedor tiene GLdc/ALDC:
./mkdc dc --rend gldc --snd aica
./mkdc dc --rend gldc --snd aldc
./mkdc dc --snd aldc
./mkdc dc --snd off

# Verificaciones estáticas
./mkdc lint
./mkdc lint-menu
./mkdc lint-headers
./mkdc doctor
```

Verificación específica de fronteras:

- Escanear objetos linkados con `nm` y confirmar 0 duplicados fuertes.
- `grep` fuera de `src/backends/` de:
  - `#include <(kos|dc/|windows|sys/stat)`;
  - `Q_fopen`, `fopen`, `stat(`, `getenv`, `setenv`, `time(`, `localtime(`;
  - `strcpy`, `strcat`, `sprintf`, `vsprintf`, `gets`.
- `./mkdc ci` verde.

Pruebas manuales/HW por área:

- Arranque PC (`./mkdc runpc`) y salida limpia; `qconsole.log` se cierra y
  `GFX_Shutdown` no rompe.
- DC loose-SD y CDI: boot, mapa, guardado/carga VMU, música, cinemática,
  cambio de mapa, `logflush`/`sdinfo` en debug.
- `vmu_selftest` en DC debug; `vmulab` y `mcmd2lab` en host.
- Sonido: SFX corto, SFX largo (>65534 samples), música, streaming y stats.

---

## 5. Riesgos y mitigaciones

| Riesgo | Mitigación |
|---|---|
| `IO_*` en DC usa `FILE*` falso (fd+1); mezclar con stdio rompe | Migrar cada archivo completo a `IO_*`; no mezclar; tests de lectura/escritura/append/seek en DC |
| `O_APPEND` de libkosfat rechaza writes en append | Mantener la emulación de append de `IO_FOpen` y probar `Cvar_WriteVariables`/log en DC |
| Cambiar `Q_fopen` de PC pierde el chequeo de archivo regular (#394) | Conservar el `stat` en `fs_pc.c` al moverlo; test abrir directorio debe fallar |
| `qGL_ClearTextureMap` real puede borrar texturas en mal orden | Revisar lifecycle GL/shutdown y probar salida PC; si hay problemas, liberar con contexto aún vivo |
| Quitar `--allow-multiple-definition` destapa duplicados en variantes no compiladas | Escanear todas las variantes disponibles; si aparece duplicado de librería externa KOS, documentar y aislar; no volver a poner el flag global |
| Cambios de log rompen timing SD/SCIF | Mantener buffer/thread/sync semántica actual; probar en hardware antes de cerrar F2.1 |
| Refactor de `sound.c` altera reproducción/voces | Hacerlo al final, por capacidades pequeñas, con A/B de hardware/métricas |
| Lint de strings bloquea demasiado | Allowlist inicial exacta por línea; reducir por commits; nunca ignorar nuevas apariciones |
| `ui_main.c`/`collision.c` splits rompen herencia | Solo splits mecánicos con trigger claro; compilación y smoke en cada commit |

---

## 6. Estado

Ejecutado el 2026-12-30:

- [x] Auditoría inicial completada (duplicados, stdio/APIs, VMU externs,
  strings, tests, archivos grandes).
- [x] Fase 0 — Preparación.
- [x] Fase 1 — Duplicados y `--allow-multiple-definition` eliminado;
  `Q_fopen` ya no existe; `qGL_ClearTextureMap` conserva la implementación
  real; `Display_SwapBuffers` queda separado por renderer.
- [x] Fase 2 — Todo el I/O de archivos del engine usa `IO_*`/`FS_Log*`;
  sin stdio directo fuera de backends.
- [x] Fase 3 — OS/memoria/CPU/sonido tras HAL/bridge; `memory.c`, `shared.c`,
  `cl_diag.c`, `cl_main.c`, `time/localtime`, `FS_SD_ProbePath`,
  `Metrics_PVRFrzEmit`, regiones y capacidades de sonido movidas a backend.
  Los `#ifdef PLATFORM_*` restantes fuera de backends son producto/UI o
  diagnóstico y los reporta `./mkdc lint` (sin APIs de sistema dentro).
- [x] Fase 4 — Externs VMU centralizados en `src/game/header/local.h`.
- [x] Fase 5 — Cero `strcpy/strcat/sprintf/vsprintf/gets` crudos en `src/`;
  `COM_DefaultExtension` con tamaño; guardrail en `lint/guardrails.py`.
- [x] Fase 6 — `./mkdc ci` + `.github/workflows/ci.yml`; tests sintéticos
  Python, `vmulab`, `mcmd2lab --self`, `adpcm_tester`; `–build` opcional
  para PC64/DC.
- [ ] Fase 7 — Archivos grandes (oportunista; no iniciado por diseño).
- [x] Fase 8 — Guardrails en `./mkdc lint`, reglas de frontera en
  `AGENTS.md`, `--allow-multiple-definition` fuera de `Makefile`.

Verificación local ejecutada: `./mkdc pc --arch 64`, `--release --arch 64`,
`--arch 32`, `--release --arch 32`, `./mkdc dc`, `./mkdc dc --release`,
`./mkdc lint`, `./mkdc lint-headers`, `./mkdc ci`; escaneo `nm` de
duplicados fuertes = 0 en PC64 debug y DC debug/release (PC32 solo muestra
los thunks PIC `__x86.get_pc_thunk.*` del compilador). Pendiente de
pruebas manuales/HW por el usuario.
