# Plan: Blob Shadows (r_shadows == 1)

## Goal

Reemplazar las planar projection shadows de Quake 2 (que no funcionan en
Dreamcast/GLdc) por blob shadows simples al estilo Quake 3, implementadas
como un archivo compartido `r_shadows.c` que sirva a ambos renderizadores
(GL1 y Software).

```
r_shadows 0  →  sin sombras (default)
r_shadows 1  →  blob shadows (nuevo)
r_shadows 2  →  planar projection legacy (Q2 actual, PC-only)
```

---

## Background

### Quake 2 actual (planar projection)

`R_DrawAliasShadow()` en `gl1_mesh.c:243-313` proyecta **cada vértice** del
modelo sobre un plano horizontal usando `glPushMatrix/glPopMatrix` y
transformaciones manuales. No funciona en GLdc porque:

- `glPushMatrix`/`glPopMatrix` no están implementados correctamente
- Las transformaciones de proyección manual fallan con el pipeline PVR
- Requiere texturing deshabilitado + color flat, que GLdc no maneja bien

### Quake 3 blob shadows (referencia)

En `ioq3/code/cgame/cg_players.c:2005-2049`:

1. Traza 128 unidades hacia abajo desde el player
2. Calcula alpha = 1.0 - trace.fraction (fade con altura)
3. Llama a `CG_ImpactMark()` que crea un quad de 24 unidades orientado
   a la normal de la superficie
4. Lo fragmenta contra el BSP (opcional) y lo dibuja con alpha blend

### Simplificación para Makroncast

No necesitamos el sistema completo de impact marks ni fragmentación BSP.
Un solo quad (billboard o proyectado al piso) por entidad es suficiente.

---

## Arquitectura: r_shadows.c compartido

```
src/client/refresh/r_shadows.c   (NUEVO, siempre linkeado)
src/client/refresh/r_shared.h    (declaración de funciones + cvar)
src/client/refresh/r_cvar.c      (registro del cvar)
objs_common.mk                   (REFRESH_MANAGER_OBJS_ += r_shadows.o)
```

### Qué va en r_shadows.c

```
// ---- shared/public ----

extern cvar_t *r_shadows;     // 0=none, 1=blob, 2=planar projection

typedef struct {
    qboolean valid;
    vec3_t   origin;
    float    alpha;
    float    angle;
} blobshadow_t;

// Callback: cada renderer implementa cómo dibujar un quad de sombra
typedef void (*shadow_draw_quad_fn)(const blobshadow_t *shadow);

// Shared: itera entidades, filtra, calcula, llama al callback por cada una
void R_DrawBlobShadows(shadow_draw_quad_fn draw_quad);

// Shared: registra cvars
void R_RegisterShadowCvars(void);

// Shared: BSP raycast que busca el piso abajo de la entidad
float R_RecursiveShadowPoint(mnode_t *node, vec3_t start, vec3_t end, vec3_t out);

// Por implementar en cada renderer:
// GL1 → R_DrawBlobShadowQuad() dibuja con buffer system + texture
// SW  → R_DrawBlobShadowQuad() dibuja con polydesc

// SHADOW_DISTANCE = 128 (igual que Q3)
// Radio del blob = 24 (igual que Q3)
// Textura: 32x32
```

### Filter de entidades

No todas las entidades deberían proyectar sombra. La siguiente tabla
define qué recibe blob shadow y por qué:

| Tipo de entidad | Model Type | ¿Sombra? | Razón |
|---|---|---|---|
| Player / Enemigos | `mod_alias` | **Sí** | Caso principal, igual que Q3 |
| Items en piso (ammo, armor, health) | `mod_alias` | **Sí, si trace encuentra piso** | El trace de 128 unid. detecta si están cerca del suelo |
| Items flotando (>128 unid.) | `mod_alias` | No (trace no llega) | Natural — si flota muy alto, no proyecta |
| Vehículos/objetos grandes | `mod_alias` | Sí | Misma lógica |
| Entidades en pared (turret, etc.) | `mod_brush` | No | No son alias, el trace horizontal no tiene sentido |
| Sprites (fuego, efectos) | `mod_sprite` | No | Son efectos 2D |
| Beams (láser, rayo) | `RF_BEAM` | No | Son líneas, no tiene sentido |
| Viewmodel (arma en mano) | `mod_alias` | No | `RF_WEAPONMODEL` lo excluye |
| Entidades TRANSLUCENT | cualquier | No | `RF_TRANSLUCENT` — humo, fantasmas, etc. |
| Entidades NOSHADOW explícito | cualquier | No | `RF_NOSHADOW` — flag legacy por si un mapa lo pide |

### Dispatcher pattern

