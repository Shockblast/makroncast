# Investigación: bugs pendientes de bugs.txt

> Estado: investigación read-only (sin fix aplicado) excepto bugs 6 y 7 (resueltos) y el
> hunk-buffering de `FS_LoadFileHunk` (carga de BSP/modelos desde el hunk).
> Fecha: 2026-08-06.

## Resumen

| Bug | Título | Estado |
|-----|--------|--------|
| 1 | Blob shadows z-fight entre sí | Abierto (fix propuesto) |
| 2 | Blob shadow transparencia delante del agua | Abierto (fix propuesto) |
| 3 | Blob shadows no escalan por tamaño de entidad | Dudoso — ambos renderers aplican `scale` |
| 4 | `G_Spawn: no free edicts` | **PRIORIDAD ALTA** |
| 5 | Crash al cargar `space` (gdblog1) | **= bug 8** — probablemente resuelto por fixes previos, endurecer guard |
| 6 | Downloads `.tga` (busca tga, hay pcx/dds/pvr) | Resuelto (`fs_api.c` fallback `.tga→.dds`) |
| 7 | Ruta de textura con caracteres al azar | Resuelto (`cl_download.c:488` `map_surfaces` ** vs lista-corrupta) |
| 8 | Crash al cargar `space` (gdblog2) | **= 5** (mismos logs) |
| 9 | Memory leak con `vid_restart` | **PRIORIDAD ALTA** |

---

## Bugs 5 y 8 — crash al cargar `maps/space` (SON EL MISMO BUG)

`gdblog1.txt` y `gdblog2.txt` son byte a byte el mismo crash:

```
#0  R_BuildLightMap        (gl_light.c:322)   <-- SURF->samples = 0x2a3 (se intenta leer garbage)
#1  LM_CreateSurfaceLightmap (gl_lightmap.c:297)
#2  Mod_LoadFaces          (gl_model.c:329)   count=10597, i=1489815
#3  Mod_LoadBrushModelImplementation
#4  Mod_ForName("maps/space.bsp")             modfilelen=1756102  <- = tamaño de space.bsplite
#5  R_BeginRegistration("space")
#6  CL_PrepRefresh          (cl_view.c:247)
#7  CL_RequestNextDownload  (cl_download.c:529)  // fn con basura: ".../textures/\0???s" -> bug 7
#8  CL_ParseDownload
```

### Causa raíz

`space` solo existe como **`space.bsplite`** en el mirror (`gamedata/quake2/baseq2/maps/`,
1.75 MB) + `space.light` (1.48 MB). No hay `space.bsp`. En `modfilelen=1756102` coincide con
el tamaño de `space.bsplite`, o sea el fallback `.bsp → .bsplite` (`fs_api.c`) cargó el bsplite.

En un `.bsplite` el `LUMP_LIGHTING` está vacío ⇒ `Mod_LoadLighting` deja `mod->lightdata = NULL`.
Por eso en `gl_model.c:295`:

```c
out->samples = (i == -1) ? NULL : loadmodel->lightdata + i;
```

Si el `.light` no se cargó (por lo que sea), `lightdata == NULL` y para una cara con
`lightofs != -1` da `samples = NULL + lightofs ≈ 0x2a3` → crash al desreferenciar en
`R_BuildLightMap`.

El revert `1aa59cd3` **eliminó el guard** que existía en la rama de las fases BSP:

```diff
-  out->samples = (i == -1 && !loadmodel->lightdata) ? NULL : loadmodel->lightdata + i;
+  out->samples = (i == -1) ? NULL : loadmodel->lightdata + i;
```

Ese guard (`|| !loadmodel->lightdata`) es exactamente lo que evita `NULL + lightofs`.

### Por qué hoy "puede que ya no crashee"

- El fallback de `.light` externo en `gl_model.c:484-506` carga `space.light` → `lightdata`
  válida (Hunk_Alloc) → `samples` válidas. Ese fallback sobrevivió al revert.
- El fix del bug 7 (`cl_download.c:488`) elimina la corrupción del flujo de descarga que
  aparece en el frame #7.

### Fix pendiente (endurecer)

1. `gl_model.c:295`: restaurar el guard `(i == -1 || !loadmodel->lightdata) ? NULL : ...`.
2. `gl_light.c` `R_BuildLightMap`: si `surf->samples == NULL`, rellenar `s_blocklights` a
   fullbright (blanco) en vez de desreferenciar (`maps` no lucen).

---

## Bug 1 — z-fighting entre blob shadows

- La sombra se dibuja con `R_DrawAliasModel` (blob `tris.md2` disco ~20u).
- En GL el buffer del alias translúcido (`gl_buffer.c:183-187`) hace blend pero **NO**
  `glDepthMask(GL_FALSE)` → la sombra **escribe profundidad**.
- El pase translúcido de entidades sí desactiva la escritura (`gl_main.c:322`/`370`).
- Dos discos casi coplanares en el suelo ⇒ z-fighting.

