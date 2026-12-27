# PLAN: stutter de carga lazy (texturas / modelos / sonido)

Fecha: 2026-12-26.
Estado: **Fase 0 (instrumentación y censo) implementada y validada en PC**;
las fases de corrección (preloads, manifiesto/segunda pasada, MCMD, DC)
están pendientes de implementar/validar.
Logs de referencia: `gamedata/quake2/baseq2/qconsole.log` (runs PC debug
`base1/base2/base3` y `waste1/mine2/strike` del 2026-12-26).

> Este plan incluye también lo que **no** es estrictamente “asset del mapa”:
> decodificación MCMD en draw, sonidos sexed/globales del jugador, sonidos
> de UI/menú, efectos cliente, inventario arrastrado/`give all`, evicción
> AICA/SFXStream, presupuestos de memoria DC y validación en hardware real.

---

## 0. Resumen ejecutivo

El “stutter de carga lazy” tiene dos capas distintas que hasta ahora se
confundían:

1. **Carga real de recursos en runtime** (disco + decodificación + upload):
   - sonidos `*players/<modelo>/*` resueltos por `S_RegisterSexedSound()`
     en el primer uso;
   - sonidos de peligro (`player/lava_in.wav`, `drown1.wav`, `burn1/2.wav`);
   - modelos/skins/sonidos de armas/proyectiles/items que no estaban en la
     precache del mapa (inventario arrastrado, `give all`, drops);
   - `models/objects/grenade2/tris.md2` (falta en `ammo_grenades`);
   - `models/objects/blob_shadow` (primer draw de sombra, cada mapa);
   - texturas de variantes de flare/lens (`f_flare1`, `f_lens1`, …);
   - sonidos fijos no cubiertos (`items/damage2/3`, `misc/menu1/3`,
     `TE_BOSSTPORT`/`cl_effects.c`/`cl_tempentities.c`).
2. **Decodificación CPU diferida de frames MCMD2**:
   - el contenedor está cargado en el hunk, pero `MCMD_EnsureFrames()`
     integra frames en el draw (`MCMD_Cold/Resume/Steps`);
   - es trabajo de CPU/SH-4, no I/O; no aparece como `MLOAD MODEL/TEX/SND`.

El log PC ya ha confirmado ambos mecanismos con datos reales. En hardware
real el primer salto coincide con la carga de `#players/male/jump1.wav`
(fichero SD + subida AICA en DC), no con el modelo 3D del jugador (que no
se dibuja en primera persona). La prioridad inmediata es **precargar en
carga de mapa** los sonidos sexed/peligro y los assets globales/fijos, y
después atacar el decode MCMD y validar en DC.

---

## 1. Metodología e instrumentación (Fase 0 — hecho)

### 1.1 Separación por mapa

`MLOAD` ya era una ventana por mapa (`MLOAD_Reset()` en `CL_Precache_f`,
reset de tabla y de contadores por modelo). Estados observados:

- `SND-LOAD`: cargas de `S_LoadSound()` dentro de `S_EndRegistration()`
  (sonidos registrados del mapa: ambientes, loops, puertas, monstruos,
  armas/items del mapa, TEnts fijos).
- `SND-LAZY`: cargas frescas de `S_LoadSound()` fuera de registro
  (`!s_registering`): sexed `*`, CS_SOUNDS dinámico, armas/items tardíos,
  `cl_effects`/`cl_tempentities`, y recargas por evicción.
- `MODEL`/`TEX`: cargas reales de modelo/imagen (`R_FindImage` real);
  `MLOAD-MCMD`: contadores por modelo de decode MCMD.

### 1.2 Cambios de código ya aplicados (working tree)

- `src/backends/metrics/metrics_load.h` / `.c`:
  - enum separado `MLOAD_SND_LOAD` / `MLOAD_SND_LAZY` (salida
    `SND-LOAD` / `SND-LAZY`);
  - `MLOAD_KindName()`, summaries y `MLOAD-WORST` con ambos kinds;
  - el dedup `(kind,name)` ya no oculta una recarga runtime de un sonido
    que se había cargado en el map load (importante para evicción AICA);
  - llamadas a `MCMD_DebugReset()` en `MLOAD_Reset()` y
    `MCMD_DebugEmit()` en `MLOAD_EmitReport()`.
- `src/client/sound/sound.c` (`S_LoadSound()`):
  - registra `MLOAD_SND_LAZY` al completar una carga fresca fuera de
    `S_EndRegistration`, con nombre real (`truename` si existe),
    bytes y ms;
  - `S_EndRegistration()` registra `MLOAD_SND_LOAD`.
- `src/backends/video/models/models.c`:
  - contadores debug por modelo `cold/resume/poolhit/hit/evict/steps/events`;
  - líneas `MLOAD-MCMD model=<name> ...` en el reporte `loadreport`;
  - el campo `dbg` y la tabla de estadísticas solo existen en debug
    (`ENABLE_METRICS`); en release el struct y el hot path quedan iguales.
- `stuff/tools/python/loadreport.py`:
  - parser acepta `SND-LOAD`/`SND-LAZY` y mantiene `SND` como legacy.
- Fixes de warnings previos:
  - `src/common/shared/shared.c`: `len2` solo en `#ifdef PLATFORM_DC`;
  - `src/backends/sound/music/music_main.c`: copia de path con
    comprobación de longitud en vez de `snprintf` truncable.

Verificación hecha: `gcc -fsyntax-only` debug y release de
`models.c`, `metrics_load.c`, `sound.c`; `python3 -m py_compile
loadreport.py`; varias runs PC debug revisadas.

### 1.3 Cómo leer los datos

