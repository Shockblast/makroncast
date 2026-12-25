# PLAN: verificación e implementación de mejoras de partículas desde los ports

Fecha: 2026-12-23.
Estado: **implementado en código (2026-12-24), pendiente validación HW/Flycast**;
defaults seguros conservan el comportamiento actual (ver §0 bis).
Investigación de origen: `IA/investigacion-particulas-ports-2026-12-23.md`
(revisión de `quake2-ps2`, `quakespasm-dc`, `nuquake_enhanced`, `q2dos`).
Relacionado: `IA/investigacion-optimizaciones-render-transferencia-2026-12-21.md`
§3.1 (partículas) y §8 (revisión de ports).

## 0 bis. Estado de implementación (2026-12-24)

Implementado en el árbol:

- **Fase 0 — menú dev**: controles nuevos en `mkdc_dev.menu` bajo
  `[perf_graphics]` sección `particles` (`cl_testparticles`, `r_particle_square`,
  `pvr_particle_fast`, `r_particle_quads`, `r_particle_centered`,
  `r_particle_look`). `./mkdc lint-menu` OK.
- **Fase 1 — PVR fast path**: `pvr_particle_fast` (default **1** desde
  validación HW; `0` = ruta legacy actual; `1` = ejes en clip-space, 1
  FTRV/origen, test near único, 1 invw, emisión directa SQ, flush de header
  perezoso). Implementado en `pvr_particle.c`/`pvr_cvar.c`/`pvr_local.h`.
- **Fase 2 — LUT de color**: `R_UpdateParticlePalette()` reconstruye
  `r_particle_palette[256]` desde `Palette_UpdateGamma()`; PVR y GL (quad y
  point path) leen la LUT. Fórmula idéntica a `R_ParticleColorGamma` previa.
- **Fase 3 — GL/GLdc triángulo**: `r_particle_quads` default **1** (6 verts);
  `0` = 3 verts solo cuando el look es clásico sin centrar (si `centered` o
  `look=soft` se fuerza quad para no recortar la textura).
- **Fase 4A/4B — UV/centrado y look**:
  - `r_particle_centered` default **1** (validado en HW). En `1`: textura
    clásica centrada (patrón 8×8 desplazado +3 texeles) y quad re-centrado en
    `p->origin` (semiejes `up/right * 0.5`), en GL y PVR (legacy y fast).
  - `r_particle_look` default **0** (clásica 16×16). En `1` (y
    `r_particle_square 0`): textura redonda suave 32×32 con caída
    `(1-(d/R)²)²`, `R=0.5714` para conservar la cobertura clásica; UV 0..1.
  - Rebuild en caliente al cambiar `square`/`centered`/`look` en GL y PVR.
- **Fase 5 — cliente**: `r_numparticles`/`r_particles` externos en
  `client.h`, `V_AddParticle` `static inline` sin `V_EnsureParticleBuffer()`
  por partícula (el buffer ya se crea en `V_Init`, `cl_view.c:700`).

Verificación local hecha:

- `./mkdc lint`: OK; `./mkdc lint-menu`: OK.
- `gcc` compile de TUs PC afectadas (`r_particle`, `r_cvar`, `r_palette`,
  `gl_main`, `cl_view`, `cl_particles`): OK.
- `./mkdc dc` y `./mkdc dc --release`: PVR debug y release compilan y enlazan
  OK (incluido `pvr_particle.c`).
- `./mkdc dc --rend gldc` no compila en el contenedor KOSAIO actual por falta
  de cabeceras `GL/gl.h` (problema de entorno, no del cambio); GL verificado
  por compilación PC de `gl_main.c`.

Pendiente (usuario, HW/Flycast):

- **Estrés temporal reforzado**: `cl_testparticles_count` (0..8192, default
  4096; opciones 2048/4096/8192 en menú) + `V_TestParticles` ahora reparte
  una rejilla 16×16 por capa de profundidad cubriendo pantalla (antes era un
  cilindro fino que apenas se notaba); `r_particle_size` también está en el
  menú (10..200). Por encima de `MAX_PARTICLES` usa un pool dev perezoso
  (`r_testparticles`, 160 KiB con 8192; no se asigna si no se usa) y se
  puede activar con `cl_particles 0` (el stress lo ignora). Aviso PVR: 8192
  quads × 4 verts × 32 B = 1 MiB, llena el vertex buffer TA; para PVR usar
  4096 o `bench_simple`, para GL/PC 8192 sin problema.
- Capturar baseline y A/B por escenario S1/S2/S3 (`R_DrawParticles`,
  `PVR_RegMs`, `PVR_RndMs`, `PVR_WaitReady`, `PVR_VtxBuf`, `pvr_err`).
- Probar `pvr_particle_fast 0/1`; **validado en HW: default cambiado a 1**.
- Aprobar o no `r_particle_quads 0` y `r_particle_look 1` (visual;
  `r_particle_centered` validado y default 1; `r_particle_look` sigue 0).
- `./mkdc sync --only cfg` / `cdi --update-bin` para desplegar el menú dev.

## Revalidación 2026-12-24 (árbol en `19b51a87`)

- **Partículas sin cambios**: `pvr_particle.c`, `r_particle.c`, `gl_main.c`,
  `cl_particles.c`, `pvr_clip.c`, `pvr_context.c` y el timer
  `R_DrawParticles` (`metrics.c:99`) no se tocaron desde que se escribió el
  plan. Las referencias de línea del plan siguen válidas salvo las anotadas
  abajo.
- **Commits nuevos revisados**: VMU async/icons (`19b51a87`), pausa de música
  en I/O VMU/vid/snd (`85c51bfc`), MCBSP v3 (`7d42faf2`), hunk/packed PVR/
  allocator (`1f71e0ff`), caché dir SD (`e485403f`), agua PVR (`d0a2e4d2`) y
  métricas PVR (`5803d451`). Ninguno toca el path de partículas ni sus cvars.
  El cambio de `AGENTS.md` (VMU async/iconos) no afecta al plan.
