# PLAN: optimizaciones de alias / MD2-MCMD tras revisar los ports

Fecha: 2026-12-22 (P1 aplicado 2026-12-23).
Estado: **P1 y P2 implementados en código** (pendiente compilación DC/HW y
medidas/revisión visual); P3 pendiente de medir.
Investigación de origen: `IA/investigacion-optimizaciones-render-transferencia-2026-12-21.md`
§8.8 (revisión de ports) y §8.9 (referencias).

## 0. Resumen ejecutivo

La revisión cruzada de `quake2-ps2`, `quakespasm-dc`, `q2dos` y
`nuquake_enhanced` deja una sola optimización con ahorro claro de CPU en el
pase de entidades de Makroncast:

1. **P1 — Early-out por esfera en `R_CullAliasModel`** (idea de PS2
   `ShouldCullEntity` / `FrustumCullsSphere`). Evita `AngleVectors` (3 pares
   seno/coseno) y la rotación de 8 esquinas para entidades totalmente fuera o
   totalmente dentro del frustum. Es compartida PVR/GL y de bajo riesgo si se
   respeta la validación previa y el uso de `bbox` por `gl_showbbox`.
2. **P2 — Validación/clamp de MD2 en carga** (robustez): bounds de bloques,
   `framesize`, índices glcmd y clamp de `lightnormalindex` a `< 162`. Hoy
   `r_avertexnormals[162]` se indexa sin máscara en la ruta shell; un modelo
   corrupto puede leer fuera de tabla. Secundariamente permitiría reducir la
   LUT de 256 a 162 entradas y quitar `& 255`.
3. **P3 — Fast path sin clamp en la LUT de color** (micro-optimización):
   solo afecta a modelos `> PVR_ALIAS_LUT_MIN` (384) vértices; medir antes.
   Es la menos prioritaria.

Descartado para PVR: lista plana de triángulos de PS2, VU1/clip de PS2,
reutilización del stream de sombra VU, CVA/vertex arrays de q2dos, dedup de
QuakeSpasm como sustituto de strips y recálculo por vértice de nuQuake.
Motivos en §7.

---

## 1. Fuentes revisadas

Commits ya anotados en la investigación de origen:

- `q2_sourceports/quake2-ps2` (`src/ps2/renderer/`):
  - `md2.cpp`: `ShouldCullEntity` (l.182), `ShadeEntity` (l.260+),
    `BuildColorLUT` (l.442), `DrawAliasMD2Entity` (l.765+).
  - `view.cpp`: `FrustumCullsSphere` (l.2680), `FrustumCullsPoints` (l.2652).
  - `model_load.cpp`: `ExpandGLCmdsToTriangles` (l.1891),
    `ValidateMD2Header` (l.1984), `ClampAliasNormals` (l.2103),
    `LoadAliasMD2Model` (l.2126).
- `q2_sourceports/quakespasm-dc/Quake`:
  - `r_alias.c`: `GL_DrawAliasFrame` con dedup `dc_posbuf`/`dc_colbuf` y
    `shz_vec3_lerp`; `PVR_DrawAliasModel` (l.1014+).
  - `gl_mesh.c`: pool deduplicado de pose/texcoords.
- `q2_sourceports/q2dos/ref_gl/gl_mesh.c`, `gl_rmain.c`: arrays de
  vértices/CVA y lerp con `float4`.
- `q2_sourceports/nuquake_enhanced/quake/renderer/gl_rmain.c`, `gl_mesh.c`:
  buffer directo por strip y recálculo por vértice.

Código de Makroncast relevante:

- `src/backends/video/refresh/r_alias.c`:
  - `Mod_AliasHeaderValid` / `Mod_LogCorruptAlias` (l.35-85).
  - `R_LerpVerts` (l.92-175), incluido el fast path `v == ov` y la ruta shell
    que usa `r_avertexnormals[verts[i].lightnormalindex]` (l.120 y l.150).
  - `R_CullAliasModel` (l.182-295).
- `src/backends/video/refresh/r_shared.h`: declaración de
  `R_CullAliasModel` (l.827), `model_t` con `mins/maxs/radius` (l.410-423),
  `SHADEDOT_QUANT`/tablas de normales.
- `src/backends/video/refresh/r_cull.c`: `R_CullBox` (l.15), `R_SetFrustum`
  (l.51-80). Las 4 normales son unitarias y `dist = dot(origin, normal)`.
- `src/backends/video/refresh/r_light.c`: `r_lightpacktable` y
  `R_BuildLightPackTable`.
- `src/backends/video/gl/gl_mesh.c`: llamada a `R_CullAliasModel` (l.279),
  `gl_showbbox` usa `bbox` (l.685); `R_LerpVerts` (l.104); colores vía
  `r_lightpacktable` (l.166-190).
