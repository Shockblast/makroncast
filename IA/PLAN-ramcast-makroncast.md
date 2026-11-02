# PLAN — ramcast + makroncast: memoria determinista sin regresiones

> Estado: R0+R1.2+R2.4 implementados en ramcast (2026-11-02, `make pc + test_pc` OK + test P4 Owns/FreeTag/Dynamic/Mark). Pendiente: R1.1 SQ→KOS, resto R2/R3, M0/M1 en makroncast.
> Origen: revisión cruzada `ramcast/` vs `reference/KallistiOS/` vs integración actual en `makroncast/`.
> La integración de makroncast ya resuelve parte del problema (wrappers + headroom + game-stack). Este plan NO la revierte: endurece `ramcast` para que la integración sea segura y fija bugs de lib que makroncast hoy esquiva por configuración.

## Reglas duras

1. `ramcast` sigue siendo librería genérica C99: sin `Com_*`, sin `thd_*`, sin tags Q2, sin `KOS_HEADROOM_KB`. Solo KOS `sq.h/sbrk/arch.h` en `src/platform/dreamcast/`.
2. `makroncast` conserva su política: reparto `globals/heap/hunk`, `KOS_HEADROOM_KB` por renderer, `wrappers.c --wrap`, `Hunk_*` con `Com_Error`, `TAG_*`, métricas. No se mueve política al lib.
3. Ningún cambio rompe PC: todo fix se verifica con `make test_pc` antes de tocar DC.
4. `Mem_*` no llama `sq_lock()` con `RAMCAST_LOCK()` tomado (IRQ-off + mutex = freeze audio/PVR). Ver fase R1.
5. `stack_margin` no es barrera dura (KOS `mm_sbrk` solo respeta `THD_KERNEL_STACK_SIZE=64KB` en `kernel/mm/mm.c:50`). El plan lo trata como "cuánto no reservo", no como protección.

## Parte R — ramcast (`/home/daniel/Documents/projects/ramcast/`)

### R0 — API para integración segura (base de todo lo demás)

Motivo: `makroncast/src/common/wrappers.c:21-42` husmea internos vía `extern` + `forward-decl` de `ramcast_block_s`. Frágil y con carrera (lee `fast_head` sin lock).

1. Añadir en `include/ramcast/memory.h` + `src/managed.c`:
   ```c
   int Mem_Owns(const void *ptr);       // dentro de [pool, pool+total)
   int Mem_IsManaged(const void *ptr);  // dentro de [fast_head, managed_heap_end)
   int Mem_IsIslandPtr(const void *ptr);// Owns && !IsManaged
   ```
   Sin lock, solo comparaciones de rango (las que ya hace `wrappers.c`). Documentar que es snapshot.
2. Respetar `pool_size` en `src/platform/dreamcast/mem.c:11` (`(void)requested_size` hoy). Si `requested_size != 0`, reservar `min(requested, disponible)` y dejar el resto a KOS. Sin esto no existe modo cooperativo.
3. `src/core.c:153`: `heap_size==0` debe crear default (`RAMCAST_DEFAULT_SYSTEM_HEAP_SIZE`), como dice `memory.h:11`. Hoy deja pool sin System island y el siguiente `Mem_Init` es no-op (`ramcast_pool` ya seteado).
4. `src/core.c` `pool_addr` explícito: alinear inicio a 32B (`RAMCAST_ALIGN_32`) o fallar. Sin esto una isla desalineada rompe SQ/`Mem_Set32`.
5. Verificación R0: `make pc test_pc`, `Mem_Owns/IsManaged` con ptrs de pool/isla/heap/fuera + `pool_size` parcial en test PC (`linux_mem_reserve` ya lo soporta).

### R1 — Correctitud crítica (P0, toca HW)

#### R1.1 SQ: delegar a KOS, no reimplementar colas

Archivos: `src/platform/dreamcast/sq.c`, `include/ramcast/dreamcast/internal/io.h`, `src/platform/dreamcast/core.S`.

Bug: `dc_mem_zero_sq/set32/copy_sq` llenan solo SQ0 (`d[0..7]` en `0xe0000000`) pero `ram_sq_flush_real` enmascara `ptr & 0x03ffffe0`, alternando SQ0/SQ1 por bit 5. Bloques pares reciben basura de SQ1 (ej. restos PVR). `Mem_CopySQ` se salva hoy porque `WITH_SH4ZAM=yes` → `shz_memcpy32` (`sq.c`), pero `ZeroSQ/Set32` no.

Cambio:
- Mantener head/body/tail de ramcast (alineación 32B).
- Body → `sq_clr(dest,body)` / `sq_cpy(dest,src,body)` / `sq_set32(dest,val,body>>2)` de `<dc/sq.h>`, luego `sq_wait()` antes de `ram_cache_inval`/retorno.
- `ram_cache_inval` se queda (KOS no invalida en `sq_cpy`; ver `kernel/arch/dreamcast/hardware/sq.c:115-165`).
- `USE_SQ=no` debe ser real: hoy `RAMCAST_USE_SQ` se define en `Makefile:113-116` pero nada la lee. Puerta: `platform_mem_*_sq` → fallback `memset/memcpy` cuando `RAMCAST_USE_SQ` no definido.