- **`V_Init` ya llama `V_EnsureParticleBuffer()`** (`cl_view.c:700`): Fase 5
  no necesita añadir ni mover la creación del buffer; basta quitar la llamada
  redundante de `V_AddParticle` y hacerlo inline. `V_TestParticles` ya es
  seguro tras `V_Init`.
- **Métricas nuevas** de `5803d451`: `PVR_WaitReady` (timer de espera
  TA/ISP), `PVR_RndMs`, `PVR_VtxBufMax`, `PVR_ErrISP`/`PVR_ErrTotal`,
  `PVR_FrameMs`; los gauges `PVR_*` ahora salen en los modos RENDER de
  `cl_metrics_profiling`. Incluirlos en el baseline (§0.2).
- **Líneas actuales verificadas**: `r_shared.h:244-245` sigue siendo
  `R_PARTICLE_UV0/UV1` pese al crecimiento de `r_shared.h` en `1f71e0ff`;
  `r_palette.c:178`, `gl_main.c:507-617,1873-1894`, `cl_particles.c:191-261`,
  `metrics.c:99`, `pvr_particle.c:37-63,82-126`, `pvr_main.c:308-319`,
  `pvr_context.c:234-266`, `pvr_clip.c:207-249` siguen válidos.
  Corregidas: `V_TestParticles` en `cl_view.c:184-208` (antes `190-207`) y el
  print `ent/lt/part` en `cl_view.c:666` (antes `716`).
- **Working tree actual**: `stuff/q2stuff/configs/mkq2.cfg` modificado (añade
  `r_subdivide_size 128`), `vmu001.vmd` sin trackear, movimientos/borrados en
  `IA/` y análisis nuevos. `pvr_warp.c` ya está commiteado (`d0a2e4d2`), ya no
  es cambio ajeno. No commitear nada de eso; usar el mismo `mkq2.cfg` en
  baseline y post-cambio (o anotar `r_subdivide_size` como parte del entorno).
- **Menús**: `mkdc_dev.menu` no cambió (el commit VMU tocó `mkdc.menu`); los
  puntos de anclaje de §0.1 siguen vigentes. Durante las capturas de tiempos,
  evitar guardados/escaneos VMU (worker async de `fs_vmu`) y dejar
  `metrics_dump_save` para después de capturar.

## 0. Resumen ejecutivo

Primero se mide y se deja infraestructura de verificación; después se
implementa **un cambio por commit**, cada uno con A/B en runtime desde el menú
de desarrollo (el usuario no puede teclear en el emulador) y fallback al
camino actual mientras dure la validación.

Orden propuesto:

1. **Fase 0 — Verificación previa**: añadir accesos de estrés de partículas
   al menú dev (existen `cl_testparticles`, `r_particle_square`, `bench_effects`
   y `metrics_dump`), capturar baseline PVR y GLdc (tiempos y referencias
   visuales) antes de tocar el renderer.
2. **Fase 1 — PVR (P1)**: fast path de partículas con ejes `up`/`right`
   pretransformados en clip-space (1 FTRV por partícula en vez de 4, 1 test de
   near por partícula, 1 `invw`, emisión directa al SQ, flush de header una vez).
   Cvar `pvr_particle_fast` (0=ruta actual, 1=nueva) para A/B sin rebuild;
   solo se activa por defecto tras pasar datos HW y revisión visual.
3. **Fase 2 — LUT de color de partículas (compartida GL/PVR)**: tabla de 256
   entradas con la paleta gamma-corregida, reconstruida cuando cambia la paleta
   (`Palette_UpdateGamma`); sustituye `pal_base` + 3 `pal_gammatable` por
   partícula. Verificación de igualdad exacta de color contra el camino viejo.
4. **Fase 3 — GL/GLdc (P2)**: camino de 1 triángulo (3 vértices) por partícula
   detrás de cvar `r_particle_quads` (default 1 = quads actuales de 6 vértices);
   solo pasa a default tras validar look/cobertura en DC/PC. No se toca el fork
   de GLdc ni `GL_DIRECT_BUFFER_KOS` en este plan.
5. **Fase 4 — UV/centrado y look de textura (opcional)**: revisión del
   contrato UV actual (hoy el dot no está centrado en el quad: ocupa ~57% del
   lado y está desplazado hacia la esquina de origen) en una subfase **4A**
   con `r_particle_centered` (default 0 = exactamente el look actual) y, ya
   aparte, **4B** textura redonda suave 32×32 (generador PS2) con
   `r_particle_look` (default 0 = clásica). Ambas con calibración de
   UV/tamaño y aprobación visual; centrar UV no añade coste por partícula si
   no cambia el área del quad.
6. **Fase 5 — Cliente (P2)**: `V_AddParticle` inline en `client.h` (patrón PS2)
   y creación/obtención del buffer de partículas fuera del hot path; sin cambio
   funcional ni de counts.
7. **Fase 6 — Cierre**: builds debug+release, `lint`, `lint-menu`, A/B final,
   decisión de defaults, limpieza de instrumentación temporal.

Criterio transversal: **ningún cambio puede empeorar el tiempo base ni
cambiar píxeles/efectos sin aprobación explícita**. Si una fase no demuestra
ganancia o introduce diferencia visual inaceptable, se queda en fallback
(default actual) o se revierte.

---

## 1. Alcance y restricciones

### 1.1 Dentro de alcance

- `src/backends/video/pvr/pvr_particle.c` (+ `pvr_local.h` si hace falta un
  helper de emisión, `pvr_cvar.c` para el cvar de A/B).
- `src/backends/video/refresh/r_particle.c` / `r_shared.h` / `r_palette.c`
  (LUT de color y textura opcional).
