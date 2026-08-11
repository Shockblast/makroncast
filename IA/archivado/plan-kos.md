# Plan: Correcciones de Integración KOS en Makroncast

## Resumen de Problemas Encontrados

| Prioridad | Problema | Archivos | Impacto |
|-----------|----------|----------|---------|
| 🔴 **CRITICAL** | `snd_openal_dc.c` no existe | `objs_dreamcast.mk:23` | Build broken |
| 🔴 **CRITICAL** | QAL dynamic loading incompatible con DC y eliminado | `qal.c`, `sys_dc.c` | Sound crashes at runtime |
| 🔴 **HIGH** | Sound mixing stubs vacíos en DC | `al_main.c` | Sin audio en DC |
| 🔴 **HIGH** | PC usa `-lz` duplicado en link | `Makefile:83,100` | Error de link |
| 🟡 **MEDIUM** | Doble init GLdc post-SDL_CreateWindow | `vid_sdl_dc.c:69-81` | Posible crash gráfico |
| 🟡 **MEDIUM** | Doble glKosSwapBuffers por frame | `gfx_pvr_dc.c:137,231` | Tearing / crash |
| 🟡 **MEDIUM** | Static buffer thread-unsafe en fs_dc | `fs_dc.c:11` | Race condition |
| 🟢 **LOW** | Varios (ver detalles abajo) | Múltiples | Menor |

---

## Fase 1: Arreglar Sound Backend (Prioridad Máxima)

### Estrategia: Eliminar QAL por completo

QAL existía para carga dinámica de OpenAL en PC (`dlopen`). Makroncast linkea `-lAL` en ambas plataformas
(DC: `Makefile:117`, PC: se añadirá), así que QAL y su indirección de punteros sobra.

**Beneficios:**
- Unifica PC y DC: ambos usan `al*` nativos
- Elimina ~892 líneas (`qal.c` + `qal.h`)
- Elimina null-pointer crashes en DC (los `qal*` nunca se inicializaban)
- Simplifica `al_common.h` (sin macros de mapeo)
- `sfx/sfx_main.c` usa `al*` directo, sin includes extra

---

### 1.1 Eliminar `qal.c` y `qal.h`

**Archivos:** `src/backends/sound/AL/qal.c`, `src/backends/sound/AL/qal.h`

Borrar ambos archivos. Todo su contenido (carga dinámica de `libopenal.so`, resolución de símbolos,
punteros `qal*`) deja de ser necesario.

---

### 1.2 Simplificar `al_common.h`

**Archivo:** `src/backends/sound/AL/al_common.h`

Eliminar todo el bloque `#if !defined(PLATFORM_DC)` que mapea `al*` → `qal*`:

```c
// ANTES:
#if !defined(PLATFORM_DC)
    #include "qal.h"
    #define alGenSources qalGenSources
    #define alDeleteSources qalDeleteSources
    // ... ~30 #defines más ...
#endif

// DESPUÉS: (nada de esto, solo los includes básicos)
#include <AL/al.h>
#include <AL/alc.h>
```

También eliminar `#include "qal.h"` del `#include` - el header deja de existir.

---

### 1.3 Restaurar `snd_openal_dc.c` como `AL/al_dc.c`

**Nuevo archivo:** `src/backends/sound/AL/al_dc.c`

Restaurar desde git (commit `079c3e73^`) con adaptaciones:
- Include `"header/snd_openal_common.h"` → `"al_common.h"`
- Eliminar `#include "../header/client.h"` (no existe)
- Eliminar funciones ya presentes en `sfx/sfx_main.c`:
  - `Bridge_Snd_RawSamples` (en `sfx_main.c:131`)
  - `AL_UploadSfx` (en `sfx_main.c:17`)
  - `AL_DeleteSfx` (en `sfx_main.c:80`)
- Mantener: `Bridge_Snd_Init`, `Bridge_Snd_Shutdown`, `Bridge_Snd_GetSamples`,
  `AL_Platform_Update`, `AL_StopAllChannels`, `AL_SoundInfo`,
  `AL_Underwater`, `AL_Overwater`, `AL_UnqueueRawSamples`
- Cambiar cualquier `qal*` residual por `al*`

---

### 1.4 Fusionar `sfx/sfx_main.c` en `al_main.c`

