# Plan: ramcast (optimización + integración), reservas de memoria y análisis de hilos

Fecha: 2026-12-15 (actualizado 2026-12-17)
Estado: **Fase 0 RESUELTA en ramcast** (`554b40c`, unlock en éxito);
cambios de presión de memoria DC **ya commiteados** (`61cb09a3`, más
`19f1159b` e9b0be0d/etc.), **pendientes de validación en HW**; resto de
fases pendiente.
Alcance: Makroncast (`src/`), ramcast (`/home/daniel/Documents/projects/ramcast`),
KallistiOS (`/home/daniel/Documents/projects/reference/KallistiOS`),
sh4zam (`/home/daniel/Documents/projects/reference/sh4zam`).
Este documento es el plan de trabajo; los cambios de código citados son de
los commits del proyecto, no de este documento.

### Actualización 2026-12-17

- **ramcast**: `554b40c fix: release managed lock on successful allocation`
  añade `MANAGED_UNLOCK()` antes del `return ptr;` de
  `Mem_AllocTaggedInternal()` (`src/managed.c:216`). La lib del sysroot KOS
  coincide con la del repo (`md5 42695398...`, 16-dic 03:20). **Sigue sin
  añadirse el test PC multihilo** de regresión; el resto de tareas de
  ramcast (Mem_Copy/sh4zam, `RAMCAST_INTERNAL_KB`, MemStats ABI, hooks
  debug, etc.) siguen pendientes.
- **Makroncast memoria**: `61cb09a3` commitea `fs_load_scratch` 128 KiB a
  StaticPool, quita `audio_mix` 64 KiB en DC, `pvr_failed` a hashes 4 KiB,
  comparte scratch estático/dinámico de lightmaps PVR (ahorra 64+32 KiB de
  zone) y añade wrappers `MEM_*Emit`. `19f1159b` añade `s_music_iothread`
  **default 0**: el I/O de música vuelve al hilo de juego; el hilo dedicado
  (y su stack de 16 KiB en StaticPool) solo existe con cvar=1. Sigue
  pendiente re-medir HW (`mem_peaks`, `mem_buffers static`) y las fases
  2/3/4/5.
- **sh4zam**: `reference/sh4zam` está en `aaa10ea` (15 commits sobre
  `f82f2d5`); el sysroot KOS sigue con headers de `f82f2d5` (sin
  `shz_cdefs_sh4.inl.h`), aunque la lib del sysroot es nueva (16-dic).
  Ver 1.5.
- **Pendientes de análisis previos**: el bug PVR del beam 3D (`r_laser_2d 0`,
  XMTRX clobber) sigue presente en `pvr_alias.c:1592-1601`; `NDEBUG` sigue
  ausente en release; gate `SHZ_VERSION` sigue en 0.10.0; `Mem_CopySQ` sigue
  con `src & 31`; `PerpendicularVector` sigue con `fabs` double y
  `cl_tempentities.c` con `atan2/sqrt/ceil/floor` double; `sv_init.c` (sin
  commitear) amplía el workaround `memset` a `svs.clients`/`client_entities`.
  `IA/PLAN-bss-optimization.md`, `IA/PLAN-flares-v2-ram.md` y
  `IA/plan-sh4zam-0.11-sweep.md` están movidos a `IA/archivado/`.

---

## 0. Resumen ejecutivo

Hallazgo más importante, bloqueante para cualquier medición fiable:

1. **RESUELTO — ramcast `Mem_AllocTaggedInternal()` no hacía `MANAGED_UNLOCK()` en el
   camino de éxito** (`ramcast/src/managed.c:12` tomaba el lock; `:212` hacía
   `return ptr;` sin soltarlo). En PC el mutex recursivo hacía que el mismo hilo
   funcionara, pero cualquier otro hilo que asignara se bloqueaba para siempre
   (reproducido con el `libramcast_pc.a` viejo: deadlock, timeout rc=124). En
   Dreamcast `RAMCAST_LOCK()` deshabilita IRQs (`SR |= 0xF0`, `IMASK=15`) y el
   depth del lock no volvía a 0, dejando el SR del hilo de juego con
   interrupciones enmascaradas. **Fix aplicado en el commit `554b40c`**
   (`src/managed.c:216`, `MANAGED_UNLOCK()` antes del `return ptr;`); la lib
   del sysroot KOS (`md5 4269539874075e335c54641a4b5c754b`, 16-dic 03:20)
   coincide con `ramcast/lib/libramcast_dc.a`. Falta el test PC multihilo de
   regresión en `tests/`.

2. **Presión de memoria**: el ManagedHeap (2.5 MiB) estaba al límite (pico
   power2/load_end ~2557/2560 KiB en la medición 2026-12-12). Los cambios de
   `61cb09a3` (16-dic) ya están commiteados: `fs_load_scratch` 128 KiB a
   StaticPool, `audio_mix` 64 KiB fuera de DC, `pvr_failed` a hashes 4 KiB, y
   scratch de lightmaps PVR estático/dinámico compartido (64+32 KiB menos de
   Zone) ⇒ **~224 KiB menos de Zone** (~2557 → ~2333/2560 si el baseline
   aplica, pendiente de medir). El stack de música 16 KiB solo se asigna si se
   activa `s_music_iothread` (default 0 desde `19f1159b`). Hay que validar en
   HW `mem_peaks`/`mem_buffers static` y vigilar el margen de StaticPool
   (~512 KiB, bump-only).

3. **Hilos**: la teoría de la otra IA es correcta. El hilo kernel bloqueado en
   `thd_join()` no está en `run_queue`, no consume CPU ni afecta al scheduler;
   quitar el hilo dedicado ahorra ~32 KiB de stack + ~1–2 KiB de `kthread_t`/TLS,
   no FPS. Unificar con stack de kernel de 128 KiB costaría +32 KiB netos frente
   al modo actual (64 KiB kernel stack + 32 KiB heap stack = 96 KiB vs 128 KiB),
   y además el modo unificado ya fue rechazado en HW por artefactos PVR/lightmap/
   cinemática a FPS y contadores PVR idénticos (`b21fcbbb`). No unificar.
   Actualización: `19f1159b` deja el I/O de música en el hilo de juego por
   defecto (`s_music_iothread=0`), así que el hilo de música ya no está activo
   por defecto; el opt-in 1 lo recrea con stack en StaticPool.

4. **Calidad de la integración**: buena base (islas O(1), Hunk bump, MCBSP
   streamed, buffers nombrados, wrap de terceros). Riesgos a corregir: mismatch
   de ABI de `MemStats` en `hal_ram.h` (latente), acoplamiento tag→isla para
   `TAG_MAP`/`TAG_GLOBALS`, hooks de debug en camino caliente release, doble
   lock en `Mem_AllocTagged`, y first-fit lineal bajo IRQ-off en heaps con
   muchos bloques.

5. **sh4zam memoria**: la referencia local ya está en `aaa10ea` (15 commits
   sobre `f82f2d5`, sigue declarando 0.11.0), pero los **headers del sysroot
   KOS siguen siendo los de `f82f2d5`** (falta `shz_cdefs_sh4.inl.h`); hay que
   rebuild/install de sh4zam en KOSAIO (la lib del sysroot sí es nueva, 16-dic).
   Makroncast/ramcast sólo aprovechan `shz_memset8` (zero), `shz_memmove` y
   `shz_memcpy32` en `dc_mem_copy_sq`; `Mem_Copy`/`ramcast_mem_copy_fast` sigue
   siendo `memcpy` de newlib y `Mem_CopySQ` exige `src & 31` en vez de `& 7`.
   Ojo: `shz_memcpy32` es la ruta cacheada (no SQ), y `shz_sq_memcpy32` es la
   ruta SQ para VRAM/TA; no confundirlas. Además los builds release no definen
   `-DNDEBUG`, por lo que los `assert()` de sh4zam siguen activos (la referencia
   nueva añade asserts FPSCR.SZ a las rutinas de memoria).

