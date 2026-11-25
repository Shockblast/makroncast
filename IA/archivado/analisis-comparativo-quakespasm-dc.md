# Analisis Comparativo: Makroncast vs QuakeSpasm-DC
# Estabilidad en Dreamcast - Investigacion Completa

**Fecha:** 2026-07-25
**Objetivo:** Entender por que QuakeSpasm-DC (Quake 1) es estable (5+ horas sin crash) y Makroncast (Quake 2) crashea al iniciar, y documentar como replicar esa estabilidad.

---

## Tabla de Contenidos

1. [Resumen Ejecutivo](#1-resumen-ejecutivo)
2. [Tabla Comparativa Rapida](#2-tabla-comparativa-rapida)
3. [Arquitectura de Inicio (Startup Sequence)](#3-arquitectura-de-inicio)
4. [Sistema de Memoria](#4-sistema-de-memoria)
5. [Renderer PVR/GLdc - El Corazon del Problema](#5-renderer-pvrgldc)
6. [Sonido](#6-sonido)
7. [Manejo de Errores](#7-manejo-de-errores)
8. [Causas Probables del Crash (Ranked)](#8-causas-probables-del-crash)
9. [Plan de Accion Concreto](#9-plan-de-accion)
10. [Lecciones Clave de QuakeSpasm-DC](#10-lecciones-clave)
11. [Referencias de Archivos](#11-referencias-de-archivos)

---

## 1. Resumen Ejecutivo

QuakeSpasm-DC es un port de Quake 1 para Dreamcast que logra estabilidad extrema (5+ horas sin crash) gracias a tres principios fundamentales:

1. **Conservadurismo de memoria**: Propea la RAM disponible, reserva 1.5MB de safety margin, y nunca intenta usar "toda la RAM disponible".
2. **Defensa en profundidad**: Near-plane clipping, list ordering enforcement, OOM fallbacks, context caching -- multiples capas de proteccion contra crashes.
3. **Renderer PVR directo**: En vez de usar GLdc (OpenGL 1.x sobre PVR), QuakeSpasm-DC tiene un renderer custom que sube vertices directamente al Tile Accelerator via store queues, con clipping近平面 y manejo de VRAM explicito.

Makroncast depende completamente de GLdc para la traduccion OpenGL→PVR, sin clipping近平面, sin OOM checks, y con una deteccion de RAM que puede sobre-comprometer la memoria del sistema.

---

## 2. Tabla Comparativa Rapida

| Area | QuakeSpasm-DC (Estable) | Makroncast (Crash) | Riesgo |
|------|------------------------|--------------------|---------|
| **RAM detection** | `DC_HeapSize()`: sbrk() vs _arch_mem_top, reserva 1.5MB, cap 11MB | Raw `_arch_mem_top - 0x8c000000` sin overhead accounting | **CRITICO** |
| **Thread stack** | 32KB explicito via `DC_InitThreadStack()` | 16KB default de KOS (sin modificar) | **MEDIO** |
| **Hunk allocation** | 1 malloc grande (~8MB) para todo el hunk | 5MB island fija (HunkPool) con emergency fallback | **ALTO** |
| **Heap/Zone** | zone.c clasico, 256KB en DC / 4MB en PC | Ramcast managed heap con `heap_size=0` (auto-sizing) | **ALTO** |
| **PVR renderer** | Custom PVR: pvr_alloc, pvr_clip, pvr_context, pvr_backend | GLdc OpenGL 1.x via SDL2 (sin control directo del TA) | **CRITICO** |
| **Near-plane clipping** | SI existe (`pvr_clip.c`) -- previene TA hang por NaN/Inf | NO existe -- vertices detras de camara van directo a GLdc | **CRITICO** |
| **VRAM management** | Custom allocator con bitmask de 2KB blocks + fallback | Sin management -- depende de GLdc internamente | **ALTO** |
| **List ordering** | Bitmask enforcement OP→PT→TR, drop illegal reopens | Sin enforcement, `autosort_enabled = GL_FALSE` | **MEDIO** |
| **Vertex submission** | Direct to TA via store queues (sin RAM vertex lists) | Acumula ~304KB en RAM, glDrawElements | **MEDIO** |
| **Context caching** | Dirty-flag tracking, minimiza poly header resubmission | Sin caching -- GLdc maneja internamente | **BAJO** |
| **Error display** | `Sys_DC_FatalScreen()`: bfont_draw_str + stack trace on-screen | `OS_Error()`: solo `write(1,...)` a serial + infinite loop | **ALTO** |
| **Sound** | SDL audio a 22050Hz retail DC, DMA ring buffer simple | OpenAL (ALDC) a 44100Hz, 64 sources, 128KB buffers | **MEDIO** |
| **Back-face culling** | Deshabilitado (evita winding order bugs entre Quake/PVR) | Habilitado (`GL_CULL_FACE` on) | **MEDIO** |
| **Build optimization** | `-Os` default (minimiza codigo → mas RAM para hunk), `-O3` hot paths | `-O2` general | **BAJO** |
| **Error recovery** | `arch_exit()` a BIOS, error visible en pantalla | Infinite loop sin output visual | **ALTO** |
| **KOS flags** | INIT_DEFAULT, INIT_CDROM, INIT_CONTROLLER, INIT_KEYBOARD, INIT_MOUSE, INIT_VMU, INIT_NET | INIT_IRQ, INIT_FS_ALL, INIT_CDROM, INIT_CONTROLLER | **BAJO** |

---

## 3. Arquitectura de Inicio

### 3.1 QuakeSpasm-DC (Estable)

**Archivo:** `Quake/main_sdl.c`

```c
// Lineas 51-52: KOS init flags - ejecutados por crt0 ANTES de main()
KOS_INIT_FLAGS(INIT_DEFAULT | INIT_CDROM | INIT_CONTROLLER | 
               INIT_KEYBOARD | INIT_MOUSE | INIT_VMU | INIT_NET);

// Lineas 54-68: Stack de 32KB para el main thread
#define MAIN_STACK_SIZE (32 * 1024)
static void DC_InitThreadStack(void) {
    kthread_t *current = thd_get_current();
    if (current) {
        void *new_stack = malloc(MAIN_STACK_SIZE);
        if (new_stack) {
            current->stack = new_stack;
            current->stack_size = MAIN_STACK_SIZE;
            current->flags |= THD_OWNS_STACK;
        }
    }
}

// Lineas 70-97: Deteccion conservadora de RAM
static int DC_HeapSize(void) {
    const size_t reserve = 3 * 512 * 1024;    // 1.5MB reserve
    const size_t floor = MINIMUM_MEMORY_LEVELPAK; // ~6.3MB minimo
    const size_t ceiling = (HW_MEMSIZE > HW_MEM_16) ? 26*1024*1024 : 11*1024*1024;
    uintptr_t brk = (uintptr_t)sbrk(0);       // Punto actual del heap
    
    if (brk == 0 || brk == (uintptr_t)-1 || brk >= _arch_mem_top)
        return (int)floor;
    
    avail = (size_t)(_arch_mem_top - brk);     // RAM disponible real
    if (avail > reserve + floor) avail -= reserve; // Reserva 1.5MB
    if (avail > ceiling) avail = ceiling;       // Cap: 11MB retail, 26MB NAOMI
    if (avail < floor) avail = floor;           // Minimo garantizado
    return (int)avail;
}

int main(int argc, char *argv[]) {
    DC_InitThreadStack();                       // Step 1: Stack 32KB
    dbgio_dev_select("fb");                     // Step 2: Debug a framebuffer
    SDL_SetHint("SDL_DC_VIDEO_MODE", "SDL_DC_OPENGL_VIDEO");
    SDL_SetHint("SDL_VIDEO_DOUBLE_BUFFER", "1");
    
    Sys_InitSDL();                              // Step 3: SDL_Init(0)
    Sys_Init();                                 // Step 4: Basedir, CPU detect
    
    parms.memsize = DC_HeapSize();              // Step 5: RAM conservadora
    parms.membase = malloc(parms.memsize);      // Step 6: 1 solo malloc para hunk
    if (!parms.membase)
        Sys_Error("Not enough memory free");
    
    Host_Init();                                // Step 7: Todo el motor
    // Main loop...
}
```

**Secuencia Critica:**
1. KOS init flags ejecutan ANTES de main() -- toda la esta listo
2. Stack de 32KB reemplaza el default de 16KB -- previene overflow
3. `sbrk(0)` propea la memoria real usada -- no asume nada
4. 1.5MB de reserva para SDL, sonido, networking, temp allocs
5. Cap a 11MB para retail DC (16MB total)
6. Un solo `malloc()` grande para todo el hunk de Quake
7. `Host_Init()` inicializa todo el motor en un contexto seguro

### 3.2 Makroncast (Crash)

**Archivo:** `src/backends/os/main_dc.c`

```c
// Lineas 88-93: KOS init flags - menos subsystems
KOS_INIT_FLAGS(
    INIT_IRQ |
    INIT_FS_ALL |
    INIT_CDROM |
    INIT_CONTROLLER
);
// Faltan: INIT_KEYBOARD, INIT_MOUSE, INIT_VMU, INIT_NET (intencional para net)

// Lineas 100-104: Debug output seguro (sin malloc)
static void early_puts(const char *s) {
    write(1, s, strlen(s));  // Raw write, no newlib stdio
}

int main(int argc, char **argv) {
    dbgio_dev_select("scif");  // Debug a serial (INVISIBLE en TV)
    early_puts("=== Makroncast main() START ===\n");
    atexit(halt_execution);    // Infinite loop si main() retorna
    
    // Linea 118: DETECCION DE RAM SIN OVERHEAD ACCOUNTING
    size_t total_ram = (size_t)_arch_mem_top - 0x8c000000;
    // Para 16MB DC: total_ram = 16,777,216 bytes (16MB exacto)
    // PERO la memoria real disponible es ~12-12.5MB
    // (KOS kernel + ELF BSS + SDL/GLdc overhead = ~3.5-4MB)
    
    // Linea 122: heap_size = 0 (auto-sizing desconocido)
    MEM_InitIslands(total_ram, 0, THD_KERNEL_STACK_SIZE + 64);
    // THD_KERNEL_STACK_SIZE = 16384 (16KB default KOS)
    
    MEM_IslandAlloc(globals_island, 256);  // Safety padding
    MEM_IslandAlloc(hunk_island, 256);     // Safety padding
    MEM_IslandAlloc(globals_island, MEM_KB(256)); // FS Cache
    
    Qcommon_Init(dc_argc, dc_argv);  // Inicia motor
}
```

**Diferencias Criticas:**

| Paso | QuakeSpasm-DC | Makroncast | Impacto |
|------|--------------|------------|---------|
| RAM detection | `sbrk(0)` probing + 1.5MB reserve + 11MB cap | `_arch_mem_top - 0x8c000000` raw | **RAM overcommitment** |
| Thread stack | 32KB explicito (`DC_InitThreadStack`) | 16KB default KOS | **Stack overflow potential** |
| Hunk allocation | 1 malloc grande (~8MB) | 5MB island + emergency 4MB | **Hunk exhaustion** |
| Error visibility | Serial + framebuffer (bfont) | Solo serial | **Crash invisible** |
| heap_size | Conocido (1 malloc) | 0 (auto-sizing) | **Heap size unknowable** |
| Safety margin | 1.5MB explicito | Ninguno | **No safety net** |

---

## 4. Sistema de Memoria

### 4.1 QuakeSpasm-DC (Estable)

**Filosofia:** Un solo bloque grande, minimal fragmentacion.

```
16MB Dreamcast Retail
├─ KOS kernel + ELF BSS:     ~3MB   (estimado)
├─ Quake Hunk (1 malloc):    ~8MB   (DC_HeapSize retorna ~11MB pero
│   ├─ Hunk bajo: crece →      │     malloc consume overhead del heap)
│   ├─ Cache (evictable):      │
│   └─ Hunk alto: ← crece     │
├─ Zona (small allocs):      256KB  (vs 4MB en PC)
├─ Sound DMA buffer:          ~32KB
├─ Reserve (SDL, net, temp):  ~1.5MB
└─ Free:                      ~3MB
```

**Caracteristicas Clave:**
- **Zona de 256KB** (`zone.c` linea `DYNAMIC_SIZE 0x40000`): Para Quake 1, las allocaciones de zona son pequenas (strings, cvars, estructuras). En PC usa 4MB, en DC 256KB.
- **Hunk clasico**: El hunk de Quake crece en ambas direcciones desde un bloque contiguo. `Hunk_Alloc` es un bump allocator O(1). `Hunk_Free` es un mark-and-reset.
- **Sin --wrap=malloc**: No redirecciona allocaciones estandar. Todo va por malloc/newlib directamente.
- **Sin islands**: No hay sistema de islas ni tags. Solo hunk + zona + cache.

### 4.2 Makroncast (Crash)

**Filosofia:** Sistema de islas con Ramcast, multiple allocator paths.

```
16MB Dreamcast Retail
├─ ELF BSS:                  ~3MB   (Quake 2 es grande, linked estatico)
├─ KOS kernel stack:          64KB
├─ Ramcast pool:             ~13MB  (= _arch_mem_top - 0x8c000000)
│   ├─ StaticPool:          1,088KB  (globals_island)
│   │   ├─ 256 bytes         padding
│   │   ├─ FS Cache:         256KB
│   │   └─ mod_known[512], gl_bufs, scrap: ~831KB
│   ├─ HunkPool:            5,120KB  (hunk_island)
│   │   ├─ 256 bytes         padding
│   │   └─ BSP collision, model data
│   └─ Managed Heap:        ~6.5MB   (heap_size=0, auto-sized)
│       ├─ Z_Malloc/Z_TagMalloc
│       ├─ --wrap=malloc redirects
│       ├─ OpenAL: 64 sources + 4x32KB music = 128KB (AICA, untracked)
│       └─ stb_image, stb_vorbis temp buffers
└─ PVR VRAM: 8MB
    ├─ Reserved:             1MB     (GFX_ReserveVRAM)
    └─ GLdc:                 ~7MB
```

**Problemas Identificados:**

#### 4.2.1 RAM Overcommitment (CRITICO)

```c
// main_dc.c:118
size_t total_ram = (size_t)_arch_mem_top - 0x8c000000;
```

En Dreamcast retail: `_arch_mem_top = 0x8D000000` (16MB). Esto da `total_ram = 16,777,216 bytes`.

Pero la memoria REAL disponible es:
- ELF text + data + BSS: ~3MB (Quake 2 linked estatico es grande)
- KOS kernel structures: ~100KB
- SDL/GLdc overhead: ~500KB-1MB
- **Real disponible: ~12-12.5MB**

Si Ramcast intenta usar 16MB completos, se superpone con:
- Estructuras del kernel KOS
- Datos del ELF que KOS necesita
- Stack del kernel
- Buffers internos de SDL

**Resultado**: Corrupcion silenciosa de memoria → crash aleatorio durante gameplay o startup.

**Solucion (QuakeSpasm-DC)**:
```c
// Usar sbrk(0) para saber la memoria REAL usada
uintptr_t brk = (uintptr_t)sbrk(0);
avail = (size_t)(_arch_mem_top - brk);
avail -= 1536 * 1024;  // 1.5MB reserve
return MIN(avail, 11 * 1024 * 1024);  // Cap 11MB
```

#### 4.2.2 Hunk Island de 5MB es Marginal (ALTO)

Quake 2 maps grandes pueden usar 4-6MB de hunk:
- `base1.bsp`: ~4.5MB
- `security.bsp`: ~5.2MB
- `mptem1.bsp`: ~6MB (mapa custom grande)

Cuando el hunk se llena (`memory.c:56`):
```c
Com_Error(ERR_FATAL, "Hunk_Alloc: Failed to allocate %zu bytes (Used: %zu/%zu)",
    size, MEM_GetIslandUsed(TAG_MAP), MEM_GetIslandCapacity(TAG_MAP));
```
→ `Sys_Error` → `OS_Error` → infinite loop → Dreamcast frozen.

**QuakeSpasm-DC** no tiene este problema porque:
1. Quake 1 maps son mas simples (~3-4MB max)
2. El hunk es un malloc grande (~8MB), no una isla fija de 5MB
3. Si el malloc falla, `Sys_Error` muestra el error en pantalla

#### 4.2.3 heap_size=0 es Peligroso (ALTO)

```c
MEM_InitIslands(total_ram, 0, THD_KERNEL_STACK_SIZE + 64);
```

El segundo argumento es 0. Esto significa que el managed heap depende de como Ramcast auto-sizea el espacio restante en el pool despues de crear las islas. No hay garantia de que sea suficiente.

**Impacto**: `Z_Malloc`/`MEM_Alloc` pueden fallar sin fallback. No hay `Com_Error` o handler -- simplemente NULL pointer.

#### 4.2.4 Emergency Hunk Roba Memoria (MEDIO)

```c
// memory.c:34-38
if (!hunk_island) {
    Com_Printf("Hunk_Begin: Warning, hunk_island not initialized.\n");
    hunk_island = MEM_CreateIsland("HunkEmergency", MEM_MB(4), TAG_MAP, ISL_TRANSIENT);
}
```

Si `hunk_island` nunca se creo (fallo de init), el motor crea un island de 4MB desde el managed heap en un momento impredecible. Esto puede empujar al sistema sobre el limite.

#### 4.2.5 --wrap=malloc Fragilidad (MEDIO)

Los guards en `wrappers.c` son correctos pero dependen de un layout specifico de memoria:
```c
static inline qboolean ptr_in_island(const void *ptr) {
    return (const uint8_t *)ptr < (const uint8_t *)ramcast_fast_head
        || (const uint8_t *)ptr >= (const uint8_t *)ramcast_managed_heap_end;
}
```

Si el layout de Ramcast cambia (ej: islas colocadas entre heap blocks), este check se rompe y `__wrap_free` llama `Mem_Free` en un pointer bump-allocated → corrupcion de heap.

#### 4.2.6 Z_Init es No-Op (BAJO)

```c
// memory.h:127
static inline void Z_Init(void) { }
```

`Z_Init()` es completamente vacio. Todo va directamente a Ramcast via inline wrappers. No hay zone allocator clasico de Quake, no hay Z_Heap size limit, no hay fragmentation protection. La fatiga de memoria es impredecible.

---

## 5. Renderer PVR/GLdc - El Corazon del Problema

Esta es el area mas critica. QuakeSpasm-DC tiene un renderer PVR custom con multiples mecanismos de proteccion que Makroncast no tiene.

### 5.1 Near-Plane Clipping (CRITICO)

**Problema**: El hardware PVR NO tiene near-plane clipper. Si un vertice esta detras del ojo (`w <= 0`), la division de perspectiva `1/w` produce infinity o NaN que HANG el Tile Accelerator. Se requiere hard reboot.

**QuakeSpasm-DC** (`pvr_clip.c`):

```c
// Test de visibilidad por vertice
static inline unsigned VisMaskTri(const clipvert_t *v) {
    unsigned mask = 0;
    if (v[0].pos.w >= v[0].pos.z + PVR_NEAR_CLIP_EPSILON) mask |= 1;
    if (v[1].pos.w >= v[1].pos.z + PVR_NEAR_CLIP_EPSILON) mask |= 2;
    if (v[2].pos.w >= v[2].pos.z + PVR_NEAR_CLIP_EPSILON) mask |= 4;
    return mask;
}

void PVR_ClipAndSubmitTriangle(...) {
    vismask = VisMaskTri(verts);
    
    if (vismask == 0) return;              // Todo detras: DROP
    if (vismask == 7) {                    // Todo visible: FAST PATH
        SubmitVert(&verts[0], PVR_CMD_VERTEX);
        SubmitVert(&verts[1], PVR_CMD_VERTEX);
        SubmitVert(&verts[2], PVR_CMD_VERTEX_EOL);
        return;
    }
    // Straddling: CLIP edges contra near plane
    // Interpola posicion, UV, y color ARGB
    // Resulta en 1 tri (3 verts) o quad (4 verts)
    switch (vismask) {
        case 1: ClipEdge(&verts[0], &verts[1], &verts[1]);
                ClipEdge(&verts[0], &verts[2], &verts[2]); break;
        // ... casos 2-6
    }
}
```

**Makroncast**: NO existe near-plane clipping en el renderer GL1. Los vertices van directos a GLdc via `glDrawElements`. GLdc internamente los envia al PVR TA sin verificacion.

**Riesgo**: En Quake 2, el movimiento es rapido y las entidades pueden pasar parcialmente detras de la camara. Sin clipping, el TA puede hangear.

### 5.2 VRAM Management

**QuakeSpasm-DC** (`pvr_alloc.c`):

- Pool allocador custom con **2KB block alignment** (matching PVR page structure)
- **256-byte sub-blocks** dentro de cada block de 2KB
- **Bitmask tracking** en RAM principal (evita VRAM read-back)
- **Linked list sorted by size descending** (LIFO eviction para maxima contiguidad)
- **64KB headroom** para KOS internal PVR allocations
- **Fallback** a raw `pvr_mem_malloc` si el pool falla
- **Max pool size cap**: 16MB (NAOMI VRAM)

```c
// pvr_alloc.c - Simplified
void *PVR_VramAlloc(size_t size) {
    if (!pool_inited) return pvr_mem_malloc(size);  // Fallback
    
    // Scan bitmask for contiguous free blocks
    // For >=2KB: enforce 2KB block alignment
    // For <2KB: allow spanning across block boundary
    // Update bitmask, return pointer
}

void PVR_VramFree(void *ptr) {
    if (!ptr) return;  // Safety
    // Update bitmask
    // Remove from size-sorted linked list
}
```

**Makroncast**: Sin allocador custom de VRAM. Depende completamente de GLdc:
- `pvr_mem_malloc(1MB)` para staging buffer (pre-reservation)
- `glTexImage2D` sube texturas a GLdc que internamente usa `pvr_mem_malloc`
- Sin control sobre OPB sizes, vertex buffer, o list ordering
- Sin OOM checks post-upload

### 5.3 List Ordering Enforcement

**QuakeSpasm-DC** (`pvr_backend.c`):

```c
static unsigned pvr_lists_done;  // Bitmask de lists ya cerradas

void PVR_ListBegin(int list) {
    if (pvr_frame_list == list) return;  // Ya en esta lista
    
    // SAFETY NET: Si intentan re-abrir una lista ya cerrada, DROPEAR
    if (pvr_lists_done & (1u << list)) {
        Con_DPrintf("PVR_ListBegin: list %d already closed this frame\n", list);
        return;  // DROP en vez de crash
    }
    
    if (pvr_frame_list != -1) {
        pvr_list_finish();
        pvr_lists_done |= (1u << pvr_frame_list);
    }
    pvr_list_begin(list);
    pvr_frame_list = list;
}
```

El hardware requiere lists en orden: **OP → PT → TR**. `PVR_ListBegin` enforce esto con la bitmask. Si un pass intenta re-abrir una lista cerrada, la peticion se silencia con un debug print en vez de crashear con el error de KOS "attempt to open already closed list".

**Makroncast**: Sin enforcement. GLdc tiene `autosort_enabled = GL_FALSE`. Sin control sobre el orden de submission.

### 5.4 Vertex Submission

**QuakeSpasm-DC**:

```
Vertices → Store Queues → PVR Tile Accelerator (directamente)
                          (sin acumulacion en RAM)
```

- Vertices van directamente al TA via `pvr_dr_target(NULL)` / `pvr_dr_commit()`
- Sin listas de vertices en RAM principal
- **Triangle strips** para convex fans: `n` vertices en vez de `3*(n-2)` (~3x menos TA traffic)
- **2D batching**: Hasta 512 quads acumulados, flush por texture/state change

**Makroncast**:

```
Vertices → RAM buffer (~304KB) → glDrawElements → GLdc → PVR TA
```

- Acumula vertices en buffer de ~304KB en RAM
- `glDrawElements` con 8192 vertices indexed
- GLdc traduce internamente a PVR format
- Sin optimizacion de triangle strips

### 5.5 Context Caching

**QuakeSpasm-DC** (`pvr_context.c`):

```c
// Dirty flags para minimizar poly header resubmission
static int st_dirty = 1;
static pvr_list_t st_lastlist = -1;
static GLuint st_lasttex = 0;

void PVR_FlushState(void) {
    if (!st_dirty && st_lasttex == pvr_bound_texture && st_lastlist == pvr_frame_list)
        return;  // No cambio, no re-submit
    
    // Re-compilar poly header solo cuando hay cambio real
    pvr_poly_cxt_t cxt;
    pvr_poly_cxt_txr(&cxt, pvr_frame_list, ...);
    cxt.txr.alpha = (pvr_frame_list == PVR_LIST_OP_POLY) ? PVR_TXRQUALITY_DISABLE : ...;
    cxt.gen.fog_type = pvr_fog_active ? PVR_FOG_TABLE : PVR_FOG_DISABLE;
    pvr_poly_compile(&hdr, &cxt);
    pvr_prim(&hdr, sizeof(hdr));
    
    st_dirty = 0;
    st_lasttex = pvr_bound_texture;
    st_lastlist = pvr_frame_list;
}
```

**Makroncast**: GLdc maneja el state internamente. No hay control sobre poly header submission.

### 5.6 Texture Upload

**QuakeSpasm-DC** (`pvr_texmgr.c`):

- **Paletted textures (8bpp)**: Para Quake indexed textures → mitad de VRAM vs 16bpp
- **16bpp** (RGB565/ARGB4444): Para non-indexed textures
- **Mipmap chains completos**: Pre-twiddled upload en un solo `pvr_txr_load()`
- **4 palette banks**: standard, fullbright, conchars, nobright
- `gl_hardware_maxsize = 1024` (PVR max texture dimension)
- `GL_GENERATE_MIPMAP` **NO usado** (manually built para control)
- **OOM handling**: Cada upload verifica `pvr_mem_malloc != NULL`, fallback a color-only

```c
// pvr_texmgr.c - OOM handling
void *PVR_StoreTexture(size_t size) {
    void *vram = PVR_VramAlloc(size);
    if (!vram) {
        Sys_DebugPrintf("PVR: VRAM exhausted (%zu bytes needed)\n", size);
        return NULL;  // Caller sets pvr_fmt = 0 → color-only header
    }
    return vram;
}
```

**Makroncast** (`gl1_image.c`):

- `GL_GENERATE_MIPMAP` en `glTexImage2D` → duplica uso de VRAM sin check
- Palette via `GL_SHARED_TEXTURE_PALETTE_8_KOS`
- **1024x1024 capture texture** en `gl1_draw.c` → consume ~3MB de VRAM
- `glDefragmentTextureMemory_KOS()` solo en map change, no durante gameplay
- **Sin OOM checks** post-upload

### 5.7 Fog

**QuakeSpasm-DC** (`pvr_fog.c`):

```c
void PVR_SetupFog(float density, float r, float g, float b) {
    if (density <= 0) { pvr_fog_active = false; return; }
    pvr_fog_table_exp2(density);    // Build fog table (~128 entries)
    pvr_fog_table_color(r, g, b);   // Set fog color
    pvr_fog_active = true;
}
```

Fog es "gratis" en PVR: el hardware usa el vertex `1/w` (ya subido como depth) para lookup en la fog table. Solo necesita un flag en el poly header.

### 5.8 World/Brush Rendering

**QuakeSpasm-DC** (`pvr_rsurf.c`):

- **Per-vertex lighting** en vez de lightmap atlas
- `PVR_LightVertex()`: samples lightmap nearest cada vertex, acumula lightstyles + dynamic lights
- Single-pass modulate: `texture * vertex_color`
- Evita necesidad de multitexture o segunda pass
- **Triangle strips** para convex fans (`PVR_EmitPoly`)

**Makroncast** (`gl1_surf.c`, `gl1_lightmap.c`):

- Lightmap atlas con `MAX_LIGHTMAPS=128`, `MAX_LIGHTMAP_COPIES=3`
- Cada lightmap es 128x128x4 bytes = 64KB
- Max teorico: 128 * 3 * 64KB = **24MB de VRAM** (imposible en 8MB PVR)
- En practica: limitado por defragmentacion y eviction

### 5.9 Comparacion de Arquitectura de Renderer

| Aspecto | QuakeSpasm-DC (PVR Direct) | Makroncast (GLdc) |
|---------|---------------------------|-------------------|
| **Pipeline** | Engine → sh4zam transform → PVR TA | Engine → GL calls → GLdc → PVR TA |
| **Vertex path** | Store queues (0 CPU cycles overhead) | RAM buffer → DMA (memcpy overhead) |
| **Near-plane clip** | Manual clipping en clip space | Ninguno (GLdc asume vertices validos) |
| **VRAM alloc** | Custom 2KB-block allocator | GLdc interno (sin control) |
| **Texture format** | 8bpp palette (mitad VRAM) | GLdc maneja (generalmente 16bpp) |
| **Mipmaps** | Manual build + upload | GL_GENERATE_MIPMAP (sin check) |
| **Lighting** | Per-vertex (single pass) | Lightmap atlas (multitexture) |
| **List order** | Bitmask enforcement | Sin enforcement |
| **2D batch** | 512 quads, flush por state | glBegin/glEnd por quad |
| **Error handling** | OOM fallbacks por level | Sin OOM checks |

---

## 6. Sonido

### 6.1 QuakeSpasm-DC

**Backend**: SDL audio (DMA ring buffer)

```c
// snd_dma.c
cvar_t snd_mixspeed = {"snd_mixspeed", "22050", CVAR_NONE};  // Retail DC

// snd_sdl.c - Adaptive buffer sizing
if (speed <= 11025)  samples = 256;
else if (speed <= 22050) samples = 512;
else if (speed <= 44100) samples = 1024;
```

**Caracteristicas:**
- **22050Hz** en retail DC (reduce CPU load y memoria)
- **44100Hz** solo en NAOMI (32MB RAM, mas CPU headroom)
- **8-bit fallback** si memsize < 8MB
- **Simple**: Sin threading issues, callback model predecible

### 6.2 Makroncast

**Backend**: OpenAL via ALDC (hardware AICA)

```c
// al_dc.c
alcOpenDevice(NULL);    // AICA device
alcCreateContext();
// Intenta 64 sources, maneja fallo parcial
alGenSources(64, sources);
// Music: 4 buffers x 32KB = 128KB AICA RAM
```

**Caracteristicas:**
- **44100Hz** always (sin降 para retail DC)
- **64 sources** (AICA tiene ~64 hardware voices, compartidos con sistema)
- **128KB** de AICA RAM para music buffers (sin tracking en Ramcast)
- **Riesgo**: 44100Hz puede saturar el SH4 en maps complejos

### 6.3 Comparacion

QuakeSpasm-DC es **conservador**: baja el sample rate para reducir CPU/memory pressure. Makroncast es **agresivo**: mantiene 44100Hz que puede saturar el SH4 cuando hay mucho rendering.

---

## 7. Manejo de Errores

### 7.1 QuakeSpasm-DC

**Archivo:** `Quake/sys_sdl_unix.c`

```c
void Sys_Error(const char *error, ...) {
    host_parms->errstate++;
    q_vsnprintf(text, sizeof(text), error, argptr);
    
    // Dreamcast: Mostrar error EN PANTALLA
    Sys_DC_FatalScreen(text);  // ← ESTA ES LA DIFERENCIA CLAVE
    for (;;) usleep(100000);    // Loop, pero el error es VISIBLE
}

static void Sys_DC_FatalScreen(const char *text) {
    dbgio_dev_select("scif");    // Serial para addr2line
    vid_empty();                  // Limpiar framebuffer
    
    y = 60;
    DC_FatalLine(y, "======== FATAL ERROR ========");  y += 40;
    DC_FatalLine(y, text);                               y += 40;
    DC_FatalLine(y, "(system halted)");                  y += 48;
    DC_FatalLine(y, "STACK TRACE");                     y += 30;
    
    // Walk SH4 stack para extraer return addresses
    __asm__ __volatile__ ("mov r15,%0\n\tsts pr,%1\n" : "+r" (sp), "+r" (pr));
    char **spp = (char **)sp;
    for (so = 0; so < 16384; so++) {
        p = spp[so];
        if (p <= 0x8c000000 || p >= &_etext || ((uintptr_t)p & 1))
            continue;
        ip = (unsigned short *)p;
        in = ip[-2];  // La palabra ANTES de la return address es el call
        if (((in & 0xf000) == 0xb000) ||   // BSR
            ((in & 0xf0ff) == 0x0003) ||   // BSRF Rn
            ((in & 0xf0ff) == 0x400b))     // JSR @Rn
        {
            // Imprimir address en pantalla y serial
            DC_FatalLine(y, line);
            printf("%s", tmp);  // Serial para addr2line offline
        }
    }
}
```

**Resultado**: El usuario ve "FATAL ERROR" + mensaje + stack trace en la pantalla de la TV. Con el serial cable, puede hacer `sh-elf-addr2line` para resolver las addresses.

### 7.2 Makroncast

**Archivo:** `src/backends/system/sys_dc.c`

```c
void OS_Error(const char *error_msg) {
    // Solo serial output - INVISIBLE sin cable
    write(1, "\n\n*** FATAL ENGINE ERROR ***\n", 29);
    write(1, "Error: ", 7);
    write(1, error_msg, strlen(error_msg));
    write(1, "\n", 1);
    
    // Infinite loop - Dreamcast frozen forever
    while(1) {
        timer_spin_sleep(1000);
    }
}
```

**Resultado**: El usuario ve **pantalla negra** sin ningun indicio de que fallo. Sin stack trace, sin mensaje de error, sin forma de recuperarse excepto hard reset.

### 7.3 Impacto

| Aspecto | QuakeSpasm-DC | Makroncast |
|---------|--------------|------------|
| **Error visible en TV** | SI (bfont_draw_str) | NO (solo serial) |
| **Stack trace** | SI (20 addresses, SH4 walk) | NO |
| **Addr2line support** | SI (serial output) | SI (serial output) |
| **Recovery option** | SI (arch_exit a BIOS) | NO (infinite loop) |
| **Debugging sin cable** | SI (error en pantalla) | IMPOSIBLE |

---

## 8. Causas Probables del Crash (Ranked)

| # | Causa | Probabilidad | Severidad | Descripcion |
|---|-------|-------------|-----------|-------------|
| 1 | **RAM overcommitment** | ALTA | CRITICA | `_arch_mem_top - 0x8c000000` no account KOS/ELF overhead. Ramcast puede superponerse con kernel structures → corrupcion silenciosa. |
| 2 | **Near-plane clipping ausente** | ALTA | CRITICA | Sin clipping, vertices detras de camara van a GLdc → PVR TA hang → hard reboot. |
| 3 | **1024x1024 capture texture** | ALTA | ALTA | 3MB de VRAM para capture buffer agota GLdc en 8MB PVR. |
| 4 | **Hunk island 5MB insuficiente** | ALTA | ALTA | Maps grandes (base1, security) pueden exceder 5MB → Com_Error ERR_FATAL → freeze. |
| 5 | **Double glKosSwapBuffers** | MEDIA | ALTA | `GFX_EndFrame()` y `GFX_EndScene()` ambas llaman `glKosSwapBuffers()`. Double swap puede hangear PVR. |
| 6 | **OS_Error invisible** | CIERTA | MEDIA | Cualquier crash deja pantalla negra sin informacion → debugging imposible sin serial. |
| 7 | **Stack overflow (16KB)** | MEDIA | ALTA | CM_RecursiveHullCheck puede overflow el stack de 16KB de KOS. |
| 8 | **heap_size=0** | ALTA | ALTA | Managed heap size desconocido. Puede ser insuficiente para allocaciones del motor. |
| 9 | **Sin OOM checks en VRAM** | ALTA | ALTA | `glTexImage2D` y `pvr_mem_malloc` sin verificacion de fallo → NULL deref o texturas corruptas. |
| 10 | **GLdc autosort off** | MEDIA | MEDIA | Sin enforcement de list ordering, geometria translucida puede renderizarse en orden incorrecto. |

### Detalle de Causa #1: RAM Overcommitment

```
Memoria real en Dreamcast retail:
  _arch_mem_top = 0x8D000000 (16MB desde 0x8C000000)
  
  Makroncast usa:  total_ram = 0x8D000000 - 0x8C000000 = 16MB
  QuakeSpasm usa:  total_ram = _arch_mem_top - sbrk(0) - 1.5MB ≈ 11MB
  
  Diferencia: ~5MB que Makroncast cree disponible pero no lo esta
  (consumido por KOS kernel, ELF BSS, SDL/GLdc overhead)
```

### Detalle de Causa #2: Near-Plane Clipping

```
Escenario tipico de crash:
  1. Jugador se mueve rapido hacia una pared
  2. Modelo de entidad (enemigo, item) pasa parcialmente detras de la camara
  3. Vertice con w < 0 llega a GLdc
  4. GLdc lo envia al PVR TA sin clipping
  5. PVR hace 1/w → Inf o NaN
  6. Tile Accelerator HANG
  7. Dreamcast requiere hard reboot
```

En QuakeSpasm-DC, esto nunca pasa porque `PVR_ClipAndSubmitTriangle()` verifica CADA vertice.

---

## 9. Plan de Accion Concreto

### Fase 1: Estabilidad Basica (1-2 dias)

| # | Cambio | Archivo(s) | Lineas | Complejidad | Impacto |
|---|--------|-----------|--------|-------------|---------|
| 1 | Implementar `DC_HeapSize()` con sbrk() probing | `main_dc.c` | 118 | Baja | **CRITICO** |
| 2 | Eliminar/reducir 1024x1024 capture texture | `gl1_draw.c` | Buscar "1024" | Baja | **ALTO** |
| 3 | Corregir double `glKosSwapBuffers` | `gfx_pvr_dc.c` | 230-233 | Baja | **ALTO** |
| 4 | Implementar on-screen error display (bfont) | `sys_dc.c` | 87-99 | Media | **ALTO** |
| 5 | Agregar `DC_InitThreadStack(32KB)` | `main_dc.c` | Antes de Qcommon_Init | Baja | **MEDIO** |

**Detalle #1 - DC_HeapSize():**

```c
// Agregar en main_dc.c
static size_t DC_HeapSize(void) {
    const size_t reserve = 3 * 512 * 1024;  // 1.5MB
    const size_t floor = 0x650000;           // ~6.3MB minimo
    const size_t ceiling = 11 * 1024 * 1024; // 11MB cap retail
    uintptr_t brk = (uintptr_t)sbrk(0);
    size_t avail;
    
    if (brk == 0 || brk == (uintptr_t)-1 || brk >= _arch_mem_top)
        return floor;
    
    avail = (size_t)(_arch_mem_top - brk);
    if (avail > reserve + floor) avail -= reserve;
    if (avail > ceiling) avail = ceiling;
    if (avail < floor) avail = floor;
    
    return avail;
}

// En main():
size_t total_ram = DC_HeapSize();  // En vez de raw detection
```

**Detalle #3 - Double Swap:**

```c
// gfx_pvr_dc.c:230-233 - ELIMINAR
void GFX_EndScene(void) {
    /* GLdc optimized swap */
    // glKosSwapBuffers();  // ← ELIMINAR - ya se llama en GFX_EndFrame()
}

// Mantener solo:
void GFX_EndFrame(void) {
    extern void R_ApplyGLBuffer(void);
    R_ApplyGLBuffer();
    glKosSwapBuffers();  // ← UNICO swap por frame
}
```

### Fase 2: Renderer Safety (3-5 dias)

| # | Cambio | Archivo(s) | Complejidad | Impacto |
|---|--------|-----------|-------------|---------|
| 6 | Near-plane clipping antes de glDrawElements | `gl1_mesh.c`, `gl1_surf.c` | **Alta** | **CRITICO** |
| 7 | OOM checks post-glTexImage2D | `gl1_image.c` | Media | **ALTO** |
| 8 | Reducir MAX_LIGHTMAPS (128→64) | `local.h:39` | Baja | **MEDIO** |
| 9 | Desabilitar back-face culling en DC | `gl1_misc.c` | Baja | **MEDIO** |

**Detalle #6 - Near-Plane Clipping:**

El enfoque mas practical para GLdc es agregar clipping en el software antes de `glDrawElements`. Quake 2 ya transforma vertices en software (no usa hardware T&L). Se puede agregar un paso despues de la transformacion y antes del submission:

```c
// En gl1_mesh.c o un nuevo gl1_clip.c
// Verificar cada vertice contra near plane (w >= near)
// Si un triangulo tiene vertices detras, clippear o droppear
// Similar a PVR_ClipAndSubmitTriangle pero para GLdc
```

### Fase 3: Robustez a Largo Plazo (1 semana)

| # | Cambio | Archivo(s) | Complejidad | Impacto |
|---|--------|-----------|-------------|---------|
| 10 | heap_size explícito en MEM_InitIslands | `main_dc.c`, `ram_main.c` | Media | **ALTO** |
| 11 | Sample rate 22050Hz retail DC, 44100 NAOMI | `snd_dc.c` o equivalente | Baja | **MEDIO** |
| 12 | Signal handlers SIGBUS/SIGFPE | `sys_dc.c` | Media | **MEDIO** |
| 13 | Emergency hunk removal o warning | `memory.c:34-38` | Baja | **BAJO** |

---

## 10. Lecciones Clave de QuakeSpasm-DC

### 10.1 Conservadurismo de Memoria

**Principio**: Nunca asumir que toda la RAM esta disponible. Siempre propear, reservar, y capar.

```c
// QuakeSpasm-DC: SIEMPRE propear primero
brk = sbrk(0);
avail = _arch_mem_top - brk;
avail -= reserve;    // Safety margin
avail = MIN(avail, ceiling);  // Cap

// Makroncast: asume toda la RAM
total_ram = _arch_mem_top - 0x8c000000;  // Peligroso
```

### 10.2 Defensa en Profundidad

QuakeSpasm-DC tiene multiples capas de proteccion:
1. Near-plane clipping (previene TA hang)
2. List ordering enforcement (previene scene corruption)
3. OOM fallbacks (previene crash por VRAM agotada)
4. Context caching (previene poly header redundant)
5. Null safety (GL_Bind(NULL) → nulltexture)
6. Reload safety (in_reload_images flag previene use-after-free)

Makroncast tiene **cero** de estas capas.

### 10.3 Submission Directa al TA

GLdc acumula vertices en RAM en un buffer que crece sin limite. En mapas grandes, esto puede desbordar la RAM disponible. QuakeSpasm-DC envia vertices directamente al TA via store queues, usando solo unos cientos de KB de RAM fija.

### 10.4 Per-Vertex Lighting vs Lightmap Atlas

QuakeSpasm-DC calcula iluminacion por-vertex (single pass modulate). Esto evita:
- Necesidad de multitexture (PVR tiene 2 TMUs, limitado)
- Lightmap atlas que consume VRAM
- Segunda pass de geometry

Makroncast usa lightmap atlas con MAX_LIGHTMAPS=128 x MAX_LIGHTMAP_COPIES=3 x 128x128x4 = **24MB teoricos** (imposible en 8MB PVR).

### 10.5 GL Stubs

QuakeSpasm-DC compila todo el codigo GL legacy pero lo resuelve con no-ops (`pvr_glstub.c`). El renderer real es PVR directo. Esto elimina la complejidad de GLdc y da control total sobre el pipeline.

### 10.6 Error Visibility

**Regla de oro**: SIEMPRE mostrar errores en pantalla. Un crash invisible es peor que un crash visible. QuakeSpasm-DC dibuja "FATAL ERROR" + stack trace con `bfont_draw_str()`. Makroncast solo escribe a serial.

### 10.7 Conservadurismo de Features

QuakeSpasm-DC: 22050Hz en retail, sin GLSL, sin VBO, sin packed pixels, back-face culling deshabilitado. Menos features = menos superficie de ataque.

Makroncast: 44100Hz always, GL_GENERATE_MIPMAP, 64 OpenAL sources, back-face culling habilitado. Mas features = mas puntos de fallo.

---

## 11. Referencias de Archivos

### QuakeSpasm-DC (Archivos Clave)

| Archivo | Proposito | Lineas Clave |
|---------|-----------|-------------|
| `Quake/main_sdl.c` | Entry point | `DC_InitThreadStack()` (55-68), `DC_HeapSize()` (70-97) |
| `Quake/Makefile.dreamcast` | Build flags | `-Os` default (42), `-O3` hot paths (52), `-lGL -lsh4zam` (64) |
| `Quake/pvr_backend.c` | Frame lifecycle | `PVR_ListBegin()` (138-162), `pvr_init_params` (28-37) |
| `Quake/pvr_clip.c` | Near-plane clipping | `VisMaskTri()` (28-35), `PVR_ClipAndSubmitTriangle()` (91-162) |
| `Quake/pvr_context.c` | Context caching | `PVR_FlushState()` dirty flags |
| `Quake/pvr_alloc.c` | VRAM allocator | 2KB block bitmask, size-sorted eviction |
| `Quake/pvr_texmgr.c` | Texture upload | 8bpp palette, OOM fallbacks |
| `Quake/pvr_rsurf.c` | World rendering | `PVR_LightVertex()` per-vertex lighting |
| `Quake/pvr_alias.c` | Alias models | Transform-once + indexed submission |
| `Quake/pvr_draw.c` | 2D batching | 512-quad batch, PT list |
| `Quake/pvr_fog.c` | Hardware fog | Table fog via 1/w |
| `Quake/pvr_glstub.c` | GL no-ops | Stub para GLdc code paths |
| `Quake/sys_sdl_unix.c` | Error handling | `Sys_DC_FatalScreen()` (320-379), `Sys_Error()` (602-631) |
| `Quake/zone.c` | Memory zones | `DYNAMIC_SIZE 0x40000` (256KB DC) |
| `Quake/snd_dma.c` | Sound | `snd_mixspeed 22050` retail DC (80-84) |

### Makroncast (Archivos a Modificar)

| Archivo | Cambio Requerido | Prioridad |
|---------|-----------------|-----------|
| `src/backends/os/main_dc.c` | `DC_HeapSize()`, `DC_InitThreadStack()` | **MAXIMA** |
| `src/backends/system/sys_dc.c` | On-screen error display (bfont) | **ALTA** |
| `src/backends/video/gfx_pvr_dc.c` | Eliminar double swap, OOM checks | **ALTA** |
| `src/client/refresh/gl1/gl1_draw.c` | Reducir capture texture 1024x1024 | **ALTA** |
| `src/client/refresh/gl1/gl1_image.c` | OOM checks post-glTexImage2D | **ALTA** |
| `src/client/refresh/gl1/gl1_mesh.c` | Near-plane clipping | **CRITICA** |
| `src/client/refresh/gl1/gl1_surf.c` | Near-plane clipping para world | **CRITICA** |
| `src/client/refresh/gl1/header/local.h` | Reducir MAX_LIGHTMAPS (128→64) | **MEDIA** |
| `src/client/refresh/gl1/gl1_lightmap.c` | Reducir lightmap copies | **MEDIA** |
| `src/common/memory.c` | Emergency hunk warning | **BAJA** |
| `src/backends/ram/ram_main.c` | Memory island sizes | **MEDIA** |

---

*Documento generado por investigacion comparativa entre QuakeSpasm-DC (Quake 1 Dreamcast) y Makroncast (Quake 2 Dreamcast). Basado en analisis de ~50 archivos fuente de ambos proyectos.*
