# PLAN: mejoras Makroncast desde SH4DER-PVR (investigación 2026-11-29)

> Estado: plan de investigación, pendiente de validación en HW real.
> Alcance: solo renderer PVR nativo + SH-4. GLdc/GL solo donde se indique.
> Regla legal (SH4DER-PVR `LICENSE` + `AGENTS.md`): **usar como librería + crédito
> en CREDITS/notices en el mismo cambio**. Prohibido copiar, portar, traducir o
> "reimplementar desde memoria" sus rutinas (cuenta como derivado). Prohibida su
> venta standalone; permitido en juegos comerciales como Makroncast.

Referencia externa: `/home/daniel/Documents/projects/reference/SH4DER-PVR/`
(wiki = hardware ledger con ~280 hechos MEASURED en una consola real).

## 0. Contexto y decisiones ya tomadas

- Makroncast ya cumple la "regla SH4ZAM": `arch_sh4.h:27-51` mapea
  `DotProduct/sqrtf/fabsf/Vector*` a `shz_*`, exige SH4ZAM ≥ 0.10.0, y
  `pvr_backend.c:136-148` re-afirma `FPSCR.PR=0` cada frame con contador.
- Envío al TA por store queues (`pvr_backend.c:35` `dma 0`), sin DMA de vértices.
  Orden de listas `OP → TR → PT`, apertura perezosa
  (`pvr_main.c:241-306`, `pvr_backend.c:152-181`).
- Sin render targets: no hay `pvr_scene_begin_texture` en ningún sitio y
  `R_GetScreenPixels` es un stub vacío (`pvr_image.c:113-118`).
- Sin mipmaps en PVR: todo bilinear/point (`pvr_context.c:91-93`).
- Clipper near-plane obligatorio con submit terminado en EOL
  (`pvr_clip.c:108-180`).
- Existe `pvr_stats` (`display/metrics_pvr.c`, solo `_debug`): publica
  `frame_last_time` (PVR real) vía `pvr_get_stats` — es la base de toda medición.
- Binario DC de referencia: `gamedata/quake2/makroncast_dc_pvr_aica_debug.bin`
  (~1.1 MB). Set P0+P1 estimado en ~25–45 KB `.text` (~3 %).
- **Sweep sh4zam 0.11 ya aplicado (30-nov-2026, `ca7df608`, plan propio en
  `IA/plan-sh4zam-0.11-sweep.md`)**: FSRRA+Newton en clipper/transform/dlights,
  MVP world/gun alineados a 32 B (`store_aligned32_4x4`), `AngleVectors2` en
  float. P1–P5 aplicados; **pendiente su protocolo de medición promediada**
  (5× `metrics_dump`, `R_AliasXform` como control). Este plan no duplica ese
  trabajo: lo referencia y lo da por prerrequisito donde solapa (§7).
- Existe `IA/mapload-plan.md` (tiempos de carga en GD-ROM real): complementario.
  Interacción: el bake AO en carga (§5, 254 ms/2142 vértices) compite con el
  presupuesto de carga — si 4.1 avanza, medir dentro de su protocolo.

## 1. Fase 0 — Instrumentación y baseline (1 sesión HW, sin cambios de código salvo cvars)

1.1 Build `_debug` + serial (`WITH_SERIAL=yes`). Escenas de referencia fijas
(pasillo largo con suelos en rasante, zona abierta con dlights, zona con agua;
fijar `r_dynamic`, `r_shadows`, resolución).
1.2 Tabla baseline por escena: wall-time del frame vs PVR `frame_last_time`
(`pvr_stats`) + fps.
1.3 Lectura del gap: si wall − PVR cuantiza en escalones ~10 ms → hay wait
dormido (ledger PVR-117) → priorizar 2.1. Si coinciden → el frame es trabajo
real, ir a 2.2+.
*Done*: tabla baseline archivada en este plan (añadir anexo con números).

