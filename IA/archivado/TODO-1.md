# Makroncast - TODO de investigación KOS / KOS-port / GLdc

Documento vivo. Se actualiza a medida que se cierra cada punto.
Última actualización: tras localizar el crash en `glBindTexture` (R_InitRendererImages).

---

## Resumen ejecutivo del estado actual

| # | Tema | Estado | Notas |
|---|------|--------|-------|
| 1 | Sound: ALDC crash en `_alInitDevices → init_spu → snd_init` | ✅ Workaround aplicado | `WITH_SOUND=no` + stubs en `snd_null.c` y `files/ogg_null.c` |
| 2 | OpenGL: kosaio sdl2-dc requiere `SDL_HINT_DC_VIDEO_MODE` | ✅ Aplicado | Hint se setea en `vid_sdl_dc.c::Bridge_Vid_DC_PreInit` antes de `SDL_Init` |
| 3 | OpenGL: crash en `R_Bind → glBindTexture` durante init del renderer | ⏳ Pendiente | Sospecha: bug en kosaio fork (ver §5) |
| 4 | Filesystem: archivo `pics/16to8.dat` falta en CD | ✅ Workaround aplicado | `R_InitRendererImages` no aborta si no existe, usa tabla default |
| 5 | GLdc: posibles bugs en la config y shutdown | ⏳ Pendiente | Ver §6 plan de fix |

---

## 1. Histórico de la sesión

### 1.1 Crash inicial en emulador (ALDC)

**Síntoma**: crash SH4 al arrancar, en `alcOpenDevice → _alInitDevices → init_spu → snd_init/snd_sh4_to_aica_start`.

**Diagnóstico** (verificado con `sh-elf-addr2line` sobre el `.elf`):
- PC de la excepción: `0x8c11c828` → `_alInitDevices` en `/opt/toolchains/dc/kos-ports/libAL/build/libAL-1.0.0/src/context.c:115`
- Stack: `main` → `mutex_unlock` (kos) → `_alInitDevices` → `Bridge_Snd_Init` (`snd_openal_dc.c:40`) → `Backend_Snd_Init`

**Decisión**: `libAL.a` (kos-ports) == `libALdc.a` (simulant/aldc). El fork kosaio lo renombró a `libAL`. **El bug está en libAL/Flycast**: `snd_init` o `snd_sh4_to_aica_start` falla en emulador. No hay fix upstream viable a corto plazo.

**Workaround**: deshabilitar sonido en el build DC.

### 1.2 Crash al compilar con `WITH_SOUND=no`

**Síntoma**: linker errors por símbolos `S_Init`, `S_RegisterSound`, `OGG_*` etc. indefinidos. El motor los llama sin guardas.

**Fix aplicado**:
- `src/backends/sound/snd_null.c` reescrito: provee `Bridge_*` + `S_*` + `snd_is_underwater` (~70 líneas).
- `src/backends/sound/files/ogg_null.c` (movido desde `backends/sound/`): provee `OGG_*` stubs (~30 líneas).
- `objs_common.mk` líneas 184-188: `ogg_null.o` añadido al branch `WITH_SOUND=no`.

### 1.3 OpenGL no se inicializaba en DC

**Síntoma**: `Bridge_Vid: Creating window failed: OpenGL support is either not configured in SDL or not available in current SDL video driver (DREAMCASTVID_DRIVER_NAME)`.

**Diagnóstico**: kosaio sdl2-dc fork tiene un parche que selecciona el backend de video (OpenGL vs framebuffer) **vía runtime SDL hint** `SDL_HINT_DC_VIDEO_MODE`. El fork:
- `kosaio/data/repos/sdl2-dc/src/video/dreamcast/SDL_dreamcastvideo.c:151`:
  ```c
  int use_opengl = (video_mode_hint && SDL_strcmp(video_mode_hint, "SDL_DC_OPENGL_VIDEO") == 0);
  ```
- El hint debe estar seteado **antes** de `SDL_Init(SDL_INIT_VIDEO)`, porque `DREAMCAST_CreateDevice` se ejecuta en ese momento.

**Fix aplicado**:
- `src/backends/video/vid_sdl_dc.c`: nueva función `Bridge_Vid_DC_PreInit()` que setea el hint.
- `src/backends/video/vid_sdl_common.c::Bridge_Vid_Init`: llama a `Bridge_Vid_DC_PreInit()` antes de `SDL_Init`.

### 1.4 Crash en `R_InitRendererImages` (16to8.dat)

**Síntoma**: `Com_Error(ERR_FATAL, "R_InitRendererImages: Couldn't load pics/16to8.pcx")`.

**Diagnóstico**: el archivo no está en el CD, aunque existe en `pics/` del source tree. `Com_Error(ERR_FATAL)` mata el motor.

