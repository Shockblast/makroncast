# Makroncast — Plan A: Optimización de Texturas (VQ Pipeline)

## Visión General

Sistema de carga de texturas para Dreamcast que pre-cocina texturas
offline en formato nativo PVR (VQ comprimido) y las carga directamente
en VRAM sin conversión software en runtime, manteniendo el sistema
antiguo como fallback.

El pipeline de assets se rediseña para que `assets_*/` contenga todos
los formatos simultáneamente (original + convertidos), y `sync` filtre
por plataforma usando mapas de extensión. Esto evita borrar originales
y permite cambiar entre DC/PC con un flag.

---

## Fase 0: Inventario

### 0.1 Texturas del juego

| Recurso | Cantidad | Formato original | DC output | Condición VQ |
|---------|----------|-----------------|-----------|-------------|
| WALs | 2,118 en pak0 | WAL 8-bit paletted | `.pvr` VQ rgb565 | Solo si POT |
| NPOT WALs | 33/2,118 (1.5%) | WAL (varias res.) | `.dt` stride | No VQ |
| Model skins | ~100 | PCX 8-bit | `.pvr` VQ rgb565 | Solo si POT |
| SKYs | ~10-20 | TGA | `.pvr` VQ rgb565 | Siempre (son POT) |

### 0.2 Herramientas

| Dependencia | Para qué |
|-------------|----------|
| **Python 3 + Pillow** | Lectura WAL/PCX/TGA, paletas, manipulación de imágenes |
| **pvrtex** (KOS utils) | Conversión PNG → `.pvr` VQ, `.dt` stride, `.dds` DXT |
| **stb_image.h** (yquake2) | Carga de PNG/TGA en runtime para PC |

---

## Fase 1: Pipeline de Conversión Offline

### 1.1 Principios

1. **No se borra nada en `assets_*/`** — todos los formatos coexisten
2. **El cook genera formatos, no los reemplaza**
3. **El sync filtra por plataforma** usando mapas de extensión

### 1.2 Pipeline por tipo

```
WAL (assets_debug/textures/e1u1/bar.wal)
  │
  ├── POT? (2,085 de 2,118)
  │     ├── pvrtex → textures/e1u1/bar.pvr  (VQ rgb565 + mip)
  │     └── pvrtex → textures/e1u1/bar.dds  (DXT1, si --pc-fmt dxt1/dxt5)
  │
  └── NPOT? (33)
        └── pvrtex → textures/e1u1/bar.dt   (stride, sin compresión)
              (el .wal original sigue ahí, NO se toca)
```

El nombre base se deriva del archivo original sin extensión.
`.wal.pvr` causaba confusión, se simplifica a `.pvr`:

```
assets_debug/textures/e1u1/
  bar.wal    ← original (intacto, siempre presente)
  bar.png    ← PNG intermedio (conservado para PC)
  bar.pvr    ← VQ para DC (solo si POT)
  bar.dt     ← stride para DC (solo si NPOT)
  bar.dds    ← DXT1 para PC (solo si --pc-fmt dxt1/dxt5)
```

### 1.3 Dithering

Desactivado (`-d 0.0`). Texturas vanilla Quake 2 son 8-bit paleteadas,
sin degradados 24-bit. Se activa por tipo si se agregan PNGs de
reemplazo con gradientes.

---

## Fase 2: Configuración (config.mk)

```makefile
# ==============================================================================
# TEXTURE CONVERSION (Dreamcast VQ pipeline)
# ==============================================================================
# Run 'make textures' after changing these.
#
# TEX_FMT:     rgb565 (opaque), argb1555 (1-bit alpha), argb4444 (4-bit alpha)
# TEX_VQ:      yes (VQ para DC), no (stride/plain 16-bit)
# TEX_CB:      1-256 (codebook size), small (auto-reduced)
# TEX_MIP:     yes (horneado en .pvr VQ / .dds DXT; PNG usa glGenerateMipmap)
# TEX_DITHER:  0.0 (default), 0.5, 1.0
# TEX_PC:      png (carga directa vía stb_image), dxt1, dxt5
# ==============================================================================

TEX_FMT      := rgb565
TEX_VQ       := yes
TEX_CB       := 256
TEX_MIP      := yes
TEX_DITHER   := 0.0
TEX_PC       := png
```

No hay overrides por tipo porque WALs, modelos y skies comparten la
misma configuración (rgb565, VQ, mipmaps). UI no se pre-cocina en
este plan (ver Plan B: UI Atlas).

---

## Fase 3: Scripts de Conversión

### 3.1 Scripts individuales por formato