**Archivo:** `src/backends/sound/sfx/sfx_main.c` → **ELIMINAR**
**Archivo:** `src/backends/sound/AL/al_main.c` - agregar contenido de sfx_main.c

`sfx/sfx_main.c` solo contiene operaciones OpenAL (UploadSfx, DeleteSfx, RawSamples).
No es un módulo genérico - depende completamente de `al_common.h`. Tiene más sentido
como parte de `al_main.c`.

Pasos:
1. Copiar el contenido de `sfx/sfx_main.c` al final de `al_main.c`
2. Cambiar `qal*` → `al*` en las funciones copiadas
3. Eliminar `#include "../AL/qal.h"` (QAL ya no existe)
4. Eliminar `src/backends/sound/sfx/sfx_main.c`
5. Eliminar `src/backends/sound/sfx/` si queda vacío
6. Actualizar `objs_common.mk` - remover `sfx/sfx_main.o` de `SOUND_CORE_OBJS_`

### 1.5 Simplificar `al_pc.c` (eliminar QAL)

**Archivo:** `src/backends/sound/AL/al_pc.c`

Es el archivo más grande (~1370 líneas). Los cambios son mecánicos:

- Eliminar `#include "qal.h"` (al_common.h ya está incluido)
- Reemplazar todas las llamadas `qal*` por `al*`:
  - `qalGenSources` → `alGenSources`
  - `qalDeleteSources` → `alDeleteSources`
  - `qalSourcef` → `alSourcef`
  - `qalGetError` → `alGetError`
  - `qalBufferData` → `alBufferData`
  - ... ~30 símbolos más
- El bloque `#ifdef USE_QAL_EFX` que usa `qalGenFilters`/`qalFilteri`/etc. detectados
  por `ALC_EXT_EFX` se reemplaza por `alGetProcAddress` directo
- `AL_Init()` ya no llama a `AL_Lib_Init()` (no existe). Reemplazar con init directo:
  ```c
  al_device = alcOpenDevice(al_device->string[0] ? al_device->string : NULL);
  al_context = alcCreateContext(al_device, NULL);
  alcMakeContextCurrent(al_context);
  ```
- Mover `Bridge_Snd_Init`/`Shutdown`/`GetSamples` a `al_dc.c`
  (compartido entre PC y DC), o dejarlos en `al_pc.c` solo para PC.

**Decisión:** Dejar `Bridge_Snd_*` en `al_pc.c` para PC, y `al_dc.c` provee los mismos
símbolos para DC. Se linkea solo uno de los dos (Tier 4).

---

### 1.6 Linkear `-lAL` en PC

**Archivo:** `Makefile:82-83`

Cambiar:
```makefile
PLAT_LIBS     := $(SDL2_LDFLAGS) \
                 $(PLAT_RAMCAST) \
                 $(WRAP_LDFLAGS) -lz -lGL
```
a:
```makefile
PLAT_LIBS     := $(SDL2_LDFLAGS) \
                 $(PLAT_RAMCAST) \
                 $(WRAP_LDFLAGS) -lz -lGL -lAL
```

Nota: `-lAL` ya está en la rama DC (`Makefile:117`). En PC, Yamagi Quake II original
no lo linkeaba porque usaba QAL con `dlopen`. Ahora que Makroncast elimina QAL,
PC necesita `-lAL` en link.

---

### 1.7 Actualizar `objs_dreamcast.mk`

**Archivo:** `objs_dreamcast.mk:23`

Cambiar:
```makefile
SOUND_PLATFORM_OBJS_ := $(MAKRONCAST_SRC)/backends/sound/snd_openal_dc.o
```
a:
```makefile
SOUND_PLATFORM_OBJS_ := \
    $(MAKRONCAST_SRC)/backends/sound/AL/al_dc.o \
    $(MAKRONCAST_SRC)/backends/sound/AL/al_main.o
```

### 1.8 Actualizar `objs_pc.mk`

**Archivo:** `objs_pc.mk:24-27`

Eliminar `qal.o`:
```makefile
SOUND_PLATFORM_OBJS_ := \
    $(MAKRONCAST_SRC)/backends/sound/AL/al_pc.o \
    $(MAKRONCAST_SRC)/backends/sound/AL/al_main.o
```

---

### 1.9 Opcional: Implementar Paint/Submit para DC

