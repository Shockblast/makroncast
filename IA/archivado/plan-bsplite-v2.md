# Plan BSPLite v2 — External Lightmaps

## Estrategia

Separar el `LUMP_LIGHTING` del BSP en un archivo externo `.light`. El `.bsplite` es un `.bsp` con el lump de luz vacío. El engine carga el `.light` aparte y aplica `r_lightmap_downsample` en C (ya implementado). Sin archivos `.uv`, sin mismatch, sin stride.

---

## Formato de archivos

### `.bsplite` — BSP sin luz

Es un `.bsp` IBSP v38 estándar con `lumps[LUMP_LIGHTING].filelen = 0`. El resto de los lumps intactos (incluyendo `LUMP_FACES` con los `lightofs` originales).

### `.light` — datos de luz

**Copia exacta del `LUMP_LIGHTING`.** Sin cabecera, sin metadatos. Es el mismo raw RGB24 secuencial que el engine espera:

```
[LM cara 0: R G B R G B...] [LM cara 1: R G B...] ...
```

`surf->samples = lightdata + lightofs` funciona exactamente igual que si los datos estuvieran dentro del BSP.

---

## Script (`assets_bsp.py`)

### Comandos

```bash
# Generar .bsplite + .light desde .bsp
./mkdc cook --bsplite --input base1

# Sync
./mkdc sync --bsp          # .bsp original
./mkdc sync --bsplite      # .bsplite (sin LUMP_LIGHTING)
./mkdc sync --light        # .light
```

### Algoritmo de `--bsplite`

1. Leer `.bsp`, parsear lumps
2. Extraer `LUMP_LIGHTING` → escribir `base1.light` (raw, sin cabecera)
3. Setear `lumps[LUMP_LIGHTING].filelen = 0`
4. Reconstruir y escribir `base1.bsplite`

---

## Engine — Carga

### Orden de carga

```
Mod_ForName("base1.bsplite")
  → Mod_LoadBrushModelImplementation
    → Mod_LoadLighting(&lightdata, ...)
         → lumps[LUMP_LIGHTING].filelen == 0?
              → FS_LoadFile("maps/base1.light", &buf)
              → lightdata = Hunk_Alloc(filesize)
              → memcpy(lightdata, buf, filesize)
              → FS_FreeFile(buf)
         → lightdata ya tiene los datos
    → Mod_DownsampleLightmaps(mod, factor)  ← downsample en C
    → Mod_LoadFaces → atlas con datos reducidos
    → Hunk_End()  ← hunk chico (sin LUMP_LIGHTING)
```

### Cambios concretos

#### En `yquake2/src/client/refresh/files/models.c:Mod_LoadLighting`

Agregar al inicio de la función:

```c
void Mod_LoadLighting(byte **lightdata, const byte *mod_base, const lump_t *l)
{
    int size;
    char lightpath[MAX_QPATH];
    byte *buf;

    /* Si LUMP_LIGHTING está vacío, intentar .light externo */
    if (l->filelen == 0)
    {
        Com_sprintf(lightpath, sizeof(lightpath), "maps/%s.light",
                    COM_SkipPath(mod_base));  /* o pasar el nombre del modelo */
        if (FS_LoadFile(lightpath, (void **)&buf) > 0)
        {
            *lightdata = Hunk_Alloc(size);
            memcpy(*lightdata, buf, size);
            FS_FreeFile(buf);
            return;
        }
        /* Si no hay .light, lightdata = NULL (sin luz) */
        *lightdata = NULL;
        return;
    }

    /* Código original */
    size = l->filelen;
    *lightdata = Hunk_Alloc(size);
    memcpy(*lightdata, mod_base + l->fileofs, size);
}
```

#### `Mod_DownsampleLightmaps` (ya implementado en `r_model.c`)

Se llama después de `Mod_LoadLighting`, antes de `Mod_LoadFaces`. Usa `Hunk_Alloc` para el nuevo buffer (no `Z_Malloc`) porque la luz está en el hunk. No libera el viejo (no se puede con hunk). El downsample **no ahorra RAM del hunk** pero sí **VRAM del atlas** (extents reducidos).

---

## r_lightmap_downsample

Ya implementado. El cvar `r_lightmap_downsample 0|1|2` controla el factor. Aplica al cargar el siguiente mapa. El downsample reduce `surf->extents` → atlas más chico → menos VRAM.

---

## Impacto en RAM

| Componente | `.bsp` original | `.bsplite` + `.light` |
|-----------|----------------|----------------------|
| Hunk (geometría) | ~400 KB | ~400 KB |
| Hunk (LUMP_LIGHTING) | **~592 KB** | **0 KB** |
| Hunk (.light cargado) | 0 KB | ~592 KB (misma cantidad, misma pool) |
| **Total hunk** | **~992 KB** | **~992 KB** |

**El ahorro real no es en RAM total, sino en cómo se usa.** El hunk se libera completo al cambiar de mapa (`Mem_ClearIsland`). Con `.bsplite` + `.light`, la luz se carga en el **mismo hunk** y se libera igual. La ventaja es que `.light` se puede regenerar sin tocar el BSP, y el downsample en C reduce VRAM sin afectar la carga.

Para liberar RAM del hunk, habría que cargar `.light` con `Z_TagMalloc` en vez de `Hunk_Alloc`. Pero el managed heap tiene menos espacio disponible en DC.

---

## Archivos a modificar

| Archivo | Cambio |
|---------|--------|
| `yquake2/.../models.c` | `Mod_LoadLighting`: si filelen==0, cargar `.light` externo |
| `gl1_model.c` | Mover `Mod_DownsampleLightmaps` a antes de `Mod_LoadFaces` (ya hecho) |
| `sw_model.c` | ídem (ya hecho) |
| `assets_bsp.py` | Añadir `--bsplite` |
| `makroncast.py` | Dispatch `--bsplite` |
| `r_shared.h` | `lightdata_downsampled` (ya existe) |
| `r_model.c` | `Mod_DownsampleLightmaps`, `Mod_Free` con `Z_Free(lightdata)` (ya hecho) |

## Pendiente

- Verificar que `Mod_LoadLighting` recibe el nombre del mapa para construir la ruta del `.light`. Actualmente solo recibe `lightdata`, `mod_base` y `lump_t`. Necesita el nombre del modelo o del mapa.
- Alternativa: pasar el nombre vía `mod->name` que ya está disponible en `Mod_LoadBrushModelImplementation`.
