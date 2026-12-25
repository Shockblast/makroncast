# Investigación: optimizaciones del render y transferencia a otras rutas

Fecha: 2026-12-21.
Alcance: renderer PVR nativo (`src/backends/video/pvr/`), piezas compartidas de
`refresh/` y `models/`, y contraste con GL en lo que aplique. El objetivo es
saber **qué técnica concreta se aplicó, qué precondición explota y dónde más
sirve** (p. ej. alias emit → partículas).

> Método: verificado contra el árbol actual y `git log` reciente (commits del
> 2026-11-29 al 2026-12-21). No se dan por hechos los planes de `IA/` sin
> comprobarlos en código. Ver §7 sobre documentos antiguos/engañosos.
>
> **Actualización 2026-12-22**: revisión de ports de Quake/Quake II
> (QuakeSpasm-DC, Quake II PS2, q2dos, nuQuake Enhanced) y su aplicación al
> lab/engine en **§8**.

## 0. Resumen ejecutivo

- El gran salto de alias emit no es "una" optimización, sino tres familias:
  1. **Hoist por vértice único** (el stream glcmd repite vértices ~2x:
     transformar/dividir/iluminar una vez por `num_xyz`, no por índice).
  2. **Emitir directo desde la fuente** (sin gather arrays ni llamada genérica
     por primitiva) con puntero de Store Queue cacheado en local.
  3. **Precomputar por entidad/estado** (LUT de 256 normales, test `all_front`
     por bounding box, move del lerp plegado en la MVP, snapshot de glow).
- **¿Sirve para partículas?** La parte de "vértice único" **no**: cada
  partícula tiene 4 esquinas únicas que se emiten una vez; no hay índice
  repetido. El quad a strip de 4 vértices ya se aplicó (`PVR_ClipAndSubmitQuad`).
  Lo que **sí** es transferible a partículas es el patrón de *linealidad /
  hoist de estado*: precomputar `M*vup` y `M*vright` una vez por frame y
  transformar solo el origen de cada partícula (1 FTRV en vez de 4), y una LUT
  de 256 colores de paleta para `p->color`. También el emit directo con
  `pvr_dr_addr` cacheado (ganancia menor, medir).
- **Lo que más falta por transferir** está en mundo/brush/billboards:
  - `PVR_ClipAndSubmitQuad` ya existe pero **solo lo usan las partículas**:
    sprites, sky, flares y beam 2D siguen emitiendo 2 triángulos (6 vértices,
    2 objetos TA) pese a ser quads uniformes. Se puede usar conservando
    exactamente los mismos triángulos/winding pasando las esquinas rotadas.
  - Los **fans** (agua subdividida, discos de flashblend, tubo 3D del beam)
    repiten `invw` por triángulo: el hoist de pantalla del alias (FSRRA+Newton
    una vez por vértice único) aplica directamente; en agua un fan de ~60
    vértices paga ~3x divisiones de más.
  - **Mundo**: los pases base/lightmap/glow/Q3-dlights rehacen el mismo walk,
    gather y transform de los mismos polys. La parte de "caché de vértice
    único" del alias no cabe sin más RAM/D-cache (16 KB), pero sí: lista
    compacta de superficies visibles, prefetch en los walks TR, lecturas
    directas de `glpoly_t` sin arrays gather, `last_e` en los loops de entidad
    de glow/Q3 (falta ahí aunque ya está en entity lightmaps) y agrupar glow
    por imagen.
- **Partículas**: el gasto real hoy es por partícula (4 FTRV + 4 divisiones
  + color + submit), no por reutilización de vértices. Además el último dump
  conocido no tenía partículas en pantalla (`R_DrawParticles` ni aparece):
  hay que medir una escena con partículas antes de invertir fuerte ahí.

## 1. Catálogo de optimizaciones realmente aplicadas

### 1.1 Alias emit / modelos

| Técnica | Dónde (árbol actual) | Qué explota | Evidencia / nota |
|---|---|---|---|
| Hoist `modelo→clip→pantalla` por vértice único (`s_scr`: x,y,z,argb) | `pvr/pvr_alias.c:42-49, 1046-1131` | glcmd repite vértices compartidos ~2x entre prims | commit `183bf1b2`; 4 FTRV desenrollados x4; FSRRA+Newton por vértice |
| LUT de luz 256 entradas por entidad (`lightnormalindex`) + umbral `PVR_ALIAS_LUT_MIN=384` | `pvr_alias.c:44-49, 1003-1044` | Sombreo direccional depende de 1 byte discreto (normal) y es igual para todos los vértices | Modelos pequeños (<384 verts) usan camino directo bit-idéntico; monstruos/armas usan LUT |
| Test conservador `all_front` por AABB (`clip.w-clip.z` con aritmética de intervalos + padding `POWERSUIT_SCALE`) | `pvr_alias.c:640-686, 1427` | Si todo el modelo está delante del near, no hacen falta `s_vis`, ni `s_clip`, ni test por vértice | `6f520558`; fallback exacto por vértice si no se cumple |
| Emisión directa de strips desde el stream glcmd (sin gather arrays ni llamada por prim) | `pvr_alias.c:831-989` | Sustituye arrays stack + llamada genérica por copia directa al SQ | `16acfec0`; `bench_items R_AliasEmit1 ~23→12.5 ms` HW; caminos lentos aislados en `PVR_EmitAliasPrimGather` |
| Puntero SQ local (`dr ^= 32`, sync alrededor de flush/slow path/clip) | `pvr_alias.c:838-988`, `1630-1643` | Evita cargar/escribir el global `pvr_dr_addr` y el `pvr_dr_target` por vértice | `6f520558`; aplicable a cualquier bucle de emisión directa |
| Flush perezoso de header una vez por entidad al primer prim visible | `pvr_alias.c:840, 901-907, 1620-1626, 1647-1653` | Disciplina TA (sin header huérfano) y menos trabajo en modelos totalmente detrás | Comparte regla con `PVR_ClipAndSubmitTriangle`/`PVR_EmitPoly` |
| Plegar `move` del lerp en la MVP (`shz_xmtrx_translate`) + lerp sin move | `pvr_alias.c:695-799, 1422-1434` | Elimina un add/carga por componente y vértice; `all_front` se evalúa con la MVP pre-move | `d6676ce3` |
| Lectura de keyframe como palabra de 32 bits (LE y alineado) | `pvr_alias.c:702-787` | `dtrivertx_t` (4 bytes) en 1 load en vez de 3 bytes | `d6676ce3`; fallback a `R_LerpVerts` si no alineado |
| Fast path `frame==oldframe` (`v==ov`): `scale*byte` con `frontv+backv` | `refresh/r_alias.c:98-141` y `pvr_alias.c:709-746` | Animaciones estáticas/pausadas evitan la mezcla de dos frames | Compartido con GL en `r_alias.c`; ojo: MCMD remapea 0/1 y no lo dispara (§3.1) |
| Ordenar entidades opacas alias por skin (insertion sort ≤128), TR mantiene orden | `pvr_alias.c:2056-2170` | Reduce recompilaciones de header/estado TA | `183bf1b2`; OP es depth-tested, reordenar es invisible |
| Glow diferido: snapshots en pool bump por frame (HunkPool), reuse de slot desplazado, fallback malloc | `pvr_alias.c:148-487, 1864-1899` | Evita malloc/free por entidad y por frame; snapshots con clip-space precomputado para masked | `e982b90b`, `6f520558` |
| Glow enmascarado desde "soup" pre-horneado + dedup por vértice (`s_maskseen`) | `pvr_alias.c:1520-1671` | Solo emite triángulos que brillan; `preclip` evita FTRV en TR | `e982b90b` + `6f520558` |
| Capping de glow: `r_glow_maxents` (más cercanos, arma exenta), `r_glow_dist`, `r_alias_maxdist` bajo presión TA | `pvr_alias.c:396-436, 1210-1225, 1449-1490`; `pvr_backend.c:340-392` | Acota coste cosmético con histéresis de vertex buffer | `e982b90b`, `a74339f3`, `fdc2c748`; `PVR_TAHot` cachea stats 1×/frame (`2184db30`) |
| MCMD: pool 12 slots LRU, anchor-in-place, sin store-on-hit, decode VLC alimentado por palabras | `models/mcmd2.c:143-244`; `models/models.c:443-560` | Reduce decodes y copias; lector de bits ~4x menos loads/branches | `ab9d4bc6`, `0559c761`, `8c237262` |
| Fan→strip en carga/cook con validación exacta de triángulos y fallback | `models/fanstrip.c:15-38, 131-258`; `models/models.c:180-184,703-704` | TA no tiene primitiva fan: un fan de n vértices costaba 3(n-2) | `6c43aeed`, `b060e7d1`; `-24%` vértices TA; también reduce trabajo GL |
| Bounds de modelos desde grids de registro (sin decodificar frames en carga) | `models/models.c` (commit `8138784a`) | Evita decode completo en carga | Carga base1 `82.9 s → 17.4 s` con glowlist (medido HW, doc de métricas) |

### 1.2 Mundo / brush / lightmaps / dlights / agua

| Técnica | Dónde | Qué explota |
|---|---|---|
| Strip zig-zag para anillo convexo totalmente visible | `pvr_surf.c:458-601` (`PVR_EmitPoly`) | Transforma n vértices una vez; emite strip de n en vez de 3(n-2); convexidad cacheada en bits altos de `glpoly_t.flags` (0 RAM extra) (commit `28d310f7`) |
| Fan/concave/near-clip al clipper por triángulo con flush perezoso | `pvr_surf.c:553-596`; `pvr_clip.c:106-184` | Misma diagonal zig-zag al cruzar near (sin pop de Gouraud); cada triángulo termina en EOL |
| Hoist de `PVR_LightCtxInit` por superficie (estilos, boost, overbright, saturación, bilinear, dyn) | `pvr_surf.c:150-219` | Antes se recalculaba por vértice; ahora constantes de superficie fuera del loop |
| `PVR_LightVertex` con bilinear en punto fijo (pesos 8-bit), rescale float hoisteado, `r_lightpacktable` combinada | `pvr_surf.c:221-373`; `refresh/r_light.c:438-505` | Evita `floorf`, divisiones enteras (3 divs → 1 FDIV + 3 mult) y doble tabla gamma/minlight; LUT compartida PVR/GL (`e982b90b`) |
| Lightmap multiply diferido en TR (sin multitextura), atlas estático y dinámico 128x128 lineal con `pvr_txr_load_ex` | `pvr_surf.c:703-1054`; `pvr_lightmap.c` | El base OP sale blanco y el multiply se hace en TR; evita abrir TR durante OP |
| Atlas dinámico: solo filas sucias, checksum FNV-1a inline para saltar DMA si no cambió, latch de fallo y fallback a multiply estático | `pvr_lightmap.c:45-88, 763-919`; `pvr_surf.c:975-1040` | Ahorra DMA 128x128 (~8.5 ms en commit `28d310f7`) cuando el estilo/dlight no cambia; nunca deja blanco/fullbright por OOM (`780a584c`) |
| Q3 dlights: base ortonormal por superficie, `FSRRA+Newton` para `1/radius`, máscara `andbits` 64-bit para saltar fan entero fuera del blob, budget `r_dlights_atlasmax/surfsmax` | `pvr_surf.c:1069-1543`; `refresh/r_light.c` (`20bbf75b`) | Rechazos por distancia² y cull exacto/proyección; limita luces y rebuilds |
| `R_MarkLights` prefetch de un hijo en vuelo; `R_PushDlights` cull de frustum + límite | `refresh/r_light.c:193-210, 265-320` | Reduce misses D-cache en el walk BSP; una sola prefetch a la vez (SH-4 no tiene cola) |
| Prefetch de `s->polys` y de la siguiente `s->texturechain` en el walk base | `pvr_surf.c:1975-2007` (`83b76dfe`, `19cc8953`) | Cadenas de superficies dispersas en el hunk; una prefetch en vuelo |
| Matrix de entidad brush cacheada `last_e` en entity lightmaps | `pvr_surf.c:1603, 1665-1668, 1698-1701` | `PVR_SetupBrushMatrices` 1×/entidad, no 1×/superficie |
| Agua: tablas sine compartidas, `1/w` y `1/h` por poly, uv calculada por vértice y emisión fan por triángulo | `pvr_warp.c:71-160` | Subdivisión en carga compartida (`refresh/r_warp.c`); ojo: el clipper repite `invw` por triángulo (§3.3) |
| Sky: early-out de cara totalmente detrás antes de bind/flush | `pvr_sky.c:92-103` | Evita header huérfano y trabajo inútil |
| Glow mundo: pase TR aditivo, reusa `image->texturechain`, bind por superficie | `pvr_surf.c:1548-1589, 1760-1871` | Diagnóstico `R_GlowImgs` listo para decidir agrupación por imagen (aún no aplicada) |

### 1.3 Billboards / 2D / estado TA

| Técnica | Dónde | Qué explota |
|---|---|---|
| Partículas: quad como **un strip de 4 vértices** (`PVR_ClipAndSubmitQuad`) | `pvr_particle.c:104-125`; `pvr_clip.c:198-237` | 4 vértices + 1 objeto TA en vez de 6 vértices + 2; si algún vértice cruza near, fallback a 2 triángulos exactos |
| Glifos 2D como **TA sprite** de 64 B (1 paquete por glifo) | `pvr_draw.c:49-71, 422-582`; `pvr_context.c:336-413` | Sustituye 2 triángulos/6 bloques por 1 primitiva 2D/2 bloques; UV 16-bit exactos para celdas 1/16 de `conchars`; `pvrlab` HW: TA -3.6%, raster -4.9%, vtx buffer -18.2% vs TRIS6 |
| Texto por fila (`R_DrawStringRow`): un setup de estado/header por fila, espacios sin emitir, flush perezoso | `pvr_draw.c:487-582` | Evita recompilar header por glifo y headers huérfanos en filas vacías |
| 2D con depth test OFF (solo orden de envío) | `pvr_draw.c:94-99, 155-156, 670-673` | Paridad GL; evita empates de profundidad en `PVR_2D_Z` |
| Caché de headers con clave rica: kind (poly/sprite), lista, tex, VRAM, fmt, dims, state dirty | `pvr_context.c:16-50, 234-413` | Evita recompilar header cuando nada cambió; caché separada poly/sprite para no invalidarse al alternar |
| Culling HW por pase (`pvr_cullalias`, `pvr_cullworld`) | `pvr_alias.c:1137-1158`, `pvr_surf.c:1925-1941` | Menos triángulos llegan al raster/TA; winding corregido en strips clipados (paridad de triángulos) |
| `PVR_TAHot()` con stats cacheadas 1×/frame; gate de glow/flares bajo carga TA | `pvr_backend.c:347-392`; `pvr_main.c` | Evita `pvr_get_stats()` por entidad y apaga eye-candy bajo presión de vertex buffer |
| Pases de entidad OP→TR separados y orden fijo de listas OP→TR→PT | `pvr_alias.c:2065-2190`; `pvr_surf.c`; `pvr_backend.c:394-413` | TA solo permite abrir cada lista una vez; evita reaperturas que KOS descarta |

