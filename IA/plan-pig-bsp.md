# Plan de Despiece — BSP Lightmap Slimming (Operación "Pig BSP")

Objetivo: Reducir drásticamente el uso de **RAM** de los mapas `.bsp` de Quake 2
en Dreamcast mediante downsampling de lightmaps pre-bakeado + parche mínimo en el engine.

---

## Índice

1. [El Problema: Anatomía de un BSP](#1-el-problema-anatomía-de-un-bsp)
2. [Formato BSP IBSP v38](#2-formato-bsp-ibsp-v38)
3. [ATENCIÓN: Por qué "cero cambios en engine" no funciona](#3-atención-por-qué-cero-cambios-en-engine-no-funciona)
4. [Estrategia: Script + Engine + .xbsp](#4-estrategia-script--engine--xbsp)
5. [Fase 1: Script cook_bsp.py](#5-fase-1-script-cook_bsppy)
6. [Fase 2: Engine — Carga de .xbsp](#6-fase-2-engine--carga-de-xbsp)
7. [Fase 3: Engine — R_BuildLightMap con stride](#7-fase-3-engine--r_buildlightmap-con-stride)
8. [Evaluación de Impacto](#8-evaluación-de-impacto)
9. [Integración con Makroncast](#9-integración-con-makroncast)
10. [Referencias](#10-referencias)

---

## 1. El Problema: Anatomía de un BSP

### 1.1 Distribución típica de pesos

En un BSP de Quake 2 (~1-8 MB), los lumps pesan así:

| Lump | Nombre | % típico | Naturaleza |
|------|--------|----------|------------|
| 7 | `LUMP_LIGHTING` | **50-80%** | ✅ PODEABLE — datos de luz precalculada |
| 3 | `LUMP_VISIBILITY` | 5-15% | ❌ No tocar — crítico para rendimiento DC |
| 0 | `LUMP_ENTITIES` | 1-3% | ❌ Marginal |
| 1,2,4,5,6,8-18 | Geometría, planos, nodos, caras, aristas | 15-30% | ❌ No tocar — rompe navegación BSP |
| 6 | `LUMP_FACES` (dface_t) | 2-5% | ⚠️ Hay que **recalcular** lightofs si se modifica L7 |

### 1.2 RAM vs VRAM — el problema real

| Donde | Impacto actual | Con downsizing 2× |
|-------|---------------|--------------------|
| **RAM** (Dreamcast 16 MB total) | BSP entero cargado en RAM. Luz puede ser ~4-6 MB de un BSP de 8 MB | BSP baja a ~2-3 MB → **~3-4 MB liberados** |
| **RAM** (lightmap_buffer) | 64-128 KB (atlases) | Se reduce también (atlas más compacto) |
| **VRAM** (PVR 8 MB total) | ~640 KB - 2 MB en texturas de luz | ~160 KB - 500 KB |
| **CD** (disc space) | Mapa de 8 MB | ~2-3 MB |

**El cuello de botella es RAM.** Con 16 MB totales en DC, cada MB liberado durante
la carga del BSP se traduce directamente en más espacio para texturas, sonido o niveles
más grandes.

---

## 2. Formato BSP IBSP v38

Estructura binaria definida en `yquake2/src/common/header/files.h`.

### 2.1 Cabecera (`dheader_t`)

```c
typedef struct {
    int ident;                    // 'IBSP' (0x50534249 little-endian)
    int version;                  // 38
    lump_t lumps[19];             // 19 lumps = HEADER_LUMPS
} dheader_t;                      // 8 + 19*8 = 160 bytes
```

### 2.2 Lump (`lump_t`)

```c
typedef struct {
    int fileofs, filelen;         // offset y tamaño dentro del archivo
} lump_t;                         // 8 bytes
```

### 2.3 Face (`dface_t`)

```c
#define MAXLIGHTMAPS 4
typedef struct {
    unsigned short planenum;
    short side;
    int firstedge;
    short numedges;
    short texinfo;
    byte styles[MAXLIGHTMAPS];    // hasta 4 estilos de luz por face
    int lightofs;                 // offset RELATIVO a LUMP_LIGHTING
} dface_t;                        // 20 bytes
```

### 2.4 Lightmap data layout

Cada face tiene **hasta 4 lightmaps** (uno por `style`). El número real de lightmaps
es el número de `styles[i]` distintos de 255 hasta el primer 255.

```
lightofs → [style0: RGB RGB RGB ...] [style1: RGB RGB RGB ...] ...
```

Cada lightmap mide:

```
smax = (face_extents[0] >> 4) + 1    // texels en S (16 units/texel)
tmax = (face_extents[1] >> 4) + 1    // texels en T
lightmap_bytes = smax * tmax * 3     // 3 bytes por texel (RGB24)
```

### 2.5 Constantes clave

```c
#define IDBSPHEADER  (('P'<<24)+('S'<<16)+('B'<<8)+'I')  // "IBSP" LE
#define BSPVERSION    38
#define HEADER_LUMPS  19
#define MAX_MAP_LIGHTING  0x200000   // 2 MB máximo
#define MAX_MAP_FACES     65536
#define LUMP_LIGHTING     7
#define LUMP_FACES        6
#define MAXLIGHTMAPS      4
```

---

## 3. ATENCIÓN: Por qué "cero cambios en engine" no funciona

### 3.1 El talón de Aquiles

Cuando el engine carga un BSP, enlaza las lightmaps así (`gl1_model.c:315`):

```c
out->samples = loadmodel->lightdata + lightofs;
```

Y luego en `R_BuildLightMap` (`gl1_light.c:243-247`) las lee así:

```c
smax = (surf->extents[0] >> 4) + 1;  // ← CALCULADO DE LA GEOMETRÍA
tmax = (surf->extents[1] >> 4) + 1;
size = smax * tmax;
// ...
for (i = 0; i < size; i++, bl += 3) {
    bl[0] = lightmap[i * 3 + 0];     // ← LEE size*3 bytes del BSP
    bl[1] = lightmap[i * 3 + 1];
    bl[2] = lightmap[i * 3 + 2];
}
```

**El engine lee exactamente `smax * tmax * 3` bytes de `surf->samples`.**
`smax` y `tmax` se calculan desde los **extents de la geometría** (que no se modifican),
no desde el tamaño de los datos en `LUMP_LIGHTING`.

Consecuencia: **no podemos simplemente encoger LUMP_LIGHTING en el BSP** porque el engine
leería más allá de los datos → corrupción o crash.

### 3.2 La solución: dos cambios coordinados

Para que funcione, necesitamos dos cosas:

1. **Script**: generar un BSP con LUMP_LIGHTING más chico (downsampled)
2. **Engine**: en `R_BuildLightMap`, usar un stride de lectura menor al tamaño del atlas

Pero además, para no perder los BSPs originales, usamos una **extensión alternativa**.

---

## 4. Estrategia: Script + Engine + .xbsp

### 4.1 Formato .xbsp

- Extensión `.xbsp` (XBSP = e**X**perimental/compact BSP)
- Es un BSP IBSP v38 **perfectamente válido** — misma cabecera, mismos lumps
- Solo cambia: `LUMP_LIGHTING` con lightmaps downsampled + `LUMP_FACES` con `lightofs` actualizados
- El engine lo carga de forma idéntica a un `.bsp` — no necesita saber que es distinto
- Funciona en **PC y Dreamcast** por igual (el .xbsp no tiene plataforma asociada)

```
maps/q2dm1.bsp   → 3.2 MB  (original, calidad completa)
maps/q2dm1.xbsp  → 800 KB  (lightmaps a ½ res, compatible con ambos)
```

### 4.2 Principio de resolución

El engine primero intenta cargar `nombre.xbsp`; si no existe, carga `nombre.bsp`:

```
Mod_BeginRegistration("q2dm1")
  → ¿existe maps/q2dm1.xbsp?  → SÍ  → carga q2dm1.xbsp
  → ¿existe maps/q2dm1.xbsp?  → NO  → carga q2dm1.bsp
```

En PC el desarrollador puede tener ambos: .bsp para calidad total (testing) y .xbsp
para vista previa aproximada de cómo se ve en DC. En DC solo se distribuye el .xbsp.

### 4.3 Las 3 fases

| Fase | Qué | Archivos tocados | Líneas |
|------|-----|------------------|--------|
| **1** | Script: genera `.xbsp` desde `.bsp` | `stuff/.../cook_bsp.py` (nuevo) | ~200 |
| **2** | Engine: carga `.xbsp` con fallback a `.bsp` | `src/client/refresh/r_model.c` | ~10 |
| **3** | Engine: `R_BuildLightMap` lee con stride | `src/client/refresh/gl1/gl1_light.c` (+ soft) | ~30 |

### 4.4 Flujo de datos

```
[Original .bsp]                              [XBSP .xbsp]
  LUMP_LIGHTING: 4 MB                          LUMP_LIGHTING: 1 MB
  LUMP_FACES: lightofs apunta a 4 MB           LUMP_FACES: lightofs apunta a 1 MB
                                                        
         │ cook --bsp downsample                        │
         └──────────────────────────►                    │
                                                        │
         Engine carga el archivo (xBSP o BSP)            │
         │                                               │
         ▼                                               ▼
  Mod_LoadLighting → lightdata = 4 MB        lightdata = 1 MB  ✅ AHORRO RAM
         │                                               │
         ▼                                               ▼
  Mod_LoadFaces → surf->samples = ptr       surf->samples = ptr
         │                                               │
         ▼                                               ▼
  LM_CreateSurfaceLightmap → alloc atlas     alloc atlas (mismo smax/tmax)
         │                                               │
         ▼                                               ▼
  R_BuildLightMap → lee smax*tmax*3 bytes   lee (smax/2)*(tmax/2)*3 bytes
                     del BSP                  del BSP, expande a smax*tmax
                                              con nearest-neighbor en el atlas
```

---

## 5. Fase 1: Script cook_bsp.py

### 5.1 Lenguaje y ubicación

- **Lenguaje:** Python 3 (stdlib, solo `struct`)
- **Ruta:** `stuff/dreamcast/tools/python/cook_bsp.py`
- **CLI:** `./mkdc cook --bsp`

### 5.2 Pseudocódigo

```python
def generate_xbsp(input_bsp, output_xbsp, factor=2):
    """Genera un .xbsp con lightmaps downsampled + lightofs actualizados."""

    data = read(input_bsp)

    # Parsear cabecera IBSP v38
    ident, version = struct.unpack('<ii', data[0:8])
    assert ident == 0x50534249  # "IBSP"
    assert version == 38

    lumps = []
    for i in range(19):
        ofs, len = struct.unpack('<ii', data[8 + i*8 : 8 + (i+1)*8])
        lumps.append({'fileofs': ofs, 'filelen': len})

    # Leer LUMP_FACES y LUMP_LIGHTING
    faces_raw = data[lumps[6]['fileofs'] : lumps[6]['fileofs'] + lumps[6]['filelen']]
    lighting_data = bytearray(data[lumps[7]['fileofs'] : lumps[7]['fileofs'] + lumps[7]['filelen']])

    # Procesar cada face: calcular smax/tmax desde geometría y downsamplear
    new_lighting = bytearray()
    new_lightofs_map = []  # mapeo: índice de face → nuevo lightofs

    for face_idx in range(len(faces_raw) // 20):
        f = struct.unpack('<Hhihh4bxi', faces_raw[face_idx*20 : (face_idx+1)*20])
        # f = (planenum, side, firstedge, numedges, texinfo,
        #      style0, style1, style2, style3, pad, lightofs)

        styles = [f[5], f[6], f[7], f[8]]
        lightofs = f[10]

        if lightofs == -1:
            new_lightofs_map.append(-1)
            continue

        # Calcular smax, tmax desde la geometría de la face
        smax, tmax = calc_lightmap_size(data, lumps, face_idx, f)

        # Primer estilo: guardar el nuevo offset
        new_lightofs_map.append(len(new_lighting))

        # Downsamplear cada estilo
        for style_idx, style in enumerate(styles):
            if style == 255:
                break
            old_off = lightofs + style_idx * smax * tmax * 3
            old_lm = lighting_data[old_off : old_off + smax * tmax * 3]
            new_lm = box_filter_downsample(old_lm, smax, tmax, factor)
            new_lighting.extend(new_lm)

    # Reconstruir LUMP_FACES con lightofs actualizados
    new_faces = bytearray()
    for face_idx in range(len(faces_raw) // 20):
        f = struct.unpack('<Hhihh4bxi', faces_raw[face_idx*20 : (face_idx+1)*20])
        new_faces += struct.pack('<Hhihh4bxi',
            f[0], f[1], f[2], f[3], f[4],
            f[5], f[6], f[7], f[8], new_lightofs_map[face_idx])

    # Reconstruir BSP completo: cabecera + todos los lumps (FACES y LIGHTING actualizados)
    rebuild_bsp(output_xbsp, data, lumps, new_faces, new_lighting)
```

### 5.3 Box Filter

```python
def box_filter_downsample(rgb24_data, src_w, src_h, factor=2):
    """Downsample RGB24 lightmap por factor usando box filter 2×2."""
    dst_w = max(1, src_w // factor)
    dst_h = max(1, src_h // factor)
    result = bytearray(dst_w * dst_h * 3)

    for dy in range(dst_h):
        for dx in range(dst_w):
            r, g, b, n = 0, 0, 0, 0
            for sy in range(factor):
                for sx in range(factor):
                    ix, iy = dx * factor + sx, dy * factor + sy
                    if ix < src_w and iy < src_h:
                        i = (iy * src_w + ix) * 3
                        r += rgb24_data[i]
                        g += rgb24_data[i+1]
                        b += rgb24_data[i+2]
                        n += 1
            o = (dy * dst_w + dx) * 3
            result[o] = r // n
            result[o+1] = g // n
            result[o+2] = b // n
    return result
```

### 5.4 Obtención de lightmap size por face

`dface_t` no almacena extents. Hay que calcularlos desde la geometría:

```python
def calc_lightmap_size(data, lumps, face_idx, face):
    """Calcula smax, tmax para una face reconstruyendo extents desde geometría."""
    v_lump = lumps[2]   # dvertex_t (12 bytes: float[3])
    e_lump = lumps[11]  # dedge_t (4 bytes: ushort[2])
    se_lump = lumps[12] # int[] — surfedges
    ti_lump = lumps[5]  # texinfo_t (40 bytes)

    texinfo_idx = face[4]
    vecs = struct.unpack('<8f', data[ti_lump['fileofs'] + texinfo_idx * 40 :
                                     ti_lump['fileofs'] + texinfo_idx * 40 + 32])

    min_s = min_t = float('inf')
    max_s = max_t = float('-inf')

    firstedge, numedges = face[2], face[3]

    for i in range(numedges):
        se_off = se_lump['fileofs'] + (firstedge + i) * 4
        se_idx = struct.unpack('<i', data[se_off : se_off + 4])[0]
        vert_idx = struct.unpack('<H', data[e_lump['fileofs'] +
            (se_idx * 4 if se_idx >= 0 else (-se_idx) * 4 + 2) : ...])[0]

        v_off = v_lump['fileofs'] + vert_idx * 12
        v = struct.unpack('<fff', data[v_off : v_off + 12])

        s = v[0]*vecs[0] + v[1]*vecs[1] + v[2]*vecs[2] + vecs[3]
        t = v[0]*vecs[4] + v[1]*vecs[5] + v[2]*vecs[6] + vecs[7]
        min_s, max_s = min(min_s, s), max(max_s, s)
        min_t, max_t = min(min_t, t), max(max_t, t)

    ext_s = int((max_s - min_s + 15) // 16 * 16)
    ext_t = int((max_t - min_t + 15) // 16 * 16)
    return (ext_s >> 4) + 1, (ext_t >> 4) + 1
```

### 5.5 Interfaz CLI

```bash
# Generar .xbsp para un solo mapa (factor 2 = lightmap a ½ res)
./mkdc cook --bsp maps/q2dm1

# Lo mismo pero con --dir para procesar staging completo
./mkdc cook --bsp --dir staging/maps/

# Factor 4 (más agresivo, menos calidad)
./mkdc cook --bsp --factor 4

# Solo info, sin modificar
./mkdc cook --bsp --info maps/q2dm1.bsp

# Dry-run: muestra estadísticas de ahorro
./mkdc cook --bsp --dry-run
```

---

## 6. Fase 2: Engine — Carga de .xbsp

### 6.1 Punto de inyección

En `src/client/refresh/r_model.c:228`:

```c
Com_sprintf(fullname, sizeof(fullname), "maps/%s.bsp", model);
```

### 6.2 Cambio

```c
// maps.c  (dentro de Mod_BeginRegistration o Mod_ForName)
char xbspname[MAX_QPATH];
Com_sprintf(xbspname, sizeof(xbspname), "maps/%s.xbsp", model);

// Intentar .xbsp primero (lightmaps optimizadas)
if (FS_LoadFile(xbspname, NULL) != -1)  // ¿existe?
    Com_sprintf(fullname, sizeof(fullname), "maps/%s.xbsp", model);
else
    Com_sprintf(fullname, sizeof(fullname), "maps/%s.bsp", model);
```

`FS_LoadFile` con `NULL` como segundo parámetro solo verifica existencia
sin cargar el archivo a memoria.

### 6.3 Comportamiento resultante

| Escenario | .xbsp presente | .bsp presente | Archivo cargado |
|-----------|----------------|---------------|-----------------|
| PC dev | Sí | Sí | `.xbsp` (vista previa DC) |
| PC dev | No | Sí | `.bsp` (calidad completa) |
| DC build | Sí | No | `.xbsp` (ligero) |
| DC build | No | Sí | `.bsp` (original, para debug) |

**Ambos son BSP IBSP v38 perfectamente válidos.** El engine los carga exactamente igual.

---

## 7. Fase 3: Engine — R_BuildLightMap con stride

### 7.1 El problema

`R_BuildLightMap` en `gl1_light.c` lee `smax * tmax * 3` bytes del BSP.
En el `.xbsp` los datos son más chicos (ej: 8×8 en vez de 16×16).
Hay que leer menos bytes y expandir al tamaño del atlas.

### 7.2 La solución

Añadir un factor de escala global (cvar o define para DC):

```c
// gl1_light.c — R_BuildLightMap

int lm_scale = 2;  // 1 = normal, 2 = half, 4 = quarter
                    // En DC: fijo a 2. En PC: según cvar o 1.

smax = (surf->extents[0] >> 4) + 1;
tmax = (surf->extents[1] >> 4) + 1;

int smax_read = (smax + lm_scale - 1) / lm_scale;
int tmax_read = (tmax + lm_scale - 1) / lm_scale;
int size_read = smax_read * tmax_read;

// ... (cálculo de scale desde lightstyles, igual que antes) ...

// Leer la lightmap downsampled del BSP
if (lm_scale == 1) {
    // Path original: leer uno a uno
    for (i = 0; i < size; i++, bl += 3) {
        bl[0] = lightmap[i * 3 + 0];
        bl[1] = lightmap[i * 3 + 1];
        bl[2] = lightmap[i * 3 + 2];
    }
} else {
    // Path downsampled: leer size_read texels y expandir con nearest-neighbor
    for (ty = 0; ty < tmax; ty++) {
        for (tx = 0; tx < smax; tx++) {
            int src_x = tx / lm_scale;
            int src_y = ty / lm_scale;
            int src_i = (src_y * smax_read + src_x) * 3;
            bl[0] = lightmap[src_i + 0];
            bl[1] = lightmap[src_i + 1];
            bl[2] = lightmap[src_i + 2];
            bl += 3;
        }
    }
}
```

### 7.3 Misma lógica para Software Renderer

En `sw_light.c`:

```c
// sw_light.c — R_BuildLightMap (software)

int lm_scale = 2;

if (lm_scale == 1) {
    // Path original
    for (i = 0; i < size; i++, lightmap += 3) {
        *lightmap++ = ...; // lógica existente
    }
} else {
    // Path downsampled con nearest-neighbor expand
    // Misma estructura que GL1
}
```

### 7.4 ¿Cvar o fixed?

Para simplificar:

| Plataforma | lm_scale | Cómo se define |
|------------|----------|----------------|
| Dreamcast | **2** (fijo) | `#ifdef PLATFORM_DC #define LM_SCALE 2` |
| PC con .xbsp | **2** (desde script) | Se puede hardcodear o leer del nombre del archivo |
| PC normal | **1** | `.bsp` original sin .xbsp presente |

**No necesita cvar.** Si el engine cargó un `.xbsp`, el factor de escala se sabe
porque el script siempre usa el mismo factor (2). Se puede dejar fijo o detectar
por extensión.

---

## 8. Evaluación de Impacto

### 8.1 Ahorro de RAM por factor

| Factor | Res. lightmap | Ahorro en LUMP_LIGHTING | BSP típico 8 MB → |
|--------|---------------|------------------------|-------------------|
| 1 (sin cambio) | 16×16 | 0% | 8 MB |
| **2** (½) | 8×8 | **75%** | **~2.8 MB** |
| 4 (¼) | 4×4 | 93.75% | ~1.2 MB |

Factor **2** es el sweet spot: 75% menos luz, el bilinear filter del PVR disimula.

### 8.2 Calidad visual

- **Factor 2:** Prácticamente indistinguible en la mayoría de superficies con bilinear filtering
- **Factor 4:** Notorio en bordes de sombra. Aceptable para mapas muy grandes

### 8.3 Tiempo de procesamiento

BSP de 8 MB con ~5000 faces: `< 1 segundo` en PC moderno (Python puro).

### 8.4 Comparativa: offline vs solo engine

| Aspecto | Script + Engine (este plan) | Solo engine runtime |
|---------|----------------------------|---------------------|
| **Ahorro RAM** | ✅ Sí — BSP más chico al cargar | ❌ BSP se carga completo |
| **Ahorro VRAM** | ✅ Sí — atlas más compacto | ✅ Similar |
| **Riesgo** | Medio (2 cambios pequeños) | Medio (1 cambio, más complejo) |
| **Funciona en Soft** | ✅ Sí | ❌ Solo GL1 |
| **Funciona en PC** | ✅ Sí | ❌ Solo DC |
| **Original intacto** | ✅ .xbsp separado | ❌ Modifica BSP |
| **Complejidad total** | ~240 líneas (script+engine) | ~100 líneas (engine solo, sin ahorro RAM) |

---

## 9. Integración con Makroncast

### 9.1 Comando: `./mkdc cook --bsp`

```bash
./mkdc cook --bsp                       # downsample default factor 2
./mkdc cook --bsp --factor 4            # downsample más agresivo
./mkdc cook --bsp --info maps/q2dm1.bsp # estadísticas
./mkdc cook --bsp --dry-run             # simular sin escribir
```

### 9.2 Flujo de build para CDI

```bash
./mkdc sync --bsp                   # copia .bsp originales a staging/
./mkdc cook --bsp                   # genera .xbsp en staging/
./mkdc cdi                          # empaqueta CDI (solo .xbsp)
```

### 9.3 Salida del script

- **Entrada:** `staging/maps/q2dm1.bsp` (3.2 MB)
- **Salida:** `staging/maps/q2dm1.xbsp` (800 KB)
- El `.bsp` original **no se modifica**

### 9.4 Ubicación

```
stuff/dreamcast/tools/python/cook_bsp.py    # Script
```

Integrado en el dispatcher de `mkdc` como `cmd_cook_bsp`.

### 9.5 Dependencias

- Python 3 (stdlib)
- Solo `struct` para binarios — cero librerías externas

---

## 10. Referencias

### Código del engine

| Archivo | Línea | Contenido |
|---------|-------|-----------|
| `yquake2/src/common/header/files.h` | 232-421 | `dheader_t`, `lump_t`, `dface_t`, constantes BSP |
| `src/client/refresh/r_model.c` | 228 | Punto donde se construye el path del BSP (Fase 2) |
| `src/client/refresh/gl1/gl1_light.c` | 227-307 | `R_BuildLightMap` — lee lightmaps del BSP (Fase 3) |
| `src/client/refresh/soft/sw_light.c` | 233-270 | `R_BuildLightMap` software (Fase 3) |
| `src/client/refresh/gl1/gl1_model.c` | 299-315 | `Mod_LoadFaces` — asigna `surf->samples` |

### Documentos relacionados

| Archivo | Contenido |
|---------|-----------|
| `IA/plan-gldc.md` | Análisis GLdc, VRAM, init |
| `IA/archivado/TODO-1.md` | Histórico bugs RAM DC |
| `IA/archivado/TEXTURE_OPTIMIZATION_PLAN.md` | VQ, PVR |

---

## Apéndice A: Verificación

- [ ] Script genera `.xbsp` con cabecera IBSP v38 válida
- [ ] `lightofs` en todas las faces apuntan dentro del nuevo `LUMP_LIGHTING`
- [ ] PC carga `.xbsp` correctamente en GL1 y Soft
- [ ] DC carga `.xbsp` correctamente en GLdc
- [ ] Factor 2 visualmente aceptable en superficie con bilinear filtering
- [ ] Sin `.xbsp`, el engine carga `.bsp` original sin cambios
- [ ] CDI con solo `.xbsp` arranca y carga mapas

## Apéndice B: Optimizaciones futuras (Post-MVP)

### B.1 Paletización de lightmaps
RGB24 → 8-bit paleta (1 byte/pixel + LUT 256 colores). Requiere `r_palettedtexture 1`
en engine y GLdc (`GL_SHARED_TEXTURE_PALETTE_8_KOS`). Ahorro adicional ~66%.

### B.2 Cuantización de color
RGB24 → RGB565 (2 bytes/pixel). Menos calidad, más ahorro. Útil si no se usa paletización.

### B.3 Compresión VQ por plataforma
```bash
./mkdc cook --bsp dc          # lightmaps → PVR VQ (GL_COMPRESSED_ARGB_4444_VQ_TWID_KOS)
./mkdc cook --bsp pc          # lightmaps → DDS DXT (BC1/BC3)
```
⏳ Pendiente. Requiere modificar `Mod_LoadLighting` y `R_BuildLightMap` para
detectar formato comprimido. Rompe compatibilidad con Software Renderer.

### B.4 Detección automática de factor
Script que mida RAM disponible y elija el factor. No esencial para pre-bakeado offline
(se generan .xbsp con factor fijo).