---

## 1. Hallazgos detallados

### 1.1 Ramcast: rendimiento y optimización

#### Fortalezas (mantener)

- Islas bump O(1) (`Mem_IslandAlloc`), sin metadatos por bloque, alineación 32 B.
- Heap gestionado con bloques de 32 B, split/coalescing inmediato.
- First-fit por defecto: decisión tomada tras medir que el híbrido next-fit
  fragmentaba el heap de 2.5 MiB de Makroncast en el pico de precache
  (`fb5c988`; bench HW documentado en `tests/dreamcast/test_heap_bench.c`).
- Operaciones SQ/sh4zam (`Mem_ZeroSQ`, `Mem_Set32`, `Mem_Set`, `Mem_Move`,
  `Mem_CopySQ`) y manejo de head/tail no alineado en `dc_mem_zero_sq`.
- Separación limpia base/debug/wrap, weak stubs para debug.

#### Oportunidades de optimización (después del fix crítico)

1. **Hooks debug llamados siempre en alloc/free**
   - `src/managed.c` llama a `ramcast_debug_fill_init`,
     `ramcast_debug_canary_set`, `ramcast_debug_track_alloc` (alloc) y
     `canary_verify`, `track_free`, `fill_dead` (free) aunque no se enlace el
     companion debug.
   - Con `WITH_RAMCAST_DEBUG=no` enlazan stubs débiles de `src/debug_stubs.c`:
     ~5–6 llamadas extra por alloc+free en el camino caliente SH-4.
   - Propuesta: gatear con `if (RAMCAST_UNLIKELY(ramcast_dbg_flags))` o compilar
     variante release sin hooks. Bajo riesgo, API intacta.

2. **Doble lock y búsqueda lineal de isla en `Mem_AllocTagged`**
   - Todo tag ≠ `RC_TAG_NONE` llama a `ramcast_find_island_by_tag()` (lock +
     recorrido de lista + unlock) y después a `Mem_AllocTaggedInternal()` (otro
     lock + `Mem_Set` si es calloc).
   - En Makroncast casi todos los `Z_Malloc`/`Z_TagMalloc` usan tags sin isla
     (`TAG_VAR`, `TAG_UI`, `TAG_CLIENT`, `MK_TAG_GAME`, ...): se paga doble
     critical section y barrido de 3 islas por alloc.
   - Propuesta: tabla directa tag→isla, bitmask/rango de tags de isla, o API
     `Mem_AllocManagedTagged` para el caso seguro de heap gestionado.

3. **First-fit lineal bajo IRQ deshabilitado**
   - Bench HW: first-fit 5–330x más lento que next-fit en churn; peor caso
     ~476 µs/op con 8000 bloques vivos (`test_heap_bench.c`). El barrido ocurre
     con `RAMCAST_LOCK()` (IRQ-off en DC), lo que puede añadir latencia a
     sonido/PVR/scheduler.
   - No volver a next-fit puro sin resolver la fragmentación que rompió cargas.
   - Propuesta: medir primero bloques escaneados por alloc en Makroncast real;
     luego evaluar listas segregadas por tamaño (bins) manteniendo first-fit/
     best-fit dentro del bin, o best-fit sólo para grandes con preservación de
     cola contigua. Mantener islas O(1).

4. **`RAMCAST_INTERNAL_KB = 32` sobredimensionado en release**
   - `src/core.c:35-44`; medido en Makroncast: Internal usado 0–1 KiB.
   - En release sin tracker, 8 KiB (o 4–8 KiB) basta; devuelve ~24 KiB al Hunk.
   - OJO: el companion debug con tracker completo necesita ~192 KiB en DC /
     ~320 KiB en PC (configurar 512 KiB). Mantener 512 sólo para builds con
     `WITH_RAMCAST_DEBUG=yes`; en 16 MB eso come ~480 KiB del pool.

5. **Arrays de batch en stack**
   - `Mem_FreeTag`: `void *ptrs[512]` = 2 KiB en DC.
   - `Mem_EraseTag`: 4 arrays × 512 = **8 KiB de stack** en DC (no usado hoy en
     Makroncast). Con game stack de 32 KiB y pico 21 KiB es un footgun si se
     llama en profundidad. Propuesta: bajar batch o buffers estáticos.

6. **`dc_mem_zero_sq` no recarga SQ por burst**
   - `sq.c:36-45` escribe d[0..7]=0 una vez antes del bucle; `dc_mem_set32_sq`
     y `dc_mem_copy_sq` sí recargan por burst (comentario explícito de que la
     cola debe ser válida en cada PREF). Verificar si es intencional/seguro en
     HW o unificar patrón por precaución (lo usan EraseTag/EraseIsland).

7. **Helpers muertos/genéricos**
   - `MEM_Upload8to16` y `MEM_CopyVRAM` en `ramcast.c` son bucles escalares/
     memcpy aunque el HAL los anuncia optimizados SH-4. Sin callers actuales.
   - `MEM_Copy` usa memcpy; `Mem_Move` usa shz_memmove; `CPU_Memcpy32` usa
     `Mem_CopySQ` para >=64 B alineados. Revisar si aparece hotspot real.

8. **Detalles menores**
   - `Mem_BufferCreate` hace append O(n) a la lista de buffers (n pequeño).
   - `Mem_GetStats`/`Mem_GetTagStats` barren heap+islas bajo lock; en debug
     `metrics_ram.c` los llama varias veces por frame (ver 1.2).
   - `RAMCAST_ERROR` compilado como no-op con logging off; revisar que ningún
     camino de corrupción continúe asumiendo estado válido.

### 1.2 Integración ramcast ↔ Makroncast

#### Correcto

- `ram_main.c`: `StaticPool` tag `TAG_GLOBALS`, `HunkPool` tag `TAG_MAP`,
  dimensionado del Hunk contra `ramcast_pool_total` auditado (no 16 MB
  nominales), márgenes y fallback comprobados.
- Hunk: `Hunk_Begin_f`/`Hunk_Alloc_f`/`Hunk_End_f` mapean bien a isla bump;
  `Hunk_Alloc_f` alinea 32 B y cero-rellena (los loaders MCBSP/colisión
  dependen de campos scratch a cero).
- Invalidación correcta de `fatpvs`/`pvs_decompressed` antes de cada
  `Mem_ClearIsland(hunk_island)` (`collision.c`, `sv_main.c`).
- `wrappers.c`: terceros a `TAG_LIBS` + fallback cinema→hunk; `__wrap_free`
  trata punteros de isla como no-op; `__wrap_realloc` devuelve NULL para islas.
- Layout/mediciones documentados en `IA/desglose-zone-hunk-2026-12-12.md`.

#### Problemas y riesgos

1. **RESUELTO: faltaba `MANAGED_UNLOCK()` en éxito de alloc**
   - Antes: `ramcast/src/managed.c:12` lock; `:212` return sin unlock;
     `:14`, `:27`, `:171` sí desbloqueaban en errores.
   - PC: deadlock entre hilos (reproducido con la lib vieja: hilo 2 bloqueado
     en `Mem_Alloc`, timeout rc=124).
   - DC: `RAMCAST_LOCK` deshabilita IRQ (`SR |= 0xF0`) y `ram_irq_depth` quedaba
     >0; el SR restaurado del hilo de juego mantenía `IMASK=15`. Podía parecer
     que el juego avanza porque el scheduler cambia de contexto en `thd_pass`
     y otras hebras restauran su SR, pero es incorrecto y contamina
     rendimiento/audio/timers (en particular el hilo de música/libkosfat).
   - **Arreglo aplicado en `554b40c`** (`src/managed.c:216`, `MANAGED_UNLOCK()`
     antes de `return ptr;`); libs `libramcast_dc.a`/`pc*` reconstruidas e
     instaladas en el sysroot (`md5 4269539874075e335c54641a4b5c754b`).
   - **Falta** el test PC multihilo de regresión en `tests/` y la re-medición
     HW del SR/IRQ y audio/música con el fix.

