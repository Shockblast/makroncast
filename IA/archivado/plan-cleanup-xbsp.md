# Plan: Limpieza de código .xbsp

Eliminar todo el código relacionado con `.xbsp` ahora que el downsample se hará en el engine C.

## Auditoría de código xbsp (grep confirmado)

Se buscaron todas las referencias a `xbsp`, `is_xbsp`, `fs_last_was`, `lm_scale`, `smax_read`, `size_read` en `src/`. Solo 5 archivos contienen código xbsp, sin fugas a otros archivos.

| Archivo | Líneas xbsp | Acción |
|---------|-------------|--------|
| `fs_main.c` | 13 (flag + fallback .bsp→.xbsp) | Revertir completo |
| `gl1_light.c` | ~30 (stride, expansion, Mem_Zero) | Revertir completo |
| `r_model.c` | 6 (fs_last_was_xbsp detection) | Revertir |
| `r_shared.h` | 1 (`is_xbsp`) + 1 (`lightdata_filelen`) | Reemplazar `is_xbsp` por `lightdata_downsampled`, mantener `lightdata_filelen` |
| `gl1_model.c` | 1 (`lightdata_filelen`) | **Mantener** (necesario para downsample stats) |
| `makroncast.py` | 2 (dispatch) | Cambiar a `--light`/`--bsplite` |

**No hay código xbsp en**: `local.h`, `gl1_atlas.c`, `gl1_buffer.c`, `gl1_image.c`, `sw_light.c`, `assets_bsp.py`, ni ningún otro archivo.

---

## Archivos y cambios

### 1. `src/backends/filesystem/fs_main.c`

Revertir completamente las ~13 líneas añadidas para el fallback .bsp→.xbsp:

- Eliminar `qboolean fs_last_was_xbsp = false;` (línea 802)
- Eliminar el bloque `.bsp → .xbsp` dentro de `FS_LoadFile` (líneas ~867-901)
- Eliminar el reset `fs_last_was_xbsp = false;` (línea 926)
- Eliminar la etiqueta `load_file:` (línea 928)

El código vuelve al original sin fallback de extensiones.

### 2. `src/client/refresh/gl1/gl1_light.c`

Revertir TODO el código `.xbsp` de `R_BuildLightMap`. Esto incluye:

**a) Bloques de declaración (líneas ~263-280):**
```c
// ELIMINAR:
/* .xbsp support: detect if lightmap data is downsampled. ... */
qboolean xbsp_active = (r_worldmodel && r_worldmodel->is_xbsp);
int lm_scale = xbsp_active ? 2 : 1;
int smax_read, tmax_read, size_read;

if (!xbsp_active) {
    smax_read = smax; tmax_read = tmax; size_read = smax * tmax;
} else {
    smax_read = (smax + 1) / 2; tmax_read = (tmax + 1) / 2; size_read = smax_read * tmax_read;
}
```

**b) Bloques de lectura en nummaps==1 (líneas ~306-321):**
```c
if (xbsp_active) {
    // nearest-neighbor expansion con ty/lm_scale, tx/lm_scale, smax_read
}
else if (...) { ... } else { ... }
```

**c) Avance entre estilos (líneas ~345 y ~403):**
```c
lightmap += (xbsp_active ? size_read : size) * 3;
// → Volver a: lightmap += size * 3;
```

**d) Bloques de lectura en nummaps>1 (líneas ~364-380):**
```c
if (xbsp_active) {
    // nearest-neighbor expansion con += y scale
}
```

**e) Mem_Zero extras (líneas 309 y 367):**
```c
Mem_Zero(s_blocklights, sizeof(s_blocklights[0]) * size * 3);
// Solo mantener el del path nummaps>1 original
```

### 3. `src/client/refresh/r_model.c`

Revertir el bloque de detección `fs_last_was_xbsp` (~6 líneas):

