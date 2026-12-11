# Diagnóstico: pantalla negra + frames colgados en PVR nativo (Dreamcast)

Fecha: 2026-12-10. Estado: **RESUELTO** (causa raíz en §10: lib KOS vieja enlazada, no los emisores; archivado 2026-12-11).
Rama de trabajo: `makroncast` local con instrumentación `diag experiment 1` (ver §7).

---

## 1. Síntomas (emulador Flycast + hardware real)

- Pantalla negra total (sin vídeo), en emulador y en hardware real.
- El juego "funciona" pero muy lento: cada frame toma ~200 ms.
- Sonido con stutter grave repetitivo (una cinemática RoQ de fondo suena entrecortada).
- Controles responden pero lentos. Todo el juego en bajos frames.
- `pvr_wait_ready timeout (TA hung?)` en serial, una vez por arranque.
- Tras el timeout: `frames` (pageflips KOS) se queda clavado en **1** para siempre.
- `vbl` (vblank IRQ) **sí avanza** (~60/s): entrega global de IRQ viva.
- Cero IRQs de error TA (`STRIP_HALT / TA_INPUT_ERR / TA_INPUT_OVERFLOW / OPB_OUTOFMEM / ISP_OUTOFMEM`).

### Métricas típicas (`metrics_dump`, consola fullscreen, sin mapa)

```
CL_Frame         ~208ms   SCR_UpdateScreen ~208ms
R_BeginFrame     ~107ms   (1er wait_ready, timeout 100 ms + overhead)
SCR_Console      ~100ms   (2º wait_ready implícito en el primer ListBegin + submit)
R_EndFrame         0.015ms (async, no bloquea)
PVR_VtxBuf 0 / Max 0      (REGDONE nunca vuelve a disparar)
PVR_2DQuads ~450-580      (la CPU SÍ envía quads cada frame)
map=? view=(0 0 0)        (sin mundo: frame 2D puro)
```

### `pvr_stats` típico

```
PVR TA: reg 0.683 ms, rnd 0.023 ms, frame 1251 ms (0.8 fps), vtx 0 KB, frames 1
PVR IRQ: vbl <avanza>, frames 1, listmask 0x15, ta_ready -1
```

> ⚠️ **OJO — lecturas inválidas por skew headers/lib (ver §9):**
> `0.8 fps` y `listmask 0x15` son **basura estable de stack** (offsets desplazados
> por `6a868cb`). Señales fiables: `frames`, `vbl_count`, `vtx_buf_used`,
> timeouts de `wait_ready`, ausencia de `PVR-ERR`.

---

## 2. Hechos establecidos (evidencia dura)

| # | Hecho | Cómo se probó |
|---|-------|---------------|
| F1 | El frame 1 completa (render + flip + pageflip). | `frames=1`, `rnd≈0.023ms`, `vtx≈0` (frame casi vacío/blanks). |
| F2 | Desde el frame 2, ningún `wait_ready` tiene éxito. | `R_BeginFrame ≈107ms` = timeout de 100 ms de `genwait_wait` + overhead, todos los frames. |
| F3 | `ta_busy` queda a 1 para siempre. | `pvr_check_ready() == -1` entre frames, siempre. |
| F4 | Ningún DONE de lista vuelve a llegar (`lists_transferred != enabled` eterno). | Sin flips + `vtx` congelado (REGDONE requiere todos los DONEs). |
| F5 | Ningún error TA dispara IRQ. | Hooks propios a los 5 eventos (ver §7): silencio total en decenas de frames. |
| F6 | Los headers sometidos son válidos (POT 8..1024). | Validador en `PVR_FlushState`: cero líneas `PVR: BAD` con ~500 quads/frame. |
| F7 | Determinista en HW y emu desde arranque limpio. | Mismo patrón en todas las builds y ambos targets. |
| F8 | Una escena mínima standalone (triángulo OP / escena vacía) TAMPOCO completa post-wedge. | Comandos `pvr_testtri [empty\|nosubmit]` (§7): `frames` quieto. |
| F9 | Stock KOS `pvrmark` también sale negro en este Flycast. | Test del usuario 2026-12-10. Pero su `4.59 fps` es basura (ver §5); solo consta que el loop corre. |
| F10 | Stock KOS `texture_render` también sale negro. | Arranca en modo RTT (`pvr_scene_begin_rtt`, API nueva 2.3.0) → no valida el path clásico. Clásico (tecla B) sin probar. |