- `t0` de cada fila es ms desde el `MLOAD_Reset` del mapa.
- La fila `MLOAD MAP` marca el fin de `R_EndRegistration`; las filas
  `SND-LOAD` de ambientes/loops suelen estar **antes** (t0 < `map_ms`).
  `SND-LAZY` posteriores al mapa son cargas de gameplay.
- `MLOAD-MCMD` se resetea por mapa. Si se ejecuta `loadreport` dos veces
  en el mismo mapa (caso `strike`), los contadores acumulan desde la
  carga del mapa (no se resetean entre reportes).
- `MLOAD-COUNTER` global (MCMD_*, FS_*, R_ImgLoad) es acumulativo entre
  mapas y sólo se rellena con `cl_metrics_profiling 1`.
- `MCMD_Cold` cuenta misses de pool, no coste: `smoke` tiene `cold`
  enorme con `steps ~6` (modelo de 1 frame). Para priorizar usar
  `steps`, `steps/events` y el tamaño del modelo; no `cold` aislado.
- `#players/male/...` en `SND-LAZY` es el alias de cliente; el fichero
  real es `players/male/...` (sin `#`).
- Cuidado con el `MLOAD_MAX` actual = 512 filas: en una run anterior con
  cheats/partidas largas `base1` y `base3` hicieron `OVERFLOW` y se
  perdieron filas finales. En la última run limpia no hubo overflow
  (máx. 445 filas), pero hay poco margen: considerar subir a 1024 o
  separar reporte de carga vs runtime.

---

## 2. Hallazgos de los logs PC

### 2.1 Sonidos: evidencia runtime

- **Primer salto**: `#players/male/jump1.wav` entra en runtime en cada
  mapa (base1 4.8 s / 15.9 s según run, base2 12.6 s, base3 2.1 s,
  base2 backtrack 70.4 s, mine2 5.9 s, strike 21.6 s).
- **Dolor**: `pain100_1/2`, `pain75_1/2`, `pain50_1/2`, `pain25_1`
  entran en runtime. En `waste1` las cargas `SND-LAZY` suman **49 ms en
  11 sonidos** en PC, con `pain75_1/2`, `pain50_2`, `pain25_1`,
  `death1` a **9–10 ms cada uno** (`MLOAD-WORST`).
- **Caída**: `fall1`/`fall2` runtime en strike/base2.
- **Ahogo**: `gurp1` (9 ms en PC), `gurp2`, `player/drown1.wav` y
  `death1` en strike; `gurp2` ya había salido en train (9 ms).
- **Lava/quemadura**: `player/lava_in.wav`, `player/burn1.wav`,
  `player/burn2.wav` en mine2 (7.6–8.7 s), `death2` después.
- **Otros**: `items/damage2.wav`/`damage3.wav` runtime en train;
  `misc/menu1.wav`/`menu3.wav` runtime al abrir la UI.
- **Map load**: `SND-LOAD` 111–156 sonidos por mapa (34–49 ms PC), con
  ambientes (`world/amb*`, `comp_hum*`, `drip_amb`, `water1`, `turbine1`,
  voces/radio, etc.) **dentro de la carga del mapa**.
- La música (`music/trackNN.adpcm`) no pasa por `S_LoadSound`/`MLOAD` y
  no está en este censo.

### 2.2 Modelos/texturas runtime

- **`blob_shadow`**: `models/objects/blob_shadow/skin` + `tris.md2` en
  cada mapa a ~20–30 ms del fin del map load (primer draw de sombra).
  Decisión: no precargar; es lo primero que se ve y el coste es aceptado.
- **Flare/lens**: `sprites/f_flare1` a `t0=125` (map_ms 102) y
  `sprites/f_lens1` a `t0=2630` en base1; luego persisten como `it_pic`
  y no vuelven a salir. La carga es por variante (`R_FlareLoadSlot`/
  `R_LensLoadSlot`), no todas a la vez.
- **`models/objects/grenade2/tris.md2`** + skin/glow: runtime en base1
  limpio a 130.5 s al lanzar la granada de mano. Sigue faltando en la
  precache de `ammo_grenades`.
- **Armas/items por inventario/`give all`** en runs con cheat:
  `v_shotg2`, `v_machn`, `v_chain`, `v_launch`, `v_rocket`, `v_hyperb`,
  `v_rail`, `v_bfg`, `v_shotg`, `v_handgr`, `models/objects/rocket`,
  `grenade`, `sprites/s_bfg1/3`, `models/items/armor/shield` (Power
  Shield) y sus sonidos de disparo/hum.
  En base1/base2/base3/base2-backtrack **sin `give all`** no aparecen
  armas de cheat; base1 limpio solo muestra blob/flares/lens/grenade2.
- **`models/objects/laser/tris.md2`**: es el proyectil del Blaster/
  HyperBlaster del jugador (`fire_blaster` en `g_weapon.c:480`), que
  siempre se posee; no es un caso latente de mapas sin soldier. Faltaba
  en la precache de `weapon_blaster` (solo lo registraba el soldier), así
  que se añadió a `g_items.c` para cargarlo en el precache de todos los
  mapas. Otras armas proyectiles siguen dependiendo de que el mapa las
  tenga o del inventario dinámico.

### 2.3 MCMD por modelo (logs limpios)

| Bloque | Steps totales | Reparto principal |
|---|---:|---|
| base1 limpio | 73.094 | **soldier 56.312 (77%)**, infantry 13.794, r_explode 1.252, banner 1.145 |
| base2 limpio | 106.842 | **soldier 92.460 (87%)**, infantry 12.274, r_explode 1.609 |
| base3 limpio | 114.756 | **soldier 85.484 (75%)**, infantry 17.209, flyer 7.911, r_explode 2.079 |
| base2 backtrack | 28.660 | flyer 15.239, infantry 7.103, soldier 3.026, gunner 2.778 |
| strike (con `give all`) | 119.156 | soldier 86.253, flipper 10.666, flyer 9.037, r_explode 4.327, gunner 4.111 |

