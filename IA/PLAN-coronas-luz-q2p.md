# PLAN: Coronas de Luz (Lens Flares) desde q2p

## Resumen

Portar el sistema de coronas luminosas (lens flares) del port **q2p** a Makroncast.
Las coronas son halos/brillos que se renderizan como billboards sobre fuentes de luz
del mapa (superficies BSP con `SURF_LIGHT` y `value > 100`).

---

## 1. Estructuras de Datos y Constantes

### 1.1. `flare_t` — `src/client/vid/header/ref.h`

Añadir antes de `refdef_t`:

```c
#define MAX_FLARES           1024
#define MAX_FLARE_TEXTURES   8

typedef struct {
    vec3_t  origin;    // Posición mundial
    vec3_t  color;     // Color RGB (promedio de textura)
    int     size;      // Tamaño del billboard (10–35)
} flare_t;
```

### 1.2. `refdef_t` — mismo archivo

Agregar al final del struct, antes del `}`:

```c
    int     num_flares;
    flare_t *flares;
```

### 1.3. `mtexinfo_t` — `src/client/refresh/r_shared.h`

Agregar el campo `value` que falta (intensidad de luz del BSP):

```
typedef struct mtexinfo_s {
    float   vecs[2][4];
    int     flags;
    int     value;         // <-- NUEVO: intensidad de luz (desde texinfo_t del BSP)
    int     numframes;
    struct mtexinfo_s *next;
    struct image_s *image;
} mtexinfo_t;
```

Nota: Respetar la posición `flags → value → numframes` no es crítico, pero es
más legible ponerlo entre flags y numframes.

### 1.4. `SURF_LIGHT` — `src/client/refresh/r_shared.h`

Definir si no existe (buscar primero en `yquake2/src/game/q_shared.h`):

```c
#define SURF_LIGHT  0x1
```

---

## 2. Shared Layer — `src/client/refresh/r_flare.c` (NUEVO)

Módulo compartido de gestión de coronas. Compilado en `REFRESH_MANAGER_OBJS_`.

### 2.1. Globales

```c
flare_t r_flares[MAX_FLARES];
int     r_numflares;
struct image_s *r_flare_textures[MAX_FLARE_TEXTURES];
```

### 2.2. Funciones

#### `void R_ClearFlares(void)`

- Hace `r_numflares = 0`

#### `void R_AddFlareSurface(msurface_t *surf)`

Llamada desde cada `Mod_LoadFaces` (GL1 y SW). Lógica:

1. **Descartar si NO tiene `SURF_LIGHT`**:
   ```c
   if (!(surf->texinfo->flags & SURF_LIGHT))
       return;
   ```
2. **Descartar si tiene flags incompatibles**:
   ```c
   if (surf->flags & (SURF_SKY | SURF_DRAWSKY))
       return;
   if (surf->texinfo->flags & (SURF_TRANS33 | SURF_TRANS66 | SURF_FLOWING | SURF_DRAWTURB | SURF_WARP))
       return;
   ```
3. **Descartar si intensidad baja**: `surf->texinfo->value <= 100`
4. **Calcular centro del polígono**:
   - Iterar `surf->numedges`, obtener vértices via `surfedges[edge]` y `vertexes[abs(edge)]`
   - Acumular promedios → `poly_center`
5. **Calcular tamaño**: basado en diagonal del bounding box de la superficie → mapear a rango [10, 35]
6. **Obtener color promedio de la textura**:
   - Acceder a `surf->texinfo->image` (ya cargada)
   - Si tiene datos en RAM (`image->pixels` o similar), promediar
   - En GL1, también se puede leer de RAM (evitar `glGetTexImage`)
   - Escalar por `r_lensflare_intens->value / (width * height)`
   - Aplicar gamma: si color < 0.5 → * 0.5 ; si >= 0.5 → * 0.5 + 0.5
7. **Desplazar origen**: 2 unidades a lo largo de la normal de la superficie (hacia adentro del mapa)
8. **Almacenar**:
   ```c
   if (r_numflares < MAX_FLARES) {
       r_flares[r_numflares].origin = ...;
       r_flares[r_numflares].color = ...;
       r_flares[r_numflares].size = ...;
       r_numflares++;
   }
   ```