- `src/backends/video/pvr/pvr_alias.c`:
  - `PVR_LerpVertsNoMove` (l.699+), incluida la ruta shell con
    `wverts[i] >> 24` en `r_avertexnormals` (l.728, l.761).
  - `PVR_AliasModelAllFront` (l.649+): intervalo con `POWERSUIT_SCALE`.
  - `PVR_WalkAliasGlcmds` / LUT (l.994-1050): `PVR_ALIAS_LUT_MIN`,
    `light_lut[256]`, `verts[j].lightnormalindex & 255`.
  - `PVR_DrawAliasModel` (l.1170+): llamada a `R_CullAliasModel` (l.1197),
    remap MCMD equal-frame (l.1238-1252), lighting/overbright (l.1255+),
    `PVR_LerpVertsNoMove` (l.1446), glow diferido.
- `src/backends/video/models/models.c`: `Mod_LoadMD2` (l.42+), validaciones
  actuales, parseo in-place, `Mod_ConvertFanStrips` (l.184) y cálculo de
  bounds exactos por frames/vértices (l.204-240).
- `src/backends/video/models/mcmd2.c`: decodificación VLC; el byte de
  `lightnormalindex` sale de `out[v*4+3] = ref[...]` o `mcmd_bget(8)` sin
  clamp (no tocar sin medir; ver §2.5).
- `src/backends/video/pvr/pvr_local.h`: `PVR_CHANNEL_MAX=255`,
  `PVR_PackLightGamma` (clamp + `r_lightpacktable`).
- `src/backends/video/ref.h`: `POWERSUIT_SCALE 4.0F`.

---

## 2. Estado actual del motor (no re-proponer)

Ya implementado y estable; cualquier plan debe conservarlo:

- `PVR_ALIAS_LUT_MIN = 384`: los modelos pequeños usan la ruta directa
  bit-idéntica; los grandes construyen LUT de 256 normales por entidad.
- `MCMD_EnsureFrames`: si `frame == oldframe`, remapea ambos slots a 0 para
  que `PVR_LerpVertsNoMove`/`R_LerpVerts` tomen el fast path `v == ov`.
- `PVR_LerpVertsNoMove`: lectura de cada `dtrivertx_t` como palabra de 32
  bits en little-endian alineado, `move` plegado en la MVP del alias, mantiene
  variante shell.
- `PVR_AliasModelAllFront`: test conservador de todo-delante-del-near con
  aritmética de intervalos sobre bounds de carga, margen `POWERSUIT_SCALE` y
  delta de origen ponderado por `backlerp`.
- Hoist a pantalla por vértice único, desenrollado x4, fan→strip en carga
  (`Mod_ConvertFanStrips`), emisor directo de strips OP, glow diferido con
  snapshots y pool, culling HW por pase (`pvr_cullalias`).
- Bounds exactos en carga para MD2 (`models.c:204-240`), no el heurístico
  `scale*255`.

Técnicas de los ports que **no** se añaden porque ya estamos mejor o no
aplican: ver §7.

---

## 3. Hallazgos por port (detalle)

### 3.1 quake2-ps2

#### A. Cull por esfera (`ShouldCullEntity`, `md2.cpp:182`)

Secuencia del port:

1. Construye `mins/maxs` de la unión de los dos frames (allí bounds por
   frame desde `translate`/`scale`; aquí usaremos los `model->mins/maxs`
   exactos de carga).
2. Calcula un radio de esfera alrededor del origen de la entidad:
   `radius^2 = sum(max(|mins[i]|, |maxs[i]|)^2)`. Es una esfera exacta que
   contiene todas las esquinas posibles tras cualquier rotación (el mapa de
   `AngleVectors` con el signo Y es una reflexión + rotación, preserva
   longitud).
3. Llama a `FrustumCullsSphere(entity.origin, sqrt(radius2))`
   (`view.cpp:2680`):
   - para cada uno de los 4 planos del frustum,
     `distance = dot(center, normal) - dist`;
   - si `distance < -radius` → `Outside` (cull inmediato);
   - si todos `distance >= radius` → `Inside` (no se necesita rotar);
   - si no, `Straddling` → seguir con el test exacto de 8 esquinas.
4. Solo en `Straddling` ejecuta `AngleVectors` y transforma las 8 esquinas
   (allí con VU0/matriz; aquí bastará el camino actual).

Comentario clave del port: `AngleVectors` son tres pares seno/coseno por
entidad y el pase de entidades recorre todas las del refdef; el test de
esfera evita ese coste para la mayoría de entidades fuera/dentro.

Observaciones para nuestro código:

- Nuestro `R_CullAliasModel` ya calcula bounds exactos de todos los frames,
  así que la esfera puede ser algo más conservadora que la de PS2 (que une
  solo 2 frames), pero sigue siendo válida y elimina `AngleVectors` + 8
  rotaciones.
- `e->origin` es el centro de la esfera; `model->mins/maxs` están en espacio
  de modelo con origen 0, y `R_CullAliasModel` rota alrededor de 0 y luego
  suma `origin`.
- Los shells (`RF_SHELL_*`) inflan los vértices en `POWERSUIT_SCALE = 4.0`
  después del lerp, fuera de los bounds de carga. Para que el cull por esfera
  no pueda cullar un shell visible, usar `radius = sqrt(r2) + POWERSUIT_SCALE`
  (cota por desigualdad triangular; el margen actual del bbox no lo cubre,
  pero la esfera al menos no empeora).