- Soldier domina en base1-3; `evict` de soldier 37/57/73 y
  `steps/event` ~8–12.
- Infantry es segundo; flyer destaca en backtrack y strike; flipper en
  strike; gunner en backtrack.
- Viewmodels (`v_*`): decenas/cientos de steps; su coste es carga de
  archivo/skin/sonido, no decode.
- `r_explode`: ~1–4k steps en mapas normales; sube con explosiones.
- `smoke`: `cold` enorme pero `steps ~6`; ignorar como falso positivo.
- El modelo del jugador no aparece en MCMD en primera persona; falta
  medir coop/chasecam/terceros.
- En PC se ha visto `R_MCMDDecode max = 4.696 ms` en un frame; en SH-4
  el mismo `steps` cuesta mucho más.

---

## 3. Pendientes fuera del alcance estricto del mapa

Esto es lo que falta afinar aunque no sea “precargar lo que el mapa usa”:

1. **Sonidos sexed/globales del jugador** dependen del modelo/skin de
   `CS_PLAYERSKINS`, no de entidades del mapa. Deben entrar en una lista
   cliente fija por modelo (male/female/cyborg) o resolverse al inicio
   del mapa para el modelo activo:
   `jump1`, `fall1/2`, `pain25/50/75/100_1/2`, `death1..4`, `gurp1/2`.
2. **Sonidos de peligro fijos** (`lava_in`, `drown1`, `burn1/2`):
   preload cliente aunque no estén en `CS_SOUNDS` del mapa.
3. **Sonidos de UI/efectos fijos**:
   `misc/menu1/3`, `items/damage2/3`, sonidos de `cl_effects.c`
   (`CL_AddMuzzleFlash`, `CL_EntityEvent`, etc.) y
   `cl_tempentities.c` (`TE_BOSSTPORT` hace `S_RegisterSound` runtime).
   `cl_tempentities.c` solo registra el set básico; auditar/expandir el
   manifiesto cliente.
4. **Inventario arrastrado / `give all` / drops**:
   precachear armas/proyectiles/sonidos del inventario activo antes del
   precache del cliente; el `PrecacheItem()` del mapa no cubre armas que
   el jugador trae de otro mapa o que se conceden por cheat.
5. **Manifiesto entidad→recursos + segunda pasada**: falta diseñar e
   implementar el manifiesto declarativo/generado y la pasada de servidor
   en `ss_loading` (ver §4.2), incluyendo `MAX_MODELS/SOUNDS/IMAGES=256`
   y compatibilidad de orden de configstrings/saves.
6. **MCMD2**:
   - soldier/infantry/flyer/gunner/flipper y `r_explode`;
   - keyframes periódicos en cook, prewarm de frames/grupos, tamaño de
     pool por modelo;
   - medir con modelos de distinto `num_xyz` (steps no pondera vértices);
   - validar en coop/chase/terceros (player model);
   - no tocar `smoke` por `cold`.
7. **DC-only / hardware**:
   - AICA SRAM: evicción (`AICA_EvictOldestStatic`), re-promoción,
     fallback a `SFXStream`; `SND-LAZY` capturará recargas si ocurren;
   - `sfx_stream.c`: arena 256 KB, 12 slots, 3 voces, evicción LRU;
   - PVR: upload/twiddling de texturas y VRAM (8 MB; 2.3–3.2 MB usados
     en PC logs), hunk (power2 tight), límites de memoria reales;
   - validar que preloads caben en SRAM/hunk/VRAM DC, no sólo en PC;
   - `s_adpcm`: en PC usar `0` para evitar sondeo `.adpcm` inexistente y
     medir WAV directo; en DC dejar `1`/default (ADPCM real).
8. **Instrumentación/observabilidad**:
   - `MLOAD_MAX=512` puede overflow en runs largas/con cheats (visto en
     log previo con `base1`/`base3` a 512 y `OVERFLOW`); decidir subir a
     1024 o separar `loadreport` de runtime;
   - contadores globales `MLOAD-COUNTER` y freeze timers solo con
     `cl_metrics_profiling 1`; `MLOAD-MCMD`/`SND-*` funcionan sin él;
   - `developer 1` activa DPrintf útil (SFXStream, S_RegisterSexed,
     flare, etc.) pero suprime la placa de carga (`cl_screen.c:2045`) y
     puede ensuciar timing; separar run de diagnóstico (developer 1) de
     run de timing (developer 0, sin `log_sync`/serial);
   - `#players/...` en `SND-LAZY` se podría normalizar a ruta real para
     legibilidad;
   - `loadreport` repetido en el mismo mapa acumula contadores (no es
     error, documentarlo).
9. **Otros paths perezosos potenciales a auditar**:
   - `cl_entities.c` `RF_USE_DISGUISE`: `R_RegisterSkin`/`R_RegisterModel`
     de `players/{male,female,cyborg}/disguise.pcx` en primer draw;
   - `cl_view.c`: `crosshair_3d` `models/crosshair/tris.md2` si se activa;
   - `ui_main.c`: preview de modelo/skin/arma en el menú de player setup
     (carga en primer render del menú);
   - `cl_effects.c`: sonidos de muzzle/impacto que coinciden con
     `CS_SOUNDS` del mapa pero pueden faltar en mapas/cheats;
   - `models/objects/laser/tris.md2`: añadido a `weapon_blaster`
     (proyectil de Blaster/HyperBlaster, siempre disponible);
   - `g_items.c`: typo `weapons/machgf3b.wav\`` en precache de chaingun;
   - monstruos/items que aparecen dinámicamente tras `ss_loading`.