## 1b. Fase 0b — Medición de cargas (texturas / modelos / mapa)

Población completa, sin cherry-picking: medir durante
`R_BeginRegistration → R_EndRegistration` de un mapa pesado (base1). Una
corrida = censo completo (mundo + skins + pics).

### Protocolo

- Build `_debug` + serial. Reboot entre corridas (**3 corridas**, no 5: en
  GD-ROM cada una duele), mismo mapa. Opcional 4ª sin reboot para cuantificar
  caché FS.
- Columnas por asset: `nombre | bytes | ms | KB/s`, ordenada por ms y por ms/KB.
- Reporte por categoría (texturas, modelos): **min/prom/max + identidad del min
  y del max + total ms + nº assets + peor KB/s**. El max en ms dice qué se
  siente; el peor KB/s dice qué arreglar.
- Mapa: un número titular (`map x` → primera imagen) + desglose por fases
  reutilizando `IA/mapload-plan.md` (CM_LoadMap server, SpawnEntities,
  `S_EndRegistration`, `R_BeginRegistration…End`).

### Instrumentación mínima

- Tabla estática debug-only (2048 entradas `{nombre, bytes, us}`),
  alimentada en 6 puntos: dispatch de `R_FindImage` (`refresh/r_image.c`),
  `LoadPVR`/WAL (`textures/pvr.c`, `pvr/pvr_image.c`), `Mod_ForName` + primer
  decode MCMD (`refresh/r_model.c`, `models/mcmd2.c`), `S_LoadSound` en
  `S_EndRegistration` (`client/sound/sound.c`, solo cargas frescas; bytes =
  tamaño del buffer backend, 0 en builds SDL), secciones MCBSP
  (`MCB_*` en `refresh/r_mcbsp.c`: una fila por sección con sus bytes) y
  bake de lightmaps (`LM` en `MCBSP_LoadFaces`: bake+seal, ms sin bytes).
  **Volcado único** con `Com_Printf` en `R_EndRegistration` (nunca print por
  asset en el path).
- Ventana: `MLOAD_Reset` en los dos sitios de precache (antes de
  `CL_RegisterSounds`, para que las filas SND sobrevivan) ..
  `MLOAD_FinishMap` en `R_EndRegistration`. El titular MAP cubre
  sonidos+refresh; `snd_restart` fuera de carga solo añade sonidos nuevos.
- Primero solo total por asset; fases read/decode/upload solo en el peor
  offender (twizzle a VRAM vs read GD-ROM compiten como hipótesis).
- Modelos: separar carga (`Mod_ForName`) del primer decode MCMD — el pool
  difiere el coste al primer uso y el número conjunto mentiría.

### Contras (leer antes de medir)

1. **Efecto observador (el importante)**: se mide en `_debug` (sin `-O2`),
   con tabla extra y salida serial — todo eso ralentiza lo que se mide. Los
   rankings relativos valen; los absolutos llevan este sesgo. Mitigación:
   volcado único al final (cero prints en el path caliente), tabla acotada, y
   **un número de control en build release sin instrumentar** (solo total de
   carga) para calibrar el sesgo.
2. MCMD miente si se mide solo `Mod_ForName`: el decode va al primer uso
   (ver instrumentación).
3. Frío vs caché: el protocolo exige reboots; la iteración es lenta por
   diseño. No "optimizar" midiendo en caliente.