- `R_CullAliasModel` debe seguir validando cabecera y clampeando
  `frame/oldframe` **antes** de cualquier early-out (igual que hoy).
- `gl_showbbox`: GL usa el array `bbox[8]` después de `R_CullAliasModel`
  (`gl_mesh.c:685`) para dibujar la caja de depuración. PVR no lo usa. Si
  `Inside` devuelve `false` sin rellenar `bbox`, GL con `gl_showbbox=1`
  dibujaría basura. Opciones:
  - añadir un parámetro/flag `need_bbox` a `R_CullAliasModel` (GL pasa
    `gl_showbbox && gl_showbbox->value != 0`, PVR `false`), o
  - cambiar el parámetro a puntero opcional `vec3_t (*bbox)[8]` y pasar
    `NULL` cuando no se necesita.
  - En ambos casos, con `need_bbox=false` se puede además salir antes si
    `r_cull->value == 0` (tras la validación), sin construir la caja.
- Para `Straddling` conviene conservar la ruta actual (`R_CullBox` sobre el
  AABB mundial de las 8 esquinas) para no cambiar la semántica exacta ni
  arriesgar diferencias con GL; el ahorro principal está en los early-outs.
- Coste esperado: por entidad fuera/dentro, 4 productos escalares + 4
  comparaciones + 3 `fabs`/cuadrado + `sqrtf`, frente a `AngleVectors` +
  24 productos escalares + AABB. Medir en `bench_items`, `bench_enemies` y
  mapas reales con `R_AliasCull` (ya existe `Metrics_Begin("R_AliasCull")`
  en `pvr_alias.c:1190`).

#### B. Expansión de glcmds a triángulos (`ExpandGLCmdsToTriangles`)

El port expande a una lista plana de triángulos `AliasVertex` (índice + st)
en carga, con `num_tris*3` vértices. Ventajas allí: elimina parseo/estado de
primitivas por frame, permite validar índices una vez y encaja con su VU1.
**No portar a PVR**: destruye los strips (`Mod_ConvertFanStrips` ya reduce
vértices TA; una lista de triángulos explota a 3 vértices/triángulo frente a
`n+2` por strip), contra el presupuesto de vertex buffer/TA. Sí conviene
tomar la **validación** de glcmds (parte P2).

#### C. Clamp de normales en carga (`ClampAliasNormals`)

PS2 recorre todos los frames al cargar y cambia cualquier
`lightnormalindex >= 162` por 0 (con warning si hubo alguno). Así las tablas
de 162 normales y los LUT se indexan sin máscara ni risco de OOB.

En Makroncast:

- `R_LerpVerts` (shell) indexa `r_avertexnormals[verts[i].lightnormalindex]`
  con `r_avertexnormals[162][3]`; un MD2 con índice `>=162` lee fuera de
  tabla (en PVR `PVR_LerpVertsNoMove` hace `wverts[i] >> 24` en la ruta
  shell, mismo problema). En la ruta normal PVR usa `light_lut[256]` con
  `& 255`, seguro, pero la ruta shell no.
- Además del fix de seguridad, si todos los índices están en `[0,161]` se
  puede reducir la LUT de 256 a 162 entradas y quitar la máscara `& 255`
  (micro-ahorro; ver P3).
- Para **MD2** es un recorrido O(num_frames*num_xyz) una sola vez en carga,
  barato y en la línea de las validaciones existentes (`models.c`).
- Para **MCMD** los frames se decodifican bajo demanda en `mcmd2.c`; el byte
  de normal sale del stream VLC (`mcmd_decode_record`) y no se clampea.
  Opciones: (a) validar/clamp en tiempo de cook (mcmd2lab/encoder) y confiar
  en el formato; (b) clampear en la ruta shell únicamente (barato, solo
  modelos shell); (c) clampear en decode (coste por vértice en todos los
  frames; no hacer sin medir). El plan recomienda (b) como defensa común
  para MD2/MCMD corruptos y (a) si se quiere garantía en assets. No tocar
  el hot path de decode salvo medición.

#### D. LUT con fast path sin clamp (`BuildColorLUT`, `md2.cpp:442`)

PS2 indexa las tablas por `lightnormalindex` (ya clampeado) con 162
entradas; el dot máximo de `anormtab` es 1.99, y la luz se escala por 128.
Si los tres canales de `shadeLight` están en `[0, 255/(128*1.99)]` (≈1.0),
ningún producto puede pasar de 255 y el bucle usa un cast directo sin clamp;
fuera de ese rango usa `ClampColorChannel`.

En nuestro PVR (`pvr_alias.c:1014-1026`):

- La LUT tiene 256 entradas y se construye solo si `nverts > 384`.
- Cada entrada llama a `PVR_PackLightGamma`, que hace 3 clamps
  (`if/else if` por canal) + 3 lookups a `r_lightpacktable` + pack ARGB.