### 1.4 Otros (contexto/carga/diagnóstico)

- Cinemática: scratch RAM/VRAM reutilizable, POT padding, `pvr_txr_load`
  (`pvr_draw.c:931-1113`).
- Texturas: caché de `R_FindImage` direct-mapped 64 entradas con verificación de
  nombre y secuencia (`refresh/r_image.c:304-388`); bancos de paleta custom
  1..3 con match exacto y reprogramación en gamma (`pvr_image.c:132-174`).
- Carga: scratch compartido MCBSP, scratch de atlas precalentado en init,
  allowlist `glow.list` pre-horneada para evitar probes de archivos faltantes
  (`r_image.c`, `pvr_lightmap.c`, `cook/glowlist.py`).
- Diagnóstico: timers/counters con ID resuelto una vez (`Metrics_CounterId`),
  gate por `cl_metrics_profiling` y compilados fuera en release (`metrics.h`);
  no confundir el coste del overlay debug con el frame real.
- 2D/HUD: `R_InitAtlas` comparte una sola textura VRAM para pics de UI.

## 2. Qué optimización es "de alias" y cuál es "general"

Separar esto es clave para no portar magia inexistente:

1. **Dependientes del índice repetido** (alias glcmd, fans, tubos, mallas):
   - Transform/división/iluminación por vértice único (`s_scr`, `s_vis`).
   - LUT de 256 normales por entidad (solo si el dominio discreto existe).
   - `s_maskseen` (glowmask soup).
2. **Dependientes de geometría/estado compartido por frame/pase**:
   - Hoist de ejes de cámara (`vup`/`vright`) en espacio clip para
     billboards (partículas, sprites, flares, lens, sky).
   - `last_e` para matrices de entidad; constantes de superficie/pase.
3. **Dependientes de una fuente de datos repetida**:
   - Emitir directo sin gather arrays (glcmd → también `glpoly_t` en mundo).
   - Cachear `pvr_dr_addr` en local (todo bucle de emisión directa).
4. **Reducción de primitivas/objetos TA**:
   - Quad → strip 4 vértices (partículas ya; sprites/sky/flares/beam no).
   - Glifo → sprite (hecho).
   - Fan → strip (precook `fanstrip` para alias; agua pendiente).
5. **Control de coste/basura**:
   - Pools/snapshots, LUT build threshold, TA-hot gating, distance caps,
     flush perezoso, caché de headers/estado.
6. **SH-4 específico**:
   - FSRRA+Newton en vez de FDIV, palabras de 32 bits en keyframes, float-only
     (PR=0), stores alineados 32B para MVP, una prefetch en vuelo.

## 3. Transferencia concreta por destino

### 3.1 Partículas (el ejemplo)

**Lo que NO transfiere directamente:**

- **Hoist por vértice único**: cada partícula genera 4 esquinas únicas; no hay
  stream de índices que repita vértices. El coste por partícula ya es 4
  vértices / 1 strip (`PVR_ClipAndSubmitQuad`).
- **LUT de normales de 256 entradas**: las partículas no tienen normales;
  iluminación es color de paleta + fade por alpha.
- **Snapshot de glow / skin sort / MCMD / fanstrip**: no aplican (una sola
  textura/estado; sin animación de vértices).
- **All-front por AABB**: no hay bounds de modelo; el test de 4 esquinas del
  clipper es barato y necesario para el near-plane.

**Lo que SÍ transfiere (candidatos):**

1. **Factorizar el transform lineal de los billboards** (alto valor si hay
   muchas partículas):
   - Hoy `pvr_particle.c:82-125` hace `R_ParticleAxes(up,right,p)` y **4 FTRV**
     (uno por esquina): `origin, origin+up, origin+up+right, origin+right`.
   - La transformada es afín: `T(origin + a*up + b*right) = T(origin) +
     a*L(up) + b*L(right)`, con `L(v) = M * (v, 0)` (sin traslación).
   - `up = vup*f`, `right = vright*f` (mismo `f = R_ParticleScaleFactor(p)`).
     Se precomputa una vez por pase `L(vup)` y `L(vright)` (2 FTRV por frame,
     o directamente en `PVR_SetupGLMatrices`), y por partícula queda **1 FTRV
     para `T(origin)` + 6 mult/add sumas**, en vez de 4 FTRV. Además
     `R_ParticleAxes` deja de ser necesario en PVR (GL lo sigue usando).
   - Es exactamente el mismo patrón de "plegar el move en la MVP" del alias,
     aplicado a la linealidad del billboard. Diferencia numérica de redondeo
     esperada (mismo píxel salvo epsilon en el near-plane).
2. **LUT de color de partícula** (barato, compartido GL/PVR):
   - `refresh/r_particle.c:107-117` → `R_GetParticleColorRGBA` hace load de
     `pal_base[p->color]`, 3 shifts y 3 loads de `pal_gammatable` por partícula.
   - `p->color` es un índice 0..255: tabla estática de 256 entradas ARGB/RGB
     gamma-corregida, reconstruida cuando cambian paleta/gamma (o con contador
     de generación). Aplica a `r_particle.c`/PVR y al quad path de GL
     (`gl_main.c:538-539`). El alpha sigue saliendo de `p->alpha`.
3. **Emit directo con `dr` local y fast path sin `clipvert_t`**:
   - `PVR_DrawParticles` llama a `PVR_ClipAndSubmitQuad`, que copia 4
     `clipvert_t` y en el clipper llama `pvr_dr_target(NULL)`/`pvr_dr_commit`
     por vértice (`pvr_clip.c:86-104,198-237`).
   - En el caso habitual (todo delante del near) se pueden emitir los 4
     vértices directamente desde el bucle de partículas con `dr` local, igual
     que `PVR_EmitAliasGlcmdsWalk`; el fallback de clip se conserva. Ganancia
     probablemente menor que (1)+(2); medir con escena densa de partículas.
4. **Cull temprano por esfera/plano near**:
   - Hoy se construyen las 4 esquinas y se hace FTRV a todas aunque la
     partícula esté detrás de la cámara; el clipper las descarta después. Con
     `clip.w` del origen y un radio conservador (`|up|+|right|`) se puede
     saltar el quad entero. Solo tiene sentido si las métricas muestran
     partículas fuera de vista; no asumir.
5. **Medición primero**: el dump del 2026-12-12 no tenía ningún
   `R_DrawParticles` en el frame muestreado (0 partículas en ese viewpoint).
   Antes de optimizar hay que capturar con lluvia de partículas/explosiones y
   activar `cl_metrics_profiling`; el timer `R_DrawParticles` ya existe en
   `pvr_particle.c:35`.

### 3.2 Sprites, beams, flares, lens ghosts, sky

**Transferencia directa e inmediata: `PVR_ClipAndSubmitQuad`.**

- Ya existe (`pvr_clip.c:198-237`) y solo lo usan partículas. Sprites
  (`pvr_sprite.c:143-157`), sky (`pvr_sky.c:105-112`), flares
  (`pvr_flare.c:85-96`) y beam 2D (`pvr_alias.c:1983-1991`) siguen haciendo
  2 triángulos con `PVR_ClipAndSubmitTriangle`.
- Sus caras son quads planos con color uniforme por quad (y UVs afines):
  - Pasar las esquinas en orden `(p3,p0,p1,p2)` (rotación cíclica) hace que
    `PVR_ClipAndSubmitQuad` use **exactamente** los mismos triángulos
    `(0,1,2)+(0,2,3)` y el mismo winding que el código actual, tanto en el
    fast path de 4 vértices como en el fallback clipado (su diagonal B-D
    coincide con la diagonal 0-2 original). Para el beam 2D, que ya usa
    `(0,1,2)+(1,3,2)`, se pasa `(clip0,clip1,clip3,clip2)` y también queda
    idéntico.
  - Resultado en el caso visible: 4 vértices y 1 objeto TA en vez de 6
    vértices y 2 objetos. En sprites/sky/flares/beam el número suele ser bajo
    comparado con agua/partículas, pero es un cambio de bajo riesgo y elimina
    además el `PVR_FlushState()` anticipado (dejar que el clipper lo haga
    perezosamente tras el chequeo de "todo detrás").
- **Hoist de ejes de vista** (mismo que partículas): sprite, flare y lens
  ghost construyen `origin ± right*size ± up*size`; con `L(vup)`/`L(vright)`
  precomputados, cada quad pasa de 4 FTRV a 1 FTRV + sumas. En lens ghosts
  además `R_ComputeLensGhostPos` llama `tanf()` dos veces **por ghost**
  (`refresh/r_flare.c:650-655`) y `R_LensIntensity()` por ghost; `halfx/halfy`
  e intensidad son constantes de frame/pase y se pueden hoistear.
- **Sky**: los 6 cubos usan 24 esquinas transformadas por frame, pero solo hay
  3 ejes + origen (`T(r_origin) ± D*L(e_x/y/z)`): 4 FTRV por frame en vez de
  24; o al menos transformar 8 esquinas únicas y reusar. Es barato
  (`R_DrawSky` 0.10 ms en dump viejo), baja prioridad.
- **Beam 3D (`r_laser_2d 0`)**: los 12 vértices únicos ya se precomputan en
  `sclip/eclip`, pero el clipper recalcula `invw` por triángulo (12 triángulos
  × 3 = 36 divisiones para 12 vértices). Aplica el mismo hoist de pantalla
  única que los fans; caso poco frecuente (r_laser_2d default es 2D).

### 3.3 Mundo, brush, lightmaps, dlights, agua

Lo más rentable ahora mismo, porque el dump fijo del 2026-12-12 (previo a la
overhaul de alias del 20-dic) mostraba `R_DrawWorld 3.92 ms` +
`R_WorldLightmap 3.81 ms` + `R_AlphaSurf 0.74 ms`, y el `FrzDC` (~1.65M
ciclos/frame invariante) atribuido al streaming/cadena de superficies.

1. **Hoist de pantalla (invw) para fans no-alias** — transferencia directa:
   - **Agua subdividida**: `PVR_EmitWaterPoly` (`pvr_warp.c:40-62`) transforma
     una vez cada vértice a clip, pero luego llama `PVR_ClipAndSubmitTriangle`
     por cada triángulo del fan. `SubmitVert` hace `PVR_EMITV_INVW`
     (FSRRA+Newton) por vértice emitido; el centro (vértice 0) se repite en
     ~n-2 triángulos y cada anillo ~2 veces. Con el patrón del alias (calcular
     `x,y,z` de pantalla + `vis` una vez por vértice único, emitir los
     triángulos all-visible directamente desde `s_scr`, fallback al clipper
     sólo si hay straddle) se recorta ~2–3x el cálculo de división y el coste
     de llamada por triángulo. Un poly subdividido tiene hasta ~62 vértices
     (`MAX_SUBDIVIDE_VERTS+2`).
   - **Discos flashblend** (`pvr_light.c:125-161`): 17 triángulos comparten el
     vértice central y los del anillo; hoy se llama al clipper 17 veces (51
     `SubmitVert` para 18 vértices únicos). Mismo hoist; además `R_Flash`
     suele ser despreciable, prioridad baja.
   - **`PVR_EmitPoly` en camino fan/near-clip**: el fast-path convexo/allvis ya
     emite n vértices una sola vez (bien); en fan o clipado se repite `invw`
     por triángulo. Si se generaliza el helper de emisión con `s_scr` reutilizable,
     se cubre también agua/beam 3D/dlights con una sola pieza.
2. **Fan→strip de agua en carga (análogo a `fanstrip.c`)**:
   - El agua subdividida usa layout fan alrededor del centro
     (`refresh/r_warp.c:203-231`); un strip con puntadas degeneradas como el de
     alias reduciría vértices TA de `3*(n-2)` a ~`n+degenerados`, además de
     habilitar el fast-path de strip. Alternativa/previo: el hoist de (1) ya
     elimina lo caro (divisiones repetidas) sin cambiar layout. Medir agua
     visible antes; `R_AlphaSurf` era 0.736 ms en el dump.
3. **Lista compacta de superficies visibles + replay** (la propuesta ya
   anotada en `IA/investigacion-metricas.md` §8):
   - Hoy `R_DrawPVRChains`, `PVR_DrawWorldLightmaps`, `PVR_DrawWorldGlow`,
     `PVR_DrawDlightsQ3` y `PVR_DrawAlphaSurfaces` recorren de nuevo las
     cadenas por imagen y resuelven animación/skip en cada pase; el mismo
     `msurface_t` disperso se toca varias veces por frame.
   - Grabar en el walk base una lista compacta de punteros a superficies
     visibles (o índices) y reutilizarla en los pases TR evita pointer-chasing
     y trabajo repetido; es el equivalente a "transformar/gather una vez" del
     alias pero a nivel de **metadatos** (no de vértices, por D-cache).
   - No intentar cachear los vértices de clip de todo el mundo entre pases sin
     medir: el experimento de caché de 32 KB dio net-zero por evicciones
     (`AGENTS.md`, "Recompute beats caching past the operand cache"). Si se
     cachea, debe ser un working set pequeño o por superficie/pase.
