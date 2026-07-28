# Plan de Diagnostico y Correccion de Memoria (32-bit)

## Estado Actual

Crash en 32-bit durante shutdown, en `Cmd_RemoveCommand("soundlist")` dentro de `S_Shutdown`, despues de `AL_Shutdown` completar exitosamente. El `strcmp(cmd_name, cmd->name)` truena porque la lista enlazada `cmd_functions` esta corrupta — mismo patron que el crash original en `Cvar_FindVar`.

Ambas listas (`cvar_vars` y `cmd_functions`) usan `Z_TagMalloc`/`Z_Malloc` → `Mem_AllocTagged` → **managed heap de ramcast**. La corrupcion afecta a las dos, lo que apunta a un bug en el allocador de ramcast en 32-bit.

## Diagnostico Completado

| Metodo | Resultado |
|---|---|
| Trazas de shutdown (`Com_Printf`) | Crash en `Cmd_RemoveCommand` entre `AL: done` y `S_Shutdown end` |
| Validacion defensiva en `Cvar_FindVar` | No se disparo → cvars no se corrompen con el padding de canarios |
| Canarios en `cvar_t` | No se dispararon en este test |
| `Cvar_CheckIntegrity` en checkpoints | No se disparo |
| `/proc/self/maps` 32-bit | Pool ramcast en user-space correcto (ej: `cee74000-eee7d000`) |

## Plan de Accion

### Fase A — Build del Debug Companion de Ramcast

```bash
cd /home/daniel/Documents/projects/ramcast
./ramcast pc32
```

Genera:
- `lib/libramcast_pc32.a` — base
- `lib/libramcast_debug_pc32.a` — NUEVO companion con:
  - Heap canaries (`0xDEADCAFE`) en cada alloc → detecta overflow al liberar
  - Fill patterns (`0xCD` init, `0xFA` dead) → detecta use-after-free
  - Alloc tracking (hash table 1024 slots) → leak detection
  - Crash dump automatico en corrupcion
  - Logging estructurado (ERROR/WARN/INFO/TRACE)

### Fase B — Integrar en Build System de Makroncast

**Archivo**: `Makefile`

En modo `MODE=debug` + `PC_ARCH=32`, linkear el companion ANTES de la lib base:

```makefile
PLAT_LIBS := $(SDL2_LDFLAGS) \
             -Wl,--whole-archive -lramcast_debug_pc32 -Wl,--no-whole-archive \
             $(PLAT_RAMCAST) \
             -lz -lGL -lopenal
```

`--whole-archive` fuerza el override de los weak stubs. El companion se auto-activa en `Mem_Init()`.

### Fase C — Checks Estrategicos Antes del Shutdown

```c
// En S_Shutdown(), ANTES de Cmd_RemoveCommand:
#ifdef DEBUG_BUILD
Mem_DebugCheck();           // recorre todos los bloques, verifica canarios
Mem_DebugCanaryReport();    // reporta canarios muertos
#endif
```

```c
// En Qcommon_Shutdown(), antes de Cvar_Fini():
#ifdef DEBUG_BUILD
Mem_DebugLeakReport();      // reporta allocs no liberados
Mem_DebugCrashDump();       // vuelca estado completo del pool
#endif
```

### Fase D — Eliminar `--wrap` en PC

**Problema**: `--wrap=malloc` intercepta TODAS las llamadas a `malloc`/`free` en TODO el binario (SDL2, OpenAL, miniz, stb_vorbis). Todo va al managed heap de ramcast con `RC_TAG_NONE` — el mismo free-list que cvars y comandos. Si cualquier biblioteca tiene un overflow, corrompe estructuras del motor.

**Solucion**: Quitar `--wrap` solo en PC, mantenerlo en DC (necesario para init temprano de KOS).

| Plataforma | Estrategia |
|---|---|
| **PC** | Sin `--wrap`. Bibliotecas usan glibc malloc. Motor usa ramcast via `Z_*`/`MEM_*` |
| **DC** | Con `--wrap`. Necesario por `!ramcast_pool` fallback durante `_start` de KOS |

**Archivos a modificar**:

1. `objs_common.mk` — mover `WRAP_LDFLAGS` a `objs_dreamcast.mk`
2. `Makefile` — quitar `$(WRAP_LDFLAGS)` de `PLAT_LIBS` en el path de PC
3. `src/common/wrappers.c` — encapsular con `#ifdef PLATFORM_DC` (ya es 95% DC)
4. Convertir `malloc`/`free` raw en codigo del motor (~14 archivos) a `Z_Malloc`/`Z_Free`:
   - `src/common/cmdparser.c`
   - `src/backends/filesystem/fs_api.c`
   - `src/backends/filesystem/files/pak.c`
   - `src/backends/filesystem/curl/download.c`
   - `src/backends/video/textures/pcx.c`
   - `src/backends/video/textures/wal.c`
   - `src/backends/video/textures/palette.c`
   - `src/backends/video/textures/stb.c` (path PC)
   - `src/client/cl_image.c`
   - `src/backends/video/soft/sw_main.c`
   - `src/backends/video/display/gfx_gl_pc.c`

5. Terceros (miniz, stb_vorbis, stb_image) usan system malloc — ya tienen sus propios `#define` y al quitar `--wrap`, `malloc()` realmente va a libc.

### Fase E — Limpieza de Diagnostico Temporal

