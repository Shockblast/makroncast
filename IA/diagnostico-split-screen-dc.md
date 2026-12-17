# Diagnóstico: pantalla dividida 2–4 jugadores en Dreamcast (Makroncast)

> Evaluación/diagnóstico. No implica cambios de código.
> Fecha: 2026-12-17.
> Referencias principales: `AGENTS.md`, `src/` de Makroncast, árbol de KOS en
> `/home/daniel/Documents/projects/reference/KallistiOS` y notas de investigación
> PVR en `/home/daniel/Documents/projects/reference/SH4DER-PVR`.

## 0. Resumen ejecutivo

| Modo | Viabilidad técnica | Coste principal | RAM actual | Veredicto |
|---|---|---|---|---|
| **2 jugadores** | Alta, con trabajo medio-alto | Refactor cliente local + renderer PVR multi-vista | En `q2dm*` debería caber; en campaña con monstruos (coop) es justo | **Viable** como primer objetivo |
| **3 jugadores** | Media | 3x coste de traversal/TA + recortes de efectos | Igual que 4 jugadores | **Posible con restricciones fuertes** (layout 640×160, efectos reducidos) |
| **4 jugadores** | Media-baja en el estado actual | 4x CPU/TA, layout 2×2 no encaja exacto en tiles de 32 px, recortes + memoria | En `q2dm*` debería caber; en coop/campaña no | **Viable solo como modo recortado** (modelo compartido, `cl_vwep 0`, menos efectos/LOD, mapas DM) |

La conclusión importante: **el problema no es que falten “items o modelos” por
duplicar**. Los items/monstruos del mapa ya se cargan una vez y se comparten entre
todos los clientes; los modelos de jugador distintos son una minoría. Los verdaderos
bloqueadores son:

1. El **cliente de Quake 2 es estrictamente single-client/single-view**.
2. El **renderer PVR actual asume un único `R_RenderFrame` por escena** y listas
   OP→TR→PT abiertas una sola vez.
3. El coste de **SH-4/TA sí se multiplica por vista** aunque el número total de
   píxeles sea el mismo.
4. La **RAM está muy justa en campaña con monstruos** (`power2` ~97 % de Hunk y
   ~99 % de Zone). En **mapas DM (`q2dm*`)** no se precachean modelos de monstruo
   y el presupuesto de Hunk mejora mucho; **Zone sigue necesitando trabajo**.

---

## 1. Corrección/ampliación: mapas DM (`q2dm*`) frente a campaña (`power2`)

El usuario tiene razón en que `power2` es un mapa de campaña, y que para
multijugador deathmatch se usarían mapas como `q2dm1`..`q2dm8`. Además, la campaña
también admite deathmatch.

### 1.1 En deathmatch no se cargan los modelos de monstruo

Los `SP_monster_*` hacen `G_FreeEdict(self)` y retornan **antes** de
`SV_ModelIndex("models/monsters/...")` cuando `deathmatch->value` está activo:

- `src/game/monster/soldier/soldier.c:1644` (y variantes)
- `src/game/monster/berserker/berserker.c:576`
- `src/game/monster/gunner/gunner.c:890`
- `src/game/monster/brain/brain.c:835`, `medic.c:1062`, `float.c:791`, etc.

Por tanto, en deathmatch **no se precachean los modelos de monstruo** (que son los
pesados), ni siquiera si se juega un mapa de campaña en modo DM. En coop sí se
spawnean y sí se cargan.

### 1.2 Mapas `q2dm*` reales en el mirror

Ficheros en `gamedata/quake2/baseq2/maps/`:

| Mapa | `.mcbsp` | `render` (est.) | `collision` (est.) | `lightdata` (est.) | `hunk_est` sin stock weapons | Monstruos en entstring |
|---|---:|---:|---:|---:|---:|---:|
| `q2dm1` | 1.26 MB | 876 KB | 343 KB | 350 KB | 1569 KB | 0 |
| `q2dm2` | 1.14 MB | 904 KB | 201 KB | 317 KB | 1422 KB | 0 |
| `q2dm3` | 1.38 MB | 1046 KB | 285 KB | 378 KB | 1709 KB | 0 |
| `q2dm4` | 3.17 MB | 2250 KB | 817 KB | 693 KB | 3760 KB | 0 |
| `q2dm5` | 1.47 MB | 1030 KB | 379 KB | 371 KB | 1780 KB | 0 |
| `q2dm6` | 2.15 MB | 1632 KB | 446 KB | 817 KB | 2896 KB | 0 |
| `q2dm7` | 1.05 MB | 773 KB | 240 KB | 291 KB | 1304 KB | 0 |
| `q2dm8` | 1.68 MB | 1194 KB | 408 KB | 529 KB | 2131 KB | 0 |

(Estimación estática con `stuff/tools/python/cook/mapbudget.py`: secciones de
render + colisión + lightdata, sin añadir aún los view weapons stock, modelos de
items/objetos code-precache y pools MCMD.)

Para comparar, `power2`: fichero 3.94 MB, `render` 2818 KB, `collision` 901 KB,
`light` 1055 KB → estático 5778 KB, **con 58 entidades `monster_*`** y medido en
HW **10324 KB de Hunk**.

Los `q2dm*` no tienen monstruos. `q2dm4` es el peor en geometría estática
(~3.76 MB), bastante por debajo de `power2` (~5.78 MB) además de no cargar sus
modelos de monstruo.

### 1.3 Cuánto suma realmente el split-screen en `q2dm*`

Los items/objetos del mapa y la geometría se comparten entre todos los jugadores.
Lo nuevo es:

| Concepto | Tamaño medido (`.mcmd2`, mirror DC) | Comentario |
|---|---:|---|
| Modelo `male` completo (tris + `weapon` + `w_*`) | 746.6 KiB | Con `cl_vwep=1` (default, `cl_cvar.c:172`) |
| Modelo `female` completo | 776.5 KiB | |
| Modelo `cyborg` completo | 751.3 KiB | |
| **Los 3 modelos juntos** | **2274.4 KiB** | Peor caso de 3 familias distintas |
| 3 modelos con `cl_vwep=0` (solo tris + `weapon.mcmd2`) | ~690 KiB | Ahorra ~1.6 MB |
| View weapons `v_*` (11 modelos, incluido grapple) | 416.4 KiB | Compartidos por todos; suelen precachearse por mapa (`PrecacheItem`, `g_items.c:1493-1495`) |
| Skins de jugador en VRAM | 18.5 KiB cada `.pvr` | 4 skins ≈ 74 KiB VRAM |
| `svs.client_entities` (Zone) | 84 KiB por cliente | 1→4 clientes: **+252 KiB** (`sv_init.c:609-613`, `entity_state_t` 84 B) |
| `svs.clients[4]` + `game.clients[4]` | decenas de KiB | `client_t` incluye `datagram_buf[1400]` + `frames[16]`; `gclient_t` aparte |
| Estado cliente por jugador | ~decenas de KiB si se comparte `configstrings`/assets | **No** duplicar `client_state_t` entero: solo `configstrings` son ~85 KB |