Conclusión intermedia: **la TA deja de completar ingestión de listas tras el frame 1,
sin fault IRQ, con datos aparentemente válidos**. El wedge es permanente
(ninguna escena posterior lo levanta; solo un reset/re-init lo haría).

---

## 3. Hipótesis investigadas y veredicto

### 3a. Headers de textura NPOT → DESCARTADA (con evidencia)
KOS `pvr_poly_compile` exige POT (`assert popcount==1`, y el campo USIZE/VSIZE
solo codifica POT). Se auditó: `conback 512²VQ`, `conchars 128²`, atlas
`256²/512²`, pics `32²/64²`, `***dither*** 8²`… todo POT. Además se instaló
validador en `PVR_FlushState` (fuerza fallback untextured + log): **cero disparos**.

### 3b. Strip abierto sin EOL (fila de solo-espacios en `R_DrawStringRow`, etc.) → DESCARTADA como causa raíz
Mecanismo real y peligroso (TA espera strip eternamente, sin IRQ), y existía:
`R_DrawStringRow` compilaba el header antes del loop y las filas en blanco
emitían 0 vértices. **Corregido** (flush perezoso al primer glifo) + misma clase
en dlights (flush perezoso tras test de centro visible), sky/flare/sprite
(skip si quad entero tras near plane), partículas (`num==0` ya existía).
**El wedge persiste idéntico desde arranque limpio con los guards activos**
(build verificado por huella `diaground`). No era (solo) esto.
Los guards se quedan: son robustez correcta igualmente.

### 3c. Init params (strip_len / double-buffer / vertex size / OPB) → EXONERADOS uno a uno
Cada knob se varió con build verificada por línea cfg (`bufmode/strip/vbuf/opb/overflow/diaground`):

| Build | Cambio vs baseline | Resultado |
|-------|--------------------|-----------|
| strip `STRIP_LEN_6 → 2` (default KOS) | +fflush | sigue colgado |
| `vbuf_doublebuf_disabled 0 → 1` | +fflush (1ª vez sin huella válida) | **no concluyente** |
| `vbuf_doublebuf_disabled 1` + huella `diaground=5` | verificado | sigue colgado → flip exonerado |
| `vertex_buf_size 1 MB → 640 KB` (valor validado GLdc) | verificado `diaground=6` | sigue colgado |
| `opb 8 → 16` + `overflow 2 → 3` (defaults KOS) | verificado `diaground=7` | sigue colgado |

### 3d. Mezcla de listas / orden OP→TR→PT → DESCARTADA
KOS permite cualquier orden (`pvr_scene.c:183`) y auto-rellena blanks en
`scene_finish`. Nuestro wrapper abre PT una vez y cierra una vez. Frame 1
(blanks) lo prueba.

### 3e. Mezcla `pvr_prim` (header) + DR (verts) → DESCARTADA
Es el path sancionado (`pvrmark_strips_direct.c:100-133`): header por `pvr_prim`,
vértices por `pvr_dr_target/commit`. Idéntico al nuestro.

### 3f. QACR/SQ pisado por otro usuario SQ → DESCARTADA
- KOS: todo SQ pasa por `sq_lock`/`sq_unlock` (mutex recursivo, restaura mapeo).
- `pvr_txr_load` → `pvr_sq_load` → `sq_cpy` (lock/unlock balanceado).
- ramcast (`Mem_ZeroSQ/CopySQ`): guarda/restaura QACR0/1 sin mutex pero sin
  preempción SQ en IRQ; balanceado en single-thread.
- `sq_fast_cpy` y `sq_flush` no tocan QACR (solo escriben/disparan ventana SQ).
- `pvr_dr_addr` init = `MEM_AREA_SQ_BASE` (correcto).

### 3g. `pvr_poly_cxt` con blend/depth/culling inválidos → DESCARTADA
`src_enable/dst_enable` en DISABLE es lo correcto (son del accumulation buffer;
los ejemplos tampoco los tocan). Depth ALWAYS+WRITE en PT, culling NONE,
strip_len, REPLACE/MODULATE, CLAMP/REPEAT: todo legal y dentro de lo que
KOS/examples usan.