4. Un mapa no representa todos: base1 (pesado) + uno ligero como segundo punto.
- *Done*: log serial → script parser → tabla anexada a este plan.
- **Temporalidad = desactivación, no borrado**: toda la instrumentación
  device-side vive en `backends/metrics/metrics_load.{c,h}` (añadido a
  `METRICS_OBJS_`, vacía en release) y los callsites van envueltos en
  `#if ENABLE_METRICS` (en release son no-ops). En release hay **cero rastro
  en binario** sin borrar nada. El trabajo se hace en rama `medicion-carga`;
  a master solo se mergean números/decisiones. El parser python (host-side)
  se conserva siempre. Al cerrar Fase 0b (hito M5) se verifica el binario
  release sin rastro; el código queda desactivado por build, no se elimina.
  Implementado: `loadreport` (consola/serial, tabla completa),
  `loadreport_save` (tabla completa + resumen a VMU `MKLOAD`, espejo en
  consola), entradas en `mkdc_dev.menu > diagnostics`, parser
  `stuff/tools/python/loadreport.py` (acepta filas con/sin t0 + waterfall
  con tiempos exclusivos).
  Implementado (2ª oleada): columna t0 por fila (offset desde Reset, sin
  cambios en callsites) + waterfall en el parser con tiempos exclusivos.
  3 corridas base1 archivadas (~93.8 s, ±1 %, determinista). Waterfall del
  primer run con t0: sniff 0–2 s, **silencio 2–75 s**, SND 76–78 s, mundo
  78–87 s (MCB+TEX anidados dentro), LM bake + entidades 85–87 s, sky/endreg.
  Implementado (3ª oleada): los 3 hooks PHASE previos estaban en la rama
  `Argc<2` de `CL_Precache_f` (solo demos viejas, nunca corren en `map`);
  reubicados al path real en `cl_download.c`: `phase:cmclient` (CM lado
  cliente, 0 ms: comparte hunk con el servidor), `phase:texcheck` (loop WAL
  por texinfo: **73.4 s en frío / 0.2 s en caliente, 637 checks**),
  `phase:sounds`/`phase:refresh`. Añadidos breadcrumbs de entrada de sección
  (`phase:at-models/sounds/images/skins/env`, t0 puro) + contadores
  `TEXCHECK_ONE/N` y `FS Open/Seek/Read Time` para la siguiente corrida.
  Hallazgo run10: `texcheck` 73 s → 0.2 s (caché FS: 115 ms → 0.35 ms por
  open), pero el MAP no bajó: hay 73 s de silencio [2 s, 75 s] SIN filas.
  Añadido `phase:envcheck` (único código sin instrumentar en el hueco) +
  contador `DLCALL_N` (detector de re-entradas): 1 = pasada única. Hallazgo del
  primer waterfall (run t0): **73.4 s exclusivos en `phase:texcheck`** (79 %
  de la carga): el loop `textures/<name>.wal` vía `CL_CheckOrDownloadFile`
  con 0 downloads. Añadidos contadores `FS Open/Seek/Read Time` (ya
  existían en `fs_api.c`) + `TEXCHECK_ONE/N` por check para diseccionar el
  mecanismo en el próximo run. Run8+emu lo sentenciaron: sin hueco en
  emulador (5.5 s) = latencia de almacenamiento, no lógica; `DLCALL_N == 1`
  = pasada única.
  FIX IMPLEMENTADO (no solo medición): el loop WAL se salta cuando hay
  servidor local (`!Com_ServerState()` en el gate del while): comparte
  nuestro FS, un miss de cliente es igualmente miss de servidor y ninguna
  descarga podría tener éxito. Servidores remotos intactos (el loop corre
  igual). El avance de `precache_check` está fuera del gate: la state
  machine no cambia. **VERIFICADO EN HW FRÍO: `phase:texcheck` 73 s → 0 ms,
  MAP 92.7 s → 19.5 s (−79 %). Todas las categorías intactas
  (107 MODEL / 232 TEX / 111 SND / 12 MCB); `phase:envcheck` 31 ms
  (inocente), `DLCALL_N == 1`.**

### Reporte en HW real (contra estructural)

- PC tiene consola + `qconsole.log`; emulador tiene terminal + teclado
  emulado; **en HW real no hay consola, ni export de `.log`, ni dcload**.
  Único canal: la VMU como sneakernet (fichero de texto → DreamShell → SD).
