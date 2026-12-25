# Investigación: partículas en ports de Quake/Quake II (2026-12-23)

Alcance: revisión del subsistema de partículas en los cuatro ports de
`q2_sourceports/` y contraste con Makroncast (`refresh/r_particle.c`,
`pvr/pvr_particle.c`, `gl/gl_main.c`, `client/cl_view.c`, `client/cl_particles.c`).
Complementa §8 de `IA/investigacion-optimizaciones-render-transferencia-2026-12-21.md`
(que ya señaló el hoist de ejes como idea P2) con el detalle por port y el
código concreto que se puede reutilizar.

Commits revisados:

| Repo | Commit | Fecha |
|---|---|---|
| `quakespasm-dc` | `8a4eb1fc` | 2026-07-20 |
| `quake2-ps2` | `8bfc5ed` | 2026-12-16 |
| `q2dos` | `c031c582` | 2026-11-13 |
| `nuquake_enhanced` | `fca65dc` | 2026-06-12 |

## 0. Resumen ejecutivo

1. **PVR — la mejor cosecha está en Quake II PS2**: su microprograma VU1
   explota que `up`/`right` son perpendiculares a la dirección de vista:
   `M*(origin + a*up + b*right, 1) = M*(origin,1) + a*M*(up,0) + b*M*(right,0)`.
   Las 4 esquinas comparten `z` y `w` de clip; el test de near plane es
   **uno por partícula (todo-o-nada)** y `1/w` se divide **una vez**.
   Hoy `pvr_particle.c:82-126` hace 4 FTRV por partícula, 4 inversiones
   (`PVR_EMITV_INVW` en `SubmitVertDR`), copia 4 `clipvert_t`, llama a
   `PVR_FlushState()`/`PVR_HeaderDimsOK` por partícula (vía
   `PVR_ClipAndSubmitQuad`) y prueba visibilidad por esquina. Se puede
   sustituir por: 2 FTRV una vez por pase (`L(vup)`, `L(vright)`), 1 FTRV
   por partícula para el origen, 1 test de visibilidad, 1 `invw` y emisión
   directa con `dr` local. `particles.vusl` y `view.cpp` del PS2 son la
   prueba de que la factorización es exacta (no aproximación).
2. **GL/GLdc — nuquake y yquake2 GL1 usan 1 triángulo (3 vértices) por
   partícula; nuestro GL usa 6 vértices (2 triángulos)** (`gl_main.c:541-598`).
   En GLdc el fast path de arrays procesa cada vértice (`generateArraysFastPath_TRIS`,
   `reference/GLdc/GL/draw_fastpath.inc`) y `glDrawElements` **no** cachea
   vértices por índice, así que 3 vs 6 vértices es un ahorro real de T&L y
   de vertex buffer; no de índices. El `GL_EXT_dreamcast_direct_buffer` que
   usa nuquake (`GL_DIRECT_BUFFER_KOS` + `glDirectBufferReserve_INTERNAL_KOS`)
   **no está en el GLdc de `reference/GLdc`**: está en el fork `libgl_neo` que
   nuquake llevaba en `deps/` (recuperable de su git en `2503819`/`496e15e`),
   y exige parchear GLdc/KOS.
3. **Textura/look — PS2 aporta un generador limpio de partícula redonda
   suave (32×32, caída `(1-d²)²`) y el cvar `r_particles` (1=redonda 1.5×,
   2=cuadrado plano sin textura 1.0×)**; QuakeSpasm-DC aporta el mismo idea
   con `r_particles` (círculo vs cuadrado 2×2) y `texturescalefactor` 1.27/1.0,
   más `r_quadparticles` para alternar quad/triángulo. Nuestra textura 16×16
   tiene 4 niveles de alpha y el dot ocupa un cuadrante; sustituirla por una
   redonda suave es opcional y necesita recalibrar tamaño/UV (ver §3.2).