Usamos **callback** para evitar duplicar el loop de entidades + filtros
en cada renderer. El shared code itera, filtra y calcula; cada renderer
solo implementa cómo dibujar el quad:

```c
// r_shadows.c (compartido)
void R_DrawBlobShadows(shadow_draw_quad_fn draw_quad) {
    for (i = 0; i < r_newrefdef.num_entities; i++) {
        entity_t *ent = &r_newrefdef.entities[i];

        if (r_shadows->value != 1) continue;
        if (ent->flags & (RF_NOSHADOW | RF_TRANSLUCENT | RF_WEAPONMODEL)) continue;
        if (ent->flags & RF_BEAM) continue;
        if (!ent->model) continue;
        if (ent->model->type != mod_alias) continue;

        blobshadow_t shadow;
        R_CalcBlobShadow(ent, &shadow);
        if (shadow.valid) draw_quad(&shadow);
    }
}

// gl1_main.c
R_DrawBlobShadows(R_DrawBlobShadowQuad);

// sw_main.c  
R_DrawBlobShadows(R_DrawBlobShadowQuad);
```

### El problema del trace: BSP raycast

El renderer **no tiene acceso** a `SV_BoxTrace` ni `CM_BoxTrace` (están en
server/common, no expuestos via `refimport_t`). Sin embargo, el renderer **ya
carga y camina el BSP** — `R_RecursiveLightPoint()` en `r_light.c:179` recorre
el árbol de nodos para muestrear lightmaps.

Solución: **BSP raycast propio** (`R_RecursiveShadowPoint`), idéntico a
`R_RecursiveLightPoint` pero buscando el primer leaf sólido en lugar de luz.

### Algoritmo de R_RecursiveShadowPoint

```
R_RecursiveShadowPoint(node, start, end, out_hitpoint):

1. Si node->contents != CONTENTS_NODE → es leaf, retornar -1 (no hay superficie)

2. Calcular front/back del rayo contra el plano del nodo

3. Si ambos extremos están del mismo lado → bajar por ese hijo, repetir

4. Calcular punto medio (frac, mid) donde el rayo cruza el plano

5. Bajar por el hijo frontal (side):
   a. Llamar R_RecursiveShadowPoint(hijo, start, mid, out_hitpoint)
   b. Si retorna >= 0 → encontramos superficie, retornar esa fracción

6. Bajar por el hijo trasero:
   a. Llamar R_RecursiveShadowPoint(hijo, mid, end, out_hitpoint)
   b. Si retorna >= 0 → encontramos superficie, retornar esa fracción

7. Si ningún hijo retornó hits → retornar -1
```

La diferencia clave con `R_RecursiveLightPoint`: en lugar de leer lightmaps
al impactar una superficie, solo nos interesa **si el rayo intersecta un leaf
sólido** (`contents & CONTENTS_SOLID`). No necesitamos información de la
superficie — solo la fracción del rayo para calcular alpha y el punto de
impacto para posicionar el quad.

**Alternativa descartada (binary search + Mod_PointInLeaf):**
Disponible pero ~8x más costosa en CPU. `Mod_PointInLeaf()` ya existe
en el renderer — dado un punto devuelve el leaf BSP. Se podrían samplear
puntos con binary search para encontrar el piso sin escribir walk recursivo.
Descartado en favor del recursive walk por eficiencia en SH-4.
Dejar **comentario en el código** mencionando esta alternativa.

### Algoritmo de R_CalcBlobShadow

```
1. end = ent->origin; end[2] -= SHADOW_DISTANCE
2. fraction = R_RecursiveShadowPoint(r_worldmodel->nodes, ent->origin, end, hitpoint)

3. Si fraction < 0 → no hay piso abajo → out->valid = false

4. out->origin = hitpoint + (0, 0, 0.125)  // pequeño offset Z
5. out->alpha = clamp(1.0 - fraction, 0, 1)  // más alto = más tenue
6. out->angle = ent->angles[1]  // yaw (para orientación del quad)
```

### Costo en CPU

| Operación | Ciclos SH-4 |
|-----------|-------------|
| Por nodo BSP: 2 productos punto + 1 división + 3 MADs | ~30 ciclos |
| Nodos recorridos por entidad (promedio) | 10-15 |
| **Total por entidad** | ~300-450 ciclos |
| 50 entidades × 60fps | ~15k-22k ciclos/frame |
| **% de un SH-4 @ 200MHz** | **~1-2%** |

### Pipeline hook

En GL1 (`gl1_main.c`), tras `R_DrawEntitiesOnList(false)` línea 1068:

```c
R_DrawBlobShadows(R_DrawBlobShadowQuad);
```

En Soft (`sw_main.c`), tras `R_DrawEntitiesOnList(false)` línea 1488:

```c
R_DrawBlobShadows(R_DrawBlobShadowQuad);
```