4. **Prefetch en los otros walks TR**:
   - `R_DrawPVRChains` prefetchea `s->polys` y `s->texturechain`
     (`pvr_surf.c:1975-2007`); los pases `PVR_DrawWorldLightmaps`,
     `PVR_DrawWorldGlow`, `PVR_DrawDlightsQ3`, `PVR_DrawAlphaSurfaces` y
     `PVR_DrawEntityLightmaps` no. Aplicar el mismo patrón (una prefetch en
     vuelo, respetando la regla SH-4 de no encadenar dos) es de bajo riesgo.
5. **Emitir `glpoly_t` directo sin arrays gather**:
   - `PVR_SubmitWhitePoly` (`pvr_surf.c:661-682`) y `PVR_SubmitGlowPoly`
     (`1548-1589`) copian UVs/colores a arrays `uu/vv/col` y luego
     `PVR_EmitPoly` hace otra pasada de transformación. Se puede añadir una
     variante de `PVR_EmitPoly` que lea directamente `v[3]/v[4]` (base/glow) o
     `v[5]/v[6]+du/dv` (lightmap) y blanco fijo, ahorrando la pasada de gather
     y ~768 B de stack por poly. Mismo patrón que "directo desde glcmd" en
     alias.
   - Para `PVR_SubmitLitPoly` el color sí requiere cálculo; al menos `uu/vv`
     se pueden leer directo en la transformación.
6. **`last_e` y hoist de entidad en gloss/Q3 entity loops**:
   - `PVR_DrawEntityLightmaps` ya cachea `last_e` (`pvr_surf.c:1603-1701`),
     pero `PVR_DrawWorldGlow` (entidades, `pvr_surf.c:1831-1861`) y
     `PVR_DrawDlightsQ3` (entidades, `pvr_surf.c:1344-1537`) llaman
     `PVR_SetupBrushMatrices(e)` por **cada superficie registrada**. Aplicar
     `last_e` (entradas de una entidad son contiguas) y, en Q3, hoist de
     `AngleVectors(e->angles, forward,right,up)` por entidad.
7. **Agrupar glow mundo por imagen de glow** (análogo al skin sort de alias):
   - `PVR_DrawWorldGlow` hace bind/flush por superficie según su `glow_image`;
     el diagnóstico `R_GlowImgs` (`pvr_surf.c:1721-1749`) existe justo para
     decidir esto. Si el contador muestra pocas imágenes distintas (5–10),
     ordenar/agrupar por glow image reduce recompilaciones de header; si hay
     ~80 distintas, no compensa.
8. **Q3 dlights sobre el mismo poly con varias luces**:
   - `PVR_DrawDlightsQ3` llama `PVR_EmitPoly` una vez por luz que marca la
     superficie; cada llamada re-transforma todos los vértices. Con varias
     luces sobre el mismo poly se podría transformar una vez y emitir con
     distintas UV/color (mismo `clip[]`/`vis` por poly), o al menos reusar el
     `clip[]` local dentro del loop de luces. Requiere medir; el presupuesto de
     luces mundo por defecto es 4.
9. **Caché de luz de vértice estática (hipótesis)**:
   - `PVR_LightVertex` recalcula cada frame aunque solo cambien lightstyles,
     dlights o cvars de intensidad/overbright/saturación. Con estilos quietos
     y sin dlights, cachear color por vértice/superficie con invalidación
     ahorraría el bake por vértice; cuesta RAM (posiblemente prohibida en
     hunk/zone) y hay que medir con `pvr_lightmaps 0` antes de planteárselo.

### 3.4 2D / HUD / UI

- **LUT de UVs de glifos** (`conchars` 16×16 = 256):
  - `R_DrawStringRow` y `R_DrawCharScaled` calculan por glifo `row/col`,
    `fcol/frow` y cuatro UVs con multiplicaciones (`pvr_draw.c:445-455,
    554-561`). Como las celdas son 1/16 exactas y los sprites empaquetan UV a
    16 bits, se puede precomputar por glifo los 3 pares `auv/buv/cuv` (o los
     `u0,v0,u1,v1`) una vez al cargar el atlas/fuente: 256 × ~8–16 B (~1.5–4 KB)
    y elimina casi toda la aritmética UV por glifo. Es la misma idea que la
    LUT de normales del alias (clave discreta 0..255, uso repetido).
- **Quads 2D no-texto (`PVR_Draw2DQuad`, `PVR_Draw2DFill`, `PVR_PolyBlend`,
  `PVR_DrawRawFrame`, dither)**: siguen emitiendo 2 triángulos (6 bloques) en
  bucles manuales. Un strip zig-zag de 4 vértices (4 bloques) ahorra 2
  bloques/quad; **pero** el laboratorio `pvrlab` midió que para glifos
  pequeños `STRIP4` subía `OPB overflow` +25 % frente a `TRIS6`/`SPRITE`
  (`IA/PLAN-hud-sprite-pvr.md` §3), así que no aplicar a ciegas a glifos
  (ya son sprites) y medir en quads grandes/fills; el ahorro absoluto en HUD
  suele ser pequeño. No convertir `PVR_Draw2DQuad` a sprite TA sin resolver
  el truncado de UV 16-bit para UVs arbitrarias del atlas (la decisión del
  plan HUD fue dejarlo como polígono).
- **Cinemática (`R_DrawStretchRaw`, `pvr_draw.c:1045-1099`)**:
  `Mem_Zero(dst, sw*sh*2)` se ejecuta cada frame sobre todo el scratch POT
  aunque solo cambie la región `cols×rows`; el padding solo hace falta al
  crear/crecer o si cambian las dimensiones. Mover el zero a la inicialización
  (o limpiar solo bordes al cambiar tamaño) evita un memset grande por frame de
  vídeo; no está medido, pero es directo.

### 3.5 GL / GLdc (mismo objetivo, otro renderer)

- **Compartido ya**: `R_LerpVerts` single-frame fast path, `r_lightpacktable`,
  `fanstrip` (los modelos cocinados se convierten una vez para ambos),
  MCMD decode/pool, `r_flare` stagger/frustum-cull, `r_shadows` pool,
  `r_world` walk, `r_particle` helpers.
- **No transferido a GL**: `gl_mesh.c:43-189` sigue calculando
  `shadedots[index]` + `shadelight` + `r_lightpacktable` **por índice glcmd**
  (no por vértice único) y sin LUT de 256 normales. En GLdc eso puede ser un
  win equivalente al de PVR (el array `s_lerped` ya existe por `index_xyz`; se
  puede añadir un array de color por vértice único/LUT). La ruta MCMD estática
  (slot 0/1) tampoco dispara el fast path `v==ov` en GL; ver §4.
- **LUT de color de partículas** (`r_particle.c`) beneficiaría también al quad
  path GL; el point path de GL puede usar la misma LUT.
- **Quad strip de partículas**: GL dibuja `GL_TRIANGLES` con 6 vértices por
  partícula (`gl_main.c:549-598`); GL tiene `GL_TRIANGLE_STRIP` pero un
  draw call por partícula no compensa; probablemente no portar tal cual. GL
  ya reutiliza scratch por frame (`R_ParticleScratch`, `gl_main.c:458-504`),
  buena práctica que PVR no necesita (no alloca por partícula).

### 3.6 Fuera del render (breve)

Patrones que sí cruzan de subsistema:
- LUT/precompute de clave discreta pequeña + umbral de rentabilidad.
- Hoist de invariantes de bucle (por pase/superficie/entidad).
- Emitir/escribir sin estructuras intermedias; caché local de puntero global.
- Pools/scratch precalentados y sin malloc en caliente; fallback explícito.
- Cachear resultados inmutables con verificación (checksum FNV del atlas
  dinámico, allowlist `glow.list`, caché negativa de texturas).
- Instrumentación barata por IDs y apagada en release; medir antes de tocar.
No hay una transferencia directa de "alias emit" a sonido o fs; allí ya hay
optimizaciones propias (ADPCM/AICA, streaming MCBSP, VMU codec).

## 4. Candidatos priorizados (para hacer A/B uno a uno)

| Prioridad | Cambio propuesto | Archivos | Riesgo / precondición |
|---|---|---|---|
| P1 | **Lista compacta de superficies visibles** en el walk base + reutilizarla en LM/glow/Q3/alpha; prefetch en esos walks | `pvr_surf.c`, `refresh/r_world.c` | Medio; medir `FrzDC`/`reg` y memoria; D-cache 16 KB |
| P1 | **Emitir `glpoly_t` directo** en `PVR_SubmitWhitePoly`/`GlowPoly` (sin arrays `uu/vv/col`) | `pvr_surf.c:661-682,1548-1589,458-601` | Bajo; mismo orden/EOL; validar visual + counters |
| P2 | **Usar `PVR_ClipAndSubmitQuad`** en sprite, sky, flare y beam 2D con orden de esquinas rotado para conservar diagonal/winding | `pvr_sprite.c`, `pvr_sky.c`, `pvr_flare.c`, `pvr_alias.c` (beam) | Bajo; verificar clip cerca del plano y UVs |
| P2 | **Hoist de ejes de vista** para partículas y billboards (1 FTRV por origen en vez de 4) + LUT de color de paleta | `pvr_particle.c`, `pvr_sprite.c`, `pvr_flare.c`, `pvr_rmath.c`, `refresh/r_particle.c` | Bajo/medio; validar píxeles cerca del near; medir FPS/timer en escena con partículas |
| P2 | **Hoist de pantalla de fans** (agua subdividida, disco flashblend, tubo beam 3D) | `pvr_warp.c`, `pvr_light.c`, `pvr_alias.c`, helper en `pvr_clip.c` | Medio; reutilizar `s_scr`/vis por vértice; fallback exacto al clipper |
| P2 | **`last_e` + hoist `AngleVectors`** en `PVR_DrawWorldGlow` (entidades) y `PVR_DrawDlightsQ3` (entidades) | `pvr_surf.c:1344-1537,1831-1861` | Muy bajo; copiar patrón de `PVR_DrawEntityLightmaps` |
| P2 | **Fan→strip de agua en carga** (opcional tras P2 hoist) | `refresh/r_warp.c` o rewrite load-time con validación | Medio; cambia layout/UVs dinámicas; solo si métricas lo justifican |
| P3 | **LUT UV de glifos** (`conchars` 0..255) en 2D | `pvr_draw.c`, `pvr_image.c`/atlas | Bajo; validar texto pixel-idéntico y memoria (~2–4 KB) |
| P3 | **Agrupar glow mundo por imagen** si `R_GlowImgs` confirma pocas distintas por frame | `pvr_surf.c:1760-1871` | Bajo/medio; necesita buffer/lista acotada |
| P3 | **MCMD frame==oldframe con remap a un solo slot** para activar el fast path `v==ov` del lerp | `pvr_alias.c`, `gl_mesh.c`, `models/models.c` | Bajo; ahorra copia slot0→1 y mitad de lerp en modelos estáticos; validar glow/snapshots |
| P3 | **Agrupar Q3 dlights por poly** (transformar una vez, emitir por luz) | `pvr_surf.c:1194-1334` | Medio; medir escenas con varias luces activas |
| P4 | **Cinemática: no cero el scratch completo cada frame** | `pvr_draw.c:1057-1064` | Bajo; limpiar bordes al cambiar tamaño; medir vídeo CPU |
| P4 | **Directo con `dr` local** en partículas/2D/mundo | `pvr_particle.c`, `pvr_draw.c`, `pvr_surf.c:533-544` | Bajo; microoptimización, medir aislado |

Criterio de medición: mismo viewpoint fijo y mismo binario debug con
`cl_metrics_profiling` + `metrics_dump`, y A/B de una sola cosa por commit.
Para partículas, usar una escena con muchas partículas visibles (el dump
conocido no tenía ninguna); para mundo, mirar `PVR_RegMs`/`FrzDC` y
`R_WorldLightmap`.

## 5. Trampas y límites (por qué no copiar a ciegas)

- **D-cache 16 KB**: un caché de 32 KB por draw midió net-zero; acumular datos
  de pantalla de todo el mundo entre pases puede ser peor que recomputar.
- **Disciplina TA**: todo strip termina en EOL; nada de headers sin vértices;
  el orden OP→TR→PT es estricto y KOS descarta reabrir una lista cerrada.
- **Near-plane**: nunca saltar el clipper en geometría que pueda cruzar el
  near; conservar winding en triángulos clipados (paridad de strips).
- **OPB/TA trade-offs**: menos vértices no siempre es mejor en todos los
  frentes: `STRIP4` de glifos pequeños empeoró `OPB overflow` (+25 %) aunque
  bajara vértices; los sprites ganaron en todo (`pvrlab` §3).
- **Precisión**: compactar UV a 16 bits es exacto en celdas 1/16 de glifos,
  pero para UVs arbitrarias de atlas/pics puede desplazar texels; no convertir
  2D no-texto a sprites sin validar.
- **SH-4 FPU**: nada de `double` en rutas con FTRV/FIPR (PR=1 + FTRV cuelga
  TA/HW); usar `float`, `fsrra`+Newton solo con `w>0` garantizado.
- **El coste del emisor no es siempre el píxel**: con `rnd` (TA) dominante,
  microoptimizar instrucciones cuando el vertex buffer está casi lleno rinde
  poco (`AGENTS.md` §4); decidir con `PVR_VtxBuf`/`PVR_TAHot` y `reg` vs `rnd`.
- **Medición debug**: el overlay `all` costó ~5 ms/frame; usar `sys/game` y
  contadores/timers con profiling activo; no leer métricas de overlays/menu
  como si fueran frame real (`IA/investigacion-metricas.md` §8).

## 6. Notas sobre documentos de `IA/` (para no repetir errores)

- `IA/PLAN-sh4der-pvr.md` (2026-11-29) es un **plan**: `pvrx`, `guard`,
  `softfade`, `lens`, `torch`, `spark`, `motes`, `bloom`, `fault` **no están**
  en el árbol actual (verificado con búsqueda); no contarlos como hechos.
- `IA/PLAN-hud-sprite-pvr.md` (2026-12-20): la integración de sprites de
  glifos **sí** está aplicada y coincide con el código; su prototipo de vertex
  DMA es solo `stuff/experiments/pvrlab` (`pvr_backend.c` sigue con
  `dma_enabled=0`). Su medición de `reg` subiendo es ruido de 1 frame; `frame`
  no cambió y `rnd`/vtx bajaron.
