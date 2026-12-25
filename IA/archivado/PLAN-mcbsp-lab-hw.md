# PLAN: lab de MCBSP / mundo PVR en HW real (mapas + texturas + glow + lightmaps)

Fecha: 2026-12-21.
Estado: propuesta de diseño; no implementado todavía.
Objetivo: medir en Dreamcast real (y Flycast para iterar) **solo el mundo
BSP** del renderer PVR, con los assets reales del mapa, para descomponer el
coste de CPU/TA y poder A/B prototipos de mundo antes de portarlos al engine.

## 0. Por qué ahora

Los logs `logs/MKMETR00.TXT` / `MKMETR01.TXT` y `SDLOG.TXT` dejan el cuello
bastante claro:

- `base1` (`ent=8 dl=0 part=32 marked=0`): `reg=30.6 ms`, `rnd=18.5 ms`,
  `frame=33.3 ms` (30 fps).
- `POWER2` (`ent=28 dl=0 part=0 marked=0`): `reg=44.5 ms`, `rnd=24.8 ms`,
  `frame=50.0 ms` (20 fps).
- `PVR_ErrTotal == PVR_ErrISP` (100 / 928), sin `STRIP_HALT`, `INPUT_ERR`,
  `OPB_OUTOFMEM`; `vtx=280/437 KB` (max 311/539) con buffer de 1 MB:
  `PVR_TAHot()` (umbral 80 %) **no se activa**.
- VRAM holgada: 2.12 / 3.01 MB de 8 MB; `VRAM_Over=0`; `allocs=255/301`.
- Memoria del engine en `SDLOG`: `zone=2472/2560 KB`, `global=489/512 KB`,
  `hunk=10323/10842 KB` (mapa + modelos).
- Los snapshots FRZ no traen timers por subsistema porque
  `cl_metrics_profiling` estaba apagado; solo hay gauges PVR y contexto de
  escena. No se puede separar mundo de entidades/HUD/pases sin más datos.

Lo que falta medir es cuánto de `reg` es el mundo y cuánto pesa cada pase
(`base`, multiply de lightmap, glow, agua, etc.), y poder probar allí lista
compacta de superficies, hoist de fans, prefetch, agrupación de glow, etc.

Labs existentes y su papel:

- `stuff/experiments/mcbsplab/`: viewer PC SDL/GL de `.mcbsp` + marcado de
  caras fusionables. Su `load.c` sirve como parser/validador de MCB1, no es
  un lab de HW.
- `stuff/experiments/pvrlab/`: lab HW de modelos (MD2/MCMD2), skins, glow,
  HUD y TA. Aporta el patrón de captura/reporte SD/estados, pero usa otra
  config PVR (2 MB, DMA opcional) y empaqueta modelos, no mapas.
- `stuff/experiments/mcmd2lab/`: spec/encoder/decoder/verify + viewer PC.
  Patrón de separación host (spec/verificación) y runtime.

## 1. Alcance

Dentro:

- Cargar y renderizar el **mundo BSP real** de al menos 3 mapas pesados:
  `base1`, `power2`, `security`.
- Geometría (superficies/polys), texturas reales (`.pvr`), glow de mundo
  (`_glow.pvr`), sky (si el mapa lo trae), agua/warp, superficies
  transparentes (TRANS33/66).
- Pass de lightmap estático (multiply) y **lightmaps dinámicos/anima­dos**
  (estilos de luz + atlas dinámico), con control determinista para
  gatillar y resetear la animación.
- Emisores actuales del engine y variantes A/B de mundo: strip convexo,
  fan, clip near-plane, replay/lista compacta, hoist de pantalla, prefetch,
  cacheo de clip, agrupación de glow, etc.
- Medición de carga/streaming separada del bucle de frame.

Fuera (en esta fase):

- Servidor, entidades/modelos animados (alias/MCMD), viewmodel, HUD/UI,
  partículas, flares, audio, red, save/VMU, ramcast/zone del engine.
- Q3 dlights / dlight atlas: en los logs `dl=0 marked=0`; se puede dejar un
  flag reservado, pero no es prioritario para el primer objetivo.
- Reproducir toda la lógica del juego (triggers de estilos, luces de
  entidad, etc.); los estilos de luz se simulan con la tabla stock y
  patrones deterministas.

