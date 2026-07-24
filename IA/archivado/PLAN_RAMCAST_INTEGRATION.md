# Ramcast Library Integration Plan

## Current API Mismatches

### 1. Init API incompatible

| Makroncast calls | Ramcast has |
|---|---|
| `MEM_Init(size_t initial_size)` | `Mem_Init(const MemConfig *config)` |
| `MEM_InitManagedHeap(size_t size)` | ❌ No existe |
| `MEM_InitIslands(size_t total_ram)` | ❌ No existe (islands on-demand) |

**Fix**: Reemplazar `ram_main.c` para usar `MemConfig` + `Mem_CreateIsland`. La `Mem_InitManagedHeap` ya no existe — el managed heap se configura en `MemConfig.heap_size`.

### 2. Funciones que ramcast no tiene (Makroncast-specific)

Estas están declaradas en `hal_ram.h` como `MEM_*` pero ramcast no las provee:

| Función | Estado | Plan |
|---|---|---|
| `MEM_InitManagedHeap` | ❌ No existe | Eliminar wrapper, configurar vía `MemConfig.heap_size` |
| `MEM_InitIslands` | ❌ No existe | Reemplazar lógica directamente en `ram_main.c` |
| `MEM_AnalyzeFragmentation` | ❌ No existe | Eliminar o stub |
| `MEM_CopyVRAM` | ❌ No existe | Implementar en Makroncast (no es parte de ramcast) |
| `MEM_Upload8to16` | ❌ No existe | Implementar en Makroncast (no es parte de ramcast) |
| `MEM_GetIslandUsed/Free/Capacity` | ❌ No existen | Ramcast no expone stats por tag de isla |

### 3. Funciones con firma diferente

| Makroncast | Ramcast |
|---|---|
| `MEM_Stats(void)` | `Mem_Stats(FILE *out, int level)` |
| `MEM_Check(const char *msg)` | `Mem_Check(const char *label)` — misma firma ✅ |
| `MEM_BlockSize(void*)` retorna `size_t` | `Mem_BlockSize(void*)` retorna `size_t` ✅ |
| `MEM_ZeroSQ(void *dest, size_t)` | `Mem_ZeroSQ(void *dest, size_t)` ✅ |
| `MEM_CopySQ(void *dest, const void *src, size_t)` | `Mem_CopySQ(void *dest, const void *src, size_t)` ✅ |

### 4. Tipos diferentes

| Makroncast `hal_ram.h` | Ramcast `types.h` |
|---|---|
| `mem_island_t` | `ramcast_island_t` (typedef a `mem_island_t`) |
| `mem_type_t` | `ramcast_type_t` (typedef a `mem_type_t`) |
| `ISL_STATIC` | `RAMCAST_ISL_STATIC` (alias `ISL_STATIC`) |
| `ISL_TRANSIENT` | `RAMCAST_ISL_TRANSIENT` (alias `ISL_TRANSIENT`) |

Los backward-compatible aliases existen en `types.h:34-45`:
```c
typedef ramcast_island_t   mem_island_t;
#define ISL_STATIC           RAMCAST_ISL_STATIC
```

Así que `mem_island_t` y `ISL_STATIC` funcionan directamente.

---

## Plan de Cambios

### Fase 1: Init — `ram_main.c`

**Antes:**
```c
Mem_Init(initial_size);
Mem_SetStackSafetyMargin(margin);
MEM_InitManagedHeap(heap_size);
Mem_CreateIsland("StaticPool", size, tag, type);
```

**Después:**
```c
MemConfig config = {
    .pool_addr  = NULL,       // auto
    .pool_size  = total_ram,  // from MEM_GetTotalRAM
    .heap_size  = heap_size,  // managed heap size
    .stack_margin = margin,   // stack safety margin
};
Mem_Init(&config);

globals_island = Mem_CreateIsland("StaticPool", globals_size, tag, ISL_STATIC);
hunk_island    = Mem_CreateIsland("HunkPool", hunk_size, tag, ISL_TRANSIENT);
```

### Fase 2: Wrappers — `ram_pc.c` / `ram_dc.c`

Eliminar wrappers de funciones que no existen en ramcast:
- `MEM_InitManagedHeap` → eliminar
- `MEM_InitIslands` → eliminar (lógica movida a `ram_main.c`)
- `MEM_AnalyzeFragmentation` → eliminar o dejar stub

Las funciones Makroncast-specific (`MEM_CopyVRAM`, `MEM_Upload8to16`) se implementan directamente en Makroncast (no pasan por ramcast).

### Fase 3: `cpu_dc.c` — fixes

```c
// Antes (BROKEN: no maneja overlapping):
void* CPU_Memmove(void *dest, const void *src, size_t count) {
    return Mem_Copy(dest, src, count);  // ← usa memcpy!
}

// Después:
void* CPU_Memmove(void *dest, const void *src, size_t count) {
    return Mem_Move(dest, src, count);  // ← usa memmove
}
```

### Fase 4: Memory tags — consistencia

Ramcast define `RAMCAST_TAG_USER_BASE = 1025`. Makroncast usa `RAM_TAG_USER_BASE = 1025` en `hal_ram.h`. Coinciden ✅

Pero ramcast usa tags tipo `int` mientras Makroncast usa `unsigned short` en `Z_TagMalloc`. Habría que verificar que no haya truncamiento.

---

## Resumen de archivos a tocar

| Archivo | Cambio |
|---|---|
| `src/backends/ram/ram_main.c` | Reescribir init con `MemConfig` |
| `src/backends/ram/ram_pc.c` | Eliminar `MEM_InitManagedHeap`, `MEM_AnalyzeFragmentation` stubs |
| `src/backends/ram/ram_dc.c` | Eliminar `MEM_InitManagedHeap`, `MEM_AnalyzeFragmentation` stubs |
| `src/backends/cpu/cpu_dc.c` | `CPU_Memmove` → `Mem_Move` |
| `src/backends/hal_ram.h` | Eliminar declaraciones de funciones que no existen |
| `src/common/header/memory.h` | Actualizar macros inline (`Z_Malloc` etc.) |

**Riesgo**: Medio. El init cambia de 2 pasos (`Mem_Init` + `Mem_InitManagedHeap`) a 1 paso (`Mem_Init` con `MemConfig`). Si `ram_main.c` se escribe incorrectamente, el pool no se configura bien y todo crash. Probar primero en PC, luego DC.

¿Quieres que implemente estas fases? [/Y/n]