- `IA/investigacion-metricas.md` (2026-12-12) tiene números útiles pero
  **anteriores** a la overhaul de alias del 20-dic (y a sprites HUD); su
  recomendación de "vertex por defecto" no se aplicó (`pvr_lightmaps` sigue
  default 1) y sus timers de alias no son el estado actual.
- `IA/archivado/*` (planes de octubre/noviembre, incluido `analisis-ps2.md`):
  válidos como ideas/lecciones históricas, pero describen un árbol y cuellos
  de botella anteriores (p. ej. "alias emit submit/SQ-bound" antes de
  `183bf1b2/16acfec0/6f520558`). Verificar siempre en código/commit.
- Los mensajes de commit también pueden quedar desfasados respecto al árbol:
  p. ej. un commit antiguo menciona caché de `FindImage` 256→1024, pero el
  árbol actual define `FINDIMAGE_CACHE_BITS 6` (64 entradas) en
  `refresh/r_image.c:308`. Mandan el árbol y el binario medido.

## 7. Referencias rápidas de código

- Alias PVR: `src/backends/video/pvr/pvr_alias.c`
- Clipper: `src/backends/video/pvr/pvr_clip.c`
- Partículas: `src/backends/video/pvr/pvr_particle.c`,
  `src/backends/video/refresh/r_particle.c`,
  `src/backends/video/models/particles.c`
- Sprites/sky/flares/beam/dlights: `pvr_sprite.c`, `pvr_sky.c`,
  `pvr_flare.c`, `refresh/r_flare.c`, `pvr_alias.c` (`PVR_DrawBeam`),
  `pvr_light.c`
- Mundo/lightmaps/agua: `pvr_surf.c`, `pvr_lightmap.c`, `pvr_warp.c`,
  `refresh/r_world.c`, `refresh/r_warp.c`, `refresh/r_light.c`
- 2D/contexto: `pvr_draw.c`, `pvr_context.c`, `refresh/r_image.c`,
  `pvr_image.c`
- Modelos/decode: `models/mcmd2.c`, `models/models.c`, `models/fanstrip.c`,
  `refresh/r_alias.c`
- Estado TA/métricas: `pvr_backend.c`, `pvr_rmath.c`, `pvr_cvar.c`,
  `refresh/r_cvar.c`

---

## 8. Investigación en ports de Quake (2026-12-22)

Alcance: revisión de código de cuatro ports de Quake/Quake II para buscar
técnicas de render de mundo, lightmaps, glow, geometría y texturas aplicables
a Makroncast PVR. Los cuatro repositorios se actualizaron con
`git pull --ff-only` antes de revisar; los números de línea y commits de abajo
son los del árbol actual.

### 8.0 Repositorios y commits revisados

Ruta base: `/home/daniel/Documents/projects/q2_sourceports/`.

| Repo | Commit | Fecha | Nota del pull |
|---|---|---|---|
| `quakespasm-dc` | `8a4eb1fc` | 2026-07-20 | Ya actualizado |
| `quake2-ps2` | `8bfc5ed` | 2026-12-16 | Actualizado `7cbbdbc → 8bfc5ed`; migración Makefile→CMake y cambios de frame log/profile, sin cambios en `renderer/lightmap.cpp`, `renderer/view.cpp` ni `renderer/model_load.cpp` |
| `q2dos` | `c031c582` | 2026-11-13 | Ya actualizado |
| `nuquake_enhanced` | `fca65dc` | 2026-06-12 | Ya actualizado (rama main en EOL según README) |

### 8.1 Resumen ejecutivo de hallazgos

1. **Vértices redundantes en las caras BSP (el hallazgo más importante)**:
   los mapas Q2 contienen duplicados exactos, vértices colineales continuos y
   espigas zero-area (`A→B→A`) de los T-junction splits de qbsp. nuQuake los
   elimina al construir `glpoly_t`; Quake II PS2 los retira/ignora al
   pre-triangular. Nuestros `.mcbsp` fusionados aún tienen **~24–25% de
   vértices de cara eliminables** (base1/power2/security), y ni el lab ni
   `PVR_EmitPoly` los limpian hoy.
2. **Q2-PS2 separa el lightmap en intensidad por píxel + croma por vértice**:
   la intensidad va en un atlas 8-bit (`Light8`) y se multiplica por píxel;
   el croma se muestrea una vez por vértice y se hornea en el color de vértice
   del pase difuso. Es lo contrario de nuestro `lm=vtx` (que mueve también la
   intensidad al vértice y por eso se ve mal).
3. **Texturas 8bpp paletted**: los tres ports de consola las usan, y el engine
   ya tiene soporte `PVR_TXRFMT_PAL8BPP` + 4 bancos de paleta en
   `pvr_image.c`, pero solo para pics/WAL fallback 8-bit. Ojo: nuestras
   texturas de mundo cocinadas son VQ (~4bpp + codebook) y pesan **menos** que
   8bpp raw; paletted de mundo no es una ganancia de VRAM aquí. El lightmap
   8-bit sí es una reducción real (16 KB vs 32 KB por atlas).
4. **Q2-PS2 pre-hornea el vértice de dibujo y la lista de triángulos**:
   `PolyVertex` de 32 B coincide con el `DrawVertex` de VU1 y `ModelTriangle`
   guarda índices `u8`; el gather copia una vez cada vértice único y solo
   emite los referenciados por triángulos no degenerados. Complementa la
   limpieza de vértices.
5. **QuakeSpasm-DC PVR evita el segundo pase a costa de calidad**:
   ilumina todo por vértice (`PVR_LightVertex`) y no sube atlas de lightmap;
   su comentario de que el modulate “fights the PVR list order” no nos aplica
   porque ya ordenamos `OP base → TR LM → TR glow`. Es el mismo trade-off que
   nuestro `lm=vtx`, no una solución de calidad.
6. **q2dos**: usa multitexture (2 TMUs) para base×LM en un solo pase de
   geometría, no portable a PVR2 (un solo TMU); sí es portable su
   `BATCH_LM_UPDATES` (rectángulo sucio por atlas y una subida por atlas/frame)
   y el filtrado de estilos/dlights para M3.
7. **NuQuake**: además de quitar colineales, usa lightmaps 8-bit
   `GL_COLOR_INDEX8_EXT` con paleta solo-alpha en el banco 1 y Direct Buffer
   GLdc por atlas; es el precedente Dreamcast de lightmap de 1 byte/texel,
   aunque Q1 es grayscale y Q2 es RGB.
8. **Descartes**: multitexture q2dos, VU1/clip hardware PS2, vertex lighting
   puro, texturas de mundo 8bpp como ahorro de VRAM, surface cache software de
   `ref_soft`, bake de glow/base×LM y `GL_NEARZ_CLIPPING_KOS` de GLdc. Detalle
   en §8.6.

### 8.2 Port por port

#### 8.2.1 QuakeSpasm-DC (`quakespasm-dc`, commit `8a4eb1fc`)

Renderer PVR nativo en `Quake/pvr_*.c`.

- **Mundo en un solo pase por vértice**: `Quake/pvr_rsurf.c:44-138`
  (`PVR_LightVertex`) muestrea el lightmap en el vértice, aplica lightstyles
  (`d_lightstylevalue`) y luces dinámicas en el vértice, y emite el color como
  `argb` con `MODULATE` en el pase OP. `Quake/pvr_rsurf.c:215-280` hace
  `PVR_SubmitLitPoly`/`PVR_DrawWorld`.
- **Sin atlas de lightmap en PVR**: `Quake/r_brush.c:743-751` comenta que
  cargan `surf->samples` y nunca muestrean el atlas; `r_brush.c:1186-1194`
  (`R_UploadLightmaps`) y `r_brush.c:1208-1214` (`R_RebuildAllLightmaps`) son
  stubs directos para PVR. Ahorra 1–2 MB de VRAM en mapas grandes, pero pierde
  intensidad por píxel.
- **Lighting por vértice cada frame**: `PVR_LightVertex` se recalcula por
  vértice en cada frame (no cachea colores por superficie); en Q1 el lightmap
  es gris de 1 byte y barato. En nuestro caso el lab ya hornea `polycolors` en
  carga, así que no hay nada que traer de aquí para el camino estático.
- **Glow/fullbright**: `Quake/pvr_rsurf.c:338-412` es un pase aditivo TR
  (`ONE,ONE`, color blanco) sobre la misma geometría, agrupado por textura. Es
  el mismo esquema que ya tenemos.
- **Texturas 8bpp paletted**:
  - `Quake/pvr_local.h:157-165`: 4 bancos de paleta (`STD`, `FBRIGHT`,
    `CONCHARS`, `NOBRIGHT`).
  - `Quake/pvr_image.c:27-35`: formato global `ARGB1555` para que el filtrado
    paletted siga a plena velocidad; el comentario advierte que `ARGB8888`
    reduce a la mitad el fill rate filtrado.
  - `Quake/pvr_image.c:251-278`: `PVR_UploadTextureIndexed` sube índices 8bpp
    con `pvr_txr_load_ex(..., PVR_TXRLOAD_8BPP)`, formato
    `PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_8BPP_PAL(bank)`; paletted siempre twiddled.
  - `Quake/pvr_texmgr.c:1003-1075`: `TexMgr_LoadImageIndexed` se usa solo si
    la textura tiene paleta global, POT exacta y no quiere mipmap;
    `pvr_texmgr.c:1060-1074` elige banco por flags.
  - `Quake/pvr_texmgr.c:878-960`: mipmaps solo para texturas cuadradas POT y se
    suben como cadena twiddled RGB565/ARGB4444; en `pvr_texmgr.c:1211` se
    desactiva `TEXPREF_MIPMAP` en el path PVR.
- **Path GL/GLSL**: `r_world.c:548-901` define un shader que combina
  `Tex * LMTex + FullbrightTex` y `r_world.c:1172-1189` usa
  `R_DrawTextureChains_GLSL` en GL; en `PLATFORM_DREAMCAST` sin PVR también
  existe el path de dos pases `R_DrawTextureChains_TextureOnly` +
  `R_DrawLightmapChains` (`r_world.c:1181-1189`). No aplica al PVR nativo de
  un TMU.
- **Direct SQ y context cache**: `pvr_local.h` documenta el modelo (sin listas
  GLdc en RAM, SQ directo, contexto cacheado). El engine/lab ya trabajan así.

#### 8.2.2 Quake II PS2 (`quake2-ps2`, commit `8bfc5ed`)

Renderer en `src/ps2/renderer/`, README técnico en `README.md:725-762`.

- **Lightmap partido intensidad/croma**:
  - `src/ps2/renderer/lightmap.h:1-25,55-75`: un luxel se parte en intensidad
    (atlas `Light8` de 1 byte/texel, vía CLUT de rampa de luz) y croma (espejo
    RGB565 en RAM de EE).
  - `src/ps2/renderer/lightmap.cpp:428-500` (`StoreLightmap`): `max = max(r,g,b)`
    define intensidad; si `max > 255` reescala proporcionalmente para conservar
    tono; el croma se normaliza a máximo 255 y se empaqueta 5:6:5.
  - `src/ps2/renderer/lightmap.cpp:504-567`:
    `SampleVertexColor`/`CacheSurfaceVertexColors` muestrean el croma bajo cada
    vértice (UV de lightmap) y lo guardan en `PolyVertex::rgba`; se llama una
    vez tras construir polígonos y se repite solo si el lightmap cambia.
  - `src/ps2/renderer/view.cpp:1037-1090`: el pase de lightmap reutiliza los
    vértices horneados (`bakedVertices`, `patchLightmapUVs`) y sustituye las UV
    por las de lightmap; el color del pase LM es `kFullBright` (solo
    intensidad).
  - `src/ps2/renderer/view.cpp:1234-1310` (`DrawLightmapChains`): segundo pase
    con la misma geometría y transform, `DrawFlags::Modulate` (blend
    `Cd * As`, sin escribir depth) para multiplicar por la intensidad por
    píxel. El croma ya viajó en el color de vértice del pase difuso.
  - `README.md:751-762` lo resume como: la intensidad se queda a resolución de
    píxel y el croma (que varía poco) a resolución de vértice.
- **Estilos animados y luces dinámicas**:
  - `src/ps2/renderer/lightmap.cpp:630-712` (`ChainSurface`): reconstruye una
    superficie solo si un lightstyle se movió más que
    `ps2_lightstyle_epsilon` (default `0.3`, `lightmap.cpp:178`) o si una luz
    dinámica la tocó; guarda `cachedLight` y `lightmapDynamicFrame` para
    restaurar la iluminación estática cuando la luz se va.
  - `src/ps2/renderer/view.cpp:341-404`: modo `ps2_dynamic_lightmaps=2` aplica
    hasta N luces dinámicas por vértice en VU1 durante el pase LM, dejando el
    atlas estático sin rebuild.
  - `src/ps2/renderer/lightmap.cpp:353-425` (`AddDynamicLights`) usa distancia
    octogonal (`max + min/2`) para luces por luxel, sin sqrt.
- **Triangulación y vértices degenerados**:
  - `src/ps2/renderer/model_load.cpp:818-890`: `IsDegenerateEdge`/`TestTriangle`
    rechazan aristas nulas y retiran vértices duplicados durante el sweep de
    ear-clipping.
  - `src/ps2/renderer/model_load.cpp:898-1040`: `TriangulatePolygon` rellena
    `ModelTriangle` con índices `u8`; comenta que las espigas de T-junction
    dejan menos triángulos que `numVerts-2` y los huecos quedan a cero/no se
    dibujan.
  - `src/ps2/renderer/model.h:117-140`: `PolyVertex` (32 B) coincide con el
    `DrawVertex` de VU1 (posición, UV difusa, color, UV lightmap); `ModelTriangle`
    son 3 bytes.
  - `src/ps2/renderer/view.cpp:1001-1091`: `s_polyVertexCache` ensambla cada
    vértice único una vez por polígono y el bucle de triángulos solo copia;
    comenta la medición de **12.05 emisiones por superficie frente a 6
    vértices únicos**. El pase LM copia desde los vértices del loader y
    parchea UV/color.
  - `src/ps2/renderer/model_load.cpp:1042-1114`: `BuildPolygonFromSurface` deja
    ya horneadas las UV difusas y de lightmap (incluido `srcWidth/srcHeight` y
    medio luxel) en `PolyVertex`.