#### `void R_LoadFlareTextures(void)`

```c
for (int i = 0; i < MAX_FLARE_TEXTURES; i++) {
    char name[64];
    snprintf(name, sizeof(name), "gfx/flare%d.pcx", i);
    r_flare_textures[i] = R_FindImage(name, it_pic);
    if (!r_flare_textures[i])
        r_flare_textures[i] = r_notexture;
}
```

#### `qboolean R_IsFlareVisible(vec3_t start, vec3_t end)`

Chequeo de oclusión por BSP ray traversal.
Se implementa adaptando `R_RecursiveLightPoint` (`r_light.c:179`):

```c
qboolean R_IsFlareVisible(mnode_t *node, vec3_t start, vec3_t end) {
    // BSP walk recursivo desde start a end
    // Si se encuentra una superficie sólida en el camino → return false
    // Si se llega al final sin colisión → return true

    // En cada nodo:
    //   1. Calcular split point
    //   2. Recorrer front side
    //   3. Si hay superficie sólida en el nodo actual → false
    //   4. Recorrer back side
    // Si no se encuentra nada → true
}
```

#### `void R_GetFlareField(qboolean *visible, vec3_t vieworg)`

Por cada flare, poblar un array de visibilidad:

```c
for (int i = 0; i < r_numflares; i++) {
    visible[i] = R_IsFlareVisible(r_worldmodel->nodes, vieworg, r_flares[i].origin);
}
```

### 2.3. Registro en `Mod_LoadFaces`

Tanto en `gl1_model.c:Mod_LoadFaces` como en `sw_model.c:Mod_LoadFaces`,
después de construir cada `msurface_t out`, añadir:

```c
Mod_AddFlareSurface(out);
```

### 2.4. Inicialización

En `R_InitImages()` o `R_BeginRegistration()`, llamar `R_LoadFlareTextures()`.

---

## 3. GL1 Renderer — `src/client/refresh/gl1/`

### 3.1. `gl1_flare.c` (NUEVO)

#### `void R_DrawFlare(flare_t *flare)`

Mismo patrón que `R_DrawSpriteModel` (`gl1_main.c:88`):

```c
static void R_DrawFlare(flare_t *flare) {
    vec3_t origin, v, right, up;
    float dist;

    VectorCopy(flare->origin, origin);
    VectorSubtract(origin, r_origin, v);
    dist = VectorLength(v) * (flare->size * 0.01f);

    // Billboard: normalizada hacia el viewer
    VectorScale(vright, dist, right);
    VectorScale(vup, dist, up);

    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_TEXTURE_2D);

    // Textura cíclica
    int tex_idx = flare_num % MAX_FLARE_TEXTURES;
    GL_Bind(r_flare_textures[tex_idx]);

    glColor4f(flare->color[0] * 0.25f, flare->color[1] * 0.25f,
              flare->color[2] * 0.25f, 1.0f);

    glBegin(GL_QUADS);
    // 4 vértices del billboard
    glTexCoord2f(0, 0); glVertex3f(origin[0] - right[0] - up[0],
                                    origin[1] - right[1] - up[1],
                                    origin[2] - right[2] - up[2]);
    glTexCoord2f(1, 0); glVertex3f(origin[0] + right[0] - up[0],
                                    origin[1] + right[1] - up[1],
                                    origin[2] + right[2] - up[2]);
    glTexCoord2f(1, 1); glVertex3f(origin[0] + right[0] + up[0],
                                    origin[1] + right[1] + up[1],
                                    origin[2] + right[2] + up[2]);
    glTexCoord2f(0, 1); glVertex3f(origin[0] - right[0] + up[0],
                                    origin[1] - right[1] + up[1],
                                    origin[2] - right[2] + up[2]);
    glEnd();

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}
```

Nota: Si el GL1 usa `glbuffer_t` en vez de `glBegin/glEnd`, adaptar al sistema
de batching existente. Verificar cómo dibuja sprites hoy (`R_DrawSpriteModel`
usa `glBegin(GL_TRIANGLE_FAN)` + `glEnd` en `gl1_main.c:175–194`).