Cada renderer implementa su propia función de callback:

```c
// GL1: dibuja quad con buffer system (buf_singletex + texture + alpha)
static void R_DrawBlobShadowQuad(const blobshadow_t *shadow) {
    R_UpdateGLBuffer(buf_singletex, blob_texnum, 0, 0, shadow->alpha);
    // ... 4 vértices billboard, GL_TRIANGLE_FAN, R_ApplyGLBuffer
}

// SW: dibuja quad con r_polydesc
static void R_DrawBlobShadowQuad(const blobshadow_t *shadow) {
    r_polydesc.pixels = blob_image->pixels[0];
    // ... 4 vértices en r_clip_verts, R_ClipAndDrawPoly
}
```

---

## Textura de blob shadow

### Generación procedural (r_shadows.c)

32×32, `GL_LUMINANCE_ALPHA`, GL_UNSIGNED_BYTE:

```c
for each pixel (x, y):
    dx = x - 15.5   // center
    dy = y - 15.5
    dist = sqrt(dx*dx + dy*dy)
    if dist > 15.5:
        L = 0, A = 0        // fuera del círculo, transparente
    else:
        L = 0               // negro
        A = 1.0 - dist/15.5 // degradado suave
```

Resultado: negro puro con alpha en degradado circular. En VRAM ocupa
32×32×2 = 2048 bytes (ARGB4444 via GLdc = 2048 bytes).

### Uso en GL1

```c
// upload
glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE_ALPHA,
             32, 32, 0, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, data);

// draw (por entidad) — ground quad, horizontal en el piso
R_UpdateGLBuffer(buf_singletex, blob_texnum, 0, 0, shadow->alpha);
float r = 24, z = shadow->origin[2] + 0.125f;
float x = shadow->origin[0], y = shadow->origin[1];
GLBUFFER_SINGLETEX( x - r, y - r, z, 0, 0 )
GLBUFFER_SINGLETEX( x + r, y - r, z, 1, 0 )
GLBUFFER_SINGLETEX( x + r, y + r, z, 1, 1 )
GLBUFFER_SINGLETEX( x - r, y + r, z, 0, 1 )
R_SetBufferIndices(GL_TRIANGLE_FAN, 4)
R_ApplyGLBuffer()
```

### Uso en Software Renderer

```c
// Usar el mismo path que R_DrawSprite (sw_sprite.c)
// 4 vértices en r_clip_verts, textura paletizada, alpha blend
r_polydesc.pixels       = blob_image->pixels[0];
r_polydesc.pixel_width  = 32;
r_polydesc.pixel_height = 32;
r_polydesc.vup/vright/vpn = orientación según normal del piso o camera
r_polydesc.nump = 4;
R_ClipAndDrawPoly(alpha, false, true);  // true = translucent
```

---

## Problemas detectados

### 1. Software renderer no tiene `glPolygonOffset`

**Solución**: offset manual en Z de +0.125 unidades sobre `trace.endpos[2]`.
A 128 unidades de altura máxima, un offset de 0.125 es imperceptible pero
suficiente para evitar z-fighting con el suelo.

### 2. Software renderer no tiene textura GL_LUMINANCE_ALPHA

Usa paletted 8-bit. La textura de blob shadow se generará como paletted:
- Palette index 0-255 = negro con alpha progresivo
- Index 255 = transparente (como el convention de Quake 2)
- O usar el sistema de alpha map existente (`vid_alphamap`)

**Alternativa**: dibujar un spanlet con color constante negro y stippling
para el degradado — sin textura, solo lógica de alpha por píxel.
Sería más rápido en SH-4 que una textura lookup.

### 3. Ground quad (no billboard)

La sombra es un quad **tendido en el piso** (paralelo al plano XZ), no
facing camera. Un billboard facing camera se vería como una línea delgada
desde ángulos bajos. Los 4 vértices en world space:

```c
r = 24; z = shadow->origin[2] + 0.125;
x = shadow->origin[0]; y = shadow->origin[1];
verts[0] = {x - r, y - r, z}
verts[1] = {x + r, y - r, z}
verts[2] = {x + r, y + r, z}
verts[3] = {x - r, y + r, z}
```

### 4. Adaptación a rampas (v2, no implementado)

El raycast solo devuelve el punto de impacto, **no la normal** de la
superficie. En v1 el quad es siempre horizontal. En rampas la sombra se
ve ligeramente elevada de un lado — con radio 24 es imperceptible.

Para v2 se puede capturar `lightplane` (como hace `R_RecursiveLightPoint`)
y rotar el quad para alinearlo a la pendiente.

### 5. Solapamiento de sombras

Si dos entidades están cerca, sus blob shadows se overlapan. El alpha
blending suma correctamente (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA).

