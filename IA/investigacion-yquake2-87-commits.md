# Investigación: últimos 87 commits de yquake2 → aplicabilidad a makroncast

Fecha: 2026-08-08
Repo upstream: `/home/daniel/Documents/projects/q2_sourceports/yquake2` (rama `master`)
Repo fork: `/home/daniel/Documents/projects/makroncast`
Commit base revisado previamente: `e3289e558c43d3999ac75a8abd996494acbc145a`
HEAD analizado: `69599f5a` (Merge PR #1349 from BjossiAlfreds/strlist)

## 0. Estado del repo y proceso

- `git fetch --all` en yquake2 → rama `master` ya estaba en `origin/master`. Árbol limpio.
- **`git pull` es un no-op**: no hay commits nuevos por traer, HEAD ya es `69599f5a`.
- Número de commits entre base y HEAD: **87**.
- Archivos tocados: 45 (3185 insertions, 2904 deletions).

## 1. Resumen ejecutivo

| Tema | # commits | Aplicabilidad |
|---|---|---|
| Refactor menú (menu.c/qmenu.c, player config, `M_Free`, callbacks) | ~40 | ❌ NO aplica |
| API strlist/`FS_ListFilesx`/`strlist_t` + `Q_realloc0` | ~18 | ⚠️ Opcional, baja prioridad |
| GL3/GLES3 (batch, scrap32, gl_showtris, highp) | ~20 | ❌ NO aplica |
| GL1 scrap 32-bit + workaround `R_Upload32` | 3 | ⚠️ Opcional (PC GL) |
| `SmoothColorImage` COLOR_DISTANCE 8 / heretic2 skys | 1 | ✅ YA aplicado |
| `FS_FileExists` / `FS_LoadFile2` (pad) | 1 | ⚠️ Aplica (pequeño) |
| Sound: eliminar `ogg_shuffle 4`, fix SDL menu | 2 | ⚠️ Parcial |
| Newline tras timedemo (cl_network.c) | 1 | ✅ Trivial, aplicable |
| `zone.c` Q_realloc0 fix | 1 | ❌ NO aplica (ramcast) |
| CI/workflow, README, docs, .gitignore | 8 | ❌ NO aplica |

## 2. Análisis detallado

### 2.1 Refactor de menú (~40 commits) - NO APLICA

Commits de BjossiAlfreds (PR #1349 + serie "menu: ...") y otros:
`20c5cad0`, `9adebd6d`, `8ec54564`, `b4442945`, `342fe99b`, `a6fc7518`, `be2ce080`,
`884ea7e3`, `51d9711d`, `32ac14a3`, `82770f32`, `2f3df182`, `bcb15513`, `6dd2bf74`,
`c0c2c7c7`, `eecf0fe4`, `7dbcd546`, `932069cb`, `4fe9fb45`, `40bd11a4`, `5484f74d`,
`5e9888be`, `56ecc5f3`, `161b770f`, `2f5e72ae`, `cd5fdc22`, `e3c8f1db`, `c1157aa8`.

- Refactoriza `src/client/menu/menu.c` (±2200 líneas) y `qmenu.c`.
- **Razón de NO aplicar**: makroncast no usa el menú de yquake2; tiene sistema propio
  (`src/client/menu/ui_main.c` + `ui_script.c`, header `local.h`). No existen
  `menu.c`, `qmenu.c`, `menuframework_s`, `Field_InitState`, etc.
- Incluye `M_Free()` llamado desde `CL_Shutdown` (`cl_main.c`) → irrelevante aquí.
- Fix "menu sounds not playing in SDL mode" (`e3c8f1db`) → vinculado al menú upstream, no aplica.

### 2.2 API strlist_t / FS_ListFilesx (~18 commits) - OPCIONAL, baja prioridad

Commits: `69d4982f` (strlist_t API), `2e2ea880` (FS_ListFilesx/x2), `6d0e0d48`
(Q_realloc0), `aec29751` (FS_ListModsx), `8cb48410`, `83f74b86`, `04d59881`,
`0eac6714`, `d4001462`, `3f1fa575` (reemplaza FS_ListFiles/2 por FS_ListFilesx/2
+ elimina FS_FreeList), `861a402b` (Q_strupr/Q_strlwr), `2d52e6b8`, `16210774`,
`aea72afd`, `9af51c27`, `b5d381aa`, `c228e24e`, `f4ce9bd0` (Q_strrchrs).

Nueva API en yquake2 HEAD:
```c
typedef struct { char **data; int num; int cap; } strlist_t;
void    StrList_Init(strlist_t *sl, int cap);
void    StrList_Free(strlist_t *sl);
void    StrList_Compress(strlist_t *sl);
int     StrList_Find(const strlist_t *sl, sl_eqfunc eq, const char *s);
int     StrList_Contains(const strlist_t *sl, const char *s);
void *  Q_realloc0(void *ptr, size_t prev_n, size_t new_n);

strlist_t FS_ListFiles(const char *findname, unsigned musthave, unsigned canthave);
strlist_t FS_ListFiles2(const char *findname, unsigned musthave, unsigned canthave);
strlist_t FS_ListMods(void);
```

**Estado en makroncast**:
- Makroncast usa su propia API: `char **FS_ListFiles(findname, int *numfiles, ...)`
  y `char **FS_ListFiles2(findname, int *numfiles, ...)` + `FS_FreeList`
  (`src/backends/filesystem/header/filesystem.h:37-41`).
- **No existe** `strlist_t`, `StrList_*`, `Q_realloc0`, `FS_ListFilesx`, `FS_ListModsx`.
- Callers ya adaptados al estilo propio: `cmdparser.c:1023` y `sv_cmd.c:336`.
- **Riesgo**: la nueva API usa `realloc`/`malloc` (que en makroncast van por
  `--wrap` → ramcast). Es un rewrite de `fs_api.c` completo. Valor = alineación
  upstream y `Q_realloc0`; no aporta rendimiento.
- **Veredicto**: NO recomendado salvo que se quiera alineación total con upstream.

### 2.3 GL3/GLES3 (~20 commits) - NO APLICA

`7a63b6ea` merge #1339, `9b891e59`, `e6296d24`, `b0ca130c`, `e8bca839`,
`cb97457a`, `964492e0`, `2013aece`, `a40a0621`, `d7163fa2`, `2873c455`,
`3bb54a62`, `e369b407`, `bc301408`, `afee6e3c`, `2e9138a4`, `84e1b2bd`,
`bcaa7d77`, `6bebceb6`, `70357012`, `480e5c9a`.

- Batcheo de drawcalls 3D/2D, scrap 32-bit en GL3, `gl_showtris`,
  `gl3_show_draw_stats`, precision highp en GLES3, `glInvalidateFramebuffer`.
- Makroncast no compila GL3 (`src/backends/video/gl/` es el gl1 propio).
- **NO aplica** directamente. El concepto de batcheo 2D/3D podría inspirar
  optimizaciones del gl propio, pero sería trabajo nuevo, no port.

### 2.4 GL1 scrap 32-bit + workaround R_Upload32 (3 commits) - OPCIONAL

- `b2179eee` "gl1: make scrap 32 bit"
- `88c5c67e` "gl1: workaround for R_Upload32 side effects"
- `84da5e60` "gl1: support scrap with RDraw_CharScaled"

**Estado en makroncast** (`src/backends/video/gl/gl_scrap.c`):
- Scrap sigue siendo **8-bit paletted** (`byte *scrap_texels`), subido con
  `R_Upload8(..., palette)`. Ideal para PVR/DC (pipeline de paleta).
- Ya tiene `R_Upload32Native` y `R_Upload32Soft` (`gl_image.c:663,700`) +
  dispatch `R_Upload32` (`gl_image.c:900`) - divergente del gl1 de yquake2.
- El cambio de yquake2 optimiza el camino PC/GL (evita efectos laterales de
  `R_Upload32` al subir scrap de 8-bit). En makroncast la ruta paletted es
  intencional para DC.
- **Veredicto**: solo tiene sentido si se quiere mejorar el camino PC GL.
  No urgente.

### 2.5 SmoothColorImage / heretic2 skys (1 commit) - YA APLICADO

- `100c76d3` "renders: fix issues with heretic II skys":
  - `COLOR_DISTANCE` 16 → **8**
  - condiciones `< COLOR_DISTANCE` (antes `<=`) + requisito adicional
    `abs(step) > 1` para no suavizar cambios de 1 nivel.
- **Makroncast ya lo tiene**: `src/backends/video/textures/loader.c:54`
  `#define COLOR_DISTANCE 8` y las líneas 140-141 con la condición nueva
  (`< COLOR_DISTANCE` + bloque `> 1`). Coincide con yquake2 HEAD.

### 2.6 FS_FileExists / FS_LoadFile2 (pad) (1 commit) - APLICA (pequeño)

- `c228e24e` "common: FS_FileExists is now a macro over a new FS_LoadFile2 function".
- yquake2: `int FS_LoadFile2(const char *path, void **buffer, int pad)` +
  `#define FS_FileExists(path) (FS_LoadFile2(path, NULL, 0) >= 0)`.
  `FS_LoadFile` ahora delega con pad=1 (null byte de seguridad).
- Callers afectados: `sound.c` (`S_RegisterSexedSound`), `cl_download.c`,
  `curl/download.c`, `cmdparser.c`, `sv_cmd.c`, `menu.c`.

**Estado en makroncast**:
- `filesystem.h:48` solo `int FS_LoadFile(const char *path, void **buffer)`.
- No existe `FS_LoadFile2` ni `FS_FileExists`.
- Makroncast ya resolvió la falta de null-terminator manualmente en
  `cmdparser.c:402-406` (copia con `Z_Malloc(len + 2)`).
- `sound.c:756` usa `len = FS_LoadFile(&sexedFilename[1], NULL); if (len != -1)`.
- **Portar** = añadir `FS_LoadFile2` en `fs_api.c` + macro en header + actualizar
  `sound.c`, `cl_download.c`, `curl/download.c` (todos existen en makroncast).
  Bajo esfuerzo, mejora legibilidad, sin impacto DC.

### 2.7 Sound: ogg_shuffle (2 commits) - PARCIAL

- `e155d717` elimina `ogg_shuffle 4` ("random with true randomness" confuso).
- `e27fdcce` renombra 'OGG shuffle' → 'OGG playback mode'.
- Simplificación del caso `3` (random): elimina bucle con retries.

**Estado en makroncast**: usa cvar propio `s_music_shuffle`
(`src/backends/sound/snd_cvar.c:25,49`), sistema de música propio
(`src/backends/sound/music/music_main.c`). **No tiene** el modo `4`.
- El nombre `s_music_shuffle` es booleano, no un selector de modos.
- **Veredicto**: no aplica directo; solo el espíritu (simplificar el random) si
  en el futuro se reimplementa el shuffle.

### 2.8 Newline tras timedemo (1 commit) - APLICA (trivial)

- `13b640db` "After playing a demo, add newline after stats": en
  `cl_network.c`, el print de stats de timedemo añade `\n` extra.
- yquake2: `"%i frames, %3.1f seconds: %3.1f fps\n\n"`.
- Makroncast: `src/client/cl_network.c:307` usa `"...fps\n"` (sin el doble \n).
- **Cambio de 1 línea, riesgo nulo.**

### 2.9 zone.c Q_realloc0 fix (1 commit) - NO APLICA

- `zone.c:172` `Z_TagRealloc` usa `Q_realloc0` en vez de `realloc`+`memset`.
- Makroncast **no tiene** `zone.c` (reemplazado por ramcast / `memory.h`).
- **NO aplica**.

### 2.10 Otros no aplicables

- CI/workflows (`480e5c9a`, `9b891e59` work, `0lvin`), `.gitignore` (`c9eb2b96`),
  README, guía de contribución (`5e9888be`) → fuera de alcance de makroncast.
- `4fce9bd0` (Q_strrchrs) y `861a402b` (Q_strupr) → helpers del bloque strlist.
- `f57b43fd` fix PREfast, `5e9888be` typo → cosméticos.
- `e6296d24`/`e8bca839` etc. → GL3.

## 3. Comparativa de helpers Q_* (makroncast vs yquake2 HEAD)

| Helper | makroncast | yquake2 HEAD |
|---|---|---|
| `Q_strlwr` | ✅ `char *Q_strlwr(char *)` (`shared.c:1211`) | `void Q_strlwr(char *)` |
| `Q_strupr` | ❌ | ✅ nuevo |
| `Q_strchrs` | ✅ `const char *` (`shared.c:1359`) | `char *` |
| `Q_strrchrs` | ❌ | ✅ nuevo |
| `COM_StripExtension2` | ❌ (solo `COM_StripExtension`, `shared.c:735`) | ✅ nuevo |
| `Q_realloc0` | ❌ | ✅ nuevo |
| `strlist_t`/`StrList_*` | ❌ | ✅ |

## 4. Conclusiones y recomendaciones

### Candidatos a implementar
1. **Newline timedemo** (`cl_network.c:307`): trivial, 1 línea. ✅
2. **`FS_LoadFile2`/`FS_FileExists`**: port pequeño a `fs_api.c` + header,
   actualizar `sound.c:756`, `cl_download.c`, `curl/download.c`. Bajo riesgo. ⚠️

### Descartados / diferidos
- Menú (~40 commits): sistema propio de makroncast. ❌
- GL3 (~20 commits): no existe gl3. ❌
- strlist_t / FS_ListFilesx (~18 commits): rewrite de fs_api + fricción con ramcast. ❌
- GL1 scrap32: solo interés PC-GL. Diferido. ⚠️
- ogg_shuffle: sistema de música propio. Diferido. ⚠️
- zone.c: reemplazado por ramcast. ❌

### Ya aplicado
- `SmoothColorImage`/heretic2 skys: makroncast ya tiene la versión nueva. ✅

## 5. Referencias útiles

- Base previa: `e3289e558c43d3999ac75a8abd996494acbc145a`
- HEAD: `69599f5a`
- Archivos yquake2 clave: `src/common/filesystem.c`, `src/common/header/shared.h`,
  `src/common/shared/shared.c`, `src/common/cmdparser.c`, `src/server/sv_cmd.c`,
  `src/client/refresh/gl1/gl1_scrap.c`, `src/client/refresh/files/stb.c`,
  `src/client/sound/ogg.c`, `src/client/sound/sound.c`, `src/client/cl_network.c`.
- Archivos makroncast equivalentes: `src/backends/filesystem/fs_api.c`,
  `src/backends/filesystem/header/filesystem.h`, `src/common/shared/shared.c`,
  `src/backends/video/textures/loader.c`, `src/backends/video/gl/gl_scrap.c`,
  `src/client/sound/sound.c`, `src/client/cl_network.c:307`.