#### `void R_RenderFlares(void)`

```c
void R_RenderFlares(void) {
    if (!r_lensflare->value)
        return;
    if (r_newrefdef.rdflags & RDF_NOWORLDMODEL)
        return;

    for (int i = 0; i < r_numflares; i++) {
        if (R_IsFlareVisible(r_origin, r_flares[i].origin)) {
            R_DrawFlare(&r_flares[i]);
        }
    }
}
```

### 3.2. `gl1_main.c` — Inserción en Pipeline

En `R_RenderView()` (`gl1_main.c:956`), justo después de `R_DrawWorld()` (línea 1114)
y ANTES de `R_DrawEntitiesOnList(false)` (línea 1116):

```c
// Línea 1114: R_DrawWorld();
R_RenderFlares();           // <-- NUEVO
// Línea 1116: R_DrawEntitiesOnList(false);
```

Esto sigue el orden de q2p: mundo → flares → entidades opacas → dlights →
partículas → entidades translúcidas → alpha surfaces.

### 3.3. `gl1/header/local.h` — Declaraciones

Añadir:

```c
extern cvar_t *r_lensflare;
extern cvar_t *r_lensflare_intens;
extern struct image_s *r_flare_textures[MAX_FLARE_TEXTURES];
```

---

## 4. Software Renderer — `src/client/refresh/soft/`

### 4.1. `sw_flare.c` (NUEVO)

#### `void R_DrawSoftwareFlare(flare_t *flare)`

Dibujar billboard con blending aditivo en framebuffer 8-bit paletizado:

1. **Proyectar** posición 3D a 2D screen:
   ```c
   float x = ...; // transform view → screen
   float y = ...;
   ```
2. **Calcular tamaño en píxeles**: `screen_size = dist * (flare->size * 0.01) * fov_factor`
3. **Calcular región afectada** (bounding box del billboard en screen)
4. **Para cada píxel en la región**:
   a. Calcular coordenada UV relativa al centro del billboard
   b. Samplear textura flare (point sampling)
   c. Si alpha de textura > umbral:
      - Leer píxel actual del framebuffer (8-bit palette index)
      - Expandir a RGB usando `pal_rgba[current_pixel]`
      - Hacer blend aditivo: `r = min(r_fb + r_flare * flare_color * alpha, 255)`
      - Convertir de vuelta a 8-bit: buscar índice más cercano en paleta
      - Escribir al framebuffer

**Optimización Dreamcast**: Usar buffer de línea intermedio de 32-bit para la
región del billboard, hacer blend en 32-bit, luego cuantizar a 8-bit al
escribir de vuelta. Esto evita expandir todo el framebuffer.

### 4.2. `sw_main.c` — Inserción en Pipeline

En `RE_RenderFrame()` (`sw_main.c:1424`), después de `R_EdgeDrawing()` (línea 1499)
y antes de `R_DrawEntitiesOnList(false)` (línea 1523):

```c
// Línea 1499: R_EdgeDrawing(&ent);
R_RenderSoftwareFlares();   // <-- NUEVO
// Línea 1523: R_DrawEntitiesOnList(false);
```

### 4.3. `soft/header/local.h` — Declaraciones

Añadir:

```c
extern cvar_t *r_lensflare;
extern cvar_t *r_lensflare_intens;
void R_RenderSoftwareFlares(void);
```

---

## 5. CVARs — `src/client/refresh/r_cvar.c`

Añadir al archivo existente:

```c
cvar_t *r_lensflare;
cvar_t *r_lensflare_intens;
```

En `R_RegisterShared()`:

```c
r_lensflare = ri.Cvar_Get("r_lensflare", "1", CVAR_ARCHIVE);
r_lensflare_intens = ri.Cvar_Get("r_lensflare_intens", "1.5", CVAR_ARCHIVE);
```

---

## 6. Lens Flare Cinemático 2D (Estilo PSX/Q2)