4. **Cliente — PS2 tiene `V_AddParticle` inline en `client.h:511-524`** con la
   lista visible, porque `CL_AddParticles` lo llama una vez por partícula viva
   por frame ("the busiest call in the client"). En Makroncast
   `V_AddParticle` es función externa (`cl_view.c:94-110`) y además llama a
   `V_EnsureParticleBuffer()` en cada partícula (aunque `V_Init` ya lo llama
   en `cl_view.c:700`). Pasarlo a `static inline` en
   el header (o al menos quitar el chequeo por partícula) es trivial y
   portable. El fix de `INSTANT_PARTICLE` (`time = 0`, PS2 `cl_fx.c:2341-2344`)
   **ya está** en `cl_particles.c:220-224`.
5. **q2dos no aporta nada portable a PVR/GL**: `ref_soft/r_part.c` es el
   rasterizador software clásico (cuantiza alpha en 3 niveles 0.33/0.66/1,
   `alphamap`, z-buffer por píxel, tamaño por `1/z`, prefetch i386); su
   `ref_gl` y su cliente son Q2 3.21 base. Solo sirve como referencia de que
   la cuantización de alpha es un artefacto del raster software, no algo a
   copiar con blending hardware.

## 1. Quake II PS2 (`quake2-ps2`)

### 1.1 Renderer (`src/ps2/renderer/view.cpp:2345-2431`)

- `r_particles` (`view.cpp:2519`): `1` = sprite redondo suave (`kRoundParticleSide = 1.5`),
  `2` = cuadrado plano clásico sin textura (`kSquareParticleSide = 1.0`).
  `ps2_skip_particles` para depuración.
- `numParticles = min(viewDef.num_particles, MAX_PARTICLES)`.
- `quadOffset = (up + right) * side` se calcula **una vez por frame**
  (`view.cpp:2395-2399`): el sprite se describe por el vector de la diagonal.
- Empareja color/alpha a 1 qword por partícula (`view.cpp:2414-2428`):
  `alpha` se clampea a `[0,1]`, se pasa a `u32` vía `int` (evita rama de
  conversión float→u32 para el rango inalcanzable), y el color sale de
  `gamma::Palette()` (paleta con gamma/contraste ya aplicado). Ojo: `alpha*128`
  es específico del GS de PS2 (su alpha va 0..128), no copiar el factor.
- No hay buffer temporal: escribe directo al command buffer con
  `rs::Begin<vu1::ParticleVertex*>(numParticles)` y `StoreQword(...)`
  (`view.cpp:2403-2427`), con punteros `__restrict__` locales para que gcc no
  recargue `particles`/`viewDef.particles` (comentario `view.cpp:2405-2409`).

### 1.2 La idea portable: linealidad + `z/w` compartidos

`render_system.cpp:1262-1266` transforma el offset **como dirección** (`w=0`):

```cpp
// Transformed once for the whole call, as a direction (w = 0). Being orthogonal
// to the view axis, its clip z and w both come out zero, which is what lets
// the microprogram reuse the centre's depth and 1/w for both corners.
const math::Vec4 clipOffset = math::Transform(
    math::Vec4{ quadOffset.x, quadOffset.y, quadOffset.z, 0.0f }, mvp);
```

`MakeParticleHead` (`render_system.cpp:1126-1155`) guarda ese `clipOffset` y
`kParticleBlowUpRate` en `.w`; `particles.vusl:60-89` hace por partícula:

```
vec4 c = vec4(p.pos, 1) * mvp;        // 1 transform, no 4
q = 1.0 / c.w;                        // 1 división, no 4
k = (c.w * blowup + 1.0) * q;         // = blowup + 1/d
w0 = centre; w1 = w0 + quadOffset.xyz * k;
// ambas esquinas usan q (mismo w): s.q = q; s.adc0 = s.adc1 = adc(j)
```

El `GIF_PRIM_SPRITE` con `FST` (sin perspectiva) es específico de GS; en PVR
no existe sprite 2D con corrección desactivada en 3D, así que se emite el
strip de 4 vértices de siempre (`PVR_ClipAndSubmitQuad` ya lo hace), pero
**la matemática de 1 FTRV + `z/w` compartidos sí aplica** a nuestro `XMTRX`.
Al fijar `clip_up.z = clip_up.w = clip_right.z = clip_right.w = 0` (son
exactamente 0 por ortogonalidad), las 4 esquinas tienen el mismo `z` y `w`
que el centro: si el centro está delante del near, **todas** lo están; si
está detrás, **todas** lo están. No hay caso "straddling" en partículas, así
que sobra el fallback a `PVR_ClipAndSubmitTriangle`.

