# Investigación upstream yquake2 → Makroncast (rango hasta 78f8a415)

Fecha: 2026-12-27
Upstream: `/home/daniel/Documents/projects/q2_sourceports/yquake2`
Rama upstream: `master` = `78f8a415` (`8.82pre`)
Rango revisado completo: `b0791307..78f8a415` (**112 commits**)
Rango nuevo respecto al clon local previo: `7e75145c..78f8a415` (**34 commits**)
Documento previo (rango anterior): `IA/archivado/investigacion-yquake2-upstream-e3289e5-b0791307.md`

---

## 0. Estado de los repos

### yquake2 (referencia)
- Antes del pull: `7e75145c` (Merge PR #1399, 2026-11-22), con un cambio local en
  `Makefile`: `WITH_SDL3:=no`.
- Se hizo `git stash` del cambio local, `git pull --ff-only` (`7e75145c..78f8a415`)
  y `git stash pop`; el cambio local `WITH_SDL3:=no` se preservó.
- El pull trajo, entre otros, los fixes #1401-#1416, la release 8.80/8.81
  (tags `QUAKE2_8_80`, `QUAKE2_8_81`) y el bump a `8.82pre`.

### Makroncast (punto de sincronización reconstruido)
Makroncast ya no compila desde `yquake2/src/`; la referencia se había ido
sincronizando por cherry-picks parciales. Punto reconstruido:

- `7518dd39` — `yquake2 update` (2026-10-07): portó el bloque de fixes de
  Oct-2/Oct-7 (ver §3).
- `493fbfd9` — `yq2: port upstream fixes (hornet, plat_go_up, demofile, overflow)`
  (2026-11-21): portó `20bc95df`, `c0bcf7a9`, `85797b0f` y la mitad `sv_send`
  de `c32c64d0`.
- `2a257563` — `client: use Q_clamp for clamped variables` (2026-12-02): port
  parcial de `2b410338` (solo 4 ficheros de cliente).
- `63a17d00` — `yq2: port TimSC bound-check fixes (#1401-#1406)` (2026-12-02):
  portó #1402, #1404, #1405 y #1406; #1401 (`M_PushMenu`) se descartó por UI
  propia.
- `5f8940d7` — `yq2: port remaster collision/multicast hardening` (2026-12-02):
  endurecimiento de `collision.c`/`sv_send.c` adaptado de yquake2remaster, no
  de la rama classic.

---

## 1. Resumen ejecutivo

| Bloque | Commits | Estado en Makroncast |
|---|---|---|
| Fixes #1401-#1406 | 6 | #1402/#1404/#1405/#1406 portados; #1401/#1403 ya cubiertos |
| Fixes #1407-#1416 | 6 | 4 N/A (UI); 3 aplicables portados en esta revisión (ver §2) |
| Hornet / plat_go_up / demofile / overflow | 4 | Ya portados en `493fbfd9` |
| Q_clamp (`2b410338`) | 1 | Portado parcialmente en `2a257563`; hunks restantes portados aquí |
| GL1 batch draws (`7e8861cb`) | 1 | Mitad GL1 portada aquí; GL3 N/A |
| GL/AL logging (`a6a2363c`, `6a951932`, `38702cca`) | 3 | Candidato opcional (no portado) |
| Miniz/minizip (`c355db25`, `75f49205`, `f4d38150`, `66416757`) | 4 | Portado a 3.1.2 + minizip; excluido de DC (§2.6) |
| PC32 alignment (`8f560d5e`, `90ec5014`, `78f8a415`) | 3 | Candidato opcional; `-mstackrealign` para PC32 |
| Limpiezas (`3189e176`, `7fbd2e4d`, `4a07bebc`) | 3 | Evaluadas; valor bajo, no portadas (§4) |
| Menú/UI, GL3, soft, SDL input, renderers, Windows/CI, versión | resto | No aplican o ya portados |

Builds verificados tras los cambios de §2:

- `./mkdc pc` ✅
- `./mkdc pc --release` ✅
- `./mkdc dc` ✅
- `./mkdc dc --release` ✅
- `./mkdc lint` ✅

El código de §2 se commiteó en `950ae7bc`; §2.6 es el trabajo posterior
(miniz/minizip + exclusión de PK3/miniz en DC).

---

## 2. Cambios portados en esta revisión

### 2.1 `0c9ee00e` — server: save/load rechaza savedir inválido
- Upstream: faltaba `return` tras imprimir `"Bad savedir.\n"` en
  `SV_Loadgame_f` y `SV_Savegame_f`; el path se usaba igualmente.
- Makroncast: mismo bug en `src/server/sv_save.c` (saves clásicos, opt-in).
- Aplicado: `return;` en ambos sitios.

### 2.2 `db139f57` — client: fix leak en `CL_ResetPrecacheCheck`
- Upstream: `precache_model` se ponía a `NULL` sin `FS_FreeFile`.
- Makroncast: `src/client/cl_main.c` tenía el mismo leak. Además
  `CL_Precache_f()` reseteaba el puntero directamente; se adaptó para llamar a
  `CL_ResetPrecacheCheck()` (libera si había un modelo cargado).
- Relacionado: `b5ef1149` (md2 rechazado dejaba `precache_model` colgado) ya
  está cubierto en Makroncast por `CL_ParsePrecacheModelSkins`, que libera y
  anula el puntero ante versión/magic inválidos.

### 2.3 `d15fffe8` + `7ec38da1` — filesystem: cerrar handles del mod
- Upstream: al cambiar de gamedir se cerraban handles con el índice incorrecto;
  el refactor posterior unificó el recorrido 1..`MAX_HANDLES` y comprueba
  `file != NULL || zip != NULL`.
- Makroncast: `src/backends/filesystem/fs_api.c` ya usaba el índice correcto
  (`FS_FCloseFile(i + 1)`), pero solo comprobaba `file != NULL`.
- Aplicado: condición extendida para cerrar también handles `zip`/pk3.

### 2.4 `2b410338` — Q_clamp (hunks restantes)
- `2a257563` solo portó `cl_entities.c`, `cl_input.c`, `cl_inventory.c` y
  `cl_tempentities.c`.
- Aplicado ahora:
  - `src/common/collision.c`: `frac`/`frac2` con `Q_clamp(..., 0, 1)` en
    `CM_RecursiveHullCheck`.
  - `src/game/g_spawn.c`: `skill_level` con
    `Q_clamp(skill_level, SKILL_EASY, SKILL_HARDPLUS)`.
  - `src/server/sv_main.c`: comprobación de `svs.gamemode` con
    `GAMEMODE_SP`/`GAMEMODE_DM` y typo `entity deltas`.
- No aplican: `sdl2.c`/`sdl3.c`, `soft/sw_misc.c`, `vid.c` upstream (Makroncast
  tiene `vid.c` propio y sin lista de renderers).

### 2.5 `7e8861cb` — GL1: batch draw calls / triangle strips
- Upstream: unifica `R_ApplyGLBuffer` con máscara de flags y desenrolla la
  generación de índices de `GL_TRIANGLE_STRIP` (2 triángulos por iteración, sin
  `% 2`), con triángulo restante si `vertices_num` es impar.
- Makroncast: `src/backends/video/gl/gl_buffer.c` tenía el mismo patrón antiguo.
- Aplicado: máscara `batch_flags` (`bat_texture`…`bat_texenv`), preservando los
  añadidos propios de Makroncast (`buf_2d`, `R_WaterBrightness`,
  `tilerendering`/overbright, `gl_config.env_combine`); desenrollado de
  `GL_TRIANGLE_STRIP`; mensaje de primitiva desconocida a `Com_Printf`.
- Parte GL3 de `7e8861cb`: N/A.
- Cambio visual-neutral; pendiente de validación visual en HW/GLdc.

### 2.6 Miniz 3.0.2 → 3.1.2 + minizip, y exclusión de PK3/ZIP en Dreamcast
- Se sincronizó `src/backends/filesystem/unzip/` con upstream:
  - miniz 3.0.2 → 3.1.2 (`c355db25`, `f4d38150`, `66416757`).
  - minizip zlib `99623ef7` (`75f49205`), incluyendo el nuevo `ints.h`.
  - `minizconf.h` / `miniz_export.h` ya eran idénticos.
- Se añadió `-DNOUNCRYPT` a `PLAT_CFLAGS` de PC (equivalent a `ZIPCFLAGS`
  upstream; minizip 1.2.11+ ya no define `NOUNCRYPT` dentro de `unzip.c`).
- Dreamcast solo usa PAK (`pak0.pak`), así que PK3/ZIP queda compilado fuera:
  - `objs_common.mk`: salen `files/pk3.o`, `unzip/unzip.o`, `unzip/ioapi.o`,
    `unzip/miniz/{miniz,miniz_tdef,miniz_tinfl}.o`.
  - `objs_pc.mk`: los seis objetos pasan a `PK3_OBJS_` (PC/PС32 solamente).
  - `header/local.h`, `files/pak.c`, `fs_api.c`: `#ifndef PLATFORM_DC`
    alrededor de `unzip.h`, campos `zip`/`pk3` de `fsHandle_t`/`fsPack_t`,
    enum `PK3`, `FS_LoadPK3`, y las ramas de apertura/lectura/seek/cierre PK3.
    El campo `zip` fuera de `fsHandle_t` en DC también elimina 4 B × 128
    handles = **512 B de BSS**.
- **Ahorro medido (DC PVR + AICA, sin unzip/pk3/miniz):**

  | Métrica | Antes | Después | Ahorro |
  |---|---:|---:|---:|
  | debug `.bin` | 1,426,188 B | 1,408,340 B | **−17,848 B** |
  | debug `.text` | 1,333,564 B | 1,314,916 B | −18,648 B |
  | debug `.data` | 87,976 B | 87,944 B | −32 B |
  | debug `.bss` | 946,448 B | 945,936 B | −512 B |
  | release `.bin` | 1,361,908 B | 1,344,144 B | −17,764 B* |

  *La medición release previa era de antes del commit `yq2` (impacto neto
  despreciable en PVR); debug es la comparación exacta antes/después de este
  cambio. A nivel de `.o`, los seis objetos sumaban 36,666 B de texto en
  debug (34,686 B en release) antes de `--gc-sections`.

---

## 3. Ya portado / ya presente antes de esta revisión

### En `7518dd39` (2026-10-07)
- `5ace2b9b` — GL1 `RDraw_TileClear` para scrap images → adaptado también a
  PVR (`gl_draw.c`, `pvr_draw.c`).
- `d0621486` — `floater` frame array un frame corto (`monster/float/float.c`).
- `157ad94e` — mute on focus loss / pausa al perder foco (`in_sdl_common.c`,
  port parcial PC).
- `35165c2e` + `5c3d9986` — sonidos sexed: usar `entnum` directo y quitar
  warning falso (`sound.c`).
- `cb0d4d63` — `ClientUserinfoChanged` una sola vez (`player/client.c`).
- `c9320fd8` — eliminar `TE_PLASMA_EXPLOSION` redundante.
- `c8d1554e` — enviar userinfo al reconectar (`userinfo_modified = true`).

### Portados después
- `493fbfd9`: `20bc95df` (hornet `allsolid`), `c0bcf7a9` (`plat_go_up` en tablas
  de savegame), `85797b0f` (límite de demofile), `c32c64d0` (mitad `sv_send`).
- `63a17d00`: `439e1661` (`SV_SetMaster_f`), `491b136d` (`CMod_LoadAreaPortals`),
  `b0d70800` (`CMod_LoadLeafs`), `c78b0784` (`SV_FilterPacket`), y limpieza de
  comentarios en MCBSP.
- `2a257563`: `2b410338` parcial (ver §2.4).
- `5f8940d7`: hardening remaster de colisión/multicast (no upstream classic).

---

## 4. Evaluación de commits de limpieza

### 4.1 `3189e176` — “make functions static where possible”
- Toca 50 ficheros, ~170 funciones; solo añade `static`. Sin cambio de
  comportamiento.
- **No es un cherry-pick directo en Makroncast**: hay referencias cross-TU que
  upstream no tiene:
  - `savegame_vmuapply.c` declara `extern` y llama a `Move_Calc`,
    `AngleMove_Calc`, `door_use_areaportals`, `door_go_down`, `plat_go_up`,
    `plat_go_down`, `target_laser_on/off`, etc.
  - Las tablas `savegame/tables/gamefunc_list.h` / `gamemove_list.h` toman
    direcciones de funciones desde otro TU.
  - Upstream mismo hizo `plat_go_up` `static` aquí y lo revirtió a global en
    `c0bcf7a9`, ya portado por Makroncast.
- Beneficio estimado bajo: Makroncast enlaza todos los `.o` directamente y no
  usa `-ffunction-sections`/`--gc-sections`; solo cambia inlining/emisión de
  símbolos internos y permite dropear estáticos no usados.
- **Decisión**: no portar en bloque. Alternativa si se persigue tamaño en DC:
  auditoría puntual con `-Wunused-function`/`-Wmissing-prototypes`, o medir
  `-ffunction-sections -fdata-sections -Wl,--gc-sections`.

### 4.2 `7fbd2e4d` — “Comment out unused functions”
- Desactiva/elimina funciones muertas y saca `gunner_move_runandshoot` y
  `flyer_move_stop` de las tablas de savegame.
- En Makroncast siguen existiendo sin referencias: `CL_NewDlight`,
  `SizeHUDString`, `DrawHUDString`, `SCR_DrawField`, `CL_ParseParticles`,
  `memsearch`, `makron_sight`, `flyer_stop`/`flyer_start`/`flyer_move_stop`,
  `gunner_runandshoot`/`gunner_move_runandshoot`, `mutant_swing`,
  `supertank_forward`, `CheckBlock`/`PrintPmove`.
- Beneficio: limpieza de ~150 líneas y probablemente <1 KB de `.text`/`.rodata`;
  sin fix ni rendimiento apreciable. Riesgo/ruido: toca tablas de savegame
  (formato clásico guarda nombres; esos `mmove_t` nunca se asignaban, pero es
  churn extra) y usa `#if 0` en vez de borrar.
- **Decisión**: opcional en commit aparte, mejor borrando de verdad y midiendo
  `.elf/.bin` antes/después.

### 4.3 `4a07bebc` — “Typos”
- 27 correcciones en comentarios/documentación; cero código ejecutable.
- En Makroncast aplican ~7 comentarios (`cl_download`, `frame`, `g_ai`,
  `g_func`, `g_misc`, `g_trigger`, `savegame`).
- Beneficio puramente cosmético y ruido de diff contra código divergente.
- **Decisión**: no portar.

---

## 5. Candidatos pendientes (no portados)

### 5.1 Logging de extensiones GL/AL (`a6a2363c`, `6a951932`, `38702cca`)
- `a6a2363c`: añade `Word_Count()` a `shared.c/h` y quita `()` de prototipos
  (`void func(void)`).
- `38702cca`: GL1 oculta `GL_EXTENSIONS` salvo `developer 1`/`gl_strings`,
  añade `gl_config.num_extensions`; útil para no ensuciar serial/log en DC
  (GLdc puede reportar una cadena larga).
- `6a951932`: N/A en OpenAL; el backend `AL/al_pc.c` de Makroncast no imprime
  extensiones (`QAL_SoundInfo` no existe).
- **Recomendación**: opcional; portar `Word_Count` + cambio GL si se quiere
  reducir ruido de arranque.

### 5.2 PC32 x86 (`8f560d5e`, `90ec5014`, `78f8a415`)
- `8f560d5e` + `78f8a415`: alineación 16B para `DG_dynarr`/HandmadeMath en
  GL3 → N/A.
- `90ec5014`: añade `-mstackrealign` a `i386` en el Makefile upstream. En
  Makroncast PC32 (`-m32`) no hay GL3, pero es una salvaguarda barata si se
  quiere paridad para builds x86 32-bit.

### 5.3 No aplicables / ya cubiertos
- **UI/menú**: `4426c84d`, `eb9484bc` (`M_PushMenu`/`M_PopMenu`), `6a26bcef`
  (video menu refactor) → Makroncast usa `ui_main.c`/`ui_script.c`.
- **GL3**: `42c5f9c5`, `edc7a3a2`, `99070e83`, `68c7ee73`, `8f560d5e`,
  `78f8a415`.
- **Soft renderer**: `47dd4fd4`.
- **SDL input**: `f35410b5`, `3662aee2`, `a008a8f2`, `831b94b9` (Makroncast
  tiene `in_sdl_common.c`/`in_maple_dc.c` propios).
- **Refactor de renderer handling**: `a03278af`, `53628e60`, `3a0857d9`,
  `c04aefb5` → `vid.c` de Makroncast es estático por binario.
- **OpenAL**: `6a951932`; **QAL prototypes** de `a6a2363c` no existen.
- **Windows/CI/dependabot/changelog/versión**: `4ba9a1f1`, `8a7a57f9`…,
  `22a9e2fa`, `eff418e0`, `a3647d66`, `076ac067`, `0ecce144`, `4d2ceed4`,
  `3c835020`, `627885e9`, `e57393af`, etc.
- **`b5ef1149`**: cubierto por el parser custom de precache models.
- **`d15fffe8` índice de handle**: Makroncast ya lo tenía correcto; solo se
  añadió cierre de `zip`.
- **`c32c64d0` mitad `sZone`**: Makroncast no tiene `sZone`; `SZ_GetSpace` es
  inline en `memory.h`.
- **`c04aefb5`** y **`3a0857d9`**: `vid.c` upstream no aplica.

---

## 6. Ficheros modificados en el árbol de trabajo

| Fichero | Cambio |
|---|---|
| `src/server/sv_save.c` | `return` tras `Bad savedir` en load/save |
| `src/client/cl_main.c` | `CL_ResetPrecacheCheck` libera `precache_model`; `CL_Precache_f` usa helper |
| `src/backends/filesystem/fs_api.c` | cerrar también handles `zip` al cambiar de mod |
| `src/common/collision.c` | `Q_clamp` en `CM_RecursiveHullCheck` |
| `src/game/g_spawn.c` | `Q_clamp` de `skill_level` |
| `src/server/sv_main.c` | `GAMEMODE_SP`/`GAMEMODE_DM` + typo |
| `src/backends/video/gl/gl_buffer.c` | flags de batch + `GL_TRIANGLE_STRIP` desenrollado |
| `src/backends/filesystem/unzip/**` | sync vendor miniz 3.1.2 + minizip + `ints.h` (§2.6) |
| `objs_common.mk`, `objs_pc.mk` | PK3/unzip/miniz solo en PC; fuera de DC |
| `src/backends/filesystem/header/local.h` | campos/enum/include/prototipo PK3 tras `#ifndef PLATFORM_DC` |
| `src/backends/filesystem/files/pak.c` | `pack->pk3` solo en PC |
| `src/backends/filesystem/fs_api.c` | ramas PK3/zip compiladas solo en PC |
| `Makefile` | `-DNOUNCRYPT` en `PLAT_CFLAGS` de PC |

Verificación: `./mkdc pc`, `./mkdc pc --release`, `./mkdc dc`,
`./mkdc dc --release`, `./mkdc lint` OK; sin prueba runtime/HW de los cambios
de GL/guardado.

---

## 7. Próximos pasos sugeridos

1. Commitear §2.6 (miniz/minizip + exclusión DC) como cambio separado.
2. Opcional: `-mstackrealign` en PC32 y/o limpieza de logging GL con `Word_Count`.
3. Opcional: auditar código muerto (`7fbd2e4d`) o habilitar
   `-ffunction-sections`/`--gc-sections` midiendo tamaño del `.elf/.bin`.