Además del billboard 3D en la posición de la luz (secciones 3-4), se añade un
efecto **2D de post-process** que simula el destello de lente: elementos
secundarios proyectados en pantalla a lo largo del eje
*(centro de pantalla → posición 2D del flare)*.

### 6.1. Texturas

Tres texturas simples en `gfx/`:

| Archivo | Forma | Tamaño |
|---------|-------|--------|
| `gfx/lens_ring.pcx` | Anillo / aro | 32×32 |
| `gfx/lens_spot.pcx` | Spot / círculo sólido | 32×32 |
| `gfx/lens_streak.pcx` | Raya horizontal | 64×16 |

Se cargan en `R_LoadFlareTextures()` como `r_lens_textures[0..2]`.

Si no existen, se generan con ImageMagick:

```bash
convert -size 32x32 xc:none -fill white -draw "circle 16,16 16,1" \
        -channel A -negate +channel "lens_ring.pcx"
convert -size 32x32 radial-gradient:"white-none" "lens_spot.pcx"
convert -size 64x16 xc:none -fill white -draw "rectangle 0,6 64,10" \
        -channel A -evaluate set 40% +channel "lens_streak.pcx"
```

### 6.2. Algoritmo por Frame

En función compartida `R_DrawLensFlare2D(flare_t *flare)`:

1. **Proyectar** `flare->origin` a coordenadas de pantalla `(sx, sy)` usando
   las matrices de transformación del renderer
2. **Calcular vector** `(dx, dy) = (screen_cx - sx, screen_cy - sy)` donde
   `screen_cx, screen_cy` es el centro de la pantalla
3. **Distancia** `d = sqrt(dx² + dy²)` en píxeles
4. **Factor de borde**: `edge = 1.0 - clamp(d / max(diag_width/2, diag_height/2), 0, 1)`
   → controla desvanecimiento cerca del borde de pantalla
5. **Si `edge <= 0`**: descartar el flare (está fuera de pantalla o muy al borde)
6. **Normalizar** `(nx, ny) = (dx/d, dy/d)`
7. **Dibujar elementos** con blending aditivo:

```
// 1 — Spot en el centro (sobre la luz)
alpha = 1.0 * edge
draw_texture_2D(lens_spot, sx, sy, size*0.3, size*0.3, color*alpha)

// 2 — Anillo a 0.6× de distancia hacia el centro
dist2 = d * 0.6
ax = screen_cx - nx * dist2
ay = screen_cy - ny * dist2
alpha = 0.5 * edge
draw_texture_2D(lens_ring, ax, ay, size*0.2, size*0.2, color*alpha)

// 3 — Raya a 0.3× de distancia (perpendicular al eje)
dist3 = d * 0.3
bx = screen_cx - nx * dist3
by = screen_cy - ny * dist3
alpha = 0.3 * edge
angulo = atan2(ny, nx)  // rotar la raya para que apunte hacia afuera
draw_texture_2D_rotated(lens_streak, bx, by, size*0.15, size*0.05, angulo, color*alpha)
```

### 6.3. Integración en Pipeline

Se llama **inmediatamente después** de `R_RenderFlares()` / `R_RenderSoftwareFlares()`
en cada renderer:

```
R_DrawWorld()
R_RenderFlares()              ← billboards 3D (secciones 3-4)
R_RenderLensFlares2D()        ← elementos 2D (NUEVO)
R_DrawEntitiesOnList(false)
```

### 6.4. CVARs adicionales

En `r_cvar.c`:

```c
cvar_t *r_lensflare_elements;  // 0/1 — toggle elementos 2D
```

Registro:

```c
r_lensflare_elements = ri.Cvar_Get("r_lensflare_elements", "1", CVAR_ARCHIVE);
```

### 6.5. Implementación por Renderer

#### GL1 (`gl1_flare.c`)

Usar `glBegin(GL_QUADS)` con blending aditivo, coordenadas de pantalla via
`glMatrixMode(GL_PROJECTION)` en modo ortográfico. Alternativamente, usar la
función `R_DrawStretchPic()` existente si se quiere reutilizar el pipeline 2D.

La rotación de la raya se hace con `glRotatef()` o calculando los 4 vértices
rotados manualmente.

#### Software (`sw_flare.c`)