### 1.3 Textura redonda suave (`src/ps2/renderer/texture.cpp:322-361`)

```cpp
constexpr int kParticleDim = 32;
// coverage = ((1 - (dx^2+dy^2))^2) * 255, con dx,dy en [-1,1]
// (1-d^2)^2 da core brillante y cola fina; 0 fuera del radio.
```

Es Alpha8 en PS2 (CLUT de rampa alpha); en PVR/GL sería RGBA blanco con ese
alpha en ARGB4444/RGBA8. La `r_particles 2` clásica no muestrea textura
(sprite sin textura); en PVR ya se puede aproximar con la textura cuadrada o
con un `PVR_BindTexture(NULL)` + color plano.

### 1.4 Cliente (`src/client/client.h:506-524`)

```c
// [PS2_QUAKE]: inline, with the list it fills made visible for it. CL_AddParticles calls it
// once per live particle per frame, which a full 2048 pool makes the busiest call in the client.
extern int r_numparticles;
extern particle_t r_particles[MAX_PARTICLES];

static inline void V_AddParticle(vec3_t org, int color, float alpha)
{
    particle_t * p;
    if (r_numparticles >= MAX_PARTICLES) return;
    p = &r_particles[r_numparticles++];
    VectorCopy(org, p->origin);
    p->color = color;
    p->alpha = alpha;
}
```

Nuestro `cl_view.c:94-110` hace lo mismo pero es función externa y llama a
`V_EnsureParticleBuffer()` en cada llamada (aunque `V_Init` ya lo invoca una
vez en `cl_view.c:700`). `V_EnsureParticleBuffer` solo
crea el buffer la primera vez, pero el chequeo/branch y la llamada se pagan
2048 veces/frame en escenas densas. Se puede exponer el puntero/array y el
contador en `client.h` e inlinear el cuerpo quitando la llamada redundante
(el buffer ya existe desde `V_Init`).

## 2. QuakeSpasm-DC (`quakespasm-dc`)

### 2.1 Partículas (`Quake/r_part.c`)

- Física separada en `CL_RunParticles()` (`r_part.c:690-829`) y dibujo en
  `R_DrawParticles()` (`r_part.c:830-995`), como en Q2/Yamagi.
- Texturas generadas (`r_part.c:54-120`):
  - `R_ParticleTextureLookup(x,y,sharpness)`: `r = x²+y²` con centro en
    (16,16), alpha = `min(255, sharpness*(255-r))`; 64×64 con sharpness 8
    (círculo) y sharpness 2 (blob). Ojo: el centro fijo (16,16) en una
    textura 64×64 deja el círculo en el cuadrante superior izquierdo, y por
    eso el PVR muestrea UV 0..0.5 (`r_part.c:884-885`). Es un detalle raro
    del port; el generador del PS2 (§1.3) es más limpio.
  - `particle2_data` 2×2 con alpha 0/255: cuadrado plano con NEAREST.
  - `r_particles` (`1`=círculo, `2`=cuadrado) y `texturescalefactor` 1.27
    vs 1.0; callback `R_SetParticleTexture_f` (`r_part.c:124-144`).
  - `r_quadparticles` (`r_part.c:47`): `1`=quads, `0`=triángulos (3 vértices)
    para ahorrar vértices.
  - En Dreamcast `DEFAULT_NUM_PARTICLES = 512` (`r_part.c:29-33`) frente a
    16384 en PC; `-particles` permite override.