### 3h. Símbolos duplicados (`--allow-multiple-definition`) → DESCARTADA
`pvr_glstub.c` solo stubbea GL. Ninguna definición nuestra colisiona con
símbolos PVR/ASIC de KOS.

### 3i. Commit KOS `6a868cb` como causa funcional → DESCARTADO (ver §5)
Diseccionado: reporting-only. No puede colgar la TA. (Sí corrompe diagnósticos
bajo skew headers/lib.)

### 3j. Video output (cable/modo) como causa única → DESCARTADA
`frames` cuenta pageflips (render completado), independiente del cable.
Frames clavados = la TA no completa, no es solo "no se ve".

---

## 4. Hallazgos KOS 2.3.0 (referencia `reference/KallistiOS @ 9926b70`)

Fuente de verdad para el runtime enlazado (banner: `9926b70`). Puntos clave:

- `pvr_wait_ready` = `genwait_wait(&ta_busy, ..., 100)` con timeout **100 ms**,
  **sin fast-path**: si la TA está libre, igual duerme los 100 ms enteros
  (nadie despierta). Un timeout aislado NO prueba `ta_busy==1`; `ta_ready==-1`
  entre frames SÍ lo prueba (nuestro caso).
- `ta_busy` solo se limpia en `pvr_render_lists()` (al ARRANCAR el render),
  que corre en handler IRQ (DONEs) y en vblank. Sin DONEs → stuck eterno.
- DONE/REGDONE comparten condición (`lists_transferred == enabled`).
  `vtx_buf_used` solo se actualiza en REGDONE → `vtx=0` prueba que ningún
  REGDONE volvió a disparar.
- Error TA (`STRIP_HALT / TA_INPUT_ERR / OVERFLOW / OPB_OOM / ISP_OOM`) solo
  enganchado bajo `PVR_RENDER_DBG` → en release mueren en silencio. De ahí
  nuestros hooks (ver §7).
- `pvr_scene_begin` NO espera; la espera es perezosa en el primer `list_begin`
  (`pvr_start_ta_rendering`). Nuestro `wait_ready` explícito pre-`begin`
  duplica la espera (inocuo pero suma ~100 ms cuando hay wedge).
- `pvr_state` del renderer: `list_reg_open=NONE`, `lists_closed=0` por escena;
  auto-blanks para listas habilitadas-no-cerradas en `scene_finish`.
- `pvr_poly_compile` asserts POT (compilan fuera en release → cuelgue
  silencioso, de ahí el validador).
- `pvr_dr_target` = `(pvr_dr_addr ^= 32)`, `pvr_dr_addr` init `MEM_AREA_SQ_BASE`.
  `sq_flush` = `pref`. `sq_fast_cpy` no toca QACR.
- `PVR_LIST_NONE = -1` (en 9926b70; en master posterior pasa a 5 — ver §5).
- Frustum compartido `frustum[4]` (sin near plane) → superficies tras el near
  pasan el cull y `PVR_EmitPoly` las dropea enteras (vismask==0) → por eso los
  guards del §3b en world/sky/flare/sprite/particles seguirán haciendo falta
  en mapa aunque no sean el wedge del boot.
- `pvr_tareg` (lecturas `PVR_TA_*`): **no fiables en Flycast**
  (devuelve `0x4a7ce940` / `0xffffffff` — basura sin emular). Solo valdría en HW real.

---

## 5. Commit KOS `6a868cb` + skew headers/lib del entorno (2026-12-10)

`6a868cb pvr: Report OPB overflow use in pvr_get_stats()` existe en el source
del contenedor de build (`a22561c`) pero NO en el checkout de referencia ni en
la lib enlazada (banner: `9926b70`).

**Disección**: añade `opb_overflow_used/max` a `pvr_stats_t` (+16 B en mitad del
struct) + lectura de `PVR_TA_OPB_POS` en path REGDONE + doc. **TA-neutral**:
no toca registros de escritura, IRQ, init ni listas. No puede ser la causa
del wedge en el binario actual.

**Hallazgo colateral (importante)**: el build compila contra **headers del
source del contenedor (`a22561c`, CON el commit)** pero enlaza **libs prebuilt
Nov-18 (`9926b70`, SIN el commit)** → skew:
- `frame_count`, `vbl_count`, `vtx_buf_used/max`: offsets idénticos → **fiables**.
- `frame_rate`, `enabled_list_mask`: desplazados +16 → **basura estable**
  (nuestro `0.8 fps`, `listmask 0x15` y los `4.59 fps` de pvrmark son vacíos).