- `src/backends/video/gl/gl_main.c` / `gl_cvar.c` (camino triángulo GL/GLdc).
- `src/client/cl_view.c` / `src/client/header/client.h` (`V_AddParticle`).
- `stuff/q2stuff/configs/mkdc_dev.menu` (toggles de verificación; es
  versión de fuente, se instala con `sync --only cfg` / `cdi --update-bin`).
- Copias en `IA/` de este plan y de la investigación.

### 1.2 Fuera de alcance (explícito)

- **No** portar `GL_EXT_dreamcast_direct_buffer` (`libgl_neo` de nuquake): no
  existe en `reference/GLdc`; requiere parchear GLdc/KOS y merece su propio
  plan si interesa GLdc a fondo.
- **No** tocar `PVR_ClipAndSubmitQuad` para sprites/flares/sky/beam en este
  plan (ya está anotado como P2 aparte en la investigación general; aquí se
  usan partículas como primer caso y no se cambia el clipper compartido salvo
  helper nuevo si se decide).
- **No** cambiar simulación, número/efectos de partículas, `MAX_PARTICLES`,
  protocolo, assets, cook ni formato de guardados.
- **No** tocar `q2dos` (no aporta código portable a GPU; ver investigación §4).
- **No** cambiar `r_particle_square` ni el look por defecto sin acuerdo
  visual; las texturas nuevas nacen detrás de cvar.

### 1.3 Restricciones de entorno y reglas del repo

- No hay toolchain DC en el contenedor: la compilación DC, ejecución HW y
  Flycast las hace el usuario (`./mkdc dc`, `./mkdc cdi --update-bin`).
- Verificación local: `gcc -fsyntax-only` en TUs compilables en PC (según
  disponible), revisión manual de TUs DC-only, `./mkdc lint` (si se tocan
  macros vectoriales/FPs) y `./mkdc lint-menu` al editar el menú.
- SH-4: math **float-only** en rutas de render (nada de `double`, `M_PI`,
  `cos/sin`; usar `f`, `shz_*`); sin bloques anónimos `{}` para declarar
  locales; `long` es 32 bits en SH-4; no usar `DotProduct`/`Vector*` sobre
  `short[]`/`int[]`.
- TA/PVR: cada strip termina en EOL; nunca emitir header si no se emite al
  menos un vértice; respetar el orden OP→TR→PT; flush perezoso tras decidir
  que la partícula es visible; sincronizar `pvr_dr_addr` alrededor de
  `PVR_FlushState()`/cambios de puntero.
- El árbol de trabajo tiene cambios ajenos en curso (p. ej.
  `src/backends/video/pvr/pvr_warp.c` y movimientos/archivos en `IA/`):
  escenificar **solo** los archivos de cada commit.
- Menús y configs se editan en `stuff/q2stuff/configs/` y se despliegan con
  `./mkdc sync --only cfg` o `./mkdc cdi --update-bin`; nunca editar el espejo
  a mano.

---

## 2. Fase 0 — Verificación previa (sin cambiar el render)

Objetivo: poder reproducir y medir el estado actual desde el mando del
usuario, antes de implementar nada.

### 0.1 Hooks de verificación en menú dev

Archivo: `stuff/q2stuff/configs/mkdc_dev.menu`. Añadir una sección/sección
parcial de partículas (por ejemplo bajo `[perf_graphics]` o submenú
`[perf_particles]` alcanzable desde `[perf_graphics]`/`[effects]`):

```menu
separator "particles"
toggle "draw particles"           $cl_particles
toggle "particles stress (2048)"  $cl_testparticles
toggle "square particles"         $r_particle_square
| Fases 1-4 añaden aquí sus cvars de A/B:
toggle "pvr particle fast path"   $pvr_particle_fast
toggle "gl particle quads"        $r_particle_quads
toggle "center particle UV"       $r_particle_centered
values "particle look"            $r_particle_look "0-classic" "1-soft"
```

Notas:
- `cl_particles` y `r_particle_square` ya existen; `cl_testparticles` existe
  como cvar no archivado (`cl_cvar.c:194`) y en `V_TestParticles()` pone
  `r_numparticles = MAX_PARTICLES` (2048) con `alpha = cl_testparticles`
  (`cl_view.c:184-208`). Un toggle escribe 0/1 → 0 apaga, 1 alpha opaco.
- Los toggles de fases posteriores se añaden en el commit de cada fase, no
  todos de golpe, para no anunciar cvars que aún no existen.
- Validar sintaxis con `./mkdc lint-menu` y desplegar con
  `./mkdc sync --only cfg` (o `cdi --update-bin` si se prueba en CDI).

### 0.2 Condiciones de captura (baseline)

Fijar y anotar para todas las medidas:

- Renderer: PVR (`./mkdc dc --rend pvr` / binario PVR) y luego GLdc
  (`--rend gldc`).
- Modo: debug con métricas (`MODE=debug`, build normal de `./mkdc dc`, que
  incluye `METRICS_OBJS_` y `cl_metrics_*`); release solo para FPS confirmado
  al final. `r_vsync` y resolución (640×480) constantes; no tomar dumps desde
  el menú (leer `R_DrawParticles` con `cl_metrics_profiling` activo en juego).
- Escenarios:
  - **S1 — `bench_effects`**: `map bench_effects` desde menú dev (ya existe
    "fx & particles"). Escena de efectos real; anotar vista inicial.
  - **S2 — estrés sintético**: `map base1` (o `bench_simple`), vista fija
    mirando al horizonte, activar `particles stress (2048)`; todas las
    partículas delante y con `alpha=1` (mide el peor caso de render, no de
    creación de efectos).
  - **S3 — combate/explosiones real** (opcional pero recomendado): una demo o
    `base1` con lanzacohetes/`give all` y disparos a pared para partículas
    mixtas (alpha variable, humo, chispas, agua).