- **Texturas/CLUTs**: `README.md:725-734` y `texture.h:75-82`: mundo/modelos
  en `Palette8` (1 byte/texel, `PSMT8` + CLUT global de 256 colores), CLUTs
  extra para intensidad/alpha rampa y `Light8` para lightmaps; el GS filtra
  después del CLUT (`texture.cpp:991`).
- **Otros**: `ps2_st_rebase` (`CVARS.md:47`) desplaza UVs de pared por
  múltiplos enteros para conservar precisión; `README.md:763-820` describe
  VU1 transform/clip/GS packets y el frame chain; `src/ps2/renderer/vu1.h`
  exige que ambos pases usen el mismo microprograma para que el clipping
  coincida (mismo problema de seams que nuestro near-clip).
- **Lo no portable**: VU1 hace FTRV/clip/cull y construye paquetes GS; PVR2 no
  tiene motor de vértices. El EE de PS2 también copia vértices dos veces, pero
  no hace la matemática de transformación en CPU. Nuestra caché de pantalla
  imita esa parte; no elimina la transferencia al TA.

#### 8.2.3 q2dos (`q2dos`, commit `c031c582`)

- **Multitexture**: `ref_gl/gl_rsurf.c:984-1075` (`R_RenderLightmappedPoly`)
  dibuja con `glMultiTexCoord2fARB(GL_TEXTURE0/1)` y `R_DrawTextureChains`
  (`gl_rsurf.c:794-860`) activa dos TMUs; `ref_gl/gl_rmain.c:1135-1139` tiene
  el cvar `gl_ext_multitexture` (default depende del build; el comentario dice
  que en muchos casos baja FPS en esa época). No portable: PVR2 tiene un TMU.
- **Batching de actualizaciones de lightmap** (`BATCH_LM_UPDATES`):
  - `ref_gl/gl_rsurf.c:870-929` (`R_UpdateSurfaceLightmap`): si cambió algún
    `cached_light` o hay `dlightframe`/`cached_dlight`, reconstruye el bloque
    de esa superficie en un buffer RAM (`lightmap_update[atlas]`) y acumula un
    rectángulo sucio `lightrect[atlas]`.
  - `ref_gl/gl_rsurf.c:931-981` (`R_RebuildLightmaps`): recorre solo atlases
    modificados y hace **una** `glTexSubImage2D` por atlas con el rect sucio
    (o ancho completo si no hay `glPixelStorei`), reseteando luego el rect.
  - Se llama antes de dibujar cadenas con multitexture (`gl_rsurf.c:824-842`),
    y también desde `R_RenderLightmappedPoly`/`R_RecursiveWorldNode` según
    build (`gl_rsurf.c:1154-1182,1410-1431`).
  - Aplicable a nuestro M3 de lightmaps dinámicos/animados: rebuild solo de
    superficies sucias + una subida por atlas/frame; PS2 añade el epsilon de
    estilo para no reconstruir oscilaciones invisibles.
- **Surface cache software**: `ref_soft/r_surf.c:439-648` (`D_SCAlloc`,
  `D_CacheSurface`) precompone textura×lightmap por superficie/mip en RAM y lo
  reutiliza mientras no cambien imagen/lightstyles/dlights. Es un bake dinámico
  en RAM; en PVR costaría VRAM y rompe reutilización de texturas/animaciones.
  No portar tal cual (mismo motivo por el que descartamos bakear glow).
- **Vertex arrays/CVA**: `ref_gl/gl_mesh.c:142-171` solo para modelos alias, no
  mundo; no aporta al pase de mundo PVR.

#### 8.2.4 nuQuake Enhanced (`nuquake_enhanced`, commit `fca65dc`)

GLdc en Dreamcast (`quake/dreamcast/vid_gldc.c`, renderer `quake/renderer/`).

- **Eliminación de colineales en caras**:
  - `quake/renderer/gl_rsurf.c:1298-1337`: al construir `glpoly_t`, elimina
    puntos colineales con `gl_keeptjunctions` (vector `this-prev` vs
    `next-prev` normalizados, epsilon `0.001`) y compacta el array.
  - `quake/renderer/gl_rmain.c:105`: default `gl_keeptjunctions = 0`;
    `quake/dreamcast/vid_gldc.c:251` lo fuerza a `0` en Dreamcast.
  - Nota: es el algoritmo clásico de Quake; no elimina duplicados exactos ni
    espigas si `next == prev` (el vector cero no supera el test de dirección),
    pero PS2 sí los retira al triangular. En nuestro caso hay que ampliar el
    test para duplicados/espigas.
- **Lightmaps 8-bit en Dreamcast**:
  - `quake/renderer/gl_rsurf.c:1388-1392`: en `_arch_dreamcast` usa
    `gl_lightmap_format = GL_COLOR_INDEX8_EXT`, `lightmap_bytes = 1`.
  - `gl_rsurf.c:1466-1479`: sube el atlas 128×128 8bpp con
    `glTexParameteri(GL_TEXTURE_2D, GL_SHARED_TEXTURE_BANK_KOS, 1)`.
  - `gl_rsurf.c:222-235`: `R_BuildLightMap` escribe `255 - light` en el índice.
  - `quake/renderer/gl_rmisc.c:49-65`: `VID_GenerateLighting` crea la paleta
    del banco 1 con `alpha = índice` y `RGB = 0` (`i << 24` en ARGB8888).
  - `gl_rsurf.c:457-560` (`R_BlendLightmaps`): en DC no cambia el blend (GLdc
    usa `SRC_ALPHA, ONE_MINUS_SRC_ALPHA` por defecto, `vid_gldc.c:196`), así
    que `Cd*(1-a)` con `a = 255-light` multiplica por la luz; además reserva un
    Direct Buffer GLdc para todos los vértices del atlas y hace un solo
    `glDrawArrays` (`gl_rsurf.c:523-557`).
  - `quake/renderer/gl_batcher.c:117-143`: batching de superficies por textura
    y `R_BatchSurfaceLightmap` para lightmap; en PVR ya agrupamos por textura/atlas.
- **Texturas 8-bit**: `quake/renderer/gl_draw.c:1369` (“always use 8=bit
  textures” en Dreamcast); `vid_gldc.c:139-146` activa
  `GL_EXT_shared_texture_palette` y sube `newPalette`.
- **GLdc Direct Buffer**: `gl_rmain.c:439-443,497-499,547-549,623-624,670-672,702-703`,
  `r_part.c:725-727`, `gl_batcher.c:117-138`, `gl_rsurf.c:529-557,616-640`.
  Es una extensión de GLdc para escribir en su buffer de comandos; el PVR
  nativo ya escribe directo por SQ.
- **`GL_NEARZ_CLIPPING_KOS`**: `vid_gldc.c:234` lo activa; `gl_draw.c:1031`
  lo desactiva para 2D. Es una facilidad de GLdc, no del renderer PVR nativo;
  el clipper SH-4 sigue siendo necesario (el propio handbook de Holly dice que
  el hardware no sustituye el clip de near plane de la aplicación).

### 8.3 Contexto medido en bsplab (para enlazar con los ports)

Campaña previa (antes de `cln` y de los modos split; los ficheros actuales
`logs/BSPLAB00..07.TXT` se reemplazaron por la campaña de §8.3.1, estos
valores son históricos) sobre `base1`, vista `(-379,-460,-82) yaw=76`, 555
superficies visibles, 13 atlases LM, VRAM 1,386,496 B, `pvr_err` todo a 0
salvo `isp=1` constante.

| Log | near | cache | lm | glow | pvr_rnd (µs) | pvr_reg (µs) | frame_us | cpu_base | cpu_lm | cpu_glow |
|---|---:|---:|---|---|---:|---:|---:|---:|---:|---:|
| 00 | 0 | 0 | pix | add | 9049 | 18419 | 22730 | 8839 | 8926 | 184 |
| 01 | 0 | 0 | pix | vtx | 9117 | 18594 | 22906 | 9171 | 8925 | 1 |
| 02 | 1 | 1 | pix | add | 8761 | 16546 | 20872 | 12135 | 3838 | 80 |
| 03 | 1 | 1 | off | add | 5433 | 12729 | 17061 | 12134 | 1 | 106 |
| 04 | 1 | 1 | pix | off | 8768 | 16454 | 20795 | 12134 | 3838 | 1 |
| 05 | 0 | 1 | pix | add | 9096 | 16546 | 20873 | 12148 | 3825 | 80 |
| 06 | 0 | 1 | pix | vtx | 9085 | 16854 | 21168 | 12534 | 3824 | 1 |
| 07 | 0 | 1 | pix | off | 9086 | 16454 | 20796 | 12133 | 3839 | 1 |

Hallazgos de ese A/B:

- La caché de geometría clipeada (`lab_pvr.c:914+`, `use_cache` en
  `lab_pvr.c:1246+`) reduce la CPU de `lm=pix` en `base1` de 8.926 a 3.825 ms
  y `frame_us` de 22.73 a 20.87 ms, pero **sube `cpu_base` 3.31 ms**.
- Causa medida en desensamblado: `lab_cache_push` (`lab_pvr.c:135+`) no se
  inlina; genera `_lab_cache_push.isra.0` con frame de 40 B y conversiones
  `fpul` por vértice (~0.82 µs/vértice). Es un objetivo de optimización
  evidente: inline, preasignar capacidad y cachear solo superficies que se
  reutilizan.
- `pvr_reg` sigue casi exactamente a `cpu_base+cpu_lm+cpu_glow+cpu_hud`
  (18.398 ms vs 18.419 sin caché; 16.527 vs 16.546 con caché): mide el tiempo
  de alimentación/registro desde `pvr_scene_begin`, no solo trabajo del TA.
- La caché solo debe activarse cuando `lm=pix` está activo (o glow masivo); en
  log 03 (`lm=off, glow=add, cache=1`) cachea las 547 superficies base para
  reutilizar 9 de glow, sube `cpu_base` a 12.1 ms y deja `frame_us=17.06 ms`.
- `glow=add` con 9 superficies cuesta ~80 µs CPU/92 µs reg y ~10–47 µs rnd;
  `glow=vtx` cuesta ~386 µs extra en base (offset color en todos los vértices
  base) y no gana GPU en esta vista.
- `near=1` ahorra ~318–335 µs de `pvr_rnd` (~3.5%) en esta vista de base1;
  antes en power2/security se midió ~7–15%.

### 8.3.1 Campaña HW 2: `cln`, `lm` y glow (`BSPLAB00..18`, 2026-12-22)

Vistas de referencia: `base1 (-379,-460,-82) yaw=76` y
`power2 (544,899,46) yaw=156`, 180 frames por captura, bilineal, cache
desactivada salvo donde se indica. `pvr_err` da `strip/input/ovf/opb=0` e
`isp=1` constante en toda la campaña (también en las capturas base), sin
relación con los modos.

**A/B de `cln` (misma vista, `lm=off`, `glow=off`)**

| Mapa / logs | `clean` | `cpu_base` µs | `pvr_reg` µs | `pvr_rnd` µs | `vtx_bytes` | `verts` | `strip_fast/fan` | `clip/drops` |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| base1 01/02 | 0 | 9751 / 9710 | 10061 / 10019 | 5864 / 5863 | 125069 | 4031 | 418 / 129 | 14 / 0 |
| base1 00/03 | 1 | 7293 / 7331 | 7586 / 7639 | 5660 / 5719 | 99528 / 101645 | 2955 | 464 / 83 | 14 / 0 |
| power2 13 | 0 | 9603 | 9914 | 7727 | 127004 | 4251 | 438 / 86 | 49 / 20 |
| power2 11/12 | 1 | 7211 / 7255 | 7513 / 7567 | 7478 / 7548 | 95724 / 97842 | 2915 | 438 / 86 | 35 / 7 |

- En `base1`, `cln` baja `cpu_base` ~2.42 ms (−24.9 %), `pvr_reg` ~2.43 ms
  (−24.2 %), `pvr_rnd` ~0.17 ms (−3.0 %) y `vtx_bytes` ~24.5 KB (−19.6 %);
  los vértices emitidos bajan de 4031 a 2955 (−26.7 %). Además 46 caras pasan
  de fan a fast strip (`clean` elimina degenerados que rompían convexidad).
- En `power2`, `cln` baja `cpu_base` ~2.37 ms (−24.7 %), `pvr_reg` ~2.37 ms
  (−23.9 %), `pvr_rnd` ~0.21 ms (−2.8 %), `vtx_bytes` ~30.2 KB (−23.8 %);
  vértices 4251→2915 (−31.4 %), clips 49→35 y drops 20→7.
- `frame_us` está capado por vsync (~16.1 ms) en `lm=off` en ambas vistas; el
  ahorro real se ve en CPU/reg/rnd/vtx. `cache=1` con `lm=off` (logs 04/05) es
  inerte, como se esperaba.

**A/B de modos de lightmap y glow (con `clean=1`)**

| Mapa / log | `lm` | `glow` | `frame_us` | `cpu_base` | `cpu_lm` | `pvr_reg` | `pvr_rnd` | `vtx_bytes` | `polys` | `verts` |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| base1 00/03 | off | off | 16114 | 7293/7331 | 1 | 7586/7639 | 5660/5719 | 99.5/101.6 KB | 547 | 2955 |
| base1 06 | pix | off | 19032 | 7310 | 7294 | 14904 | 8858 | 169.2 KB | 1086 | 5878 |
| base1 07 | pix | add | 19237 | 7321 | 7281 | 15092 | 8877 | 171.0 KB | 1095 | 5944 |
| base1 08 | vtx | add | 16113 | 7425 | 1 | 7922 | 5703 | 103.6 KB | 556 | 3021 |
| base1 09 | s16 | add | 19240 | 7445 | 7165 | 15100 | 8876 | 171.0 KB | 1095 | 5944 |
| base1 10 | s88 | add | 19449 | 7441 | 7160 | 15087 | 11447 | 171.1 KB | 1095 | 5944 |
| power2 11/12 | off | off | 16107 | 7211/7255 | 1 | 7513/7567 | 7478/7548 | 95.7/97.8 KB | 524 | 2915 |
| power2 14 | pix | off | 19436 | 7236 | 7302 | 14843 | 10253 | 162.5 KB | 1048 | 5830 |
| power2 15 | pix | add | 19447 | 7273 | 7246 | 14943 | 10311 | 163.1 KB | 1059 | 5878 |
| power2 16 | vtx | add | 16108 | 7382 | 1 | 7824 | 7482 | 98.4 KB | 535 | 2963 |
| power2 17 | s16 | add | 19571 | 7368 | 7259 | 15049 | 10275 | 163.1 KB | 1059 | 5878 |
| power2 18 | s88 | add | 20279 | 7353 | 7270 | 15044 | 12792 | 163.1 KB | 1059 | 5878 |