- Path PVR (`r_part.c:846-889` + `Quake/pvr_sprite.c:28-66`):
  - `PVR_BillboardBegin(PVR_BILLBOARD_TR)` una vez (lista TR, blend, env,
    restaura MVP).
  - Escala: `sc < 20 ? 1+0.08 : 1+sc*0.004`, luego `*0.5` (mitad del tamaño
    del triángulo) y `*texturescalefactor`; usa `vup/*1.5` y `vright/*1.5`
    preescalados (`r_part.c:854-875`). Nuestro `R_GetParticleScale` usa
    `1.0` en vez de `1.08` para `sc<20`; diferencia visual mínima pero a
    tener en cuenta si se compara.
  - `PVR_BillboardQuad` (`pvr_sprite.c:49-66`) hace `GL_Bind` +
    `PVR_FlushState` + **4 FTRV** + **2** `PVR_ClipAndSubmitTriangle` por
    partícula. Es una versión anterior a nuestro `PVR_DrawParticles` (que ya
    hace bind/estado una vez y strip de 4 vértices con
    `PVR_ClipAndSubmitQuad`). No copiar; sirve de confirmación histórica.
- Path GL: `glDepthMask(GL_FALSE)` ... `GL_TRUE` (`r_part.c:897,984`) ya
  está en nuestro `R_DrawParticles2` (`gl_main.c:531,615`). El modo
  triángulo (`GL_TRIANGLES`, 3 vértices, `glTexCoord` (0,0),(1,0),(0,1)) es
  el mismo patrón que nuquake/yquake2 GL1.

## 3. nuQuake Enhanced (`nuquake_enhanced`)

### 3.1 Render GLdc con direct buffer (`quake/renderer/r_part.c:723-825`)

- Partículas **3 vértices/partícula** (`r_part.c:752-754`):
  `origin` UV(0,0), `origin+up*scale` UV(1,0), `origin+right*scale` UV(0,1),
  con flags `VERTEX`/`VERTEX_EOL` (`gl_batcher.h:21-22`). La textura es un dot
  8×8 binario (`gl_rmisc.c:157-192`), por lo que el triángulo (mitad del quad)
  contiene el dot completo en su cuadrante superior izquierdo.
- Estructura de vértice empaquetada de 32 B `glvert_fast_t` (`glquake.h:72-81`):
  `flags, vec3, uv[2], color[4], pad/vertindex`; arrays alineados 32 B
  (`gl_batcher.c:12-14`) y `glColorPointer(GL_BGRA, ...)`.
- Direct buffer (`r_part.c:723-738, 823-825`):

```c
glvert_fast_t *submission_pointer = &r_batchedtempverts[0];
#ifdef GL_EXT_dreamcast_direct_buffer
  glEnable(GL_DIRECT_BUFFER_KOS);
  glDirectBufferReserve_INTERNAL_KOS(num_particle_verts, (int *)&submission_pointer,
                                     GL_TRIANGLE_STRIP);
#endif
/* ... se escribe directo submission_pointer++ ... */
glDrawArrays(GL_TRIANGLES, 0, num_particle_verts);
#ifdef GL_EXT_dreamcast_direct_buffer
  glDisable(GL_DIRECT_BUFFER_KOS);
#endif
```

- `glHint(GL_PERSPECTIVE_CORRECTION_HINT, GL_FASTEST)` durante partículas y
  `NICEST` después (`r_part.c:731,820`). **En el GLdc de `reference/GLdc`
  `glHint` es un no-op** (`GL/state.c:852-856` solo mira `GL_NICEST`); no
  esperar ganancia de esto en GLdc.
- `gl_batcher.c:112-141` aplica el mismo direct buffer a superficies.
- **Qué es `GL_EXT_dreamcast_direct_buffer`**: no existe en
  `reference/GLdc` (búsqueda sin resultados). Está en el fork que nuquake
  llevaba en `deps/libgl_neo`/`deps/libgl` (recuperable con
  `git show 2503819:deps/libgl_neo/GL/draw.c`, `.../state.c`,
  `.../include/glkos.h`). `glDirectBufferReserve_INTERNAL_KOS(count, &ptr, mode)`
  reserva hueco en `PolyList::vector` y devuelve el puntero al hueco;
  `submitVertices` salta `generate()` y transforma directo desde la memoria
  del usuario (`draw.c:1280-1330`), ahorrando la copia a `Vertex`. Los flags
  `GPU_CMD_VERTEX/EOL` (`0xe0000000`/`0xf0000000`) van en el struct.
  Adoptarlo requiere portar ese parche a nuestro GLdc/KOS (no es solo engine).