**Fix aplicado** (`src/client/refresh/gl1/gl1_image.c`):
- Si `FS_LoadFile("pics/16to8.dat")` falla, warning en vez de `ERR_FATAL`, y se setea `gl_config.palettedtexture = 0`.
- Esto evita que se use el path de paletted textures (que es el que necesita el archivo).

**TODO futuro**: regenerar `pics/16to8.dat` con la herramienta de build estándar del Q2 engine y añadirlo al `stuff/dreamcast/dev_assets.txt` cuando se vaya a un build con paletted textures.

### 1.5 Crash actual en `glBindTexture` (este es el siguiente a resolver)

**Síntoma** (log):
```
R_InitRendererImages: after glGenTextures (texnum=1)
R_InitRendererImages: after glEnable GL_TEXTURE_2D
R_Bind: enter texnum=1 gl_nobind=0x8c5fca00 draw_chars=0x0 currenttmu=0 MAX_TEXTURE_UNITS=2
R_Bind: about to set currenttextures and call glBindTexture
DEBUG: Execution halted (atexit). Entering infinite loop to read logs.
```

`glBindTexture(GL_TEXTURE_2D, 1)` crashea o llama `exit()`. No hay stack trace de KOS en el log.

---

## 2. Cambios aplicados (resumen de archivos)

### 2.1 `src/backends/os/main_dc.c`
- Quitado `INIT_NET` de `KOS_INIT_FLAGS` (línea 80-87).
- Quitado `dbgio_init()` redundante (ya no se llama manual).
- Añadido `INIT_FS_RAMDISK` y `INIT_FS_ROMDISK` (por si se necesitan).
- Cambiado `timer_spin_sleep` por `thd_sleep` en `halt_execution` (warning fix).

### 2.2 `src/backends/system/sys_dc.c`
- Sin cambios significativos (revisado en sesión).

### 2.3 `src/backends/net/net_dc.c`
- Reemplazado `qsockaddr_in` (custom struct) por el `struct sockaddr_in` real de KOS.
- `NetadrToSockadr`/`SockadrToNetadr`/`NET_GetPacket`/`NET_SendPacket`/`NET_Socket` actualizados.
- Eliminado `#include <kos/net.h>` duplicado.
- Uso correcto de `sin_addr.s_addr`, `htonl(INADDR_ANY)`, `sizeof(struct sockaddr_in)`.

### 2.4 `src/backends/sound/snd_openal_dc.c`
- `Bridge_Snd_Init` reescrito con asignación de fuentes individual (no `alGenSources(MAX_CHANNELS)` ciego).
- Cuenta `al_source_count` para shutdown y `AL_StopAllChannels` seguro.
- Guarda `al_music_source == AL_NONE` en `Bridge_Snd_RawSamples`.

### 2.5 `src/backends/sound/snd_null.c` (reescrito)
- `Bridge_Snd_*` + `S_*` stubs + `snd_is_underwater`.

### 2.6 `src/backends/sound/files/ogg_null.c` (nuevo)
- `OGG_*` stubs.

### 2.7 `objs_common.mk`
- `ogg_null.o` añadido al `SOUND_OBJS_` del branch `WITH_SOUND=no` (líneas 184-188).

### 2.8 `src/backends/video/vid_sdl_dc.c`
- `Bridge_Vid_DC_PreInit()` setea `SDL_HINT_DC_VIDEO_MODE = "SDL_DC_OPENGL_VIDEO"`.
- Llamado desde `vid_sdl_common.c::Bridge_Vid_Init` antes de `SDL_Init`.

### 2.9 `src/backends/video/vid_sdl_common.c`
- `Bridge_Vid_Init` llama a `Bridge_Vid_DC_PreInit()` antes de `SDL_Init(SDL_INIT_VIDEO)`.

### 2.10 `src/client/refresh/gl1/gl1_image.c` (temporal, para debug)
- Loads no-fatal para `pics/16to8.dat` (con warning).
- Prints granulares en `R_InitRendererImages` y `R_Bind` para localizar el crash.
- Conditional `glEnable(GL_SHARED_TEXTURE_PALETTE_EXT)` cuando paletted está deshabilitado.
- `R_SelectTexture(GL_TEXTURE0)` explícito antes del primer bind.

### 2.11 `src/client/refresh/r_image.c` (temporal, para debug)
- Prints granulares en `R_InitImages`.

### 2.12 `src/common/frame.c` (temporal, para debug)
- Prints en `Qcommon_Init` para localizar el progreso.

### 2.13 `stuff/dreamcast/dev_assets.txt`
- `music/` (directorio) → `music/track02.ogg` (un solo track) para reducir tamaño del CD dev.