---

## 4. Plan de implementación

### Fase 1 — Preloads de bajo riesgo (alto retorno)

Objetivo: eliminar las cargas runtime observadas sin cambiar geometría ni
semántica visual; todo en la ventana de carga del mapa.

1. **Sonidos sexed del jugador** (cliente):
   - en `CL_RegisterSounds()` / `CL_RegisterTEntSounds()` (o helper nuevo
     durante `S_BeginRegistration`), resolver el modelo de
     `CS_PLAYERSKINS` y registrar/cargar los `*` del modelo:
     `jump1`, `fall1`, `fall2`, `pain25_1/2`, `pain50_1/2`,
     `pain75_1/2`, `pain100_1/2`, `death1..4`, `gurp1`, `gurp2`
     (todos los `*` conocidos del jugador; incluir los que no salieron en
     una run concreta).
   - Fallback: si no hay `CS_PLAYERSKINS` aún, usar `male/grunt` y
     re-resolver al conocer el modelo; evitar duplicar `sfx_t`.
2. **Sonidos fijos del jugador/entorno**:
   - `player/lava_in.wav`, `player/drown1.wav`, `player/burn1.wav`,
     `player/burn2.wav`, `items/damage2.wav`, `items/damage3.wav`,
     `misc/menu1.wav`, `misc/menu3.wav` (y `TE_BOSSTPORT`/
     `cl_effects` cuando no vengan por el mapa) en la lista cliente fija
     durante registro.
3. **Modelos/texturas globales**:
   - `blob_shadow`: descartado para precarga; carga al primer draw de
     sombra, es lo primero visible y el coste se acepta.
   - flare/lens: precargar las variantes usadas por el `.flare` del mapa
     (o las 4 `f_flare0..3`/`f_lens0..3` si el coste VRAM es aceptable;
     actualmente `f_flare1`/`f_lens1` pesan 32 KB y se cargan en runtime).
   - `models/objects/laser/tris.md2`: añadido a la precache de
     `weapon_blaster` (proyectil del Blaster/HyperBlaster, siempre
     disponible); antes solo lo precacheaba el soldier.
   - `models/objects/grenade2/tris.md2`: añadido a la precache de
     `ammo_grenades` en `g_items.c`.
   - typo de `machgf3b.wav\`` en `g_items.c`: corregido.
4. **Inventario/armas dinámicas**:
   - planificar preload de armas del jugador (view model, skin/glow,
     proyectil, sprites, sonidos de disparo/hum) al cargar mapa; al menos
     para armas que el jugador conserve entre mapas o reciba por cheat.
   - hasta implementar la solución general, documentar que las runs con
     `give all` no son baseline limpio.
5. **Criterios de aceptación Fase 1**:
   - `loadreport` en `base1/base2/base3` limpio: `SND-LAZY` no debe
     contener `#players/*`, `player/lava_in`, `drown1`, `burn*`;
   - sin `f_flare*`, `f_lens*`, `grenade2` ni `laser` en filas
     posteriores a `MLOAD MAP` (blob_shadow queda aceptado como lazy);
   - verificar memoria (PC primero, luego DC hunk/SRAM/VRAM) y que no
     aumente el tiempo de map load de forma inaceptable;
   - A/B visual nulo (geometría/colores/orden de draw).

### Fase 2 — Manifiesto entidad→recursos + segunda pasada

Objetivo: cubrir clases/variantes presentes en el mapa y futuros assets
sin listas manuales frágiles.

- **Formato fuente**: tabla/manifiesto declarativo (JSON o `.inc`
  generado) indexado por:
  - `classname` de monstruo/entidad (variantes separadas: soldier light/
    normal/ss; compartir modelo y deduplicar);
  - `gitem`/`weapon_*`/`ammo_*` (world model, view model, skins/glow,
    icons, projectile models, sprites, fire/hum/pickup sounds);
  - `player.<model>` (model/skin/weapon models/sonidos sexed);
  - `tent/global` (`cl_tempentities`, `cl_effects`, flares, blob,
    disguise, UI/menú).
- **Generación/auditoría**:
  - escanear literales `SV_ModelIndex/SoundIndex/ImageIndex`,
    `R_RegisterModel/Skin`, `S_RegisterSound`, `R_FindImage`,
    `gameitemlist`, spawn funcs y `cl_effects`/`cl_tempentities`;
  - cruzar con lo observado en instrumentación debug (`SND-LAZY`,
    `MODEL`/`TEX` runtime) para detectar huecos y falsos positivos;
  - overrides explícitos para `va()`, `*`, nombre por skin/modelo y
    strings de `g_items.c`; validar en `mkdc lint` o test.
- **Ejecución**:
  - **servidor**: tras `SpawnEntities()` en `SV_SpawnServer()`, mientras
    `sv.state == ss_loading` (`sv_init.c:436-440`), recorrer edicts
    vivos y registrar solo recursos faltantes de su clase; así entran en
    configstrings iniciales antes del precache cliente.
  - **cliente**: en `CL_PrepRefresh()` antes de `R_EndRegistration()`
    para modelos/texturas globales; sonidos fijos en
    `CL_RegisterSounds()` antes de `S_EndRegistration()`.
  - **no hacerlo después de `R_EndRegistration`/`ca_active`**: sólo
    mueve el hitch.
  - **cuidados**:
    - `MAX_MODELS/SOUNDS/IMAGES = 256`: no reventar slots; preferir
      preload cliente para assets fijos/globales;
    - orden de configstrings y compatibilidad con saves/demos: añadir
      solo nuevos al final de forma determinista; probar save/load;
    - filtrar por `spawnflags`/skill/deathmatch/coop igual que el spawn;
    - no cargar variantes ausentes (p.ej. soldier ss si el mapa no la
      tiene), pero sí incluir clases dinámicas si pueden aparecer;
    - presupuesto de hunk/VRAM/SRAM en DC (`power2`); fallback/aviso si
      no cabe.