## 2. Decisión de assets: binario pequeño + datos externos

Los mapas reales **no van dentro del ELF**. El lab debe ser un binario
pequeño con un gestor mínimo de assets cargados de SD (HW real) o de un
paquete/ruta configurable (emulador).

Tamaños de referencia: `base1.mcbsp` 2.6 MB, `security.mcbsp` 2.2 MB,
`power2.mcbsp` 3.8 MB. El hunk de 10.3 MB de `POWER2` incluye mapa +
modelos; sin modelos/servidor/sonido/etc. el lab tiene margen en 16 MB.
Las texturas/glow suben a VRAM (8 MB) y solo necesitan un scratch de carga
en RAM.

Propuesta de bundle:

```
/sd/quake2/bsplab/
  manifest.txt                  (lista de mapas, hashes, versiones, vistas ref)
  maps/base1.mcbsp
  maps/power2.mcbsp
  maps/security.mcbsp
  maps/base1.meta               (texturas/glow/sky/estilos/vistas del mapa)
  maps/power2.meta
  maps/security.meta
  tex/.../*.pvr                 (solo las referenciadas; deduplicadas)
  glow/.../*.pvr
  lm/...                        (si se precocina algo de lightmap; ver §5)
```

Alternativa recomendada para SD real: **un único `.pak`/TOC propio del lab**
(entradas `nombre, offset, tamaño, hash`) generado por una herramienta host.
Ventajas: menos `open/stat` en FAT, carga reproducible y copia simple a la
tarjeta. El TOC no tiene que ser el `pak0.pak` del engine; basta un formato
mínimo del lab.

- El extractor host parte del mirror real (`gamedata/quake2/baseq2`,
  `.mcbsp` + `.pvr` cocinados), saca los nombres de `texinfo`, variantes de
  `R_TextureAnimation` (+0/+1…), glow según allowlist/`glow.list`, texturas
  de sky, y emite el `.meta` y el bundle.
- `security`, `power2`, `base1` se pueden cargar en caliente sin recompilar
  ni reiniciar. Al cambiar de mapa: liberar arena del mapa anterior y
  reciclar/liberar VRAM de sus texturas/glow; el caché de texturas
  compartidas entre mapas es opcional y debe reportarse aparte.
- En HW real se lee de SD; en Flycast se puede usar la misma ruta SD o el
  paquete montado en CDI/directorio. Si no hay datos, fallback a error claro
  por consola/serial; opcionalmente una escena mínima embebida para debug.
- El reporte debe incluir nombre de mapa + hash del `.mcbsp` + hash/versión
  del bundle, para que `BSPLABnn.TXT` no sea ambiguo.

## 3. Arquitectura del lab

- Binario standalone tipo `pvrlab`: sin Quake runtime, sin ramcast, sin
  red/audio/server, allocator propio/arena fija.
- **Config PVR de producción por defecto**: SQ (`dma_enabled=0`),
  `strip_len=6`, vertex buffer 1 MB, OPB 16, overflow 4, 640×480. El 2 MB y
  el DMA de `pvrlab` quedan como flags opcionales, no como default.
- Arena de mapa dimensionada para el mayor (`power2`): cargar secciones
  MCBSP, expandir arrays; sin modelos. Reportar `arena_used/peak`, OOM y
  `VRAM used/peak`.
- Loader mínimo con semántica del engine:
  - Secciones MCBSP necesarias para render: vertex/edge/surfedge/plane/
    texinfo/face/marksurf/vis/leaf/node/lightdata (submodelos fuera).
  - **PVS y walk reales**: clusters (`R_MarkLeaves`), `R_RecursiveWorldNode`,
    backface/culling, cadenas por imagen, animación de textura. Sin esto los
    tiempos no son comparables con el engine.
  - Texturas/glow: `LoadPVR` equivalente para los formatos cocinados que
    aparezcan (VQ, raw/POT, paletted si toca, `MKOO`); filtros/wrap y caché
    de headers como en `pvr_context.c`. Si se cambia el formato (p. ej.
    expandir paletas a RGB565) el lab deja de representar el engine.
  - Glow de mundo: por `texinfo`, `glow_image` resuelto desde el manifest
    (mismo criterio que `GetGlowImage`/allowlist); flag `GLOW` para activar
    sólo el pase aditivo y contar imágenes distintas/superficies con glow.
  - Sky: lista de texturas extraída por el host al `.meta` (no hace falta
    parsear todo el entity string en el lab).