---

## 3. Prints de debug activos (a limpiar tras resolver §5)

Los siguientes prints están en el código como instrumentación. Tras resolver el crash, decidir cuáles dejar y cuáles quitar:

- `src/common/frame.c`: prints en `Qcommon_Init` para hitos (Z_Init, FS_InitFilesystem, Sys_Init, NET_Init, SV_Init, CL_Init).
- `src/client/refresh/r_image.c`: prints en `R_InitImages`.
- `src/client/refresh/gl1/gl1_image.c`: prints en `R_InitRendererImages` y `R_Bind`.

Acción: tras el fix, evaluar cuáles dejar (los críticos para diagnóstico futuro) y cuáles quitar (los que sólo sirvieron para localizar este bug).

---

## 4. Diagnóstico del crash actual (§5)

### 4.1 Estado de GLdc

El kosaio sdl2-dc fork inicializa GLdc así (en `SDL_dreamcastopengl.c`):

**`DREAMCAST_GL_Initialize`** (línea 186):
```c
GLdcConfig config;
memset(&config, 0, sizeof(GLdcConfig));
glKosInitConfig(&config);
config.autosort_enabled = GL_FALSE;
config.fsaa_enabled = GL_FALSE;
config.internal_palette_format = GL_RGBA4;  // NO RGBA8
config.texture_twiddle = GL_FALSE;            // NO twiddle
glKosInitEx(&config);
```

**`DREAMCAST_GL_MakeCurrent`** (línea 260) - **BUG**:
```c
int DREAMCAST_GL_MakeCurrent(_THIS, SDL_Window *window, SDL_GLContext context) {
    glKosInit();  // <-- re-inicializa con defaults, pisa la config
    ...
}
```

### 4.2 Secuencia sospechosa

1. `SDL_CreateWindow` - no toca GLdc.
2. `SDL_GL_CreateContext` → `DREAMCAST_GL_CreateContext` → `DREAMCAST_GL_Initialize` → `glKosInitEx(&config)` (config correcta).
3. `SDL_GL_MakeCurrent` → `DREAMCAST_GL_MakeCurrent` → `glKosInit()` (DEFAULTS) - pisa `texture_twiddle=GL_TRUE`, `autosort_enabled=GL_TRUE`.
4. `R_SetDefaultState` configura varios `glEnable/glDisable` con estado inconsistente.
5. `R_Bind` → `glBindTexture(GL_TEXTURE_2D, 1)` → crash (PVR en estado inválido).

### 4.3 Otras observaciones

- `gfx_pvr_dc.c::Bridge_GFX_Init` (línea 75-77) tiene un comentario **incorrecto**: dice `internal_palette_format = GL_RGBA8` pero la real es `GL_RGBA4`.
- `Bridge_GFX_Shutdown` (línea 86) llama `glKosShutdown()`, pero SDL2 también lo llama al destruir el contexto. Doble shutdown observado en el log ("Shutting down GLDC Backend." × 2).

---

## 5. Plan de fix para el crash de glBindTexture

Pendiente de ejecutar. El usuario decidirá si ir paso a paso o todo de una.

### Cambio A - Eliminar `SDL_GL_MakeCurrent` redundante
- **Archivo**: `src/backends/video/vid_sdl_dc.c::Bridge_Vid_InitGraphics`
- **Acción**: borrar las 4 líneas que llaman `SDL_GL_MakeCurrent` + su bloque if.
- **Razón**: `SDL_GL_CreateContext` ya hace el contexto current. La llamada explícita dispara el bug del kosaio fork (`glKosInit()` sin config).
- **Riesgo**: bajo.

### Cambio B - Re-aplicar config GLdc explícitamente tras `SDL_GL_CreateContext`
- **Archivo**: `src/backends/video/vid_sdl_dc.c::Bridge_Vid_InitGraphics`
- **Acción**: añadir tras `SDL_GL_CreateContext`:
  ```c
  GLdcConfig glcfg;
  glKosInitConfig(&glcfg);
  glcfg.autosort_enabled = GL_FALSE;
  glcfg.fsaa_enabled = GL_FALSE;
  glcfg.texture_twiddle = GL_TRUE;  // Q2 renderer expects twiddled
  glcfg.internal_palette_format = GL_RGBA4;
  glKosInitEx(&glcfg);
  ```
- **Razón**: defensa en profundidad. El config que aplica kosaio en `CreateContext` puede ser pisado por su propio `MakeCurrent`.
- **Riesgo**: medio. `glKosInitEx` puede no ser seguro de re-llamar sobre un contexto ya creado. Si falla, probar sólo `glKosInitConfig` (que sólo setea defaults en la struct) o una versión que sólo cambie el subset afectado.
- **Requisito**: añadir `#include <GL/glkos.h>` (probablemente ya viene transitivamente).