- Métricas a guardar por escenario:
  - `R_DrawParticles` (timer existente en `metrics.c:99`, activo en PVR y GL).
  - PVR: `PVR_RegMs`, `PVR_RndMs`, `PVR_WaitReady` (espera TA/ISP),
    `PVR_VtxBuf`/`PVR_VtxBufMax`, `PVR_ErrISP`/`PVR_ErrTotal`, `PVR_FrameMs`
    y frame total/`FrzDC` (los gauges `PVR_*` salen en
    `cl_metrics_profiling` modos RENDER desde `5803d451`). En GL: tiempo
    total/frame y, si no hay timer de vértices, al menos `R_DrawParticles`.
  - `cl_metrics_profiling` activo durante la captura; `metrics_dump` a
    consola/serial y `metrics_dump_save` a SD para archivo (`MKMETR*.TXT`),
    este último **después** de capturar y sin actividad VMU concurrente.
  - Capturas de pantalla del mismo viewpoint en S1/S2/S3 (para diff visual
    antes/después); anotar qué se ve (alpha, tamaño, orden con agua).
- Repetición: al menos 3 capturas por escenario/modo y quedarse con mediana;
  evitar capturas con `cl_metrics_profiling` si tapa el frame (en release
  interesa FPS, pero la métrica principal es el timer `R_DrawParticles` y
  `pvr_reg`).

### 0.3 Gate de salida de Fase 0

- [ ] Toggles de menú operativos desde mando (sin teclado) y visibles en
      `mkdc_dev.menu`.
- [ ] Baseline PVR y GLdc de S1/S2/S3 registrado (valores en una tabla en
      este plan o `logs/`), con capturas de referencia guardadas.
- [ ] Confirmado que `R_DrawParticles` aparece y tiene valor estable con
      `cl_testparticles 1` (el dump histórico de `base1` no tenía partículas).
- [ ] Confirmado que `cl_testparticles` no interfiere con la simulación y que
      se puede apagar/encender en caliente.
- [ ] **Auditoría UV/centrado registrada en el baseline**: anotar con
      `cl_testparticles 1` a tamaño grande/cerca y a distancia normal cómo se
      ve el dot actual (textura 16×16 con soporte en cuadrante 1..8, UV
      0.0625..0.9375 → ~57% del lado del quad, centro a ~28.6% desde la
      esquina de origen), en PVR y GLdc, con capturas y una referencia de
      `R_DrawParticles`. Esto fija la vara para juzgar Fase 4A/4B sin tocar
      aún el renderer.

---

## 3. Fase 1 — PVR: fast path de partículas con ejes en clip-space

### 3.1 Objetivo técnico

Sustituir en `PVR_DrawParticles` (`pvr_particle.c:82-126`):

- 4 `shz_xmtrx_transform_vec4` por partícula → **1** (centro) + 2 transformadas
  de dirección **una vez por pase** (`M*(vup,0)`, `M*(vright,0)`).
- 4 `PVR_EMITV_INVW` por partícula (vía 4 `SubmitVertDR`) → **1**.
- 4 tests de visibilidad + copia de 4 `clipvert_t` + llamada a
  `PVR_ClipAndSubmitQuad` → **1 test** (`w >= z + epsilon` con `z/w` compartidos)
  + emisión directa de 4 vértices en strip.
- `PVR_FlushState()`/`PVR_HeaderDimsOK` por partícula → **flush perezoso una
  vez** antes de la primera partícula visible.

Base: factorización y `z/w` compartidos de `quake2-ps2`
(`render_system.cpp:1262-1266`, `particles.vusl`); ver investigación §1.

### 3.2 Implementación propuesta

1. En `pvr_cvar.c` registrar `pvr_particle_fast` (int, default `0` en el
   primer commit; `CVAR_ARCHIVE` o no según estilo de cvars experimentales de
   `pvr_cvar.c`). `0` = ruta actual intacta, `1` = nueva.
2. En `pvr_particle.c`:
   - Tras `PVR_RestoreWorldMatrix()` y con el bind/estado ya hechos, si
     `pvr_particle_fast->value`:
     ```c
     shz_vec4_t clip_up = shz_xmtrx_transform_vec4(
         shz_vec4_init(vup[0], vup[1], vup[2], 0.0f));
     shz_vec4_t clip_rg = shz_xmtrx_transform_vec4(
         shz_vec4_init(vright[0], vright[1], vright[2], 0.0f));
     clip_up.z = clip_up.w = 0.0f;   /* ortogonales a vpn: mismas z/w que el centro */
     clip_rg.z = clip_rg.w = 0.0f;
     ```
   - Constante base `r_particle_size->value * R_PARTICLE_SIZE_K`; usar
     `R_GetParticleScale(p)` (misma función que `R_ParticleScaleFactor`) para
     conservar exactamente el tamaño y la rama `scale<20`.
   - Por partícula: transformar solo `p->origin` (w=1); si
     `!(c.w >= c.z + PVR_NEAR_CLIP_EPSILON)` → `continue` (las 4 esquinas
     comparten z/w; no hay caso parcial).
   - Primer visible: `PVR_FlushState()` + cargar `dr = pvr_dr_addr`; marcar
     `sent_header = true`. Al salir, si `sent_header`, `pvr_dr_addr = dr`.
   - Color: mantener `R_ParticleColorGamma` + `PVR_PackARGB` por ahora (la LUT
     es Fase 2, no mezclar).
   - Construir las 4 esquinas en clip-space:
     `c0=c`; `c1=c+clip_up*f`; `c2=c+(clip_up+clip_rg)*f`; `c3=c+clip_rg*f`.
     Emitir en el orden exacto de `PVR_ClipAndSubmitQuad`:
     `A(origin), B(up), D(right), C(up+right)` = `v[0],v[1],v[3],v[2]`, con
     UVs `(UV0,UV0),(UV1,UV0),(UV0,UV1),(UV1,UV1)` y el mismo `argb` en los 4.
   - `invw` una vez con `PVR_EMITV_INVW(c.w, invw)`; escribir los 4 vértices
     con `pvr_vertex_t`/`pvr_dr_commit` (patrón `SubmitVertDR` +
     `pvr_alias.c` directo), último con `PVR_CMD_VERTEX_EOL`.
   - Conservar `Metrics_Begin("R_DrawParticles")`/`Metrics_End()` y la
     tripwire/self-heal de `r_particletexture` (`pvr_particle.c:37-63`).