2. **ABI mismatch de `MemStats` (latente)**
   - `src/backends/hal_ram.h:8-16`: 7 campos.
   - `ramcast/include/ramcast/memory.h:13-25`: 9 campos
     (`total_reserved`, `largest_free_block` extra).
   - `ramcast.c` define `MEM_GetTagStats` con el `MemStats` de ramcast; un
     caller que incluya `hal_ram.h` le pasa un struct de 7 campos:
     `memset(..., 0, sizeof(*stats))` sobrescribe 8 B (32-bit) / 16 B (64-bit)
     fuera del struct. Hoy no hay callers de `MEM_GetTagStats` en Makroncast
     (sólo wrapper), pero es una bomba de tiempo.
   - Propuesta: igualar `hal_ram.h` a `ramcast/memory.h` o retirar
     `MEM_GetTagStats` del bridge si no se usa.
   - También `mem_island_t`/`mem_type_t` duplicados (`void*`/enum) entre ambos
     headers; coinciden en ABI pero conviene limpiar.

3. **Acoplamiento tag→isla peligroso**
   - `Mem_AllocTagged(size, tag)` enruta a isla bump por coincidencia de tag;
     si la isla se llena, cae en silencio al managed heap; punteros de isla no
     se pueden liberar con `Mem_Free` y `Mem_Realloc` devuelve NULL.
   - `HunkPool` tiene tag `TAG_MAP` (`RAM_TAG_USER_BASE+3`) y `StaticPool`
     `TAG_GLOBALS` (`+20`). Hoy no hay `Z_TagMalloc(..., TAG_MAP)`; el único
     `TAG_GLOBALS` es el stack del hilo de música (`kos_stream.c:567`,
     intencional y con gestión de fallback). Pero un futuro `Z_TagMalloc(...,
     TAG_MAP)` acabaría en Hunk, `Z_Free` sería no-op y
     `Z_FreeTags(TAG_MAP)` limpiaría la isla Hunk entera.
   - Propuesta: tags internos reservados para islas (que no colisionen con tags
     de juego) o asignación explícita a isla/flag; al menos documentar y testear.
   - `MEM_GetIslandUsed(TAG_MAP)` suma isla **y** bloques managed con ese tag;
     si hubiera fallback, stats y capacity/free se confunden.

4. **`MEM_Free` sobre isla es no-op silencioso**
   - Documentado y usado deliberadamente en `FS_LoadFile` (fallback scratch),
     `music_thread_stack_free`, paleta. Cuidado con `Z_Free` accidental sobre
     buffers de `StaticPool`/`Hunk`: no libera y no avisa en release.
   - Regla: buffers de isla sólo con handle + `Mem_BufferDestroy` o
     `Mem_ClearIsland`.

5. **`metrics_ram.c` escanea heap completo varias veces por frame (debug)**
   - `MEM_PublishMetrics()` llama a `Mem_GetIslandUsed/Capacity(TAG_GLOBALS)`,
     `Mem_GetManagedUsed/Capacity`, `Mem_GetIslandUsed(TAG_MAP)`,
     `GetUsedByTag(TAG_MODEL)`... cada uno recorre islas y todos los bloques
     bajo lock; además se ejecuta cada frame con `ENABLE_METRICS=1`.
   - Propuesta: una sola pasada/snapshot por frame o cachear valores.
     Release no lo compila, pero afecta a diagnósticos HW.

6. **Otros**
   - `Hunk_Alloc_f` (`memory.c:58-69`): mensaje de error habla de
     “FRAGMENTATION” aunque la isla bump sólo falla por falta de espacio.
   - `Hunk_Alloc_f` hace `Mem_Zero(ptr, aligned)` en cada alloc; seguro para
     los loaders actuales pero cuesta ancho de banda en carga de mapa. No
     cambiar sin separar APIs/auditar callers.
   - `MEM_Upload8to16`/`MEM_CopyVRAM` no usados y no optimizados.
   - Comentarios desactualizados: `main_dc.c` aún menciona “64 KB heap stack”
     en el comentario de cabecera; `ram_main.c` comenta “margen cortado a 8 KB”
     pero `HUNK_MARGIN` es 1 KiB.

### 1.3 Reservas de memoria

Layout DC 16 MB (`ram_main.c`, tier `<= 16 MB`):

| Pieza | Tamaño | Notas |
|---|---:|---|
| KOS + ELF + drivers (< sbrk(0)) | ~2464 KiB | constante, fuera del pool |
| Internal ramcast | 32 KiB | reservado del top del pool; usado 0–1 KiB medido |
| StaticPool (`TAG_GLOBALS`) | 512 KiB | bump-only; buffers persistentes + stacks |
| ManagedHeap | 2560 KiB (2 MiB + 512 KiB) | malloc/free/tags; el más tensionado |
| HunkPool | resto (~10734 KiB) | bump por mapa |
| Headroom KOS (`KOS_HEADROOM_KB=16` + 64 KiB stack kernel) | 80 KiB | encima de `_arch_mem_top - stack_margin` |

Mediciones HW de referencia (2026-12-12, binario anterior a los cambios sin
commitear):

| Sesión | Zone /2560 | Hunk /10734 | Global /512 |
|---|---:|---:|---:|
| menú | 2151 | 0 | 413 |
| base1 | 2432 | 5900 | 413 |
| power2 + `give all` | 2543 | 10324 | 413 |
| power2 load_end (addendum posterior) | **2557** | — | — |

Lectura:

- **Zone es el cuello de botella**: 3 KiB libres en power2 load_end.
- **Hunk** deja ~410 KiB de aire en power2.
- **Internal** desperdicia ~29–31 KiB.
- **StaticPool** tras los cambios ya commiteados está en el límite; verificar
  en HW (`mem_buffers static`).
- **ManagedHeap** debería tener ~200 KiB más de margen tras `61cb09a3` +
  `19f1159b` (pendiente de medir en HW).

Cambios ya aplicados (commits `61cb09a3` y `19f1159b`, 16-dic; pendientes de
validar en HW):

- `src/client/sound/sound.c`: `audio_mix` (64 KiB) fuera de StaticPool en DC.
- `src/backends/video/textures/pvr.c`: `pvr_failed` pasa de 1024×64 B
  (64 KiB) a 1024×4 B hashes (4 KiB) en StaticPool.
- `src/backends/filesystem/fs_api.c`: `fs_load_scratch` (128 KiB) pasa a
  buffer de StaticPool (`Mem_BufferCreate(globals_island, ...)`) con fallback
  a Zone si no cabe.
- `src/backends/sound/kos_stream.c`: stack del hilo de música (16 KiB) usa
  `TAG_GLOBALS`/StaticPool, con `music_thread_stack_free()` que libera sólo
  si cayó al heap. **Pero** `19f1159b` añade `s_music_iothread` **default 0**:
  el I/O de música vuelve al hilo de juego (evita wedge de SD por
  preempción entre bloques SCIF-SPI); el hilo y su stack de 16 KiB sólo se
  crean con `s_music_iothread 1`.
- `src/backends/video/pvr/pvr_lightmap.c`: el scratch dinámico de lightmaps
  aliasa los buffers estáticos (`pvr_lm_ram_cache`, `pvr_lm_pack_raw`) cuando
  ya existen; ahorra las asignaciones dinámicas duplicadas (~64+32 KiB de
  Zone; el alias es seguro porque no se usan concurrentemente).
- Extras de `61cb09a3`: guardas OOM en caché de sonido; wrappers
  `MEM_StatsEmit`/`MEM_DumpTagEmit`/`MEM_DumpMapEmit` que emiten por callback
  en vez de `printf`/stdio.