En **deathmatch (`q2dm*`)**, el Hunk esperado sería mucho más holgado que en
`power2`:

- `q2dm1/q2dm2/q2dm3/q2dm5/q2dm7`: geometría+light ~1.3–1.8 MB + stock view weapons
  (~0.55 MB) + items/objetos (~0.2–0.7 MB) + modelos de jugador. Incluso con 3
  familias de jugador (~1.5–2.27 MB) el total rondaría ~4–5.5 MB de los ~10.7 MB de
  Hunk → varios MB libres.
- `q2dm4` (el más pesado): ~3.76 MB estático + ~0.55 MB stock + items/objetos +
  modelos de jugador → aproximadamente ~6–8 MB; seguiría cabiendo, aunque conviene
  medirlo en hardware.
- Con **modelo de jugador compartido** (4 skins distintas del mismo `male`), el
  coste extra de modelos de jugador es ~0; solo ~74 KiB de VRAM en skins.

**Conclusión sobre RAM en DM**: la afirmación “debería caber holgado” es razonable
para `q2dm*`, especialmente compartiendo modelo de jugador y con `cl_vwep 0` si se
quiere margen. Los modelos de monstruo de `power2` sí eran el grueso del problema.
Pero:

- **Coop/campaña con monstruos** sigue siendo el caso apretado (como `power2`).
- **Zone sigue siendo un problema independiente del mapa**: +252 KiB de
  `client_entities` al pasar de 1 a 4 clientes, más estados por cliente, sobre un
  Zone que ya parte de ~2.1 MB de suelo de menú y ~2.5 MB de cap. Hay que medir con
  `mem_peaks` en `q2dm*` con 4 clientes y probablemente recortar/mover/reutilizar
  buffers del Zone.
- Las cifras `q2dm*` de arriba son **estimación estática**; la cifra real de Hunk
  incluye pools MCMD, items code-precached y el estado runtime. Medir en hardware
  (`mem_peaks`) antes de cerrar el presupuesto.

### 1.4 Nota sobre campaña en deathmatch

En un mapa de campaña jugado en deathmatch:

- Los monstruos no spawnean y sus modelos no se precachean (retorno temprano en
  `SP_monster_*`), así que el ahorro de modelos de monstruo también aplica.
- La **geometría/lightmap del mapa de campaña sí sigue siendo más pesada** que la de
  un `q2dm*` (p. ej. `power2` 5.78 MB estático frente a `q2dm4` 3.76 MB), y hay más
  entidades de mapa (luces, speakers, triggers...).
- En coop de campaña sí están los monstruos y sus modelos → presupuesto de `power2`.

---

## 2. Qué ofrece KOS (árbol de referencia)

### 2.1 Entrada: 4 mandos ya soportados por KOS
- `MAPLE_PORT_COUNT = 4` (`include/dc/maple.h:306`).
- Enumeración por puerto/unidad: `maple_enum_dev(p, u)` (`maple.h:859`), o por tipo
  `maple_enum_type(n, MAPLE_FUNC_CONTROLLER)` (`maple.h:868`).
- KOS ya inicializa el driver de controladores; no hace falta tocar kernel.
- **Pero Makroncast solo lee el primer mando**: `in_maple_dc.c` usa
  `maple_enum_type(0, MAPLE_FUNC_CONTROLLER)` y un único `input_state_t`. Hay que
  añadir estado por jugador y binding/input por jugador.

### 2.2 PVR: no hay viewport/scissor clásico
KOS expone:
- Escena/frame: `pvr_scene_begin()` / `pvr_scene_finish()` / `pvr_wait_ready()`
  (`dc/pvr.h`, `pvr_scene.c`).
- Listas OP/TR/PT con restricción de apertura: una lista cerrada no se reabre en la
  misma escena (`dc/pvr.h`, `pvr_scene.c`).
- **No hay `glViewport` ni `glScissor`**: el PCLIP del ISP es a pantalla completa.
  La única forma hardware de recortar a un sub-rectángulo es el **user clip por
  tiles de 32×32 píxeles**:
  - `pvr_poly_cxt_t.gen.clip_mode` (`dc/pvr/pvr_header.h:49-53`) y bits en cada
    header (`pvr_prim.c:43`).
  - El rectángulo se envía con el comando crudo `PVR_CMD_USERCLIP` + coordenadas en
    tiles (`pvr_header.h:365-370`, `pvr.h:586`).
  - KOS **no tiene API de alto nivel** para fijar el rectángulo; hay que emitirlo
    como comando de 32 bytes, como hace `SH4DER-PVR`.
- Render-to-texture: esta versión de KOS sí tiene
  `pvr_scene_begin_rtt(txr, render_w, render_h, stride_px)` (`dc/pvr.h:933`,
  `pvr_scene.c:151`), solo 16 bits y con limitaciones conocidas (últimos 32 bytes
  retenidos → +2 filas; pitch/stride; además cada pase por la tabla completa de
  tiles cuesta ~3.2 ms de PVR). **No es una solución barata para 4 vistas en el
  mismo frame.**

### 2.3 Evidencia práctica de split-screen en PVR
En la referencia externa `reference/SH4DER-PVR` hay pruebas reales de consola:
- El split en 2 mitades con user clip **funciona** en consola (`PVR-144`,
  `PVR-161`).
- El user clip es **por tiles de 32 px**. En 640×480 hay 20×15 tiles.
- Riesgos medidos/documentados:
  - Errata CORE 18: el cambio de clip puede afectar un polígono antes; recomiendan
    enviar un **polígono dummy antes de cada cambio de clip**.
  - `PVR-206`: con user clip aparecieron **tiles brillantes intermitentes** en
    ~17 % de frames en una escena; con corte por geometría en SH-4 desaparecieron.
    La causa exacta quedó OPEN.
  - La granularidad de tiles obliga a layouts alineados a 32 px.

### 2.4 Consecuencia de los tiles para los layouts
640×480 = **20×15 tiles**:

| Jugadores | Layout natural | Rectángulos en tiles | Nota |
|---|---|---|---|
| 2 | Vertical 320×480 | 10×15 cada uno | **Exacto en tiles**; el mejor candidato |
| 2 | Horizontal 640×240 | 20×7.5 | **No encaja**: habría que hacer 640×224 + 640×256, o bandas de 16 px |
| 3 | 3 bandas 640×160 | 20×5 cada una | Exacto (5×3=15), pero aspecto muy panorámico y HUD apretado |
| 4 | 2×2 320×224 | 10×7 cada uno | Exacto, deja 1 fila de 32 px para separador/HUD |
| 4 | 2×2 320×240 | 10×7.5 | **No exacto**; habría que usar 224/256 asimétrico o clipping por CPU |

Para 4 jugadores, lo limpio con user clip es **320×224 por vista** (o layout 1
grande + 3 pequeños, pero raro para jugar). Si se quiere 320×240 exacto, hay que
implementar **clipping de geometría por CPU** al rectángulo de vista, bastante más
trabajo.

### 2.5 Audio y vídeo
- Vídeo: modo fijo 640×480 RGB565 (`PVR_Backend_Init`, `pvr_backend.c`) y `viddef`
  global 640×480. No hay ventanas múltiples.
- Audio: AICA tiene 64 voces; el backend ya reserva 56 voces estáticas + streams
  (`logs/SDLOG.TXT`). El motor tiene **un solo listener global** (`listener_*`,
  `S_Update` en `sound.c:1645-1665`, llamado una vez desde `CL_Frame` con
  `cl.refdef`). **No se pueden montar 4 mixers/listeners independientes** sin
  rediseñar sonido y quedarse sin voces. Lo razonable es un único mix/listener
  (jugador 1 o posición media), con posible mejora posterior para sonidos propios
  del jugador 2–4.

---

## 3. Qué hay que cambiar en el motor

### 3.1 Servidor y game logic: buena noticia, ya está preparado
- En DC: `MAX_CLIENTS = 4` (`src/backends/cpu/limits_dc.h:9`).
- `SV_InitGame` ya configura:
  - COOP: `maxclients` hasta 4 (`src/server/sv_init.c:590-595`).
  - DM: hasta 8, recortado a `MAX_CLIENTS` (4) (`sv_init.c:579-588`).
- El servidor ya tiene arrays de clientes (`svs.clients`, `client_t`,
  `svs.client_entities`) y `SV_SendClientMessages`; el game tiene lógica coop
  (`coop`, `SelectCoopSpawnPoint`, etc. en `src/game/player/client.c`).
- **Guardados VMU**: `sv_savevmu.c` y `savegame_vmu*.c` requieren
  `maxclients == 1`; el multijugador local no tendrá guardado VMU sin trabajo
  extra.

### 3.2 Cliente: hoy es un único `cl` global
Todo el cliente se apoya en un único estado:
- `client_state_t cl` y `client_static_t cls` (`src/client/header/client.h:110-153`;
  definidos en `cl_main.c`).
- Contiene TODO mezclado: `cmd`, `cmds[]`, predicción (`predicted_origin/angles/step`,
  `predicted_origins[]`), `frame`/`frames[UPDATE_BACKUP]`, `viewangles`, `refdef`,
  `inventory`, `layout`, `configstrings[...]` (~1324 cadenas de 64 B ≈ **85 KB**),
  `model_draw`, `image_precache`, `clientinfo[]`.
- `CL_Frame` hace en secuencia: un `CL_ReadPackets`, un `IN_Update`, un
  `CL_RefreshCmd`, un `CL_SendCmd`, un `CL_PredictMovement`, un `SCR_UpdateScreen`,
  un `S_Update` (`cl_main.c:840-955`).
- `CL_CalcViewValues` y `V_RenderView` usan `cl.refdef` y `cl.viewangles` globales
  (`cl_entities.c:755-875`, `cl_view.c:516-660`).
- `cl_input.c` usa botones globales (`in_attack`, `in_use`, etc.) y `CL_SendCmd`
  transmite por `cls.netchan` único (`cl_input.c:460-780`).

**Qué habría que hacer:**
- Convertir el cliente en N instancias ligeras por jugador compartiendo lo
  **inmutable/global de sesión**:
  - Compartido: `configstrings`, `model_draw`, `model_clip`, `sound_precache`,
    `image_precache`, `clientinfo`, `gamedir`, registro de assets.
  - Por jugador: `cmd/cmds`, predicción, `frame/frames`, `viewangles`, `refdef`,
    `inventory/layout`, `playernum`, `predicted_*`, estado de armas/vista.
- Evitar duplicar 4 veces `client_state_t` completo: solo `configstrings` son
  ~85 KB por copia.
- `CL_Frame`, `CL_SendCmd`, `CL_PredictMovement`, `CL_AddEntities`, `V_RenderView`
  deben iterar por jugador.
- La predicción de cada jugador debe usar su propio `usercmd_t` y su propio
  `playerstate`.

### 3.3 Transporte local: el loopback actual solo soporta UN cliente
- `net_dc.c` reserva `loopbacks[2]` (un `loopback_t` para `NS_CLIENT` y otro para
  `NS_SERVER`), cada uno con una cola FIFO compartida (`net_dc.c:25, 73-80,
  183-207`).
- `NET_CompareAdr` / `NET_CompareBaseAdr` devuelven `true` para cualquier
  `NA_LOOPBACK` (`net_dc.c:90-102`).
- `SV_ReadPackets` identifica clientes por dirección base + qport
  (`sv_main.c:202-269`), pero todos los locales comparten `NA_LOOPBACK` y la misma
  cola; un segundo cliente local robaría/mezclaría paquetes.
- Además el handshake/challenge server-side se indexa por dirección (`sv_main.c`,
  `sv_conless.c`).

**Opciones:**
1. Extender `net_dc` con **colas/identidad por cliente local** (p. ej. `netadr_t`
   con `local_client` o cola por slot, y que el server despache por qport/slot).
   Reutiliza protocolo, netchan y server.
2. Puentes directos en memoria cliente↔server por jugador (sin packet framing).
   Más cambio en `cl_network`/`sv_main`, pero menos overhead y sin límites de
   loopback.

En cualquier caso, el servidor puede mantenerse con 4 `client_t`; el trabajo fuerte
es el lado cliente y el transporte local.

### 3.4 Input
- `in_maple_dc.c`: solo `maple_enum_type(0, ...)`; hoy emite `Key_Event` globales y
  un único `input_state_t`.
- `in_main.c`: `mouse_dx/mouse_dy/joy_x/joy_y` globales y un solo
  `IN_Move(usercmd_t *)` que escribe `cl.viewangles`.
- Para split-screen:
  - Poll de los 4 puertos Maple (`maple_enum_dev(0..3, 0)` o enumerar todos los
    `MAPLE_FUNC_CONTROLLER`).
  - Estado de botones/sticks por jugador.
  - `IN_Move` por jugador (no global), y `BUTTON_ATTACK/USE` por jugador.
  - Teclado/ratón siguen siendo del jugador 1; menús/consola deberían ser
    controlados por jugador 1 (o pausar/forzar foco) para no romper la partida de
    los demás.