3. Mantener la ruta vieja completa bajo `else` mientras dure la validación;
   no borrar `PVR_ClipAndSubmitQuad` (lo usan más sitios y es el fallback).

### 3.3 Verificación específica de Fase 1

- **Exactitud matemática (debug opcional)**: bajo `DC_DEBUG` (o cvar debug),
  para las primeras N partículas por frame comparar las 4 esquinas nuevas
  contra las 4 transformadas completas y loguear una vez si
  `max|Δ| > 1e-3` en clip-screen; retirar tras HW. Alternativa si no se quiere
  instrumentar: A/B visual con el toggle en el mismo viewpoint y cerca del
  plano (S3 disparando pegado a pared).
- **Casos borde**: partícula detrás de cámara (no debe emitir header si todas
  detrás); partícula cruzando near (con la propiedad de `z/w` compartidos
  debe ser todo-o-nada y coincidir con la ruta vieja salvo redondeo en el
  límite); `r_particle_square 0/1`; agua delante/encima (orden TR ya lo fija
  `pvr_main.c:308-319`, no cambia); `r_particle_size` modificado; alpha
  variable (S3 humo).
- **TA**: sin `pvr_err` nuevos (`strip/input/ovf`), sin header huérfano en
  frame sin partículas visibles, `pvr_dr_addr` sincronizado (si se rompe, el
  síntoma es geometría corrupta o cuelgue de TA).
- **A/B hardware**: capturar S1/S2/S3 con `pvr_particle_fast 0` y `1` en el
  mismo binario (menu), 3 repeticiones; comparar `R_DrawParticles`,
  `pvr_reg`, frame y capturas.
- **Gate de salida**:
  - [ ] `pvr_particle_fast 1` no produce errores PVR ni diferencias visuales
        apreciables en S1/S2/S3 (incluido near).
  - [ ] `R_DrawParticles` y `pvr_reg` bajan de forma medible en S2 (objetivo
        orientativo: eliminación de 3 FTRV + 3 invw + clipper/flush por
        partícula; no fijar cifra hasta tener baseline; como mínimo no
        empeora y se ve la bajada esperada).
  - [ ] Sin partículas visibles no se emite header (verificar frame con
        `cl_particles 0` / mirando lejos).
- Solo tras pasar el gate: commit aparte que cambia el default de
  `pvr_particle_fast` a `1` (y actualiza este plan con los números). Si falla,
  se queda default 0 y se documenta el motivo.

---

## 4. Fase 2 — LUT de color de partículas (compartida GL/PVR)

### 4.1 Implementación propuesta

- Hoy `R_ParticleColorGamma` (`r_particle.c:107-117`) hace por partícula:
  `R_GetParticleColorRGBA` (load `pal_base[p->color]`, 3 shifts) + 3 loads
  `pal_gammatable[rgb]` + alpha `(byte)(p->alpha * 255)`.
- Crear en `r_particle.c` una tabla `uint32_t r_particle_color_lut[256]` con
  el RGB gamma-corregido (formato empaquetado según convenga a GL/PVR; se
  puede guardar `0x00RRGGBB` y añadir alpha en el sitio de uso) generada con
  la misma fórmula exacta que `R_ParticleColorGamma` (para igualdad
  bit-a-bit) y reconstruida cada vez que cambie la paleta/gamma:
  - Enganchar su reconstrucción a `Palette_UpdateGamma()` (`r_palette.c`), que
    es quien actualiza `pal_gammatable`/`pal_current_rgba`; o un contador de
    generación si hay orden de init delicado. Verificar orden
    `Palette_Init` → `R_InitParticleTexture` → primer frame.
- Usar la LUT en `PVR_DrawParticles` (ambas rutas) y en `R_DrawParticles2`
  (GL) sustituyendo la llamada por partícula; mantener `out[3]=alpha` o
  adaptar `PVR_PackARGB` directamente desde `lut[color]` + alpha.
- Opcional: cvar debug `r_particle_lut` (default 1) para A/B exacto; si no se
  añade, A/B por commit y test de igualdad en debug comparando los 256 valores
  de la tabla contra el cálculo viejo al inicializar.

### 4.2 Verificación

- Test de igualdad en debug (init): para 256 índices comparar RGB de LUT
  contra `R_ParticleColorGamma` viejo; fallo = `Com_Error`/aviso.
- Con `vid_gamma` y `r_intensity` (si aplica a partículas; verificar si
  `Palette_UpdateGamma` cambia `pal_gammatable`) y `r_overbrightbits` cambiar
  y reconstruir la LUT; capturas en S2 con partícula de color saturado y
  alpha variable (S3 humo) para detectar LUT obsoleta.
- Medir `R_DrawParticles` GL y PVR antes/después en S2; ganancia esperada
  moderada (3 loads/partícula); si no se distingue del ruido, se queda igual
  (es barato y limpio) pero no se prioriza más.

---

## 5. Fase 3 — GL/GLdc: camino de 3 vértices por partícula

### 5.1 Implementación propuesta

- Registrar cvar `r_particle_quads` (int, default `1` = comportamiento actual
  6 vértices/quads; `0` = 1 triángulo de 3 vértices), en `gl_cvar.c` o
  `r_cvar.c` según dónde encajen los cvars `r_particle_*` (hoy en `r_cvar.c`).