- `shadedots` viene de `anormtab` (máximo 1.99); `shadelight` puede pasar de
  1 con `r_overbrightbits` (`*2`/`*4` en `pvr_alias.c:1255+`), y `R_LightPoint`
  puede venir con valores >1 por luces/dlights. Por tanto el fast path sin
  clamp solo aplica cuando `shadelight[i] <= 255/(1.99*255)≈1.0` (con
  overbright 2/4 casi siempre irá al camino lento).
- No se puede saltar `r_lightpacktable` (gamma/minlight), solo las
  comparaciones de clamp; el ahorro es pequeño (~256*3 comparaciones por
  entidad grande) y solo en modelos `>384` vértices. Por eso es P3 y debe
  medirse antes de complicar el código.
- Con el clamp de normales en carga (P2) se podría construir la LUT con 162
  entradas en vez de 256 y quitar `& 255` en la lectura por vértice.

#### E. VU1 / sombra

No portable: `md2.cpp` usa VU1 para lerp+clip y, si el modelo cabe en un
batch VU (`kLerpBatchMaxVerts = 3*768`), reutiliza el stream del batch para
dibujar la sombra sin recorrer de nuevo el modelo. PVR no tiene VU1; el TA no
expone un stream de posiciones reutilizable de esa forma, y nuestra sombra de
alias es un pase separado (`PVR_DrawAliasShadow`/blob shadows). No copiar.

### 3.2 quakespasm-dc

- En la ruta DC-GL (`r_alias.c:304+`) deduplica `(vértice MDL, texcoord)` en
  carga (`gl_mesh.c` pool dedup) y dibuja con `glDrawElements` indexado.
- Usa `shz_vec3_lerp` (sh4zam) para el lerp y luego transforma por vértice en
  GL; `dc_posbuf`/`dc_colbuf` son buffers planos reutilizados.
- Nuestro motor ya transforma una sola vez por vértice único
  (`num_xyz`) en PVR y emite strips nativos; la tabla de vértices MD2 ya es
  única. La dedup de QuakeSpasm solo tendría sentido si el stream de glcmds
  repite posiciones/UVs y se quisiera lista indexada, pero PVR no tiene
  index buffer: convertir a triángulos indexados en CPU y luego emitir
  strips/TA no reduce nada, y una lista de triángulos aumenta vértices TA.
  No portar al PVR.
- `shz_vec3_lerp`: no aporta sobre `PVR_LerpVertsNoMove` (lectura de palabra
  de 32 bits + `move` plegado evita una suma/load por componente; SH-4 FPU
  es escalar en ambos casos). No prioritario.

### 3.3 q2dos

- `gl_mesh.c` usa arrays de vértices/CVA de GL para dibujar alias con
  multitextura; el lerp trabaja con `float4` alineado. Es específico de
  OpenGL de escritorio; PVR no tiene vertex arrays ni multitextura. No
  transferible.

### 3.4 nuquake_enhanced

- Buffer directo por strip y recálculo por vértice en `gl_rmain.c`; no tiene
  el hoist por vértice único, `all_front`, strips directos ni glow diferido
  de nuestra ruta. No aporta una técnica nueva; a lo sumo comparte la idea
  de validar el MD2 en carga (ya recogida en P2).

---

## 4. Plan de implementación (al retomarlo)

Convención: `[ ]` pendiente, `[x]` hecho, `[-]` descartado. No hay nada
aplicado todavía de este plan.

### P1. Early-out por esfera en `R_CullAliasModel` (prioridad alta)

Archivos:

- `src/backends/video/refresh/r_alias.c`
- `src/backends/video/refresh/r_shared.h` (firma si se añade parámetro)
- `src/backends/video/gl/gl_mesh.c` (llamada; pasar necesidad de bbox)
- `src/backends/video/pvr/pvr_alias.c` (llamada; no necesita bbox)

Pasos:

- [x] Contrato de `bbox` opcional por puntero nullable (`NULL` = no se
  necesita): PVR pasa `NULL`; GL pasa el array solo si `gl_showbbox->value`
  (y se quitó el array local sin uso de PVR).
- [x] Mantener al principio `Mod_AliasHeaderValid`, logs acotados y clamps de
  `frame/oldframe` exactamente como hoy.
- [x] Si `bbox == NULL` y `r_cull` está a 0, devolver `false` tras la
  validación (ahorro extra en `r_cull 0`).
- [x] Calcular bounds `mins/maxs` de `currentmodel` (ya copiados) y radio:
  `ex = max(fabsf(mins[i]), fabsf(maxs[i]))`; `r = sqrtf(ex0^2+ex1^2+ex2^2)
  + POWERSUIT_SCALE` (solo float).
- [x] Test de esfera contra `frustum[0..3]`:
  `d = DotProduct(e->origin, frustum[i].normal) - frustum[i].dist`;
  si algún `d < -r` → `return true` (cull); si todos `d >= r` y
  `bbox == NULL` → `return false` (no cull, sin rotar); si todos `d >= r` y
  hay bbox → construir bbox y devolver `false`; si no, camino actual.