**Archivo:** `src/backends/sound/AL/al_main.c`

Actualmente son stubs vacíos. Si el engine requiere software mixing en DC:

```c
void Bridge_Snd_Paint(void *buffer, int samples) {
    ALuint buf;
    alGenBuffers(1, &buf);
    alBufferData(buf, AL_FORMAT_STEREO16, buffer, samples * 4, 44100);
    alSourceQueueBuffers(al_music_source, 1, &buf);
}

void Bridge_Snd_Submit(void) {
    ALint processed;
    alGetSourcei(al_music_source, AL_BUFFERS_PROCESSED, &processed);
    while (processed--) {
        ALuint buf;
        alSourceUnqueueBuffers(al_music_source, 1, &buf);
        alDeleteBuffers(1, &buf);
    }
}
```

Nota: si `hardware_managed = true` (como en `al_pc.c`), el engine no llama a estos stubs.

### 1.10 Eliminar `-lz` duplicado

**Archivo:** `Makefile:83,100`

`-lz` aparece tanto en PLAT_LIBS de PC (`Makefile:83`) como de DC (`Makefile:100`).
No es un bug (se mergea al link), pero es redundante tenerlo declarado dos veces si
eventualmente se unifica. Mantener ambos por claridad.

---

## Fase 2: Corregir Video / GLdc

### 2.1 Eliminar dead code de GLdc init

**Archivo:** `src/backends/video/vid_sdl_dc.c:69-81`

`glKosInitEx` **no es reentrante** (tiene guard `static bool _initialized`).
SDL2-DC lo llama primero en `DREAMCAST_GL_Initialize` con:
- `autosort_enabled = GL_FALSE`
- `fsaa_enabled = GL_FALSE`
- `internal_palette_format = GL_RGBA4`
- `texture_twiddle = GL_FALSE`

El segundo llamado en `vid_sdl_dc.c` (post `SDL_CreateWindow`) es **silenciosamente ignorado**.
El intento de poner `texture_twiddle = GL_TRUE` nunca se aplica. Solución:

```c
void Bridge_Vid_DC_PreInit(void) {
    SDL_SetHint(SDL_HINT_DC_VIDEO_MODE, "SDL_DC_OPENGL_VIDEO");
}
```

y eliminar todo el bloque `glKosInitConfig`/`glKosInitEx` de `Bridge_Vid_InitGraphics`.

### 2.2 Eliminar `GLimp_EndFrame` (dead code)

**Archivo:** `src/backends/video/vid_main.c:67-71`

`GLimp_EndFrame` nunca es llamado - ni GL ni Soft renderer lo usan.
GL usa `RI_EndFrame` → `Bridge_GFX_EndFrame`. Soft usa `RE_EndFrame` → `Bridge_GFX_EndScene`.
Eliminar la función y su `extern` en `gl1_main.c:861`.

**Nota:** No hay doble swap. Cada renderer llama exactamente una función de finalización de frame.

---

## Fase 3: Thread Safety

### 3.1 Eliminar static buffer en `fs_dc.c`

**Archivo:** `src/backends/filesystem/fs_dc.c:11`

Cambiar `static char safe_path[1024]` a variable local (stack). Si el stack está en RAM segura (< 16MB), no debería haber problema con dcload.

```c
FILE *Bridge_FS_FOpen(const char *path, const char *mode) {
    char safe_path[1024];
    if (!path || !mode) return NULL;
    snprintf(safe_path, sizeof(safe_path), "%s", path);
    // ...
}
```

---

## Fase 4: Correcciones Menores

### 4.1 Corregir documentación de flags en `main_dc.c`

**Archivo:** `src/backends/os/main_dc.c:74`

```c
// Cambiar comentario: INIT_CDROM 0x00100000 → INIT_CDROM 0x01000000
```

### 4.2 Eliminar `INIT_THD_PREEMPT` redundante

**Archivo:** `src/backends/os/main_dc.c:83`

Es `0x00000000`, marcado como deprecated en KOS, y ya es default. Eliminarlo:

```c
KOS_INIT_FLAGS(
    INIT_IRQ |
    INIT_CDROM |
    INIT_CONTROLLER
);
```

### 4.3 Muestreo ROQ

**Archivo:** `src/backends/video/files/roq.c:41`

La callback de audio usa 22050Hz fijo. Cambiar a usar la frecuencia del sistema de sonido o añadir resampling.