- En `R_DrawParticles2` (`gl_main.c:507-617`):
  - Si `r_particle_quads != 0`: ruta actual (6 vértices).
  - Si `r_particle_quads == 0`: emitir 3 vértices por partícula, sin la
    segunda mitad (`origin`, `origin+up`, `origin+right` con UVs de
    yquake2 GL1: `(0.0625,0.0625)`, `(1.0625,0.0625)`, `(0.0625,1.0625)`;
    revisar si con `CLAMP_TO_EDGE` y nuestra textura 16×16 el mapeo/cobertura
    coincide con el quad actual; si no, recalibrar UV o tamaño antes de
    dar por bueno el modo).
  - `R_ParticleScratch` sobredimensiona para 6; con 3 basta 3N de vértices y
    colores; mantener la misma scratch para no complicar (o recortar si se
    quiere, sin cambio funcional).
  - Conservar `glDepthMask(GL_FALSE)`/`GL_TRUE`, `GL_MODULATE`, clamp y
    color gamma (Fase 2 aplica a ambos caminos).
- `R_DrawParticles2` GL punto (`r_particle_method 0 && pointparameters`) no se
  toca.

### 5.2 Verificación

- GL/PC: capturas A/B con `r_particle_quads 1/0` en S1/S2/S3; comprobar
  cobertura/tamaño/alpha/orden; `r_particle_square 0/1`.
- GLdc (usuario): `--rend gldc`, S2 (`cl_testparticles 1`) y S3; anotar FPS y
  `R_DrawParticles`, errores GL en serial; A/B en caliente con el toggle de
  menú. Recordar que `glDrawElements` de GLdc no cachea vértices: no probar
  index buffers como sustituto.
- Gate: si el modo triángulo no es visualmente equivalente al quad (más allá
  de la mitad transparente del triángulo), se queda default `r_particle_quads 1`
  y el modo 0 queda como opción/perf para DC; solo se cambia default si el
  usuario aprueba el look en HW/Flycast.

---

## 6. Fase 4 — UV/centrado y textura de partícula (revisada)

### 6.0 Estado actual verificado del UV (`r_particle.c`, `r_shared.h`)

- `r_dottexture[16][16]` y `r_squaretexture[16][16]` tienen el contenido en
  **filas/columnas 1..8** (cuadrante superior izquierdo, 8×8 texels; alpha
  85/170/255 en el dot y 255/0 en el cuadrado); filas/columnas 0 y 9..15 son
  alpha 0.
- `R_ParticleTextureData` (`r_particle.c:72-88`) transpone `src[x][y]` a
  `out[y][x][3]`; el soporte no nulo sigue siendo un bloque 8×8 dentro de la
  textura 16×16.
- `R_PARTICLE_UV0 = 0.0625` (1/16) y `R_PARTICLE_UV1 = 0.9375` (15/16)
  (`r_shared.h:244-245`): el quad muestrea 14×14 texels; el bloque 8×8 ocupa
  **8/14 ≈ 57.1 %** del lado del quad y está **anclado en la esquina
  `(UV0,UV0)`**, no centrado: su centro cae a ≈28.6 % del lado del quad desde
  esa esquina (el centro del quad sería 50 %). El ~43 % restante del quad es
  alpha 0.
- GL (`gl_main.c:555-598`) y PVR (`pvr_particle.c:86-124`) comparten el mismo
  contrato: `quad[0]=origin`, `quad[1]=origin+up`, `quad[2]=origin+up+right`,
  `quad[3]=origin+right`, con `(UV0,UV0)` en `origin`. Por tanto el **centro
  visible del dot no es `p->origin`**: está en
  `origin + ~0.286*(up+right)` (con `up/right` ya escalados por `f`).
- Conclusión: **hoy no está centrado ni en el quad ni respecto a
  `p->origin`**. El usuario considera que el look actual ya es bueno, así que
  cualquier centrado nace como opción con **default 0 = comportamiento
  actual**, y se valida A/B antes de plantear cambiar default.

### 6.1 Fase 4A — Auditoría y centrado UV opcional (primero, sin textura nueva)

Cvar `r_particle_centered` (default `0`; `1` = variante centrada). Objetivo:
poder comparar centrado sí/no sin mezclarlo aún con la textura redonda.

- **Implementación recomendada (coste por partícula ≈ 0)**: generar una
  textura 16×16 con el mismo patrón pero **centrada** (mover/redibujar el dot
  en el centro de la textura, conservando el tamaño relativo de cobertura
  ~57 % del lado o el que se elija tras medir) y usar UVs simétricas (0..1 con
  clamp, o 1/16..15/16 centradas). Evitar UVs negativas o >1 por dudas de
  clamp/bilinear en PVR/GLdc.
- **Alternativa de prueba barata**: mantener la textura actual y desplazar
  constantes UV/anchor. Si se quiere que el centro del dot caiga en
  `p->origin`, usar semiejes `up*0.5`/`right*0.5` (quad de
  `origin - up/2 - right/2` a `origin + up/2 + right/2`) o precomputar el
  offset una vez por pase; mismos 4 vértices y mismo strip.
- **Rendimiento**:
  - Recalcular UVs no cuesta: son constantes de compilación o 4 texcoords
    fijas por vértice; mismos vértices (4 strip / 3 triángulo), misma
    textura, mismo número de draws.
  - Si se centra **sin cambiar el tamaño del quad ni la cobertura**, el
    área rasterizada es idéntica → **coste 0 esperado** (confirmar en S2 con
    `R_DrawParticles`/raster PVR).
  - Si además se recorta el quad al área visible (lado × ~0.57), el área de
    píxeles procesados baja a ~(0.57)² ≈ 33 % del quad actual → **menos
    fillrate** (beneficio en PVR/GLdc, sobre todo con muchas partículas o
    overdraw).
  - Si se agranda el dot para ocupar más del quad, el fillrate sube;
    medirlo antes de elegir.
