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


### 4.5 ⚠️ ADVERTENCIA: Fases 2 y 3 son un cambio atómico

Las fases **2 y 3 deben aplicarse juntas**. No tiene sentido aplicar una sin la otra:

| Fases aplicadas | Resultado |
|----------------|-----------|
| Solo Fase 2 (cargar .xbsp) | Engine lee `smax*tmax*3` bytes de datos que miden `(smax/2)*(tmax/2)*3` → **overrun de lectura, crash garantizado** |
| Solo Fase 3 (stride en R_BuildLightMap) | Con `.bsp` original, stride=2 salta texels → luz se ve a la mitad de resolución sin ahorrar RAM |
| **Fase 2 + 3 juntas** | ✅ .xbsp con datos chicos, engine lee stride correcto, ahorra RAM + VRAM |

El script (Fase 1) es independiente: se puede ejecutar sin las fases 2 y 3,
y los .xbsp generados son BSPs válidos. Pero para que el engine los cargue
correctamente se necesitan las fases 2+3 como un solo cambio atómico.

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

### 5.3 Reconstrucción del BSP (`rebuild_bsp`)

Esta es la función más delicada del script. Re-ensambla el archivo .xbsp
copiando lumps no modificados byte a byte y reubicando FACES y LIGHTING:

```python
def rebuild_bsp(output_path, orig_data, lumps, new_faces, new_lighting):
    """Reconstruye el BSP con LUMP_FACES y LUMP_LIGHTING reemplazados,
    compactando el archivo para eliminar huecos dejados por los lumps viejos."""

    # Estrategia: copiar lumps no modificados tal cual, y al final
    # colocar los dos lumps nuevos (FACES y LIGHTING).
    # Luego actualizar todos los fileofs/filelen en la cabecera.

    result = bytearray()

    # --- 1. Copiar cabecera original (la iremos parchando al final) ---
    result.extend(orig_data[0:160])  # dheader_t

    # --- 2. Copiar lumps no modificados en orden (0-5, 8-18) ---
    #    Saltamos LUMP_FACES (6) y LUMP_LIGHTING (7) que van a ser reemplazados
    modified = {6, 7}

    for lump_idx in range(19):
        if lump_idx in modified:
            continue

        lump_data = orig_data[lumps[lump_idx]['fileofs']:
                              lumps[lump_idx]['fileofs'] + lumps[lump_idx]['filelen']]
        lumps[lump_idx]['fileofs'] = len(result)  # nueva posición
        result.extend(lump_data)

    # --- 3. Escribir LUMP_FACES actualizado ---
    lumps[6]['fileofs'] = len(result)
    lumps[6]['filelen'] = len(new_faces)
    result.extend(new_faces)

    # --- 4. Escribir LUMP_LIGHTING downsampled ---
    lumps[7]['fileofs'] = len(result)
    lumps[7]['filelen'] = len(new_lighting)
    result.extend(new_lighting)

    # --- 5. Parchar cabecera con los nuevos offsets ---
    for i in range(19):
        # lump_t: int fileofs, int filelen (8 bytes cada uno)
        struct.pack_into('<ii', result, 8 + i * 8,
                         lumps[i]['fileofs'], lumps[i]['filelen'])

    # --- 6. Escribir archivo ---
    with open(output_path, 'wb') as f:
        f.write(result)
```

El orden de los lumps en el archivo final es:

```
[Cabecera 160B]
[Lump 0: Entities]       (sin cambios)
[Lump 1: Planes]         (sin cambios)
[Lump 2: Vertexes]       (sin cambios)
...
[Lump 5: Texinfo]        (sin cambios)
[Lump 6: FACES]          (¡NUEVO! lightofs actualizados)
[Lump 7: LIGHTING]       (¡NUEVO! datos downsampled)
[Lump 8: Leafs]          (sin cambios)
...
[Lump 18: Areaportals]   (sin cambios)
```

Nota: no es necesario preservar el orden numérico de lumps en el archivo,
pero hacerlo facilita el debugging con herramientas como `bspinfo`.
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

### 5.4 Obtención de lightmap size por face — fórmula directa (UV projection)