---

## Fase 5: Testing

| Test | Cómo |
|------|------|
| Build DC sound | `./mkdc dc --rend soft --debug` |
| Build DC GL | `./mkdc dc --rend gl` |
| Init sound en emulador | Flycast con `-debug` log |
| Reproducir audio | Iniciar partida, verificar sin crasheo |
| ROQ video | Reproducir cinemática |
| Memoria | Verificar que islands se crean sin error |

---

## Checklist de Archivos a Modificar

- [ ] `objs_dreamcast.mk` - `snd_openal_dc.o` → `AL/al_dc.o` + `AL/al_main.o`
- [ ] `objs_pc.mk` - eliminar `AL/qal.o`
- [ ] `Makefile` - añadir `-lAL` en PC
- [ ] `src/backends/sound/AL/qal.c` - **ELIMINAR**
- [ ] `src/backends/sound/AL/qal.h` - **ELIMINAR**
- [ ] `src/backends/sound/AL/al_common.h` - simplificar (eliminar mapeo `al*`→`qal*`)
- [ ] `src/backends/sound/AL/al_dc.c` - **CREAR** (restaurar desde git adaptado)
- [ ] `src/backends/sound/AL/al_pc.c` - cambiar `qal*` → `al*`
- [ ] `src/backends/sound/sfx/sfx_main.c` - **ELIMINAR** (fusionado en al_main.c)
- [ ] `src/backends/sound/sfx/` - **ELIMINAR** (directorio vacío)
- [ ] `objs_common.mk` - remover `sfx/sfx_main.o`
- [ ] `src/backends/sound/AL/al_main.c` - agregar UploadSfx/DeleteSfx/RawSamples desde sfx_main.c + implementar Paint/Submit si necesario
- [ ] `src/backends/video/vid_sdl_dc.c` - eliminar bloque muerto `glKosInitConfig`/`glKosInitEx`
- [ ] `src/backends/video/vid_main.c` - eliminar `GLimp_EndFrame` (dead code)
- [ ] `src/client/refresh/gl1/gl1_main.c` - eliminar `extern GLimp_EndFrame` (dead code)
- [ ] `src/backends/filesystem/fs_dc.c` - eliminar static buffer
- [ ] `src/backends/os/main_dc.c` - corregir documentación y flags
- [ ] `src/backends/video/files/roq.c` - corregir sample rate (opcional)

---

## Notas Técnicas

### QAL - Eliminado (antes vs después)

| Aspecto | Antes (QAL) | Después (sin QAL) |
|---------|-------------|-------------------|
| PC linking | `dlopen("libopenal.so")` en runtime | `-lAL` en link time |
| PC symbols | `qal*` function pointers → `al*` | `al*` nativos |
| DC symbols | `al*` nativos (con `#ifndef PLATFORM_DC`) | `al*` nativos (sin ifdefs) |
| Código | `qal.c` (615) + `qal.h` (277) = 892 líneas | 0 líneas |
| `sfx_main.c` | `#include "qal.h"`, llama `qalGenBuffers` | llama `alGenBuffers` directo |
| Riesgo DC | `qal*` punteros NULL → crash | No aplica |
| Dependencia PC | OpenAL puede no estar instalado | OpenAL requerido (build from source) |

### Ramcast Memory Layout DC 16MB

```
0x8c000000 ┌──────────────────────┐
           │  KOS kernel           │ ~1-2MB
           ├──────────────────────┤
           │  ELF .text/.data/.bss │ ~3MB
           ├──────────────────────┤
           │  StaticPool (1MB)     │ globals + FS cache
           ├──────────────────────┤
           │  ManagedHeap (3MB)    │ allocations genéricas
           ├──────────────────────┤
           │  HunkPool (5MB)       │ map data
           ├──────────────────────┤
           │  Stack (64KB)         │ KOS kernel stack
0x8d000000 └──────────────────────┘
```

### Store Queue (SQ) en SH-4

Las Store Queues son el mecanismo clave de optimización:
- 32 bytes por línea, 8 líneas (256 bytes total)
- Escrituras burst sin cache pollution
- Usado en `Mem_CopySQ()` para cópias rápidas
- También usado en `Bridge_RAM_Upload8to16()` para upload de texturas con expansión de paleta