- Consecuencias de diseño (no opcionales):
  1. **Agregar en el dispositivo, volcar casi todo.** La tabla cruda por
     asset + resumen van a `MKLOAD` (payload hasta 90 KB, ~181 bloques;
     deja espacio en A1 para la config de DreamShell; trunca con gracia si
     se supera). Cabe en una VMU dedicada; las partidas viven en otra tarjeta.
  2. **Reutilizar el path de escritura existente** (`vmufs_write` + chequeo
     `vmufs_free_blocks`, `sv_savevmu.c:454-488`): nombre corto distinto de
     los slots de guardado (p.ej. `MKLOAD`, 0 iconos — VMS válido sin iconos),
     `VMUFS_OVERWRITE` para no fallar en tarjeta casi llena, y jamás tocar
     `SLOT0-7`. Fallo de escritura = mensaje, nunca fatal.
  3. **Disparo por menú, no automático**: entrada en `mkdc_dev.menu`
     ("Save load report", conmutable en vivo como el resto de hooks — el
     usuario no puede tipear). Nada de writes sorpresa a la tarjeta.
  4. **Canal espejo en pantalla**: el mismo resumen se imprime por pantalla
     al generarlo (foto como backup si falla el paso VMU→SD, estilo
     result-pages de SH4DER).
- Extracción documentada: gestor de VMU de DreamShell → copiar `MKLOAD` a SD
  → el parser del §1b acepta ese `.TXT` igual que el log serial. Verificar una
  vez que DreamShell lista ficheros VMS sin icono.

## 2. Fase 1 — Quick wins (1–2 tardes, sin librería o con uso mínimo)

### 2.1 Waits polleados — ganancia potencial mayor (hasta ~10 ms/frame, PVR-117)

- `PVR_BeginFrame` bloquea en `pvr_wait_ready()` (`pvr_backend.c:126`); el
  `pvr_scene_finish` de `PVR_EndFrame` no espera, el stall cae en el frame
  siguiente.
- Cambio: variante polleada del wait con cvar de reversión. Solo si Fase 0
  confirma el stall.
- Matiz del ledger: en su town el poll no ayudó (wait infrecuente) y una ruta
  empeoró 3 ms (PVR-136) → medir propio, no asumir.
- *Done*: wall ≈ PVR en las 3 escenas, o documentado por qué no.

### 2.2 Capar solape translúcido (PVR-009: 256 tris en 1 tile = 6.4 ms; repartidos = 82 us)

- Con `r_dynamic 2` (blob aditivo, `pvr_surf.c:858-939`) + flares
  (`pvr_flare.c:135-278`) + partículas (`pvr_particle.c:66-127`), Q2 apila
  translúcido en pocos tiles.
- Cambio: tope de partículas/flares visibles solapados + esparcir emisores;
  extender la idea del pool de prioridad de `r_shadows.c:138-240` a partículas.
- *Done*: conteo de quads TR/frame por escena + sin regresión visual.

### 2.3 Contar TA por frame + SHED al 90 % (robustez, KOS PR #1375)

- El búfer de vértices TA es fijo; desbordarlo corrompe el display list en
  silencio. Receta del ledger: estimar por frame y soltar lejanos al 90 %
  (su `demo/psm/psm_send.h:17-21,45`). `pvr_stats` ya expone `vtx_buffer_used`.
- *Done*: ningún frame supera el 90 % en las 3 escenas.

## 3. Fase 2 — Integración como librería (por módulo, cada uno con su crédito)

Orden sugerido por ratio ganancia/esfuerzo. Cada módulo: enlazar su `.c` (o
header-only), tunear con sus macros `SH4DER_*`, medir antes/después en Fase 0.

### 3.1 `guard` — primero (corrección HW, ~100 B, 0 RAM/VRAM)

