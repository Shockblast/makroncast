# PLAN: Input Maple nativo en DC con SDL2-DC como opción (estilo OpenAL)

## 0. Objetivo

Eliminar SDL2-DC del path por defecto de Dreamcast y reemplazarlo por
Maple/KOS nativo (pad + teclado + mouse), **conservando la
implementación SDL2 como opción de build**, igual que OpenAL
(`WITH_SOUND=yes/no` + `snd_null.c`/`music_null.c`).

Motivación: lo que ya funciona no se pierde; Maple pasa a ser el
default y SDL2 queda como fallback (`WITH_SDL2=yes`) para comparar,
bisecar regresiones y no bloquear el trabajo en GLdc/PVR.

Detalle clave aportado por el usuario (verificado): **GLdc ya funciona
sin SDL a nivel renderer**:
- `src/backends/video/gl/gl_main.c:2043-2051`: `R_PrepareForWindow()`
  retorna `0`, `R_InitContext(void *win)` ignora `win` y solo llama
  `GFX_Init()`.
- `src/backends/video/display/gfx_gl_dc.c:63-72`: `GFX_EndFrame()` llama
  `glKosSwapBuffers()` directo, no `SDL_GL_SwapWindow`.
- La única dependencia SDL real del path GLdc está en
  `src/backends/video/display/vid_sdl_dc.c:33-76` (creación de
  `SDL_Window` + `SDL_GL_CreateContext`) y en el loop de input
  (`in_sdl_dc.c` —renombrado desde `in_dc.c` en F0, ver §4— +
  `in_sdl_common.c`). El renderer no pide ventana.

## 1. Patrón a imitar (OpenAL / WITH_SOUND)

Referencias exactas del patrón existente:

- `config.mk.example:12`: `WITH_SOUND := yes`.
- `objs_common.mk:137-155`: branch `ifeq ($(WITH_SOUND),yes)` →
  `SOUND_OBJS_ = CORE + PLATFORM`, else → `snd_null.o + music_null.o`.
- `Makefile:126-136`: `ifeq ($(WITH_SOUND),yes)` añade
  `-DUSE_OPENAL` (+ `-lAL -lpthread` en DC).
- `src/backends/sound/snd_null.c`, `music/music_null.c`: stubs que
  mantienen el link cuando la opción está en `no`.

Traducción a input/video:

- Nuevo flag `WITH_SDL2` en `config.mk.example` (default `no`).
- Nuevo `-DUSE_SDL2` solo cuando `WITH_SDL2=yes` (hoy `Makefile:94`
  lo define incondicional para DC).
- `include $(KOSAIO_MK)/sdl2-dc.mk` solo bajo `WITH_SDL2=yes`
  (hoy `Makefile:97-100` incondicional).
- `objs_dreamcast.mk:28-33`: branch
  `ifeq ($(WITH_SDL2),yes)` → objetos SDL actuales;
  else → objetos Maple nuevos. Nada se borra del árbol.
- PC no cambia: `in_pc.c`, `vid_sdl_pc.c`, `sdl2-std.mk` intactos.

## 2. Estado actual SDL2-DC en DC (lo que se conserva)

| Archivo | Rol SDL | Destino con el plan |
|---|---|---|
| `src/backends/input/in_sdl_dc.c` (renombrado desde `in_dc.c` en F0 vía `git mv`, sin cambios de contenido) | `SDL_INIT_JOYSTICK\|EVENTS`, `JoystickOpen(0)`, mapa botones 8→`K_*` | Se conserva; se deja de linkar por defecto |
| `src/backends/input/in_sdl_common.c` | `SDL_PollEvent` (teclado/mouse/hat/ejes/botones/ventana/quit) + `HID_TranslateKey` + triggers con histéresis | Se conserva; `HID_TranslateKey` se reutiliza como referencia para la tabla Maple |
| `src/backends/video/display/vid_sdl_common.c` | `SDL_INIT_VIDEO`, `window` global, `SDL_GL_SwapWindow` | Se conserva para `WITH_SDL2=yes` |
| `src/backends/video/display/vid_sdl_dc.c` | `SDL_CreateWindow` + `SDL_GL_CreateContext` + hints `SDL_HINT_DC_VIDEO_MODE`, `ShowAskHz/Default60Hz` | Se conserva para `WITH_SDL2=yes` |
| `src/backends/video/pvr/pvr_glstub.c` | Stubs `gl*`/`glKos*` solo porque libSDL2 arrastra `SDL_dreamcastopengl.c` | Se elimina del build cuando `WITH_SDL2=no` (el link deja de arrastrar esos símbolos) |
| `src/backends/hal_input.h:25` | Declara `HID_UpdateCommon()` (acoplado a SDL) | Se mantiene declaración; implementación pasa a ser la de cada backend (`in_sdl_common.c` vs `in_maple_dc.c`) o se renombra a `HID_Poll()` neutro |