Efecto esperado en Zone: con `61cb09a3` (128+64+60+~96 KiB) y sin stack de
música por defecto, el margen debería pasar de ~3 KiB a >300 KiB
(~2557 → ~2200–2300/2560), a confirmar con `mem_peaks` real. Riesgo: StaticPool
(512 KiB) queda con menos margen al recibir `fs_load_scratch`; los buffers
críticos (`model_registry`, `loopbacks`, paleta, `sfx_registry`) no deben
quedarse sin sitio. Verificar con `mem_buffers static` y `mem_peaks`.

### 1.4 Teoría de hilos: verificación con KOS

La teoría de la otra IA es correcta en lo esencial:

- `main_dc.c:261-262`: stack del hilo de juego 32 KiB con `Mem_Alloc` (managed
  heap); `:292-299` `thd_create_ex` + `thd_join`.
- `kernel/thread/thread.c:773-817`: `thd_join` espera con
  `genwait_wait(thd, "thd_join", 0)` (línea 812) si no está `STATE_FINISHED`.
- `kernel/thread/genwait.c:71-105`: `genwait_wait` pone `STATE_WAIT`, inserta
  la hebra en la cola hash de espera y llama a `thd_block_now`; **no entra en
  `run_queue`**.
- `kernel/thread/thread.c:617-680`: `thd_schedule` sólo recorre `run_queue`;
  el hilo kernel bloqueado no se visita. Timeout 0 ⇒ tampoco está en
  `timer_queue` ni se revisa en `genwait_check_timeouts`.
- `thread.c:764-770` + `sys_dc.c:447-449`: `thd_pass`/`Sys_ThreadYield` pasan
  por el scheduler; si música no está lista vuelve al mismo hilo. El hilo
  kernel bloqueado no altera el recorrido.
- Hilo de música: **desde `19f1159b` (16-dic) no existe por defecto**
  (`s_music_iothread=0`): el I/O de música (open/prefill/poll) corre en el hilo
  de juego para no wedgar la SD si el hilo es preemptado a mitad de un bloque
  SCIF-SPI. Con `s_music_iothread 1` se crea el hilo dedicado, que duerme 8 ms
  (`kos_stream.c`) para streaming AICA y usa 16 KiB de stack en StaticPool.
- Coste del hilo extra (sólo con `s_music_iothread=1`): 16 KiB stack + 
  `kthread_t` (`thread.c:374`: 256 B `irq_context_t` + 256 B label + 256 B pwd
  + `_reent` + TLS + campos) + TLS de `arch_tls_setup_data`; total del orden de
  ~1–2 KiB extra además del stack.

Matices:

- Actual: 64 KiB stack kernel reservado arriba (fuera del pool) + 32 KiB stack
  heap (dentro del pool) = 96 KiB. Unificado con 128 KiB = 128 KiB ⇒ **+32 KiB
  netos** consumidos (el pool baja 32 KiB). Correcto solo para el caso 128 KiB.
- Unificado con el stack kernel stock de 64 KiB ahorraría ~32 KiB + ~1–2 KiB
  (el pico medido es 21 KiB), pero el modo unificado ya fue rechazado en HW
  por **artefactos PVR/lightmap/cinemática** a FPS y contadores PVR idénticos
  (`b21fcbbb`). No se debe reintentar por 32 KiB.
- No hay ganancia de FPS: A/B HW idéntico; métricas (`MKMETR04.txt`) muestran
  el coste real en render/TA/CPU (PVR_RegMs ~13 ms, PVR_RndMs ~22 ms,
  frame ~33 ms a 30 fps; `R_BeginFrame` ~23 ms es espera de vblank).
- Coste real de scheduler existente en ambos modos: `Qcommon_Mainloop` llama
  a `Sys_ThreadYield`/`thd_pass` cada iteración con `busywait=2`
  (`frame.c:195-202`, `mkq2.cfg:120`) y el hilo de música despierta cada 8 ms.
  Nada de eso depende del hilo bloqueado en `thd_join`.

### 1.5 sh4zam: referencia actual y API de memoria

#### Estado de la referencia

- `reference/sh4zam`: HEAD `aaa10ea` (2026-12-15), tras `git pull`
  `f82f2d5..aaa10ea` (15 commits; sigue declarando versión 0.11.0).
- **OJO: el sysroot de KOS está DESACTUALIZADO respecto a la referencia**:
  los headers de `.../dreamcast/include/sh4zam/` son los de `f82f2d5`
  (falta el nuevo `inline/sh4/shz_cdefs_sh4.inl.h`, `shz_mem_sh4.inl.h`
  difiere, y también hay cambios en xmtrx/matrix/scalar/vector/etc.).
  `libsh4zam.a` del sysroot tiene fecha 16-dic 23:06 (posiblemente ya
  reconstruida, pero sin garantía de que corresponda a `aaa10ea` porque los
  headers instalados no coinciden). Para compilar contra `aaa10ea` hay que
  reconstruir/instalar sh4zam en el contenedor KOSAIO (`make install` del
  checkout de sh4zam, que ahora enlaza también en
  `$(KOS_BASE)/sysroot/dreamcast/{lib,include}`) y **reconstruir ramcast**
  (por si cambia el asm/libs) antes de rebuild de Makroncast.
- Cambios de `f82f2d5..aaa10ea` relevantes:
  - **Memoria** (`shz_mem_sh4.inl.h`): sin cambios de algoritmo; se
    refactorizan los asserts (`SHZ_ASSERT_ALIGNED`) y se reparten en el nuevo
    `shz_cdefs_sh4.inl.h` (`SHZ_ASSERT_FPSCR_SZ_`, `SHZ_FSCHG`,
    `SHZ_PREFETCH_`). Se añade `SHZ_ASSERT_FPSCR_SZ_(0)` a las rutinas de
    copia/zero que usan `fschg` (`shz_memcpy8/32/128`, `shz_memset8`,
    `shz_sq_memcpy32`, `_1`, memswap...). `shz_memcpy` usa `SHZ_IS_ALIGNED`.
  - **Bugfix importante del macro de debug** (`075a3dd`):
    `SHZ_ASSERT_FPSCR_SZ_` comprobaba el bit 0x20 en vez de `1 << 20`
    (FPSCR.SZ real). Solo afecta a builds con asserts (sin `-DNDEBUG`).
  - **Nuevas APIs matemáticas**: `shz_fipr()` (FIPR explícito), YZX Euler
    (`shz_xmtrx_*_yzx`, `mat4x4_*_yzx`, `quat_from_rotation_yzx`,
    `vec3_rotate_yzx`...), extracción de rotación/`get_rotation_quat()`/
    `to_quat()` en XMTRX/mat4x4, `shz_vec2_perp(_neg)`, `shz_vec3_perp`,
    `shz_quat_to_angles_yzx`, `shz_vec2_rotate...`; `shz_xmtrx_to_quat()`
    queda como forward deprecated de `shz_xmtrx_get_rotation_quat()`.
  - **Escalar/trig**: kernels precisos de `exp/log/pow`, constantes
    `SHZ_F_E/LN2/...`, clasificación (`isnanf/isinff/isfinitef/...`),
    `remquof/fremquof`, fixes de `fmodf/remainderf/remquof`, `erff` reescrito,
    optimización de `cacoshf/casechf`, y fix de `fmaf` en `shz_errff`.
  - **SW backend**: limpieza del XMTRX software (`shz_xmtrx_state_` ahora usa
    `shz_mat4x4_t` directamente), sin impacto en DC salvo que se compile SW
    (PC/Valgrind).
  - **Nota**: `shz_dot6f_sh4`/`shz_mag_sqr3f_sh4` siguen usando multiplicación
    escalar por defecto (`SHZ_SH4_DOT_FIPR` sigue desactivado); el
    `shz_vec3_dot` de `DotProduct` NO es FIPR por defecto. `shz_fipr()` sí
    garantiza FIPR; `shz_vec3_dot2` (usado en `CPU_ProjectPointOnPlane`) sí
    usa FIPR inline.