- `sh4der_tri_area_ok` + `sh4der_poly_hdr_ok` en emisores propios (flare, blob,
  partículas, warp, sky). Evita líneas brillantes y cuelgues que el emulador
  perdona (PVR-080/081).
- *Done*: compila en ambas rutas (host = no-op verificado: `lens.o` de 32 B),
  sin cambios visuales en PC.

### 3.2 `pvrx` — con 2.1 (~4–6 KB `.text`, 0 RAM/VRAM)

- Capa sobre el driver KOS (sin fork): waits polleados, contadores de error TA,
  descarga PVR-DMA de VRAM a RAM, revisión Holly. v0.05 sin rodar como capa →
  adoptarlo es también validarlo; reportar de vuelta si procede.
- *Done*: sustituye la medición ad-hoc de 2.1; contadores TA visibles en debug.

### 3.3 `pool` + `softfade` (header-only, bytes por call-site, 0 VRAM)

- `pool`: fans con alpha por vértice para pools de lámpara y blob shadows
  (disco/elipse/haz); `reach` limita por distancia (fill es el coste).
- `softfade`: apaga halos/pools/haces junto a paredes/planos conocidos sin
  depth-read. Encaja con `r_shadows.c` + `pvr_shadow.c:30-63` actuales.
- *Done*: blobs/pools con fade por distancia, sin regresión en `r_shadows 2`.

### 3.4 `fakeaf`-bias en suelos (header-only, sin pases ni VRAM extra)

- `faf_bias_code(ndv)` por polígono de suelo + batch por código. Medido:
  bias 7.2 ms vs bilinear 6.17 vs trilinear 9.44 (PVR-180). Solo bias; los
  rangos con copias estiradas (+112 KB) quedan fuera.
- *Done*: comparativa fotografiada con/sin en pasillo en rasante; el nivel que
  elige el PVR queda como OPEN (no se puede leer de vuelta).

### 3.5 `lens` + `torch` (post-FX baratos, ~7–12 KB `.text`, 8 KB VRAM)

- `lens`: vignette + grano de media neutra, sin frame-read (tile 64×64 = 8 KB).
- `torch`: hotspot radial + curva de fog hacia negro, con histéresis por
  oscuridad. Ojo: con AA2X, escalar x exactamente una vez (VID-010).
- Sinergia (28-nov-2026, `70e1fe2b`): draws 2D ya van sin depth-test, con
  painter's order por envío (paridad GL) — el modelo de dibujo que `lens`
  necesita ya está en su sitio.
- *Done*: toggles en `mkdc_dev.menu` (conmutables en vivo, sin rebuild).

### 3.6 Partículas: `spark` + `motes` (~3–5 KB `.text`, ~4 KB RAM, ~3.5 KB VRAM)

- `spark`: pool fijo de 24 quads aditivos (flash/tracer KEEP nunca desalojados
  por sparks plainos) → `pvr_particle.c`. `motes`: polvo/brasas stateless por
  hash (slot, tiempo), tope 96–128, punch-through.
- *Done*: tope de quads/frame respetado;мотр: sin regresión con `r_dynamic 2`.

### 3.7 `bloom` de malla (solo mates, ~6–9 KB, 0 VRAM)

- Cinta + disco de 24 tris por blade/pickup + anillos para sol/lámparas.
  El que dibuja es el caller (nuestro TR aditivo). El `glow` de pantalla
  (17+17 KB, 1–3 capas ≈ 3–9 ms) queda descartado.
- *Done*: pickups/muzzle con halo sin capas fullscreen.

### 3.8 `fault` (~2–4 KB, ~3 KB RAM)

- Pantalla de crash (registros, llamadas, breadcrumbs) sobre framebuffer.
  Sin toolchain DC en el contenedor, es el único diagnóstico post-mortem en HW.
  PROTOTYPE upstream (sin captura real aún) → adoptarlo es validarlo.

## 4. Fase 3 — Evaluación con número (no comprometido)

