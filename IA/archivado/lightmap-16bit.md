# Lightmap 16-bit: ARGB1555 / RGB5_A1

## Resumen

Reducir lightmaps de RGBA8888 (4 bytes/pixel) a ARGB1555 (2 bytes/pixel) para ahorrar
50% en VRAM y RAM de sistema. Controlado por cvar `r_lightmap_format`.

---

## Estado Actual

| Constante | Archivo | Línea | Valor |
|---|---|---|---|
| `LIGHTMAP_BYTES` | `gl1/header/local.h` | 91 | `4` |
| `GL_LIGHTMAP_FORMAT` | `gl1/header/local.h` | 93 | `GL_RGBA` |

Cada atlas: `128 × 128 × 4 = 65.536 bytes`.
Máximo 128 atlases: **8 MB RAM** + hasta **24 MB VRAM** (con 3 lightmapcopies).

---

## Investigación

### 1. Uso del canal Alpha en lightmaps

`R_BuildLightMap()` (`gl1/gl1_light.c:434-476`) almacena en alpha el componente RGB
más brillante:

```c
/* alpha is ONLY used for the mono lightmap case. */
a = max;
```

Con ARGB1555 el alpha es 1 bit. Esto no afecta visualmente porque:
- **Multitexture path**: `GL_MODULATE` opera sobre RGB × RGB (TMU1). El alpha
  del lightmap no contribuye al resultado final.
- **Classic path**: segunda pasada con `GL_MODULATE`. Igual, alpha no participa.

### 2. GLdc (Dreamcast) - Restricciones de formato

Fuente: `reference/GLdc/include/GL/gl.h:623-649`

`glTexImage2D` en GLdc **solo acepta `GL_RGB` o `GL_RGBA`** como `internalFormat`.
`GL_RGB5_A1` NO es válido como internal format.

Sin embargo, GLdc acepta `GL_UNSIGNED_SHORT_1_5_5_5` como `type` cuando el
`internalFormat` es `GL_RGBA`. El PVR almacena esto nativamente como ARGB1555
(2 bytes/pixel).

### 3. PC (Desktop GL) - Sin restricciones

`GL_RGB5_A1` como `internalFormat` con datos `GL_RGBA`/`GL_UNSIGNED_BYTE` funciona.
El driver convierte. Para datos pre-empaquetados, usar `GL_UNSIGNED_SHORT_1_5_5_5_REV`.

### 4. `glTexSubImage2D` en GLdc

GLdc hace conversión de formato completa en cada `glTexSubImage2D`. No hay
penalidad extra por usar 16-bit - la conversión ya ocurre hoy con RGBA8.

### 5. Referencia: palette.c

`src/backends/video/files/palette.c` ya implementa conversión ARGB1555 con
rounding correcto:

```c
/* Palette_BuildARGB1555 (palette.c:170-194) */
int r5 = (r * 31 + 127) / 255;
int g5 = (g * 31 + 127) / 255;
int b5 = (b * 31 + 127) / 255;
int a1 = (a > 128) ? 1 : 0;
pal_argb1555[i] = (uint16_t)((a1 << 15) | (r5 << 10) | (g5 << 5) | b5);
```

### 6. LUT pal_quant5 para eficiencia

Añadir `uint8_t pal_quant5[256]` a `palette.c`, precomputado en
`Palette_UpdateGamma()` usando la misma fórmula de `Palette_BuildARGB1555`.

El store loop de `R_BuildLightMap` pasa de:

```c
int r5 = (pal_gammatable[r] * 31 + 127) / 255;  // mul + div por píxel
```

a:

```c
int r5 = pal_quant5[pal_gammatable[r]];           // lookup directo
```

`pal_argb1555[]` no se puede reusar directamente (lightmaps no son paletizados),
pero `pal_quant5[]` es análogo y extensión natural de `palette.c`.

---

## Plan de Implementación

### Archivos a modificar