- Estados:
  - `VIEW`: explorar el mapa, mover cámara, activar/desactivar pases.
  - `METRICS_WORLD`: cámara fija/ruta determinista, captura 180 frames tras
    30 de warmup, settings por ítem, reporte SD `BSPLABnn.TXT` key=value.
  - `LOAD`: mide TOC, secciones MCBSP, parseo/expansión, carga/upload de
    texturas/glow y bake/upload de lightmaps; no contamina el frame loop.
  - Opcional `LIGHTMAP`: estado dedicado para estilos animados, triggers y
    reset (o settings dentro de `METRICS_WORLD`; ver §5).
- Controles de mando (sin teclado en HW): D-pad para ítem/valor, A captura,
  B reset, X/Y flags rápidos, L/R selección de mapa/escena, START siguiente
  estado, combinación de salida como en `pvrlab`.

## 4. Qué medir

### 4.1 Por pase y contadores de mundo

- Timers CPU por fase: walk PVS/cadena, resolución de animación/glow, gather
  de poly, transform/clip, emit SQ, binds/compilación de header, upload de
  lightmap dinámico, upload de texturas.
- Contadores: superficies visibles, polys, vértices emitidos/intención,
  `StripFast` vs `StripFan`, clips near-plane, superficies con glow,
  imágenes de glow distintas, superficies de agua, `bind`/`header compile`,
  superficies por pase (base/LM/glow/alpha).
- PVR/KOS: `reg_last_time`, `rnd_last_time`, `frame_last_time`,
  `vtx_buffer_used` / max, OPB overflow, `PVR_ErrISP/OPB/STRIP/INPUT`
  (delta por captura; reset de contadores del lab), VRAM usada/peak.
- RAM: arena, mapas, scratch, `arena_peak`; no allocs en el frame loop.
- Normalización: por captura guardar mapa, vista, flags, counts y
  `us/superficie`, `us/vert`, `us/poly`; no comparar mapas solo por ms
  absolutos.

### 4.2 Matriz A/B de mundo (cuando el lab ya sea fiel)

- Flags de pase: `BASE`, `TEXTURES`, `LM_STATIC`, `LM_DYN/ANIM`, `GLOW`,
  `ALPHA/water`, `SKY`.
- Variantes de emisor/configuración:
  - `EmitPoly` actual vs emit directo de `glpoly_t` (ya en engine) vs
    variante con `invw`/pantalla hoisteada por vértice único;
  - fan de agua: clipper por triángulo vs fan hoisteado/all-visible vs
    fan→strip preconvertido;
  - walk por cadenas vs lista compacta de superficies visibles/replay;
  - prefetch en walks TR (una en vuelo) vs sin prefetch;
  - glow sin agrupar vs agrupado por imagen de glow;
  - cachear coordenadas de clip entre pases (medir coste D-cache real);
  - `strip_fast 0/1`, `strip_len` 2 vs 6, culling on/off.
- Vistas de referencia: las de `MKMETR00/01` y una equivalente por mapa:
  - `base1`: view `(-379 -460 -82)`, ang `(0 76 0)`.
  - `power2`: view `(544 899 46)`, ang `(0 156 0)`.
  - `security`: fijar 1–2 vistas representativas al extraer (guardar en
    manifest/README).
- Calibración contra engine: en la misma vista, correr engine con
  `r_drawentities 0` (mundo+sky+glow, sin viewmodel/entidades) y comparar
  `reg`/counts con el lab; el delta engine-vs-lab-mundo acota el peso de
  entidades/resto. Validar también capturas visuales.

## 5. Lightmaps: estático, dinámico y animado (gatillar/resetear)

Los logs no traen timers de lightmap y en el dump de diciembre
`R_WorldLightmap` era ~3.8 ms; el pase multiply es central en el modo
`pvr_lightmaps 1` (default). El lab **debe** incluir el modelo completo de
lightmaps, no solo un atlas estático congelado:

### 5.1 Semántica del engine que hay que reproducir

- El atlas estático se hornea al cargar el mapa con los estilos en valor
  neutro; las superficies guardan `styles[]`, `extents`, `texturemins`,
  `samples/lightdata`, `cached_light[]`.
- `CL_RunLightStyles` recalcula los estilos cada 100 ms (`cl.time/100`,
  10 Hz) a partir de los patrones stock de `g_spawn.c` (estilos 0..11 y 63;
  `v=(c-'a')/('m'-'a')`); `V_AddLightStyle` llena
  `r_newrefdef.lightstyles[].rgb/white`.
- `LM_StyleMoved(surf)` compara `lightstyles[style].white` contra
  `cached_light[]` con banda `r_lightstyle_epsilon` (default 0.3; 0 =
  exacto; >1 silencia el flicker stock). Decide qué superficies van al
  atlas dinámico cuando el estilo se mueve.
- `r_dynamic` (default 2):
  - `0`: sin atlas dinámico; estilos congelados en el estático.
  - `2` (default): estilos animados **sí** van al atlas dinámico; los
    dlights no (van por blob Q3).
  - `1`: estilos animados + superficies marcadas por dlights al atlas
    dinámico.
- Atlas dinámico: bloque 128×128 lineal (NONTWIDDLED RGB565) reasignado por
  skyline cada frame (`PVR_LM_BeginDynamic`/`AllocDynamic`/
  `UploadDynamic`), `R_BuildLightMap` sobre `lightdata`, `r_dlights_surfsmax`
  como presupuesto de superficies, pack de filas sucias ±1 fila de margen,
  checksum FNV-1a inline para saltar `pvr_txr_load` si el contenido no
  cambió, `sq_wait()` tras el upload, latch `dyn_dead`/fallback a estático
  si OOM o fallo.
- `pvr_lightmaps 0` (vertex-light) no usa multiply; opcional para el lab
  (no es el foco inicial, pero puede ser flag si se porta `PVR_LightVertex`).

### 5.2 Qué debe implementar el lab

- Guardar en RAM los datos crudos necesarios para `R_BuildLightMap`
  (`lightdata`, estilos, extents, texmins, `styles[]`, `cached_light[]`,
  flags de sky/trans/warp), no solo un atlas prebakeado, para poder
  reconstruir dinámicamente y medir el coste real.
- Baker estático + dinámico con las mismas fórmulas/constantes/atlas 128,
  skyline y pack/checksum que `refresh/r_light.c` + `pvr_lightmap.c`
  (port mínimo validado contra engine; documentar cualquier divergencia).
- Tabla de estilos stock 0..11/63 como `g_spawn.c`, y opción de cargar
  estilos por mapa si el manifest los incluye.
- Clocks separados para **lightstyles (10 Hz)** y **animación de texturas
  (2 Hz, `R_TextureAnimation`)**; no mezclarlos. Resetear ambos a la vez
  cuando se pide un estado determinista.

### 5.3 Controles de animación: gatillar y resetear

Deben existir en runtime, sin rebuild, tanto por mando como por script de
captura:

- `LM_ANIM` on/off:
  - `OFF`: estilos congelados en fase canónica (normal/`m` = 1.0) → baseline
    estático reproducible.
  - `ON`: clock de estilos a 10 Hz como `CL_RunLightStyles`.
- `LM_TRIGGER`: fuerza un avance de estilo (o un estilo concreto del mapa)
  y opcionalmente marca el siguiente frame como “trigger”; sirve para medir
  el frame que reconstruye/sube el atlas dinámico frente a los frames de
  steady-state que hacen checksum-skip. Debe poder dispararse a mano con un
  botón/ítem y también de forma automática por política de captura:
  - `ANIM_POLICY=OFF` (congelado),
  - `CONTINUOUS` (10 Hz durante toda la ventana),
  - `PULSE_AT_FRAME=N` (congelado y un cambio de estilo en el frame N de la
    captura, p. ej. N=30/60/90),
  - `EVERY_100MS` (forzar un tick por cada 3 frames a 30 fps para
    estresar el atlas dinámico).