- Gate del engine `arch_sh4.h`: `SHZ_VERSION >= 0.10.0`; sigue pasando, pero
  `shz_xmtrx_store_aligned32_4x4` es de 0.11.0 → subir gate a 0.11.0 (G10).

#### Qué ofrece la API de memoria (y qué no)

- `shz_memcpy(dst, src, bytes)` — reemplazo genérico de `memcpy`, **sin
  requisitos de alineación ni tamaño**; dispatch runtime:
  - `bytes < 32` o `src` no alineado a 4 B → delega en libc `memcpy`;
  - si no, copia preludio de 1 B hasta alinear `dst` a 32 B y usa
    `shz_memcpy32` (bloques de 32 B), o `shz_memcpy8/4/2/1` según alineación;
  - máximo rendimiento con `dst` alineado a 32 B y `src` a 8 B.
  - `shz_memcpy128_sh4_` (out-of-line en `shz_mem_sh4.s`) es la ruta grande
    (múltiplos de 128 B): guarda/restaura FPU regs y SP, usa `MOVCA.L` +
    `precision`, prefetch; no toca SQ.
- `shz_memcpy32/64/128`: variantes **cacheadas** (FMOV.D/MOVCA.L), requisitos
  `dst 32 B`, `src 8 B`, `bytes % 32/64/128 == 0`. No usan Store Queue; en
  v0.11.0 `memcpy128` preserva el banco trasero (XMTRX) y FPU regs.
- `shz_sq_memcpy32` / `shz_sq_memcpy32_xmtrx` / `shz_sq_memcpy32_1`: usan
  **Store Queues**; `dst` 4 B alineado, `src` 8 B, `bytes % 32 == 0`; son la
  ruta rápida para memoria **externa/no cacheada (VRAM/TA)**. Son **más lentas
  que `shz_memcpy32` para RAM cacheada** y, si se usa sobre memoria cacheada,
  hay que invalidar antes las líneas de destino. La variante `_xmtrx` clobbea
  XMTRX.
- `shz_memset8(dst, value64, bytes)`: único memset-like implementado; requiere
  `dst` 8 B alineado y `bytes % 8 == 0`; acepta **cualquier patrón de 64 bits**
  (no sólo cero); usa `MOVCA.L`+FMOV.D (caché, no SQ). Changelog v0.11.0:
  ~1.94x cached / 3.68x uncached sobre libc memset en su bench.
  - `shz_memset`, `shz_memset2`, `shz_memset4`, `shz_memset32`,
    `shz_memmoveN`, `shz_macw` **no existen** (están como TODO/planned en
    `shz_mem.h`; no generarlos).
- `shz_memmove(dst, src, bytes)`: si no hay solape usa `shz_memcpy`, si hay
  solape delega en libc `memmove`.
- Extras: `shz_dcache_alloc_line` (MOVCA.L, sólo si se va a escribir una línea
  completa de 32 B), `SHZ_PREFETCH`, `shz_memcpy2_16/4_16/memcpy32_1`,
  `shz_memset2_16`, `shz_memswap32_1(_xmtrx)`.
- Precondiciones con `assert()`: **activas si no se compila con `-DNDEBUG`**.
  Makroncast (`Makefile`: `MODE_CFLAGS := -O2` release) y ramcast
  (`OPT_CFLAGS := -O2`) no definen `-DNDEBUG`; el `environ.sh` de KOS lo tiene
  comentado. sh4zam recomienda `-DNDEBUG` en release “for maximal gainz”.
- Requisito FPU: sh4zam asume modo single precision; Makroncast fuerza
  FPSCR.PR=0 en `CPU_SetupFPU`/`PVR_BeginFrame`. Evitar `double` en funciones
  que llamen a asm FPU de sh4zam (misma clase de hazard que FTRV/FIPR).

#### Uso actual y gaps en ramcast/Makroncast

`ramcast/include/ramcast/internal/cache.h`:
- `ramcast_mem_set_fast`: usa `shz_memset8` sólo para `val==0`, `dest` 8 B
  alineado y `size % 8 == 0`; el resto va a libc `memset`.
- `ramcast_mem_copy_fast`: **sigue siendo `memcpy` plano**. Es el fast-path de
  `Mem_Copy` (27 call sites en Makroncast: `collision`, `r_world` PVS,
  `r_mcbsp`/`r_bsp` clones, `gl_draw`/`pvr_draw` filas, `cin/player`/`roq_dc`,
  `gl_image`, `net_dc`, etc.), de `Mem_BufferLoad` y de los copys internos de
  `Mem_Realloc`/`Mem_StrDup`.
- `src/core.c` `Mem_Move`: `shz_memmove` (bien, bajo `WITH_SH4ZAM`).
- `src/platform/dreamcast/sq.c:58-59`: `dc_mem_copy_sq` con SH4ZAM llama a
  `shz_memcpy32` (ruta cacheada), **no** a `shz_sq_memcpy32`; el
  `Mem_CopySQ` de `src/core.c` exige `size % 32 == 0`, `dest % 32 == 0` y
  `src % 32 == 0`, aunque `shz_memcpy32` sólo requiere `src % 8 == 0`.
  Además el fallback de `Mem_CopySQ` usa `Mem_Copy` (hoy libc `memcpy`), no
  `shz_memcpy`.
- `CPU_Memcpy32` (`src/backends/cpu/cpu_dc.c:42-48`) hace `memcpy` si
  `bytes < 64` y `Mem_CopySQ` si `>= 64`. Todos los call sites auditados
  apuntan a RAM (colisión, modelos, paleta, imagen, FS, red, snapshots PVR),
  no a VRAM; por eso la ruta cacheada `shz_memcpy32` es la correcta aquí,
  aunque el comentario diga “SQ”. `CPU_Memcpy32` para 32–63 B podría usar
  `shz_memcpy` (para <32 `shz_memcpy` ya delega en libc).

Gaps / tareas propuestas (solo DC, manteniendo PC con SW/`memcpy` o sh4zam SW
si se decide enlazar sh4zam también en PC):

- **G1 — `ramcast_mem_copy_fast` → `shz_memcpy`**: sustituir el `memcpy` plano
  bajo `WITH_SH4ZAM && __DREAMCAST__` (con `#include <sh4zam/shz_mem.h>`).
  Afecta a `Mem_Copy`, `Mem_BufferLoad`, `Mem_Realloc`/`StrDup`, y por tanto a
  todos los callers; seguro con cualquier alineación/tamaño.
- **G2 — `Mem_CopySQ` / `dc_mem_copy_sq`**:
  - relajar el check de `src` de `&31` a `&7` para el contrato de
    `shz_memcpy32`; mantener `dest &31` y `size &31`;
  - el fallback debe ser `shz_memcpy` (vía `Mem_Copy` ya actualizado o directo);
  - renombrar/comentar semántica: con SH4ZAM es copia rápida cacheada de
    32 B, no Store Queue;
  - si se necesita copiar a VRAM/TA (no hay caller hoy), añadir helper
    específico con `shz_sq_memcpy32`/`_1` respetando las reglas de caché de
    sh4zam; no reutilizar `Mem_CopySQ` para ambos usos sin distinguir.
- **G3 — `CPU_Memcpy32`**: evaluar usar `shz_memcpy` para el tramo `32..63 B`
  (o directamente todo el ancho) y dejar `Mem_CopySQ` para el fast-path
  alineado; en `<32 B` `shz_memcpy` delega en libc, así que no hay regresión
  esperada.
- **G4 — `ramcast_mem_set_fast`**: extender `shz_memset8` a **cualquier byte**
  construyendo `uint64_t pat = 0x0101010101010101ULL * (uint8_t)val` cuando
  `dest` sea 8 B alineado y `size % 8 == 0`; opcionalmente manejar head/tail
  (<8 B) con bucle para cubrir también rangos no alineados/múltiplos de 8. Hoy
  `Mem_Set(..., 0xFF, ...)` (mod_novis, PCX, lightmaps, consola) va a libc
  memset. `Mem_Set16/32` siguen teniendo sus rutas propias (sh4zam no tiene
  memset16/32).
