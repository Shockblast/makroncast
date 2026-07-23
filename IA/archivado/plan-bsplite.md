# Plan BSPLite — External Lightmap System

## Motivación

El enfoque `.xbsp` fracasó por el mismatch entre `calc_lightmap_size` en Python (double) y `Mod_CalcSurfaceExtents` en el engine (float32). 4 caras de `base1.bsp` tenían `tmax` con diferencia de 1 texel, suficiente para que el stride con factor 2 leyera datos incorrectos.

El nuevo enfoque: **eliminar `LUMP_LIGHTING` del `.bsp`** y meter la luz en un archivo externo `.light` con cabecera explícita. Esto:

1. **Libera RAM** — tras construir el atlas GL, el `.light` se libera (no como el `.bsp` que retiene el lump)
2. **Elimina el mismatch** — `smax`/`tmax` se almacenan explícitamente, no se calculan
3. **Elimina el stride** — se lee la cantidad exacta de datos, sin expansión
4. **Reduce tamaño del `.bsp`** — sin LUMP_LIGHTING, el archivo pesa ~50-80% menos

---

## Índice

1. [Formato .light](#1-formato-light)
2. [Script assets_bsp.py](#2-script-assets_bspy)
3. [Engine: Carga de .light](#3-engine-carga-de-light)
4. [Engine: Liberación de RAM](#4-engine-liberación-de-ram)
5. [Revertir cambios de .xbsp](#5-revertir-cambios-de-xbsp)
6. [Integración en mkdc](#6-integración-en-mkdc)
7. [Plan de implementación](#7-plan-de-implementación)

---

## 1. Formato .light

```
┌──────────────────────────────────────────────┐
│ Magic: "Q2LT" (4 bytes)                      │
│ Version: 1 (4 bytes, LE)                     │
│ NumFaces: N (4 bytes, LE)                    │
│ Factor: 1|2|4 (4 bytes, LE)                  │
├──────────────────────────────────────────────┤
│ Face 0: smax (2 bytes, LE)                   │
│ Face 0: tmax (2 bytes, LE)                   │
│ Face 0: num_styles (1 byte)                  │
│ Face 0: styles[4] (4 bytes)                  │
│ Face 0: data_size (4 bytes, LE)              │
│ Face 0: data (data_size bytes, RGB24)        │
├──────────────────────────────────────────────┤
│ Face 1: ...                                   │
├──────────────────────────────────────────────┤
│ ...                                           │
└──────────────────────────────────────────────┘
```

Cada face se incluye UNA SOLA VEZ por `lightofs` único (como se hace actualmente con el agrupamiento en `process_lightmaps`).

### Estructuras C

```c
#define LIGHT_MAGIC "Q2LT"
#define LIGHT_VERSION 1

typedef struct {
    char  magic[4];       // "Q2LT"
    int   version;        // 1
    int   num_faces;      // número de entradas (una por lightofs único)
    int   downsample;     // 1 = original, 2 = half, 4 = quarter
} light_header_t;         // 16 bytes

typedef struct {
    unsigned short smax;        // ancho en texels
    unsigned short tmax;        // alto en texels
    unsigned char  num_styles;  // estilos activos (1-4)
    unsigned char  styles[4];   // valores de estilo
    int            data_size;   // smax * tmax * 3 * num_styles
    // seguidamente: data_size bytes de RGB24
} light_face_entry_t;  // 12 bytes + data_size
```

### Relación con el .bsp

El archivo `.light` es por mapa y complementa al `.bsp`:

```
baseq2/maps/base1.bsp     → BSP sin LUMP_LIGHTING (o con el lump original)
baseq2/maps/base1.light   → Lightmaps externas
```

El engine:
1. Carga el `.bsp` normalmente
2. Busca `mapname.light` en el mismo directorio
3. Si existe, reemplaza `mod->lightdata` con los datos del `.light`
4. NO necesita stride, NO necesita lm_scale, NO necesita is_xbsp

---

## 2. Script assets_bsp.py

### Comandos nuevos

```bash
# Generar .light desde .bsp (factor 2 = downsample)
python3 assets_bsp.py --light --input base1.bsp --output base1.light --factor 2

# Generar .bsplite (BSP sin LUMP_LIGHTING)
python3 assets_bsp.py --bsplite --input base1.bsp --output base1.bsplite

# Extraer lightmaps a .light (ya existe --extract)
python3 assets_bsp.py --extract -i base1.bsp
```

### Algoritmo de `--light`

1. Leer LUMP_LIGHTING y LUMP_FACES del .bsp
2. Agrupar por lightofs único (misma lógica que `process_lightmaps`)
3. Para cada grupo:
   - `smax, tmax` = MAX del grupo (¡se guardan en el .light!)
   - `num_styles, styles` del primer miembro
   - `data` = raw RGB24 o downsample si factor > 1
4. Escribir cabecera + entradas
5. Almacenar `smax,tmax` explícitos — **el engine los usará en vez de calcularlos**

### Algoritmo de `--bsplite`

1. Leer el .bsp
2. Setear `lumps[LUMP_LIGHTING].filelen = 0`
3. Reconstruir el BSP (solo cabecera actualizada, lumps sin LUMP_LIGHTING)
4. Escribir `.bsplite`

---

## 3. Engine: Carga de .light

### 3.1 Nuevo archivo: `src/client/refresh/gl1/gl1_lightfile.c`

Función `Mod_LoadLightFile`:

```c
qboolean Mod_LoadLightFile(const char *mapname, model_t *mod)
{
    char lightpath[MAX_QPATH];
    Com_sprintf(lightpath, sizeof(lightpath), "maps/%s.light", mapname);

    int len = ri.FS_LoadFile(lightpath, (void **)&mod->lightdata);
    if (len <= 0 || !mod->lightdata)
        return false;

    light_header_t *hdr = (light_header_t *)mod->lightdata;
    if (memcmp(hdr->magic, "Q2LT", 4) != 0 || hdr->version != 1) {
        ri.FS_FreeFile(mod->lightdata);
        mod->lightdata = NULL;
        return false;
    }

    // Reemplazar surf->samples para que apunten a las entradas del .light
    byte *ptr = mod->lightdata + sizeof(light_header_t);
    for (int i = 0; i < hdr->num_faces; i++) {
        light_face_entry_t *e = (light_face_entry_t *)ptr;
        // Buscar todas las caras que compartían este lightofs
        // y actualizar surf->samples y surf->extents
        // según smax/tmax del .light
        ptr += sizeof(light_face_entry_t) + e->data_size;
    }

    mod->lightdata_filelen = len;
    return true;
}
```

### 3.2 Llamada en `Mod_LoadBrushModelImplementation`

Después de `Mod_LoadLighting` (o en lugar de, si `Mod_LoadLightFile` tiene éxito):

```c
// En gl1_model.c Mod_LoadBrushModelImplementation:

// Intentar cargar .light externo primero
if (!Mod_LoadLightFile(mod->name, mod)) {
    // Fallback: cargar LUMP_LIGHTING del .bsp
    Mod_LoadLighting(&mod->lightdata, mod_base, &header->lumps[LUMP_LIGHTING]);
    mod->lightdata_filelen = header->lumps[LUMP_LIGHTING].filelen;
}
```

### 3.3 Modificar `Mod_LoadFaces`

Cuando se asigna `surf->samples`, el `.light` ya tiene los datos cargados. Necesitamos que `surf->samples` apunte al offset correcto dentro del `.light`.

Pero hay un problema: `Mod_LoadFaces` se llama ANTES de que sepamos si hay un `.light`. El orden actual es:

```
Mod_LoadLighting      → mod->lightdata
Mod_LoadFaces         → surf->samples = lightdata + lightofs
```

Con `.light`, necesitamos que `surf->samples` apunte a las entradas del `.light`, no al LUMP_LIGHTING del BSP.

**Solución:** `Mod_LoadFaces` asigna `surf->samples` normalmente apuntando a `lightdata + lightofs`. Si luego cargamos el `.light`, recorremos todas las surfaces y re-asignamos `surf->samples` a los offsets correctos dentro del `.light`.

### 3.4 No más stride

Con `.light`, `smax/tmax` en `R_BuildLightMap` ya son correctos (vienen de la geometría). El stride ya no es necesario. `R_BuildLightMap` vuelve a su código original sin modificaciones xbsp.

---

## 4. Engine: Liberación de RAM

### 4.1 Liberación tras construir el atlas

En `LM_EndBuildingLightmaps()` (o después de la primera renderización), liberar `mod->lightdata` si viene de un `.light`:

```c
void LM_EndBuildingLightmaps(void)
{
    LM_UploadBlock(false);

    // Si cargamos desde .light, liberar los datos originales
    if (r_worldmodel && r_worldmodel->lightdata_filelen > 0 &&
        r_worldmodel->lightdata) {
        /* Buscar si el lightdata comienza con "Q2LT" */
        if (memcmp(r_worldmodel->lightdata, "Q2LT", 4) == 0) {
            Z_Free(r_worldmodel->lightdata);
            r_worldmodel->lightdata = NULL;
            
            // No se puede volver a leer de lightdata,
            // pero el atlas ya está en VRAM + lightmap_buffer
        }
    }
}
```

### 4.2 Impacto en luces dinámicas

Las luces dinámicas modifican `lightmap_buffer[]` directamente y suben con `glTexSubImage2D`. No necesitan el `lightdata` original. Solo para estilo animado se necesitaría releer — pero en motores Quake 2 modernos, el estilo animado es raro y puede desactivarse en DC.

---

## 5. Revertir cambios de .xbsp

Los siguientes cambios se revierten por completo:

| Archivo | Cambio a revertir |
|---------|-------------------|
| `src/client/refresh/r_shared.h` | Eliminar `is_xbsp`, mantener `lightdata_filelen` |
| `src/client/refresh/r_model.c` | Revertir `RE_BeginRegistration` a original |
| `src/client/refresh/gl1/gl1_light.c` | Revertir `R_BuildLightMap` a original (quitar stride, lm_scale, Mem_Zero) |
| `src/client/refresh/gl1/gl1_model.c` | Mantener `lightdata_filelen`, remover `is_xbsp` |
| `src/backends/filesystem/fs_main.c` | Revertir (quitar fallback .bsp→.xbsp, quitar `fs_last_was_xbsp`) |
| `stuff/dreamcast/tools/python/assets_bsp.py` | Mantener, añadir `--light` y `--bsplite` |
| `stuff/dreamcast/tools/python/makroncast.py` | Cambiar dispatch `--xbps` → `--bsp` (o `--light`) |

### Nota sobre `fs_last_was_xbsp`

Se elimina porque ya no hay fallback. El engine decide en `Mod_LoadBrushModelImplementation` si cargar `.light` o LUMP_LIGHTING.

---

## 6. Integración en mkdc

```bash
# Generar .light + .bsplite para todos los mapas
./mkdc cook --light                    # genera .light en assets/maps/
./mkdc cook --bsplite                  # genera .bsplite en assets/maps/
./mkdc cook --light --factor 4         # downsample más agresivo

# Sincronizar
./mkdc sync --light                    # copia .light a mirror
./mkdc sync --bsplite                  # copia .bsplite a mirror
./mkdc sync --bsp                      # copia .bsp original (sin cambios)

# CDI con solo .bsplite + .light
./mkdc cdi                             # empaqueta .bsplite + .light
```

---

## 7. Plan de implementación

### Fase 1: Script (`assets_bsp.py`)
1. Añadir `--light`: genera `.light` desde `.bsp` con smax/tmax explícitos
2. Añadir `--bsplite`: genera `.bsplite` (BSP sin LUMP_LIGHTING)
3. Añadir `--light --remove`: elimina `.light` de assets
4. Usar agrupamiento por lightofs (ya existe en `process_lightmaps`)

### Fase 2: Engine
1. Crear `gl1_lightfile.c` con `Mod_LoadLightFile`
2. Llamarlo desde `Mod_LoadBrushModelImplementation`
3. Post-procesar `surf->samples` para que apunten al `.light`
4. Liberar `.lightdata` tras construir el atlas
5. Revertir cambios de `.xbsp` en `gl1_light.c`, `r_model.c`, `fs_main.c`

### Fase 3: Build
1. Actualizar `objs_common.mk` si se añade nuevo `.c`
2. Probar en PC: `.bsplite` + `.light` vs `.bsp` original
3. Verificar que la RAM se libera (trash `mod->lightdata` no usado tras atlas)

### Fase 4: Limpieza
1. Eliminar variables y código muerto de `.xbsp`
2. Actualizar `plan-bsplite.md` con hallazgos
3. Decidir si mantener o eliminar `assets_bsp.py` (se renombró desde `cook_bsp.py`)