El tamaño de cada lightmap se calcula proyectando los vértices de la face al
espacio de textura usando `bsp_texinfo`, y aplicando la fórmula del grid de 16
unidades. Esto está documentado en el [BSP spec de Max McGuire](../BSP.spec.md#lightmap-lump)
y confirmado en la práctica por [GLToy (blogspot.txt)](../blogspot.txt) que
implementa el mismo cálculo y advierte que en algunos mapas el tamaño puede
exceder 16x16 (el máximo teórico del compilador).

**Edge case importante:** aunque el compilador BSP (qrad) busca que las lightmaps
no superen 16×16, en la práctica algunas faces pueden tener lightmaps más grandes
(especialmente con texturas aplicadas en ángulos no alineados). El script debe
manejar tamaños arbitrarios sin asumir 16×16 como tope.

```python
def calc_lightmap_size(data, lumps, face):
    """Calcula smax, tmax para una face usando UV projection (BSP spec).

    Fórmula (sección Lightmap Lump):
      lightmap_w = ceil(max_u / 16) - floor(min_u / 16) + 1
      lightmap_h = ceil(max_v / 16) - floor(min_v / 16) + 1

    donde u, v se derivan del texinfo:
      u = vx * u_axis.x + vy * u_axis.y + vz * u_axis.z + u_offset
      v = vx * v_axis.x + vy * v_axis.y + vz * v_axis.z + v_offset
    """
    from math import ceil, floor

    # Leer texinfo de la face (lump 5: bsp_texinfo = 76 bytes c/u)
    ti_lump  = lumps[5]
    ti_idx   = face[4]          # face.texture_info
    ti_off   = ti_lump['fileofs'] + ti_idx * 76
    # texinfo layout: u_axis(12) + u_off(4) + v_axis(12) + v_off(4) + ... = 76
    ux, uy, uz, uo, vx, vy, vz, vo = struct.unpack('<8f', data[ti_off:ti_off+32])

    # Leer vértices via surfedges + edges (lumps 12 y 11)
    se_lump = lumps[12]   # int32[]
    e_lump  = lumps[11]   # dedge_t: uint16[2]
    v_lump  = lumps[2]    # dvertex_t: float[3]

    firstedge, numedges = face[2], face[3]

    min_u = float('inf')
    max_u = float('-inf')
    min_v = float('inf')
    max_v = float('-inf')

    for i in range(numedges):
        se_off = se_lump['fileofs'] + (firstedge + i) * 4
        se_idx = struct.unpack('<i', data[se_off:se_off+4])[0]

        e_abs  = abs(se_idx)
        e_off  = e_lump['fileofs'] + e_abs * 4
        v0, v1 = struct.unpack('<HH', data[e_off:e_off+4])
        vert_idx = v0 if se_idx >= 0 else v1  # winding

        v_off = v_lump['fileofs'] + vert_idx * 12
        vx_, vy_, vz_ = struct.unpack('<fff', data[v_off:v_off+12])

        u = vx_ * ux + vy_ * uy + vz_ * uz + uo
        v = vx_ * vx + vy_ * vy + vz_ * vz + vo

        if u < min_u: min_u = u
        if u > max_u: max_u = u
        if v < min_v: min_v = v
        if v > max_v: max_v = v

    smax = int(ceil(max_u / 16.0) - floor(min_u / 16.0) + 1)
    tmax = int(ceil(max_v / 16.0) - floor(min_v / 16.0) + 1)
    return smax, tmax
```

### 5.6 Incremental build: no regenerar si .xbsp está al día

Para builds iterativos (test → modificar mapa → rebuild), el script debe
saltar archivos que ya están procesados si el .xbsp es más nuevo que el .bsp:

```python
def needs_rebuild(bsp_path, xbsp_path):
    """Devuelve True si el .xbsp debe regenerarse."""
    if not os.path.exists(xbsp_path):
        return True
    bsp_mtime = os.path.getmtime(bsp_path)
    xbsp_mtime = os.path.getmtime(xbsp_path)
    return xbsp_mtime < bsp_mtime  # .xbsp es más viejo que .bsp
```

En la CLI:

```bash
./mkdc cook --bsp --dir staging/maps/   # salta .xbps que ya están al día
./mkdc cook --bsp --dir staging/maps/ --force  # regenera todos
```

### 5.7 Nota sobre múltiples estilos de lightmap

Quake 2 soporta hasta 4 estilos de luz por face (style-based animation como
luces parpadeantes). Cada estilo es una lightmap independiente del mismo
tamaño `smax × tmax`. En el BSP están empaquetadas contiguas:

```
lightofs → [style0: RGB...] [style1: RGB...] [style2: RGB...] [style3: RGB...]
```

El script downsamplea **cada estilo individualmente** y los empaqueta en el
mismo orden. El engine parcheado (Fase 3) avanza entre estilos usando
`size_read * 3` bytes en vez de `size * 3`.

**Condición crítica:** el script y el engine deben usar el mismo `smax_read/tmax_read`.
Si el script downsamplea con factor 2 y el engine lee con stride 2, funciona.
Si hay discrepancia → corrupción.

### 5.8 Interfaz CLI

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

## 6. Engine: Cambio combinado (Fases 2 + 3)

⚠️ **ATÓMICO**: Estos dos cambios deben aplicarse juntos.
Ver sección 4.5.

### 6.1 Fase 2: Carga de .xbsp con fallback a .bsp

**Archivo:** `src/client/refresh/r_model.c` (o donde esté `Mod_BeginRegistration`)

**Punto de inyección** (línea 228 actual):
```c
Com_sprintf(fullname, sizeof(fullname), "maps/%s.bsp", model);
```

**Código reemplazado:**
```c
// Intentar .xbsp primero (lightmaps optimizadas para DC/PC)
// Nota: NO usar FS_LoadFile(name, NULL) para verificar existencia porque
// algunas implementaciones intentan escribir en NULL y crashean.
// En su lugar, usar FS_FOpenFile (si existe) o intentar FS_LoadFile directo.
{
    char xbspname[MAX_QPATH];
    Com_sprintf(xbspname, sizeof(xbspname), "maps/%s.xbsp", model);

    // FS_LoadFile devuelve -1 si el archivo no existe,
    // o el tamaño si existe (cargándolo a la vez si passamos buffer!=NULL).
    // Para solo verificar existencia sin cargar: intentar abrir con FS_FOpenFile.
    int xbsp_found = FS_FOpenFile(xbspname, NULL);  // > 0 si existe, -1 si no

    if (xbsp_found != -1) {
        Com_sprintf(fullname, sizeof(fullname), "maps/%s.xbsp", model);
    }
}
```

**Comportamiento resultante:**

| Escenario | `.xbsp` presente | `.bsp` presente | Archivo cargado |
|-----------|----------------|-----------------|-----------------|
| PC dev | Sí | Sí | `.xbsp` (vista previa DC) |
| PC dev | No | Sí | `.bsp` (calidad completa) |
| DC build | Sí | No (o sí) | `.xbsp` (ligero) |
| DC build | No | Sí | `.bsp` (original, debug) |

**Ambos son BSP IBSP v38 perfectamente válidos.** El engine los carga exactamente igual.

### 6.2 Fase 3: R_BuildLightMap con stride

**Archivos:** `src/client/refresh/gl1/gl1_light.c` y `src/client/refresh/soft/sw_light.c`

**Problema:** `R_BuildLightMap` lee `smax * tmax * 3` bytes del BSP.
En `.xbsp` los datos son más chicos (ej: 8×8 en vez de 16×16).
Hay que leer menos bytes y expandir al tamaño del atlas con nearest-neighbor.

**Solución — detección por extensión del archivo cargado:**

En lugar de `#ifdef PLATFORM_DC` (que no funcionaría en PC con .xbsp),
se detecta dinámicamente si el archivo cargado es `.xbsp`:

```c
// Al inicio de la carga del modelo, guardar si es .xbsp
// (esto se hace en Mod_LoadFaces o Mod_ForName)
loadmodel->is_xbsp = (strstr(name, ".xbsp") != NULL);
```

Luego en `R_BuildLightMap`:

```c
// gl1_light.c — R_BuildLightMap

// factor de escala: 1 para .bsp original, 2 para .xbsp
int lm_scale = 1;
if (r_worldmodel && r_worldmodel->is_xbsp) {
    lm_scale = 2;
} else if (surf && surf->texinfo && surf->texinfo->image &&
           strstr(surf->texinfo->image->name, ".xbsp")) {
    lm_scale = 2;  // fallback por nombre de textura
}

smax = (surf->extents[0] >> 4) + 1;
tmax = (surf->extents[1] >> 4) + 1;

// Tamaño real de los datos en el .xbsp
int smax_read = (smax + lm_scale - 1) / lm_scale;
int tmax_read = (tmax + lm_scale - 1) / lm_scale;
int size_read = smax_read * tmax_read;

// lightmap apunta a surf->samples (dentro de LUMP_LIGHTING)
// size_read es la cantidad REAL de texels disponibles

if (lm_scale == 1) {
    // PATH ORIGINAL: sin cambios, un texel por iteración
    for (i = 0; i < size; i++, bl += 3) {
        bl[0] = lightmap[i * 3 + 0];
        bl[1] = lightmap[i * 3 + 1];
        bl[2] = lightmap[i * 3 + 2];
    }
} else {
    // PATH XBSP: leer size_read texels, expandir con nearest-neighbor
    // para llenar size texels en el atlas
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

// Para estilos múltiples: avanzar lightmap por size_read * 3 bytes,
// NO por size * 3 (que es lo que hace el código original).
// Esto es crítico: cada estilo subsiguiente debe empezar donde terminó
// el anterior en el .xbsp, no en el .bsp.
// En el path xbsp, lightmap += size_read * 3; (se salta los datos reales)
// En el path original, lightmap += size * 3; (sin cambio)
if (lm_scale > 1) {
    // Ajustar para el siguiente estilo (maps loop)
    // La variable lightmap se usa en el loop de maps (múltiples estilos).
    // En el código original, lightmap += size * 3 avanza al siguiente estilo.
    // Con .xbsp, debe avanzar size_read * 3.
    // Esto se maneja reemplazando el lightmap += size * 3 post-loop
    // con: lightmap += (lm_scale > 1 ? size_read : size) * 3;
}
```

#### 6.2.1 Software Renderer

La `R_BuildLightMap` del software renderer (`sw_light.c`) tiene una firma
diferente: recibe `drawsurf_t*` (no `msurface_t*`), y lee los lightmap samples
directamente del drawsurf. La lógica de stride para expandir nearest-neighbor
es la misma, pero hay que adaptarla a la estructura de `drawsurf_t`.

**El soft renderer es compatible con .xbsp** siempre que:
1. `drawsurf->samples` apunte correctamente a los datos downsampled
2. `drawsurf->smax` / `drawsurf->tmax` se usen como base para stride
3. La expansión nearest-neighbor se aplique en el mismo bucle

Si la implementación en soft es demasiado compleja, se puede dejar como
**GL1-only** inicialmente y documentar el soft como no compatible con .xbsp.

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

### Especificaciones BSP

| Archivo | Contenido |
|---------|-----------|
| `BSP.spec.md` (raíz) | BSP spec de Max McGuire (flipcode 2000): structs, tamaños, UV projection, lightmap size |
| `blogspot.txt` (raíz) | Post de GLToy: implementación práctica del loader, edge cases en lightmap size (>16×16), UV adjustment con half-texel (+8) |
| `yquake2/src/common/header/files.h:232-421` | Implementación de referencia en C (`dheader_t`, `dface_t`, `texinfo_t`) |

### Documentos relacionados

| Archivo | Contenido |
|---------|-----------|
| `IA/plan-gldc.md` | Análisis GLdc, VRAM, init |
| `IA/archivado/TODO-1.md` | Histórico bugs RAM DC |
| `IA/archivado/TEXTURE_OPTIMIZATION_PLAN.md` | VQ, PVR |

---

## Apéndice A: Implementación paso a paso (orden recomendado)

1. **Script primero**: implementar `cook_bsp.py` y generar .xbsp de prueba
2. **Verificar .xbsp** con `bspinfo` o similar: cabecera IBSP v38, lightofs válidos, tamaños coherentes
3. **Fase 2 en engine**: parche de carga de .xbsp en `r_model.c`
4. **Fase 3 en engine GL1**: stride en `gl1_light.c`
5. **Probar en PC**: que cargue .xbsp, que las luces se vean bien (nearest-neighbor visible?),
   que sin .xbsp cargue .bsp original sin cambios
6. **Fase 3 en engine Soft** (si aplica): stride en `sw_light.c`
7. **Probar en DC**: .xbsp en CDI, que cargue y renderice en GLdc

No intentar el paso 6 hasta que el paso 5 funcione en PC GL1.

## Apéndice B: Verificación

- [ ] Script genera `.xbsp` con cabecera IBSP v38 válida
- [ ] `lightofs` en todas las faces apuntan dentro del nuevo `LUMP_LIGHTING`
- [ ] PC carga `.xbsp` correctamente en GL1 y Soft
- [ ] DC carga `.xbsp` correctamente en GLdc
- [ ] Factor 2 visualmente aceptable en superficie con bilinear filtering
- [ ] Sin `.xbsp`, el engine carga `.bsp` original sin cambios
- [ ] CDI con solo `.xbsp` arranca y carga mapas

## Apéndice C: Optimizaciones futuras (Post-MVP)

### C.1 Paletización de lightmaps
RGB24 → 8-bit paleta (1 byte/pixel + LUT 256 colores). Requiere `r_palettedtexture 1`
en engine y GLdc (`GL_SHARED_TEXTURE_PALETTE_8_KOS`). Ahorro adicional ~66%.

### C.2 Cuantización de color
RGB24 → RGB565 (2 bytes/pixel). Menos calidad, más ahorro. Útil si no se usa paletización.

### C.3 Compresión VQ por plataforma
```bash
./mkdc cook --bsp dc          # lightmaps → PVR VQ (GL_COMPRESSED_ARGB_4444_VQ_TWID_KOS)
./mkdc cook --bsp pc          # lightmaps → DDS DXT (BC1/BC3)
```
⏳ Pendiente. Requiere modificar `Mod_LoadLighting` y `R_BuildLightMap` para
detectar formato comprimido. Rompe compatibilidad con Software Renderer.

### C.4 Detección automática de factor
Script que mida RAM disponible y elija el factor. No esencial para pre-bakeado offline
(se generan .xbsp con factor fijo).