- **G5 — `memcpy`/`memset` directos en Makroncast**: 105/56 apariciones;
  muchos son tiny/config/VMU/métricas. Auditar sólo hot/large:
  `r_image.c:161` (copia de raw texture), `gl_image.c:897/1180`,
  `gl_draw.c`/`pvr_draw.c` filas, `cin/player.c`, `roq_dc.c:504`,
  `r_flare.c:118`, `sfx_stream.c:605`, `kos_stream.c` copias de ring,
  `pvr_alias.c` snapshots (ya usa `CPU_Memcpy32` en `:489`). Los `<32 B`
  ganan poco (shz_memcpy delega en libc); no tocar paths de carga fría sin
  medir.
- **G6 — `sv_init.c:95` baseline y `shz_memset8`**: el comentario dice “SQ
  zero path (shz_memset8) leaves stale D-cache lines”; en realidad
  `shz_memset8` es cached (MOVCA.L/FMOV.D), no SQ. La investigación previa
  (`IA/investigacion-metricas.md`) apunta a posible divergencia de emulación
  `movca.l` en Flycast. Mantener el `memset` cacheado ahí hasta re-test en HW
  tras el fix del unlock de ramcast; no revertir a `Mem_Zero` a ciegas.
- **G7 — `-DNDEBUG` release**: añadir `-DNDEBUG` a `MODE_CFLAGS` release de
  Makroncast y a `OPT_CFLAGS` release DC de ramcast tras revisar los `assert()`
  propios (`shared.c:930`, `fs_api.c:1845,1901`, etc.); elimina los asserts de
  las rutinas inline de sh4zam en release y cumple su guía de optimización.
- **G8 — Validación HW**: tests DC (`test_sq_bench`, `test_sq_stress`,
  `test_buffers`, `test_sq_unaligned`), comparar carga de mapa/cinemáticas y
  velocidad de copias grandes (benchmark) en HW real; recordar que Flycast no
  mide bien caches/SQ. PC usa SW backend/`memcpy` sin riesgo.

### 1.6 Auditoría del uso de sh4zam en Makroncast (matemáticas/XMTRX)

Visión general: **buena implementación**, especialmente en el renderer PVR.

Fortalezas:
- XMTRX usado como MVP residente (`pvr_rmath.c`), con transform por vértice vía
  FTRV único y convenciones column-major documentadas y corregidas
  (`CPU_ConcatTransforms`, `CPU_BuildAliasTransform`, `CPU_RotatePointAroundVector`).
- Rotaciones u16 (`PVR_DEG2U16` + `shz_xmtrx_rotate_*_u16`) evitando DEG2RAD/FTRC;
  matrices estáticas alineadas 32 B para `shz_xmtrx_store_aligned32_4x4`
  (líneas completas, sin compartir caché).
- FSCA/FIPR/FSRRA+Newton bien aplicados en los puntos calientes
  (`CPU_AngleVectors`, `VectorNormalize/Length`, dlights PVR, alias xform;
  ojo: `DotProduct` = `shz_vec3_dot` usa `shz_dot6f` escalar por defecto, NO
  FIPR; el FIPR explícito está en `shz_vec3_dot2` de `CPU_ProjectPointOnPlane`
  y en el nuevo `shz_fipr()`), con guardas de positividad y zero-safe
  `shz_inv_sqrtf`.
- Guardia FPSCR.PR en `PVR_BeginFrame`, auditoría de dobles en render,
  `./mkdc lint` verde y plan de sweep (`IA/plan-sh4zam-0.11-sweep.md`).

Hallazgos pendientes:
- **BUG PVR (`r_laser_2d 0`, tubo 3D)**: en `pvr_alias.c:1596-1607`,
  `RotatePointAroundVector()` (DC: `CPU_RotatePointAroundVector`) **clobbea
  XMTRX** con la matriz de rotación dentro del bucle, y acto seguido
  `shz_xmtrx_transform_vec4()` transforma con esa matriz en vez del MVP del
  mundo. Además deja XMTRX contaminado al salir. El path 2D por defecto no lo
  sufre. Fix: calcular todos los `start_points`/`end_points` antes, entonces
  `PVR_RestoreWorldMatrix()` y transformar; o rotar sin XMTRX en ese helper.
  Regla: ningún helper que toque XMTRX dentro de un bucle de render.
- **Gate de versión desactualizado**: `arch_sh4.h:31` exige SH4ZAM >= 0.10.0,
  pero `shz_xmtrx_store_aligned32_4x4` es de 0.11.0; actualizar a >= 0.11.0
  (o comprobar símbolos usados).
- **`-DNDEBUG` ausente en release**: los `assert()` de sh4zam siguen activos
  (incluidos `SHZ_ASSERT_FPSCR_SZ_`, `SHZ_ASSERT_ALIGNED` y asserts de
  tamaño; la referencia nueva añade `SHZ_ASSERT_FPSCR_SZ_` a las rutinas de
  memoria, con lo que empeora el coste en release si no se define NDEBUG);
  añadir `-DNDEBUG` a release tras revisar asserts propios.
- **Matemáticas double restantes fuera del sweep**: `cl_tempentities.c`
  (`acos/atan2/sqrt/ceil/floor` double en beams/explosiones, por frame),
  `shared.c:140/143` `PerpendicularVector` usa `fabs` double en vez de
  `fabsf`/`shz_fabsf`. Con KOS `-m4-single` (default, no single-only) las
  operaciones double cambian PR; revisar/portar a float/sh4zam en paths de
  render y, si se toca, re-medir con la guardia FPSCR.PR de `PVR_BeginFrame`.
- **Macros globales en `arch_sh4.h`**: `sqrtf`/`fabsf` sombrean libm por macro
  (funciona porque `math.h` se incluye antes; riesgo para futuros TUs/headers)
  y `Vector*` escriben `*(shz_vec3_t*)` (12 B, cierta fragilidad; `lint` lo
  cubre). Limpieza recomendada: usar `shz_vec3_deref` también en escritura y
  valorar helpers explícitos en vez de sombrear libm.
- **Memoria sh4zam**: ver 1.5 (G1–G8); `Mem_Copy` sigue en `memcpy`, etc.
- Menores: `pvr_light.c` hace `shz_cosf`+`shz_sinf` por separado pudiendo usar
  `shz_sincosf`; pasos Newton+FSRRA duplicados en varios ficheros (helper
  común opcional).

---

## 2. Plan de ejecución (orden recomendado)

### Fase 0 — Bloqueante: corregir el unlock de ramcast

Tareas:

- [x] En `ramcast/src/managed.c`, añadir `MANAGED_UNLOCK();` antes del
      `return ptr;` de éxito en `Mem_AllocTaggedInternal()`.
      (**Hecho en `554b40c`**, `src/managed.c:216`.)
- [ ] Auditar el resto de caminos de error/éxito de todos los locks de
      ramcast (`managed.c`, `island.c`, `buffer.c`, `core.c`, `stats.c`) por
      si hay más desbalances (en especial con retornos tempranos). Nota: tras
      el fix se han añadido commits de búsqueda del heap (`815c8a9`..`fb5c988`,
      first-fit default con next-fit híbrido opt-in); revisar también los
      locks nuevos de esa lógica.
- [ ] Añadir test PC multihilo en `tests/` (o extender `test_stress.c`):
      hilo A asigna y mantiene un bloque; hilo B hace `Mem_Alloc`/`Mem_Free`;
      con timeout para detectar deadlock. Debe fallar antes y pasar después.