- El GLdc stock sí soporta `glColorPointer(GL_BGRA, ...)` (mapea a
  `_readColour4ubRevARGB`, `reference/GLdc/GL/attributes.c:336-350,687-704`),
  y el fast path de arrays es SoA (lee posición, color, UV y normal en loops
  separados, `draw_fastpath.inc`), así que **sin direct buffer** intercalar
  un `glvert_fast_t` no ayuda; sí ayuda reducir 6→3 vértices.
- `glDrawElements` en GLdc transforma cada índice por separado
  (`generateElementsFastPath`, `GL/draw.c:435-520`), sin caché de vértice:
  un index buffer de 4 vértices/6 índices **no** ahorra T&L en GLdc.
- Partículas en Dreamcast: `r_numparticles = 640` (`r_part.c:48-49`) y
  `fsincosr` para `R_EntityParticles` (`r_part.c:300-330`). No es trasladable
  tal cual a Q2 (2048 partículas vivas ya existen en cliente), pero es señal
  de que los ports DC recortan el pool.

## 4. q2dos (`q2dos`)

- Cliente (`client/cl_fx.c`, `client/cl_newfx.c`, `client/cl_view.c`):
  Q2 3.21/Yamagi base; `MAX_PARTICLES` 2048, `PARTICLE_GRAVITY 40`, alpha y
  `alphavel` iguales a los nuestros. Sin mejoras de particle system
  aprovechables.
- `ref_soft/r_part.c` (215 líneas) es un rasterizador software:
  - Proyecta el centro con `r_pright/r_pup/r_ppn` preescalados
    (`r_part.c:182-184`), `zi = 1/z`, cull por `PARTICLE_Z_CLIP` y por rect
    de pantalla, size `pix = (zi*0x8000) >> d_pix_shift` clampeado a
    `d_pix_min..d_pix_max` (`:79-114`).
  - Alpha en **3 niveles** (`:121-163`): `>0.66` opaco, `>0.33` usa
    `vid.alphamap[(color<<8)+dst]`, resto `vid.alphamap[color+(dst<<8)]`,
    y test de z-buffer por píxel (`pz[i] <= izi`).
  - Prefetch del siguiente `particle_t` en la ruta i386 (`:200-207`).
  - Nada de esto aplica a PVR/GL (blend hardware y sin framebuffer/z-buffer
    software); no copiar.

## 5. Qué portar a Makroncast (propuestas)

### P1 — PVR: reescribir el bucle de partículas con ejes en clip-space

Archivo: `src/backends/video/pvr/pvr_particle.c`. Es el cambio con mejor
relación valor/riesgo. Esquema:

```c
/* Una vez por pase, después de PVR_RestoreWorldMatrix() y de bind/estado: */
shz_vec4_t clip_up = shz_xmtrx_transform_vec4(shz_vec4_init(vup[0], vup[1], vup[2], 0.0f));
shz_vec4_t clip_rg = shz_xmtrx_transform_vec4(shz_vec4_init(vright[0], vright[1], vright[2], 0.0f));
clip_up.z = clip_up.w = 0.0f;   /* ortogonal a vpn: mismas z/w que el centro */
clip_rg.z = clip_rg.w = 0.0f;

const float base = (r_particle_size ? r_particle_size->value : 40.0f) * R_PARTICLE_SIZE_K;
qboolean sent_header = false;
uint32_t dr = pvr_dr_addr;

for (i = 0, p = r_newrefdef.particles; i < n; i++, p++) {
    shz_vec4_t c = shz_xmtrx_transform_vec4(
        shz_vec4_init(p->origin[0], p->origin[1], p->origin[2], 1.0f));
    if (!(c.w >= c.z + PVR_NEAR_CLIP_EPSILON))
        continue;                       /* las 4 esquinas comparten z/w: todo o nada */

    if (!sent_header) {                 /* flush perezoso: nunca header huérfano */
        PVR_FlushState();
        dr = pvr_dr_addr;
        sent_header = true;
    }

    float f = base * R_GetParticleScale(p);
    float invw;
    PVR_EMITV_INVW(c.w, invw);          /* 1 inversión por partícula, no 4 */
    /* c0 = c; c1 = c + clip_up*f; c2 = c + (clip_up+clip_rg)*f; c3 = c + clip_rg*f
       Emitir en el orden A,B,D,C (v0=origin, v1=up, v2=up+right, v3=right)
       con UV (UV0,UV0),(UV1,UV0),(UV0,UV1),(UV1,UV1) y el mismo argb en los 4. */
}
if (sent_header)
    pvr_dr_addr = dr;
```