- Sin corrupción funcional (la lib escribe MENOS de lo que nuestro struct reserva).
- `PVR_LIST_NONE` (`-1` vs `5`): benigno (nunca cruzamos ese sentinel con la lib).
- Peligro futuro: si KOS se reconstruye del source nuevo con headers viejos en
  nuestro lado, la lib escribiría 16 B fuera del struct (stack-smash).
  Mantener headers+lib en lockstep.

Explicación probable del diagnóstico previo ("el commit rompió la TA"): tras
entrar al include path, los números de `pvr_stats` cambiaron → pareció
regresión funcional. Era corrupción diagnóstica.

---

## 6. Resultados en ejemplos stock KOS (mismo Flycast, .elf directo)

| Ejemplo | Path ejercitado | Resultado | Valor |
|---------|-----------------|-----------|-------|
| `texture_render` | RTT (`pvr_scene_begin_rtt`, API nueva) + OP texturado | Negro. **Sin stats de salida** (solo imprime al salir con START) ni prueba de modo clásico (tecla B). | No discrimina nada todavía. |
| `pvrmark` | OP untextured (`pvr_prim` only, sin DR), auto-blanks | Negro, loop corriendo. Su `~4.59 fps` es **basura** (§5). | Pendiente: no sabemos si hace flips (no imprime `frame_count`/`vbl_count`). |

**Pendiente**: `pvrmark` con contadores reales, o `B` + `START` en `texture_render`
(flip clásico + stats de salida). Cero coste, alta señal.

---

## 7. Cambios aplicados en el árbol (todo revertible, todo marcado DIAG)

Experimento 1 = hooks + validador + sondas. Guards anti-strip-vacío (permanentes,
correctos con independencia del wedge).

| Fichero | Cambio |
|---------|--------|
| `pvr_backend.c` | Hooks IRQ TA-error (`PVR_HookTAErrors`, reporte diferido en `BeginFrame`); línea cfg `bufmode/strip/vbuf/opb/overflow/diaground`; knob `PVR_STRIP_LEN_TEST`; knob single/double buffer; knob vertex size; knob OPB/overflow. |
| `pvr_context.c` | Validador dims POT en `PVR_FlushState` (fallback untextured + 1 log/imagen). |
| `pvr_local.h` | `PVR_STRIP_LEN_TEST`, `PVR_DIAG_ROUND` (actual: **7**). |
| `display/metrics_pvr.c` | `pvr_stats`: línea `PVR IRQ: vbl/frames/listmask/ta_ready`; comandos `pvr_testtri [empty\|nosubmit]` (escena standalone triángulo / vacía / header-sin-verts); comando `pvr_tareg` (solo útil en HW real). |
| `pvr_draw.c` | `R_DrawStringRow`: flush perezoso al primer glifo (filas en blanco no tocan la TA). |
| `pvr_light.c` | `PVR_RenderDlights`: flush perezoso tras cull + test de centro visible (airtight: centro delante ⇒ ≥1 tri emitido). |
| `pvr_sky.c` | Skip de cara si sus 4 esquinas tras near plane (antes de bind/flush). |
| `pvr_flare.c` | `PVR_FlareQuad`: clip primero + skip si todo detrás (antes de bind/flush). |
| `pvr_sprite.c` | Transform+test antes de abrir lista; skip si todo detrás; el submit reutiliza el clip ya calculado (sin re-transformar). |
| `pvr_particle.c` | Ya tenía early-out `num_particles<=0` (verificado, sin cambios). |

Estado de knobs probados (todos con build verificada por cfg, todos wedge):
strip 6→2 · double→single→double · vertex 1 MB→640 KB · opb 8→16 + overflow 2→3.

---

## 8. Estado actual y pendientes (para continuar fuera)

**Build actual**: `diaground=7`, double-buffer, strip 2, vbuf 640 KB, opb16/ov3,
guards activos, diag activo. Comportamiento: frames=1, resto idéntico a §1.