### 3.5 HUD y 2D
- `SCR_UpdateScreen` llama a `V_RenderView` una vez (`cl_screen.c:1789-2020`).
- `SCR_CalcVrect` y `scr_vrect` son globales (`cl_screen.c:505-530`).
- `SCR_DrawStats`, `SCR_DrawCrosshair`, `SCR_DrawSpeed`, `SCR_DrawLayout`,
  `CL_DrawInventory`, centro de pantalla, netgraph, pausa, etc. leen `cl` global y
  coordenadas de `scr_vrect`/`viddef`.
- **Cambios:**
  - Por cada vista: construir/consultar el `cl` del jugador, fijar un viewport
    `vrect_t` local y dibujar el HUD dentro de ese rectángulo (escala reducida para
    320×224/320×160).
  - Menús/consola/loading plaque siguen siendo fullscreen y únicos.
  - **Efectos fullscreen por vista**: `blend` (daño, underwater, quad/suit) hoy lo
    aplica `PVR_PolyBlend` sobre `viddef.width×height` completo (`pvr_draw.c:625-672`).
    Con split-screen, el flash de un jugador inundaría toda la pantalla. Hay que
    recortarlo al rectángulo de su vista (mismo problema que la geometría 3D).

### 3.6 Sonido
- Un solo `S_Update(cl.refdef.vieworg, ...)` en `CL_Frame`.
- `MAX_CHANNELS = 64` (`sound/header/local.h:34`), AICA con 56 voces estáticas +
  streams.
- `S_StartSound`/canales son globales.
- **Recomendación:** mantener un único listener/mixer global (jugador 1 o media de
  vistas). No multiplicar canales por 4. Si se quiere que cada jugador oiga su
  propia arma más fuerte, hacer una excepción de volumen/pan para sonidos de
  `playernum` propio, no un mixer por jugador.

### 3.7 Renderer compartido y PVR

#### Lo que ya ayuda
- `refdef_t` ya tiene `x`, `y`, `width`, `height`, `fov_x`, `fov_y`, `entities`,
  `particles`, `dlights`, `lightstyles`, `blend`.
- El PVR ya pliega `r_newrefdef.x/y` y `width/height` en matrices de mundo y vista
  de arma (`pvr_rmath.c:112-173`).
- El clipper de near-plane del PVR usa `refdef.width/height` (`pvr_clip.c` /
  `pvr_rmath.c`).
- El GL renderer ya tiene `glScissor` y `glViewport` con `refdef.x/y/width/height`
  (`gl_main.c:820-822`, `874-903`), lo que hace **mucho más fácil** un prototipo
  multi-vista en GLdc.

#### Lo que bloquea en PVR hoy
1. **Un solo `R_RenderFrame` por escena**: `pvr_frame_rendered` hace que la segunda
   llamada salga (`pvr_main.c:199-212`).
2. **Orden de listas**: `R_RenderFrame` mezcla OP, TR y PT por vista;
   `PVR_ListBegin`/`pvr_backend.c` no permite reabrir una lista cerrada. Por tanto
   NO se puede simplemente llamar `R_RenderFrame(vista1)`, `R_RenderFrame(vista2)`.
   - Hay que reorganizar el frame PVR en fases:
     1. **OP de todas las vistas**: mundo opaco, viewmodel, entidades opacas.
     2. **TR de todas las vistas**: lightmaps diferidos, translúcidos, agua, glows,
        partículas, flares, lens, blob shadows, polyblend por vista.
     3. **PT de todas las vistas**: HUD 2D por jugador (y elementos UI globales).
   - Esto obliga a auditar/rearmar `pvr_main.c`, `pvr_surf.c`, `pvr_alias.c`,
     `pvr_flare.c`, `pvr_shadow.c`, `pvr_draw.c`.
3. **Estado global por frame**:
   - `r_newrefdef`, `r_framecount`, `r_visframecount`, `r_viewcluster`,
     `r_oldviewcluster` (`r_world.c:29-57`).
   - `r_framecount` se usa para `R_PushDlights` y marcas de superficies
     (`r_light.c:221+`); con 4 vistas hay que separar “frame” de “vista” o
     limpiar/marcar por vista.
   - `PVR_ResetState`/header cache por escena: hay que integrar el cambio de
     **matriz de vista** y de **user clip** en la caché de headers/estado.
   - Glow pool y colas de glow (`pvr_alias.c`, `pvr_surf.c`) asumen un pase de
     recogida por frame; con 4 vistas hay que dimensionar o vaciar por vista.
   - `pvr_frame_rendered` y `timerefresh` siguen necesitando su guardia.
4. **Clipping de vista**:
   - Opción A: `PVR_CMD_USERCLIP` por vista, con dummy polygon por cambio de clip
     y cuidado con el flicker de CORE 18/PVR-206. Requiere rectángulos alineados a
     tiles (32 px).
   - Opción B: clip de geometría en SH-4 contra el rectángulo de vista (más CPU y
     complejidad en strips/polígonos, pero sin artefactos de user clip y permite
     320×240 exacto).
   - Opción C: RTT por vista: descartable como primera vía por el coste de ~3.2 ms
     por pase y las particularidades de KOS; no da 4 vistas mismo-frame gratis.
5. **Efectos 2D y fullscreen**: `PVR_PolyBlend` es fullscreen; `R_DrawStretchRaw`
   de cinemáticas y overlays deben seguir fullscreen, pero los blends de vista
   deben limitarse a su rectángulo.

#### GLdc
GLdc tiene `glViewport`/`glScissor`, y el cliente ya tiene el camino de stereo con
dos `R_BeginFrame` (`SCR_UpdateScreen`), así que un prototipo de 2 vistas en GLdc
validaría antes la parte de cliente/estado/input. Pero GLdc no es el renderer
objetivo de rendimiento y también tiene su propio `r_newrefdef`/`cl` global y HUD
single-view.

---

## 4. Memoria: números reales

### 4.1 Estado actual medido en 16 MB
De `IA/desglose-zone-hunk-2026-12-12.md` y logs:

| Bloque | Cap | Peak/uso |
|---|---:|---:|
| KOS static (binario + drivers) | — | 2464 KB |
| StaticPool (`Global`) | 512 KB | 413–481 KB |
| ManagedHeap (`Zone`) | 2560 KB | **2543 KB en power2 + give all** (~17 KB libres) |
| HunkPool | ~10734 KB | **10324 KB en power2** (~410 KB libres) |
| ramcast internal | 32 KB | 32 KB |
| Total | ~16.3 MB | headroom ~80 KB |

