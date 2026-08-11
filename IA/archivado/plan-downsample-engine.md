# Plan: Downsample Engine-Side (Mod_DownsampleLightmaps)

## Estrategia

En lugar de stride en `R_BuildLightMap` o downsample en Python, **downsample los lightmaps en C justo después de cargar el BSP**, en `r_model.c`. El dato se reduce permanentemente en RAM y el renderer (GL y Soft) lo lee sin stride, sin modificaciones.

## Flujo

```
RE_BeginRegistration("base1")
  → Mod_ForName("maps/base1.bsp")       // carga completo (incluye LUMP_LIGHTING)
  → Mod_DownsampleLightmaps(r_worldmodel, 2)  // 🔹 nuevo
      ↓
      Por cada surface con lightmap:
        smax = (surf->extents[0] >> 4) + 1
        tmax = (surf->extents[1] >> 4) + 1
        Leer surf->samples (original)
        Downsample nearest-neighbor a ceil(smax/2) × ceil(tmax/2)
        Escribir a nuevo buffer
        Actualizar surf->samples → nuevo offset
      ↓
      Reemplazar mod->lightdata por nuevo buffer
      Free del old lightdata
  → LM_BeginBuildingLightmaps()          // atlas con datos reducidos
  → R_BuildLightMap()                    // SIN stride, smax/tmax normales
```

## Código

### r_shared.h - nuevo campo en model_t

```c
qboolean lightdata_downsampled;  /* TRUE si se aplicó downsample */
```

### r_model.c - función nueva

```c
typedef struct {
    byte *data;
    int   size;
} ds_face_t;

void Mod_DownsampleLightmaps(model_t *mod, int factor)
{
    int total_orig = 0, total_new = 0;
    ds_face_t *faces;
    int num_faces = 0;
    byte *new_data;
    int new_offset = 0;

    if (!mod || !mod->lightdata || factor <= 1)
        return;

    // Primera pasada: contar y medir
    for (int i = 0; i < mod->numsurfaces; i++) {
        msurface_t *surf = &mod->surfaces[i];
        if (!surf->samples) continue;
        if (surf->texinfo->flags & (SURF_SKY | SURF_WARP | SURF_TRANS33 | SURF_TRANS66))
            continue;

        int smax = (surf->extents[0] >> 4) + 1;
        int tmax = (surf->extents[1] >> 4) + 1;
        int num_styles = 0;
        for (int s = 0; s < MAXLIGHTMAPS && surf->styles[s] != 255; s++)
            num_styles++;
        if (num_styles == 0) num_styles = 1;

        total_orig += smax * tmax * 3 * num_styles;
        total_new += ((smax + factor - 1) / factor) *
                     ((tmax + factor - 1) / factor) * 3 * num_styles;
        num_faces++;
    }

    if (total_new == 0) return;

    // Asignar nuevo buffer
    new_data = Z_Malloc(total_new);
    faces = Z_Malloc(num_faces * sizeof(ds_face_t));

    // Segunda pasada: downsample
    int face_idx = 0;
    for (int i = 0; i < mod->numsurfaces; i++) {
        msurface_t *surf = &mod->surfaces[i];
        if (!surf->samples) {
            faces[face_idx].data = NULL;
            faces[face_idx].size = 0;
            face_idx++;
            continue;
        }
        if (surf->texinfo->flags & (SURF_SKY | SURF_WARP | SURF_TRANS33 | SURF_TRANS66)) {
            faces[face_idx].data = NULL;
            faces[face_idx].size = 0;
            face_idx++;
            continue;
        }

        int smax = (surf->extents[0] >> 4) + 1;
        int tmax = (surf->extents[1] >> 4) + 1;
        int num_styles = 0;
        for (int s = 0; s < MAXLIGHTMAPS && surf->styles[s] != 255; s++)
            num_styles++;
        if (num_styles == 0) num_styles = 1;

        int per_style = smax * tmax * 3;
        int ds_w = (smax + factor - 1) / factor;
        int ds_h = (tmax + factor - 1) / factor;
        int ds_per_style = ds_w * ds_h * 3;

        faces[face_idx].data = new_data + new_offset;
        faces[face_idx].size = ds_per_style * num_styles;

        for (int st = 0; st < num_styles; st++) {
            byte *src = surf->samples + st * per_style;
            byte *dst = new_data + new_offset + st * ds_per_style;

            for (int ty = 0; ty < ds_h; ty++) {
                for (int tx = 0; tx < ds_w; tx++) {
                    int src_i = (ty * factor * smax + tx * factor) * 3;
                    int dst_i = (ty * ds_w + tx) * 3;
                    dst[dst_i + 0] = src[src_i + 0];
                    dst[dst_i + 1] = src[src_i + 1];
                    dst[dst_i + 2] = src[src_i + 2];
                }
            }
        }
        new_offset += faces[face_idx].size;
        face_idx++;
    }

    // Reemplazar lightdata
    Z_Free(mod->lightdata);
    mod->lightdata = new_data;
    mod->lightdata_filelen = total_new;
    mod->lightdata_downsampled = true;

    // Re-asignar surf->samples
    face_idx = 0;
    for (int i = 0; i < mod->numsurfaces; i++) {
        msurface_t *surf = &mod->surfaces[i];
        if (faces[face_idx].data) {
            surf->samples = faces[face_idx].data;
            // Ajustar extents para que smax/tmax usen las nuevas dimensiones
            int ds_w = (surf->extents[0] >> 4) + 1;
            int ds_h = (surf->extents[1] >> 4) + 1;
            ds_w = (ds_w + factor - 1) / factor;
            ds_h = (ds_h + factor - 1) / factor;
            // extents debe ser múltiplo de 16 (lo necesita R_BuildLightMap)
            surf->extents[0] = (ds_w - 1) * 16;
            surf->extents[1] = (ds_h - 1) * 16;
        }
        face_idx++;
    }

    Z_Free(faces);
    Com_Printf("[LIGHT] Downsampled %d faces (factor %d): %d → %d bytes\n",
               face_idx, factor, total_orig, total_new);
}
```

### r_model.c - llamada en RE_BeginRegistration

```c
void RE_BeginRegistration(const char *model)
{
    // ... código original ...

    r_worldmodel = Mod_ForName(fullname, NULL, true);

    /* 🔹 Downsample de lightmaps en engine (mismo C, sin mismatch) */
    Mod_DownsampleLightmaps(r_worldmodel, 2);

    r_viewcluster = -1;
}
```

## Por qué funciona

1. **Mismo C, mismos floats** → smax/tmax idénticos entre downsample y R_BuildLightMap
2. **Sin Python** → no hay dos implementaciones que puedan divergir
3. **Sin stride** → R_BuildLightMap funciona sin cambios, lee `smax*tmax` texels normalmente
4. **Compartido GL + Soft** → r_model.c es común a ambos renderers
5. **Ahorro de RAM real** → `mod->lightdata` pasa de 592 KB a ~177 KB (70% reducción)
6. **Mismo algoritmo** que `nearest_downsample` en Python pero en C

## Impacto

| Archivo | Cambio |
|---------|--------|
| `r_shared.h` | +1 campo `lightdata_downsampled` |
| `r_model.c` | +función `Mod_DownsampleLightmaps` + llamada |
| `gl1_model.c` | Sin cambios (pero se beneficia del downsample) |
| `gl1_light.c` | Sin cambios (vuelve a código original) |
| `sw_light.c` | Sin cambios (vuelve a código original) |
| `r_model.h` (si existe) | Posible declaración de la nueva función |