**Fix:** en `gl_buffer.c` para `buf_alias` + `RF_TRANSLUCENT`, o en
`R_DrawBlobShadowQuad` (`gl_main.c:925`), envolver con `glDepthMask(GL_FALSE)`/`(TRUE)`.
El dark soft ya tiene `ent.origin[2] += 0.5`.

---

## Bug 2 — la sombra delante del agua

**Orden en GL `R_RenderView` (`gl_main.c:1122-1142`):**
```
R_DrawWorld();               // opaco
R_DrawEntitiesOnList(false); // opacos
R_DrawBlobShadows()    <- gl_main.c:1128  (la sombra aquí, pase único, DEPTH TRUE)
R_DrawParticles();          // pass 1
R_DrawEntitiesOnList(true); // pass 1 sprites translúcidos
R_DrawAlphaSurfaces();      // agua: glDepthMask(GL_TRUE) (gl_surf.c:544)
R_DrawEntitiesOnList(true); // pass 2
R_DrawParticles();          // pass 2
```
En Soft igual (`sw_main.c:1530-1556`, `R_DrawBlobShadows` en 1532».

### Método del sprite de la BFG (lo que el usuario pide replicar)

- `EF_BFG` → `RF_TRANSLUCENT` + `alpha .30` (`cl_entities.c:321-325`).
- Sprite BFG draw (`gl_main.c:87-196`): `GL_BLEND`+`SRC_ALPHA/ONE_MINUS_SRC_ALPHA`,
  `glColor4f(1,1,1,alpha)`, `TEX_ENV(GL_MODULATE)`, upgrade `GL_ALPHA_TEST` off (alpha!=1).
- Se dibuja en **ambos passes translúcidos** (`gl_main.c:255`/`370`) con `glDepthMask(GL_FALSE)`,
  encerrando al agua → compone bien delante del agua.

**Fix:** mover `R_DrawBlobShadows` para que se dibuje como entidad translúcida en los dos
passes (alrededor de `R_DrawAlphaSurfaces`), con `glDepthMask(GL_FALSE)` y blend translúcido.
Eso arregla a la vez bug 1 (z-fight) y bug 2 (agua).

---

## Bug 3 — la sombra no escala por tamaño de la entidad (dudoso)

De facto ambos renderers **sí aplican** `ent.scale`:

- GL: `gl_mesh.c:726-730` → `glScalef(scale, scale, scale)` tras `R_RotateForEntity`.
- Soft: `sw_alias.c:424-438` → multiplica columnas de la transform usando `currententity->scale`.
- Quad: `ent.scale = shadow->radius / 20.0f` (`gl_main.c:947`, `sw_main.c:383`).
- `shadow->radius = ancho_del_modelo * 0.5 + 8` (`r_shadows.c:71-82`).

Si el bug persiste, el problema no es `scale` sino:
- `radius` se deriva del bounding box del alias (poco representativo, e.g. monstruo ancho.
- la elevación fija `+0.5` Z y la orientación por normal pueden hacer que el quad plano
  "flote" desde ángulos bajos.

Pendiente de verificación empírica (entidades de tamaños distintos, e.g. tank vs soldier).

---

## Bug 4 — "G_Spawn: no free edicts" (PRIORIDAD ALTA)

### Ciclo de vida de edicts entre mapas (NO es fuga de mapa a mapa)

- `savegame.c:310-337` `InitAllocations` → `g_edicts = GAME_TagMalloc(num_e*sizeof(edict_t), TAG_GAME)`,
  `game.maxentities = num_e`, `num_edicts`.
- `savegame.c:374`: `maxentities = Cvar_Get("maxentities", "1024", CVAR_LATCH)` — **default 1024
  en ambas plataformas**; pero `MAX_EDICTS` = 1024 (PC) y **768 (DC, `limits_dc.h:10`)**.
- Cada carga de mapa `SpawnEntities()` (`g_spawn.c:349-484`):
  - `g_spawn.c:385` `Mem_Zero(g_edicts, ...)` — **borra TODO el array**.
  - `g_spawn.c:386` `G_ResetFreeLists()`, `g_spawn.c:387` `num_edicts = maxclients+1`.

⇒ **No existe acumulación de slots entre mapas.** El problema es **dentro de un mapa**.

### La divergencia de Makroncast vs Yamagi vanilla

- `g_utils.c:521-525`: `POLICY_DEFAULT` 0 / `POLICY_DESPERATE` 1; listas `hot`/`cold`.
- `FreeList_Recirculate()` (`g_utils.c:548-569`): migra hot→cold solo si `level.time - e->freetime > .5`.
- `G_FindFreeEdict()` (`g_utils.c:571-602`): busca en cold primero; con DESPERATE también hot.
- `G_SpawnOptional()` (`g_utils.c:604-623`): cold → si `num_edicts>=maxentities` usa hot → si no `&g_edicts[num_edicts++]`.
- `G_Spawn()` (`g_utils.c:625-636`): `GAMER_Error("no free edicts")` en 632.

Vanilla escanea `g_edicts[0..num)` buscando el primer slot `!inuse`. Makroncast **solo
reutiliza slots de las listas hot/cold** y `num_edicts` es un ratchet (nunca decrece). Si
las listas están vacías pero existe un slot `!inuse` suelto, no lo usa → con bursts de
spawn (granadas/rockets/BFG, débris, drops) `num_edicts` trepó al tope y se llega al error.

### Fix

1. En `G_SpawnOptional`/`G_FindFreeEdict`: cuando las listas estén vacías, escanear
   `g_edicts[2..num_edicts)` en busca de cualquier slot `!inuse` (como vanilla).
2. Alinear `Cvar maxentities` con `MAX_EDICTS` en DC (1024 vs 768) para que `game.maxentities`
   no supere el array real.

---

## Bug 9 — memory leak con `vid_restart` (PRIORIDAD ALTA)

### Flujo

- `vid_restart` → `VID_Restart_f` (`vid.c:200-204`).
- `VID_CheckChanges()` (`vid.c:148-181`): `VID_Shutdown` → `R_Shutdown`+`GLimp_Shutdown`;
  luego `VID_Init` → `GLimp_Init`+`VID_LoadRenderer` → `R_Init`. Fija `cl.refresh_prepped=false`...
- El comentario (`vid.c:166-173`) dice **"Preserve hunk and mod_known[] ... re-read only textures"**.
- Siguiente frame `CL_PrepRefresh` (`cl_view.c:224`) → `R_BeginRegistration` (247), re-registra modelos.

### La contradicción (causa raíz del leak)

- `R_Init()` llama **`Mod_Init()`** en ambos renderers (`sw_main.c:425`, `gl_main.c:1514`).
- `Mod_Init()` (`r_model.c:24-45`)** `Mem_Zero(mod_known, ...)` (34) y `mod_numknown=0` (43) ⇒
  **borra el registro de modelos cacheados**.
- ⇒ `Mod_ForName` no encuentra el BSP por nombre (`r_model.c:90-95`) ⇒ vuelve a
  `Mod_LoadBrushModelImplementation` ⇒ `Hunk_Begin`/`Hunk_Alloc` en el hunk **sin liberar la
  versión anterior** (el hunk no se limpia en vid_restart; solo `CM_LoadMap` hace `Mem_Begin`).
- `Hunk_Free` es **no-op** (`memory.h:201`).
- `Mod_FreeAll()` está **comentado** en ambos renderer:
  - `sw_main.c:552` (`/* Mod_FreeAll (); */`)
  - `gl_main.c:1545`
- `R_InitCaches()` reserva `CACHE_SIZE` (512 KB+) en el hunk cada `R_Init`, abandonando la anterior
  (`sw_surf.c:340-343`, `sw_main.c:1621-1623`).

Lo sí se libera: `R_ShutdownImages()` (`r_image.c:52-64`) libera el array `r_images` y lo re-crea.

### Fix (comentario del diseño no coincide con la implementación)

1. Que `Mod_Init()` no borre `mod_known[]` / `mod_numknown` **durante vid_restart** (solo en
   cambio de renderer/game init), de modo que `CL_PrepRefresh` reutilice los `model_t`
   cacheados y `R_ForName` no recargue el BSP.
   - Implementación segura: `R_Init` no debe llamar a `Mod_Init` en la ruta de `vid_restart`
     (o `Mod_Init` debe preservare), mientras `R_ShutdownImages` ya libera texturas.
2. `R_InitCaches` (`sw_surf.c`) debería reutilizar/liberar la cache previa en lugar de
   abandonarla.

---

## Referencias de código

- `src/backends/video/refresh/r_shadows.c` — dispatcher de sombras.
- `src/backends/video/gl/gl_main.c:915-957` (`R_DrawBlobShadowQuad`), `gl_main.c:1112-1142` (orden de dibujo).
- `src/backends/video/soft/sw_main.c:355-393`, `sw_main.c:1512-153` (orden).
- `src/backends/video/gl/gl_buffer.c:183-187`, `gl_mesh.c:726-730`.
- `src/backends/video/soft/sw_alias.c:427-438`.
- `src/backends/video/gl/gl_light.c`, `gl_lightmap.c`, `gl_model.c:295,484-506`.
- `src/backends/video/refresh/r_model.c:24-45` (`Mod_Init`), `90-151` (`Mod_ForName`).
- `src/game/g_utils.c:521-636`, `src/game/g_spawn.c:349-484`, `src/game/header/local.h:87` (`BODY_QUEUE_SIZE`).
- `src/game/savegame/savegame.c:310-374`.
- `src/backends/cpu/limits_dc.h:10` / `limits_pc.h:10` (`MAX_EDICTS`).
- `src/common/header/memory.h:189-203` (hunk no-op `Hunk_Free`).
- `src/backends/video/vid.c:148-204` (vid_restart / CheckChanges).
- `src/backends/video/soft/sw_surf.c:340-343`, `sw_main.c:425` (`Mod_Init`).
- `src/backends/video/gl/gl_main.c:1514` (`Mod_Init`).