#### 1. `gl1/header/local.h` - Defines de plataforma + externs

```c
/* Eliminar LIGHTMAP_BYTES y GL_LIGHTMAP_FORMAT */

#define LIGHTMAP_BYTES_MAX 4     /* tamaño máximo para buffers stack */

#ifdef DC_GLDC
#define GL_LIGHTMAP_INTERNAL  GL_RGBA
#define GL_LIGHTMAP_FORMAT    GL_RGBA
#define GL_LIGHTMAP_DATA_TYPE GL_UNSIGNED_SHORT_1_5_5_5
#else
#define GL_LIGHTMAP_INTERNAL  GL_RGB5_A1
#define GL_LIGHTMAP_FORMAT    GL_RGBA
#define GL_LIGHTMAP_DATA_TYPE GL_UNSIGNED_SHORT_1_5_5_5_REV
#endif

extern int gl_lightmap_bytes;   /* 2 o 4, seteado en LM_BeginBuildingLightmaps */
```

#### 2. `r_shared.h` - Externs de palette + cvar

```c
extern uint8_t pal_quant5[256];       /* lookup 8-bit → 5-bit cuantizado */
extern cvar_t *r_lightmap_format;
```

#### 3. `src/backends/video/files/palette.c` - LUT pal_quant5

```c
/* Nuevo array público (junto a pal_rgb565, pal_argb1555, etc.) */
YQ2_ALIGNAS_SIZE(32) uint8_t pal_quant5[256];

/* En Palette_UpdateGamma(), después de Palette_BuildGammaTable: */
for (i = 0; i < 256; i++)
    pal_quant5[i] = (i * 31 + 127) / 255;
```

#### 4. `r_cvar.c` - Nuevo cvar `r_lightmap_format`

```c
cvar_t *r_lightmap_format;

/* en R_RegisterShared() junto a r_lightmap_downsample */
r_lightmap_format = ri.Cvar_Get("r_lightmap_format", "0", CVAR_ARCHIVE);
```

- `0` = RGBA8 (calidad, default PC)
- `1` = ARGB1555 (ahorro, default Dreamcast mediante config)

#### 5. `gl1/gl1_lightmap.c` - Variable global + buffer allocation

`gl_lightmap_bytes` definida aquí (o en gl1_main.c):

```c
int gl_lightmap_bytes = 4;   /* default segurero */
```

`LM_BeginBuildingLightmaps()` - leer cvar al inicio:

```c
void LM_BeginBuildingLightmaps(model_t *m)
{
    /* Leer formato de lightmap del cvar */
    gl_lightmap_bytes = ((int)r_lightmap_format->value) ? 2 : 4;
    
    /* ... resto del init existente ... */
}
```

`LM_AllocLightmapBuffer()` - usar variable en vez de static const:

```c
static void LM_AllocLightmapBuffer(int buffer, qboolean clean)
{
    const unsigned int lightmap_size =
        BLOCK_WIDTH * BLOCK_HEIGHT * gl_lightmap_bytes;   /* ← ya no es static */

    if (!gl_lms.lightmap_buffer[buffer])
        gl_lms.lightmap_buffer[buffer] = Mem_Alloc(lightmap_size);
    /* ... */
}
```

`LM_UploadBlock()` - cambiar `GL_UNSIGNED_BYTE` por `GL_LIGHTMAP_DATA_TYPE`:

| Línea actual | Cambio |
|---|---|
| 102: `GL_UNSIGNED_BYTE` | → `GL_LIGHTMAP_DATA_TYPE` |
| 107: `glTexImage2D(..., 0, GL_LIGHTMAP_FORMAT, ...` | → `0, GL_LIGHTMAP_INTERNAL, ...` |
| 109: `GL_LIGHTMAP_FORMAT, GL_UNSIGNED_BYTE` | → `GL_LIGHTMAP_FORMAT, GL_LIGHTMAP_DATA_TYPE` |
| 117: `LIGHTMAP_BYTES` | → `gl_lightmap_bytes` |