En `base1` hay más aire (`logs/SDLOG.TXT`: `zone=2267/2560`, `global=481/512`,
`hunk=5887/10562`). En `q2dm*` no hay modelos de monstruo, así que el Hunk debería
tener mucho más margen que en `power2` (ver §1).

### 4.2 Qué suma realmente el split-screen (assets compartidos)
Los items/monstruos del mapa **no se duplican por jugador**: el servidor spawnea el
mismo mapa y `cl.model_draw[]`/hunk comparten los modelos. Lo nuevo está en la
tabla de §1.3.

**Cálculo práctico de Hunk extra sobre el estado single-player**:
- **Mismo modelo (male) para todos, solo skins distintas:** ~0 KB de Hunk extra
  (solo ~74 KiB VRAM de skins). Es la opción más inteligente para 4P.
- **3 modelos distintos, `cl_vwep=0`:** ~690 KiB extra (si `male` ya estaba cargado
  por `CL_PrepRefresh`/`baseclientinfo`, ~460 KiB extra de `female+cyborg`).
- **3 modelos distintos, `cl_vwep=1`:** ~1.5 MB extra de Hunk sobre el `male` ya
  cargado (o ~2.27 MB si no estaba).
- **View weapons no precacheados en el mapa:** +416 KiB Hunk.

En deathmatch `SP_worldspawn` precachea `#w_*` (`g_spawn.c:806-819`) y el cliente
carga todos los `w_*` por modelo de jugador con `cl_vwep=1`; con `cl_vwep 0` se
evita ese coste.

---

## 5. Rendimiento: el otro límite real

Datos actuales de referencia (`logs/MKMETR00.TXT`, `logs/MKFRZ00.TXT`, `IA/...`):
- Frame típico base1: `frame=33.28 ms` (30 fps, con espera de vblank),
  `PVR_RegMs≈16.7 ms`, `PVR_RndMs≈21.3 ms`, `R_RenderFrame` en vistas limpias
  ~11–18 ms según escena.
- Uso de vertex buffer TA en una sola vista: 201–339 KB de 1024 KB; en
  `bench_enemies` (26 entidades) llegó a ~1 MB (por eso se subió de 640 KB a 1 MB).
- En 4 vistas:
  - El número total de píxeles renderizados es el mismo (640×480 repartido), y el
    relleno/overdraw de PVR puede repartirse.
  - Pero el **traversal del mundo, PVS, lightmaps, transformación SH-4, clipping,
    submission de vértices y TA** se hace por vista: ~2x/3x/4x según cuánta
    geometría distinta vea cada jugador. En una escena abierta o mirando a zonas
    distintas, el coste de vértices puede multiplicarse casi linealmente.
  - El vertex buffer de 1 MB por frame se queda corto fácilmente con 2–4 vistas
    activas si no se recortan entidades/partículas/glow/flares o se hace LOD/culling
    agresivo.
  - Con 4 vistas, el objetivo realista no es 60 Hz ni siquiera 30 Hz estables en
    mapas complejos; probablemente 2P ~20–30 fps en mapas ligeros, 3P/4P ~10–20 fps
    o menos en mapas complejos, salvo que se recorten efectos y geometría. En
    `q2dm*` (sin monstruos y con menos geometría que `power2`) el margen es mayor,
    pero el coste se multiplica igualmente por vista.
- El renderer PVR ya tiene gates de presupuesto (`PVR_TAHot`, `PVR_GlowAllowed`) y
  métricas para detectar vertex buffer lleno; en multi-vista habría que aplicar
  presupuestos **por vista** o **globales de frame** (p. ej. 1 MB / N vistas,
  desactivar glow/flares/shadows/partículas extra si el frame se acerca al límite).

Sobre la comparación con **Quake 3 Dreamcast 4 jugadores**:
- Es un argumento válido de que **el hardware PVR puede** renderizar 4 vistas, pero
  Q3 se diseñó desde el principio con `viewDef`/multi-vista en el renderer, y aun
  así en Dreamcast usaba reducción de detalle/resolución y compromisos de
  rendimiento.
- Quake 2 es un motor originalmente single-player/single-view; no tiene la
  infraestructura de vistas múltiples de Q3. La diferencia de complejidad de mapas
  y modelos no es el problema principal aquí: el problema es la arquitectura
  single-client/single-scene y el margen de RAM/CPU.

---

## 6. Plan de ataque recomendado (por fases)

1. **Spike de renderer PVR multi-vista** (sin tocar todavía el gameplay):
   - Probar en un mapa de test 2 vistas verticales 320×480 con `PVR_CMD_USERCLIP`
     (tile 10×15) y/o un stub con matrices de viewport.
   - Validar si aparecen los tiles brillantes de PVR-206 y si el dummy polygon de
     CORE 18 los evita.
   - Reordenar el frame PVR a fases OP/TR/PT multi-vista; medir vertex buffer/TA y
     fps con 1/2/4 vistas en `q2dm*` y `power2`.
   - Alternativa rápida de validación: hacer el mismo split en **GLdc** (ya tiene
     scissor/viewport) para aislar la parte de cliente de la parte PVR.
2. **Refactor cliente/servidor local para 2 jugadores**:
   - Completar loopback multi-cliente o canal directo local.
   - Separar estado compartido de sesión y estado por jugador; input por puerto
     Maple; HUD por viewport.
   - Empezar con 2P vertical (tile-aligned) y un único sonido/listener.
3. **Presupuesto de RAM con 4 clientes**:
   - Medir `mem_peaks` en `q2dm*` (sobre todo `q2dm4`) y `power2` con 4 clientes.
   - Modo split-screen con modelo compartido + `cl_vwep 0` por defecto; skins por
     jugador.
   - Vigilar Zone por `svs.client_entities` (+252 KiB) y estados por cliente;
     recortar/mover/reutilizar si no entra. En DM el estado de cliente puede
     reiniciarse por mapa; en coop hay que preservarlo.
   - **Nueva palanca de assets**: mover modelos de arma de jugador duplicados a
     `players/common/` junto con sus texturas, texturas glow y `.glowmask`
     (dedup tipo `textures/common/`, ver §8.6), adaptar `CL_LoadClientinfo` y la
     resolución de skins/glow para resolver ahí; ahorra Hunk, VRAM y espacio en
     CD/GD-ROM.
4. **3/4 jugadores con restricciones**:
   - 3P: bandas 640×160 o layout tile-aligned equivalente.
   - 4P: 2×2 320×224 (deja fila de 32 px) o 320×240 solo si se implementa clip CPU.
   - **Palancas de efecto por presupuesto**: `r_glow 0` (apaga glows de entidades
     y glow del mundo en PVR), `r_flare 0`, `r_lens 0`, `r_shadows 0`,
     `pvr_lightmaps 0`; además de partículas/LOD/distancia si hace falta y
     presupuesto TA global por frame (1 MB / N vistas).