Usar la misma técnica de buffer 32-bit temporal que el billboard 3D, pero
operando directamente en coordenadas de pantalla (sin proyección). Cada
elemento se rasteriza como un quad 2D con blending aditivo sobre el framebuffer
8-bit.

La rotación de la raya se hace sampleando la textura rotada punto por punto
o pre-rotando los 4 vértices y rasterizando como un cuadrilátero arbitrario.

### 6.6. Diagrama Visual

```
Pantalla completa:

  ┌──────────────────────────────┐
  │                              │
  │     ╱                        │
  │    ╱  ← streak (rotada)      │
  │   ╱                          │
  │  ╱                           │
  │ ○  ← ring (0.6×)            │
  │ ●  ← spot/glow (origen)     │
  │                              │
  │        ← centro pantalla     │
  └──────────────────────────────┘

  Eje: [centro pantalla] ———●——○——╱—— [posición del flare]
```

### 6.1. `gl1_model.c:Mod_LoadFaces`

En el bucle principal de faces (alrededor de línea 285), después de construir
cada `out` surface y antes/después del lightmap:

```c
// Copiar value desde el texinfo del BSP
out->texinfo->value = LittleLong(texinfo->value); // asegurar endianness

// Detectar corona
R_AddFlareSurface(out);
```

### 6.2. `sw_model.c:Mod_LoadFaces`

Misma lógica, después de construir cada `out`:

```c
out->texinfo->value = LittleLong(texinfo->value);
R_AddFlareSurface(out);
```

---

## 7. BSP Loading — Integración en Mod_LoadFaces

### 7.1. `gl1_model.c:Mod_LoadFaces`

En el bucle principal de faces (alrededor de línea 285), después de construir
cada `out` surface y antes/después del lightmap:

```c
// Copiar value desde el texinfo del BSP
out->texinfo->value = LittleLong(texinfo->value); // asegurar endianness

// Detectar corona
R_AddFlareSurface(out);
```

### 7.2. `sw_model.c:Mod_LoadFaces`

Misma lógica, después de construir cada `out`:

```c
out->texinfo->value = LittleLong(texinfo->value);
R_AddFlareSurface(out);
```

---

## 8. Assets — Texturas de Flare

### 8.1. Lista de texturas

| Archivo | Uso | Origen |
|---------|-----|--------|
| `gfx/flare0.pcx` ... `gfx/flare7.pcx` | Billboard 3D (sección 3-4) | Extraer de q2p o generar |
| `gfx/lens_ring.pcx` | Elemento 2D: anillo | Generar |
| `gfx/lens_spot.pcx` | Elemento 2D: spot | Generar |
| `gfx/lens_streak.pcx` | Elemento 2D: raya | Generar |

### 8.2. Extraer de q2p

Las texturas `gfx/flare0.pcx` ... `gfx/flare7.pcx` están dentro del .pak de
q2p (o en su directorio `game/`). Extraerlas y copiarlas a:

```
makroncast/staging/<gamedir>/gfx/flare*.pcx
```

### 8.3. Generar texturas 2D de lens flare

Si no se consiguen texturas reales, se generan con ImageMagick:

```bash
# Anillo (aro transparente)
convert -size 32x32 xc:none -fill white \
        -draw "circle 16,16 16,1" \
        -channel A -negate +channel \
        "gfx/lens_ring.pcx"

# Spot (gradiente radial)
convert -size 32x32 radial-gradient:"white-none" \
        "gfx/lens_spot.pcx"

# Raya (streak horizontal)
convert -size 64x16 xc:none -fill white \
        -draw "rectangle 0,6 64,10" \
        -channel A -evaluate set 40% +channel \
        "gfx/lens_streak.pcx"
```

### 8.4. Incluir en pipeline de CDI

Añadir al script de sync (Python toolchain en `stuff/dreamcast/tools/python/`)
para que `gfx/flare*.pcx` y `gfx/lens_*.pcx` se copien al CDI.

```bash
for i in $(seq 0 7); do
    convert -size 64x64 radial-gradient:"white-none" \
            -channel A -evaluate set ${i}0% +channel \
            "flare${i}.pcx"
done
```

