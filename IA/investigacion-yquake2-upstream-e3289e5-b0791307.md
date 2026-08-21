# Investigación upstream yquake2 → aplicabilidad a makroncast

Fecha: 2026-08-21
Upstream: `/home/daniel/Documents/projects/q2_sourceports/yquake2` (repo externo, **ya no es submódulo**)
Fork: `/home/daniel/Documents/projects/makroncast`
Rango analizado: `e3289e558c43d3999ac75a8abd996494acbc145a` → `b0791307` (**101 commits**)

## 0. Estado de los repos

### Upstream (yquake2)
- `git pull` ejecutado: `69599f5a` → `b0791307` (fast-forward, 14 commits nuevos desde el análisis anterior).
- Árbol limpio, rama `master` = `origin/master`.

### Makroncast (estado actual, relevante para este análisis)
- **Soft renderer eliminado** (`9f7eb2df`): solo existe `src/backends/video/gl/`. `BUILD_TYPE` = `gl` | `launcher`.
- **`gl_discardfb` eliminado hoy** (`3ee37034`, 2026-08-21): se borraron cvar, `R_ResetClearColor()` y su llamada en `R_SetupFrame()`/`R_Init()`.
- `gl_lightmapcopies` sigue presente (default `0`) — ver §2.1.
- `R_Bind(int texnum)` ya devuelve `qboolean` y salta binds redundantes (`gl_image.c:297`, `local.h:260`) — patrón idéntico al que upstream aplicó a GL3 en `ac188b65`.
- Waterwarp rescatado como `gl_waterwarp_method` (`1e1f3ec6`).

## 1. Resumen ejecutivo (101 commits agrupados)

| # | Tema | Commits | Aplicabilidad |
|---|---|---|---|
| A | Menú: refactor masivo menu.c/qmenu.c (~2200 líneas), player config, M_Free, popups, fields | ~41 | ❌ NO aplica (UI propio: ui_main/ui_script) |
| B | API filesystem strlist_t / FS_ListFilesx / Q_realloc0 / helpers Q_* | ~18 | ⚠️ Opcional, coste alto |
| C | GL3/GLES3: batching drawcalls, scrap32, showtris, highp, discardfb removal | ~23 | ❌ NO aplica (no hay GL3) |
| D | **GL1 tile rendering unificado (`gl1_tilerendering`)** | 1 | 🔥 **RELEVANTE DC/PVR** (ver §2.1) |
| E | GL1 scrap 32-bit + workaround R_Upload32 | 3 | ⚠️ Solo interés PC-GL |
| F | GL1 scope fixes (statics, const) | 1 | 🧹 Cosmético |
| G | SmoothColorImage COLOR_DISTANCE 8 + heretic2 skys | 1 | ✅ YA portado a loader.c |
| H | Shared refresh: R_Convert8to32 / R_FloodFillSkin compartidos | 2 | ❌ Sin valor ahora (no hay segundo renderer que compartir) |
| I | FS_LoadFile2 + macro FS_FileExists | 1 | ✅ Aplica, pequeño |
| J | Download filter rewrite (seguridad) | 1 | 🔥 Aplica (orden vulnerable en makroncast) |
| K | Sound: ogg_shuffle 4 removed / rename playback mode | 2 | ❌ Sistema música propio (s_music_shuffle sin usar) |
| L | Timedemo newline tras stats | 1 | ✅ Trivial |
| M | zone.c Q_realloc0 | 1 | ❌ zone.c reemplazado por ramcast |
| N | SDL input window events switch refactor | 1 | 🧹 Cosmético (input propio) |
| O | CI/workflows/docs/README/.gitignore/dependabot | ~8 | ❌ N/A |

## 2. Análisis detallado de lo RELEVANTE

### 2.1 🔥 GL1 Tile Rendering (`3771c7b9`, PR #1361 protocultor)

El commit más importante del pull nuevo. **Unifica `gl1_lightmapcopies` + `gl1_discardfb` en un solo cvar `gl1_tilerendering`**, pensado para GPUs *Tile-Based/Deferred Rendering* (TBR) — **la PVR del Dreamcast es exactamente eso**.