### 6. Entidades sin trace (items, powerups)

Q3 solo hace blob shadows para players. **v1**: solo alias models.

### 7. Collision trace resuelto (no había, ahora hay)

`R_RecursiveShadowPoint` reemplaza la necesidad de `CM_BoxTrace`.
No requiere modificar `refimport_t`. Usa `r_worldmodel` ya cargado.

### 8. Depth buffer policy

| Estado | Valor | Razón |
|--------|-------|-------|
| Depth test | ON | No atravesar paredes/geometry |
| Depth write | OFF | No contaminar Z-buffer |
| Blend | ON | `GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA` |
| Cull | OFF | Quad bidimensional |

### 9. Timing de init de la textura

La textura de blob shadow se genera y sube **una vez** en `R_Init()` /
`RE_Init()` de cada renderer, no por mapa. La textura es procedural
(constante) — no depende de assets del juego.

---

## Archivos a modificar

### 1. `src/client/refresh/r_shared.h`

Agregar al final:

```c
extern cvar_t *r_shadows;

typedef struct {
    qboolean valid;
    vec3_t   origin;
    float    alpha;
    float    angle;
} blobshadow_t;

typedef void (*shadow_draw_quad_fn)(const blobshadow_t *shadow);

void R_DrawBlobShadows(shadow_draw_quad_fn draw_quad);
float R_RecursiveShadowPoint(mnode_t *node, vec3_t start, vec3_t end, vec3_t out);
void R_RegisterShadowCvars(void);
```

### 2. `src/client/refresh/r_cvar.c`

Registrar:

```c
cvar_t *r_shadows;
// ...
r_shadows = ri.Cvar_Get("r_shadows", "0", CVAR_ARCHIVE);
```

### 3. `objs_common.mk`

Agregar a `REFRESH_MANAGER_OBJS_`:

```
$(R)r_shadows.o
```

### 4. `src/client/refresh/gl1/gl1_main.c` — `RE_RenderFrame()`

Insertar llamada a `R_DrawBlobShadows()` entre opacos y partículas:

```c
R_DrawEntitiesOnList(false);  // línea 1068
R_DrawBlobShadows();          // NUEVO
R_RenderDlights();            // línea 1070
```

### 5. `src/client/refresh/soft/sw_main.c` — `RE_RenderFrame()`

Insertar llamada a `R_DrawBlobShadows()` entre opacos y partículas:

```c
anytranslucent = R_DrawEntitiesOnList(false);  // línea 1488
R_DrawBlobShadows();                           // NUEVO
R_DrawParticles();                             // línea 1498
```

### 6. `src/client/refresh/gl1/gl1_cvar.c`

Agregar referencia a `r_shadows` si el cvar se registra desde
`r_cvar.c` (compartido). Si se registra desde `R_RegisterShared()`
en `r_cvar.c`, no tocar.

---

## Archivos a crear

### `src/client/refresh/r_shadows.c`

~250 líneas:

```
R_RecursiveShadowPoint()   → BSP raycast, busca leaf sólido (~60 líneas)
R_CalcBlobShadow()          → llama al raycast, completa blobshadow_t
R_GenBlobShadowTexture()    → genera pixel data (retorna buffer + w/h)
R_DrawBlobShadows()         → itera entidades, filtra, llama al callback
```

---

## Orden de implementación

1. Crear `r_shadows.c` — `R_RecursiveShadowPoint()` + `R_CalcBlobShadow()` + `R_DrawBlobShadows()` + `R_GenBlobShadowTexture()`
2. Agregar declaraciones en `r_shared.h` (cvar, typedefs, prototipos)
3. Registrar cvar `r_shadows` en `r_cvar.c`
4. Agregar `r_shadows.o` a `objs_common.mk` → `REFRESH_MANAGER_OBJS_`
5. GL1: implementar `R_DrawBlobShadowQuad()` + upload textura + hook en pipeline
6. Probar en PC (GL1)
7. Soft: implementar `R_DrawBlobShadowQuad()` + upload textura + hook en pipeline
8. Probar en PC (Soft)
9. Probar en Dreamcast (GLdc + PVR)
10. Ajustar z-fighting según plataforma

---

## Preguntas abiertas

- ¿Adaptación a rampas para v2? El raycast puede devolver la normal del
  plano BSP (como hace `R_RecursiveLightPoint` con `lightplane`). Con eso
  se puede rotar el quad para seguir la pendiente. Decidido: v1 no lo hace.

- ¿Items muy cerca del piso vs en pedestales? Un item en un pedestal a
  20 unidades del piso va a proyectar sombra con alpha ~0.84. Se ve bien.
  Si queremos excluir ciertos items, se necesita un flag de entity_state
  en el gamecode — overkill para v1.