**Pendientes por respuesta externa**:
1. `pvr_stats` tras build round-7 (OPB 16): ¿frames avanza? *(cfg ya verificada por el usuario)*
2. `texture_render`: tecla **B** (clásico) + **START** (stats con frame/vbl reales).
3. `pvrmark` con `frame_count`/`vbl_count` (hay que añadirle prints o usar el nuestro).
4. HW real: tipo de cable (VGA/RGB/compuesto), ¿ejemplos también negros allí?, `pvr_tareg` ×2 por serial.
5. Flycast: log propio durante el run (warnings TA/PVR/FTRV/ISP), settings de cable y versión.

**Hipótesis vivas (ordenadas)**:
- H1. Veneno de datos aún no cubierto en path boot (emisor 2D no auditado o con bug en el guard). Requiere: bisect por descarte de emisores 2D (build con 2D selectivo) o captura del stream.
- H2. Init/config aún no probada que difiera del KOS-usual-validado: video mode (`640x480IL`+1 framebuffer), `autosort`, `fsaa`, orden `vid_init`/`pvr_init`, `pvr_set_bg_color`… Menos probable (los ejemplos usan lo mismo).
- H3. KOS 2.3.0 prebuilt (Nov-18, GCC 15.2.0) malcompilado en path PVR/IRQ/SQ. Test: ejemplo stock + rebuild KOS desde source (esto último SÍ altera KOS; coordinar).
- H4. Flycast no completa/emula mal el pipeline TA de KOS 2.3.0 (aunque HW real también negro — verificar (4) con cable conocido).

**No tocar KOS (petición expresa)**: pin de includes a `9926b70` (referencia) es
config de nuestro build, no altera KOS, y restauraría stats veraces. Propuesto,
pendiente de decisión.

**Nota de higiene**: con el wedge permanente, todo test post-cuelgue es
no-concluyente (testtri/nosubmit no pueden validar nada una vez `ta_busy`
atascado). Cada experimento debe evaluarse desde **arranque limpio**.

---

## 9. Apéndice: señales NO útiles como evidencia (descartadas y por qué)

> Regla: la basura estable parece convincente (valores constantes entre runs
> porque es el mismo slot de stack con los mismos restos). Constante ≠ válido.

| Señal | Valor visto | Por qué NO usarla |
|-------|-------------|-------------------|
| `frame_rate` nuestro (`0.8 fps`) | `pvr_stats` / FRZ (`PVR_Fps 0`) | Offset desplazado +16 B por `6a868cb`: la lib vieja no escribe ese campo; leemos stack sin inicializar. Ver §5. |
| `enabled_list_mask` (`0x15`) | `pvr_stats` (`PVR IRQ`) | Mismo motivo: campo más allá de lo que escribe la lib vieja. El `0x15` es resto estable, no prueba de listas habilitadas. (Que *debería* ser `0x15` por nuestros params es deducción, no medición.) |
| `~4.594030 fps` de pvrmark | salida del ejemplo | Misma skew (ejemplo compilado con headers nuevos + lib vieja): el `frame_rate` que promedia es basura. Solo consta que el loop corre y que imprime cada ~5 s. |
| `PVR_TA_*` en Flycast (`0x4a7ce940`, `0xffffffff`) | `pvr_tareg` | Flycast no emula esas lecturas (offsets TA válidos son pequeños: buffer 0 en `0x0`). Valores imposibles = vía muerta en emu. Solo valdría en HW real. |
| `R_BeginFrame ≈107 ms` como "coste" | `metrics_dump` | No mide trabajo: es el timeout íntegro de `genwait_wait` (100 ms + overhead). `genwait` NO tiene fast-path: duerme el timeout completo aunque la TA esté libre. Prueba que hubo timeout, nada más. |
| `SCR_Console ≈100 ms` como "submit lento" | `metrics_dump` | Misma causa: es el *segundo* `wait_ready` implícito (primer `ListBegin` del frame), no el coste de los SQs. El submit real tras el timeout es rápido. |
| `PVR_VtxBuf 0 KB` como "nada ingerido" | `pvr_stats` | Resolución de KB: cualquier frame de <1 KB (p. ej. solo blanks ≈100 B) muestra 0. No distingue "frame vacío completado" de "TA sin REGDONE". Lo único sólido: nunca se vio `>0`. |
| Silencio de `PVR-ERR` en Flycast como "no hay fault" | serial | Los hooks están verificados, pero Flycast podría no emular los IRQ de error TA en absoluto. El silencio solo es prueba en HW real con serial. |
| `frames=1` como "el frame 1 renderizó datos" | `pvr_stats` | Un flip solo prueba REGDONE+RENDERDONE+PAGEFLIP; con `vtx≈0` el frame 1 fue (casi) blanks auto-generados. No prueba que el path de datos funcione. |
| `PVR_RegMs/RndMs/FrameMs = 18446744073709` | FRZ snapshot | Centinela `-1` (uint64) de KOS formateado como entero: significa "sin completar ni un frame", no una medición. |

