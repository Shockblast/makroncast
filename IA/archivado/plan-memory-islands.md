# Plan: Memory Islands & TAG_Other Leak

## 1. Sound Island (`sound_island`)

### Problema
Las allocaciones de audio (buffers de decodificación temporal, sfxcache)
comptien con UI, FS, Game, Client, etc. en el Managed Heap.

### Solución
Crear un managed heap separado para sonido, permitiendo alloc/free
individual sin tocar el heap principal.

### Cambios necesarios

#### `ram_main.c`
```c
// Agregar al final de Bridge_RAM_InitIslands:
static mem_island_t sound_heap = NULL;

size_t sound_size;
if (total_ram <= MEM_MB(16))
    sound_size = MEM_KB(512);   // DC stock: solo streaming
else if (total_ram <= MEM_MB(32))
    sound_size = MEM_MB(1);     // DC 32 MB
else
    sound_size = MEM_MB(32);    // PC

sound_heap = Mem_CreateIsland("SoundHeap", sound_size,
    RC_TAG_USER_BASE + 23, ISL_STATIC);
if (sound_heap)
    sound_heap->strategy = MEM_STRATEGY_MANAGED;  // first-fit con free
```

#### `memory.h`
```c
extern mem_island_t sound_heap;

// Helper alloc para sonido (va al sound_heap, no al managed heap general)
static inline void *Sound_Alloc(size_t size) {
    return Mem_IslandAlloc(sound_heap, ALIGN_UP(size, 32));
}
```

#### Archivos de sonido a modificar
| Archivo | Cambio |
|---------|--------|
| `src/backends/sound/sfx/sfx_main.c:31` | `Z_TagMalloc(..., TAG_SOUND)` → `Sound_Alloc()` |
| `src/backends/sound/sfx/sfx_main.c:62` | `Z_TagMalloc(..., TAG_SOUND)` → `Sound_Alloc()` |
| `src/backends/sound/files/ogg.c:26` | `Z_TagMalloc(..., TAG_SOUND)` → `Sound_Alloc()` |
| `src/backends/sound/files/wav.c` | Buscar `Z_Malloc`/`Z_TagMalloc` y cambiar |
| `src/backends/sound/files/adpcm.c` | Buscar `Z_Malloc`/`Z_TagMalloc` y cambiar |

### Nota
Los +86 KB/mapa de `TAG_Other` NO son sonido — son filesystem + server.
La sound_island los aisla pero no los elimina.

---

## 2. TAG_Other Leak (+86 KB por mapa)

### Causa
Asignaciones tag-0 (Z_Malloc sin tag) que no se liberan entre mapas:

| Subsistema | Archivo | Tamaño aprox | ¿Se puede retag? |
|-----------|---------|-------------|------------------|
| Pack entries | `fs_main.c:1009,1078` | ~200-800 KB | ✅ YA HECHO (`TAG_FILESYSTEM`) |
| Server client_entities | `yquake2/sv_init.c:498` | ~410 KB (SP) | ❌ yquake2 (submodulo) |
| Server clients array | `yquake2/sv_init.c:496` | ~60 KB (SP) | ❌ yquake2 |

### Solución
Override Tier 4 de `sv_init.c` en `src/server/sv_init.c`.

#### Archivos a crear:
- `src/server/sv_init.c` — copia de `yquake2/src/server/sv_init.c`
  con `Z_Malloc` → `Z_TagMalloc(..., TAG_CLIENT)`

#### Archivos a modificar:
- `objs_pc.mk` / `objs_dreamcast.mk` — reemplazar `yquake2/.../sv_init.o`
  por `src/server/sv_init.o`
- `objs_common.mk` — agregar `src/server/sv_init.o` con la plataforma
  correspondiente

### Beneficio esperado
- Server entities pasan de tag-0 a `TAG_CLIENT` → bajan `TAG_Other`
- Aunque se mueven de tag, el **consumo real de RAM no cambia**
- El `mem_snapshot` mostraría exactamente dónde crece cada cosa