- **4.1 AO horneada en el cooker** (`cook --mcbsp` / idea `aobake`/`aomesh`:
  1 byte/vértice, gratis en frame; bake 254 ms/2142 vértices medido). Concepto
  a reimplementar en el cooker, **no** código del engine (límite legal).
- **4.2 `uvwarp` para agua** (tabla 64×16 = 2 KB, lectura bilineal por vértice):
  distorsión real donde hoy solo hay scroll UV (`pvr_warp.c:150-168`).
- **4.3 `pl4nar` solo para agua emblemática** (target 256×128 = 64 KB): su mirror
  costó 41 ms SH-4 en su demo (PVR-160) → medir antes de comprometer.
- *Done por ítem*: prototipo + números; go/no-go explícito.

## 5. Explícitamente fuera

- `psm` ruta B (mapa de profundidad en SH-4: 40–44 ms en una town, PVR-112/113).
- Post-FX multicapa (`glow`/`warp`/`ca`/`trail`/`focus`): cada capa fullscreen
  640×480 = +3.1 ms (PVR-002); `trail`+`ca` incompatibles (un registro stride,
  VID-003). Frame-textures de 160–640 KB fuera de presupuesto 8 MB.
- `bump` multipase (hasta 8 draws/celda, 36 KB mapas), `cloudvolume`
  (14–22 ms CPU estimados).

## 6. Presupuesto total del plan

| Fase | `.text` est. | RAM | VRAM |
|---|---|---|---|
| 1 (sin librería) | 0 | 0 | 0 |
| 2.1–2.3 (`guard`+`pvrx`) | ~5 KB | ~0 | 0 |
| 2.3–2.4 (headers) | ~0 | 0 | 0 |
| 2.5 (`lens`+`torch`) | ~7–12 KB | poco | 8 KB |
| 2.6 (`spark`+`motes`) | ~3–5 KB | ~4 KB | ~3.5 KB |
| 2.7 (`bloom`) | ~6–9 KB | 0 | 0 |
| 2.8 (`fault`) | ~2–4 KB | ~3 KB | 0 |
| **Total Fase 2** | **~25–45 KB** | **~8 KB** | **~12 KB** |

Sin toolchain DC aquí: el número exacto lo da `make dc` + `sh-elf-size`
en la máquina con KOS.

## 7. Riesgos y mitigaciones

- **KOS de Makroncast ≠ KOS del ledger** (`tilecut_find` lee las tablas de un
  commit concreto; no se usa hasta Fase 3). Mitigación: revalidar versiones.
- **`pvrx`/poll sin ganancia** (precedente PVR-136). Mitigación: cvar de
  reversión + medición Fase 0.
- **Deriva legal**: cualquier "inspiración" cercana a reimplementación viola sus
  términos. Mitigación: solo enlazar; ideas propias (4.1) diseñadas desde cero
  sobre nuestras necesidades (MCBSP), sin mirar su implementación.
- **Mediciones en 1 sola consola** (todo su ledger). Mitigación: nuestros
  números mandan; los suyos son hipótesis de partida.
- **Convención de nombres**: el sweep vive en `IA/plan-sh4zam-0.11-sweep.md`
  (minúsculas) mientras este y otros usan `PLAN-*`. Housekeeping menor:
  unificar cuando se archive uno de los dos.

## 8. Hitos

- [ ] M0: baseline Fase 0 archivada.
- [ ] M1: Fase 1 completa (waits + solape + TA) con deltas medidos.
- [ ] M2: `guard` + `pvrx` enlazados con crédito en CREDITS.
- [ ] M3: 1 efecto visible (`lens` o `bloom`) conmutable desde `mkdc_dev.menu`.
- [ ] M4: decisión go/no-go por ítem de Fase 3.
- [ ] M5: Fase 0b cerrada con binario release verificado sin rastro
  (instrumentación desactivada por build, no eliminada).
