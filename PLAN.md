# Makroncast Memory Plan

## Problema

GLdc con LTO activo inlinea `malloc` → `__wrap_malloc` se salta → GLdc cae a dlmalloc → sbrk → consume el gap de memoria → eventual crash por corrupción de pila del kernel.

El freeze al cargar el mapa más simple probablemente sea esto.

## Solución Actual (parche en kosaio)

Hook `libGL.sh` que desactiva LTO en GLdc agregando `option(GLDC_USE_LTO OFF)` al CMakeLists.txt.

**Problemas de este approach:**
- Depende de que el hook se ejecute siempre (frágil)
- Deshabilita tests de GLdc permanentemente (deuda técnica)
- Margen de pila ajustado (`THD_KERNEL_STACK_SIZE + 64` en vez de 2MB)
- Sigue siendo una coreografía de múltiples componentes

## Plan B: Ramcast dentro de KOS

Reemplazar `koslib/malloc.c` (dlmalloc 2.7.2) por ramcast dentro de `libkallisti.a`.

### Ventajas

| Problema actual | Con ramcast en KOS |
|---|---|
| Hook `libGL.sh` + cfg | **Desaparece** — LTO irrelevante, `malloc` siempre va a ramcast |
| `--wrap=malloc` | **Desaparece** — ramcast ES el malloc del sistema |
| Margen `THD_KERNEL_STACK_SIZE + 64` | **Desaparece** — ramcast maneja su pool directamente |
| Patch de tests de GLdc | **Desaparece** |
| Modificaciones a lifecycle/core.sh | **Desaparece** |
| Bomba sbrk | **Eliminada** — pool fijo, sin crecimiento |

### Cómo funciona

```
Estado actual:
  malloc() → koslib/malloc.c (dlmalloc) → sbrk() → _sbrk_r() → mm_sbrk() (bump)

Con ramcast en KOS:
  malloc() → ramcast Mem_Alloc() → managed heap (first-fit, pool fijo)
```

newlib no se toca. Los wrappers reentrantes `_malloc_r` / `_free_r` apuntan a ramcast automáticamente porque llaman a `malloc`/`free`.

### Dependencias de ramcast a resolver

| Archivo | Dependencia KOS | Solución |
|---|---|---|
| `audit.c` | `sbrk()`, `_arch_mem_top`, `end[]` | Pasar pool fijo desde KOS o usar `_end`..`_arch_mem_top` directamente |
| `audit.c` | `_arch_mem_top` | Disponible en kernel |
| `stats.c` | `dbgio_printf` | Usar `printf` o `dbglog` del kernel |
| `asset.c` | `kos/fs.h` (fs_open, etc.) | Excluir condicionalmente (no necesario en kernel) |
| Locking | `ram_irq_disable/restore` | Ya es lo que usa KOS internamente |

### Pendiente de decisión

- **Islas**: Opción A (pool único, como dlmalloc hoy) vs isla kernel separada
- **Estrategia POOL**: Quake 2 podría usar islas con pool de tamaño fijo (anti-fragmentación estilo GTA3 PS2) como nueva estrategia en ramcast (`MEM_STRATEGY_POOL`)
- **Rama 2.2x**: Al no actualizarse casi nunca, el cambio es permanente en nuestro fork

### Assets

- `scripts/registry/hooks/libGL.sh` — hook actual (eliminar si migramos a ramcast en KOS)
- `scripts/engine/ports/lifecycle.sh:37-45` — guarda de hook (eliminar)
- `scripts/engine/ports/core.sh:171-184` — guarda de hook (eliminar)
- `data/cfg/gldc.cfg.default` — config actual (eliminar)
- `src/backends/os/main_dc.c:110` — margen de pila (simplificar)
- `src/common/wrappers.c:37-45` — `__wrap_malloc` (eliminar, ya no necesario)