Test: ensuciar SQ1 con `sq_cpy` de KOS y luego `Mem_ZeroSQ/Mem_Set32` sobre buffer alineado; leer vía P2 (`0xA0000000` alias) + P1 para distinguir "SQ no llegó" vs "caché rancia". Repetir en Flycast + HW con PVR/audio init previo.

#### R1.2 Locks: sacar wipes de IRQ-off + cerrar leaks

Archivos: `src/managed.c`, `src/island.c`, `src/core.c:263-302`, `include/ramcast/*/internal/lock.h`.

- `managed.c:19-22`: `return NULL` sin `MANAGED_UNLOCK()` en `size too big`. Con wrappers el tráfico es alto: deja IRQs apagadas para siempre.
- `island.c:76-81`: path `fallback` retorna `Mem_IslandAlloc(fallback)` (que re-toma `RAMCAST_LOCK`) sin soltar el lock externo. En DC el contador `ram_irq_depth` lo enmascara; en concepto es doble-take + unlock desbalanceado.
- `core.c:263-302` (`Mem_EraseTag`): toma `RAMCAST_LOCK`, luego `Mem_ZeroSQ` de hasta 512 bloques + `Mem_EraseIsland` (MBs) con IRQs off. Separar: colectar lista bajo lock, wipe sin lock, free bajo lock. `Mem_EraseIsland` directo queda sin lock (documentar: no concurrente).
- No llamar `sq_lock()` (mutex KOS) con `RAMCAST_LOCK` tomado. Orden si coexisten: tomar mutex KOS fuera, IRQ-off solo para metadata mínima.
- Añadir `Mem_InIRQ()`/equivalente `malloc_irq_safe` (`kernel/libc/koslib/malloc.c`): documentar que `Mem_Alloc` desde IRQ es no-soportado.

Test: `test_kos_coexistence` + stress con `STRESS_ROUNDS` alto midiendo `peak_stack/sbrk` y underruns; en PC `helgrind` del path `MANAGED_LOCK` recursivo.

### R2 — Semántica (P1, bugs reales pero acotados hoy)

1. `src/buffer.c:268-273` `Mem_BufferDestroy` DYNAMIC: chequea `if(buf->island)` pero DYNAMIC tiene `island==NULL` (`buffer.c:96`) → nunca `Mem_Free(buf->data)`. Debe chequear `buf->data` + deslinkar de `dynamic_buffers_head` + `buf->data=NULL`. Makroncast usa DYNAMIC en `sv_entities.c:584`, `sv_cmd.c:607`, `cl_main.c:71`, `cl_particles.c:45`, `pvr_light.c:42`.
2. `src/managed.c:271-275` `Mem_FreeTag`: si existe isla con ese tag hace `Clear` y `return`, dejando bloques heap con mismo tag vivos (cayeron por fallback). Debe seguir al heap en vez de retornar. Auditar en makroncast `TAG_MAP` (isla Hunk `ram_main.c:167-172` vs `Z_TagMalloc(TAG_MAP)`).
3. `Mem_EraseTag` batch fijo 512 (`core.c`): iterar como `Mem_FreeTag` (`managed.c:277-...`) en vez de truncar con warning.
4. `src/managed.c` `Mem_BlockSize` sin lock + `Mem_Realloc` sin validar rango antes de leer `block->magic`: `wrappers.c:74` llama `BlockSize` en path `free` concurrente. Añadir validación `Mem_Owns` + versión `*_locked` interna.
5. `Mem_DestroyIsland` no llama `Mem_RegionClear`; `Mem_ClearIsland("System")` no resetea free-list. Documentar ambos como footgun + `RegionClear` en destroy.
6. `Mem_BufferCreateDynamic` filtra header de Internal Island si falla `Mem_AllocTagged` (sin free-list de internal, aceptable pero documentar).
7. `Mem_IslandLock` solo bloquea buffers (`buffer.c:24,239,358`): documentar que NO bloquea `IslandAlloc/Clear/Erase`. No ampliar sin caso de uso.
8. `Mem_Stats`/`mem_format_size` usan `%f` (`src/stats.c`): newlib `dtoa` hace `malloc ~4KB`; con heap KOS agotado aborta (el audit ya es float-free en `mem.c:63-74`, stats no). Hacer stats float-free o documentar "no llamar con margin ~0".

### R3 — Overhead/perf (P2, medir antes)

- `ramcast_block_t` 32B + alloc mínima 32B + canario 4B→32B = hasta 96B para 1B (`managed.c:14-32`). Con `TAG_LIBS` compartiendo heap con juego (miniz/stb hacen muchas chicas), medir fragmentación con `Mem_GetStats().fragmentation_score` + `metrics_ram.c` antes de tocar.
- Opciones (elegir una tras medir, no antes): `MEM_ALIGN` configurable para heap (8/16B) manteniendo 32B en islas; o `Mem_AllocAligned(32)` explícito para SQ/DMA. No TLSF en este plan.

## Parte M — makroncast (`/home/daniel/Documents/projects/makroncast/`)