- [x] Camino `Straddling`: conservar la transformación actual de las 8
  esquinas y `R_CullBox`; si `bbox == NULL` no se escriben esquinas (solo se
  acumula el AABB mundial local) y no se toca el signo de Y.
- [x] Cuidado con `r_cull` y `gl_showbbox`: con bbox pedido se rellena aunque
  `r_cull=0` y aunque la esfera diga `Inside`, para no romper `gl_showbbox`.
- [ ] Compilar en KOSAIO (`./mkdc dc`) — en este contenedor no hay
  `sh-elf-gcc`; sí verificado `gcc -fsyntax-only` (PC, `RENDERER_GL` y
  `RENDERER_PVR`) y `./mkdc lint`.
- [ ] Medir en debug (PC/HW) `R_AliasCull` y frame en `bench_items`,
  `bench_enemies` y mapas reales; comparar número de entidades culladas si
  hace falta para validar el conjunto visible.
- [ ] Pruebas visuales: `gl_showbbox 1`, viewmodel, shells (`give powersuit`),
  entidades translúcidas, `r_cull 0`, `r_cull 1`, MCMD y MD2.

Nota MCMD2 (verificado en `models.c:719-792`): `Mod_LoadMCMD2` guarda bounds
superset de todos los frames (v1 unión de grids por frame; v2 unión por
grupo). `R_CullAliasModel` corre antes de `MCMD_EnsureFrames` en ambos
renderers, así que la esfera aplica igual a MCMD2 sin código específico; los
bounds v2 más holgados solo reducen los early-outs (más `Straddling`), nunca
cullan de más. La esfera puede cullar alguna entidad que el AABB de esquinas
rotadas dejaba pasar (el AABB es superset de la caja rotada y la esfera
contiene el modelo real), siempre correctamente.

Riesgos y mitigación:

- No cullar de más: la esfera contiene los bounds exactos + `POWERSUIT_SCALE`;
  usar el mismo centro/sentido de planos que `R_CullBox` (normales unitarias,
  `dist` de `R_SetFrustum`). Ante duda, anteponer un margen extra pequeño
  (`+1.0f`) o dejar `Inside` desactivado en la primera medición y comparar.
- `gl_showbbox`: test explícito con cvar activo.
- Rendimiento: si el radio global de todos los frames es demasiado grande en
  modelos con animaciones amplias, el early-out `Inside`/`Outside` seguirá
  ayudando en entidades lejanas; si no, medir antes de añadir bounds por
  frame (no hacerlo en P1).

### P2. Validación y clamp de MD2 en carga (prioridad media, robustez)

Archivos:

- nuevo: `src/backends/video/models/model_validate.c/.h` (validación pura
  libc-only, reutilizable por el motor y por `mcmd2lab`)
- `src/backends/video/models/models.c` (`Mod_LoadMD2`, `Mod_LoadMCMD2`)
- `src/backends/video/refresh/r_alias.c` (defensa shell)
- `src/backends/video/pvr/pvr_alias.c` (defensa shell)
- `objs_common.mk` (`REFRESH_FILES_OBJS_`: añadir `model_validate.o`)
- lab: `stuff/experiments/mcmd2lab/validate_check.c`, `Makefile`
  (`modelcheck` / `validate-check`), `README.md`

Pasos detallados (revisión P2):

1. **Helper puro de validación** (`model_validate.c/.h`, sin `Com_Printf`
   ni engine):
   - `int Alias_MD2ValidateFile(const byte *buffer, int filelen)` sobre el
     fichero raw little-endian, ANTES del parseo in-place:
     - `filelen >= sizeof(dmdl_t)`, ident `IDALIASHEADER`, version
       `ALIAS_VERSION`, `ofs_end` en `[sizeof(dmdl_t), filelen]`.
     - `num_xyz` en `[1, MAX_VERTS]`, `num_st/num_tris/num_frames > 0`,
       `num_skins >= 0`, `num_glcmds > 0 && <= (1<<20)` (mismos límites que
       `Mod_AliasHeaderValid`/`fanstrip`).
     - `framesize >= 40 + num_xyz*4` (`offsetof(daliasframe_t, verts)`),
       `framesize` con span `num_frames*framesize` dentro de `ofs_end`.
     - `ofs_skins/ofs_st/ofs_tris/ofs_frames/ofs_glcmds` en
       `[sizeof(dmdl_t), ofs_end]` y su tamaño
       (`num_skins*MAX_SKINNAME`, `num_st*4`, `num_tris*12`,
       `num_frames*framesize`, `num_glcmds*4`) cabe en `ofs_end`; usar
       aritmética `uint64_t`/resta para no desbordar en 32 bits.
     - Validar `glcmds` raw con el lector little-endian común:
       `count != 0`, `n = |count| <= 4096`, `3*n` palabras dentro de
       `num_glcmds`, terminador `0` encontrado (trailing garbage permitido),
       y cada `index_xyz` del triple en `[0, num_xyz)`.
   - `int Alias_GlcmdsValidBytes(const byte *cmds, int num_glcmds, int num_xyz)`:
     usado por MD2 y MCMD2; lee int32 LE con `memcpy`/bytes (seguro con
     offsets no alineados), acepta fans legacy y strips precocinados.
   - `int Alias_MCMDContainerValid(const byte *buffer, long size)`:
     - `size >= 68`, magic `MCMD`, version 1/2; `num_xyz` en
       `[1, MCMD_MAX_VERTS]`, `num_frames` en `[1, MCMD_MAX_FRAMES]`,
       `num_groups` en `[1, num_frames]`, `num_st/tris/glcmds > 0`,
       `num_glcmds <= (1<<20)`.
     - spans seguros para `ofs_skins` (`num_skins*64`), `ofs_groups`
       (`num_groups*(v2?48:24)`), `ofs_framedir` (`num_frames*4`),
       `ofs_st` (`num_st*4`), `ofs_tris` (`num_tris*12`), `ofs_glcmds`
       (`num_glcmds*4`): offset >= 68 y fin <= `size` (uint64).
     - `glcmds` con `Alias_GlcmdsValidBytes`.
     - grupos: cada `count > 0`, `first + count <= num_frames` (uint64).
     - `framedir`: cada offset `< size`, monotónico/return `avail > 0`;
       `kind <= 1`; longitud mínima `base = (v2?1:25)`; `kind 0` exige
       `avail >= base + num_xyz*4`; `kind 1` exige `avail >= base + 4` y
       `nbits` (uint32 LE en `rec+base`) `<= (avail-base-4)*8`.