## 3. Diseño: dos backends DC en paralelo

### 3.1 Flag y defines

```make
# config.mk.example
WITH_SDL2 := no   # yes = implementación SDL2-DC actual (fallback); no = Maple nativo (default)
```
> Decisión (ruta B): el default es `no` desde F0. Los `config.mk`
> locales que aún no tengan el flag caen al branch Maple y el link
> **rompe a propósito** hasta F1 — esa rotura es el test de que el flag
> gobierna. `WITH_SDL2=yes` compila idéntico a hoy en todo momento.

```make
# Makefile (DC, reemplaza líneas 94-105)
# WITH_SDL2 ?= no documenta el default para config.mk locales sin el flag.
WITH_SDL2 ?= no
PLAT_CFLAGS := -DPLATFORM_DC -DPLATFORM_DREAMCAST

```make
# Makefile (DC, reemplaza líneas 94-105)
PLAT_CFLAGS := -DPLATFORM_DC -DPLATFORM_DREAMCAST
ifeq ($(WITH_SDL2),yes)
  PLAT_CFLAGS += -DUSE_SDL2
  include $(KOSAIO_MK)/sdl2-dc.mk
  SDL2_CFLAGS := $(SDL2_DC_CFLAGS)
  SDL2_LDFLAGS := $(SDL2_DC_LDFLAGS)
  PLAT_INC  := $(SDL2_CFLAGS)
  PLAT_LIBS := $(SDL2_LDFLAGS) -lramcast_dc -lsh4zam -ldreamroq $(WRAP_LDFLAGS) -lz
else
  PLAT_INC  := # sin SDL
  PLAT_LIBS := -lramcast_dc -lsh4zam -ldreamroq $(WRAP_LDFLAGS) -lz
endif
```

Notar: el branch PVR (`Makefile:161-162`) filtra `-lGL` porque
SDL2-DC lo añade; con `WITH_SDL2=no` ese filtro sobra pero debe
quedarse como no-op seguro mientras exista la opción.

### 3.2 Objetos (`objs_dreamcast.mk:28-33`)

```make
ifeq ($(WITH_SDL2),yes)
INPUT_DC_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/input/in_sdl_dc.o \
	$(MAKRONCAST_SRC)/backends/input/in_sdl_common.o
VID_COMMON_DC_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/display/vid_sdl_common.o
else
INPUT_DC_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/input/in_maple_dc.o
VID_COMMON_DC_OBJS_ := \
	$(MAKRONCAST_SRC)/backends/video/display/vid_kos_common.o