- [x] Reconstruir `libramcast_pc*`, `libramcast_dc.a` y wrappers; instalar en
      sysroot de KOS y verificar md5 nuevo. Hecho 16-dic 03:20; el sysroot
      coincide con el repo (`md5 4269539874075e335c54641a4b5c754b`).
      Cuidado: `--internal-kb` y `WITH_RAMCAST_DEBUG` forman parte de la config
      de build; hacer rebuild limpio de la base.
- [ ] Recompilar binarios DC (PVR y idealmente GLdc) y re-medir rendimiento/
      estabilidad de audio/música, porque el SR del hilo de juego deja de estar
      enmascarado.

Criterios de aceptación:

- `make test_pc && make test_debug_pc && make test_wrap_pc` en verde (y run
  ASan si está disponible).
- Test multihilo PC sin deadlock.
- En HW, `mem_peaks`/`mem_stats` y la sesión de menú/mapa/música sin
  regresiones; confirmar que el SR/IRQ ya no queda desbalanceado.

### Fase 1 — Validar cambios de memoria ya planteados (Zone→StaticPool)

Tareas:

- [ ] Verificar en HW con los cambios ya commiteados (`61cb09a3`, `19f1159b`):
      - `mem_peaks`: esperado Zone ~2200–2300/2560 tras liberar 64 KiB
        (`audio_mix`) + 60 KiB (`pvr_failed`) + 128 KiB (`fs_load_scratch` a
        StaticPool) + ~96 KiB (scratch lightmaps compartido), y sin stack de
        música por defecto (sólo con `s_music_iothread 1`).
      - `mem_buffers static`: confirmar que todos los buffers críticos existen
        (`model_registry`, `mod_novis`, `sfx_registry`, `loopbacks`,
        `cmd_text`, `cmd_defer`, `pvr_failed`, `fs_load_scratch`, paleta) y que
        StaticPool no se desborda ni obliga a fallback indeseado.
      - `mem_buffers hunk`, `mem_stats`, `mem_dumptag` tras carga de power2 y
        tras transición train→power2 (el addendum previo dejaba Zone en
        2557/2560; comprobar si era fuga o pico transitorio).
- [ ] Si StaticPool queda demasiado justo (< ~16–24 KiB de margen):
      - decidir qué buffer sale (p.ej. plantear reducir `MAX_MOD_KNOWN` si hay
        medición real de pico, o no mover `fs_load_scratch`), o
      - subir StaticPool 32–64 KiB a costa del Hunk sólo si el margen del Hunk
        (~410 KiB en power2) lo permite.
- [ ] Documentar el presupuesto de StaticPool (lista de buffers + tamaños +
      orden de creación) en `IA/` o comentario de `ram_main.c`, para no volver
      a llenarlo a ciegas.
- [ ] Evaluar mover el stack del hilo de juego (32 KiB) de ManagedHeap a
      StaticPool con el patrón `TAG_GLOBALS`, **sólo si** hay margen medido en
      StaticPool (puede requerir +32 KiB de StaticPool desde Hunk). Reduce
      Zone 32 KiB permanentes. No bajar el stack de 32 KiB (pico medido 21 KiB,
      margen 11 KiB; 8 KiB no compensan el riesgo).

Criterios de aceptación:

- Todas las asignaciones críticas de StaticPool presentes; sin `Sys_Error` ni
  fallbacks inesperados.
- Zone con ≥128 KiB de margen en power2 load_end y sin crecimiento monótono
  entre mapas.

### Fase 2 — Ajustes de reservas de bajo riesgo

Tareas:

- [ ] Bajar `RAMCAST_INTERNAL_KB` de 32 a 8 en la lib release DC (y valor
      equivalente PC si aplica) y reconstruir/instalar. Gana ~24 KiB para el
      Hunk (se recorta del top del pool).
- [ ] Mantener 512 KiB de Internal sólo para builds con
      `WITH_RAMCAST_DEBUG=yes` (tracker) y documentarlo en `config.mk.example`
      / `AGENTS.md` de ramcast.
- [ ] Confirmar `KOS_HEADROOM_KB=16` para PVR sin SDL2/GLdc (medido post-pool
      ~0); no bajar más. Recordar que GLdc/SDL2 quieren 4096.
- [ ] Actualizar comentarios obsoletos: `ram_main.c` (“margen 8 KB” real 1 KiB),
      `main_dc.c` (“64 KB heap stack” real 32 KiB), `Hunk_Alloc_f` mensaje de
      error.
- [ ] Si tras Fase 1 Zone sigue por debajo de ~128 KiB de margen y no hay
      fuga: evaluar rebalanceo Hunk→ManagedHeap de 128–192 KiB **sólo con
      medición del peor Hunk real** (power2 10324/10734 deja ~410 KiB; un
      traspaso de 192 KiB dejaría ~218 KiB de margen, mínimo aceptable a
      vigilar; no bajar de ~256 KiB sin datos de todos los mapas).

Criterios de aceptación:

- `mem_peaks` confirma +24 KiB en Hunk y ningún fallo de buffers/regiones.
- Documentación coherente con el layout real.

### Fase 3 — Integración y limpieza de la API

Tareas:

- [ ] Corregir `MemStats` en `src/backends/hal_ram.h`:
      - opción A: replicar los 9 campos de `ramcast/memory.h`
        (`total_reserved`, `largest_free_block` incluidos) y
        `MEM_GetTagStats` seguro;
      - opción B: eliminar `MEM_GetTagStats` del HAL si ningún TU lo usa.
- [ ] Limpiar duplicidad de tipos (`mem_island_t`/`mem_type_t`) entre
      `hal_ram.h` y `ramcast` o documentar que ningún TU debe incluir ambos
      headers.
- [ ] Desacoplar tag→isla:
      - usar tags internos reservados para `StaticPool`/`HunkPool` que no
        coincidan con tags de juego, o
      - API explícita para asignar a isla y dejar `Mem_AllocTagged` siempre en
        managed heap salvo caso explícito.
      - Test que verifique que `Z_TagMalloc(size, TAG_MAP)` no cae en Hunk
        (o que si se quiere Hunk se usa `Hunk_Alloc`/`Mem_IslandAlloc`).
- [ ] Arreglar el mensaje de error de `Hunk_Alloc_f` (exhaustion vs
      fragmentation) y revisar si `Mem_Zero` en cada Hunk_Alloc se mantiene
      (documentar dependencia de loaders MCBSP o separar API de zero).
- [ ] `metrics_ram.c`: reducir los barridos por frame en debug (un snapshot
      por frame o cachear `used/cap` de islas y tags).
- [ ] Revisar `Mem_Free` silencioso sobre islas: documentar en `memory.h` y
      comprobar callers de `Z_Free` sobre buffers de isla.

Criterios de aceptación:

- Ningún struct puede desbordarse al llamar a stats del bridge.
- `TAG_MAP`/`TAG_GLOBALS` documentados y probados; sin posibilidad accidental
  de limpiar Hunk con `Z_FreeTags`.
- Build PC + DC debug/release sin warnings nuevos.

### Fase 4 — Optimizaciones de rendimiento de ramcast + sh4zam memoria (tras medir)

Tareas:

- [ ] Gatear hooks debug en `managed.c` con `ramcast_dbg_flags` (o variante
      release sin llamadas).
- [ ] Eliminar doble lock/búsqueda de isla en `Mem_AllocTagged` (tabla o API
      `Mem_AllocManagedTagged`).
- [ ] Medir en HW bloques escaneados/alloc y µs/op en el patrón Makroncast
      real; decidir si merece la pena listas segregadas/bins o first-fit
      mejorado.
- [ ] **sh4zam G1**: `ramcast_mem_copy_fast` → `shz_memcpy` bajo
      `WITH_SH4ZAM && __DREAMCAST__` (cubre `Mem_Copy`, `Mem_BufferLoad`,
      `Mem_Realloc`/`StrDup` y los 27 call sites de `Mem_Copy`).
- [ ] **sh4zam G2**: `Mem_CopySQ` aceptar `src & 7` (no `&31`), fallback
      `shz_memcpy`; actualizar nombre/comentario (es copia cacheada 32 B, no
      SQ); si hace falta VRAM/TA, helper separado con `shz_sq_memcpy32`.