2. **Integración engine**:
   - `Mod_LoadMD2`: llamar `Alias_MD2ValidateFile((byte *)buffer,
     modfilelen)` al principio (tras `Hunk_Begin`/antes de leer el header);
     si falla, `Com_Printf` claro con `mod_name` y `return NULL`. Mantener
     checks/logs actuales (no duplicar mensajes). Tras copiar frames en el
     bucle de endianness, recorrer frames/vértices y clamp
     `lightnormalindex >= NUMVERTEXNORMALS` a 0 (contar; un solo
     `Com_Printf` por modelo corrupto).
   - `Mod_LoadMCMD2`: llamar `Alias_MCMDContainerValid(buffer, modfilelen)`
     antes de `MCMD_OpenBuffer` (así no se leen offsets corruptos);
     log claro y `return NULL`.
   - No tocar `mcmd2.c` decode (hot path); no tocar `fanstrip.c`/`cook` salvo
     que un test lo exija; el converter sigue validando estructura y
     fallback, ahora el loader garantiza además índices/layout.
3. **Defensa shell**:
   - `R_LerpVerts`: en las dos ramas shell (v==ov y lerp), acotar el byte
     `verts[i].lightnormalindex` a `< NUMVERTEXNORMALS` (si no, 0) antes de
     indexar `r_avertexnormals`. No añadir rama en la ruta normal.
   - `PVR_LerpVertsNoMove`: mismas dos ramas shell (`wverts[i] >> 24`)
     acotadas antes de `r_avertexnormals`.
   - Cobertura: MD2 (también clampeado en carga) y MCMD2 (byte de stream)
     quedan seguros en shell; las rutas normales siguen usando tablas de
     256 (`shadedots`/`light_lut` con `& 255`) y no se tocan.
4. **LUT 162**: no aplicar en este paso (requiere clamp en todas las rutas,
   incluyendo normal MCMD2); anotado como opcional posterior.
5. **Lab de modelos (`mcmd2lab`)**:
   - Añadir `validate_check.c` que compila el **`model_validate.c` real**
     (mismo patrón que `fanstrip_verify` con `fanstrip.c`), con:
     - modo `--self`: construye MD2/MCMD mínimos válidos y mutaciones
       corruptas (fichero corto, ident/version, `ofs_end`, sección fuera de
       rango, `framesize` corto, sin terminador, glcmd sobrepasa palabras,
       `index_xyz >= num_xyz`, MCMD magic/offsets/kind0 truncado/kind1
       `nbits` excesivo) y exige aceptar/rechazar según contrato; incluye
       fans y strips válidos.
     - modo ficheros: auto-detecta `IDP2`/`MCMD`, llama al validador real y
       devuelve nonzero si algún fichero válido falla o corrupto pasa.
   - `Makefile`: target `modelcheck` y `validate-check` (self + corpus
     `$(Q2)` y `$(ASSETS)` MD2/MCMD2); mantener `fanstrip-check`,
     `fanstrip-diff`, `verify` y `boundcheck` verdes.
   - `README.md`: documentar `validate_check` y su alcance (no sustituye la
     prueba de shell en engine; eso se valida con ASAN/PC o HW).
6. **Orden de ejecución**: primero el harness del lab (debe fallar/aceptar
   según contrato sobre los casos sintéticos), luego implementación engine,
   luego pasar lab completo (`validate-check`, `fanstrip-check`,
   `fanstrip-diff`, `verify`, `boundcheck`) + `gcc -fsyntax-only` TUs PC +
   `./mkdc lint`; HW/Flycast pendiente del usuario.

Checklist:

- [x] Crear `model_validate.c/.h` + integrar en `objs_common.mk`.
- [x] Aplicar validación MD2/glcmds/MCMD en `models.c`.
- [x] Clamp LNI en carga MD2 y en rutas shell `r_alias.c` / `pvr_alias.c`.
- [x] Añadir `mcmd2lab/validate_check.c` + targets de Makefile + README.
- [x] Pasar `validate-check` (`--self` + 388 ficheros del corpus),
  `fanstrip-check`, `fanstrip-diff`, `boundcheck-check`, syntax PC y
  `./mkdc lint`.
- [ ] Compilación DC/HW y pruebas con modelos corruptos en motor/ASAN (pendiente
  del usuario; en este entorno no hay `sh-elf-gcc`).

#### Revisión P2 antes de implementar (2026-12-23, sin cambios de código)

- **Fan→strip ya está en cook y en engine**: `cook/mcmd2.py:305-337` llama a
  `cook/fanstrip.py:rewrite_md2_file()` sobre los `.md2` de staging (reescribe
  fans a strips, recalcula `num_glcmds/ofs_*/ofs_end` y es idempotente); después
  hornea el `.mcmd2` desde el MD2 ya convertido. El engine conserva
  `Mod_ConvertFanStrips()` (`fanstrip.c`, `r_fanstrip=1`) como fallback en
  `Mod_LoadMD2` (`models.c:184`) y `Mod_LoadMCMD2` (`models.c:704`). Hay que
  validar ambos formatos (fans legacy y strips precocinados) y no asumir que
  todo llegó por cook (mods/drops/PAK/PK3).
- **Orden de validación**: hoy `Mod_LoadMD2` lee/escribe secciones
  (`ofs_st/tris/frames/glcmds/skins`) antes de validar offsets/tamaños, y
  `Mod_ConvertFanStrips` corre después. La validación de header/secciones debe
  ir antes de cualquier parseo in-place. El stream convertido se asigna con
  `Hunk_Alloc` fuera del buffer del fichero y `hdr->ofs_glcmds` pasa a apuntar
  a esa zona: no revalidar `ofs_glcmds` contra `modfilelen` después de convertir.
- **glcmds**: `FS_Walk`/`FS_Validate` del converter ya comprueban estructura
  (`count`, `3*n <= num_glcmds`, terminador, trailing garbage permitido) y hacen
  fallback al stream legacy, pero **no** comprueban `index_xyz < num_xyz`;
  renderers indexan `s_lerped`/`scr`/`verts` con ese índice. Añadir la
  comprobación de índice (y límites de `count`) antes de convertir. Stock
  actual (`gamedata/quake2`): 0 índices fuera de rango, 0 `LNI >= 162`,
  `framesize == 40 + 4*num_xyz`; los MD2 de `blob_shadow`/`crosshair` aún
  llevan fans y ejercitan el fallback del engine.
- **Cook no es frontera de confianza**: `cook/fanstrip.py:279-288` valida spans
  dentro del fichero y counts > 0 (sin `nxyz <= MAX_VERTS`, overlap entre
  secciones, `framesize` mínimo ni índice de glcmd); el engine debe validar
  igualmente.
- **MCMD2**: además del clamp shell, revisar `MCMD_OpenBuffer`
  (`mcmd2.c:38-139`): valida counts pero no bounds de `ofs_groups`,
  `ofs_framedir`, `ofs_skins/st/tris/glcmds`, `ofs_end` ni `num_st/tris/glcmds`.
  `Mod_LoadMCMD2` valida mínimamente los records de frame (`framedir` + 25/1 y
  kind <= 1); `mcmd_decode_record` hace `memcpy(num_xyz*4)` en kind 0 sin
  comprobar `avail`. Decidir si P2 incluye hardening de contenedor/records
  MCMD o se separa como P2b.
- **LUT 162**: no reducir/quitar `& 255` sin clamp previo en **todas** las
  rutas (incluida la normal de MCMD, que lee `light_lut[...]`/`shadedots[...]`
  con el byte decodificado); la defensa shell sola no cubre esa ruta. Dejarlo
  para el final y solo si se garantiza el rango en MD2 y MCMD.

### P3. LUT con fast path sin clamp (prioridad baja, medir primero)

Archivos: `src/backends/video/pvr/pvr_alias.c`,
`src/backends/video/refresh/r_alias.c`/`r_shared.h` si se exponen tablas.

Pasos:

- [ ] Medir primero cuánto pesa la construcción de LUT en entidades con
  `nverts > 384` (p. ej. `bench_enemies`) y cuántas entidades caen dentro del
  rango sin clamp (`shadelight <= 1.0` sin overbright).
- [ ] Si compensa: añadir a `PVR_WalkAliasGlcmds` un fast path que, cuando
  `shadelight[i] >= 0 && <= 255.0f/1.99f` (sin `*255`, según la unidad de
  `shadedots`), calcule la LUT con cast directo y solo `r_lightpacktable`;
  mantener `PVR_PackLightGamma` para el resto. Alternativa: usar una función
  inline sin las ramas de clamp cuando el llamante ya garantiza rango.