- **Verificación 4A**:
  - Capturas A/B `r_particle_centered 0/1` en S1/S2/S3, cerca (tamaño
    grande, para ver el offset) y a distancia normal; con `r_particle_square`
    0/1.
  - Revisar alineación con el origen del efecto (impacto de bala, chispas,
    explosión, sangre, fuego en suelo): el centrado desplaza la partícula
    ~0.214·f por eje respecto a la posición actual; confirmar que no se nota
    un salto raro en efectos existentes o que mejora la alineación al punto
    de impacto.
  - Medir `R_DrawParticles` y raster/frame en S2 en PVR y GLdc; no debe
    empeorar; si se recorta el quad, anotar la mejora.
  - Gate: default sigue `0` hasta que el usuario apruebe el centrado en
    HW/Flycast; si no convence, se queda como opción dev.

### 6.2 Fase 4B — Textura redonda suave 32×32 (después de 4A, opcional)

Cvar `r_particle_look` (default `0` = textura clásica actual; `1` = redonda
suave). Independiente de `r_particle_centered` salvo que comparta el helper de
UV/posición centrada.

- Generar 32×32 RGBA (RGB=255, A=`(1-(dx²+dy²))²*255`, generador PS2
  `texture.cpp:342-361`) detrás de `r_particle_look 1`. Prioridad de look:
  si `r_particle_square != 0` se mantiene el cuadrado clásico; redonda suave
  solo cuando `look=1` y `square=0`. Reconstrucción en caliente al cambiar
  cvars (igual que hoy `r_particle_square` en GL `gl_main.c:1873-1894` y PVR
  `pvr_particle.c:37-43`).
- UVs: 0..1 con clamp para textura llena, o reutilizar la textura centrada de
  4A si se aprobó; definir una única fuente de verdad (`R_PARTICLE_UV0/1` o
  helper) para GL/PVR. Calibrar el factor de tamaño (`R_PARTICLE_SIZE_K` o
  factor de look) para que la cobertura aparente coincida con la clásica
  (referencias PS2 1.5× y QuakeSpasm 1.27× son puntos de partida, no una
  regla).
- Coste: 32×32 ARGB4444 = 2 KB de VRAM (512 B la clásica), 4× huella de
  cache de textura pero los mismos taps bilineales; esperado despreciable,
  medir `R_DrawParticles`/raster en S2. Si la textura llena implica cambiar
  el lado del quad, aplicar el mismo análisis de fillrate de 4A (recortar
  padding transparente tiende a bajar raster; agrandar dot lo sube).
- Verificación 4B: A/B `r_particle_look 0/1` en PVR y GL/GLdc, S1/S2/S3,
  revisar bordes (clamp, sin bleeds), alpha, agua, partículas lejanas y
  tamaño; aprobación visual del usuario antes de cualquier cambio de default
  (default queda 0). Si el usuario prefiere el look actual, se queda como
  opción dev o se retira.

---

## 7. Fase 5 — Cliente: `V_AddParticle` inline y buffer fuera del hot path

### 7.1 Implementación propuesta

- Hoy `V_AddParticle` (`cl_view.c:94-110`) es función externa y llama
  `V_EnsureParticleBuffer()` en cada partícula; `CL_AddParticles`
  (`cl_particles.c:191-261`) la llama una vez por partícula viva.
  **Revalidado 2026-12-24**: `V_Init` ya llama `V_EnsureParticleBuffer()`
  (`cl_view.c:700`), así que el buffer ya existe antes de cualquier uso;
  `V_TestParticles` (`cl_view.c:184-208`) es seguro tras `V_Init`.
- Exponer `r_numparticles` y el puntero/array en `client.h` y mover el cuerpo
  a `static inline void V_AddParticle(...)` (patrón PS2 `client.h:506-524`),
  quitando la llamada redundante a `V_EnsureParticleBuffer()` del hot path
  (dejar solo la de `V_Init`; no hace falta mover la creación del buffer).
- Sin cambios de comportamiento: mismo orden de inserción, mismo cap
  `MAX_PARTICLES`, mismos campos.

### 7.2 Verificación

- Compilar y correr en PC/GL y DC: S2 (`cl_testparticles`) y S3; confirmar que
  `r_numparticles`/`r_speeds` (o `cl_stats` si imprime `part:%i`, ver
  `cl_view.c:666`) da el mismo conteo y que no hay crash ni partículas
  perdidas.
- Medir si hay timer de cliente: añadir temporalmente (o permanentemente
  debug) `Metrics_Begin("CL_AddParticles")` alrededor de `CL_AddParticles` o
  medir con el resto del frame; ganancia esperada pequeña pero positiva en
  escenas con miles de partículas; gate: no empeorar, sin diferencias.
- Opcional: comprobar en S2 con `cl_testparticles 1` que `r_numparticles`
  llega a 2048 y que `V_AddParticle` no es visible en el perfil como pico.

---

## 8. Fase 6 — Integración, commits y cierre

### 8.1 Secuencia de commits recomendada

1. `docs: investigación de partículas en ports` (ya existe
   `IA/investigacion-particulas-ports-2026-12-23.md`; añadir este plan).
2. `ui: dev menu particle test hooks` (`mkdc_dev.menu`: stress toggle y
   toggles de A/B de fases ya implementadas; `./mkdc lint-menu`).
3. `pvr: particle fast path behind pvr_particle_fast` (Fase 1, default 0;
   ruta vieja intacta).
4. `pvr: enable particle fast path by default` (solo tras gate HW; incluir
   números del A/B en el mensaje/plan).
5. `refresh: particle color gamma LUT` (Fase 2; GL/PVR).
6. `gl: particle triangle path behind r_particle_quads` (Fase 3, default 1
   quads).
7. `refresh: optional centered particle UVs` (Fase 4A, default 0 = actual;
   solo si el usuario aprueba se plantea default o recorte de quad).
8. `refresh: optional soft round particle texture` (Fase 4B, default 0
   clásica; solo si el usuario quiere el look; aislado de 4A).
9. `client: inline V_AddParticle` (Fase 5).
10. `docs: resultados de verificación de partículas` (actualizar este plan con
    tablas A/B y decisiones de defaults; opcional mover a `IA/archivado/` si
    se cierra).

