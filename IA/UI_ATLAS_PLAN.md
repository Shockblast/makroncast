# Makroncast — Plan B: UI Atlas Pre-cocinado

## Visión General

Plan independiente del Plan A (VQ Pipeline). Aborda específicamente
las texturas de UI (`pics/`) que actualmente se cargan una por una
con resoluciones NPOT, causando padding ineficiente en Dreamcast.

La idea es empaquetar todas las texturas del menú y HUD en un atlas
de 512×512 pre-cocinado, con metadatos que indiquen la posición de
cada textura dentro del atlas.

> **Estado:** Pendiente — no implementado hasta completar Plan A.
> Este documento es la base de diseño para cuando se retome.

---

## 0. Problema

Actualmente las texturas UI se cargan individualmente:
- `m_banner_game.pcx` (275×32) → subida como 512×32 (46% desperdicio)
- `m_main_plaque.pcx` (38×166) → subida como 64×256 (75% desperdicio)
- 15 cursores (22×29) → cada uno como 32×32 (31% desperdicio)

En Dreamcast con `r_retexturing 1` cada una se convierte a `.pvr` VQ
individual. Con el atlas se agrupan en una sola textura 512×512 VQ,
reduciendo binds y desperdicio.

## 1. Candidatos

Solo texturas que cumplen:
- Tipo `it_pic` (UI, menú, HUD)
- No son `conchars` (128×128, carga siempre-necesaria, mejor fuera)
- No usan `GL_REPEAT` (backtile 64×64 se tilea con UVs manuales, OK)
- No son full-screen (conback, quit, help → mejor fuera)

Candidatas concretas del `mkdc.menu`:

| Grupo | Archivos | Dimensiones |
|-------|----------|-------------|
| Botones menú | `m_main_game[_sel]`, `m_main_multiplayer[_sel]`, etc. | ~99-215×32 |
| Banners | `m_banner_*` (11 archivos) | 275×32 |
| Placa + logo | `m_main_plaque`, `m_main_logo` | 38×166, 36×42 |
| Cursores | `m_cursor0`-`m_cursor14` | 22×29 c/u |
| Prompts | `loading`, `pause`, `areyousure`, `yn` | ~65-182×25 |
| backtile | `backtile` | 64×64 |

Total: ~44 texturas, ~190,000 px fuente → cabe en 512×512 (262,144 px)
con ~72% de densidad.

## 2. Pipeline offline

```
PCX individuales (pics/*.pcx)
  │
  ├── 1. Python: leer todos los PCX (w, h, pixeles 8-bit, paleta global)
  │
  ├── 2. Python: convertir todos a ARGB1555 (con transparencia)
  │
  ├── 3. Python: bin-packing MaxRects en 512×512 con bordes 2px
  │    Genera: atlas.png + ui_atlas.def
  │
  ├── 4. pvrtex: atlas.png → pics/ui_atlas.pvr (VQ ARGB1555, sin mip)
  │    pvrtex -i atlas.png -o pics/ui_atlas.pvr \
  │           -f argb1555 -c 256
  │
  └── 5. Python: escribir ui_atlas.def con coordenadas
```

### 2.1 El archivo .def

Formato de texto plano, una entrada por línea:

```
# Makroncast UI Atlas v1
atlas ui_atlas.pvr 512 512
m_main_game 2 2 99 32
m_main_game_sel 2 36 99 32
m_main_logo 2 136 36 42
m_main_plaque 2 180 38 166
m_banner_game 42 2 275 32
m_cursor0 320 2 22 29
...
```

## 3. Carga en runtime

### 3.1 Cvar

```c
cvar_t *ui_atlas_enable;
// "r_ui_atlas", "0", CVAR_ARCHIVE | CVAR_LATCH
```

### 3.2 Init en Draw_InitLocal()

```c
// gl1_draw.c, al inicio de Draw_InitLocal():
if (ui_atlas_enable->value) {
    R_InitAtlas("pics/ui_atlas.def");
}
```

### 3.3 Estructura del atlas

```c
typedef struct {
    char name[MAX_QPATH];   // "pics/m_main_game.pcx"
    int x, y, w, h;         // posición en el atlas (con borde)
} atlas_entry_t;

typedef struct {
    int texnum;             // GL texture del atlas (.pvr VQ)
    int atlas_w, atlas_h;   // 512, 512
    atlas_entry_t entries[MAX_ATLAS_ENTRIES];
    int num_entries;
} ui_atlas_t;
```

### 3.4 Búsqueda en R_FindImage()

```c
image_t *R_FindImage(const char *name, imagetype_t type)
{
    // 1. Búsqueda normal en r_images[] (existente)

    // 2. Si no encontrado y es it_pic y atlas activo:
    if (type == it_pic && ui_atlas_enable->value) {
        image_t *atlas_img = R_FindImageAtlas(name);
        if (atlas_img) return atlas_img;
    }

    // 3. Carga normal (R_LoadPicBridge)
}
```

### 3.5 Creación de image_t desde atlas

