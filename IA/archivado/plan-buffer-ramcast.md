# Plan: Integración del Buffer API de Ramcast en Makroncast

> Actualizado: 2026-07-30 - tras revisar cambios recientes en ramcast y makroncast.

---

## Resumen de cambios recientes

### En ramcast (HEAD: `a23985c`)

| Cambio | Detalle |
|---|---|
| **Buffer API** | Nuevo: `Mem_BufferCreate/CreateDynamic`, accessors, `Mem_BufferLoad/Zero/Fill/Resize/Destroy`, navegación (`Find/First/Next/Count`), dump (`DumpBuffers/DumpAllBuffers`) |
| **Island Lock** | `Mem_IslandLock/Unlock` - bloquea creación/destrucción de buffers en runtime |
| **Internal Island** | Pool separado de 1MB para headers DYNAMIC y debug companion |
| **SQ refactor** | `Mem_ZeroSQ/CopySQ/Set32` → platform dispatch (`platform_mem_*_sq`). Transparente. |
| **`Mem_SetPrintFunc` removido** | `RAMCAST_LOG` ahora usa `RAMCAST_PRINTF` directo (printf/dbgio_printf). Ya no hay function pointer. |
| **Stats consolidados** | `Mem_GetStats(MemStats*)`, `Mem_GetTagStats(MemStats*, int)`. Eliminados `Mem_GetTotalUsed/IslandUsed/...` individuales. |

### En Makroncast (reciente)

| Commit | Cambio | Relevancia para buffers |
|---|---|---|
| `6856e0f2` | **Hunk ahora dinámico** = `total_ram - globals - heap`. Ya no es tamaño fijo. | La isla hunk ahora aprovecha toda la RAM sobrante. Importante para buffers nombrados: más espacio disponible. |
| `6c36e7af` | Debug stubs `__attribute__((weak))` + flag `WITH_RAMCAST_DEBUG` | Patrón limpio para añadir stubs de `Mem_Buffer*` si se necesitan. |
| `eda507ac` | Remove stb, stb_image_resize, stb_vorbis | Reduce BSS, libera memoria para buffers. |

---

## Fase 0: Limpieza de API (riesgo: bajo)

### 0.1 Eliminar `MEM_SetPrintFunc` (dead code)

Ramcast eliminó `Mem_SetPrintFunc`. Makroncast ya lo tiene como no-op, pero es código muerto.

**Archivos a tocar:**

| Archivo | Acción |
|---|---|
| `hal_ram.h:161` | Eliminar declaración `void MEM_SetPrintFunc(...)` |
| `memory.h:77` | Eliminar `#define Mem_SetPrintFunc MEM_SetPrintFunc` |
| `ram_pc.c:260-263` | Eliminar implementación no-op |
| `ram_dc.c:256-259` | Eliminar implementación no-op |
| `sys_dc.c:135` | Eliminar llamada `MEM_SetPrintFunc((void(*)(...))Com_Printf)` |

En DC, `RAMCAST_LOG` ahora va a `dbgio_printf()` (serial) automáticamente. No se pierde funcionalidad - los logs de ramcast en early init iban al serial igual.

### 0.2 Actualizar comentario de tiers en `ram_main.c`

El comentario de distribución de RAM (líneas 37-43) está desactualizado tras `6856e0f2`:

```
# Antes (obsoleto):
#   <= 16 MB    1024 KB    3 MB     5 MB
#   <= 32 MB    2 MB       6 MB     16 MB
#   > 32 MB     4 MB       128 MB   256 MB

# Ahora (real):
#   <= 16 MB    1088 KB    4 MB     resto
#   <= 32 MB    2 MB       6 MB     resto
#   > 32 MB     4 MB       12 MB    resto
```

Y en PC se pasa `heap_size=0` → el default es 12MB, no 128MB.

---

## Fase 1: Añadir wrappers del Buffer API (riesgo: bajo)

Añadir declaraciones `MEM_Buffer*` + implementaciones 1:1 en el puente. Sin tocar código existente.

### 1.1 `hal_ram.h` - nuevas declaraciones

Al final del archivo, nueva sección:

```c
/* ================================================================
 *  BUFFER API (named, taggable buffers within islands)
 * ================================================================ */

/* Opaque buffer handle */
typedef void *mem_buffer_t;

/* Buffer type */
typedef enum {
    BUF_STATIC  = 0,
    BUF_DYNAMIC = 1
} mem_buf_type_t;

/* Creation */
mem_buffer_t MEM_BufferCreate(mem_island_t island, const char *name, size_t size, int tag);
mem_buffer_t MEM_BufferCreateDynamic(const char *name, size_t initial_size, size_t max_size, int tag);

/* Accessors */
void            *MEM_BufferData(mem_buffer_t buf);
const char      *MEM_BufferName(mem_buffer_t buf);
size_t           MEM_BufferSize(mem_buffer_t buf);
size_t           MEM_BufferCapacity(mem_buffer_t buf);
int              MEM_BufferTag(mem_buffer_t buf);
mem_buf_type_t   MEM_BufferType(mem_buffer_t buf);
mem_island_t     MEM_BufferIsland(mem_buffer_t buf);

/* Operations */
void  MEM_BufferLoad(mem_buffer_t buf, const void *data, size_t size);
void  MEM_BufferZero(mem_buffer_t buf);
void  MEM_BufferFill(mem_buffer_t buf, uint8_t val);
int   MEM_BufferResize(mem_buffer_t buf, size_t new_size);
void  MEM_BufferDestroy(mem_buffer_t buf);

/* Navigation */
mem_buffer_t MEM_BufferFind(mem_island_t island, const char *name);
mem_buffer_t MEM_BufferFirst(mem_island_t island);
mem_buffer_t MEM_BufferNext(mem_buffer_t buf);
int          MEM_BufferCount(mem_island_t island);

/* Dump */
void MEM_DumpBuffers(mem_island_t island);
void MEM_DumpAllBuffers(void);

/* Island Lock */
void MEM_IslandLock(mem_island_t island);
void MEM_IslandUnlock(mem_island_t island);
```

### 1.2 `ram_pc.c` + `ram_dc.c` - wrappers

Implementar cada función como delegación directa, ej:

```c
mem_buffer_t MEM_BufferCreate(mem_island_t island, const char *name, size_t size, int tag) {
    return (mem_buffer_t)Mem_BufferCreate((ramcast_island_t)island, name, size, tag);
}
```

Los casts `mem_island_t` ↔ `ramcast_island_t` son necesarios porque `hal_ram.h` define `mem_island_t` como `void*` y ramcast usa `struct ramcast_island_s*`. Ambos son punteros, el cast es seguro.

---

## Fase 2: Reemplazar allocs internos por buffers con nombre (riesgo: medio)

### 2.1 `ram_main.c` - Island probes → buffers

Los probes actuales en `MEM_InitIslands()` (líneas 96-97, 114-115) son candidatos obvios:

```c
// Antes:
void *heap_probe  = Mem_Alloc(1);
void *stat_probe = Mem_IslandAlloc(globals_island, 1);
void *hunk_probe = Mem_IslandAlloc(hunk_island, 1);

// Después:
mem_buffer_t stat_probe_buf = MEM_BufferCreate(globals_island, "probe_static", 1, TAG_NONE);
mem_buffer_t hunk_probe_buf = MEM_BufferCreate(hunk_island, "probe_hunk", 1, TAG_NONE);
// liberar al final:
MEM_BufferDestroy(stat_probe_buf);
MEM_BufferDestroy(hunk_probe_buf);
```

### 2.2 `globals_island` - 23 allocs candidatos

Ver inventario completo en `IA/inventario-buffers-makroncast.md` §1.1. Prioridad alta:

| Buffer actual | Nombre propuesto | Motivo |
|---|---|---|
| `cmd_text.data` (8192B) | `"cmd_text"` | Uno de los más accedidos |
| `defer_text_buf` (8192B) | `"cmd_defer"` | Idem |
| `mod_known` (128KB) | `"model_registry"` | Grande, debug útil |
| `r_images` (128KB) | `"image_registry"` | Ya usa TAG_RENDERER en heap, mover a island |
| `gl_buf.*` (5 × ~40KB) | `"gl_vtx"`, `"gl_tex0"`, `"gl_tex1"`, `"gl_clr"`, `"gl_idx"` | VBO dinámico, pop-last para resize |
| `s_rawsamples` | `"audio_mix"` | Audio crítico |
| `known_sfx` | `"sfx_registry"` | Audio |

### 2.3 `hunk_island` - buffers nombrados para el surface cache

La surface cache (`sw_surf.c:342`) asigna `sc_base` con `Mem_IslandAlloc(hunk_island, size + 64)`. Con buffer nombrado:

```c
mem_buffer_t sc_buf = MEM_BufferCreate(hunk_island, "surface_cache", size + 64, TAG_RENDERER);
sc_base = (surfcache_t *)MEM_ALIGN_UP(MEM_BufferData(sc_buf), 64);
```

Beneficio: `MEM_DumpBuffers(hunk_island)` muestra exactamente cuánto ocupa el surface cache.