- **`lm=pix`**: segunda pasada completa; `base1` añade ~7.29 ms CPU+TA y
  ~3.2 ms raster sobre `off`; `power2` ~7.30 ms CPU+TA y ~2.7 ms raster. El
  glow `add` cuesta poco con pocas superficies: base1 +185 µs CPU / +9
  superficies / +66 vértices; power2 +123 µs CPU / +11 superficies / +48
  vértices, sin cambio de raster apreciable.
- **`lm=vtx`**: una sola pasada; frente a `pix+glow` ahorra ~3.1–3.3 ms de
  `frame`, ~7.1–7.2 ms de `pvr_reg`, ~2.8–3.2 ms de `pvr_rnd` y ~65–67 KB de
  `vtx_bytes`. Frente a `off` solo añade ~130–150 µs de `cpu_base` y ~150 µs
  de glow. Es la opción más rápida con diferencia, pero la calidad es la
  aproximación por vértice ya descrita (y no ilumina superficies sin atlas
  LM). Buena candidata solo si se acepta ese compromiso visual o para
  superficies/objetos concretos.
- **`lm=s16`**: mismo coste que `pix` dentro del ruido en ambas vistas
  (`base1`/`power2`: CPU base/LM, `pvr_reg`, `pvr_rnd`, `vtx_bytes` y
  geometría prácticamente iguales; `base1` `pvr_rnd` 8876 vs 8877 µs,
  `power2` 10275 vs 10311 µs). Si en producción se guarda solo el atlas de
  intensidad y se elimina el RGB, ahorra VRAM: `base1` 452608→239616 B
  (~208 KiB), `power2` 870400→460800 B (~400 KiB). El problema es la pérdida
  de croma local (azules de `security`), no la velocidad: la paleta RGB565
  filtra a plena velocidad.
- **`lm=s88`**: sin ventaja de calidad sobre `pix` (sigue sin croma por
  píxel) y penaliza claramente el raster: `base1` 11447 vs 8876 µs (+2.57 ms,
  +29 %), `power2` 12792 vs 10275 µs (+2.52 ms, +24.5 %); `frame_us` sube
  ~0.2 ms en base1 y ~0.7 ms en power2. Descartado.
- **`cac` optimizado**: en esta campaña solo hay `cache=1` con `lm=off`
  (logs 04/05), donde no hay replay y por tanto no se mide. Queda pendiente
  un A/B `cache=0/1` con `lm=pix`.

**Congelación fuera del mapa**: no es un límite de vértices del emisor, es
un fallo de visibilidad del lab. `lab_map_point_leaf()` devuelve una hoja de
cluster `-1` al salir al vacío; `mark_visible()` trataba `cluster < 0` como
"sin VIS" y marcaba **todas** las hojas/nodos, exponiendo el mapa entero
fuera de PVS (decenas de miles de vértices base+LM > 1 MB de vertex buffer
TA). Corregido en `lab_bsp.c`/`lab_pvr.c`: `lab_map_cluster_pvs()` devuelve
`NULL` para cluster/bitofs inválidos y `mark_visible()` deja sin marcar la
escena si el cluster es `-1`/fuera de rango; fuera del mapa se ve fondo vacío
en vez de colgar. Los tres binarios del lab se recompilaron sin warnings.

Nota posterior (misma fecha): se añadió la suite automática (START en el mapa
actual, sin tocar la vista; 14 casos) y el directorio `logs/BSPLAB00..18` se
reutilizó para nuevas tandas. En la primera tanda automática se congeló al
pasar del caso 6 (`cln_pix_glow_add`, report `BSPLAB05`) al 7
(`cln_pix_glow_add_cac`): el caché `g_cache` crecía con `realloc` dentro del
hilo de render en el primer frame de un caso con `cac=1`. Corregido en
`lab_pvr.c`: caché preasignado una vez en `lab_pvr_init` (16384 vértices,
sin `realloc` en render), solo se cachean fast strips y ante capacidad
agotada el caché se autodesactiva para el resto del frame (fallback normal,
sin asignar memoria).

### 8.3.2 Campaña HW 3: suite automática (12 lotes, 168 logs)

Con `analyze_logs.py` (en `stuff/experiments/bsplab/`, parser + tablas A−B +
CSV) sobre los 12 lotes completos × 14 casos = 168 reportes: 4 lotes
`fullVQ`, 5 `smallVQ`, 3 `rawSmall`; mapas `base1`/`power2`/`security`,
incluidos ángulos pesados adicionales de `base1` (`-994,206,14`) y `power2`
(`-342,1180,-67`). Todos completos; único `pvr_err` no nulo: un `isp=1` en
`BSPLABVQ69.TXT`, sin impacto apreciable.

- **`cln`**: gana en todos los mapas/vistas/variantes. En base (`lm=off`) baja
  `cpu_base`/`pvr_reg` 1.2–2.1 ms y `pvr_rnd` 0.1–0.3 ms, con −17 a −28 KB de
  `vtx_bytes` y −27 a −31 % de vértices visibles. En `pix+glow` ahorra
  2.4–4.1 ms de frame, 2.7–4.1 ms de `pvr_reg` y 1.3–2.0 ms de CPU en base+LM.
- **`cac`** (ya estable con el caché preasignado y solo fast-strip): ahorra
  ~0.34–0.50 ms de frame (donde no lo tapa vsync), ~0.2–0.6 ms de `pvr_reg`
  y ~0.2–0.9 ms netos de CPU (base +0.7–1.3 ms por escritura, LM −0.9–1.7 ms);
  cachea 232–471 superficies. En `s16` el efecto es el mismo. Mejora real
  pero moderada, no un multiplicador.
- **`near`** (nearest vs bilineal): −0.3 ms raster en base1, −0.6–0.7 ms en
  power2, −0.6 ms en los ángulos pesados y −1.1 ms (~10 %) en security.
- **Glow**: `add` cuesta poco con 9–13 superficies (base1/power2: +0.14–0.15
  ms `reg`), pero en security hay **86 superficies de glow**: +1.0 ms `reg`,
  +1.5 ms raster y +9.5 KB de vértices. `glow=vtx` evita esa pasada y gana
  −0.9 ms `reg` / −1.4 ms raster en security, pero en base1/power2 (pocas
  superficies) apenas compensa y suma ~8–10 KB de offset color.
- **Lightmap**: `lm=s16` empata con `pix` en todos los lotes (dentro de
  ±0.1–0.2 ms; VRAM de intensidad ~208 KiB en base1, ~400 KiB en power2,
  ~192 KiB en security si se elimina el atlas RGB), pero mantiene la pérdida
  de croma local. `s88` sigue descartado (+2.1–2.6 ms raster, ~+20–30 %).
  `lm=vtx` ahorra 3.4–4.3 ms de frame y 5.2–7.0 ms de `pvr_reg` donde no hay
  cap de vsync, con la calidad ya conocida.
- **Variantes de textura**: `fullVQ`, `smallVQ` y `rawSmall` tienen CPU/TA y
  geometría idénticos; `rawSmall` ≈ `fullVQ` en raster y `smallVQ` tiene una
  ligera ventaja en `power2` (~0.2–0.4 ms `rnd`) y casi nada en `base1`.

Decisiones del 2026-12-23:
- **`cln` implementado en el cook** (`stuff/tools/python/cook/mcbsp.py`,
  `_clean_ring_indices`): limpia los anillos render (`SEC_RSURFEDGE` +
  `firstedge/numedges` de `SEC_RFACE`) después de fusionar; conserva
  `texturemins/extents`, `lightdata`, colisión y resto de campos de cara
  intactos (probado en `--out` para base1/power2/security: 34557→28199,
  48854→39413, 27144→22108, igual que el lab). Los mapas del mirror hay que
  re-cocinarlos con `./mkdc cook --mcbsp --force`.
- **`glow=vtx` descartado**: pierde el efecto aditivo real del glow aunque
  ahorre raster en `security`.
- **Variantes `smallVQ`/`rawSmall` pospuestas**: ganancia muy pequeña, haría
  falta otro lab de comparación visual de texturas.
- **`s16` + `lm=vtx`**: combinar ambos no añade resolución de croma (los dos
  muestrean el lightmap en los mismos vértices; multiplicarlos duplicaría
  intensidad). Alternativa posible a evaluar si se retoma: híbrido por
  superficie `s16`/`pix` eligiendo `pix` en caras con varianza de croma alta
  (recupera los azules locales manteniendo parte del ahorro de VRAM).

### 8.3.3 Campaña HW 4: vertex DMA/híbrido en bsplab (2026-12-23)

80 logs (`BSPLAB00..79`), 5 lotes completos × 16 casos, solo `fullVQ`:
`base1` vista por defecto y ángulo pesado (`-988,209,19`), `power2` vista
por defecto y ángulo pesado (`-243,1176,-62`), `security`. Todos los
reportes completos; `dma_overflow=0` y `pvr_err` todo a cero.

Configuración: lab inicializado con `dma_enabled=1`; `dma=0` sin buffers
asignados (fallback híbrido SQ directo de KOS), `dma=1` con buffers RAM
OP/TR 640 KiB y PT 256 KiB totales (mitades 320/320/128 KiB por frame).

Resultado: **DMA no compensa** en el renderer de emisión directa:
- `base1` default: `pvr_buf` 16.18→19.16 ms (+2.98), `cpu_base`
  +1.35 ms, `cpu_lm` +1.38 ms, HUD +0.21, `frame_us` 20.35→23.41 (+3.06),
  `pvr_rnd` 8.96→8.91 (sin mejora).
- `power2` default: `pvr_buf` +2.93 ms, `cpu_base` +1.38, `cpu_lm` +1.30,
  HUD +0.21, `frame_us` 20.60→23.60 (+2.99), `rnd` −0.09.
- `security`: `pvr_buf` +2.48 ms, `cpu_base` +0.97, `cpu_lm` +1.07,
  HUD +0.21, glow +0.22, `frame_us` 16.07→19.04 (+2.97), `rnd` −0.11.
- Ángulos pesados: mismo patrón (+1.6–2.8 ms `pvr_buf`, +1.3–2.8 ms frame
  donde no lo tapa vsync).
- En modo DMA `pvr_reg` mide la TA/DMA tras `scene_finish` (~0.7–1.1 ms);
  en `dma=0` con `dma_enabled=1` los valores de `pvr_reg` de KOS salen
  erráticos (min 3 µs / max 19 ms) y no son comparables con campañas
  `dma_enabled=0`; para el A/B se usan `pvr_buf`, los timers CPU,
  `frame_us` y `pvr_rnd`.

Causa: nuestro renderer calcula y envía cada vértice directamente a la SQ
(almacén FIFO de la TA); pasar a DMA obliga a escribir antes cada vértice
en RAM cacheada y luego flushear esa RAM para que la lea el DMA.

**Corrección posterior (mismo día):** la implementación del lab tenía un
fallo: escribía los `pvr_vertex_t` (32 B) con stores escalares sobre el
buffer DMA cacheado sin reclamar la línea, provocando write-allocate
(fetch de 32 B por vértice) + writeback; sh4zam provee
`shz_dcache_alloc_line()` (`MOVCA.L`) precisamente para sobrescribir una
línea completa sin leer RAM, y KOS lo usa en `pvr_send_to_ta.s`. Además el
emisor común añadía una rama por vértice al camino directo y al replay de
`cac`. Corregido en `lab_pvr.c`: `shz_dcache_alloc_line()` por vértice en
DMA y por línea en headers/sprites, y bucles SQ/DMA separados en fast-strip
y replay. Binarios recompilados.

Nota de la campaña: el refactor para abstraer el emisor SQ/DMA añadió una
rama por vértice en el camino directo; por eso `cac` en esta tanda sale
~0.6–0.8 ms peor que sin caché (`cpu_lm` cacheado 7.11 vs antiguo 5.53 en
base1) y el baseline `dma=0` es más lento que la campaña §8.3.2.

### 8.3.4 Re-medición HW 5: DMA con `MOVCA.L` y bucles separados (2026-12-23)

80 logs nuevos (`logs/BSPLAB00..79`, campaña anterior en `logs/old/`), 5
lotes × 16 casos, solo `fullVQ`; vistas por defecto de `base1`/`power2`
(comparables con `logs/old`) más los ángulos pesados nuevos y `security`.
Todos completos, `dma_overflow=0`; únicos `pvr_err` no nulos: `isp=1/2`
preexistentes en `security` y un `isp=1` en `raw_pix_glow_add` del ángulo
pesado de `power2` (no específico de DMA).

Mejora real frente a la implementación anterior (mismas vistas por defecto):

| Vista / caso | Antes (§8.3.3) | Ahora | Cambio |
|---|---:|---:|---:|
| `base1` SQ `pvr_buf` / frame | 16.18 / 20.35 | 15.51 / 19.81 | −0.67 / −0.54 |
| `base1` DMA `pvr_buf` / frame | 19.16 / 23.41 | 16.85 / 21.21 | −2.31 / −2.20 |
| `base1` DMA−SQ frame | +3.06 | **+1.39** | −1.67 |
| `power2` SQ `pvr_buf` / frame | 16.23 / 20.60 | 15.55 / 20.27 | −0.68 / −0.33 |
| `power2` DMA `pvr_buf` / frame | 19.16 / 23.60 | 16.77 / 21.45 | −2.39 / −2.15 |
| `power2` DMA−SQ frame | +2.99 | **+1.18** | −1.81 |