---

## 9. Bridge_GFX (Opcional, para Dreamcast PVR)

Si el software renderer resulta muy lento en Dreamcast, alternativa: renderizar
flares a través de `bridge_gfx` como billboards 3D con blending aditivo.

### 8.1. `src/backends/bridge_gfx.h`

Añadir (opcional):

```c
void Bridge_GFX_DrawBillboard(vec3_t origin, vec3_t color, float size,
                               struct image_s *texture);
```

### 8.2. Implementaciones

- **`gfx_gl_pc.c`**: Implementar con `glBegin`/`glEnd` o `glbuffer_t`
- **`gfx_pvr_dc.c`**: Implementar con PVR primitives via GLdc

Esta opción se evaluará después de la implementación software inicial.

---

## 10. Dependencias y Archivos Modificados

### Archivos NUEVOS

| Archivo | Propósito |
|---------|-----------|
| `src/client/refresh/r_flare.c` | Shared flare management |
| `src/client/refresh/gl1/gl1_flare.c` | GL1 flare rendering |
| `src/client/refresh/soft/sw_flare.c` | Software flare rendering |

### Archivos MODIFICADOS

| Archivo | Cambio |
|---------|--------|
| `src/client/vid/header/ref.h` | `flare_t`, campos en `refdef_t` |
| `src/client/refresh/r_shared.h` | `mtexinfo_t.value`, `SURF_LIGHT` |
| `src/client/refresh/r_cvar.c` | `r_lensflare`, `r_lensflare_intens` |
| `src/client/refresh/gl1/gl1_main.c` | Insertar `R_RenderFlares()` en pipeline |
| `src/client/refresh/gl1/gl1_model.c` | Llamar `R_AddFlareSurface()` en `Mod_LoadFaces`, copiar `value` |
| `src/client/refresh/gl1/header/local.h` | Declarar externs |
| `src/client/refresh/soft/sw_main.c` | Insertar `R_RenderSoftwareFlares()` en pipeline |
| `src/client/refresh/soft/sw_model.c` | Llamar `R_AddFlareSurface()` en `Mod_LoadFaces`, copiar `value` |
| `src/client/refresh/soft/header/local.h` | Declarar externs |
| `objs_common.mk` | Añadir `r_flare.o` a `REFRESH_MANAGER_OBJS_` |
| `objs_common.mk` | Añadir `gl1_flare.o` a `GL_OBJS_` |
| `objs_common.mk` | Añadir `sw_flare.o` a `SOFT_REFRESH_OBJS_` |

---

## 11. Orden de Implementación

| Paso | Archivos | Descripción |
|------|----------|-------------|
| P1 | `ref.h`, `r_shared.h` | Añadir `flare_t`, `mtexinfo_t.value`, `SURF_LIGHT` |
| P2 | `r_flare.c` (shared) | Implementar detección, almacenamiento, visibilidad |
| P3 | `r_cvar.c` | Añadir cvars |
| P4 | `gl1_model.c`, `sw_model.c` | Copiar `value`, llamar `R_AddFlareSurface` |
| P5 | `gl1_flare.c`, `gl1_main.c` | Render GL1 (billboard 3D + lens 2D) |
| P6 | `sw_flare.c`, `sw_main.c` | Render Software (billboard 3D + lens 2D) |
| P7 | `objs_common.mk` | Registrar nuevos .o |
| P8 | Assets | Extraer/crear texturas flare |
| P9 | Compilar y probar PC | `./mkdc pc` + `./mkdc runpc` |
| P10 | Compilar Dreamcast | `./mkdc dc` |
| P11 | Optimizar Dreamcast | Si necesario, migrar a PVR overlay |

---

## 12. Notas Técnicas Adicionales

### 11.1. Valor de `texinfo.value` en BSP

El campo `value` en `texinfo_t` del BSP (definido en `yquake2/src/common/header/files.h:397`)
es la intensidad de luz asignada por la toolchain de Q2 (qrad). Los mapas que
no tengan datos de luz directa (solo lightmaps tradicionales) tendrán `value = 0`
en todas las surfaces, y por lo tanto no generarán coronas.