Cada commit debe ser autocontenido, compilar por separado y no mezclar
cambios de fases distintas ni archivos ajenos del working tree.

### 8.2 Gates de verificación por build

Antes de pedir prueba HW de cada fase:

- [ ] `./mkdc lint` (si se tocaron archivos con macros vectoriales/FPs; en
      cualquier caso antes de cerrar una fase de render).
- [ ] `./mkdc lint-menu` si se editó `mkdc_dev.menu`.
- [ ] `gcc -fsyntax-only` en TU PC-compilables que aplique
      (`refresh/r_particle.c` si compila en PC, `client/cl_view.c`, etc.);
      revisión manual de `pvr_particle.c` y GLdc-only por no haber toolchain
      DC en el contenedor.
- [ ] Árbol de trabajo: `git diff` solo con los archivos de la fase; sin
      cambios en `gamedata/` ni assets.
- [ ] Builds pedidos al usuario:
      `./mkdc dc` (debug con métricas) y `./mkdc dc --release` (rendimiento),
      `./mkdc cdi --update-bin` (instala binarios + menús/cfgs);
      con `--rend gldc` para la fase 3.

### 8.3 Matriz de aceptación final (resumen)

| Fase | Escenarios | Métrica principal | Criterio |
|---|---|---|---|
| 0 | S1/S2/S3 PVR+GLdc | `R_DrawParticles`, `pvr_reg`, capturas | Baseline reproducible y toggles operativos |
| 1 PVR | S1/S2/S3 PVR | `R_DrawParticles`, `PVR_RegMs`, `pvr_err` | Bajada medible en S2, 0 errores TA, sin diff visual (near incluido) |
| 2 LUT | S2/S3 GL+PVR | `R_DrawParticles`, igualdad de color | RGB bit-idéntico vs cálculo viejo; sin regresión de frame |
| 3 GL | S2/S3 GL+GLdc | `R_DrawParticles`/FPS, capturas | 3 vértices no empeora; look aprobado para cambiar default |
| 4A Centrado UV | S1/S2/S3 GL+PVR | capturas A/B, `R_DrawParticles`, raster | `r_particle_centered 0/1`; coste 0 si mismo quad/cobertura; aprobación visual; default 0 |
| 4B Look redondo | S1/S2/S3 GL+PVR | capturas, `R_DrawParticles` | Aprobación visual del usuario; default 0 si no hay acuerdo; medir fill/cache de 32×32 |
| 5 Cliente | S2/S3 GL+PVR | conteo `part:%`, perfil/frame | Mismo conteo, sin crash, sin coste extra |

---

## 9. Riesgos y mitigaciones

| Riesgo | Mitigación |
|---|---|
| Redondeo distinto en esquinas cerca del near | Propiedad `z/w` compartidos (se anulan `z,w` de `clip_up/rg`); test A/B con partículas pegadas a cámara/pared y, si hace falta, chequeo debug de Δ contra ruta vieja |
| Header TA huérfano si todas las partículas están detrás | Flush perezoso solo tras el primer `continue` superado; mantener `sent_header` y la ruta vieja como fallback |
| `pvr_dr_addr` desincronizado tras `PVR_FlushState()` | Recargar `dr = pvr_dr_addr` tras flush y guardarlo al final; patrón ya usado en `pvr_alias.c`/`pvr_surf.c` |
| Cvar nueva en A/B no visible en mando | Añadir toggle en `mkdc_dev.menu` en el mismo commit que registra el cvar; `lint-menu` + `sync --only cfg` |
| LUT obsoleta al cambiar gamma/intensidad/overbright | Reconstruir en `Palette_UpdateGamma`; probar cambio en caliente con capturas |
| Cambio visual del triángulo/textura rechazado por el usuario | Todo detrás de cvar con default al look actual; solo se cambia default tras aprobación |
| UV/anclaje de partícula: hoy el dot está desplazado a la esquina del quad (~57% del lado, centro al ~28.6%) | Auditar en Fase 0; probar centrado en 4A con `r_particle_centered` default 0 y mismas dimensiones/cobertura (coste 0); validar alineación con impactos/explosiones antes de cualquier default |
| No hay toolchain DC en dev | Revisión manual + compilación HW del usuario; `./mkdc lint`; dejar instrumentación de debug para aislar |
| Mezclar cambios ajenos del working tree | `git add` explícito por ruta de cada fase; no commitear `mkq2.cfg` (modificado con `r_subdivide_size 128`), `vmu001.vmd`, ni movimientos/borrados de `IA/` ajenos. `pvr_warp.c` ya está commiteado (`d0a2e4d2`) |

---

## 10. Estado y próximos pasos

- [x] Revalidado contra árbol `19b51a87` (2026-12-24): ver sección de
      revalidación; sin cambios en el camino de partículas.
- [x] Implementadas Fases 0–5 en código con defaults seguros (ver §0 bis).
- [ ] Validación HW/Flycast y decisión de defaults (usuario).
- [x] `r_particle_centered` aprobado -> default 1; `pvr_particle_fast`
      validado -> default 1.
- [x] Partículas de la bala BFG marrones: causa encontrada y corregida.
      `CL_BfgParticles` (`src/client/cl_effects.c`) usaba
      `floorf(0xd0f + dist * 7.0f)`; en C `0xd0f` es el entero hexadecimal
      0xD0F = 3343 (un literal float hex necesita exponente `p`), así que
      `p->color & 0xFF` caía en `0x0F..0x14` (gris claro + rampa marrón
      `(99,75,35)..(71,55,27)` de la paleta) en vez de `0xD0..0xD5` (verde).
      Corregido a `floorf((float)0xd0 + dist * 7.0f)`. Recompilados PVR
      debug y release; `./mkdc lint` OK.
- [ ] Actualizar este plan con tabla de medidas HW y decisiones finales.