- Quitar `Com_Printf("[SHUTDOWN] ...")` temporales agregados durante la investigacion
- Mantener `Cvar_CheckIntegrity()` y `Cmd_CheckIntegrity()` (defensivos, solo en DEBUG_BUILD)
- Mantener validacion de punteros en `Cvar_FindVar` (solo en DEBUG_BUILD)
- Mantener canarios de `cvar_t` (solo en DEBUG_BUILD)

### Fase F — Ejecutar Test y Analizar

Correr el build debug 32-bit con el debug companion. Posibles resultados:

**A) El canario atrapa la corrupcion** — El companion detecta overflow en un `Mem_Free` o `Mem_Check`. Output:
```
[CANARY DEAD] Buffer overflow at 0x........ (Tag: XX)
Crash dump:
  Pool: 0x........ - 0x........ (512 MB)
  Islands: ...
  Managed heap: X blocks, Y free, fragmentation: Z%
```
 → Tag y direccion exacta del bloque victima.

**B) El crash persiste sin deteccion** — `Mem_DebugCheck()` forzado en `S_Shutdown` lo atrapa antes del `Cmd_RemoveCommand`.

---

## Hallazgo A — Stack Buffers en RoQ Decoder (RESUELTO)

### Problema

`src/backends/video/cin/roq_pc.c` tenia **3 buffers masivos en stack** (~192KB total):

| Buffer | Tamaño stack | Linea |
|---|---|---|
| `byte data[MAX_BUF_SIZE]` en `roq_open` | 64KB | 175 |
| `byte data[MAX_BUF_SIZE]` en `roq_read_frame` | 64KB | 218 |
| `short sbuf[32767]` en audio handlers (×2) | ~64KB c/u | 235, 245 |

El `sbuf` adicionalmente tenia **under-size**: para chunks mono con `csize=65535`, necesita `csize*2*sizeof(short) = 256KB`, pero `sbuf[32767]` solo reservaba 64KB.

### Solucion Implementada

Movidos a **static BSS** (fuera del stack):

- `static byte roq_chunk_data[MAX_BUF_SIZE]` — 64KB compartido entre `roq_open` y `roq_read_frame`
- `static short roq_audio_buf[65536 * 2]` — 256KB dimensionado para `csize` maximo

Ahorro neto de stack: **192KB** → 0KB.

### Verificacion de Archivos RoQ

- 3 archivos analizados programaticamente (`eou1_.roq`, `idlog.roq`, `ntro.roq`)
- Dimensiones 320x240 (divisibles por 16)
- 0 chunks con `byte[5]≠0` → no hay desalineacion del 3-byte vs 4-byte chunk size reader
- Indices de codebook dentro de rango
- VLC reproduce los archivos correctamente → archivos validos, el decoder es correcto


## Hallazgo B — TAG_LIBS Sin Uso: Plan de Categorizacion de Memoria

### Estado Actual

`TAG_LIBS` esta **definido** en `memory.h:102` pero **nunca se usa**. Las asignaciones via `--wrap` van todas sin tag (`Mem_Alloc`/`Mem_Calloc`/`Mem_Realloc` → untagged), mezcladas con `Z_Malloc` del motor en la misma categoria "none/other".

```
┌─ Managed Heap (ramcast) ──────────────────────────┐
│                                                   │
│ Tagged (visible por tag):                         │
│   TAG_CINEMATIC: roq_pc, cin, player              │
│   TAG_SOUND:     ogg, al_shared, adpcm            │
│   TAG_FILESYSTEM: pak, pk3, fs_api                │
│   TAG_TEMP:      sw_draw, gl1_image, dds          │
│   ... (13 tags mas con coverage claro)            │
│                                                   │
│ Untagged (TAG_NONE, sin visibilidad):             │
│   Z_Malloc() del motor                            │
│   --wrap: SDL2, OpenAL, zlib, curl                │
│   --wrap: miniz, stb_vorbis, stb_image            │
└───────────────────────────────────────────────────┘
```

### Opcion Complementaria a Fase D (--wrap en PC)

**D2 — `--wrap` condicional con `TAG_LIBS` activo**

```makefile
# config.mk
WITH_RAMCAST_WRAP := yes  # yes=metricas PC↔DC, no=valgrind puro

ifeq ($(WITH_RAMCAST_WRAP), yes)
WRAP_LDFLAGS += --wrap=malloc --wrap=free --wrap=calloc --wrap=realloc
endif
```

Y en `wrappers.c`, enrutar todo a `TAG_LIBS`:

```c
__wrap_malloc  → Mem_AllocTagged(size, TAG_LIBS)   // antes Mem_Alloc (untagged)
__wrap_calloc  → Mem_CallocTagged(n, size, TAG_LIBS)
```

- `WITH_RAMCAST_WRAP=yes` → `MEM_GetUsedByTag(TAG_LIBS)` = consumo de librerias → PC↔DC comparable
- `WITH_RAMCAST_WRAP=no` → valgrind/ASAN puro sin interferencia

### Per-Library Breakdown (Fase Post-D)

Con `--wrap` no se distingue el caller. Para granularidad:

| Metodo | Esfuerzo | Precision |
|---|---|---|
| **Heaptrack/massif en PC** | Bajo | Per-library por profiling, extrapolable |
| **LD_PRELOAD con shims** | Medio | Exacto en tests de PC |
| **Hooks de alloc por backend** | Alto | Exacto en DC, requiere modificar cada backend |

Recomendacion: empezar con **heaptrack** (cero cambios de codigo):

```bash
heaptrack ./build/makroncast_pc64_soft +map bench_simple +play eou1_
```