`LM_CreateSurfaceLightmap()` - `LIGHTMAP_BYTES` → `gl_lightmap_bytes`:

```c
/* línea 290 */
base += (surf->light_t * BLOCK_WIDTH + surf->light_s) * gl_lightmap_bytes;

/* línea 293 */
R_BuildLightMap(surf, base, BLOCK_WIDTH * gl_lightmap_bytes);
```

`LM_UploadLightmap()`:

```c
/* línea 348-349 */
glTexImage2D(GL_TEXTURE_2D, 0, GL_LIGHTMAP_INTERNAL, BLOCK_WIDTH, BLOCK_HEIGHT,
        0, GL_LIGHTMAP_FORMAT, GL_LIGHTMAP_DATA_TYPE, gl_lms.lightmap_buffer[index]);
```

#### 6. `gl1/gl1_light.c:R_BuildLightMap()` - Store loop con branching

Store loop actual (`gl1_light.c:404-481`):

```c
stride -= (smax << 2);        // stride = BLOCK_WIDTH*4 - smax*4
/* ... */
dest[0] = pal_gammatable[r];
dest[1] = pal_gammatable[g];
dest[2] = pal_gammatable[b];
dest[3] = a;
bl += 3;
dest += 4;
```

Store loop modificado:

```c
/* stride ajustado por bytes/pixel */
stride -= (smax << (gl_lightmap_bytes == 2 ? 1 : 2));

/* ... (cálculo de r,g,b,a, minlight, rescale sin cambios) ... */

/* output */
if (gl_lightmap_bytes == 2)
{
    unsigned short p =
        ((a > 0 ? 1 : 0) << 15) |
        (pal_quant5[pal_gammatable[r]] << 10) |
        (pal_quant5[pal_gammatable[g]] << 5)  |
        (pal_quant5[pal_gammatable[b]]);
    *(unsigned short *)dest = p;
    dest += 2;
}
else
{
    dest[0] = pal_gammatable[r];
    dest[1] = pal_gammatable[g];
    dest[2] = pal_gammatable[b];
    dest[3] = a;
    dest += 4;
}

bl += 3;  /* siempre avanza 3 floats en s_blocklights */
```

#### 7. `gl1/gl1_surf.c` - Todos los uploads con 16-bit

| Línea | Cambio |
|---|---|
| 439 | `unsigned temp[34*34]` → `unsigned char temp[34*34*4]` |
| 445 | `R_BuildLightMap(fa, (void*)temp, smax * 4)` → `smax * gl_lightmap_bytes` |
| 451 | `GL_UNSIGNED_BYTE` → `GL_LIGHTMAP_DATA_TYPE` |
| 725, 786 | `LIGHTMAP_BYTES` → `gl_lightmap_bytes` |
| 727 | `BLOCK_WIDTH * LIGHTMAP_BYTES` → `BLOCK_WIDTH * gl_lightmap_bytes` |
| 792 | `GL_UNSIGNED_BYTE` → `GL_LIGHTMAP_DATA_TYPE` |

El buffer `temp` se cambia de `unsigned[1156]` (4.6 KB, tipo fijo 32-bit) a
`unsigned char[4624]` (4.6 KB, agnóstico al formato) porque el stride depende
de `gl_lightmap_bytes` y el mismo buffer debe servir para ambos modos.

#### 8. `gl1/gl1_surf.c:R_RegenAllLightmaps()` - Upload parcial

```c
/* línea 788-792 */
R_Bind(gl_state.lightmap_textures + i + lmtex);

glTexSubImage2D(GL_TEXTURE_2D, 0, best.left, best.top,
    best.right - best.left, best.bottom - best.top,
    GL_LIGHTMAP_FORMAT, GL_LIGHTMAP_DATA_TYPE, base);
```

---

## Flujo de datos (después del cambio)