### M0 — Sin depender de lib nueva (ya aplicable)

1. `config.mk`: `KOS_HEADROOM_KB` por renderer. Hoy 4096KB default (`main_dc.c:232-237`) = 25% de 16MB. Dato propio del comentario: PVR probado a 1KB, post-pool ~0 gracias a wrappers. Propuesta: PVR `256`, GLdc `4096`, medir `MEM_KOSHeadroomLeft/MEM_KOSSbrkUsed` por mapa y dejar el resto al hunk.
2. Auditar `TAG_MAP`: listar `Z_TagMalloc(*,TAG_MAP)` vs `Hunk_Alloc`. Si comparten tag con isla Hunk, `Z_FreeTags(TAG_MAP)` hoy solo hace `Clear` (bug R2.2) y filtra heap. Regla temporal hasta R2: tags de isla y heap disjuntos.
3. Auditar `Mem_BufferDestroy`: listar callsites; si nunca se destruye, documentar "vive toda la sesión" (el header Internal no se recupera). No usar DYNAMIC per-frame.
4. `CPU_Memcpy32` (`cpu_dc.c:42-48`): mantener umbral `<64 → memcpy`. `Mem_CopySQ` ya exige `32B-aligned && size%32==0` (`core.c:304-310`) con fallback a `Mem_Copy`. No bajar el umbral sin medir QACR overhead.
5. Añadir canario `pool_top`: en `main_dc.c` tras `MEM_InitIslands`, guardar `pool_top = ramcast_pool+pool_total` y en `MEM_GameStackNote`/por frame chequear `sbrk(0) <= pool_top + HEADROOM`. El `test_kos_coexistence` ya hace esta clasificación (`KOS-heap/POOL!!/margin/STACK!!`).

### M1 — Migrar cuando R0/R1/R2 aterricen (en orden)

1. `wrappers.c:26-42` → usar `MEM_Owns/IsIslandPtr/IsReady` (R0). HECHO (2026-11-02): sin externs, sin `BlockSize`, owned nunca va a real free. Sintaxis PC OK; pendiente build PC completo + DC.
2. `Hunk_Begin_f` (`memory.c:33-46`) → `MEM_IslandMark(hunk_island)` (R2). HECHO (2026-11-02): Mark O(1) en vez de `GetIslandUsed(TAG_MAP)`; `Hunk_End` igual. Sintaxis PC OK.
3. `MEM_ZoneRegionTrack` seguir PC-only (`memory.c:221`). No llevar regiones a DC aunque la lib lo soporte: cuesta Internal.
4. `objs_common.mk` (bloque `WITH_RAMCAST_WRAP`) + `PLAN-eliminar-wrap-malloc.md`: congelado. Ese plan propone eliminar `--wrap`; este plan lo mantiene como Contrato C. Resolver contradicción explícitamente: NO eliminar wrap hasta que todo `malloc` de terceros (miniz/stb/SDL/ALDC) tenga macro explícita. Hasta entonces wrap es load-bearing.

### M2 — Verificación (la hace el usuario, sin toolchain DC aquí)

- PC: `./mkdc pc --rend gl [--debug]` + `test_pc` de ramcast + mapa `boss1/security` + `vid_restart` + `mem_stats/peaks`.
- DC emu: `./mkdc dc/cdi --update-bin` + `test_kos_coexistence → test_ramcast → SQ benches` en Flycast, serie con `WITH_SERIAL=yes`.
- HW (cuando toque): test SQ-sucio (R1.1) + sesión con `MEM_KOSSbrkHighWater` y `GameStackPeak` por mapa; aceptar si `sbrk_peak <= pool_top+HEADROOM` y `stack_peak < HEADROOM`.
  - VALIDADO 32MB HW (2026-11-02): Zone 1953/8192, Hunk 6458/21922, Global 482/512, KOS sbrk 32687KB rel (headroom 80KB), static 2028KB, GameStack 83/128, Internal 0KB. Sin problemas.
  - VALIDADO power2/16MB HW: Zone 2190/2560 (85%), Hunk 10270/11170 (92%), Global 482/512 (94%), sbrk 16303KB rel (headroom 80KB), GameStack 83/128. Pasa con ~900KB hunk y ~370KB zone libres.

## Orden y puertas de salida

1. R0 (API + `pool_size` + `heap 0`) → M0.1/M0.5 (canario sbrk). Sin riesgo HW.
2. R1.2 locks → M0 (stress). Si hay hitches audio, achicar secciones antes de seguir.
3. R1.1 SQ → M2 emu + HW. Si KOS `sq_*` rinde igual, quedarse con KOS (menos código propio).
4. R2 semántica → M1.1/M1.2 (wrappers + Hunk mark). Si `TAG_MAP` ya es disjunto, R2.2 es no-op verificado.
5. R3 solo si `fragmentation_score` o `mem_peaks` lo piden.

No hacer en este plan: TLSF/slabs, DMA DMAC, tocar VRAM (`pvr_mem_*`), eliminar `--wrap`, llevar regiones/IPC a DC, cambiar reparto `globals/heap/hunk` sin medir `InternalUsed` (`ram_main.c:292-300`).