- **DMA sigue perdiendo** tras corregir write-allocate: +1.18–1.46 ms de
  frame y +1.05–1.34 ms de `pvr_buf` en las vistas no tapadas por vsync,
  con `cpu_base` +0.26–0.45 ms y `cpu_lm` +0.56–0.73 ms; `pvr_rnd` no baja.
  Aun con `MOVCA.L` queda el coste de escribir 32 B/vértice en RAM cacheada,
  escribirla de vuelta para el DMA y que la TA la relea; la SQ directa evita
  ese ida y vuelta. **Descartar DMA en el engine.**
- **`cac` recuperado**: sin la rama por vértice vuelve a ganar en las vistas
  no capadas: −0.31 ms (`base1`), −0.49 ms (`power2`), −0.48 ms (ángulo
  pesado de `power2`) de frame y −0.40/−0.45 ms de `pvr_buf`; en `security`
  −0.56 ms de `pvr_buf` (el frame está tapado por vsync). En `s16` igual.
  `cac` queda re-validado como candidato a portar (RAM ~512 KiB, sólo
  fast-strip). Baseline SQ también recupera ~0.3–0.7 ms frente a §8.3.3.

### 8.4 Medición de redundancia de vértices BSP

Método: parseo directo de los `.mcbsp` fusionados de `gamedata/quake2/baseq2/maps/`
(`SEC 13 vertexes`, `14 edges`, `15 surfedges`, `19 faces`), reconstruyendo
cada anillo y clasificando:

- **duplicado**: vértice consecutivo igual al anterior/siguiente;
- **colineal continuo**: `cur-prev` y `next-cur` con cross ≈ 0 y dot > 0
  (equivalente a `gl_keeptjunctions` de nuQuake);
- **espiga**: `prev == next` con `cur` distinto (ida y vuelta zero-area);
- **limpieza iterativa**: eliminar duplicados + colineales + espigas y repetir
  hasta que el anillo deje de cambiar (aproximación de lo que hace
  `TriangulatePolygon` de PS2 al retirar vértices degenerados).

| Mapa | Caras | Vértices de cara | Duplicados | Colineales continuos | Espigas | Tras limpieza iterativa |
|---|---:|---:|---:|---:|---:|---:|
| `base1` | 6527 | 34557 | 2327 (6.7%) | 1059 (3.1%) | 2567 (7.4%) | 25900 (−25.1%) |
| `power2` | 9181 | 48854 | 3306 (6.8%) | 1633 (3.3%) | 3569 (7.3%) | 36552 (−25.2%) |
| `security` | 5275 | 27144 | 1773 (6.5%) | 938 (3.5%) | 1869 (6.9%) | 20717 (−23.7%) |

Son cifras sobre **todas las caras del mapa** (incluye submodelos/sky/warp;
habrá que medir la fracción visible en el lab). La fusión de `cook/fuse.py`
ya está aplicada en esos `.mcbsp`; la redundancia de vértices es adicional.

Nota de implementación (2026-12-22): la limpieza conservadora llevada al lab
(`lab_clean_ring` en `lab_bsp.c`: duplicados exactos, espigas exactas `A→B→A`
y colineales continuos con `dot>0`/cross≈0, sin tocar backtracks solapados)
deja `map_verts raw/clean` en la campaña HW actual (`BSPLAB00..18`):
base1 34557→28199 (−18.4%), power2 48854→39413 (−19.3%), security
27144→22108 (−18.5%). La cifra ~24–25% de la tabla incluía además backtracks
solapados que el algoritmo conservador preserva; el lab permite A/B (`cln`) y
valida visualmente. Corrección tras pruebas HW: el limpiador nunca elimina el
vértice 0 (origen de fan de las caras fusionadas/door frames) y corta en
cuanto quedan 3 vértices (antes una pasada podía retirar varios y dejar caras
de puerta con <3).

Estimación de memoria con los conteos actuales (alloc de `glpoly_t` con
alineado 32 B, excluyendo warp; y `surfedges` a 4 B/vértice): base1 ahorra
~25 KB de `surfedges` y ~189 KB de `glpoly_t`; power2 ~38 KB y ~288 KB;
security ~20 KB y ~152 KB. Es memoria de hunk/fichero, secundaria frente al
ahorro de CPU/TA/raster medido en §8.3.1.

Dónde están hoy los vértices redundantes en nuestro código:

- Lab: `lab_bsp.c:820-903` copia todos los `rf->numedges` a `polyverts`;
  `lab_emit_poly` transforma/emite todos.
- Engine: `refresh/r_lightmap.c:803-1040` (`LM_BuildPolygonFromSurface`)
  mantiene el anillo para el fan; `LM_DropColinear` (`r_lightmap.c:286+`) solo
  actúa dentro de `LM_EarClip` (`r_lightmap.c:587+`) para empaquetar lightmaps.
  `pvr/pvr_surf.c:396-447` (`PVR_RingIsConvex`) salta vértices degenerados solo
  para decidir convexidad; `PVR_EmitPoly` (`pvr_surf.c:479+`) emite los `n`
  vértices del anillo, incluidos duplicados/espigas.

### 8.5 Combinaciones que sugieren los ports

1. **Limpieza de vértices + caché clipeada**:
   - limpiar reduce el número de vértices de base, LM, glow, escritura y replay;
   - la caché ahorra FTRV/clip del segundo/tercer pase;
   - el replay sigue escribiendo 32 B por vértice al SQ; por eso la reducción
     geométrica es la palanca que baja el suelo de CPU/TA/GPU, no solo la caché.
2. **Limpieza + lista de triángulos/únicos de PS2**:
   - tras limpiar, el anillo es más simple (menos convexidad dudosa, menos
     fan inválidos, menos ear-clips).
   - Para caminos clipados/fan (no fast strip), una lista de triángulos con
     índices `u8` y caché de vértice único como PS2 evita recomputar
     intermedios y emite solo vértices referenciados. En PVR el strip convexo
     ya emite n vértices, así que el beneficio está sobre todo en el camino
     fan/clip y en el motor de lightmap.
3. **Intensidad 8-bit + croma por vértice (PS2) sobre PVR**:
   - El pase base usaría color de vértice = croma cacheado estático
     (`polycolors` ya existe en el lab) y el pase LM un atlas de intensidad de
     1 byte/texel.
   - El atlas LM de 32 KB (128×128 RGB565) pasa a 16 KB. En base1: 13 atlases
     416 KB→208 KB; power2: 25 atlases 800 KB→400 KB.
   - Hay que decidir paleta PVR: `ARGB1555` (32 niveles de gris, filtrado a
     plena velocidad) vs `ARGB8888` (256 niveles, filtrado paletted a mitad de
     velocidad según QuakeSpasm-DC). El índice 8-bit de intensidad puede
     mapearse a gris o a una rampa de 256 colores en `ARGB8888`.
   - No elimina el segundo pase de geometría; es una optimización de memoria y
     ancho de banda del pase LM y una forma de mantener calidad de color sin
     `lm=vtx`.
4. **M3 de lightmaps dinámicos**:
   - PS2 `ChainSurface`: no reconstruir si el estilo se movió menos que
     `epsilon` (`0.3`), reconstruir solo superficies tocadas por dlight,
     actualizar solo el croma de las superficies reconstruidas.
   - q2dos `BATCH_LM_UPDATES`: acumular rectángulo sucio por atlas y hacer una
     subida por atlas/frame. En PVR, si hay atlas dinámico, esto evita una
     subida por superficie y reduce `pvr_reg`/CPU; en un mapa estático no
     aplica porque los atlas se suben una vez en carga.
5. **`ps2_st_rebase`**: opcional; barato de probar si aparecen artefactos de
   precisión UV en paredes grandes con UVs muy lejanas al origen.

### 8.6 Qué no copiar (y por qué)

- **Multitexture de q2dos**: PVR2 tiene un solo TMU; no hay forma de hacer
  `T_base * T_LM * C` en un solo polígono. `q2dos` lo hace con dos TMUs
  (`glMultiTexCoord2fARB`) y en hardware GL; no aplica.
- **VU1/clip/backface de PS2**: PVR2 no tiene motor de vértices; el SH-4 debe
  seguir haciendo FTRV y near-clip. La caché de pantalla es la forma correcta
  de reutilizar el resultado entre pases.
- **Lighting por vértice puro (QuakeSpasm-DC PVR)**: confirma que es barato,
  pero pierde gradientes de intensidad; en `base1`/`power2`/`security` ya
  vimos que `lm=vtx` se ve mucho peor incluso con bilineal. Solo tiene sentido
  como fallback/híbrido en superficies pequeñas o planas.
- **Texturas de mundo 8bpp como ahorro de VRAM**: nuestra fuente ya es VQ
  (310 texturas base referenciadas: 1.264 MB VQ; 2.475 MB 8bpp raw; 4.95 MB
  16bpp raw). Paletted duplicaría el tamaño; solo testear si se mide una
  mejora de caché/fill que compense. El engine ya tiene `PVR_TXRFMT_PAL8BPP`
  en `pvr_image.c:406-441` para 8-bit pics/WAL fallback, por si se quiere
  reutilizar para el lightmap.
- **Bake de glow/base×LM**: ya descartado; el glow horneado queda multiplicado
  por el pase LM y deja de ser glow. El surface cache de `ref_soft` es el
  mismo tipo de compromiso en RAM.
- **`GL_NEARZ_CLIPPING_KOS` / Direct Buffer de GLdc**: extensiones de GLdc, no
  del PVR nativo. El engine ya usa SQ directo y su propio clipper.
- **Mipmaps de QuakeSpasm PVR**: en Dreamcast desactiva mipmaps (y solo usa
  cadenas twiddled 565/4444 en cuadradas POT); nuestro lab ya trabaja con un
  solo nivel en las texturas cocinadas.

### 8.7 Próximos experimentos (orden recomendado)

1. **Lab `cln` (limpieza de vértices)**:
   - Fase 1 conservadora: eliminar duplicados consecutivos exactos + colineales
     continuos (`dot > 0`), sin tocar espigas.
   - Fase 2: eliminar espigas zero-area/iterar como PS2; validar visualmente
     fisuras en T-junctions y caras fusionadas.
   - Métricas: `verts_emitted`, `cpu_base`, `cpu_lm`, `cpu_glow`, `pvr_reg`,
     `pvr_rnd` en `base1`, `power2`, `security`; comparar con `BSPLAB00..07`.
   - Si sale limpio, llevarlo a `LM_BuildPolygonFromSurface`/loader PVR
     (o al bake `cook` si se quiere que lab y engine compartan exactamente la
     misma geometría).
2. **Optimizar caché ya existente**:
   - `lab_cache_push` inline, con capacidad preasignada y crecimiento frío;
   - cachear solo superficies que tengan atlas LM o glow real;
   - activar caché automáticamente solo con `lm=pix` (o glow masivo), no con
     `lm=off, glow=add` de pocas superficies.
   - Estimación: si la escritura baja de ~0.82 µs a ~0.2 µs/vértice, el frame
     de base1 con `lm=pix` debería pasar de 20.87 ms a ~17.8–18.2 ms.
3. **Variante lab de LM partido (PS2 + NuQuake)**:
   - base pass con croma de vértice cacheado (ya hay `polycolors` estático);
   - atlas de intensidad 8-bit paletted;
   - A/B de `ARGB1555` (32 niveles, rápido) vs `ARGB8888` (256 niveles, mitad
     de fillrate filtrado según QuakeSpasm) vs RGB565 actual;
   - medir VRAM, tiempo de carga, `pvr_rnd`, banding/calidad visual.
4. **M3 dinámico**: portar el modelo de PS2 (`styleEpsilon`, solo superficies
   sucias) + batching de subida por atlas al estilo q2dos.
5. **Opcional**: `ps2_st_rebase` si hay artefactos de UV; lista de triángulos
   pre-horneada para caminos fan/clip si los vértices siguen siendo cuello;
   A/B de texturas paletted de mundo solo para responder a la duda de cache/fill,
   no como ahorro de VRAM.

Estado de implementación en el lab (2026-12-22): ya están disponibles
`cln` (anillos limpios precalculados en `lab_bsp.c`, toggle instantáneo),
`cac` optimizado (append inline sin `lab_cache_push`, solo superficies que
replayan y activación selectiva con `lm=pix/s16/s88` o glow real), y los modos
`lm=s16/s88` (croma de vértice cacheado + atlas de intensidad 8-bit paletted,
paleta RGB565 vs ARGB8888 en banco 1). Reportes nuevos:
`map_verts raw=N clean=N`, `lm_vram_rgb`, `lm_vram_int`, flags `clean:`,
y `cached` por frame. Los tres binarios del lab se recompilaron sin warnings;
los `.pak` no cambiaron.

Validación HW (2026-12-22, `BSPLAB00..18`; detalle en §8.3.1):
- `cln`: confirmado sin artefactos de puerta tras proteger el vértice 0 y
  cortar a 3 vértices; gana ~24–25 % de CPU base y de `pvr_reg`, ~3 % de
  raster, ~20–24 % de `vtx_bytes` y ~27–31 % de vértices visibles emitidos
  en las vistas medidas de `base1`/`power2` (ver tabla §8.3.1). El limpiador
  conservador es válido para seguir midiendo.
- `lm=s16/s88`: **no** es un fallo de la paleta 565/888; el croma se guarda
  por vértice, así que las variaciones de color localizadas dentro de una
  superficie (p. ej. luces azules de `security` cuyos vértices no las
  muestrean) se pierden frente a `lm=pix`. Es una limitación intrínseca del
  split croma-vértice + intensidad-píxel; datos de color completos siguen
  requiriendo `lm=pix` o un atlas de color. En rendimiento `s16` empata con
  `pix`; ahorra ~208 KiB (base1) / ~400 KiB (power2) de VRAM si se elimina el
  atlas RGB. `s88` no aporta y penaliza el raster +24–29 %; descartado.
- `lm=vtx`: sólo tiñe superficies con atlas LM válido (`lm_surface_dims`
  excluye sky/warp/trans/drawturb, sin estilos/lightdata, extents > 128 o
  `lightofs` fuera de rango; ésas quedan en color blanco), y al muestrear
  sólo en los vértices del anillo la iluminación se ve dura en superficies
  grandes con gradientes locales. Es esperable en una aproximación por
  vértice; `lm=pix` es la referencia visual. En rendimiento es la opción más
  rápida (ahorra ~7.1 ms `pvr_reg`, ~2.8–3.2 ms raster y ~3.1–3.3 ms de frame
  frente a `pix`+glow), pero con ese coste visual.