Qué hace cuando está activo:
1. **Lightmap copies**: mantiene `MAX_LIGHTMAP_COPIES` copias del lightmap en VRAM, rotando entre frames. Evita manipular texturas usadas en frames recientes (lento en TBR). Requiere multitexture.
2. **Clear + discard de framebuffers**: `glClear(COLOR|DEPTH|STENCIL)` al inicio de cada frame + `glDiscardFramebufferEXT` al final (GLES). En TBR evita write-back inútil de buffers.

Estado makroncast vs esto:
- ✅ Ya tiene lightmap copies completo: `gl_lightmapcopies` (`gl_cvar.c:114`, default 0), rotación en `gl_surf.c:659-770`, upload múltiple en `gl_lightmap.c:124-127`, bind en `gl_buffer.c:242-245`.
- ❌ No tiene la parte clear/discard: `R_Clear()` (`gl_main.c:908-946`) solo limpia depth siempre + color si `r_clear` + stencil condicional. **Y el usuario acaba de eliminar deliberadamente `gl_discardfb`** (`3ee37034`) → señal de que en GLdc/PVR esa parte no aportó o causó problemas.
- El default upstream es `0` en GL1 desktop, "forzado a 1" en GLES1.

**Evaluación**: el concepto tile-rendering es correcto para PVR, pero makroncast ya tiene la mitad útil (lightmap copies) y descartó la otra mitad (discard/clear) por decisión propia. Lo único portable sería el **renombre/unificación conceptual** en un solo cvar `gl_tilerendering` (documentación/coherencia), o revisitar si el `glClear` total por frame ayuda en PVR con el nuevo pipeline. Prioridad: **media-baja, decidir con benchmarks**.

### 2.2 🔥 Download filter rewrite (`2ea41b90`, PR #1360 devnexen; backport de yquake2remaster e70b076)

Fix de seguridad en `CL_DownloadFilter`: mueve el chequeo de existencia en disco **después** de las validaciones de ruta/blocklist, y convierte la blocklist en tabla añadiendo `.lib` y `.a`.

Makroncast (`src/client/cl_download.c:555-595`) tiene el **código antiguo vulnerable**:
```c
if (FS_LoadFile((char *) filename, NULL) != -1)   // ← lookup en FS ANTES de validar
...
if (strstr(filename, ".dll") || strstr(filename, ".dylib") || strstr(filename, ".so"))  // ← falta .lib/.a
```
Además tiene un `Com_Printf("Token: %s\n", ...)` de debug olvidado en el loop de `cl_nodownload_list`.

**Evaluación**: aplica directo (independiente de plataforma). Port = reordenar checks + tabla de extensiones + quitar printf de debug. Nota: depende de si quieren mantener el sistema de descargas curl en el build DC o solo PC.

### 2.3 ✅ FS_LoadFile2 + FS_FileExists (`c228e24e`)

- Upstream: `FS_LoadFile2(path, &buf, pad)` base; `FS_LoadFile` = wrapper con `pad=1` (null byte); macro `FS_FileExists(path)` = `FS_LoadFile2(path,NULL,0)>=0`.
- Makroncast: `FS_LoadFileInternal(path, buf, use_hunk)` asigna `Z_Malloc(size)` exacto (`fs_api.c:804`) — sin null byte. Soporta `buffer==NULL` (early return `fs_api.c:790`).
- Beneficios concretos:
  - `cmdparser.c:402-406`: elimina copia manual `Z_Malloc(len+2)+CPU_Memcpy32` por cada `exec` → cargar con `pad=2` y escribir `\n` in situ.
  - Legibilidad en `sound.c:756`, `cl_download.c:557`, `curl/download.c` (`FS_FileExists`).
- **Evaluación**: aplica, esfuerzo bajo, riesgo bajo.

### 2.4 ✅ Triviales aplicables

- **Timedemo newline** (`13b640db`): `cl_network.c:307` makroncast usa `"fps\n"`; upstream `"fps\n\n"`. 1 línea.
- **Debug printf** en `CL_DownloadFilter` (ver §2.2).

### 2.5 ⚠️ Opcionales / diferidos