- **Inventario/`give all`**: incluir en la pasada una expansión de los
  ítems del inventario del cliente (o lista enviada al cliente antes de
  su precache), sin esperar al primer `ChangeWeapon`/disparo.

### Fase 3 — MCMD2 (decode CPU)

1. Con los datos actuales, priorizar **soldier** (77–87% de steps en
   base1-3), luego **infantry**, **flyer** (backtrack), **gunner**,
   **flipper** (strike) y **r_explode**.
2. Opciones a evaluar con A/B:
   - **keyframes periódicos en cook MCMD2** (reseteo de cadena cada N
     frames) para acotar `steps` de `Resume/Cold` largos;
   - **prewarm** de cabezas de grupo/frames iniciales para modelos de
     alto tráfico (presupuesto de slots/hunk);
   - **pool adaptativo** (`MCMD_POOL_SLOTS`) para modelos con muchas
     instancias (`evict` alto en soldier);
   - validar en SH-4/DC; `steps` no pondera `num_xyz` (soldier 339,
     infantry 350, flyer 335, gunner 484, r_explode 176).
3. Medir también **player model** en coop/chasecam/terceros; en
   primera persona no se dibuja y no explica el primer salto.
4. Mantener `smoke`/`gibs`/`barrels` fuera del foco (steps ~0); no usar
   `cold` como única métrica.

### Fase 4 — Validación DC y cierre

- Recompilar DC debug (`./mkdc dc`) y ejecutar `base1/base2/base3` +
  `mine2`/`strike`/`waste1` con la misma instrumentación.
- Activar/medir:
  - `SND-LOAD`/`SND-LAZY` en DC (SD + AICA); vigilar evicciones
    (`AICA_EvictOldestStatic`, `SFXStream`), `S_EndRegistration`
    resumen SRAM (`developer 1`), `AL_UploadSfx` fallos;
  - `hunk`/`VRAM`/`SRAM` con preloads nuevos; `power2` como caso tenso;
  - `R_MCMDDecode` real SH-4 y `FreezeReport`.
- Usar `logfile 1/2`, `log_serial 0`, `log_sync 0`; separar run de
  diagnóstico (`developer 1`) de run de timing (`developer 0`), y
  recordar que `developer 1` quita la placa de carga.
- Confirmar con `loadreport_save` en SD y `loadreport.py --check` (sin
  `OVERFLOW`).
- Actualizar este plan/estado y documentar en `AGENTS.md` solo reglas
  estables (no inventarios que caduquen).

---

## 5. Protocolo de pruebas / comandos

### PC debug (rápido, funcional)

```bash
./mkdc pc --arch 32            # o 64; recompilar tras cambios
./mkdc runpc --arch 32 -- +map base1 \
    +set developer 1 +set logfile 1 \
    +set cl_metrics_profiling 1 +set s_adpcm 0
```

- Para baseline limpio: **no pulsar `give all`** (revisar
  `bind l`/config; idealmente `unbind l` o configuración limpia).
- Para baseline de campaña: `base1 → base2 → base3`.
- Para sonidos de peligro/armas: `mine2` (lava/burn/death2), `strike`
  (drown/gurp/fall + armas si se usa `give all`), `waste1` (pain tiers).
- Ejecutar `loadreport` después de eventos clave o al final del mapa;
  parsear con `python3 stuff/tools/python/loadreport.py --check
  qconsole.log`; revisar `SND-LOAD`/`SND-LAZY`, `MODEL/TEX` tardíos,
  `MLOAD-MCMD`, `OVERFLOW`.
- `s_adpcm 0` en PC evita el sondeo fallido `.adpcm` (el mirror PC
  sirve SFX en WAV/OGG) y da tiempos limpios; no es necesario para que
  funcione (con 1 también funciona por fallback), y en DC debe quedarse
  en 1/default.

### DC debug (timing/memoria real)

```bash
./mkdc dc                         # debug (PVR+AICA por defecto)
./mkdc cdi --minimal --update-bin # o cdi completo si toca assets
./mkdc rundc --minimal
```

- Run de assets: `developer 1`, `logfile 1/2`, `log_serial 0`,
  `log_sync 0`, `loadreport_save` al final; preferiblemente sin cheats
  para baseline, y runs separadas con `give all`/peligros.
- Run de stutter/timing: `developer 0`, sin serial/sync; usar
  `cl_metrics_profiling 1` solo si se necesitan contadores globales y
  freeze timers (y considerar su coste).
- Revisar `SND-LOAD` vs `SND-LAZY`, `MLOAD-MCMD model=...`,
  `R_MCMDDecode`, `hunk/SRAM/VRAM`, evicciones AICA/SFXStream.

### Escenarios mínimos de regresión

- `base1`: saltar, recibir dolor, lanzar granada de mano, ver flare/lens
  y sombra; sin `give all`; comprobar que no hay `SND-LAZY` de jugador ni
  `MODEL/TEX` fuera del map load (salvo quizá assets legítimos).
- `base2`: `fall2`, dolor, armas del mapa (shotgun/supershotgun/
  machinegun), agua; sin `give all`.
- `base3`: dolor/jump, tipos de monstruo (soldier/infantry/flyer/
  gunner/parasite), ambient; medir MCMD.