Notas de implementación:

- Mantener el orden exacto de `PVR_ClipAndSubmitQuad`: emite `v[0], v[1],
  v[3], v[2]` = `A,B,D,C` (con `A=origin`, `B=up`, `C=up+right`, `D=right`),
  que conserva la diagonal interior `B-D` y el winding de los dos triángulos
  `(A,B,D)` + `(B,C,D)` (el strip produce `(A,B,D)` y `(D,B,C)`, cíclico de
  `(B,C,D)`). UVs: A=(UV0,UV0), B=(UV1,UV0), D=(UV0,UV1), C=(UV1,UV1).
- `PVR_EMITV_INVW` + `pvr_dr_commit`/`*dr ^= 32` se copian del patrón de
  `SubmitVertDR` (`pvr_clip.c:82-107`) y de `pvr_alias.c:838-988`; cachear
  `dr` local y sincronizar `pvr_dr_addr` al entrar/salir de `PVR_FlushState`.
- La llamada a `PVR_FlushState()` de hoy (`pvr_clip.c:241`) se hace **por
  partícula** vía `PVR_ClipAndSubmitQuad`, y dentro llama `PVR_HeaderDimsOK`
  y compara 7 campos de caché (`pvr_context.c:234-266`); con el flush
  perezoso una vez por pase desaparece ese coste por partícula.
- Conservar `R_ParticleColorGamma`/`PVR_PackARGB` por ahora; la LUT de
  paleta (§3.1 del doc de 2026-12-21) es un segundo cambio independiente.
- Validar: partículas detrás, cruzando el plano near (origen justo detrás:
  deben descartarse; si el near-clip epsilon y `R_GetParticleScale` acercan
  una partícula, el centro decide) y el culling por `PVR_SetWrap`/estado.

### P2 — Compartido: textura redonda suave + look configurable (opcional)

- Generar 32×32 RGBA (RGB=255, A=`(1-(dx²+dy²))²*255`) en `r_particle.c`,
  opción `r_particle_round`/`r_particles` (1=redonda suave, 2=cuadrada
  clásica), con factor de tamaño para que el área cubierta coincida con la
  textura 16×16 actual. Cuidado: la textura actual tiene el dot en el
  cuadrante superior izquierdo y las UV actuales `R_PARTICLE_UV0/UV1`=
  0.0625/0.9375 escalan en consecuencia; si se cambia a textura llena 0..1
  hay que recalibrar UV y/o `R_PARTICLE_SIZE_K`. Mantener la textura actual
  como default si se busca neutralidad visual.
- El generador del PS2 (`texture.cpp:342-361`) y el de QuakeSpasm
  (`r_part.c:54-66`) son el código de referencia.
- Para PVR el coste de VRAM es 32×32×2 B = 2 KB (ARGB4444) frente a 512 B,
  irrelevante; el filtrado bilineal ya está activo.

### P2 — GL/GLdc: volver a 3 vértices/partícula (o hacerlo cvar)

- Nuestro `R_DrawParticles2` (`gl_main.c:541-598`) emite 6 vértices por
  partícula; upstream yquake2 GL1 (`q2_sourceports/yquake2/src/client/refresh/gl1/gl1_main.c:437-503`)
  y nuquake emiten 3 (un triángulo, UV (0.0625,0.0625),(1.0625,0.0625),(0.0625,1.0625)).
  En GLdc el fast path recorre cada vértice; 3→6 es el doble de T&L/escritura
  en un renderer por CPU.
- Antes de cambiar el default, A/B visual en GL/GLdc (el triángulo recorta
  la mitad del quad; con la textura dot en el cuadrante superior izquierdo
  el dot queda contenido, pero las UVs actuales 0.0625..0.9375 no están
  calibradas para el triángulo de yquake2). Alternativa: añadir cvar tipo
  `r_quadparticles` de QuakeSpasm para medir en DC sin perder el look actual.