Los mapas que SÍ tendrán coronas son aquellos compilados con herramientas que
setean esta propiedad (q2p-light, q2tools-rada, etc.). Mapas vanilla sin modificar
probablemente no mostrarán coronas.

### 11.2. Endianness

El campo `value` viene en little-endian en disco (como todo el BSP). Usar
`LittleLong()` al leerlo.

### 11.3. Count de flares visibles (debug)

Similar a `c_flares` en q2p. Se puede añadir a `r_speeds` en el futuro.

### 11.4. Texturas de flare en GL1

El GL1 renderer necesita `gfx/flare*.pcx` cargadas como `it_pic` (textura 2D
sin mipmaps). El sistema de imágenes de Makroncast ya soporta PCX via
`LoadPCX()` en `yquake2/src/client/refresh/files/pcx.c`.

### 11.5. Integración con sistema de paleta

El color extraído de la textura de la superficie debe convertirse de paleta
8-bit a RGB usando `pal_rgba[]` (definido en `r_shared.h`). Esto ya está
disponible en el shared layer.

### 11.6. Optimización de visibilidad

`R_IsFlareVisible` puede cachear resultados por frame (si múltiples flares
comparten línea de visión similar), o limitar el traversal a nodos cercanos.
Para una primera implementación, el traversal completo es aceptable para
`MAX_FLARES ≤ 1024`.

---

## 13. Diagrama de Flujo

```
RE_BeginRegistration("maps/foo.bsp")
  └─ Mod_ForName("maps/foo.bsp")
      └─ Mod_LoadBrushModelImplementation()
           ├─ Mod_LoadFaces()
           │    └─ para cada face:
           │         ├─ construir msurface_t
           │         ├─ copiar texinfo->value
           │         └─ R_AddFlareSurface(surf)   ← DETECCIÓN
           │              ├─ CHECK: flags & SURF_LIGHT?
           │              ├─ CHECK: value > 100?
           │              ├─ CHECK: no sky/trans/warp?
           │              ├─ calcular: centro, color, tamaño
           │              └─ r_flares[r_numflares++] = flare
           └─ ...

R_InitImages() / R_BeginRegistration()
  └─ R_LoadFlareTextures()
       ├─ R_FindImage("gfx/flare0.pcx")
       ├─ ...
       └─ R_FindImage("gfx/flare7.pcx")

RE_RenderFrame(refdef_t *fd)
  ├─ R_SetupGL() / R_SetupFrame()
  ├─ R_MarkLeaves()
  ├─ R_DrawWorld()
  ├─ R_RenderFlares()                               ← BILLBOARDS 3D
  │    └─ para cada flare en r_flares[0..r_numflares]:
  │         ├─ R_IsFlareVisible(vieworg, flare.origin)?
  │         └─ R_DrawFlare(&flare)
  │              ├─ billboard quad
  │              ├─ blending aditivo
  │              └─ textura flare
  ├─ R_RenderLensFlares2D()                         ← ELEMENTOS 2D
  │    └─ para cada flare visible:
  │         ├─ proyectar a screen (sx, sy)
  │         ├─ calcular eje centro→(sx,sy)
  │         ├─ desvanecer en bordes
  │         ├─ spot en origen
  │         ├─ ring a 0.6×
  │         └─ streak rotada a 0.3×
  ├─ R_DrawEntitiesOnList(false)
  └─ ...
```

---

## 14. Verificación

1. **PC (GL1)**: Compilar con `./mkdc pc` o `make pc.gl`. Ejecutar con
   `./mkdc runpc`. Verificar que las coronas aparecen en mapas con datos
   de luz. Probar `r_lensflare 0/1` y `r_lensflare_intens`.
2. **Dreamcast (Soft)**: Compilar con `./mkdc dc`. Ejecutar en emulador o
   hardware. Verificar rendimiento y corrección visual.
3. **Mapas de prueba**: Usar mapas de Q2 que tengan surfaces con SURF_LIGHT
   (mapas compilados con q2p-light o similar). Mapas vanilla probablemente
   no mostrarán coronas.