5. **Pulido**: menú de configuración de split-screen (2/3/4, coop/DM, modelo/skin
   por jugador), bindings por mando, pausa/menús con criterio, documentación de
   limitaciones (guardado VMU solo 1P, audio mono-listener).

---

## 7. Conclusión final

- **2 jugadores** es un objetivo realista con trabajo serio de cliente + reordenación
  del renderer PVR + ajustes de memoria.
- **3 jugadores** es posible con layout y recortes.
- **4 jugadores** solo es viable como modo muy contenido y después de resolver el
  clipping por vistas, el coste 4x de SH-4/TA y el Zone para 4 clientes.
- En **mapas DM (`q2dm*`)** la RAM de Hunk deja de ser el bloqueador principal:
  no se cargan modelos de monstruo y la geometría es bastante menor que en `power2`.
  Aun así hay que medir `mem_peaks` con 4 clientes y resolver el Zone
  (`svs.client_entities` y estados cliente).
- En **coop/campaña con monstruos** (p. ej. `power2`) sigue siendo el caso apretado:
  Hunk y Zone están casi llenos; el split-screen de 4 jugadores en coop requeriría
  recortes de precache/modelos además de todo lo anterior.

---

## 8. Addenda (2026-12-17)

### 8.1 Solo existen 3 familias de modelo de jugador

No hay 4 familias: los únicos modelos de jugador del juego son **`male`,
`female` y `cyborg`**. Con 4 jugadores, por fuerza uno repite familia (o todos usan
la misma cambiando solo la skin).

Consecuencias sobre el Hunk (comparado con un baseline que ya carga `male` por
`baseclientinfo`/`CL_PrepRefresh`):

| Configuración de los 4 jugadores | Hunk extra de modelos de jugador |
|---|---:|
| Todos `male` (4 skins distintas) | ~0 (solo ~74 KiB de VRAM en skins) |
| `male` + `female` + `cyborg` (y un cuarto repite familia), `cl_vwep 1` | ~1.49 MiB (`female` 776.5 + `cyborg` 751.3 KiB) |
| `male` + `female` + `cyborg`, `cl_vwep 0` | ~469 KiB (`female` tris+weapon 232.1 + `cyborg` tris+weapon 237.1 KiB) |
| Los 3 modelos completos sin asumir `male` ya cargado, `cl_vwep 1` | ~2.27 MiB |

### 8.2 Peso medido de las armas de jugador (`cl_vwep`)

Medido sobre `gamedata/quake2/baseq2/players/` (`.mcmd2` reales). Cada modelo tiene
13 ficheros: `tris.mcmd2` + 12 ficheros de arma de jugador (`weapon.mcmd2` +
11 `w_*.mcmd2`/`a_grenades.mcmd2`).

| Modelo | `tris.mcmd2` | Armas de jugador (12 ficheros) | Total modelo | Pool MCMD est. armas |
|---|---:|---:|---:|---:|
| `male` | 199.7 KiB | 546.9 KiB | 746.6 KiB | 67.1 KiB |
| `female` | 197.9 KiB | 578.6 KiB | 776.5 KiB | 67.0 KiB |
| `cyborg` | 204.4 KiB | 546.9 KiB | 751.3 KiB | 67.3 KiB |

Desglose por arma (`male` / equivalente `cyborg`):

| Fichero | Bytes | nxyz | Pool 12 slots |
|---|---:|---:|---:|
| `a_grenades.mcmd2` | 20,918 | 32 | 2,016 |
| `w_bfg.mcmd2` | 61,794 | 118 | 6,144 |
| `w_blaster.mcmd2` | 52,763 | 86 | 4,608 |
| `w_chaingun.mcmd2` | 41,010 | 74 | 4,032 |
| `w_glauncher.mcmd2` | 58,709 | 97 | 5,136 |
| `w_hyperblaster.mcmd2` | 45,095 | 85 | 4,560 |
| `w_machinegun.mcmd2` | 41,928 | 77 | 4,176 |
| `w_railgun.mcmd2` | 58,940 | 112 | 5,856 |
| `w_rlauncher.mcmd2` | 61,887 | 119 | 6,192 |
| `w_shotgun.mcmd2` | 27,816 | 42 | 2,496 |
| `w_sshotgun.mcmd2` | 61,350 | 103 | 5,424 |
| `weapon.mcmd2` | 27,816 | 42 | 2,496 |

Observaciones útiles:

- **`cl_vwep 0`** evita cargar los `w_*` por modelo y deja solo `weapon.mcmd2`
  (~28–29 KiB): el arma en mano de los otros jugadores se ve como el modelo
  genérico `weapon.md2`, no la del arma equipada. Ahorro: ~520–550 KiB por modelo
  distinto.
- `male` y `cyborg` tienen **todos los `w_*.mcmd2` y `a_grenades.mcmd2`
  byte-idénticos** (mismo MD5); solo `tris` y `weapon.mcmd2` difieren. El engine
  los registra por ruta (`players/male/w_*` vs `players/cyborg/w_*`), así que hoy
  se cargan dos veces si se usan ambos modelos. Compartir/aliasar esos modelos en
  `CL_LoadClientinfo` o deduplicar por contenido ahorraría ~547 KiB de Hunk +
  ~67 KiB de pool si `male` y `cyborg` coinciden en partida.
- En `male` y `female`, `weapon.mcmd2` es byte-idéntico a `w_shotgun.mcmd2`
  (duplicado de 27.8/29.5 KiB por modelo); en `cyborg` difiere.
- Los 11 view weapons `v_*` suman 416.4 KiB (compartidos por todos; normalmente ya
  precacheados por `PrecacheItem` del mapa, ver `g_items.c:1493-1495`).

### 8.3 `pvr_lightmaps 0` como recorte para pantalla dividida

Sí es un candidato razonable, con matices:

- `pvr_lightmaps 0` elige el camino **vertex-lit**: `LM_BeginBuildingLightmaps`
  comenta «no static bake at all -- no RAM, no VRAM. The multiply pass stays off
  (resident == 0) and the vertex path owns all lighting»
  (`src/backends/video/pvr/pvr_lightmap.c:281-295`).
- Ahorra:
  - los atlas estáticos de lightmap en **VRAM** (bloques 128×128 RGB565) y su RAM
    temporal de bake/pack en Zone/Temp;
  - el pase **multiply TR** por frame (`pvr_surf.c:688+`, `s_lightmap_pass` en
    `pvr_surf.c:1952-1953`) y los atlas dinámicos por frame;
  - trabajo de upload/rebake de lightmaps.