| Script | Función |
|--------|---------|
| `lib/wal2png.py` | WAL → PNG (existente, sin cambios) |
| `lib/pcx2png.py` | PCX → PNG (existente, sin cambios) |
| `lib/tga2png.py` | TGA → PNG (existente, sin cambios) |
| `lib/png2pvr.py` | PNG → `.pvr` VQ (nuevo, POT únicamente) |
| `lib/png2dt.py` | PNG → `.dt` stride (existente, NPOT únicamente) |
| `lib/png2dds.py` | PNG → `.dds` DXT (nuevo, solo si `--pc-fmt dxt1/dxt5`) |

Cada script es independiente, orquestado por `process.py`.

### 3.2 Interfaz de cada script

```bash
python3 lib/png2pvr.py --src-dir <dir> --fmt rgb565 --cb 256 --mip --pvrtex <bin>
python3 lib/png2dds.py --src-dir <dir> --fmt dxt1 --mip --pvrtex <bin>
python3 lib/png2dt.py  --src-dir <dir> --pvrtex <bin>
```

### 3.3 Herramientas y scripts (tooling)

| Script | Propósito |
|--------|-----------|
| `tools/lib/png2pvr.py` | PNG → `.pvr` VQ via pvrtex |
| `tools/lib/png2dds.py` | PNG → `.dds` DXT via pvrtex |
| `tools/lib/palette_ref.py` | Fórmulas RGB565/ARGB1555 en Python (replicando palette.c) |

### 3.4 Espacio en disco

Los PNGs intermedios (~2,200 archivos × ~150 KB = ~330 MB) se quedan
en `assets_*/`. Si el espacio es crítico, se pueden eliminar con:

```bash
find assets_debug -name '*.png' -delete
```

El cook puede regenerarlos desde los `.wal` originales en cualquier
momento. Los formatos pre-cocinados (`.pvr`, `.dt`, `.dds`) no
dependen de los PNGs una vez generados.

### 3.5 process.py steps

```python
STEPS = {
    "textures": convert_assets,   # sin cleanup_intermediate
}

# convert_assets internamente:
# 1. wal2png.batch_convert(textures)     → .wal → .png
# 2. png2pvr.batch_convert(textures)     → .png → .pvr (si POT)
# 3. png2dt.batch_convert(textures)      → .png → .dt (si NPOT)
# 4. png2dds.batch_convert(textures)     → .png → .dds (si --pc-fmt)
# 5. pcx2png.batch_convert(models/...)   → .pcx → .png
# 6. png2pvr.batch_convert(models)       → .png → .pvr (si POT)
# 7. tga2png.batch_convert(env)          → .tga → .png
# 8. png2pvr.batch_convert(env)          → .png → .pvr
```

---

## Fase 4: mkdc sync — Comandos por Tipo

### 4.1 Interfaz

```bash
# Texturas
./mkdc sync-tex debug --dc           # .wal + .pvr + .dt para DC
./mkdc sync-tex debug --pc           # .wal + .png + .dds para PC
./mkdc sync-tex debug --pc --dds     # PC con DDS en vez de PNG

# Audio
./mkdc sync-snd debug --dc
./mkdc sync-snd debug --pc

# Configuraciones
./mkdc sync-cfg debug

# Benchmarks
./mkdc sync-bench debug

# Todo
./mkdc sync-all debug --dc
```

### 4.2 Mapa de extensiones

```python
FORMAT_FILTERS = {
    "dc": {
        "keep": {".wal", ".pcx", ".tga", ".pvr", ".dt", ".bsp",
                 ".cfg", ".menu", ".lst", ".wav", ".adpcm", ".cin", ".roq"},
        "remove": {".png", ".dds", ".py", ".sh", ".psd", ".xcf"},
    },
    "pc": {
        "keep": {".wal", ".pcx", ".tga", ".png", ".dds", ".bsp",
                 ".cfg", ".menu", ".lst"},
        "remove": {".pvr", ".dt", ".adpcm", ".roq", ".py", ".sh"},
    },
    "all": {
        "keep": None,
        "remove": {".py", ".sh", ".psd", ".xcf"},
    },
}
```

### 4.3 builder.py

```python
def sync_assets(source_dir, out_dir, platform="all"):
    filter = FORMAT_FILTERS.get(platform, FORMAT_FILTERS["all"])
    for root, dirs, files in os.walk(source_dir):
        for f in files:
            ext = os.path.splitext(f)[1].lower()
            if filter["keep"] and ext not in filter["keep"]: continue
            if ext in filter["remove"]: continue
            # copiar archivo
```

### 4.4 Comandos en mkdc