- `cln` y el resto de modos no provocan congelación al alternar paletas
  (fix de `pvr_wait_render_done` antes de reescribir la paleta global).
- La congelación al salir del mapa era el fallback `cluster < 0` de
  `mark_visible` marcando todo el BSP (sin PVS, >1 MB de vertex buffer TA);
  corregido en el lab para dejar la escena vacía fuera del mapa.

### 8.8 Revisión de ports: MD2 / alias

Plan detallado (pendiente de retomar): `IA/PLAN-alias-md2-optimizaciones.md`.

Revisión cruzada de los cuatro ports (mismos commits de §8):
`quakespasm-dc` (`Quake/r_alias.c`, `gl_mesh.c`, `pvr_alias.c`),
`quake2-ps2` (`src/ps2/renderer/md2.cpp`, `model_load.cpp`, `view.cpp`),
`q2dos` (`ref_gl/gl_mesh.c`, `gl_rmain.c`) y `nuquake_enhanced`
(`quake/renderer/gl_rmain.c`, `gl_mesh.c`).

#### Qué hace cada port

- **quake2-ps2**:
  - `ShouldCullEntity` (`md2.cpp:182`) hace primero un cull por **esfera
    envolvente** con `FrustumCullsSphere` (`view.cpp:2680`): radio = esquina
    más lejana de la caja del modelo en espacio de modelo; `Outside` culla sin
    tocar `AngleVectors` ni las 8 esquinas, `Inside` acepta sin rotar, y solo
    `Straddling` cae al test de las 8 esquinas. El comentario del port lo
    motiva explícitamente: `AngleVectors` son 3 pares seno/coseno por entidad
    y el pase recorre todas las entidades del refdef.
  - `ExpandGLCmdsToTriangles` (`model_load.cpp:1891`) expande los glcmds a una
    lista plana de triángulos `AliasVertex` (índice + st) en carga, validando
    índices, tamaños y que el número de triángulos coincida con `num_tris`.
  - `ClampAliasNormals` (`model_load.cpp:2103`) garantiza una sola vez en carga
    que todo `lightnormalindex` sea `< 162`, para indexar las tablas de 162
    normales sin máscara por vértice.
  - `BuildColorLUT` (`md2.cpp:442`) tiene un fast path sin clamp cuando
    `shadeLight` está dentro de `[0, 255/(128*1.99)]` (los dots de
    `anormtab` llegan a 1.99); fuera de ese rango usa `ClampColorChannel`.
  - Lerp/clip en VU1 y reutilización del stream VU para la sombra: específicos
    de PS2, no portables a PVR/TA.
- **quakespasm-dc**: en la ruta DC-GL deduplica `(vértice MDL, texcoord)` en
  carga y dibuja una lista indexada de triángulos; usa `shz_vec3_lerp` para el
  lerp y luego transforma por vértice en GL. Nuestro motor ya usa strips
  nativos con índice de vértice único (`num_xyz`) y transforma una sola vez por
  vértice único (`pvr_alias.c`), así que la dedup no aporta al camino PVR.
- **q2dos**: `ref_gl/gl_mesh.c` usa arrays de vértices/CVA (GL multitextura);
  el lerp con `float4` y la ruta GL no son transferibles al PVR.
- **nuquake_enhanced**: buffer directo por strip con recálculo por vértice;
  menos avanzado que nuestra ruta actual (hoist por vértice único, `all_front`,
  strips directos, snapshot diferido de glow). No aporta una técnica nueva.

#### Ya implementado en Makroncast (no re-proponer)

`PVR_ALIAS_LUT_MIN=384` (LUT de 256 entradas sólo en modelos grandes),
remap de `MCMD_EnsureFrames` para que `frame==oldframe` active `v == ov`,
`PVR_LerpVertsNoMove` con lectura de palabra de 32 bits y `move` plegado en la
MVP, `PVR_AliasModelAllFront` con aritmética de intervalos y `POWERSUIT_SCALE`,
hoist de pantalla x4 por vértice único, `Mod_ConvertFanStrips` en carga, emisor
directo de strips OP y snapshots diferidos de glow. La lista plana de
triángulos, CVA/vertex arrays, VU1 y la reutilización de stream de sombra no
encajan con los strips/TA de PVR.

#### Candidatos ordenados

1. **P1 — Early-out por esfera en `R_CullAliasModel` (`refresh/r_alias.c`)**:
   - validar primero cabecera y clamps de `frame/oldframe` (se conserva la
     política actual);
   - radio desde `model->mins/maxs`, con margen para shell
     (`POWERSUIT_SCALE=4.0` en `ref.h`) si se quiere cubrir el inflado;
   - `Outside` devuelve `true` sin construir bbox; `Inside` devuelve `false`
     sin rotar sólo si el llamante no necesita `bbox` (`gl_showbbox` en GL
     sí la usa; PVR no); `Straddling` mantiene el test exacto de 8 esquinas;
   - `frustum[4]` tiene normales unitarias y `dist = dot(origin, normal)`
     (`r_cull.c:63-79`), así que `dot(e->origin, n) - dist < -radio` es
     conservador para cull.
   - Medir `R_AliasCull`/`R_AliasSetup` en escenas con muchas entidades
     (`bench_enemies`, `bench_items`) y mapas reales; es la única idea de esta
     revisión con ahorro claro de CPU en el pase de entidades.
2. **P2 — Validación/clamp en carga de MD2 (robustez, no sólo rendimiento)**:
   - validar que skins/glcmds/frames quepan en `ofs_end`/`fileLen`,
     `framesize` esperado y que los índices de glcmd estén en rango;
   - clampear `lightnormalindex` a `< 162` en carga (equivale a
     `ClampAliasNormals` de PS2). Hoy `R_LerpVerts` (shell) y
     `PVR_LerpVertsNoMove` indexan `r_avertexnormals[162]` sin máscara; un
     modelo corrupto puede leer fuera de tabla. Con el clamp se puede además
     reducir la LUT de 256 a 162 entradas y quitar la máscara `& 255` de
     `pvr_alias.c:1028`. Para MCMD habría que decidir si se valida/clampa en
     decodificación (coste por vértice) o se confía en el cook; no mezclar con
     el hot path sin medir.
3. **P3 — Micro-optimización de LUT (bajo impacto probable)**:
   - el fast path sin clamp de PS2 evita 3 comparaciones por entrada; en PVR
     `PVR_PackLightGamma` ya hace clamp + `r_lightpacktable`. Se podría saltar
     el clamp cuando `shadelight` está en rango seguro y/o construir sólo 162
     entradas, pero la LUT sólo se paga en modelos `> 384` vértices y son ~256
     packs por entidad; medir antes de tocarlo.
4. **No copiar**: lista plana de triángulos (triplica vértices TA frente a
   strip; PS2 la necesita porque su VU1 no camina strips), VU1/clip de PS2,
   reutilización del stream de sombra VU, CVA de q2dos, dedup de
   QuakeSpasm como sustituto de strips y recálculo por vértice de nuQuake.

### 8.9 Referencias rápidas

- `q2_sourceports/quakespasm-dc/Quake/pvr_rsurf.c` (mundo, luz por vértice,
  glow), `Quake/pvr_image.c` (paletas/upload indexed/mipmaps),
  `Quake/pvr_texmgr.c` (bancos de paleta/8bpp), `Quake/pvr_local.h` (modelo
  renderer), `Quake/r_brush.c` (sin atlas LM en PVR).
- `q2_sourceports/quake2-ps2/src/ps2/renderer/lightmap.cpp` / `lightmap.h`
  (split intensidad/croma, `ChainSurface`, estilos/dlights),
  `renderer/view.cpp` (`DrawLightmapChains`, `GatherPolyTriangles`,
  `s_polyVertexCache`, dinámicos VU1), `renderer/model_load.cpp`
  (`TriangulatePolygon`, `BuildPolygonFromSurface`, degenerados),
  `renderer/model.h` (`PolyVertex`/`ModelTriangle`), `README.md:725-821`.
- `q2_sourceports/q2dos/ref_gl/gl_rsurf.c` (`R_RenderLightmappedPoly`,
  `BATCH_LM_UPDATES`, `R_RebuildLightmaps`), `q2_sourceports/q2dos/ref_soft/r_surf.c`
  (surface cache), `q2_sourceports/q2dos/ref_gl/gl_rmain.c:1135-1139`.
- `q2_sourceports/nuquake_enhanced/quake/renderer/gl_rsurf.c`
  (colineales, LM 8-bit, blend/batch), `renderer/gl_rmisc.c:49-65`
  (paleta alpha LM), `renderer/gl_batcher.c`, `dreamcast/vid_gldc.c`.
- Lab: `stuff/experiments/bsplab/lab_bsp.c:820-903` (carga de anillos),
  `lab_pvr.c:135+` (`lab_cache_push`), `lab_pvr.c:914+`
  (`lab_replay_poly_cached`), `lab_pvr.c:1246+` (`use_cache`), reportes
  `logs/BSPLAB00..07.TXT`; plan general en `IA/PLAN-mcbsp-lab-hw.md`.
- Engine: `src/backends/video/refresh/r_lightmap.c:286,587,803+`,
  `src/backends/video/pvr/pvr_surf.c:396-701`,
  `src/backends/video/pvr/pvr_image.c:406-441,525-578`.

## 9. Conclusiones finales y decisiones (2026-12-23)

Resumen ejecutivo para decisiones de engine/cook/KOS tras §8.3.1–§8.3.3:

### Adoptar / mantener
- **`cln` (limpieza de anillos render)**: adoptado. Implementado en
  `stuff/tools/python/cook/mcbsp.py` (`_clean_ring_indices`); reduce
  vértices render 18.4–19.3 % globales y 27–31 % visibles, baja CPU base/TA
  1.2–2.1 ms y frame `pix+glow` 2.4–4.1 ms por mapa/vista. Conserva
  colisión, lightdata y `texturemins/extents`. Pendiente re-cocinar mapas
  (`./mkdc cook --mcbsp --force`). Beneficia a PVR y GL.
- **`r_lightmaps` con atlas RGB565 (`lm=pix`)**: mantener como referencia de
  calidad. `s16` no gana velocidad y pierde croma local; `s88` es ~20–30 %
  más lento en raster; `lm=vtx` es rápido pero visualmente duro e incompleto.
- **Glow aditivo (`add`)**: mantener; `glow=vtx` descartado porque pierde el
  efecto aditivo real. En `security` (86 superficies de glow) `add` cuesta
  ~1.0 ms reg + ~1.5 ms raster; posible optimización futura de agrupación,
  no bloqueante.
- **Filtro nearest (`near`)**: ya está en configuración; ahorra 0.3–1.1 ms
  raster (hasta ~10 % en security), a cambio de nitidez/aliasing.
- **Full VQ (`bsplab.pak`)**: mantener como base. `rawSmall` ≈ `fullVQ`;
  `smallVQ` solo gana ~0.2–0.3 ms raster en `power2` y casi nada en
  `base1`; pospuesto para un lab visual de texturas.

### Descartar (DMA)
- **Vertex DMA/híbrido de KOS en el engine**: descartado incluso tras
  corregir la implementación del lab (`shz_dcache_alloc_line()`/`MOVCA.L` y
  bucles SQ/DMA separados, §8.3.4): el coste baja de ~3.0 a ~1.2–1.5 ms de
  frame sobre SQ, pero sigue perdiendo y el raster no mejora. El consejo de
  Falco aplica sobre todo a renderers que ya bufferizan listas en RAM; aquí
  la emisión directa a SQ evita el ida y vuelta por RAM cacheada.

### Descartar
- **Utilidades de matriz de KOS (`dc/matrix.h`)**: no usar; el engine PVR y
  los labs ya usan sh4zam/XMTRX/FTRV (no hay uso de `mat_*` en `src/`).
- **`lm=s88`, `lm=vtx` como default, `glow=vtx`**: descartados por calidad
  y/o coste raster.
- **De los ports**: lista plana de triángulos PS2, VU1/clip/sombra PS2,
  CVA/vertex arrays q2dos, dedup/tri-list QuakeSpasm, recálculo por vértice
  nuQuake; ya tenemos strips/direct emit/hoist/cache mejores para PVR.

### Condicional / pendiente
- **`cac` (caché de geometría clipeada)**: re-validado en §8.3.4 con bucles
  SQ/DMA separados: −0.31 a −0.49 ms de frame en vistas no tapadas por
  vsync (−0.40/−0.56 ms de `pvr_buf` en general), 512 KiB preasignados en
  el lab, ~40–85 KiB usados por frame, sólo fast-strips. **Portado al
  engine PVR (`pvr_surf.c`)**: caché eager de 8192 vértices × 32 B (256 KiB)
  + hash de 2048 entradas (32 KiB) en managed heap (`TAG_RENDERER`), activa
  por defecto con `pvr_clipcache 1` (0 = emisión directa); el pase base
  captura fast-strips y LM/glow reproducen; overflow desactiva la caché el
  resto del frame con fallback normal.
- **s16 híbrido por superficie (`s16`+`pix` en caras con varianza de croma
  alta)**: única vía para recuperar los azules locales manteniendo parte
  del ahorro de VRAM (~208 KiB base1 / ~400 KiB power2 / ~192 KiB security).
  Combinar s16 con `lm=vtx` no sirve (mismo muestreo por vértice y doble
  intensidad). Evaluar solo si VRAM/calidad lo justifica.
- **Alias/MD2**: retomar `IA/PLAN-alias-md2-optimizaciones.md` cuando toque:
  P1 early-out por esfera en `R_CullAliasModel` (mayor ahorro CPU en
  entidades), P2 validación/clamp MD2 en carga (robustez OOB), P3 LUT sin
  clamp (micro). Ya implementado en engine: LUT>384, remap equal-frame MCMD,
  `all_front`, hoist por vértice único, fan→strip, glow diferido.
- **M3 lightmaps dinámicos**: PS2 (`ChainSurface`, epsilon, solo superficies
  sucias) + q2dos (batch de subida por atlas) siguen sin portar al lab; el
  lab/engine actual solo miden fase estática.