- No intentar `glDrawElements` para quads en GLdc (sin caché de vértice).
- Evaluar direct buffer solo si se decide portar el parche de `libgl_neo`;
  sin él, intercalar `glvert_fast_t` no aporta por el fast path SoA de GLdc.

### P2 — Cliente: inlinear `V_AddParticle`

- Exponer `r_numparticles`/`r_particles` en `client.h` y mover el cuerpo a
  `static inline` (patrón PS2 `client.h:506-524`), quitando
  `V_EnsureParticleBuffer()` del hot path (ya se llama en `V_Init`,
  `cl_view.c:700`).
- Confirmar que `INSTANT_PARTICLE time=0` ya está (`cl_particles.c:220-224`),
  no duplicar.

### P3 — Micro: LUT de color de paleta

- Ya propuesto en §3.1 del doc de 2026-12-21: `pal_base[p->color]` + 3
  `pal_gammatable[...]` por partícula → LUT de 256 entradas ARGB
  reconstruida con `Palette_UpdateGamma`. Aplica a GL y PVR; PS2 usa
  exactamente esa idea (`gamma::Palette()`, `view.cpp:2411-2421`). Medir
  antes/después en escena densa.

## 6. Cómo medir

- El dump conocido de `base1` no tenía `R_DrawParticles` en pantalla.
  Capturar con:
  - `cl_testparticles 1` (crea `MAX_PARTICLES`=2048 partículas delante de
    la cámara; `cl_view.c:184-208`), o un mapa con muchas explosiones
    (`map bench_effects`, `mkdc_dev.menu` "fx & particles").
  - `cl_metrics_profiling 1` + `metrics_dump`/`metrics_dump_save`, mirar
    timer `R_DrawParticles` y `PVR_RegMs`/`PVR_VtxBuf`.
- A/B de una sola cosa: primero el hoist de PVR (debe bajar
  `R_DrawParticles` y `PVR_RegMs` sin cambiar píxeles), luego LUT de color,
  luego look de textura; GL/GLdc el cambio de 3 vs 6 vértices.
- Validación visual obligatoria: partículas cruzan el near plane (disparar
  pegado a una pared/explosión en primera persona), fade de alpha (humo),
  `r_particle_square 1` y agua delante/detrás (orden TR).

## 7. Referencias rápidas

- PS2: `quake2-ps2/src/ps2/renderer/view.cpp:2345-2431` (`RenderParticles`),
  `render_system.cpp:1126-1155,1251-1284` (`MakeParticleHead`,
  `DrawParticles`), `vu1progs/particles.vusl:1-92`,
  `texture.cpp:322-361` (`MakeParticlePattern`),
  `src/client/client.h:506-524` (`V_AddParticle` inline).
- QuakeSpasm-DC: `quakespasm-dc/Quake/r_part.c:26-47,54-178,830-995`
  (texturas, cvars, draw GL/PVR), `Quake/pvr_sprite.c:28-66`.
- nuQuake: `nuquake_enhanced/quake/renderer/r_part.c:46-69,700-825`
  (partículas 3 verts + direct buffer), `gl_rmisc.c:157-192` (dot 8×8),
  `gl_batcher.c:112-141`, `glquake.h:72-81`; fork GLdc en git `2503819`:
  `deps/libgl_neo/GL/draw.c` (`glDirectBufferReserve_INTERNAL_KOS`),
  `state.c` (`GL_DIRECT_BUFFER_KOS`), `include/glkos.h:117-120`.
- q2dos: `q2dos/ref_soft/r_part.c:20-215`.
- Makroncast actual: `src/backends/video/refresh/r_particle.c`,
  `src/backends/video/pvr/pvr_particle.c:82-126`,
  `pvr_clip.c:82-107,195-243`, `pvr_context.c:234-266`,
  `src/backends/video/gl/gl_main.c:507-617`,
  `src/client/cl_view.c:94-110`, `src/client/cl_particles.c:191-261`,
  `src/backends/video/ref.h:16`.