- [ ] Con P2 aplicado, usar 162 entradas en la LUT.
- [ ] Validar visualmente entidades con `r_overbrightbits 0/1`, `give all`
  (pulso de ítems), `RF_FULLBRIGHT`, shells y translúcidos; comparar A/B en
  `R_AliasEmit1`/frame.
- [ ] Si la ganancia es < ~0.1 ms o no se puede medir con ruido, dejar sin
  cambio (`[-]`).

---

## 5. Validación y medición

- **Sintaxis/PC**: `gcc -fsyntax-only` en TUs compartidas o `./mkdc pc`
  según el caso; `./mkdc lint` obligatorio (SH-4).
- **DC**: compilar en KOSAIO (`./mkdc dc` o make del lab), comprobar 0
  warnings; validación final HW/Flycast por el usuario.
- **Métricas**: dumps `metrics_dump_save` con `cl_metrics_profiling` activo;
  comparar misma vista/bench y normalizar por entidad. Timers relevantes:
  `R_AliasCull`, `R_AliasSetup`, `R_AliasLerp`, `R_AliasEmit1`,
  `R_AliasEmit2`, `R_GlowVertsA`. No leer muestras stale del menú.
- **Escenas**: `bench_items`, `bench_enemies`, `base1`, `power2`,
  `security`; incluir viewmodel, powersuit shell, enemigos con MCMD, ítems
  animados y entidades translúcidas.
- **Visual**: `gl_showbbox` en GL; culling en bordes de pantalla; `r_cull 0/1`;
  `pvr_cullalias`; sin cambios de color/glow.
- **Criterio de aceptación P1**: mismo conjunto visible (o solo culled
  correctamente), sin artefactos en bordes ni viewmodel, mejora medible de
  `R_AliasCull`/frame en escena con varias entidades. P2: cero OOB con modelos
  corruptos, assets stock idénticos. P3: mejora medible sin cambio visual.

---

## 6. Riesgos / notas de implementación

- `R_CullAliasModel` es compartida por GL y PVR: cualquier early-out debe
  respetar la salida `bbox` de GL (`gl_showbbox`) y la validación de frames.
- No usar `double` en rutas que luego ejecuten FTRV/FIPR (regla SH-4 del
  repo); usar `float`/`sqrtf`/`fabsf` en el cálculo de la esfera.
- Declaraciones al principio de función, sin bloques anónimos (estilo del
  repo, `AGENTS.md`).
- `long` es 32-bit en SH-4 y los macros vectoriales asumen `float[3]`; los
  arrays de bounds son `vec3_t` (float), sin mezclar `short`/`int` en macros
  vectoriales.
- No romper el parseo in-place de MD2 ni el stream de `Mod_ConvertFanStrips`
  (los bytes convertidos viven después del buffer y no están cubiertos por
  `extradatasize`).
- MCMD decode es hot path (lector de bits por palabras): no añadir branches
  por vértice sin medición; preferir defensa en ruta shell o validación en
  cook.
- No commitear hasta validación HW; si se hace, commits atómicos por área
  (`alias: ...`, `models: ...`).

---

## 7. Descartado (con motivo)

- **Lista plana de triángulos (`ExpandGLCmdsToTriangles`)**: PS2 la necesita
  porque su VU1 procesa listas; en PVR multiplica vértices TA/vertex buffer
  frente a strips y ya convertimos fans a strips en carga. Solo se aprovecha
  la validación (P2).
- **VU1 lerp/clip y reutilización de stream para sombra**: hardware PS2; el
  PVR/TA no tiene equivalente y nuestra sombra es un pase propio.
- **CVA/vertex arrays de q2dos**: específico de GL de escritorio/multitextura;
  PVR no los tiene.
- **Dedup de QuakeSpasm como reemplazo de strips**: nuestro `num_xyz` ya es
  la tabla única y el PVR emite strips sin index buffer; el coste de conversión
  no compensa.
- **Recálculo por vértice de nuQuake**: menos avanzado que nuestro hoist por
  vértice único/`all_front`/glow diferido; no aporta.
- **Texturas 8bpp de mundo / mipmaps QuakeSpasm**: fuera del alcance de alias;
  ya evaluado en la investigación de mundo (§8.6).

---

## 8. Referencias rápidas

- Investigación de origen: `IA/investigacion-optimizaciones-render-transferencia-2026-12-21.md`
  §8.8 (MD2/alias) y §8.9 (enlaces de ports/lab/engine).
- PS2: `q2_sourceports/quake2-ps2/src/ps2/renderer/md2.cpp:182,442`,
  `view.cpp:2680`, `model_load.cpp:1891,1984,2103`.
- Motor: `src/backends/video/refresh/r_alias.c:92,182`,
  `src/backends/video/refresh/r_cull.c:15,51`,
  `src/backends/video/pvr/pvr_alias.c:699,994,1170`,
  `src/backends/video/gl/gl_mesh.c:279,685`,
  `src/backends/video/models/models.c:42,184,204`,
  `src/backends/video/models/mcmd2.c` (`mcmd_decode_record`).