```bash
case "$CMD" in
    sync-tex)   task_sync_textures "$@" ;;
    sync-snd)   task_sync_audio "$@" ;;
    sync-cfg)   task_sync_configs "$@" ;;
    sync-bench) task_sync_benchmarks "$@" ;;
    sync-all)   task_sync_textures "$@" \
                && task_sync_audio "$@" \
                && task_sync_configs "$@" \
                && task_sync_benchmarks "$@" ;;

# sync-bench abarca:
#   - Mapas .bsp de benchmark
#   - Demos .dm2 para timedemo
#   - Configs específicas de benchmark
```

---

## Fase 5: Modificaciones al Engine

### 5.1 Archivos nuevos en el engine

| Archivo | Propósito |
|---------|-----------|
| `src/backends/video/files/pvr.c` | Loader .pvr: parsea header VQ, llama `glCompressedTexImage2DARB()` |
| `src/backends/video/files/dds.c` | Loader .dds: parsea header DXT1/DXT5, llama `glCompressedTexImage2D()` (PC) |

### 5.2 Archivos a modificar

| Archivo | Cambio |
|---------|--------|
| `src/backends/video/files/stb.c` | Agregar `LoadSTB()` + dispatch .png/.tga/.jpg (desde yquake2) |
| `src/backends/video/files/stb.c` | En `LoadWal()`: checkear `.pvr` primero (DC) o `.dds` (PC) según `r_retexturing` |
| `src/client/refresh/r_shared.h` | Declarar `R_LoadVQ()`, `LoadPVR()` |
| `src/backends/video/files/pvr.c` | `LoadPVR()`: lee header .pvr, llama `glCompressedTexImage2DARB()` |
| `stuff/dreamcast/tools/python/scripts/process.py` | Remover `cleanup_intermediate`, agregar steps `png2pvr`, `png2dds` |
| `stuff/dreamcast/tools/python/lib/png2dt.py` | Sin cambios (ya funciona para NPOT) |
| `stuff/dreamcast/tools/python/scripts/builder.py` | Agregar `--platform` con filtro de extensiones |
| `stuff/dreamcast/tools/tasks/task_dist.sh` | `task_sync_assets` recibe `$2` como plataforma |
| `objs_common.mk` | Agregar `pvr.o`, `dds.o` |
| `config.mk.example` | Agregar sección `TEX_*` |
| `mkdc` | Agregar comandos `sync-*`, flags `--dc`/`--pc` |

### 5.3 Sin cambios

- `src/client/menu/ui_main.c` — sin cambios
- `src/client/refresh/gl1/gl1_buffer.c` — batching funciona igual
- `src/client/refresh/gl1/gl1_scrap.c` — sigue para texturas < 64×64
- `src/client/refresh/gl1/gl1_draw.c` — sin cambios

### 5.4 Jerarquía de carga en runtime

`r_retexturing` (ya existente en `r_cvar.c`, default `1`) controla
la búsqueda de texturas alternativas:

**DC (`r_retexturing 1`):**
```
R_LoadImage("textures/e1u1/bar.wal")
  1. textures/e1u1/bar.pvr  ← VQ (POT, prioridad máxima)
  2. textures/e1u1/bar.dt   ← stride (NPOT)
  3. textures/e1u1/bar.wal  ← original (fallback)
```

**PC (`r_retexturing 1`):**
```
R_LoadImage("textures/e1u1/bar.wal")
  1. textures/e1u1/bar.dds  ← DXT simulado (prioridad máxima)
  2. textures/e1u1/bar.png  ← PNG vía stb_image
  3. textures/e1u1/bar.tga  ← TGA vía stb_image (compat yquake2)
  4. textures/e1u1/bar.pcx  ← PCX original (fallback)
  5. textures/e1u1/bar.wal  ← WAL original (fallback mapas)
```

**Ambas plataformas (`r_retexturing 0`):**
```
R_LoadImage("textures/e1u1/bar.wal")
  1. textures/e1u1/bar.png  ← PNG si existe
  2. textures/e1u1/bar.tga  ← TGA si existe
  3. textures/e1u1/bar.pcx  ← PCX original (fallback)
  4. textures/e1u1/bar.wal  ← original (fallback)
```

Los formatos pre-cocinados se generan en el mismo directorio que el
archivo original. El FS loader los encuentra sin modificar rutas.

---

## Fase 6: Consideraciones Técnicas

### 6.1 NPOT + VQ

Texturas NPOT **no se convierten a VQ**. Usan stride (`.dt`), mismo
camino que el pipeline actual de `png2dt.py`. Sin problemas de UVs.