- `mine2`/`strike`/`waste1`: lava/burn/drown/gurp, pain tiers, muerte;
  con y sin `give all` separados.
- Coop/chasecam (pendiente): player model visible, `MCMD` del jugador y
  `CS_PLAYERSKINS` de otros clientes.

---

## 6. Estado de verificación y decisiones abiertas

Hecho:
- [x] Instrumentación `SND-LOAD`/`SND-LAZY` y `MLOAD-MCMD` por modelo.
- [x] Parser `loadreport.py` compatible con kinds nuevos y `SND` legacy.
- [x] Varias runs PC debug; baseline limpio base1/2/3 + hazards en
      waste1/mine2/strike.
- [x] Fixes de warnings en `shared.c` y `music_main.c`.

Pendiente / decisiones:
- [ ] Subir `MLOAD_MAX` de 512 o separar reporte (hubo `OVERFLOW` en runs
      largas; la última no, pero el margen es 445/512).
- [ ] Implementar Fase 1 (preloads) con presupuesto de memoria y A/B.
- [ ] Decidir alcance de Fase 2 (manifiesto generado vs tabla C;
      servidor `ss_loading` vs cliente fijo; inventario/`give all`).
- [ ] Implementar/medir Fase 3 MCMD (keyframes/prewarm/pool) y validar
      en SH-4.
- [ ] Ejecutar validación DC debug (AICA/SFXStream/PVR/hunk/SRAM).
- [ ] Documentar normalización de nombres `#players/...` y si se añade
      filtro/etiqueta adicional al reporte.
- [ ] Revisar `cl_effects`/`cl_tempentities`/disguise/crosshair/menu
      previews como casos globales/latentes (`models/objects/laser` ya
      está en la precache de `weapon_blaster`; `blob_shadow` se deja lazy).
- [ ] Confirmar que `s_adpcm`/`developer`/logging no contaminan las runs
      de timing y que los preloads no rompen saves/orden de configstrings.

---

## 7. Referencias rápidas de código

- Sonido: `src/client/sound/sound.c` (`S_LoadSound` l.400,
  `S_RegisterSound` l.784, `S_RegisterSexedSound` l.849,
  `S_EndRegistration` l.939, `S_StartSound` l.1323).
- Métricas: `src/backends/metrics/metrics_load.{c,h}`,
  `stuff/tools/python/loadreport.py`.
- Modelos/MCMD: `src/backends/video/models/models.c`
  (`MCMD_EnsureFrames` l.600, `Mod_LoadMCMD2` l.823), `mcmd2.c/.h`,
  `src/backends/video/pvr/pvr_alias.c`, `gl/gl_mesh.c`.
- Imágenes/modelos: `src/backends/video/refresh/r_image.c` (`R_FindImage`),
  `r_model.c` (`Mod_ForName`, `R_RegisterModel`), `r_mcbsp.c`.
- Flares: `src/backends/video/refresh/r_flare.c`
  (`R_LoadFlareTextures`, `R_FlareLoadSlot`, `R_LensLoadSlot`).
- Blob shadow: `src/backends/video/pvr/pvr_shadow.c`,
  `src/backends/video/gl/gl_main.c`.
- Cliente: `src/client/cl_parse.c` (`CL_RegisterSounds` l.62,
  `CL_ParseConfigString` l.1141, `CL_LoadClientinfo` l.986),
  `src/client/cl_view.c` (`CL_PrepRefresh` l.316),
  `src/client/cl_effects.c`, `cl_tempentities.c`, `cl_entities.c`.
- Servidor/game: `src/server/sv_init.c` (`SV_FindIndex` l.107,
  `SpawnEntities` l.440), `src/game/g_spawn.c`, `g_items.c`,
  `g_weapon.c`, `player/weapon.c`, `player/view.c`, `player/client.c`.

---

## 8. Censo de monstruos por mapa (2026-12-26)

Script reutilizable: `python3 stuff/tools/python/cook/monster_census.py`
(reutiliza el lector MCBSP de `mapbudget.py`; agrupa classnames al modelo
real de `SV_ModelIndex()`; `--all` incluye dm/bench; `--json PATH`).

Campaña: 39 mapas de `gamedata/quake2/baseq2/maps.lst`. Ranking por
apariciones totales de entidad (modelo MCMD/md2 en KB):

| # | modelo | apariciones | mapas | máx/mapa | modelo KB | variantes |
|---:|---|---:|---:|---:|---:|---|
| 1 | soldier | 493 | 24 | 43 (city3) | 324 | ss=174, light=161, soldier=158 |
| 2 | gunner | 214 | 25 | 17 (hangar2) | 196 | gunner |
| 3 | berserk | 145 | 18 | 18 (bunk1) | 267 | berserk |
| 4 | flyer | 134 | 18 | 28 (space) | 111 | flyer |
| 5 | infantry | 134 | 15 | 21 (jail2) | 166 | infantry=132, turret_driver=2 |
| 6 | hover | 88 | 11 | 24 (city1) | 182 | hover |
| 7 | gladiatr | 60 | 16 | 12 (power2) | 107 | gladiator |
| 8 | insane | 60 | 8 | 37 (lab) | 233 | misc_insane |
| 9 | float | 59 | 9 | 12 (city2) | 155 | floater |
| 10 | bitch | 58 | 9 | 11 (city3) | 247 | chick=56, easterchick=2 |
| 11 | parasite | 47 | 8 | 22 (lab) | 125 | parasite |
| 12 | tank | 47 | 17 | 8 (command) | 274 | tank=31, commander=15, eastertank=1 |
| 13 | flipper | 34 | 5 | 14 (strike) | 189 | flipper |
| 14 | brain | 20 | 4 | 7 (lab) | 212 | brain |
| 15 | medic | 15 | 5 | 4 (lab) | 204 | medic |
| 16 | mutant | 15 | 5 | 6 (jail5) | 148 | mutant |
| 17 | boss2 | 3 | 3 | 1 | 388 | boss2 |
| 18 | boss1 | 2 | 2 | 1 | 432 | supertank |
| 19 | boss3/jorg | 1 | 1 | 1 (boss2) | 397 | jorg |
| 20 | boss3/rider | 1 | 1 | 1 (boss1) | 585 | boss3_stand |