Señales que SÍ son fiables (offsets idénticos en ambas versiones del struct o
conductuales, no de stats): `frames`, `vbl_count`, `vtx_buf_used` (a
resolución de escena: 0 vs >0 tras frames con datos), timeouts de
`wait_ready` (ocurren), `ta_ready` (`pvr_check_ready` lee `ta_busy`
directo), presencia/ausencia de líneas `PVR-ERR`/`PVR: BAD` **en HW real**,
y las líneas cfg de build (`diaground`, knobs).

---

## 10. Resolución (2026-12-10, sesión posterior)

**El wedge era la lib KOS vieja enlazada (`9926b70`, prebuilt 18-nov), no los
emisores de Makroncast.** Al recompilar Makroncast contra la KOS actual del
contenedor (`60229d9`, 9-dic, headers+lib consistentes) el renderer PVR
funciona: cero `pvr_wait_ready timeout`, mapa base2 carga y se renderiza
(cap captura Flycast: geometría texturada visible). Los knobs de diaground 2–7
no podían arreglarlo porque el fallo estaba en la lib enlazada, debajo de
todos ellos.

Evidencia discriminante (Flycast, misma máquina):

| Test | Lib | Resultado |
|------|-----|-----------|
| Makroncast diaground7 (bin 04:53) | 9926b70 (banner) + headers post-6a868cb | Wedge (frames=1) |
| Makroncast rebuild actual | 60229d9 consistente | OK (sin timeouts, renderiza) |
| Kostest mínimo (tri OP o PT, params Makroncast) | 60229d9 | OK (298 flips/300) |
| Kostest mínimo | 60229d9 con `pvr_sync_reg_buffer` revertido a forma 9926 | OK en Flycast (hunk f72633c8 exonerado en emu; en HW real el commit upstream documenta OPB_OUTOFMEM espurio 1 de cada 2 flips) |
| Kostest PT | 60229d9 con enum `PVR_LIST_NONE=-1` revertido (9cb0ce9e) y `.o` PVR recompilados | OK en Flycast (GCC 15.2 enmascara bien en FIELD_PREP; exonerado en emu) |

Entre `9926b70` y `60229d9` hay solo 39 commits. En el path PVR: `6a868cb7`
(stats OPB), `f72633c8` (OPB_END antes de TA_INIT — fix de OPB_OUTOFMEM
espurio en cada flip, visto en HW), `9cb0ce9e` (LIST_NONE signed), `6c2ef287`
(move de headers arch). Fuera de PVR destaca una serie de
scheduler/genwait/thread (mutex boost, atomics de tid, reent estático…)
candidata si se quiere el culpable exacto bajo carga pesada de Makroncast;
no hace falta para la solución.

Notas:

- Los ejemplos stock (`pvrmark`, `texture_render`) "negros" eran builds
  contra la misma lib vieja; recompilados con 60229d9 deben flippear bien
  (el kostest mínimo con su mismo patrón lo hace).
- **Regla operativa**: headers y lib de KOS siempre en lockstep de la misma
  revisión; nunca enlazar contra `libkallisti.a` prebuilt de otra fecha que
  los headers. Verificar el banner `Git revision:` al arrancar.
- El contenedor quedó pristine (`git status` limpio en `kernel/`); los A/B
  de arriba fueron reversiones temporales restauradas. Clon completo para
  bisect en `/tmp/opencode/KallistiOS-full` (fuera del árbol).
- Pendiente: confirmar en hardware real con el CDI nuevo. Los guards
  anti-strip-vacío (§3b) y hooks de diagnóstico se quedan: correctos con
  independencia de esta causa.
- Limpieza opcional futura: quitar la instrumentación DIAG (hooks TA-error,
  knob strip, validador) una vez confirmado en HW; el validador POT y los
  guards permanentes pueden quedarse sin coste.