### Cambio C - Corregir comentario engañoso en `gfx_pvr_dc.c`
- **Archivo**: `src/backends/video/gfx_pvr_dc.c::Bridge_GFX_Init`
- **Acción**: actualizar el comentario para reflejar la config real (RGBA4, texture_twiddle=TRUE, kosaio fork).
- **Riesgo**: ninguno. Sólo docs.

### Cambio D - Eliminar `glKosShutdown` duplicado en `Bridge_GFX_Shutdown`
- **Archivo**: `src/backends/video/gfx_pvr_dc.c::Bridge_GFX_Shutdown`
- **Acción**: comentar la línea `glKosShutdown()`; dejar que SDL2 lo maneje.
- **Razón**: doble shutdown es lo que produce el "Shutting down GLDC Backend." duplicado y puede corromper estado.
- **Riesgo**: bajo.

### Cambio E - Confirmar `texture_twiddle` (parte del Cambio B)
- Si tras el Cambio B + A vemos el motor arrancar pero con texturas corruptas, evaluar:
  - Cambiar a `texture_twiddle = GL_FALSE` y ajustar el renderer para usar formatos pre-twiddleados (invasivo), o
  - Mantener `texture_twiddle = GL_TRUE` y verificar que las texturas Q2 se twiddlean bien.

### Orden de aplicación recomendado
1. Cambio A solo. Recompilar y probar. Si funciona → listo.
2. Si A no basta, añadir Cambio B.
3. Tras el fix que funcione, aplicar Cambios C y D (limpieza).

---

## 6. Pendientes a futuro (no bloquean)

### 6.1 Regenerar `pics/16to8.dat` para builds con paletted textures
- Necesario cuando se vaya a un release con `gl_config.palettedtexture = 1`.
- Herramienta: el `q2` original genera este archivo a partir de `pics/16to8.pcx` con un conversor propio.
- Añadir el archivo a `stuff/dreamcast/dev_assets.txt`.

### 6.2 Eliminar prints de debug
- `src/common/frame.c` (Qcommon_Init hitos).
- `src/client/refresh/r_image.c` (R_InitImages).
- `src/client/refresh/gl1/gl1_image.c` (R_InitRendererImages, R_Bind).
- Decisión: dejar los que aporten valor diagnóstico futuro (ej. CL_Init done), quitar los que sólo sirvieron para localizar este bug.

### 6.3 Investigar el bug de `libAL` en Flycast
- El bug original sigue ahí: `init_spu → snd_init/snd_sh4_to_aica_start` falla en emulador.
- Posibles mitigaciones:
  - Llamar `snd_init()` y `snd_sh4_to_aica_start()` en `main_dc.c` antes de Qcommon_Init (pre-inicializar AICA).
  - Parchear `libAL/platform.c` para reintentos o skip-on-fail.
  - Probar en `lxdream` o hardware real para descartar problema de emulador.

### 6.4 Limpiar warnings de KOS PVR
- `getRegionTileClipping overflow` - observado al final del log antes del atexit. Probablemente es por un vertex submission inválido, no crítico.

### 6.5 Restaurar audio
- Una vez resuelto el bug de libAL, quitar `WITH_SOUND=no` y volver a compilar con `snd_openal_dc.c` y `libAL`.

### 6.6 Evaluar el allocator ramcast + sistema de islas
- El sistema funciona pero es complejo. Documentar el flujo para mantenibilidad.

### 6.7 `_arch_mem_top` para detección de RAM
- En `main_dc.c` se usa `_arch_mem_top` para detectar RAM total. Confirmar que el cálculo es correcto en hardware real y otros emuladores.

---

## 7. Comandos útiles (cheat sheet)

```bash
# Build DC debug
mkdc

# Inspeccionar ELF con addr2line
sh-elf-addr2line -e build/makroncast_dc_gl_debug.elf -f 0xXXXXXXXX

# Build PC32 debug
make pc.debug.gl

# Limpiar
make clean
```

---

## 8. Referencias

- KallistiOS master: `/home/daniel/Documents/projects/reference/KallistiOS/`
- libAL (kos-ports): `/home/daniel/Documents/projects/reference/kos-ports/libAL/`
- libALdc (simulant, ahora parte de libAL kos-ports): `/home/daniel/Documents/projects/reference/aldc/`
- GLdc: `/home/daniel/Documents/projects/reference/GLdc/`
- SDL2-DC kosaio fork: `/home/daniel/Documents/projects/kosaio/data/repos/sdl2-dc/`
- sdl2-dc.mk: `/home/daniel/Documents/projects/kosaio/scripts/registry/mk/sdl2-dc.mk`