- `LM_RESET`: devuelve el estado exacto de partida antes de capturar:
  - reloj de estilos a 0, `lastofs=-1`, patrones a fase 0;
  - limpiar `cached_light[]` y el estado derivado de estilos;
  - resetear atlas dinámico: `dyn_n=0`, rango sucio vacío, checksum previo
    y `pvr_lm_dyn_uploaded_n=-1`, liberar/recrear slot dinámico si estaba
    marcado o `dyn_dead=false`;
  - resetear clock de animación de texturas y frame time si aplica;
  - resetear contadores de captura y estado de `capture` (como `pvrlab`:
    cambiar cualquier setting invalida la captura).
- `r_lightstyle_epsilon` seleccionable (0 / 0.3 / >1) y `r_dynamic` 0/2
  (1 opcional si se añaden dlights) para medir:
  - coste de estilo animado real vs congelado;
  - cuántas superficies entran al atlas dinámico con cada epsilon;
  - coste del rebuild+pack+upload vs frames de skip por checksum;
  - fallback a estático si `surfmax`/atlas lleno (`dyn_fallback`,
    `dyn_dead`, `dyn_hole`);
  - diferencia de `reg`/`rnd` entre `pvr_lightmaps 1` y un modo sin
    multiply (si se implementa vertex-light).

### 5.4 Métricas específicas de lightmap

Por captura/reporte:

- Modo: `lm_static|lm_dyn|lm_vertex`, `anim_policy`, `style_step`,
  `epsilon`, `r_dynamic`, `map`, `view`.
- Conteos: estilos activos/superficies animadas, superficies dirty LM por
  frame, bloques dinámicos (`dyn_n`), superficies que caen a estático,
  `dyn_dead`/OOM, atlas estáticos y VRAM de LM.
- Trabajo: tiempo de `R_BuildLightMap`, pack de filas, checksum, tiempo de
  `pvr_txr_load` + `sq_wait`, bytes subidos, filas subidas (`umin..umax`),
  nº de uploads vs skips por checksum.
- PVR: `reg/rnd/frame`, `vtx`, errores TA en frames de trigger vs idle.
- Repetibilidad: repetir `LM_RESET` + misma política debe dar secuencia y
  contadores idénticos (salvo ruido de medida); registrar `reset_count` y
  `trigger_frame`.

## 6. Reporte y captura

- Captura estándar: 30 frames warmup + 180 frames acumulados; A inicia,
  B resetea; cambio de setting/mapa invalida la captura.
- Salida `key=value` a `/sd/quake2/BSPLABnn.TXT` (primer hueco 00..99;
  fallback `/sd/BSPLABnn.TXT`), una línea por campo, config completa +
  promedios/min/max + contadores; detección de emulador para no colgarse en
  SD (como `pvrlab`).
- Secciones del reporte: `MAP`, `VIEW`, `CONFIG`, `COUNTS`, `TIMERS_WORLD`,
  `LM`, `PVR`, `MEM`, `LOAD` (si aplica).
- Parser host (Python) opcional para comparar capturas A/B y sacar tablas.

## 7. Validación y criterios de aceptación

1. **Paridad de carga/render**: en la misma vista que el engine (mismo
   `view`/`ang`), los counts de superficies visibles, polys, vértices,
   superficies LM, imágenes de glow y `StripFast/StripFan` deben coincidir
   (o tener diferencia explicada por sky/flares/HUD/entidades). Captura
   visual comparable (píxel o tolerancia mínima).
2. **Calibración**: engine misma vista con `r_drawentities 0`; comparar
   `reg`/`rnd` y counts con lab mundo-only. Documentar diferencias de
   entorno (audio/ramcast/HUD/serial).
3. **Lightmaps**: modo estático reproduce el bake del engine; modo animado
   reproduce `CL_RunLightStyles` + `LM_StyleMoved` + atlas dinámico; trigger
   provoca rebuild/upload observable y `RESET` + repetición da resultados
   reproducibles; `r_lightstyle_epsilon` cambia el conjunto dirty como en
   engine.
4. **Sin allocs/IO en frame loop**; sin errores TA inexplicados; captura
   repetible; OOM/fallback manejados sin colgar.
