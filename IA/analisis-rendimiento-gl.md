# Análisis de Rendimiento: Renderer GL1 (Código Compartido PC / Dreamcast)

## Alcance

Este documento cubre el código **compartido** del renderer OpenGL 1.x de Quake 2
(`yquake2/src/client/refresh/gl1/`). Son los mismos archivos fuente que se
compilan tanto para PC como para Dreamcast.

Para issues específicos de cada plataforma, ver:
- [`analisis-rendimiento-gl-dc.md`](analisis-rendimiento-gl-dc.md) — GLdc / PVR
- [`analisis-rendimiento-gl-pc.md`](analisis-rendimiento-gl-pc.md) — Desktop OpenGL

---

## 1. Vertex Buffer System — `gl1_buffer.c`

### 1.1 `R_ApplyGLBuffer()` / `R_UpdateGLBuffer()` (lines 50-308)

| Campo | Detalle |
|-------|---------|
| **Propósito** | Buffer de vértices para batching de draw calls |
| **Mecanismo** | Acumula vértices, flushes cuando cambia estado (textura, alpha, flags) |
| **Estructura** | `glbuffer_t` (local.h:144-161): `vtx[16384*3]` + `tex[2][16384*2]` + `clr[16384*4]` + `idx[65536]` |
| **Tamaño** | ~640KB en RAM (igual en PC y DC) |

**Problemas compartidos**:
- `MAX_VERTICES = 16384` es excesivo para Quake 2. En PC moderno con VBO no duele,
  pero en sistemas con RAM limitada o sin VBO (GLdc) es un desperdicio.
- `R_UpdateGLBuffer()` compara type, texture[0], texture[1], flags, alpha →
  cualquier cambio dispara `R_ApplyGLBuffer()`. En world rendering con texturas
  alternadas, hay 50-200+ flushes por frame.
- Cada flush genera índices via `R_SetBufferIndices()` — overhead CPU en ambos.

**Optimizaciones compartidas**:
- Reducir `MAX_VERTICES` de 16384 a 4096 (ahorra 480KB RAM, sin impacto en Q2).
- Pre-computar index buffers para sizes comunes (3-vertex fan, 4-vertex strip).

---

## 2. Texture Binding — `gl1_image.c`

### 2.1 `R_Bind()` (lines 319-346)

| Campo | Detalle |
|-------|---------|
| **Costo** | 2 llamadas a `fflush(stdout)` + `fflush(stderr)` por bind |
| **Frecuencia** | 200-1000+ binds por frame (ambas plataformas) |

**Problema**: `fflush()` es una syscall bloqueante de I/O. En PC es menos
grave (syscalls más rápidas) pero sigue siendo overhead innecesario.
Son debug leftovers del desarrollo original de Quake 2.

**Solución**: Eliminar los `fflush()` — no aportan nada en release.

### 2.2 `R_SelectTexture()` / `R_EnableMultitexture()` (lines 294-398)

Multiplexación entre single-texture y multitexture. En PC, `GL_ARB_multitexture`
es ubicuo; en DC, depende de GLdc. El flag `gl_config.multitexture` controla
el path usado en `R_DrawTextureChains()`.

---

## 3. Lightmap System — `gl1_light.c` y `gl1_lightmap.c`

### 3.1 `R_BuildLightMap()` — `gl1_light.c:226-482`

| Campo | Detalle |
|-------|---------|
| **Costo** | Bucles anidados `smax × tmax` (25-289 texels) + 3 canales + gamma lookup |
| **Frecuencia** | Por superficie con luz dinámica (10s-100s/frame) |

**Problema compartido**: 
- Bucles CPU-side de lightmap accumulation + 3-channel multiply.
- `pal_gammatable[]` lookup per texel (cache-unfriendly).
- `R_AddDynamicLights()` añade loop extra por luz dinámica.

### 3.2 `LM_UploadBlock()` — `gl1_lightmap.c:80-141`

Subida de lightmaps a textura GPU vía `glTexSubImage2D`.
En PC con VRAM abundante es menos crítico; en DC es bottleneck de ancho de banda.

### 3.3 Lightmap Blend Pass — `gl1_surf.c:215-382`

`R_BlendLightmaps()`: segundo pass de geometría para aplicar lightmaps sobre
texturas usando blending `GL_ZERO, GL_SRC_COLOR`.

| Aspecto | PC | DC |
|---------|----|----|
| **Costo** | Overhead de draw calls + blending | **Mata TBDR** — framebuffer readback |
| **Prioridad** | Media (más draw calls) | **Crítica** (framebuffer readback) |
| **Solución** | Multitexture o shaders | Multitexture (pero ver gl-dc.md) |

---

## 4. Model Drawing — `gl1_mesh.c`

### 4.1 `R_DrawAliasFrameLerp()` (lines 94-241)

| Campo | Detalle |
|-------|---------|
| **Costo** | Per-vertex: lerp (9 FMUL + 6 FADD) + light dot + gamma + color clamping |
| **Frecuencia** | 6000-30000 vértices/frame (30 entidades × 200-1000 verts) |

**Problema compartido**: CPU-side vertex processing idéntico en ambas
plataformas. `pal_gammatable[]` lookups + `GLBUFFER_COLOR` macro.