```c
image_t *R_FindImageAtlas(const char *name)
{
    for (int i = 0; i < ui_atlas.num_entries; i++) {
        if (!strcmp(name, ui_atlas.entries[i].name)) {
            image_t *img = R_FindFreeImage();
            Q_strlcpy(img->name, name, sizeof(img->name));
            img->texnum = ui_atlas.texnum;
            img->width = ui_atlas.entries[i].w;
            img->height = ui_atlas.entries[i].h;
            img->type = it_pic;
            img->scrap = false;
            // UVs con 1px de retracción para evitar bleed bilinear
            int x = ui_atlas.entries[i].x + 1;
            int y = ui_atlas.entries[i].y + 1;
            int w = ui_atlas.entries[i].w - 2;
            int h = ui_atlas.entries[i].h - 2;
            img->sl = (float)x / ui_atlas.atlas_w;
            img->sh = (float)(x + w) / ui_atlas.atlas_w;
            img->tl = (float)y / ui_atlas.atlas_h;
            img->th = (float)(y + h) / ui_atlas.atlas_h;
            img->registration_sequence = registration_sequence;
            return img;
        }
    }
    return NULL;
}
```

## 4. Consideraciones técnicas

### 4.1 Filtro bilinear y bleed

El atlas se sube con gap de 2px entre texturas. El gap se rellena con
el color del borde más cercano (extendido). El runtime usa UVs
retraídos 1px del gap real, eliminando el sangrado.

### 4.2 Texturas con GL_REPEAT

backtile (64×64) se dibuja con `RDraw_TileClear()` que usa UVs
explícitos (`x/64.0`), no `GL_REPEAT`. Puede ir al atlas ajustando
los UVs. Si alguna textura usa `glTexParameteri(GL_REPEAT)` no puede
ir al atlas.

### 4.3 Coordinación con scrap (gl1_scrap.c)

El scrap atlas actual (256×256) maneja texturas < 64×64. Con el atlas
de 512×512, esas texturas van al atlas nuevo. El scrap quedaría para
`r_retexturing 0` (sin atlas). Sin conflictos — el scrap solo se usa
si la textura no se encontró en el atlas.

### 4.4 conchars

`conchars` (128×128) se deja fuera del atlas. Se carga siempre en
`Draw_InitLocal()` y se dibuja por caracter individual. No se
beneficia del atlas y complica el lookup.

## 5. Script offline

### 5.1 pcx2atlas.py — bin-packing

```python
# tools/lib/pcx2atlas.py
#
# Dependencias: PIL (Pillow)
# Algoritmo: MaxRects (bin-packing)
#
# Input: directorio con .pcx (filtrados por lista de candidatos)
# Output: atlas.png + atlas.def
#
# El script:
#   1. Lee los PCX, extrae dimensiones
#   2. Ejecuta MaxRects con gap 2px
#   3. Genera atlas.png (empaquetado)
#   4. Escribe atlas.def (coordenadas con gap)
#   5. Si no cabe todo, reporta error

def build_atlas(pcx_files, output_png, output_def, atlas_size=512):
    # bin-packing MaxRects
    # border = 2px
    # escribir output_png (PIL)
    # escribir output_def (texto)
```

### 5.2 Integración en process.py

```python
# Step opcional (solo si TEX_UI_ATLAS=yes):
if tex_ui_atlas:
    pcx2atlas.build_atlas(pics_dir, atlas_path, def_path)
    png2pvr.convert(atlas_path, fmt=argb1555, cb=256)
```

## 6. Configuración

```makefile
# En config.mk (opcional, default no):
TEX_UI_ATLAS := no
```

## 7. Archivos nuevos (cuando se implemente)

| Archivo | Propósito |
|---------|-----------|
| `src/client/refresh/gl1/gl1_atlas.c` | Runtime: parse .def, load .pvr, index image_t |
| `tools/lib/pcx2atlas.py` | Offline: bin-packing, generar atlas.png + .def |

## 8. Archivos a modificar (cuando se implemente)

| Archivo | Cambio |
|---------|--------|
| `src/client/refresh/r_image.c` | Interceptor en R_FindImage() para it_pic |
| `src/client/refresh/r_shared.h` | Declarar funciones del atlas |
| `src/client/refresh/gl1/gl1_draw.c` | Init del atlas en Draw_InitLocal() |
| `src/client/refresh/gl1/gl1_cvar.c` | Registrar `r_ui_atlas` |
| `stuff/dreamcast/tools/python/scripts/process.py` | Step opcional pcx2atlas |
| `objs_dreamcast.mk` | Agregar `gl1_atlas.o` |

## 9. Sin cambios (intencionalmente)

- `src/client/menu/ui_main.c` — sigue llamando `re.DrawPicScaled()` por nombre
- `src/client/refresh/gl1/gl1_draw.c: RDraw_PicScaled` — image_t tiene UVs del atlas
- `src/client/refresh/gl1/gl1_buffer.c` — batching funciona igual
- `src/client/refresh/gl1/gl1_scrap.c` — sigue para texturas < 64×64 (si atlas off)