```
surf->samples (RGB888)
    → R_BuildLightMap() aplica gamma + escala + empaqueta
    → lightmap_buffer (ARGB1555 o RGBA8 según gl_lightmap_bytes)
    → glTexImage2D / glTexSubImage2D con GL_LIGHTMAP_INTERNAL + GL_LIGHTMAP_DATA_TYPE
    → GPU (PVR: ARGB1555 nativo / PC: RGB5_A1)
```

---

## Impacto en memoria

| Recurso | RGBA8 | ARGB1555 | Ahorro |
|---|---|---|---|
| VRAM por atlas (128×128) | 64 KB | 32 KB | 50 % |
| VRAM total (128 atlases, 3 copies) | 24 MB | 12 MB | 12 MB |
| RAM sistema (128 buffers atlas) | 8 MB | 4 MB | 4 MB |
| Temp buffer dynamic light | 4.6 KB | 4.6 KB (sin cambio) | 0 % |

---

## Riesgos y mitigaciones

| Riesgo | Mitigación |
|---|---|
| Calidad 5-bit/canal en PC | Default `0` (RGBA8) en PC, solo usar 16-bit si se activa manualmente |
| Alpha 1-bit pierde info mono-lightmap | Solo afecta al caso `r_lightmap=1`; RGB sigue funcionando |
| `glTexSubImage2D` en GLdc no acepta `GL_UNSIGNED_SHORT_1_5_5_5` | Verificado: GLdc acepta ese type con `GL_RGBA` internal |
| `LIGHTMAP_BYTES` como macro con cvar | Reemplazado por variable global `gl_lightmap_bytes` seteada en runtime |
| Sincronización con lightmap copies | El mismo data type aplica a todas las copies |
| `GL_UNPACK_ROW_LENGTH` con pixel format distinto | Especifica pixels, no bytes → no requiere cambio |

---

## Checklist de verificación pre-implementación

- [ ] `gl_lightmap_bytes` seteado en `LM_BeginBuildingLightmaps()` antes de cualquier alloc
- [ ] `LM_AllocLightmapBuffer()` usa `gl_lightmap_bytes` (no static const)
- [ ] `R_BuildLightMap()`: stride ajustado según bytes/pixel
- [ ] `R_BuildLightMap()`: output branch 16/32-bit con `pal_quant5`
- [ ] `glTexImage2D` usa `GL_LIGHTMAP_INTERNAL` como internal format
- [ ] `glTexImage2D`/`glTexSubImage2D` usa `GL_LIGHTMAP_DATA_TYPE`
- [ ] `Bridge_VRAM_AccountLightmap()` recibe bytes correctos
- [ ] `pal_quant5[256]` se computa en `Palette_UpdateGamma()`

## Pasos de implementación (orden)

1. Añadir `pal_quant5[256]` a `palette.c` + precomputar en `Palette_UpdateGamma()`
2. Declarar externs en `r_shared.h` (`pal_quant5`, `r_lightmap_format`)
3. Añadir `r_lightmap_format` cvar en `r_cvar.c` (`R_RegisterShared()`)
4. Definir `gl_lightmap_bytes` global en `gl1_lightmap.c`
5. Definir constantes de plataforma en `gl1/header/local.h` + extern `gl_lightmap_bytes`
6. Modificar `LM_BeginBuildingLightmaps()` para leer cvar y setear `gl_lightmap_bytes`
7. Modificar `LM_AllocLightmapBuffer()` para usar variable runtime
8. Modificar `R_BuildLightMap()` - branching en store loop
9. Modificar upload calls en `gl1_lightmap.c` (3 lugares)
10. Modificar temp buffer + uploads en `gl1_surf.c` (6 lugares)
11. Compilar PC con ambos valores del cvar, verificar sin warnings
12. Compilar Dreamcast, verificar link
13. Probar en PC (comparar visualmente 0 vs 1)
14. Probar en Dreamcast (emulador + hardware)