**Optimización**: Pre-calcular colores iluminados en LUT 8→8bit (como la
propuesta de `R_ApplyLight()` en soft renderer).

### 4.2 `R_DrawAliasModel()` (lines 467-755)

Entry point: `RE_LightPoint()` (BSP walk) + skin selection + shadow drawing.
`RE_LightPoint()` es BSP walk recursivo con DotProducts por nodo — compartido.

### 4.3 NPOT UV Matrix Hack (lines 672-714)

Cuando `gl_config.allow_npot` es false (o la textura no es POT), el renderer
escala UVs via `glMatrixMode(GL_TEXTURE)` + `glScalef()`.

| Aspecto | PC | DC |
|---------|----|----|
| **Costo** | 3 matrix ops (drivers modernos lo absorben) | matrix ops software en GLdc |
| **Prioridad** | Baja | Alta |

En ambos casos, pre-escalar UVs en datos de vértices al cargar texturas
elimina el hack.

---

## 5. World Rendering — `gl1_surf.c`

### 5.1 `R_RecursiveWorldNode()` (lines 1054-1182)

BSP traversal + frustum culling + texture chain building. Compartido.
`R_CullBox()` por nodo + `BoxOnPlaneSide()` — ver `analisis-rendimiento-motor.md`.

### 5.2 `R_DrawTextureChains()` (lines 803-886)

Itera texturas y dibuja cadenas de superficies. En el path single-texture,
cada textura → bind → draw surfaces → apply buffer → flush. Este flushing
es el que genera los 50-200+ flushes de buffer mencionados en sección 1.

---

## 6. 2D Drawing — `gl1_draw.c`

`RDraw_StretchPic`, `RDraw_PicScaled`, `RDraw_Fill`, `RDraw_StretchRaw`, etc.

Usan `glBegin(GL_QUADS)` / `glEnd()` (immediate mode) — bypass del vertex buffer.
En PC con GL drivers modernos, immediate mode puede ser lento (emulado).
En DC, es el path natural de GLdc.

`scrap_dirty` check + `Scrap_Upload()` por draw — sube texturas small a VRAM.

---

## 7. Matrix Setup — `gl1_main.c`

### 7.1 `R_RotateForEntity()` (lines 78-86)

`glTranslatef` + 3× `glRotatef` por entidad.

| Aspecto | PC | DC |
|---------|----|----|
| **Costo** | Matrix ops en GPU driver | Cada glRotatef = sin/cos + software multiply |
| **Prioridad** | Baja (drivers modernos) | Alta |

En PC con OpenGL moderno, la matrix stack es manejada por el driver (GPU).
Sigue siendo overhead CPU pero despreciable comparado con otros costos.

### 7.2 `R_DrawParticles2()` (lines 370-493)

Allocs heap por frame + per-particle: VectorScale + VectorMA + gamma lookup.
Compartido. Heap alloc/free por frame es evitable en ambas plataformas
usando pool persistente.

---

## 8. Drawing Utilities

### 8.1 `R_DrawBeam()` — `gl1_main.c:1632-1763`

`RotatePointAroundVector()` (sin/cos) + `PerpendicularVector()` por segmento.
Caro en SH-4 sin FSCA; en PC es barato.

### 8.2 `R_DrawSpriteModel()` — `gl1_main.c:88-197`

Per-sprite: texture bind + UV matrix setup (NPOT) + 4 VectorMA.
UV matrix setup compartido (ver sección 4.3).

### 8.3 `R_SetupGL()` / `R_Clear()` — `gl1_main.c:754-861`

Viewport + projection + modelview setup una vez por frame.
`R_Clear()` con `glClear(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT)`.

**Nota DC**: `glClear(GL_DEPTH_BUFFER_BIT)` es **no-op** en GLdc (solo limpia
color). Ver gl-dc.md para implicancias.

---

## 9. Ranking Compartido (aplica a PC y DC)

| # | Función | Archivo | Ganancia | Esfuerzo |
|---|---------|---------|----------|----------|
| 1 | **Eliminar `fflush()` en R_Bind** | `gl1_image.c:319-346` | ~1-5% FPS (PC), ~5-10% (DC) | Bajo |
| 2 | **Pre-calcular LUT lighting para alias** | `gl1_mesh.c:94-241` | ~2-5% FPS | Medio |
| 3 | **Pool persistente para partículas** | `gl1_main.c:370-493` | ~1-2% FPS | Bajo |
| 4 | **Reducir `MAX_VERTICES`** | `gl1_buffer.c` | ~0% FPS, ahorra 480KB RAM | Bajo |
| 5 | **Pre-escalar UVs NPOT** | `gl1_mesh.c:672-714` | ~1-2% FPS | Medio |
| 6 | **R_BuildLightMap con LUT gamma** | `gl1_light.c:226-482` | ~1-3% FPS | Medio |

---

## Documentos Relacionados

- [`analisis-rendimiento-gl-dc.md`](analisis-rendimiento-gl-dc.md) — GLdc / PVR Dreamcast
- [`analisis-rendimiento-pc.md`](analisis-rendimiento-pc.md) — Optimización PC
- [`analisis-rendimiento-motor.md`](analisis-rendimiento-motor.md) — Core engine compartido
- [`analisis-rendimiento-soft.md`](analisis-rendimiento-soft.md) — Software renderer

---

*Documento generado el 2026-07-18*