- [ ] **sh4zam G3**: `CPU_Memcpy32` usar `shz_memcpy` para 32–63 B (o todo el
      rango según medición); comprobar que ningún caller apunta a VRAM.
- [ ] **sh4zam G4**: `ramcast_mem_set_fast` con `shz_memset8` para cualquier
      byte (patrón 64 bits replicado), no sólo cero; evaluar head/tail.
- [ ] **sh4zam G5**: auditar `memcpy`/`memset` directos en hot paths
      (`r_image`, `gl_image`, `pvr_draw`, `cin/player`, `roq_dc`,
      `sfx_stream`, `kos_stream`) y enrutar por `Mem_Copy`/`shz_memcpy` sólo
      donde haya tamaño/alineación y medición que lo justifique.
- [ ] **sh4zam G7**: añadir `-DNDEBUG` a release (Makroncast y ramcast DC)
      tras revisar asserts propios.
- [ ] **sh4zam G6**: re-test HW del zero de `sv.baselines` tras el fix del
      unlock de ramcast; mantener `memset` hasta entender el comentario de
      stale D-cache (shz_memset8 no usa SQ; sospecha previa de `movca.l` en
      Flycast).
- [ ] **sh4zam G9 (bug PVR)**: corregir `PVR_DrawBeam` 3D (`r_laser_2d 0`):
      `RotatePointAroundVector` clobbea XMTRX dentro del bucle; precalcular
      geometría y restaurar MVP antes de transformar (ver 1.6).
- [ ] **sh4zam G10**: actualizar gate de versión a >= 0.11.0; auditar dobles
      restantes en paths DC (`cl_tempentities.c`, `PerpendicularVector` `fabs`
      → `fabsf`); limpiar macros `sqrtf`/`fabsf` si se puede sin romper TUs.
- [ ] **sh4zam G11 (build/sysroot)**: actualizar kos-ports/sh4zam en KOSAIO a
      `aaa10ea` (headers nuevos + `shz_cdefs_sh4.inl.h`; el sysroot actual es
      de `f82f2d5`), reconstruir `libsh4zam.a` e instalar; reconstruir ramcast
      y Makroncast. Opcional: usar `shz_fipr()` donde se quiera FIPR explícito
      (medir antes; `DotProduct` no es FIPR por defecto); evaluar nuevas APIs
      YZX/quat/perp/exp-log-pow/clasificación solo donde haya callsite real.
- [ ] Revisar `dc_mem_zero_sq` (recarga por burst) y coherencia cache/SQ de
      `dc_mem_copy_sq`/`shz_memcpy32` con sh4zam.
- [ ] Evaluar reemplazar `MEM_Upload8to16`/`MEM_CopyVRAM` por implementación
      SH-4/SQ o eliminarlos si siguen sin uso.
- [ ] Reducir stack de `Mem_EraseTag` (8 KiB) si se va a exponer/llamar en
      DC; en cualquier caso, documentar el requisito de stack.

Criterios de aceptación:

- Bench antes/después en PC y Flycast contadores deterministas, y en HW real
  para tiempos; sin regresión de fragmentación ni de carga de power2/train.
- Si no hay mejora medible, no aplicar cambios de allocator.

### Fase 5 — Tema hilos: decisión cerrada, no ejecutar unificación

- [ ] No modificar el arranque actual de hilo dedicado (`main_dc.c`).
- [ ] Documentar en `AGENTS.md` (ya está en gran parte) que:
      - el hilo kernel bloqueado en `thd_join` no está en `run_queue` y no
        afecta FPS;
      - unificar con stack 128 KiB cuesta +32 KiB netos y ya fue rechazado por
        artefactos PVR/lightmap/cinema (`b21fcbbb`);
      - el coste real del scheduler es `thd_pass` por iteración con
        `busywait=2` + hilo de música cada 8 ms, no el hilo en `thd_join`.
- [ ] Si algún día se necesita optimizar scheduling: medir `busywait=2` vs
      alternativas y el coste de `thd_pass`, no tocar el hilo kernel.

---

## 3. Referencias rápidas

- Bug crítico (corregido en `554b40c`): `ramcast/src/managed.c:216`
  (`MANAGED_UNLOCK()` antes del `return ptr;`); antes faltaba y los errores
  desbloqueaban en `:14/:27/:171`; locks en
  `include/ramcast/dreamcast/internal/lock.h:20-21` y
  `include/ramcast/linux/internal/lock.h:9-10`.
- Búsqueda del managed heap: `ramcast/src/managed.c` first-fit default
  (`fb5c988`), next-fit híbrido opt-in `RAMCAST_NEXT_FIT` (`3e3e9b1`), stats
  `largest_free_block` (`fd3a2ef`); bench `tests/dreamcast/test_heap_bench.c`.
- Layout/reservas: `src/backends/ram/ram_main.c:112-226`;
  `src/backends/os/main_dc.c:170-219`, `:261-299`.
- Hunk: `src/common/memory.c:33-84`, `:120-123`;
  `src/common/collision.c:3228-3229`, `:3264-3265`;
  `src/server/sv_main.c:784-785`.
- Wrap: `src/common/wrappers.c`; `ramcast/src/wrap/ramcast_wrap.c`.
- Stats: `src/backends/ram/metrics_ram.c:143-155`;
  `src/backends/ram/ramcast.c:159-199`.
- Mediciones: `IA/desglose-zone-hunk-2026-12-12.md`,
  `IA/PLAN-bss-optimization.md` (secciones de peaks/addenda 10-11, 76-78),
  `IA/dumps-20261212/MKMETR04.txt`.
- KOS: `kernel/thread/thread.c:617-680` (scheduler), `:764-770` (thd_pass),
  `:773-817` (thd_join), `:374` (kthread_t);
  `kernel/thread/genwait.c:71-105`; `kernel/arch/dreamcast/include/arch/stack.h:47,52`.
- Decisión hilos: `b21fcbbb` (revert unified boot), `11b64f0a` (unified
  experimental), `26905359` (game stack 32 KiB + detector).
- Cambios de memoria a validar en Fase 1 (ya commiteados): `61cb09a3`
  (StaticPool/Zone, `src/backends/ram/ramcast.c`, `fs_api.c`, `pvr.c`,
  `pvr_lightmap.c`, `sound.c`, `kos_stream.c`, wrappers `MEM_*Emit`) y
  `19f1159b` (`s_music_iothread` default 0). Planes archivados:
  `IA/archivado/PLAN-bss-optimization.md`, `IA/archivado/PLAN-flares-v2-ram.md`,
  `IA/archivado/plan-sh4zam-0.11-sweep.md`.
- Cambios sin commitear observados (no de memoria): `src/common/movemsg.c`
  (guard `number < 0`) y `src/server/sv_init.c` (clamp `maxclients` +
  workaround `memset` para `svs.clients`/`client_entities`).
- sh4zam (`/home/daniel/Documents/projects/reference/sh4zam`, HEAD
  `aaa10ea`, 2026-12-15; versión 0.11.0): `include/sh4zam/shz_mem.h`,
  `include/sh4zam/inline/sh4/shz_mem_sh4.inl.h`,
  `include/sh4zam/inline/sh4/shz_cdefs_sh4.inl.h`,
  `source/sh4/shz_mem_sh4.s`, `doc/site/src/content/docs/guides/optimization.md`,
  `AGENTS.md`. **Sysroot KOS desactualizado** (headers de `f82f2d5`, sin
  `shz_cdefs_sh4.inl.h`): hay que rebuild/install de sh4zam en KOSAIO.
- Estado previo del sweep sh4zam: `IA/plan-sh4zam-0.11-sweep.md` y
  `IA/archivado/PLAN-sh4zam-fase2-gaps.md` (anexo R, actualizado por §1.5).