No-IA/cuerpos: `deadbods/dude` 245 apariciones en 34 mapas (19,4 KB),
`commandr` 1 en lab. `turret_breach`/`turret_base` son props de torreta,
no monstruos. `monster_jorg` además precachea `boss3/rider` por código
(`MakronPrecache`), no contado como aparición directa.

Notas de prioridad:

- Para **decode MCMD/CPU** y para **preload/pinning de modelos**, el
  primer bloque claro es `soldier` (todos sus variantes comparten
  contenedor). Después `gunner`, `berserk`, `flyer`, `infantry`; `hover`
  y `gladiatr` son buenos por tamaño/frecuencia; `insane` está muy
  concentrado en `lab` (37 de 60).
- Los jefes (`boss1/boss2/boss3`) son pesados y salen en 1–3 mapas: no
  son candidatos a permanentes por frecuencia.
- `deadbods/dude` es barato (19 KB) y aparece en 34 mapas; candidato
  rentable si se hace una zona persistente pequeña, aunque no es IA.
- En DC no se cargan armas de tercera persona (`players/*/w_*`) para
  single-player; no incluirlas en el presupuesto de modelos actual.
- `power2` ronda ~7,8 MB de uso de hunk: medir margen real antes de
  fijar modelos permanentes. Top 5 monstruos suman ~1,06 MB de
  contenedores; top 8 ~1,58 MB (sin contar pools MCMD/estado ni skins).
- Todo esto ordena **frecuencia de carga/uso**; el stutter de gameplay
  de los mapas normales no viene de monstruos ya precacheados al cargar
  el mapa, sino de assets tardíos (sonido jugador, `grenade2`, blob,
  flares) y del coste de decode MCMD en draw.

---

## 9. Pools persistentes de modelos en hunk bajo (2026-12-27)

Implementado y medido en PC (32-bit debug + release). Primera versión:
top 5 monstruos (`soldier`, `gunner`, `berserk`, `flyer`, `infantry`) +
las 11 armas en primera persona (`models/weapons/v_*`) cargadas una vez
al inicio en el prefijo bajo de `hunk_island`; el resto del hunk (mapa,
monstruos no-top, items, etc.) se libera con `Mem_IslandRelease` al
cambiar de mapa. `deadbods/dude` queda fuera.

Cambios:
- `src/common/memory.c` / `memory.h`: `Hunk_SetPreserveMark()`,
  `Hunk_GetPreserveMark()`, `Hunk_ResetMap()` (libera `high` y hace
  `Mem_IslandRelease(hunk_island, mark)`; fallback a clear si falla).
- `src/common/collision.c` (2 sitios) y `src/server/sv_main.c`:
  `Mem_ClearIsland(hunk_island)` -> `Hunk_ResetMap()`.
- `src/backends/video/refresh/r_model.c`:
  - `r_model_pool` cvar (`1` por defecto en PC; `0` por defecto en DC
    hasta validar presupuesto hunk/VRAM; `+set r_model_pool 1` para probar).
  - `Mod_InitPools()` llamado desde `VID_LoadRenderer()` tras `R_Init()`;
    carga los 16 modelos, los marca `persistent` y fija el mark.
  - `Mod_Free()`/`Mod_FreeAll()`/`R_EndRegistration()` respetan
    `persistent`; `R_BeginRegistration()` toca sus `skins`/`glowskins` y
    re-resuelve imágenes si cambió `R_GetImageGeneration()` (vid_restart);
    ya no asume que `mod_known[0]` sea el world model.
  - Comando `modelpool`: estado, mark, uso/capacidad de hunk y modelos P.
- `src/backends/video/refresh/r_cvar.c` / `r_shared.h`: cvar, comando y
  campo `model_t.persistent`.
- `src/backends/video/vid.c`: llama `Mod_InitPools()` tras `R_Init()`.

Mediciones PC 32-bit (config de prueba: `base1 -> base2 -> base3`, 90
`wait` por mapa, `s_initsound 0`; log de debug con `modelpool`):

| | base1 | base2 | base3 |
|---|---:|---:|---:|
| `r_model_pool 0` (hunk usado) | 5160 KB | 6021 KB | 6415 KB |
| `r_model_pool 1` (hunk usado) | 6200 KB | 6613 KB | 7062 KB |
| Diferencia residente hunk | +1040 KB | +592 KB | +647 KB |
| VRAM GL usada (pool 0) | 2,34 MB | 2,78 MB | 3,19 MB |
| VRAM GL usada (pool 1) | 3,14 MB | 3,21 MB | 3,66 MB |
| Diferencia VRAM GL | +0,80 MB | +0,43 MB | +0,47 MB |

- Carga inicial de pools: **16/16** (5 monstruos + 11 armas),
  **+1690 KB** de hunk, **22 ms** (debug 32-bit, primer arranque de la
  sesión); mark estable en **1690 KB** en todos los mapas.
- La diferencia por mapa es menor que 1690 KB porque cada mapa ya carga
  por sí mismo parte de esos modelos (solapamiento).