- **strlist_t / FS_ListFilesx / Q_realloc0 / StrList_\*** (~18 commits): makroncast usa su API `char**+out-param` (`filesystem.h:37-53`), callers adaptados (`cmdparser.c:1023`, `sv_cmd.c:336`). La nueva API es malloc-based (pasa por `--wrap`→ramcast). Rewrite grande de `fs_api.c` sin beneficio DC. **NO recomendado**.
- **GL1 scrap 32-bit** (`b2179eee`, `88c5c67e`, `84da5e60`): makroncast mantiene scrap **8-bit paletted** (`byte *scrap_texels` + `R_Upload8`, `gl_scrap.c:33-43`) — intencional para PVR. Solo interés si el path PC-GL necesita el fix de side-effects.
- **Helpers Q_*** (`Q_strupr`, `Q_strrchrs`, `COM_StripExtension2`, `Q_strlwr→void`): pequeños; portar solo si se alinea common.
- **ogg_shuffle 4 removal** (`e155d717`): makroncast registra `s_music_shuffle` (`snd_cvar.c:49`) pero **no lo usa en ninguna parte** (feature sin implementar). Si se implementa shuffle algún día, copiar el random simplificado upstream.

### 2.6 ❌ Descartados

- **Menú** (~41 commits incl. `531b805f` skin icons leak, PR #1349/#1359): UI propio de makroncast.
- **GL3/GLES3** (~23 commits): no existe GL3 en makroncast.
- **R_Convert8to32/R_FloodFillSkin sharing** (`9a04ac4f`, `3ea408f2`): tenía sentido para compartir gl1/gl3/soft; makroncast ya no tiene ni gl3 ni soft. Su `gl_image.c:1346` ya tiene `R_FloodFillSkin` propio.
- **zone.c Q_realloc0** (`6d0e0d48` fix en `Z_TagRealloc`): ramcast reemplaza zone.c.
- **Scope statics GL1** (`2b17da55`) y **SDL switch** (`fccd0036`): cosméticos.
- **CI/workflows/dependabot/docs** (`45393da5`, `271560b2`, `575d77db`, etc.).

## 3. Ya portado / ya presente en makroncast (verificado hoy)

| Cambio upstream | Estado makroncast |
|---|---|
| SmoothColorImage heretic2 fix (`100c76d3`, COLOR_DISTANCE 16→8 + condición `<` + `>1`) | ✅ `loader.c:54,140-148` idéntico |
| Patrón `Bind()→qboolean` skip redundant (GL3 `ac188b65`; GL1 `1bae1e35` previo) | ✅ `R_Bind` qboolean (`local.h:260`) |
| Lightmap copies TBR (base de tilerendering) | ✅ completo, cvar `gl_lightmapcopies=0` |

## 4. Plan de acción propuesto (prioridad)

1. **Download filter hardening** (`2ea41b90`): reordenar checks + blocklist tabla `.dll/.dylib/.lib/.so/.a` + quitar debug printf. *(seguridad, bajo esfuerzo)*
2. **Timedemo newline** (`13b640db`). *(1 línea)*
3. **FS_LoadFile2 + FS_FileExists** (`c228e24e`): `fs_api.c` + `filesystem.h` + callers. *(limpieza, bajo)*
4. **Decidir sobre tilerendering**: benchmark `glClear` completo por frame en PVR real; si ayuda, re-introducir como `gl_tilerendering` (unificando con `gl_lightmapcopies`). *(requiere medición en HW)*

## 5. Referencias rápidas

- Commits clave upstream: `3771c7b9` (tile), `2ea41b90` (dl filter), `c228e24e` (LoadFile2), `13b640db` (newline), `69d4982f..3f1fa575` (strlist), `b2179eee/88c5c67e` (scrap32), `100c76d3` (heretic2).
- Archivos makroncast involucrados: `src/client/cl_download.c:555`, `src/common/cmdparser.c:402,1023`, `src/server/sv_cmd.c:336`, `src/backends/filesystem/fs_api.c:721,804`, `src/backends/filesystem/header/filesystem.h:37-53`, `src/backends/video/gl/gl_main.c:908`, `src/backends/video/gl/gl_scrap.c:33`, `src/backends/video/textures/loader.c:54`, `src/client/sound/sound.c:756`, `src/client/cl_network.c:307`.