- **No elimina** `MCB_SEC_LIGHTDATA` del Hunk: el camino vertex-lit lee
  `r_worldmodel->lightdata`/`surf->samples` para calcular luz por vértice
  (`pvr_surf.c:13, 177, 242+`). El ahorro es VRAM/Zone-atlas y pase TR, no el blob
  de luz del mapa.
- Coste: pasa el cálculo de iluminación al SH-4 **por vértice** (`PVR_LightVertex`)
  en vez de multiplicar lightmap por píxel. En vistas pequeñas (320×224/320×160)
  el detalle por vértice se nota menos y el coste por píxel baja; conviene medirlo
  porque el SH-4 ya va cargado transformando vértices. Perder los lightmaps
  estáticos también pierde detalle/localización de luces (sombras/pools de luz
  precalculados) que en Q2 puede notarse en superficies grandes cercanas.
- Toggle: el comentario de `LM_BeginBuildingLightmaps` indica que el cambio se
  aplica al cargar mapa o con `vid_restart` (o `pvr_lightmaps 0` antes de cargar);
  `PVR_LM_BeginDynamic`/`R_RebuildWorldLightmaps` limpian estado al pasar a 0.
- Para split-screen, usar `pvr_lightmaps 0` + reducir view weapons/texturas de
  jugador es una buena palanca de VRAM/TR, pero **no sustituye** el recorte de
  geometría/vertex buffer por vistas.

### 8.4 Mover estado de cliente/servidor a Hunk (`zone 2289`, `hunk 6191`)

Con los números actuales (`Zone ~2289/2560`, `Hunk ~6191/~10500` en base1/DM),
Hunk tiene ~4 MB de aire; mover ahí los buffers de cliente/servidor es plausible,
pero **depende de la vida útil**:

- `hunk_island` es **transitorio y se limpia en cada carga de mapa**
  (`Mem_ClearIsland(hunk_island)` en `collision.c:3235,3271`,
  `SV_SpawnServer`/`SV_Inval` + `CL_InvalidateClipModels/DrawModels`).
- **`svs.clients` / `svs.client_entities`** se asignan en `SV_InitGame()`
  (`sv_init.c:604-613`) y deben sobrevivir a cambios de mapa/level (netchans,
  `lastframe`, estado de conexión). Si se ponen en Hunk hay que **recrearlos y
  re-inicializarlos tras cada `Mem_ClearIsland`** preservando su contenido, o
  asumir que mueren en cada cambio de mapa; no es un simple `Z_TagMalloc` →
  `Hunk_Alloc`.
- **DM vs coop (aclaración importante)**: en partidas **deathmatch** (`q2dm*`)
  el estado de cliente se reinicia al cambiar de mapa; por tanto el estado por
  jugador puede vivir en Hunk y reconstruirse tras el clear sin preservar nada.
  El único caso donde hay que conservar estado entre mapas es **coop/campaña**
  (y ahí el Hunk además va justo por los monstruos/modelos). Para DM, el
  requisito de preservar `svs.clients`/netchan entre mapas puede relajarse si
  el modo local reinicia a los clientes al cambiar de mapa.
- El **estado por jugador del cliente** (`client_state_t`/futuro array) sí es más
  map-scoped: se limpia/reconstruye en `CL_ClearState`/`CL_ParseServerData`; es
  mejor candidato para Hunk, pero hay que invalidar punteros cacheados en
  renderer/sound al limpiar el hunk (precedente documentado: `cls_parse_entities`,
  `cls_particles`, `r_particles`, `cl_entities` tuvieron que quedarse fuera del
  hunk por SIGSEGV/juegos de punteros colgantes al cambiar de mapa).
- No meter `configstrings` duplicados por jugador en Hunk: son ~85 KB por copia;
  compartir el bloque de sesión.
- En `q2dm*` el margen de Hunk (~4 MB) permite probar; en `power2`/coop no hay
  margen. Verificar con `mem_peaks` tras cada mapa y transición.

### 8.5 Error observado: `base1 + deathmatch` — `CL_ParsePacketEntities: bad entity -31073 > 32767`

El texto corresponde a `CL_ParsePacketEntities` (`src/client/cl_parse.c:399-405`):
`newnum` es `unsigned int` y viene de `CL_ParseEntityBits` (`MSG_ReadShort`/byte).
`-31073` impreso con `%d` es el patrón `0xFFFF869F` / short `0x869F`; es decir, el
cliente leyó como número de entidad dos bytes que no son un entidad válida
(probablemente un `origin`/residuo de un delta), o el servidor escribió un
`entity_state_t.number` corrupto.

Puntos a revisar (por orden de probabilidad):

1. **`maxclients` en deathmatch supera `MAX_CLIENTS` en DC**:
   `sv_init.c:579-588` pone `"8"` si el servidor venía de SP (`maxclients <= 1`),
   sin recortar después a `MAX_CLIENTS=4` en Dreamcast. Eso aloca
   `svs.client_entities = 8*16*64 = 8192` entradas (~672 KiB) en vez de 336 KiB
   para 4, `svs.clients[8]` y configstrings de jugadores fuera de `MAX_CLIENTS`.
   Debe entrar en la misma sospecha de corrupción/presión de Zone y arreglarse
   (recortar siempre a `MAX_CLIENTS` en DC).
2. **Stale cache/SQ en `svs.client_entities`**: `sv_init.c:613` inicializa con
   `MEM_Zero` (mientras que `sv.baselines` tuvo que cambiarse a `memset` por
   comentario explícito en `sv_init.c:95-99`: «stale D-cache lines ... garbage
   entnums -> illegible baselines on map restart»). `svs.client_entities` se
   reasigna al reiniciar servidor/mapa (`SV_Shutdown`/`SV_InitGame`) y es el mismo
   tipo de buffer. Probar a cambiar ese `MEM_Zero` por `memset` y/o validar
   coherencia cache/SQ; el valor `-31073` encaja con basura de cache no
   inicializada.
3. **Capacidad de `svs.client_entities` por frame**: `svs.num_client_entities =
   maxclients * UPDATE_BACKUP * 64` asume **≤64 entidades por frame por cliente**.
   `base1` tiene 634 bloques de entidad; en DM se inhiben ~50 por spawnflags y se
   liberan los monstruos, pero quedan muchos items/speakers/entidades visibles.
   Si un frame registra >64 entidades, el ring de 1024 para 1 cliente se llena en
   pocos frames y `oldframe` sobrescribe estados. Aunque eso normalmente da
   deltas incorrectos (no necesariamente un número negativo), conviene
   dimensionar/validar el ring (`dbg` de `frame->num_entities` y de
   `svs.client_entities`).