- `modelpool` tras `vid_restart` en `base2`: mark sigue en 1690 KB, 16
  modelos P, hunk 6614 KB, sin errores (imágenes re-resueltas).
- Release 32-bit en `base1`: mismo mark (1690 KB) y hunk 6200 KB; sin
  errores.
- No se probó aún en DC hardware/emulador; por eso `r_model_pool` queda
  opt-in allí. Queda pendiente medir el impacto en VRAM/skins PVR y el
  presupuesto de `power2` con el pool activo.

Comando debug `mem_reset` (menú `mkdc_dev.menu` → "mem reset peaks"):
re-baseline `Peak Zone/Hunk/Global` a uso actual, `Peak GameStack` al
high-water actual y `Peak KOS sbrk` al `sbrk(0)` actual. No confundir
con `metrics_reset` (timers/gauges del subsystem metrics, no toca
`mem_peaks`).

Logs temporales de la prueba guardados fuera del árbol:
`/tmp/opencode/qconsole-model-pool-disabled.log`,
`/tmp/opencode/qconsole-model-pool-enabled-vidrestart.log` (el
`qconsole.log` original se restauró desde
`/tmp/opencode/qconsole-before-model-pool.log`).

---

## 10. Sonido: pools persistentes, fix de ahogo y cvars (2026-12-27)

Decisiones aplicadas:

- **Permanentes:** menú/VMU (`misc/menu1/2/3`), hazards fijos
  (`player/lava_in`, `player/burn1`, `player/burn2`), sonidos sexed del
  **modelo de jugador activo** (19: death/fall/gurp/jump/pain/bump1/drown1),
  40 sonidos de armas (todo `sound/weapons/` menos `sshotr1b`) y 12 de
  items (`sound/items/` menos `respawn1` de multijugador y `protect3`
  sin referencia). Total medido: **77 ficheros**, ~391.904 B alineados
  a 32 B (**382,7 KiB** de SRAM); `drown1` sale de `players/male`, no del
  `player/drown1` genérico.
- **No permanentes:** monstruos, ambiente, mapas, `items/respawn1`,
  `items/protect3`, `weapons/sshotr1b`, sonidos de expansión ausentes
  (`disint2`, `nail1`, `plasshot`, `rippfire`, `shotg2`).
- **Cadena sexed corregida** (`S_RegisterSexedSound`): modelo activo →
  `players/male/<mismo sonido>` → copias legacy `sound/player/male` →
  fallback genérico `sound/player`. Un modelo mod sin sonidos (ej. `alien`)
  usa el male de cada sonido y no se queda mudo en jump/fall/bump/drown.
- **Pin de sonido:** `sfx_t.persistent`; precarga fija en `S_Init()`;
  conjunto sexed del modelo activo al inicio de `CL_RegisterSounds()`
  (antes de los sonidos del mapa, solo si el modelo cambió); `S_FreeAllSounds`,
  `S_EndRegistration` y `AICA_EvictOldestStatic` los respetan; `S_Shutdown`
  los libera. `S_FreeAllSounds` recorta `num_sfx` sin perder los pinned.
- **Fix de ahogo:** `*drown1.wav` añadido al precache sexed de `g_spawn.c`;
  la rama mortal de `P_WorldEffects` encola `current_player->sounds =
  SV_SoundIndex("*drown1.wav")` antes de `T_Damage`, de modo que
  `player_die()` no lo sustituye por `*deathN` y `P_DamageFeedback`
  reproduce drown1 en `CHAN_VOICE` al final del frame.
- **Nuevos cvars:** `g_land_sound` (`0` off, `1` land1+bump1 simultáneo,
  `2` bump1 retardado ~120 ms; default 1) en `CL_EntityEvent(EV_FALLSHORT)`;
  `g_railgun_reload_sound` (default 1) reproduce `weapons/railgr1a.wav`
  200 ms después del disparo de railgun en `CHAN_AUTO`, para no pisar
  el muzzle flash `railgf1a` del cliente en `CHAN_WEAPON`.
- **Precache:** `*bump1.wav`/`*drown1.wav` en `g_spawn.c`;
  `weapons/railgr1a.wav` en la lista de `weapon_railgun`; corregido el
  typo ``weapons/machgf3b.wav` `` de chaingun y añadido
  `models/objects/grenade2/tris.md2` a `ammo_grenades`.

Verificación PC 32 debug con sonido activo (OpenAL null driver):
`Sound pool: 58 fixed persistent sounds loaded` al iniciar; primer mapa
`Sound pool: 19 persistent player sounds for model 'male'`; `base1`/`base2`
con `MLOAD-SUMMARY KIND=SND-LAZY count=0` y sin errores de carga; los
sonidos fijos/sexed no vuelven a aparecer en `SND-LOAD` al cambiar de mapa.
Pruebas runtime con gdb en `base1` (PC debug 32):
`player_die` conserva `sounds` en la rama mortal de ahogo y el cliente
recibe `*drown1.wav` por `CHAN_VOICE` (sin `*deathN`); `EV_FALLSHORT`
dispara `player/land1.wav` (`CHAN_AUTO`) + `*bump1.wav` (`CHAN_VOICE`) con
`g_land_sound 1`; un disparo de railgun con `g_railgun_reload_sound 1`
emite `GAME_StartSound` con `timeofs=0.2` en `CHAN_AUTO` y el cliente recibe
`weapons/railgr1a.wav` sin cortar `weapons/railgf1a.wav` (`CHAN_WEAPON`).
Pendiente validar en DC: presupuesto SRAM real tras streams/AICA y el
comportamiento de audio en hardware (compilación PC debug/release y lint OK;
no hay toolchain SH-4 local para comprobar `aica_dc.c`/DC-only).