endif
```

`DC_DISPLAY_OBJS_` (gldc vs pvr, líneas 18-26) también se condiciona:
con `WITH_SDL2=yes` el branch `gl` sigue usando `vid_sdl_dc.c`; con
`no`, `vid_kos_dc.c` (F4, aún inexistente → el fallo es "No rule to
make target", limpio y obvio). El branch `pvr` no cambia
(`vid_pvr_dc.c`, ya SDL-free).
El branch `pvr` ya no usa ventana SDL (`vid_pvr_dc.c`); con
`WITH_SDL2=no` además desaparece `pvr_glstub.c` del link (condicionarlo
a `WITH_SDL2=yes`, ya que su única razón de ser es satisfacer símbolos
de libSDL2).

### 3.3 Input Maple (`in_maple_dc.c`, nuevo, default)

Implementa el mismo contrato `hal_input.h` (`HID_Init/Shutdown/Update/Read`):

- **Pad** (`<dc/maple/controller.h>`): `maple_enum_type(n, MAPLE_FUNC_CONTROLLER)` +
  `maple_dev_status()` → `cont_state_t`. Diff de `buttons` contra frame
  anterior → `Key_Event` (reutiliza el mapa 8→`K_*` de
  `in_sdl_dc.c:19-28`,
  extendido a DPad `CONT_DPAD_*` → `K_DPAD_*` que hoy viene por
  `SDL_JOYHATMOTION`). Ejes `joyx/joyy` (-128..127) → `joy_x/joy_y`
  directo (sin `/256`; hoy SDL normaliza en `in_sdl_common.c:279-280`).
  Triggers `ltrig/rtrig` 0-255 con umbral (p.ej. `>64` pressed) en vez
  de la histéresis SDL de ejes 2/3. `joy2x/joy2y` → `joy2_x/joy2_y`.
- **Mouse** (`<dc/maple/mouse.h>`): `mouse_state_t` (`dx/dy/dz`,
  `MOUSE_LEFTBUTTON/RIGHTBUTTON/MIDDLEBUTTON/SIDEBUTTON`) → acumular
  `mouse_dx/dy`, `dz` → `K_MWHEELUP/DOWN`, botones → `K_MOUSE1-5`.
- **Teclado** (`<dc/maple/keyboard.h>`): dos mecanismos combinados:
  - `key_states[KBD_KEY_*].value == KEY_STATE_CHANGED_DOWN/UP` →
    `Key_Event` con tabla `KBD_KEY_*` → `K_*` (trascripción de
    `HID_TranslateKey`, `in_sdl_common.c:98-167`).
  - `kbd_queue_pop(dev, 1)` → `Char_Event` (reemplaza `SDL_TEXTINPUT`;
    respeta auto-repeat configurado por `kbd_set_repeat_timing`).
  - Caso grave/backtick (`in_sdl_common.c:202-204`) se replica con
    `KBD_KEY_TILDE`.
- `main_dc.c:89-94`: `KOS_INIT_FLAGS` pasa a
  `INIT_CONTROLLER | INIT_KEYBOARD | INIT_MOUSE` (el flag ya existe,
  solo falta pedir los drivers; el ejemplo `keytest.c` confirma el uso).
- Bugs HW conocidos a manejar (documentados en `dc/maple.h`): rumble
  hace beep en VMUs; insertar VMU re-enumera el pad (debounce/detach
  transitorio). No bloquear rumble en fase 1; dejar `purupuru` para fase 2.

### 3.4 Video sin SDL (`vid_kos_dc.c` + `vid_kos_common.c`, nuevos)

Solo necesario para el render `gldc` con `WITH_SDL2=no`
(el render `pvr` ya es SDL-free vía `vid_pvr_dc.c`):

- `Display_Init()`: sin `SDL_Init`; no-op o `vid_init` cable-aware.
- `Display_InitGraphics()`: reemplazo directo de
  `vid_sdl_dc.c:33-76`: `vid_set_mode(DM_640x480, PM_RGB565)` (o modo
  por cable, des-hardcodeando `vid_check_cable`) + `glKosInitEx`
  con los params que hoy pone SDL2-DC a mano: `autosort`,
  `texture_twiddle`, `internal_palette_format=RGBA4`, `fsaa`.
  Los valores exactos están documentados en `IA/archivado/plan-gldc.md`
  (P1/P2/P6) — copiarlos, no reinventarlos.
- `Display_SwapBuffers()`: `glKosSwapBuffers()` (ya lo hace
  `gfx_gl_dc.c:71`; el `SDL_GL_SwapWindow` de `vid_sdl_common.c:48`
  desaparece en este branch).
- `Display_ShutdownGraphics()`: `glKosShutdown()` único dueño
  (hoy el comentario `gfx_gl_dc.c:59` dice que lo maneja SDL;
  en branch Maple lo maneja `vid_kos_dc.c`, cerrando el doble-shutdown
  documentado en plan-gldc P4).
- `Display_GrabInput()`: no-op (ya lo es en DC).
- Focus/mute/pause de `in_sdl_common.c:310-380` no se portan
  (nunca disparan en DC).

### 3.5 Qué NO se toca (salvo el `mv` de F0)

- `in_sdl_dc.c` (tras `git mv in_dc.c → in_sdl_dc.c`, contenido idéntico),
  `in_sdl_common.c`, `vid_sdl_dc.c`, `vid_sdl_common.c`:
  intactos en contenido, solo des-linkados por defecto.
- PC: `in_pc.c`, `vid_sdl_pc.c`, `gfx_gl_pc.c`, `sdl2-std.mk`: intactos.
- `hal_input.h`: sin cambio de firma en fase 1 (solo cambia qué `.c`
  implementa `HID_*`). Renombrar `HID_UpdateCommon` a neutro queda para
  limpieza final, no para este plan.

## 4. Fases

1. **F0 — Flag + rename sin cambios de código**: `WITH_SDL2` en
   `config.mk.example` + branches en `Makefile` y `objs_dreamcast.mk`,
   más `git mv src/backends/input/in_dc.c →
   src/backends/input/in_sdl_dc.c` (puro, sin tocar contenido;
   historial via `git log --follow`). Simetría resultante:
   `in_sdl_dc.c` vs `in_maple_dc.c`, igual que `vid_sdl_dc.c` vs
   `vid_kos_dc.c`. Default `no` debe fallar en link (faltan
   `in_maple_dc.c`/`vid_kos_dc.c`) — esa rotura es intencional y es el
   test de que el flag gobierna (ruta B). `WITH_SDL2=yes` debe compilar
   idéntico a hoy.
2. **F1 — Pad Maple**: `in_maple_dc.c` con solo controller.
   ✅ Hecho: `in_maple_dc.c` (botones A/B/X/Y/START/DPad vía diff +
   triggers analógicos 0-255 con histéresis 132/128, sticks directos
   -128..127) + `vid_kos_common.c` mínimo (Display_Init/Shutdown/
   SwapBuffers/AppActivate + `joy_current_lbls`/
   `joy_altselector_pressed`). Default+PVR linka limpio; `lint` OK.
   Criterio: menú navegable + `joy_*` mueve vista igual que SDL
   (comparar `IN_Move` en ambas builds).
3. **F2 — Teclado Maple**: tabla + queue + ascii.
   ✅ Hecho: `Maple_TranslateKey` (trascripción de `HID_TranslateKey`,
   letras/números/puntuación/keypad/F1-F12), transiciones
   `CHANGED_DOWN/UP` → `Key_Event`, `kbd_queue_pop(dev,0)` + manual
   `kbd_key_to_ascii` → `Char_Event` (tilde excluida, como el
   `ignore_next_textinput` SDL), diff de mods → `K_CTRL/SHIFT/ALT`,
   `INIT_KEYBOARD` en `main_dc.c`. Default+PVR y ambos fallback SDL
   linkan limpio, sin warnings; `lint` OK.
   Fix post-test: press/release por `key_states` perdía transiciones
   (driver refresca a ~VBL, más rápido que el frame → release tragado
   = tecla pegada). Ahora el handler IRQ del driver (`kbd_set_event_
   handler`) anota flags sin pérdida y el game thread los drena
   (down-antes-que-up por tecla); queue→Char y diff de mods intactos.
   Criterio: consola (`menu_load mkdc_dev.menu`, `Char_Event` imprime)
   + regiones.
4. **F3 — Mouse Maple**: `dx/dy/dz` + 4 botones.
   ✅ Hecho: `HID_UpdateMouse` (deltas acumulados de todos los mice,
   botones LEFT/RIGHT/MIDDLE/SIDE → K_MOUSE1-4 por diff, wheel `dz`
   → pares MWHEELUP/DOWN por notch como SDL), `INIT_MOUSE` en
   `main_dc.c`. Default+PVR limpio sin warnings; fallback SDL intacto;
   `lint` OK.
   Criterio: `m_yaw/pitch` responden, wheel cambia arma.
5. **F4 — Video KOS para gldc**: `vid_kos_dc.c`.
   ✅ Hecho: `vid_set_mode(DM_640x480, PM_RGB565)` + `glKosInitEx` con
   los params exactos de SDL2-DC (autosort off, FSAA off, RGBA4,
   twiddle off), `R_InitContext(NULL)` después, `glKosShutdown` único
   dueño en shutdown, VGA forzado como `vid_sdl_dc.c`. Split sin
   símbolos duplicados (común: Init/Shutdown/Swap/AppActivate;
   `vid_kos_dc.c`: InitGraphics/.../GrabInput). Fix de link: `-lGL`
   directo en `RENDER_LIBS` cuando `WITH_SDL2 != yes` (antes venía en
   `SDL2_DC_LDFLAGS`). Las 4 combinaciones linkan limpio; `lint` OK.
   Criterio: misma imagen que `WITH_SDL2=yes` (screenshot
   comparativo), sin doble-shutdown, cable VGA/RGB handled.
6. **F5 — Limpieza**:
   - `pvr_glstub.c`: se QUEDA incondicional (no se condiciona a
     `WITH_SDL2=yes`). Razón: `textures/pvr.c` llama `glGetError` y el
     branch PVR filtra `-lGL` siempre (`Makefile`), así que el stub es
     el único proveedor también sin SDL. Condicionarlo rompería el link
     PVR+Maple.
   - `KOS_HEAP_HEADROOM` 4MB (`main_dc.c:215`): SIN CAMBIO. Sin medición
     de heap KOS en runtime (solo serial con juego corriendo) no se toca
     el layout de memoria de una máquina de 16MB. Reevaluar con
     `KOS_GetSystemUsedRam` en mano.
   - Filtro `-lGL` (`Makefile`): correcto como está (siempre fuera en
     PVR, `-lGL` directo solo en GLdc sin SDL).
   - ✅ `OBJ_DIR` por branch: `build/dc/` (Maple) vs `build/dc-sdl2/`
     (`WITH_SDL2=yes`). Sin esto, `make` no re-linkaba al alternar
     branches (stale `.elf`). `clean-dc` y `mkdc clean` cubren ambos.
     Los `.elf`/`.bin` finales siguen con nombre estable (sobreescritura
     = último build manda, correcto para sync/CDI).
   - ✅ Stamp `build/dc-branch.stamp`: el `.elf` plano es compartido, así
     que un prerequisite fantasma (`force-relink`) fuerza exactamente un
     relink cuando el flag cambia (verificado el ciclo 4 casos:
     link/silencio/link/silencio).

## 5. Riesgos

- **OBJ_DIR no incluye WITH_SDL2**: `build/dc/<mode>/<rend>` es el mismo
  dir en ambos branches. Al cambiar de branch sin limpiar, `make` puede
  considerar el `.elf` al día y NO re-linkar (detectado en F3). Al
  alternar branches, borrar `build/makroncast_dc_*.elf(.bin)` o hacer
  `make clean-dc`. Candidato F5: codificar el branch en `OBJ_DIR`.

- **GLdc params a mano (F4)**: twiddle/autosort/paleta RGBA4 deben
  copiarse de SDL2-DC (`plan-gldc.md`), no adivinarse. Riesgo acotado
  porque el renderer es agnóstico a la ventana (ver §0).
- **Teclado no-US**: `kbd_key_to_ascii` depende de `region/mods/leds`;
  probar al menos US + una europea; S3 key sin equivalente SDL.
- **Hotplug/re-enumeración**: callbacks Maple en IRQ; solo setear
  flags ahí, procesar en `HID_Update` (hilo juego), nunca lógica pesada.
- **Doble mantenimiento**: dos backends DC conviven. Costo aceptado a
  cambio de no perder lo que funciona; la opción se puede retirar en
  un release posterior cuando Maple lleve 2 builds estables.

## 6. Estimación

F0: 0.5 día. F1: 1-2 días. F2: 2-3 días (tabla grande).
F3: 0.5 día. F4: 2-4 días (tuneo GLdc + cable/Hz).
F5: 1 día + medición. Total aprox. 1.5-2 semanas de trabajo DC
con validación en Flycast por el usuario (`cdi --update-bin`).