4. **Desincronización del stream antes del `svc_packetentities`**: cualquier
   comando anterior con tamaño parseado distinto (configstring, playerstate,
   sound, etc.) deja el cursor a mitad de un delta. Añadir dump hexadecimal en el
   path de `bad entity` (como ya existe `CL_DumpMessageTail` para `Illegible
   server message`) y activar `cl_shownet 3` permitirá ver si el `newnum` cae
   sobre bytes de un `origin`.
5. **Comprobación defensiva servidor**: en `SV_EmitPacketEntities` /
   `MSG_WriteDeltaEntity`, assert/log si `newent->number < 1 || > MAX_EDICTS` (o
   `to->number < 0`) para detectar el momento en que el estado corrupto entra en
   `svs.client_entities`.

El `base1` normal en SP no lanza el error; el cambio a DM añade/configura
entidades, `#w_*` y el camino de servidor con `maxclients` elevado, por lo que
las hipótesis 1–3 son las más específicas de ese escenario.

Cambios pequeños aplicados ya (fuera del plan de split-screen):
- `src/server/sv_init.c`: el branch DM ahora recorta siempre a `MAX_CLIENTS`
  tras aplicar el default 8 (en DC queda en 4; en PC sigue en 8).
- `src/server/sv_init.c`: `svs.clients` y `svs.client_entities` se inicializan con
  `memset` (no `MEM_Zero`) para evitar líneas D-cache rancias tras realloc de
  servidor/mapa, igual que `sv.baselines`.
- `src/common/movemsg.c`: `MSG_WriteDeltaEntity` ignora también números de
  entidad negativos (`to->number < 0`).

### 8.6 Palancas adicionales del plan

#### `players/common/` para modelos de arma de jugador (dedup tipo texturas)
Idea: deduplicar por contenido los modelos de armas de jugador (`*.mcmd2`) **junto
con todas sus texturas y texturas glow** en una carpeta común `players/common/`
(o `models/players/common/`) y adaptar el engine para que `CL_LoadClientinfo`
resuelva `players/<modelo>/<arma>` con fallback a `players/common/<arma>`.

Alcance del dedup (no solo el modelo):
- **Modelo**: `w_*.mcmd2`, `weapon.mcmd2`, `a_grenades.mcmd2`.
- **Texturas/skins**: `*.pvr` (y sus `.pcx`/`.png` de staging) referenciadas por
  el modelo (`CL_LoadClientinfo`/`R_RegisterSkin` y nombres de skin embebidos en
  el MCMD). Medido: `players/male/weapon.pvr`, `players/female/weapon.pvr` y
  `players/cyborg/weapon.pvr` son los tres byte-idénticos (6172 B, mismo MD5);
  `cyborg` además trae `weapon.pcx.pvr` duplicado con el mismo contenido.
- **Texturas glow y glowmask**: `*_glow.pvr`/`skin_glow.pvr` y sidecars
  `*.glowmask` del arma. Hay que moverlos junto con el modelo y añadir la ruta
  común a la allowlist de glow (`cook --glowmask`/`glowlist.py`,
  `R_GlowAllowed(sidecar)` en `Mod_LoadGlowMask`, `models.c:916-995`), porque el
  engine resuelve el glowmask por ruta hermana del modelo
  (`<modelo>.glowmask`) y la textura glow por nombre. Ojo también con
  `R_GlowAllowed`/`GetGlowImage` y el lookup de skins de `models.c`.
- Los `w_*.mcmd2` actuales referencian texturas ya comunes en
  `models/weapons/g_*/base.pcx` o `models/items/...`; las view weapons `v_*`
  llevan `skin.pvr`, `skin_glow.pvr` y `tris.glowmask` en su carpeta de
  `models/weapons/v_*` (compartidas por todos los jugadores). El diseño de
  `players/common/` debe cubrir ambos casos y no romper esas referencias.

Lo que sabemos de los assets actuales:
- Los `w_*.mcmd2` y `a_grenades.mcmd2` de `male` y `cyborg` son byte-idénticos
  (misma MD5); `female` tiene variantes propias (probablemente manos/skin).
- `weapon.mcmd2` es byte-idéntico a `w_shotgun.mcmd2` en `male` y `female`; en
  `cyborg` difiere.
- Copiar/aliasar `male`+`cyborg` ahorra en disco/CD ~547 KiB y en Hunk otro tanto
  si el engine reutiliza el mismo `model_t` en vez de registrar dos rutas
  distintas; el pool MCMD asociado ronda ~67 KiB por conjunto. A ello se suman
  las texturas/glow duplicadas que se consoliden en `players/common/`.
- Beneficio extra: un único modelo + set de texturas en Hunk/VRAM compartido por
  varios jugadores y menos ficheros en GD-ROM/CDI (los mapas DM no traen
  monstruos, así que este ahorro se nota más en el total del disco y en el
  presupuesto de modelos/texturas).
- Trabajo: cook/dedup por hash de `players/*/{w_*.mcmd2, weapon.mcmd2,
  a_grenades.mcmd2, *.pvr}` incluyendo `*_glow.pvr` y `*.glowmask`; sincronizar
  `players/common/*` en el manifiesto/`sync`; fallback en `CL_LoadClientinfo`
  (`cl_parse.c`) y en la resolución de skins/glow (`R_RegisterSkin`,
  `Mod_LoadGlowMask`) para registrar primero `players/common/...` si existe (o
  reescribir la ruta de precache/`SV_ModelIndex` según diseño). Mantener
  `cl_vwep 0` como opción de runtime para no cargar ninguno.

#### Desactivar glows (entidades y mundo)
Palancas existentes y ya cableadas en el renderer:
- `r_glow 0`: `PVR_GlowAllowed()` devuelve false (`pvr_backend.c:386-390`) y
  `PVR_DrawWorldGlow()`/`PVR_DrawAliasGlows()` no emiten el pase aditivo TR
  (`pvr_surf.c:1672`, `pvr_alias.c:1454`), apagando tanto el glow de mundo como
  el de entidades.
- Complementarias: `r_glow_maxents 0`, `r_glow_dist` (si >0 limita distancia),
  `r_flare 0`, `r_lens 0`, `r_shadows 0` (`r_cvar.c:131-172`).
- Coste bajo en el plan: son cvars de runtime y pueden activarse por defecto en
  modo split-screen o por presupuesto TA (`PVR_TAHot`/`PVR_GlowAllowed`).
  Impacto visual: se pierden los halos/emissive de items y superficies, aceptable
  en vistas pequeñas; reduce vértices TR/overdraw y evita el peor caso de TA en
  escenas con muchos items encendidos.