5. **Los tres mapas** (`base1`, `power2`, `security`) cargan de forma
   confiable, se cambia entre ellos sin reboot y cada uno tiene su `.meta`
   y vistas de referencia.

## 8. Fases

- **M0 — Spec + extractor**: formato del bundle/TOC y `.meta`, herramienta
  host que extrae de `.mcbsp` + `.pvr` + glow/allowlist + sky + lightdata,
  deduplicación, hashes, vistas ref; validación con `mcbsplab/load.c` y
  contadores del engine. Spec corta en `stuff/experiments/bsplab/README.md`.
- **M1 — Lab mínimo**: carga POWER2/base1 desde bundle/SD, arena y loader
  MCBSP (secciones render), walk/PVS real, texturas+glow upload, pase base
  + LM estático, `VIEW` + captura `METRICS_WORLD`, reporte SD. Validar
  counts/visual contra engine.
- **M2 — Suite de medición**: flags por pase, contadores de mundo, `LOAD`
  mode, `security`, normalización, matrices A/B del emisor actual y
  `strip_fast`/`strip_len`/culling.
- **M3 — Lightmaps animados**: baker con datos crudos, estilos stock,
  `LM_StyleMoved`/epsilon, atlas dinámico 128 con skyline/partial/checksum/
  fallback, `LM_ANIM`/`LM_TRIGGER`/`LM_RESET`, políticas de captura,
  métricas §5.4 y repetición determinista.
- **M4 — Experimentos de mundo**: lista compacta de superficies + replay,
  prefetch TR, hoist de pantalla en fans/agua, fan→strip agua, agrupación
  glow, emisión directa vs variantes, cache de clip; medir A/B y portar
  ganadores al engine con A/B en las vistas fijas (`metrics_dump` con
  profiling activo) + validación HW.

## 9. Riesgos / trampas

- **Deriva lab-vs-engine**: si el lab no reproduce PVS/walk, culling,
  winding, near-clip, header cache, formatos PVR y lightmap bake/multiply,
  sus tiempos no predicen el engine. Mantener el parser/loader y las
  fórmulas alineadas; validar counts + imagen + calibración `r_drawentities
  0`.
- **Sesgo de camera/escena**: usar vistas con agua/glow/transparencias y
  rutas que crucen el near plane; no solo pasillos simples.
- **Lightmaps**: el estático solo no basta; el default `r_dynamic=2` anima
  estilos por atlas dinámico. Si se omite, se pierde justo el coste de
  rebuild/pack/upload/checksum y las decisiones de epsilon/surfmax.
- **I/O**: no leer SD en el bucle de frame; el bundle/TOC solo en carga;
  `LOAD` es un estado separado. En emulador, SD/científico de tiempos de
  carga no representa GD-ROM/SD real.
- **Memoria**: no copiar los 5.5 MB de buffers DMA de `pvrlab` por defecto;
  arena del mapa acotada y reportada; engine real va con zone casi llena,
  así que no proponer caches enormes sin presupuesto.
- **Métricas**: `pvr_stats` es de un frame y con lag; usar 180 frames
  promedio/min/max; separar warmup; resetear contadores de error TA por
  captura; no confundir `reg` (registro/ingesta) con `rnd`.
- **Legal/estilo**: todo código propio/portado del engine Makroncast; no
  copiar rutinas de terceros (p. ej. SH4DER) sin respetar su licencia; no
  meter el lab en el build de producción.

## 10. Archivos/decisiones abiertas

- Nombre y ubicación: `stuff/experiments/bsplab/` (o `mcbsp_hwlab/`) para
  no mezclar con el `mcbsplab` PC existente. Propuesta: `stuff/experiments/bsplab/`.
- Formato final del bundle: directorio FAT vs `.pak`/TOC propio. Propuesta:
  TOC propio para HW; soporte de directorio/archivo único para emulador.
- Pre-bake de atlas estático en host vs bake en lab: para medir carga real y
  mantener una sola fuente de verdad, el lab debería hornear con el mismo
  código/constantes; si se precocina en host, guardar también datos crudos
  para dinámicos y validar el estático contra engine.
- ¿Incluir `pvr_lightmaps 0` (vertex-light) en M4? Depende de si se quiere
  comparar el modo default con vertex-light; no bloquea M0–M3.