```c
// ELIMINAR:
/* If FS_LoadFile transparently served a .xbsp, mark it */
if (r_worldmodel)
{
    extern qboolean fs_last_was_xbsp;
    r_worldmodel->is_xbsp = fs_last_was_xbsp;
    fs_last_was_xbsp = false;
}
```

### 4. `src/client/refresh/r_shared.h`

Reemplazar `is_xbsp` por `lightdata_downsampled`:

```diff
-	qboolean is_xbsp;            /* TRUE if loaded from .xbsp */
 	int lightdata_filelen;      /* tamaño del LUMP_LIGHTING cargado */
+	qboolean lightdata_downsampled; /* TRUE si se aplicó downsample en engine */
```

### 5. `src/client/refresh/gl1/gl1_model.c`

**Mantener** la línea:
```c
mod->lightdata_filelen = header->lumps[LUMP_LIGHTING].filelen;
```
Es útil para `Mod_DownsampleLightmaps` y no tiene dependencia de xbsp.

### 6. `stuff/dreamcast/tools/python/makroncast.py`

Cambiar dispatch de `--xbps` a `--light`/`--bsplite`:

```diff
-    xbps_fmts = ("--xbps",)
-    is_xbps = any(f in args for f in xbps_fmts)
-        from assets_bsp import cmd_cook_xbsp
-        cmd_cook_xbsp(flags)
+    bsp_fmts = ("--light", "--bsplite")
+    is_light = any(f in args for f in bsp_fmts)
+        from assets_bsp import cmd_cook_bsp
+        cmd_cook_bsp(flags)
```

### 7. `src/client/refresh/gl1/gl1_atlas.c`

Sin cambios - la variable `pvr_path` ya se limpió.

### 8. `src/client/refresh/gl1/header/local.h`

Sin cambios - verificado: no contiene referencias a xbsp.

### 9. `stuff/dreamcast/tools/python/assets_bsp.py`

Sin cambios mayores - el script sigue siendo útil para:
- `--light` generar .light externo (opcional)
- `--bsplite` generar BSP sin LUMP_LIGHTING (opcional)
- `--extract` extraer lightmaps actual
- `--info` mostrar estadísticas actual
- `--dump-extents` dump de extents (para debugging)

Solo renombrar `cmd_cook_xbsp` → `cmd_cook_bsp`.

---

## Vista rápida: diff por archivo

### fs_main.c (13 líneas a eliminar)

```
802: qboolean fs_last_was_xbsp = false;
867-901: Bloque .bsp→.xbsp en FS_LoadFile
924-926: Comentario + fs_last_was_xbsp = false;
928: load_file: label
```

### gl1_light.c (~30 líneas a eliminar)

```
263-280: Variables y default (xbsp_active, lm_scale, smax_read, tmax_read, size_read)
306-321: Bloque xbsp nummaps==1
345-346: lightmap += (xbsp_active ? size_read : size) * 3;
364-380: Bloque xbsp nummaps>1  
403: lightmap += (xbsp_active ? size_read : size) * 3;
309: Mem_Zero extra
367: Mem_Zero extra
```

### r_model.c (6 líneas a eliminar)

```
243-248: Bloque fs_last_was_xbsp
```

### r_shared.h (1 línea a cambiar)

```
411: is_xbsp → lightdata_downsampled
```

---

## Orden de aplicación

1. **Revertir `fs_main.c`** - quitar fallback .bsp→.xbsp y flag global
2. **Revertir `gl1_light.c`** - quitar stride y Mem_Zero extras
3. **Revertir `r_model.c`** - quitar detección fs_last_was_xbsp
4. **Actualizar `r_shared.h`** - reemplazar is_xbsp por lightdata_downsampled
5. **Actualizar `makroncast.py`** - cambiar dispatch
6. **Probar que compila** - build PC debug GL
7. **Implementar `Mod_DownsampleLightmaps`** (plan-downsample-engine.md)
8. **Probar** - factor 2 en engine, verificar ahorro de RAM y correctitud visual
