# Plan Megaupdate: VRAM Estratégico, VQ Calidad, Atlas UI, Init Cleanup

> Compilación de investigación técnica (Julio 2026).
> Contexto: ~5 MB de VRAM liberados tras optimizar texturas (RGBA8888 → RGBA4444 + DXT1 opaco).

---

## Índice

1. [Staging Buffer en VRAM (Soft Renderer)](#1-staging-buffer-en-vram-soft-renderer)
2. [Mejor Calidad VQ (Vector Quantization)](#2-mejor-calidad-vq-vector-quantization)
3. [Texture Atlas UI](#3-texture-atlas-ui)
4. [Lightmaps: Estado Actual](#4-lightmaps-estado-actual)
5. [Init Cleanup (GLdc)](#5-init-cleanup-gldc)
6. [Orden de Implementación](#6-orden-de-implementación)
7. [Apéndice A: Cross-Referencia GLdc](#7-apéndice-a-cross-referencia-gldc)

---

## 1. Staging Buffer en VRAM (Soft Renderer)

### 1.1 Estado Actual

El soft renderer en Dreamcast produce frames en `vid_buffer` (8bpp paletizado, RAM).
Por frame, el flujo es:

```
vid_buffer (8bpp RAM)
  → Bridge_RAM_Upload8to16() → pvr_tex_ptr (RAM, RGB565)
  → glTexImage2D() → GLdc copia interna → VRAM (textura GL)
  → Quad fullscreen con la textura
```

`pvr_tex_ptr` se aloca con `malloc()` en `Bridge_GFX_InitSoftwareBuffer()`
(`gfx_pvr_dc.c:61`), tamaño 1024×512×2 = 1 MB.

**Referencia plan-gldc: P5** — problema documentado como "Staging buffer no usa PVR VRAM".

### 1.2 Bug Existente

**`sw_main.c:520`** llama `pvr_mem_free(pvr_tex_ptr)` pero el buffer se alocó
con `malloc()`. Esto es un **use-after-free del allocator PVR**:
- `Bridge_GFX_InitSoftwareBuffer()` → `malloc()` (gfx_pvr_dc.c:61)
- `Bridge_GFX_ShutdownSoftwareBuffer()` → `free()` (gfx_pvr_dc.c:67) ✅ correcto
- `sw_main.c:RE_Shutdown()` → `pvr_mem_free()` (sw_main.c:520) ❌ incorrecto

El bug no ha explotado porque `pvr_mem_free` en KOS probablemente ignora
punteros fuera del rango PVR, resultando en no-op silencioso.

### 1.3 Init Sequence (Clave)

```
main_dc.c
  │
  ▼
Qcommon_Init()
  │
  ▼
GLimp_Init()                              (vid_main.c)
  └→ Bridge_Vid_Init()
       └→ Bridge_Vid_DC_PreInit()
       └→ SDL_Init(SDL_INIT_VIDEO)
  │
  ▼
(... más init ...)
  │
  ▼
GLimp_InitGraphics()                      (vid_main.c)
  └→ Bridge_Vid_InitGraphics()
       └→ SDL_CreateWindow(..., SDL_WINDOW_OPENGL)
       └→ SDL_GL_CreateContext(window)
       │    └→ DREAMCAST_GL_CreateContext
       │         └→ DREAMCAST_GL_Initialize
       │              └→ glKosInitConfig(&cfg)
       │              └→ cfg.texture_twiddle=GL_FALSE
       │              └→ cfg.autosort=GL_FALSE
       │              └→ cfg.palette=GL_RGBA4
       │              └→ glKosInitEx(&cfg)  ← GLdc init REAL
       │
       └→ re.InitContext(window)
            └→ RI_InitContext()
                 └→ Bridge_GFX_Init()
  │
  ▼
R_Init()
  └→ SWimp_CreateRender()                ← LLAMADO AQUÍ
       └→ Bridge_GFX_InitSoftwareBuffer() ← pvr_tex_ptr = malloc(...)
```

**Punto clave**: `SWimp_CreateRender()` se ejecuta **DESPUÉS** de `glKosInitEx`.
Para cuando se aloca `pvr_tex_ptr`, GLdc ya tomó todo el VRAM disponible
(vía `_glInitTextures` → `pvr_mem_available() - 64KB`).

**Para que `pvr_mem_malloc()` funcione**, habría que alocar el staging buffer
**ANTES** de `glKosInitEx`, por ejemplo moviendo `Bridge_GFX_InitSoftwareBuffer()`
a `Bridge_Vid_Init()` (antes de `GLimp_InitGraphics()`), o reservando VRAM
en el hint de SDL2 pre-init.

### 1.4 Propuesta de Implementación

#### Cambio 1 (Two-Phase Init): Reservar VRAM antes de GLdc init

**Problema**: `SWimp_CreateRender()` se llama **dentro** de `GLimp_InitGraphics()`,
después de `SDL_GL_CreateContext()` que dispara `glKosInitEx()` → `_glInitTextures()`
consume todo el VRAM. Para cuando `Bridge_GFX_InitSoftwareBuffer()` intenta alocar,
solo quedan 64 KB libres en el pool PVR.

**Solución: two-phase init**. Dividir la reserva en dos fases:

```
Fase 1: Bridge_Vid_Init()                    ← ANTES de GLdc init
  → Bridge_GFX_ReserveVRAM(1024*512*2)       ← pvr_mem_malloc() FUNCIONA
  
Fase 2: GLimp_InitGraphics()  
  → SDL_GL_CreateContext()                   ← GLdc init, ve 1MB menos disponible
  → re.InitContext()
    → SWimp_CreateRender()
      → Bridge_GFX_InitSoftwareBuffer(w, h)  ← usa buffer pre-reservado
```

**Detalle de Implementación**:

En `vid_sdl_common.c` o `vid_sdl_dc.c`:
```c
// Reserva global de VRAM (visible desde gfx_pvr_dc.c)
#ifdef PLATFORM_DC
static void *g_reserved_vram = NULL;

void Bridge_GFX_ReserveVRAM(size_t size) {
    if (!g_reserved_vram) {
        g_reserved_vram = pvr_mem_malloc(size);
        if (g_reserved_vram)
            Sys_DebugPrintf("Reserved %zu bytes PVR VRAM for staging buffer\n", size);
    }
}

void Bridge_GFX_ReleaseVRAM(void) {
    if (g_reserved_vram) {
        pvr_mem_free(g_reserved_vram);
        g_reserved_vram = NULL;
    }
}

void *Bridge_GFX_GetReservedVRAM(void) {
    return g_reserved_vram;
}
#endif
```

En `Bridge_Vid_Init()` (llamado durante `GLimp_Init()`, antes de `GLimp_InitGraphics()`):
```c
qboolean Bridge_Vid_Init(void) {
    // ...
#ifdef PLATFORM_DC
    // Reservar 1MB de VRAM para staging buffer del soft renderer.
    // GLdc ajustará su pool automáticamente (pvr_mem_available() - 1MB).
    // Si se usa GL renderer, se libera después.
    Bridge_GFX_ReserveVRAM(1024 * 512 * 2);
#endif
    // ...
}
```

En `Bridge_GFX_InitSoftwareBuffer()`:
```c
void *Bridge_GFX_InitSoftwareBuffer(int width, int height) {
    // ... calcular pvr_tex_w, pvr_tex_h ...
    
    if (pvr_tex_ptr) free(pvr_tex_ptr);  // limpiar alloc previo
    
    // Usar buffer pre-reservado en VRAM
    pvr_tex_ptr = Bridge_GFX_GetReservedVRAM();
    if (pvr_tex_ptr) {
        // Tomar ownership del buffer reservado
        Bridge_GFX_SetReservedVRAM(NULL);
    } else {
        // Fallback: malloc en RAM
        pvr_tex_ptr = malloc(pvr_tex_w * pvr_tex_h * 2 * pvr_pages_allocated);
    }
    return pvr_tex_ptr;
}
```

En `Bridge_GFX_Init()` (cuando se selecciona GL renderer, no soft):
```c
qboolean Bridge_GFX_Init(void) {
    // Liberar VRAM reservada si no la necesita el soft renderer
    Bridge_GFX_ReleaseVRAM();
    // ...
}
```

**¿Por qué funciona `pvr_mem_malloc` en Fase 1?**
- `Bridge_Vid_Init()` se ejecuta durante `GLimp_Init()` (`vid_main.c:22`)
- `GLimp_InitGraphics()` se ejecuta después, y dentro llama `SDL_GL_CreateContext()`
  que dispara `glKosInitEx()` → `_glInitTextures()` → llama `pvr_mem_available()`
  que reporta **1MB menos** (nuestra reserva)
- GLdc aloca `available - 64KB` y sigue funcionando normalmente

**¿Qué pasa si se usa el GL1 renderer?**
- `Bridge_GFX_Init()` libera la reserva con `pvr_mem_free()`.
- Ese 1MB vuelve al pool PVR pero GLdc ya no lo ve (ya alocó su pool antes).
- **Desperdicio**: 1MB de VRAM inaccesible para GLdc. Soluciones:
  a. Aceptarlo (1MB de 8MB total = 12.5% — aceptable)
  b. Solo reservar si se detecta soft renderer en `Bridge_Vid_Init()` (ideal
     pero requiere saber el renderer antes de tiempo)

#### Cambio 2: Usar Store Queue para escribir directo a VRAM

Con `pvr_tex_ptr` en VRAM (via two-phase init), `Bridge_RAM_Upload8to16()`
(`ram_dc.c:216`) usa `Mem_Upload8to16` que internamente llama `Mem_CopySQ`
(Store Queue). Store Queue escribe a 64-bytes por burst directo a VRAM sin
pasar por caché — muchísimo más rápido que `memcpy` + `glTexImage2D`.

Si el buffer está en VRAM, se puede **eliminar `glTexImage2D`** y mostrar
el frame directamente via raw PVR API (como hace `roq.c`):

```c
// En Bridge_GFX_Tex_Upload(), cuando bytes_per_pixel == 1:
// 1. Upload8to16 escribe directo a pvr_tex_ptr (VRAM) via Store Queue
Bridge_RAM_Upload8to16(pvr_tex_ptr, data, w, h, pvr_tex_w, pal_rgb565);

// 2. Opción A: Mostrar via raw PVR API
pvr_scene_begin();
pvr_list_begin(PVR_LIST_OP_POLY);
// Configurar poly con textura = pvr_tex_ptr
pvr_prim(poly, sizeof(poly));
pvr_list_finish();
pvr_scene_finish();

// 3. Opción B: Usar glTexImage2D con pvr_ptr_t (si GLdc lo soporta)
```

Riesgo: raw PVR API y GLdc comparten estado global (blend, depth, etc.).
Habría que restaurar estado GLdc después del blit, o usar exclusivamente
raw PVR para toda la escena (reescritura mayor).

**Se puede retrasar esta decisión**: el two-phase init (Cambio 1) funciona
independientemente. Incluso sin eliminar `glTexImage2D`, tener el staging
buffer en VRAM ya mejora el throughput porque `Upload8to16` escribe
directo a VRAM via Store Queue, y `glTexImage2D` lee de VRAM en vez de RAM
(evita una copia interna en GLdc).

#### Cambio 3: Fix bug en sw_main.c

```c
// sw_main.c:520 — cambiar pvr_mem_free → free (si sigue siendo malloc)
if (pvr_tex_ptr) {
    free(pvr_tex_ptr);
    pvr_tex_ptr = NULL;
}
```

**Ideal**: delegar el shutdown a `Bridge_GFX_ShutdownSoftwareBuffer()` en vez
de tener lógica duplicada en sw_main.c.

### 1.5 Archivos a Modificar

| Archivo | Cambio |
|---------|--------|
| `src/backends/video/vid_sdl_common.c` | Nueva: `Bridge_GFX_ReserveVRAM()`, llamarla en `Bridge_Vid_Init()` |
| `src/backends/video/vid_sdl_dc.c` | Opcional: mover reserva aquí si se necesita lógica DC-specific |
| `src/backends/video/gfx_pvr_dc.c` | `InitSoftwareBuffer`: usar buffer pre-reservado. Opcional: raw PVR bypass en `Tex_Upload` |
| `src/backends/video/bridge_gfx.h` | Declarar `Bridge_GFX_ReserveVRAM/ReleaseVRAM/GetReservedVRAM` |
| `src/client/refresh/soft/sw_main.c:520` | `pvr_mem_free` → `free()` o delegar a `Bridge_GFX_ShutdownSoftwareBuffer` |

---

## 2. Mejor Calidad VQ (Vector Quantization)

### 2.1 Cómo Funciona VQ en el PVR

- Divide la textura en **bloques de 2×2 texels**
- Cada bloque se reemplaza por un **índice de 1 byte** a un codebook
- El codebook tiene **256 entradas** (máximo del hardware, fijo)
- Cada entrada = 4 texels × 16-bit = **8 bytes**
- Codebook overhead: 256 × 8 = **2,048 bytes** por textura

**Compresión:** ~7:1 vs RGB565, ~14:1 vs RGBA8

**Nota importante:** El PVR almacena VQ **comprimido** en VRAM, igual que las
GPU de PC almacenan DXT comprimido. El tamaño en VRAM es idéntico al tamaño
del archivo `.pvr` (índices + codebook). `metrics_vram.c` reporta 2 BPP como
sobrestimación conservadora (16 bpp descomprimido), pero el VRAM real es el
de la fórmula a continuación. Una textura 256×256 pesa 18 KB en VRAM,
no 128 KB.

**Fórmula VRAM (real):**
```
VQ:   (w/2) × (h/2) × 1 byte + 2048 (codebook)
RGB565: w × h × 2 bytes

Ej: textura 256×256 → VQ: 18KB vs RGB565: 128KB
```

**Comparativa DXT vs VQ (tamaño comprimido en VRAM):**
| Formato | 256×256 | 512×512 | Bits/pixel |
|---------|:-------:|:-------:|:----------:|
| DXT1 (PC) | 32 KB | 128 KB | 4 bpp |
| DXT5 (PC) | 64 KB | 256 KB | 8 bpp |
| **VQ (DC)** | **18 KB** | **66 KB** | **~2 bpp** |

VQ es ~1.8× más eficiente que DXT1 en VRAM real.

### 2.2 Artefactos de VQ

| Artefacto | Causa | Visible en |
|-----------|-------|------------|
| Bloqueo 2×2 | Codebook 256 insuficiente para bloques similares | Texto, UI, bordes nítidos |
| Pérdida de detalle fino | Clustering LBG promedia detalles | Texturas con grano/ruido |
| Bandas de color | Cuantización + VQ | Gradientes suaves |

### 2.3 Configuración Actual

```python
# config.py.example
TEX_VQ       = True          # VQ activo para TODAS las texturas
TEX_CB       = "256"         # Codebook de 256 entradas
TEX_FMT_TEXTURES  = "rgb565" # textures/
TEX_FMT_UI        = "argb1555" # pics/, sprites/
TEX_FMT_MODELS    = "rgb565" # models/, players/, env/
```

No existe control **por directorio** para VQ on/off. Es todo-o-nada.

### 2.4 Estado Actual del Pipeline de Cooking

El pipeline de texturas tiene varias brechas entre lo configurado y lo implementado:

| Aspecto | Estado | Detalle |
|---------|--------|---------|
| `TEX_VQ = True` en config | ❌ **Muerto** | Definido pero **nunca leído** por `assets_tex.py` ni `pvrconv.py` |
| VQ on/off controlable | ❌ **No** | `pvrconv.py` siempre pasa `-c` a `pvrtex` (VQ forzoso) |
| NPOT + VQ | ❌ **Skip silencioso** | `pvrconv.py:53-54` descarta NPOT con mensaje "Use dt format" |
| `dt` format | ⚠️ **En pvrconv.py sí** | No conectado a `assets_tex.py` ni expuesto en `./mkdc cook` |
| `./mkdc cook --pvr` | ✅ **Existe** | Convierte PNG → PVR (pero solo POT, descarta NPOT) |
| `./mkdc cook --dxt` | ✅ **Existe** | Convierte PNG → DDS |
| `sync --pvr` | ❌ **No existe** | No se pueden copiar `.pvr` a mirrors |
| `build` pipeline DC | ❌ **No invoca** `cook --pvr` | El build completo no genera texturas Dreamcast |

**Flujo actual de `./mkdc cook --png-conv --pvr`:**
```
WAL/PCX/TGA → PNG → pvrtex -f rgb565 -c 256
                        ↓
                 Si NPOT: [SKIP] (se pierde la textura)
                 Si POT:  → textura.pvr (VQ)
```

### 2.5 Propuesta: Control VQ por Directorio + Routing POT/NPOT

Implementar detección de formato por directorio (como `TEX_FMT_*`) más
ruteo automático según si la textura es POT o NPOT:

```python
# Nuevas variables en config.py
TEX_VQ_TEXTURES  = True    # textures/ — VQ activo
TEX_VQ_UI        = False   # pics/, sprites/ — SIN VQ (texto nítido)
TEX_VQ_MODELS    = True    # models/, players/, env/ — VQ activo
```

**Lógica de ruteo por textura:**

```python
def decide_format(w, h, tex_class, config):
    pot = (w & (w - 1)) == 0 and (h & (h - 1)) == 0
    vq = getattr(config, f"TEX_VQ_{tex_class.upper()}", True)
    fmt = getattr(config, f"TEX_FMT_{tex_class.upper()}", "rgb565")

    if pot and vq:
        # Caso ideal: POT + VQ
        return "pvr", {"vq": True, "cb": config.TEX_CB, "fmt": f"VQ_{fmt}"}
    elif not pot and vq:
        # NPOT + VQ: hay que pad a POT
        return "pvr", {"vq": True, "cb": config.TEX_CB, "pad_pot": True}
    elif pot and not vq:
        # POT sin VQ: PVR sin comprimir (para UI nítida)
        return "pvr", {"vq": False, "fmt": fmt}
    else:
        # NPOT sin VQ: dt stride (nativo, sin padding)
        return "dt", {"fmt": fmt}
```

**Flujo resultante:**
```
PNG → detectar POT/NPOT + VQ on/off
  ├── POT + VQ       → pvrtex -f rgb565 -c 256    (como hoy, ~2 bpp)
  ├── NPOT + VQ      → pad a POT → pvrtex -c 256  (~2 bpp + waste padding)
  ├── POT + no VQ    → pvrtex -f rgb565 (sin -c)   (16 bpp, sin pérdida)
  └── NPOT + no VQ   → pvrtex → .dt stride         (16 bpp, NPOT nativo)
```

#### Pipeline: assets_tex.py

Actualmente `assets_tex.py` no lee `TEX_VQ` y pasa `cb` siempre.
El cambio completo:

```python
# Por directorio: decidir formato y VQ
vq_flag = {
    "textures":  config.TEX_VQ_TEXTURES,
    "pics":      config.TEX_VQ_UI,
    "sprites":   config.TEX_VQ_UI,
    "models":    config.TEX_VQ_MODELS,
    "players":   config.TEX_VQ_MODELS,
    "env":       config.TEX_VQ_MODELS,
}.get(subdir, True)

fmt_flag = {
    "textures":  config.TEX_FMT_TEXTURES,
    "pics":      config.TEX_FMT_UI,
    "sprites":   config.TEX_FMT_UI,
    "models":    config.TEX_FMT_MODELS,
    "players":   config.TEX_FMT_MODELS,
    "env":       config.TEX_FMT_MODELS,
}.get(subdir, "rgb565")

# Por cada PNG, detectar POT/NPOT
for png_file in pngs:
    w, h = get_png_dimensions(png_file)
    pot = (w & (w - 1)) == 0 and (h & (h - 1)) == 0
    
    if pot and vq_flag:
        _pvr_batch_convert(dir, "pvr", fmt=fmt_flag, cb=config.TEX_CB, ...)
    elif not pot and vq_flag:
        # Pad a POT, luego VQ
        _pad_and_convert(dir, "pvr", fmt=fmt_flag, cb=config.TEX_CB, ...)
    elif pot and not vq_flag:
        # PVR sin VQ
        _pvr_batch_convert(dir, "pvr", fmt=fmt_flag, vq=False, ...)
    else:
        # NPOT sin VQ → dt stride
        _pvr_batch_convert(dir, "dt", fmt=fmt_flag, ...)
```

#### Pipeline: pvrconv.py

`pvrconv.py` ya tiene la lógica para `dt` (líneas 71-76) y para PVR
(líneas 52-69). Cambios necesarios:

1. **No skipear NPOT para PVR**: si `pad_pot=True`, hacer pad antes
   de llamar `pvrtex`, o pasar flag a `pvrtex` para que lo haga
2. **Soportar `vq=False`**: omitir el flag `-c` completamente
3. **Soportar `dt` desde assets_tex.py**: conectar el formato a la
   lógica de decisión

```python
# pvrconv.py — lógica modificada
def _convert_single(file_info):
    ...
    if output_fmt == "pvr":
        cb = kw.get("cb", "256")
        vq = kw.get("vq", True)
        pad = kw.get("pad_pot", False)
        
        if not pot and not pad and vq:
            return f"[SKIP] {filename} (NPOT sin pad)"
        if pad:
            # Pad a POT antes de pvrtex
            _pad_to_pot(full_path)
            pot = True  # ahora es POT
        
        cmd += [base_name + ".pvr", "-f", tex_fmt]
        if vq and cb:
            cmd.extend(["-c", str(cb)])
        # Si vq=False: NO pasar -c
        ...
    
    elif output_fmt == "dt":
        # Ya implementado, solo conectar
        cmd += [base_name + ".dt", "-f", "AUTO"]
        if not pot and w % 32 == 0:
            cmd.append("-s")  # stride
```

#### Pipeline: sync

Agregar `--pvr` al comando `sync`:

```python
# assets_sync.py
EXTS_PVR = {".pvr"}
EXTS_DT  = {".dt"}
# ...
parser.add_argument("--pvr", action="store_true", help="Sync PVR textures")
parser.add_argument("--dt", action="store_true", help="Sync DT stride textures")
```

#### Pipeline: build

`build.py` debe invocar `cook --png-conv --pvr` como parte del build DC:

```python
# build.py — dentro de cmd_build
if platform == "dreamcast":
    # Generar texturas DC
    cmd_cook_tex(png_conv=True, pvr=True, ...)
    cmd_sync(pvr=True, ...)
```

### 2.6 Impacto VRAM Estimado

> VRAM real (comprimido). Los números de VRAM son los tamaños reales
> que ocupan en VRAM — VQ se almacena comprimido, RGB565 sin comprimir.

| Escenario | Texturas | VRAM real |
|-----------|----------|:---------:|
| VQ todo actual (todas clases) | 2599 | ~17.7 MiB |
| Sin VQ en UI (~44 texturas) | UI a RGB565 | +~22 MiB |
| Sin VQ en UI + models | + models RGB565 | +~44 MiB |
| Solo textures VQ | Texturas world VQ, resto raw | ~55 MiB |

**Nota:** Estos son los totales de todas las 2599 texturas cocinadas.
En runtime solo se carga un subconjunto (mapa actual + modelos visibles
+ UI), estimado en ~1-2 MB similar al PC con DDS.

Con ~5 MB de VRAM libre (de los 8 MB totales), desactivar VQ en UI
es viable (las ~44 texturas UI pesan ~498 KB en VQ, pasarían a ~2 MB
en RGB565 sin VQ — un extra de ~1.5 MB que cabe en los 5 MB libres).

### 2.7 Formato ARGB4444 con VQ — Descartado

**Decisión:** NO se implementa.

Con VQ, ARGB4444 no ahorra VRAM (el codebook siempre almacena 4 texels × 16-bit
por entrada, el mismo tamaño que RGB565) pero **pierde calidad de color**:
- RGB565: R5 G6 B5 (32-64 niveles por canal, más precisión en verde)
- ARGB4444: A4 R4 G4 B4 (16 niveles por canal, peor en degradados)

Las texturas world no necesitan alpha — la transparencia se maneja por paleta
(index 255) o flags de superficie (SURF_ALPHA, SURF_TRANS), no por formato de
texel. RGB565 es superior para texturas world VQ.

### 2.8 Small VQ: Codebook Adaptivo por Tamaño

**Decisión:** activado como default (`TEX_CB = "small"` en config).

`pvrtex -c small` genera codebooks de tamaño variable según la textura.
Ya implementado en `pvr.c` (`SmallVQCodebookSize`, líneas 85-92) para runtime
y en `pvrconv.py` para el cooking:

| Tamaño textura | Entradas codebook | Bits por índice | Ahorro vs VQ 256 |
|----------------|-------------------|-----------------|:----------------:|
| ≤ 16px | 16 | 4-bit | ~37% |
| 17-32px | 32-64 | 5-6-bit | ~25% |
| 33-64px | 128-256 | 7-8-bit | ~6% |
| ≥ 128px | 256 (full) | 8-bit | 0% (igual) |

Para texturas pequeñas (cursores, números, trigger textures, iconos) el
ahorro es significativo. Para texturas ≥128×128 el comportamiento es
idéntico a `TEX_CB = "256"`.

### 2.9 Consideraciones de `texture_twiddle` (plan-gldc P1)

`plan-gldc.md` documenta que SDL2-DC inicia GLdc con `texture_twiddle=GL_FALSE`,
pero Makroncast luego controla twiddle manualmente por textura vía
`Safe_glTexImage2D` (`local.h:57-73`). Esto afecta a VQ porque:

- Las texturas VQ **requieren twiddle** (el formato PVR VQ_SQ_TWID asume
  twiddled storage).
- Si `Safe_glTexImage2D` no logra activar twiddle correctamente (porque
  GLdc se inició con `texture_twiddle=GL_FALSE` global), las texturas VQ
  podrían renderizarse corruptas o con peor rendimiento de cache PVR.

**Acción**: Verificar en runtime que las texturas VQ se renderizan
correctamente. Si hay artefactos, cambiar el Cambio B de Init Cleanup
(§5.2) para usar `texture_twiddle=GL_TRUE`.

### 2.10 Mipmaps en Dreamcast (plan-gldc P8)

**Estado real:** hoy están forzados a `false` en `gl1_image.c:1020-1022`.
Esto es incorrecto — las texturas world ya se cocinan con mipmaps
(`TEX_MIP = True` para textures/, models/, players/) pero el runtime
los descarta.

**GLdc y mipmaps:**
- **Texturas no comprimidas (sin VQ):** ✅ funcionan normalmente
  (`glTexImage2D` → `GL_LINEAR_MIPMAP_LINEAR`)
- **Texturas VQ con mipmaps:** ⚠️ GLdc **fuerza mipmaps ON** automáticamente.
  Hay un FIXME en `texture.c` que impide desactivarlos (si se apagan, el
  hardware lee la dirección incorrecta del codebook VQ). En la práctica
  esto es benigno — las texturas world renderizan con filtrado trilinear,
  que es justo lo que queremos.

**Plan:**
| Textura | Mipmap cooking | Mipmap runtime | Acción |
|---------|:--------------:|:--------------:|--------|
| World (VQ) | ✅ `-m` activo | Forzado ON por GLdc | ✅ Dejar como está |
| Modelos (VQ) | ✅ `-m` activo | Forzado ON por GLdc | ✅ Dejar como está |
| UI atlas (sin VQ) | ❌ `-m` desactivado | Se puede activar | 🔄 Probar en emulador |
| Pics individuales | ❌ `-m` desactivado | Sin mipmaps | ❌ Dejar sin mipmaps |

**Acción concreta:** eliminar el forzado a `false` en `gl1_image.c:1020-1022`
para que las texturas VQ con mipmaps los usen (GLdc ya los fuerza ON).

### 2.11 Formato `.dt` (stride) NPOT Nativo (plan-gldc P10)

`pvrconv.py` ya implementa el formato `dt` (stride/twiddled) para NPOT
nativas (líneas 71-76). Las texturas NPOT con VQ desactivado se convertirán
a `.dt` automáticamente por el pipeline de decisión (§2.5).

**Estado actual:**
| Componente | Estado |
|------------|--------|
| `pvrconv.py` — conversion a `.dt` | ✅ Implementado (`-f AUTO -s`) |
| `assets_tex.py` — conexión al pipeline | ❌ No conectado |
| `stb.c:588` — runtime loader | ❌ Stub (`.dt` loading not implemented) |
| `sync` — copia a mirrors | ❌ No existe `--dt` |
| `./mkdc cook` — flag CLI | ❌ No existe `--dt` |

**Acciones:**
1. Conectar `dt` en `assets_tex.py` como salida para NPOT + no VQ
2. Implementar loader `.dt` en `stb.c` (usa `GL_KOS_texture_non_power_of_two`)
3. Agregar `--dt` a `sync` y a `cook`

**Beneficio**: elimina el UV trick de texture matrix (`gl1_mesh.c:672-679`)
y permite NPOT sin padding ineficiente. Aplica a pics/ y sprites/ cuando
`TEX_VQ_UI = False`.

### 2.12 Archivos a Modificar

| Archivo | Cambio |
|---------|--------|
| `config.py.example` | Agregar `TEX_VQ_TEXTURES/UI/MODELS` |
| `config.local.py` | Igual |
| `stuff/dreamcast/tools/python/assets_tex.py` | Leer `TEX_VQ_*`, ruteo POT/NPOT, conectar `dt` |
| `stuff/dreamcast/tools/python/lib/pvrconv.py` | Soportar `vq=True/False`, `pad_pot=True`, NPOT no skipea |
| `stuff/dreamcast/tools/python/assets_sync.py` | Agregar `--pvr`, `--dt` flags y `EXTS_PVR`, `EXTS_DT` |
| `stuff/dreamcast/tools/python/build.py` | Invocar `cook --png-conv --pvr` en build DC |
| `stuff/dreamcast/tools/python/makroncast.py` | Agregar `--dt` flag a cook |
| `src/backends/video/files/stb.c:588` | Implementar loader `.dt` |
| `src/client/refresh/gl1/header/local.h:57-73` | Verificar twiddle activo para VQ (§2.9) |

---

## 3. Texture Atlas UI

### 3.1 Estado: Plan Expandido con Calculadora

El plan original (`IA/archivado/UI_ATLAS_PLAN.md`) cubría ~44 texturas de menú
en un atlas 512×512. Se rediseñó para cubrir **todas las 123 texturas de `pics/`**
excepto 6 que no se benefician del atlas.

Se creó una **calculadora de atlas** (`stuff/dreamcast/others/atlas_calculator.py`)
que escanea las texturas reales (PNGs del pipeline), ejecuta shelf bin-packing,
y estima VRAM/VQ/binds para cualquier clase de textura.

### 3.2 Texturas Excluidas del Atlas

Estas texturas se cargan individualmente (no van al atlas):

| Textura | Tamaño | VRAM (real) | Razón |
|---------|:------:|:-----------:|-------|
| `quit` | 320×240 | 18.5 KiB | Fullscreen, 1-2 binds/frame, desperdicia atlas |
| `conback` | 320×240 | 18.5 KiB | Fullscreen, 1-2 binds/frame |
| `victory` | 320×240 | 18.5 KiB | Fullscreen, 1-2 binds/frame |
| `colormap` | 256×320 | 18.5 KiB | Datos de color, no se renderiza |
| `help` | 256×192 | 16.5 KiB | Pantalla completa, 1 bind/frame |
| `inventory` | 256×192 | 16.5 KiB | Pantalla completa, 1 bind |
| `conchars` | 128×128 | 6.3 KiB | Ya excluida en plan original (§4.4) |
| **Total** | | **~97 KiB** | |

> Números de VRAM real (VQ comprimido). Con la métrica conservadora de 2 BPP,
> estas texturas suman ~1.2 MiB, pero en VRAM real son solo ~97 KiB.

### 3.3 Comparación: Antes vs Después

> Usamos VRAM real sin VQ (ARGB1555, 2 BPP) porque el atlas de UI
> se genera sin VQ (decisión §3.7).

| Métrica | 123 texturas (todas) | 117 texturas (sin 6) | Diferencia |
|---------|:---:|:---:|:---:|
| Atlases 512×512 | 6 | **3** | −50% |
| VRAM individual | 2.04 MiB | 0.87 MiB | −57% |
| VRAM atlas | 3.00 MiB | **1.50 MiB** | −50% |
| Binds por frame | 123→6 | **117→3** | **−97.4%** |

**Detalle por atlas (117 texturas, sin VQ):**

| Atlas | Rectos | Eficiencia | VRAM real |
|:----:|:------:|:----------:|:---------:|
| #1 | 37 | **99.3%** | 512 KiB |
| #2 | 79 | **75.2%** | 512 KiB |
| #3 | 1 | **0.4%** | 512 KiB |

Con un bin-packing mejor (MaxRects en vez de shelf) probablemente se reduce a
**2 atlases** (~1.0 MiB VRAM).

### 3.4 Pipeline Actualizado

```
pics/*.{pcx,png} (117 texturas)
  │
  ├── 1. Python: leer dimensiones, calcular rects POT + 2px border
  │
  ├── 2. Python: bin-packing (MaxRects recomendado) en 512×512
  │    Genera: ui_atlas.png + ui_atlas.def
  │
  ├── 3. pvrtex: ui_atlas.png → pics/ui_atlas.pvr (VQ ARGB1555, sin mip)
  │
  └── 4. Las 6 excluidas se convierten a PVR individual (como hoy)
```

### 3.5 Herramienta: Atlas Calculator

Se creó `stuff/dreamcast/others/atlas_calculator.py` para estimar
el impacto de atlascar cualquier clase de textura:

```bash
# Escanear pics/ con estimación de atlas
python3 stuff/dreamcast/others/atlas_calculator.py --quick

# Output detallado
python3 stuff/dreamcast/others/atlas_calculator.py

# Atlas más grande y export CSV
python3 stuff/dreamcast/others/atlas_calculator.py --atlas-size 1024 --csv
```

**Funcionalidades:**
- Escanea WAL, PCX, TGA, PNG (prefiere PNG, que es lo que recibe `pvrtex`)
- Calcula tamaño VQ comprimido y VRAM real (comprimido en hardware)
- Reporta ambas métricas: VRAM conservador (2 BPP, estilo `metrics_vram.c`)
  y VRAM real (tamaño comprimido real en hardware)
- Ejecuta shelf bin-packing simulado
- Reporta eficiencia de empaquetado, ahorro de binds, VRAM
- Exporta CSV para análisis externo
- Identifica texturas no atlaseables (GL_REPEAT, carga dinámica)

### 3.6 Lo Que Falta Implementar

| Componente | Archivo | Estado |
|------------|---------|--------|
| Bin-packing offline | `tools/lib/pcx2atlas.py` | No existe |
| Runtime atlas loader | `src/client/refresh/gl1/gl1_atlas.c` | No existe |
| Hook en R_FindImage | `src/client/refresh/r_image.c` | Sin cambios |
| Cvar r_ui_atlas | `src/client/refresh/gl1/gl1_cvar.c` | No registrado |
| Init en Draw_InitLocal | `src/client/refresh/gl1/gl1_draw.c` | Sin cambios |
| Integración process.py | `stuff/dreamcast/tools/python/scripts/process.py` | Sin step |
| Objs list | `objs_dreamcast.mk` | Sin gl1_atlas.o |
| Calculator tool | `stuff/dreamcast/others/atlas_calculator.py` | ✅ Creado |

**Nota:** `sprites/` (14 texturas) NO se atlasean — la calculadora mostró que
empeora VRAM y VQ (130.1 KiB → 396.0 KiB, +204%). Se dejan como PVR individuales.

### 3.7 Decisión: Atlas sin VQ (por ahora)

**Decisión tomada:** el atlas de UI se genera **sin VQ** (`TEX_VQ_UI = False`).

| Opción | VRAM | Calidad | Estado |
|--------|:----:|:-------:|:------:|
| A — Con VQ | 198 KiB | Bloqueo 2×2 posible | Descartado por ahora |
| **B — Sin VQ** | **1.5 MiB** | **Píxel perfecto** | ✅ **Seleccionado** |

Razón: el texto del menú, crosshairs, números y bordes de 1px son los más
propensos a artefactos de VQ (bloqueo 2×2). Como tenemos ~5 MB de VRAM
libre, el extra de 1.3 MiB es aceptable. Si en pruebas de emulador/hardware
se determina que VQ no degrada la UI visiblemente, se puede revertir
cambiando `TEX_VQ_UI = True` y recocinando.

**Pipeline (post-decisión):**
```
pics/ → 3 atlases 512×512 → pvrtex -f argb1555 (sin -c) → ARGB1555 raw
Las 6 excluidas → pvrtex -f argb1555 (individuales, sin -c)
```

### 3.8 Ver Plan Original

Ver `IA/archivado/UI_ATLAS_PLAN.md` para diseño detallado de runtime:
estructuras `atlas_entry_t`/`ui_atlas_t`, formato `.def`, UV retraction,
coordinación con scrap atlas, etc.

---

## 4. Lightmaps: Estado Actual

### 4.1 Pregunta Original

> "Los lightmaps están dentro del BSP, el engine se encarga de copiarlos
> a VRAM? Si no hace eso, ahí tenemos mucha grasa para liberar RAM."

### 4.2 Respuesta: Sí, ya están en VRAM

El engine copia lightmaps a VRAM vía `glTexImage2D()`. Flujo completo:

```
BSP en disco
  └── LUMP_LIGHTING (lump index 7, raw 24-bit RGB, max 2 MB)
       │
       ▼
  model->lightdata           ← Hunk_Alloc() en RAM
  (blob completo de lighting)
       │
       ▼
  msurface_t->samples        ← puntero dentro de lightdata
  (cada superficie apunta a sus muestras 24-bit)
       │
       ▼
  R_BuildLightMap()          ← CPU: 24-bit RGB → float blocklights
  (aplica lightstyles × r_modulate, gamma, dynamic lights)
       │
       ▼
  lightmap_buffer[]          ← CPU: RGBA atlases de 128×128
  (hasta 128 atlases × 64 KB = 8 MB en RAM)
       │
       ▼
  LM_UploadBlock()           ← glTexImage2D(GL_RGBA, 128×128)
  (upload a VRAM como textura GL)
       │
       ▼
  VRAM (GL_TEXTURE_2D)       ← multitexture con texture de color
  (en DC: 2 BPP ≈ 32 KB por atlas)
```

### 4.3 No Hay Grasa que Liberar

| Componente | Tamaño (max) | ¿Por qué se necesita en RAM? |
|------------|--------------|------------------------------|
| `model->lightdata` | ~2 MB | Se re-lee cada frame para dynamic lights (`R_AddDynamicLights`) |
| `lightmap_buffer[]` | ~8 MB (128×64KB) | Necesario para partial updates vía `glTexSubImage2D` |
| VRAM lightmaps | ~4 MB DC (128×32KB) | Ya en VRAM, no hay doble copia |

**Dynamic lights**: se recalculan por frame. `R_BuildLightMap()` suma
luces dinámicas a `s_blocklights[]` flotantes. Sin el `lightdata` raw
en RAM no se podría hacer este cálculo.

**Partial updates**: `LM_UploadBlock()` con `dynamic=true` llama
`glTexSubImage2D` solo para el rectángulo modificado. Esto requiere
los buffers RGBA en CPU.

### 4.4 Posible Optimización: Reducir lightmap_buffer[]

Cada atlas en CPU: 128×128×4 = 64 KB. En una partida típica se usan
8-32 atlases = 0.5-2 MB. El máximo de 128 atlases (8 MB) solo se
alcanza en mapas enormes.

Opción: alocar `lightmap_buffer[]` bajo demanda en vez de pre-reservar
los 128 slots. Pero los beneficios son marginales (0.5-2 MB típico ya
es pequeño comparado con texturas).

### 4.5 Oportunidad Real: Mayor Resolución de Lightmaps

Con VRAM libre, se podrían usar **lightmaps de mayor resolución**:

| Cambio | Calidad | VRAM extra |
|--------|---------|------------|
| Bloque 16×16 → 24×24 | +50% resolución | +125% |
| Bloque 16×16 → 32×32 | +100% resolución (4× texels) | +300% |
| Atlas 128×128 → 256×256 | Menos atlases, más texels cada uno | +300% |

Pero esto **no se controla en runtime** — la resolución de lightmaps
está hardcodeada en el BSP compiler (Q2 tools `qrad`).

**Conclusión:** Los lightmaps ya están optimizados. No hay grasa en RAM.
La VRAM libre puede usarse mejor en texturas (más resolución, menos VQ).

---

## 5. Init Cleanup (GLdc)

### 5.1 Estado Actual de GLdc Post-Init

Basado en revisión cruzada de Makroncast (`src/`), GLdc (`reference/GLdc/`),
SDL2-DC (`reference/SDL2-DC/`).

| Parámetro | Valor SDL2-DC | Comentario Makroncast | Correcto? |
|-----------|---------------|----------------------|-----------|
| `autosort_enabled` | `GL_FALSE` | ✅ asume correcto | ✅ Necesario para glDepthFunc |
| `fsaa_enabled` | `GL_FALSE` | no menciona | ✅ OK |
| `internal_palette_format` | `GL_RGBA4` | ❌ dice `GL_RGBA8` | ⚠️ RGBA4 más rápido, menos calidad |
| `texture_twiddle` | `GL_FALSE` | no menciona | ⚠️ Control manual por textura |

### 5.2 Problemas Identificados

#### 🔴 CRÍTICOS

| ID | Problema | Archivo | Línea | Detalle |
|----|----------|---------|-------|---------|
| **P1** | `texture_twiddle` inconsistente | SDL2-DC vs `local.h:57-73` | — | SDL2-DC inicia GLdc con `texture_twiddle=GL_FALSE`. Makroncast luego llama `glEnable/glDisable(GL_TEXTURE_TWIDDLE_KOS)` por textura. Si GLdc se inicializó sin twiddle, los enables pueden no tener efecto. |
| **P2** | `glKosInit()` residual en MakeCurrent | SDL2-DC `SDL_dreamcastopengl.c:262` | 173 | `DREAMCAST_GL_MakeCurrent` llama `glKosInit()` (defaults: twiddle=GL_TRUE, autosort=GL_TRUE). Es no-op por el `_initialized` guard, pero el código es engañoso. |
| **P3** | `SDL_GL_MakeCurrent` redundante | `vid_sdl_dc.c:65-71` | 65-71 | `SDL_GL_CreateContext` ya deja el contexto current. La llamada extra solo dispara P2. |
| **P4** | Double `glKosShutdown` | `gfx_pvr_dc.c:86` + SDL2 | 86 | `Bridge_GFX_Shutdown` llama `glKosShutdown()` y SDL2 también lo llama en `SDL_GL_DeleteContext`. |
| **P6** | Comentario incorrecto `GL_RGBA8` | `gfx_pvr_dc.c:76` | 76 | Dice `internal_palette_format = GL_RGBA8` pero SDL2-DC usa `GL_RGBA4`. |

#### 🟡 IMPORTANTES

| ID | Problema | Archivo | Línea |
|----|----------|---------|-------|
| **P5** | Staging buffer en RAM (vs VRAM) | `gfx_pvr_dc.c:56-60` | 56-60 |
| **P7** | `GL_COMBINE` no soportado (lightmaps) | `gl1_surf.c:272,327,367` | 272+ |
| **P8** | Mipmaps deshabilitados en DC | `gl1_image.c:1020-1022` | 1020 |
| **P10** | `.dt` (stride) loader no implementado | `stb.c:588` | 588 |
| **P11** | Falta `gl1_bridge_backend.c` | — | — |

### 5.3 Cambios de Inicialización

#### A — Eliminar `SDL_GL_MakeCurrent` redundante

**Archivo**: `src/backends/video/vid_sdl_dc.c`, líneas 65-71

**Acción**: Eliminar el bloque:
```c
if (SDL_GL_MakeCurrent(window, gl_context) < 0)
{
    Com_Printf(...);
    return false;
}
```

**Razón**: `SDL_GL_CreateContext` ya deja el contexto current. La llamada
extra dispara `glKosInit()` sin config en el kosaio fork.

**Riesgo**: Bajo. Verificar que SDL2-DC efectivamente deja el contexto current.

#### B — Re-aplicar config GLdc explícitamente tras `SDL_GL_CreateContext`

**Archivo**: `src/backends/video/vid_sdl_dc.c`

**Acción**: Añadir tras `SDL_GL_CreateContext`:
```c
#include <GL/glkos.h>

GLdcConfig glcfg;
glKosInitConfig(&glcfg);
glcfg.autosort_enabled = GL_FALSE;
glcfg.fsaa_enabled = GL_FALSE;
glcfg.texture_twiddle = GL_TRUE;    // Q2 renderer espera twiddle activo
glcfg.internal_palette_format = GL_RGBA4;
glKosInitEx(&glcfg);
```

**Razón**: Defensa en profundidad. La config de SDL2-DC podría ser distinta
o cambiar entre versiones. `glKosInitEx` tiene guard `_initialized`, es
reentrante y seguro llamarlo múltiples veces.

**Riesgo**: Medio. Verificar en Flycast + lxdream que `glKosInitEx`
reentrante no crashea.

#### C — Corregir comentario engañoso en `gfx_pvr_dc.c`

**Archivo**: `src/backends/video/gfx_pvr_dc.c`, línea 76

**Cambio**: `GL_RGBA8` → `GL_RGBA4` en el comentario.

#### D — Eliminar `glKosShutdown` duplicado

**Archivo**: `src/backends/video/gfx_pvr_dc.c`, línea 86

**Acción**: Comentar `glKosShutdown()`. Dejar que SDL2 lo maneje en
`SDL_GL_DeleteContext`.

**Razón**: Double shutdown puede corromper estado del driver PVR.

#### E — Decisión: `texture_twiddle = GL_TRUE`

**Decisión**: mantenemos `GL_TRUE` en Cambio B.

Riesgo documentado "texture_twiddle rompe NPOT" es bajo porque
`Safe_glTexImage2D` (`gl1/header/local.h:57-73`) ya desactiva twiddle
por textura con `glDisable(GL_TEXTURE_TWIDDLE_KOS)` para NPOT. El flag
global solo setea el default de GLdc; los enables/disable por textura
lo anulan.

**Verificar**: al probar en emulador, confirmar que texturas NPOT
(pics, sprites) se ven correctamente.

#### F — Decisión: `internal_palette_format` fijo en GL_RGBA4

**Decisión**: NO se implementa como cvar. Fijo en `GL_RGBA4`.

Razones:
- Diferencia de rendimiento entre RGBA4 y RGBA8 es **inexistente**
  (paleta de 256 entradas cabe en un solo acceso de Store Queue,
  son 512 vs 1024 bytes — insignificante en 8 MB de VRAM)
- El formato se setea en `glKosInitEx()` durante init, no se puede
  cambiar sin reiniciar GLdc (requeriría CVAR_LATCH)
- Si hay bandas de color visibles en texturas paletizadas, se cambia
  el valor en código, no como cvar

#### G — Decisión: Mipmaps para no-VQ

**Decisión**: probar mipmaps solo para texturas **no comprimidas**
(UI atlas, pics sin VQ). No habilitar para texturas VQ.

Según GLdc (`texture.c`):
- Mipmaps en texturas sin comprimir: ✅ funcionan (Mitchell-Netravalli)
- Mipmaps en VQ comprimido: ❌ FIXME conocido — corrupción en niveles
  pequeños del mip chain

**Plan**: habilitar `glTexParameteri(GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR)`
para texturas `it_pic` sin VQ. Probar en emulador que no hay artefactos.

### 5.4 Dependencias entre Cambios

```
A (SDL_GL_MakeCurrent) ─► B (re-aplicar config) ─► C (corregir comentario)
                                                       │
                                                       ▼
                                                     D (glKosShutdown)
                                                       │
                                                       ├── E (twiddle GL_TRUE ✅)
                                                       ├── F (RGBA4 fijo ✅)
                                                       └── G (mipmaps no-VQ)
```

### 5.5 Riesgos Conocidos

| Riesgo | Probabilidad | Impacto | Decisión |
|--------|-------------|---------|----------|
| `glKosInitEx` reentrante | Baja | Crash | Probar en emulador |
| `texture_twiddle=GL_TRUE` rompe NPOT | **Baja** | Texturas corruptas | `Safe_glTexImage2D` ya protege NPOT. Verificar en pruebas |
| `GL_RGBA8` reduce FPS | **No aplica** | — | Mantenemos RGBA4. No implementar como cvar |
| Mipmaps en VQ causan corrupción | Alta | Artefactos | No habilitar para VQ. Probar solo en no-VQ |

### 5.6 Archivos a Modificar

| Archivo | Cambio |
|---------|--------|
| `src/backends/video/vid_sdl_dc.c` | A: eliminar MakeCurrent redundante. B: re-aplicar config GLdc |
| `src/backends/video/gfx_pvr_dc.c` | C: comentario RGBA8→RGBA4. D: eliminar glKosShutdown duplicado |

## 6. Orden de Implementación

### Fase 1 — Init Cleanup (sin riesgo, desbloquea el resto)

| # | Cambio | Sección | Tiempo estimado |
|:-:|--------|:-------:|:---------------:|
| 1 | A — Eliminar MakeCurrent redundante | §5.3 | 15 min |
| 2 | C — Corregir comentario GL_RGBA8→RGBA4 | §5.3 | 5 min |
| 3 | D — Eliminar glKosShutdown duplicado | §5.3 | 5 min |
| 4 | B — Re-aplicar config GLdc (texture_twiddle=GL_TRUE, RGBA4) | §5.3 | 15 min |

**Verificar:** build DC, arranca en Flycast y muestra menú.

### Fase 2 — Staging Buffer VRAM (soft renderer)

| # | Cambio | Sección | Tiempo estimado |
|:-:|--------|:-------:|:---------------:|
| 5 | `bridge_gfx.h` — declarar ReserveVRAM/ReleaseVRAM | §1.4 | 10 min |
| 6 | `vid_sdl_common.c` — Bridge_GFX_ReserveVRAM en Bridge_Vid_Init | §1.4 | 15 min |
| 7 | `gfx_pvr_dc.c` — InitSoftwareBuffer usa buffer pre-reservado | §1.4 | 15 min |
| 8 | `sw_main.c:520` — fix pvr_mem_free→free | §1.4 | 5 min |

**Verificar:** build DC, soft renderer funciona, staging buffer en VRAM.

### Fase 3 — Pipeline VQ (cooking)

| # | Cambio | Sección | Tiempo estimado |
|:-:|--------|:-------:|:---------------:|
| 9 | `config.py.example` / `config.local.py` — TEX_VQ_*, TEX_CB=small | §2.12 | 5 min |
| 10 | `pvrconv.py` — vq=True/False, pad_pot=True (✅ ya hecho) | §2.5 | 0 min |
| 11 | `assets_tex.py` — leer TEX_VQ_*, ruteo POT/NPOT (✅ ya hecho) | §2.5 | 0 min |
| 12 | `assets_sync.py` — --pvr, --dt flags | §2.5 | 15 min |
| 13 | `build.py` — cook --pvr en build DC | §2.5 | 10 min |
| 14 | `gl1_image.c:1020-1022` — habilitar mipmaps runtime | §2.10 | 10 min |

**Verificar:** `./mkdc cook --png-conv --pvr` genera .pvr con/sin VQ según TEX_VQ_UI.

### Fase 4 — Atlas UI (post-pipeline)

| # | Cambio | Sección | Tiempo estimado |
|:-:|--------|:-------:|:---------------:|
| 15 | `tools/lib/pcx2atlas.py` — bin-packing offline | §3.6 | 2-3h |
| 16 | `src/client/refresh/gl1/gl1_atlas.c` — runtime loader | §3.6 | 3-4h |
| 17 | Hook en R_FindImage, cvar, init Draw_InitLocal, objs | §3.6 | 2h |

**Verificar:** 3 atlases 512×512 sin VQ. Binds 117→3.

### Fase 5 — .dt loader (opcional, baja prioridad)

| # | Cambio | Sección |
|:-:|--------|:-------:|
| 18 | `stb.c:588` — implementar loader .dt | §2.11 |
| 19 | Conectar `--dt` en makroncast.py CLI | §2.11 |

## 7. Apéndice A: Cross-Referencia GLdc

### 6.1 Mapa GLdc → Makroncast

```
GLdc API                           → Makroncast usage
────────────────────────────────────────────────────────────────
glKosInitEx(config)                → SDL2-DC DREAMCAST_GL_Initialize (indirecto)
glKosInit()                        → SDL2-DC DREAMCAST_GL_MakeCurrent (residual, no-op)
glKosSwapBuffers()                 → Bridge_GFX_EndFrame / Bridge_GFX_EndScene
glKosShutdown()                    → Bridge_GFX_Shutdown (DUPLICADO con SDL2)
glColorTableEXT(GL_SHARED_PAL...)  → Bridge_GFX_SetPalette
glDefragmentTextureMemory_KOS()    → Mod_BeginRegistrationImplementation
glGetIntegerv(GL_*_MEMORY_KOS)     → R_GetVRAMStats
glCompressedTexImage2DARB(VQ)      → pvr.c loader
GL_TEXTURE_TWIDDLE_KOS              → Safe_glTexImage2D (control manual)
GL_SHARED_TEXTURE_PALETTE_8_KOS     → Palette upload
```

### 6.2 Extensiones GLdc No Usadas por Makroncast

| Extensión | API | Potencial uso |
|-----------|-----|---------------|
| `GL_KOS_multiple_shared_palette` | `GL_SHARED_TEXTURE_PALETTE_0_KOS` a `_63_KOS` | Múltiples paletas simultáneas |
| `GL_IMG_texture_npot` | — | NPOT nativo sin padding |
| `gluBuild2DMipmaps` | GLU | Generación de mipmaps |
| `GL_ARB_framebuffer_object` | FBOs | Post-processing |
| `GL_ATI_meminfo` | `GL_VBO_FREE_MEMORY_ATI` | Más info de memoria |

### 6.3 Checklist de Verificación Post-Cambios

- [ ] Build PC debug+release GL + Soft sin errores
- [ ] Build DC debug+release GL sin errores
- [ ] Flycast: Quake 2 arranca y muestra menú principal
- [ ] Flycast: texturas VQ se ven correctamente
- [ ] Flycast: texturas sin VQ (UI) se ven nítidas
- [ ] Flycast: modelos MD2 se renderizan correctamente
- [ ] Flycast: lightmaps se ven correctamente
- [ ] Flycast: soft renderer funciona (staging buffer)
- [ ] Solo un "Shutting down GLDC Backend." en el log
- [ ] `Bridge_GFX_InitSoftwareBuffer` sin warnings de allocación

### 6.4 Referencias

| Componente | Ruta |
|------------|------|
| Makroncast Bridge GFX | `src/backends/video/gfx_pvr_dc.c` |
| Makroncast SDL2-DC video | `src/backends/video/vid_sdl_dc.c` |
| Makroncast GL1 renderer | `src/client/refresh/gl1/` |
| Makroncast GLdc compat | `src/backends/video/header/qgl.h` |
| Atlas calculator | `stuff/dreamcast/others/atlas_calculator.py` |
| Reference: GLdc | `/home/daniel/Documents/projects/reference/GLdc/` |
| Reference: SDL2-DC | `/home/daniel/Documents/projects/reference/SDL2-DC/` |
| Plan GLdc original | `IA/plan-gldc.md` |
| Plan atlas UI original | `IA/archivado/UI_ATLAS_PLAN.md` |
| Plan memory islands | `IA/plan-memory-islands.md` |

---

> **Documentos relacionados:**
> - `IA/plan-gldc.md` — Plan original de integración GLdc (reemplazado parcialmente por este documento)
> - `IA/archivado/UI_ATLAS_PLAN.md` — Plan atlas UI (referencia de diseño)
> - `IA/archivado/TODO-1.md` — Histórico bugs GLdc, crash R_Bind
> - `IA/archivado/TODO-2.md` — `.dt` loader, formatos textura