### 6.2 Mipmaps

`pvrtex -m quality` genera mipmaps concatenados dentro del `.pvr`.
El PVR selecciona el nivel por distancia automáticamente.

Texturas NPOT (`.dt` stride) **no tienen mipmaps** — el hardware PowerVR
de Dreamcast no soporta mip chain en modo stride.

### 6.3 stb_image.h

Se referencia desde `yquake2/src/client/refresh/files/stb_image.h`.
`LoadSTB()` se agrega en `stb.c` exactamente como está en yquake2.

### 6.4 Formato .pvr

```
[GBIX — opcional]  char[4]="GBIX"  uint32 len=16
[PVRT — obligatorio]  char[4]="PVRT"  uint32 type  uint16 w, h
  type = (code<<8) | fmt
    code: 1=square, 2=square+mip, 3=VQ, 4=VQ+mip
    fmt:  0=ARGB1555, 1=RGB565, 2=ARGB4444
[Datos VQ]  uint16 codebook[256][4]  uint8 indices[]
```

Mapeo a GLdc:
- `(3<<8)|1` → `GL_COMPRESSED_RGB_565_VQ_TWID_KOS`
- `(4<<8)|1` → `GL_COMPRESSED_RGB_565_VQ_MIPMAP_TWID_KOS`

---

## Fase 7: Implementación (Orden Sugerido)

```
Fase 7.1: Runtime — Carga PNG/TGA en PC
  ├── stb_image.h ya existe en yquake2/src/client/refresh/files/
  ├── Restaurar LoadSTB() + dispatch png/tga/jpg en stb.c (desde yquake2)
  └── Test: cargar PNG directo en PC

Fase 7.2: Scripts offline
  ├── png2pvr.py + png2dds.py + palette_ref.py
  ├── Validar pvrtex: convertir 10 WALs → .pvr, cargar en
  │   Flycast, verificar visualmente que coinciden con los originales
  ├── Integrar en process.py (reemplazar steps)
  └── Test: convertir todos los WALs, verificar integridad

Fase 7.3: Runtime — Carga VQ (pvr.c)
  ├── Parser header .pvr
  ├── R_LoadVQ() → glCompressedTexImage2DARB()
  ├── Integrar en stb.c (checkear .pvr/.dt según r_retexturing)
  └── Test: cargar mapa con VQ en DC

Fase 7.4: Pipeline de assets (process.py + builder.py)
  ├── builder.py con --platform dc|pc|all
  ├── mkdc sync-tex / sync-snd / sync-cfg / sync-bench
  ├── mkdc sync-all
  └── Test: sync + CDI + emulador

Fase 7.5: PC Simulation (dds.c)
  ├── Loader .dds en PC
  ├── Dispatch en stb.c cuando PLATFORM_PC
  └── Test: comparar .dds vs .png en PC

Fase 7.6: Integración final
  ├── r_imagelist: tag VQ/DDS/PAL en el listado
  └── Pre-cocinar assets de release
```

---

## Apéndice A: CVars

| Cvar | Default | Flags | Propósito |
|------|---------|-------|-----------|
| `r_retexturing` | `1` | ARCHIVE | Busca .pvr/.dt (DC) o .dds/.png (PC). 0 = solo .wal original |

Las estadísticas de VRAM ya existen en el engine: `R_GetVRAMStats()`
en `gl1_misc.c` consulta `GL_USED_TEXTURE_MEMORY_KOS` de GLdc, y
`Bridge_VRAM_Account()` en `gl1_image.c` contabiliza cada textura
automáticamente — VQ incluidas. No se necesita un cvar nuevo.

## Apéndice B: Uso

```bash
# Pre-cocinar texturas
make textures

# Sincronizar assets para DC
./mkdc sync-tex debug --dc
./mkdc sync-snd debug --dc
./mkdc sync-cfg debug
./mkdc sync-all debug --dc

# Sincronizar para PC (debug)
./mkdc sync-tex debug --pc
./mkdc sync-tex debug --pc --dds   # con DDS comprimido
```

## Apéndice C: Referencias

- `yquake2/src/client/refresh/files/stb_image.h` — stb_image v2.30
- `yquake2/src/client/refresh/files/stb.c` — LoadSTB(), LoadHiColorImage()
- `utils/pvrtex/` en KOS — herramienta de conversión
- `src/backends/video/files/palette.c` — fórmulas RGB565/ARGB1555
- `GLdc/GL/texture.c` — glCompressedTexImage2DARB en GLdc
- `GLdc/samples/nehe06_vq/` — ejemplo carga VQ en GLdc