---

## Fase 3: `sizebuf_t` → buffers nombrados (riesgo: alto)

Los 14 `sizebuf_t` del inventario (§3 del doc de inventario) pueden migrarse. La estrategia:

### 3.1 Buffers de stack → `MEM_BufferCreateDynamic` reusable

Los 4 críticos en stack (65KB, 32KB×2, 16KB) deben moverse a heap **ya**, incluso sin Buffer API:

| Stack actual | Tamaño | Archivo | Solución |
|---|---|---|---|
| `buffer[65536]` | 65KB | `sv_save.c:79` | `MEM_BufferCreateDynamic("sv_copy", 65536, 0, TAG_TEMP)` reutilizable |
| `buf_data[32768]` | 32KB | `sv_entities.c:564` | Ídem, `"sv_demo_msg"` |
| `buf_data[32768]` | 32KB | `sv_cmd.c:557` | Ídem, `"sv_record_hdr"` |
| `dec[8192]` | 16KB | `adpcm_music.c:121` | `"adpcm_dec"` |

### 3.2 `sizebuf_t` inline en structs → sin cambio (por ahora)

Los `sizebuf_t` embebidos en `server_t`, `client_t`, `netchan_t` (`message`, `datagram`, `multicast`) son arrays fijos inline. Migrarlos requeriría cambiar las structs - alto riesgo, bajo beneficio inmediato.

### 3.3 `cmd_text` → buffer nombrado

Ya está en `globals_island` (8192B). La migración es directa:

```c
// Antes:
cmd_text.data = Mem_IslandAlloc(globals_island, CMD_BUF_SIZE);
cmd_text.maxsize = CMD_BUF_SIZE;

// Después:
mem_buffer_t cmd_buf = MEM_BufferCreate(globals_island, "cmd_text", CMD_BUF_SIZE, TAG_UI);
cmd_text.data = MEM_BufferData(cmd_buf);
cmd_text.maxsize = MEM_BufferSize(cmd_buf);
```

---

## Fase 4: Island Lock para secciones críticas (riesgo: bajo)

Añadir `MEM_IslandLock/Unlock` alrededor de frames:

| Punto | Isla | Motivo |
|---|---|---|
| `CL_Frame()` inicio | `globals_island` | Evitar create/destroy durante render |
| `CL_Frame()` fin | `globals_island` | Re-habilitar |
| Carga de mapa | `hunk_island` (unlock) | Permitir allocs de mapa |
| Juego activo | `hunk_island` (lock) | Proteger datos de mapa |

No es crítico hoy porque no se crean/destruyen buffers en runtime, pero sienta las bases.

---

## Fase 5: Comandos de consola para debug (riesgo: bajo)

Añadir en `memory.c`:

```
] mem_buffers [island]  → MEM_DumpBuffers(island) o MEM_DumpAllBuffers()
] mem_buffer_find <name> → busca por nombre en todas las islas
] mem_lock <island>      → MEM_IslandLock
] mem_unlock <island>    → MEM_IslandUnlock
```

---

## Orden de implementación

| Fase | Descripción | Riesgo | Esfuerzo | Depende de |
|---|---|---|---|---|
| **0** | Limpiar `MEM_SetPrintFunc` + comentario tiers | Bajo | 30min | - |
| **1** | Wrappers `MEM_Buffer*` en puente | Bajo | 1h | Fase 0 |
| **2** | Reemplazar allocs en islas por buffers | Medio | 2-3h | Fase 1 |
| **3** | Stack arrays → `MEM_BufferCreateDynamic` | Alto | 2h | Fase 1 |
| **4** | Island Lock en frames | Bajo | 1h | Fase 1 |
| **5** | Comandos de consola | Bajo | 1h | Fase 1 |

**Recomendación:** Fase 0 + Fase 1 primero (no rompen nada, habilitan todo lo demás). Fase 3 (stack arrays en DC) es la más urgente por riesgo de stack overflow.

---

## Notas

- Verificar que la libramcast enlazada tenga el Buffer API. La versión actual en `/home/daniel/Documents/projects/ramcast` (HEAD `a23985c`) lo incluye.
- El tipo `ramcast_buffer_t` = `struct ramcast_buffer_s *`. En el puente usamos `mem_buffer_t` = `void *` para mantener la opacidad.
- Los buffers STATIC usan el bump allocator de la isla → pop-last permite recuperar espacio del último buffer. Los DYNAMIC usan `Mem_Realloc` interno.
- `Mem_ClearIsland` incrementa el epoch → invalida todos los buffers en O(1). No hay que destruirlos manualmente en cambio de mapa.
