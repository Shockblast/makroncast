# Makroncast Project Summary (Context for AI)
# ============================================

## Project Overview
**Makroncast** is a high-performance fork of **Yamagi Quake II** targetted at the **Sega Dreamcast**.
The core objective is to run the full game at speed on the **SH-4 CPU** architecture using **KallistiOS (KOS)**,
with two renderers (OpenGL/GLdc and native PowerVR), a native AICA sound backend, and pre-cooked
asset containers (MCBSP maps, MCMD2 models) that fit the console's 16 MB RAM.

## Architecture: Standalone Codebase

**All source code lives in `src/`.** Upstream Yamagi Quake II is not vendored
in this repository (the old `yquake2/` submodule was removed); nothing is
compiled from external engine trees.

### Mirror Layout

All runtime files (assets and binaries) live in a single `gamedata/quake2/` directory. Both debug and release binaries coexist with `_debug`/`_release` suffixes (e.g. `makroncast_dc_gldc_aica_debug.bin`). Assets are stored once - no more duplication across `q2debug/` and `q2release/`.

### Build matrix (2 renderers x 3 sound backends; renderer appended at link — see Renderer Architecture)

| # | Plataforma | `--rend` | `--snd` | Binario | Renderer / Sonido |
|---|---|---|---|---|---|
| 1 | PC | `gl` | - | `makroncast_pc{32,64}_gl_<mode>` | OpenAL desktop |
| 2 | DC | `gldc` | `aica` (default) | `makroncast_dc_gldc_aica_<mode>.<bin/elf>` | GLdc + AICA nativo |
| 3 | DC | `gldc` | `aldc` | `makroncast_dc_gldc_<mode>.<bin/elf>` | GLdc + ALDC (fallback) |
| 4 | DC | `pvr` | `aica` (default) | `makroncast_dc_pvr_aica_<mode>.<bin/elf>` | PVR nativo + AICA nativo |
| 5 | DC | `pvr` | `aldc` | `makroncast_dc_pvr_<mode>.<bin/elf>` | PVR nativo + ALDC (fallback) |

`SND_BACKEND=off` (DC only) appends `_off` to the DC binary name. The DC GLdc binary was renamed from `makroncast_dc_gl_*` to `makroncast_dc_gldc_*` to distinguish it
from desktop GL. `gl` is PC-only; on DC the renderer is always `gldc` (no alias).

## Orientation (read this first)

Entry chain: `main()` (`src/backends/os/main_pc.c:43`, `main_dc.c:132`)
→ `Qcommon_Init()` → `Qcommon_Mainloop()` (`src/common/frame.c:185`, `while(1)` + `Qcommon_Frame`).
Init order inside: `Qcommon_Init → Sys_Init → OS_Init` (register console commands there).

Suggested read order for a new task: `AGENTS.md` (this file) → `config.mk` →
`objs_common.mk` + `objs_{pc,dreamcast}.mk` → the subsystem section below matching your task →
`stuff/experiments/*/SPEC.md` if touching MCMD2/MCBSP/VMU (authoritative format specs).

Conventions:
- Commits follow `area: description` (e.g. `pvr: …`, `vmu: …`, `docs: …`, `cook: …`).
- Anti-rot rule for this file: prefer pointers (`see <file>`) over copying inventories.
  File-by-file lists rot; rules and entry points don't. Verify claims against the tree
  before extending any table.

## Build System

### File Structure
The build is split into three object-definition files, included by the `Makefile` based on platform:

| File                | Purpose                                                                                                      |
| ---------------------| --------------------------------------------------------------------------------------------------------------|
| `objs_common.mk`    | Object lists shared by both platforms (backend, common, game, client, server, sound, refresh files/loaders/managers, GL, metrics) |
| `objs_pc.mk`        | PC/Linux-specific object lists (`PLATFORM_OBJS_`, `CLIENT_PLATFORM_OBJS_`, `SOUND_PLATFORM_OBJS_`, `EDITOR_OBJS_`) |
| `objs_dreamcast.mk` | Dreamcast-specific object lists (same categories + `PVR_OBJS_`, `DC_DISPLAY_OBJS_`, `INPUT_DC_OBJS_`)          |

### Configuration
`config.mk` (local, gitignored; copy from `config.mk.example`) and `config.py.example` (Python defaults).
If `config.mk` is absent, the `Makefile` falls back to `config.mk.example`:

```
# config.mk.example defaults
PLATFORM := pc           # dreamcast or pc
SND_BACKEND := aica      # off | aldc (fallback) | aica (DC native, no -lAL; current default)
USE_ROQ := yes           # RoQ video playback
USE_CURL := yes          # HTTP downloads via libcurl (PC only)
USE_CLASSIC_SAVES := no  # classic .sav saves: VMU-only by default (no); opt in per build (./mkdc pc/dc/build --with-q2save) or per config (:= yes)
WITH_SDL2 := no          # DC input/video: yes = SDL2 fallback, no = native Maple/KOS (default)
PC_RAM_MB := 32          # Memory pool size for PC
PC_ARCH := 32            # 32 or 64 (example default 32; ./mkdc pc defaults to 64)
KOS_HEADROOM_KB := 16    # Top-of-RAM reserve for KOS raw heap (DC)
WITH_SERIAL := no        # SCIF serial debug (yes = debug logs/Flycast terminal; no = safe for DreamShell/SD)
WITH_RAMCAST_WRAP := yes # Route third-party malloc/free through ramcast (no = Valgrind/ASAN)
WITH_RAMCAST_DEBUG := no # libramcast_debug heap canaries/leak detection (opt in for debugging)
MCMD2 := no              # opt-in MCMD2 model support (./mkdc dc|pc --mcmd2 or make MCMD2=1); default MD2-only binary
```

Texture/path defaults in `config.py.example` (Python, tracked). Local overrides via `config.local.py` (gitignored).

Key directories:
- `ASSETS_DIR` - unified staging for cooked assets
- `QUAKE2_DIR` - single mirror with both binaries (suffixed `_debug`/`_release`) and all assets

Key video/tooling config options:
- `VID_GPU` - FFmpeg GPU acceleration: `""` (off), `"auto"`, `"cuda"`, `"vaapi"`, `"qsv"`, `"amf"`
- `VID_BRIGHTNESS` / `VID_CONTRAST` / `VID_GAMMA` - CIN→RoQ conversion filters

### Build Commands

All binaries and assets go to a single `gamedata/quake2/` mirror. Debug and release binaries coexist with `_debug`/`_release` suffixes.

**Makefile targets:**
- `make pc` - Build PC debug+release binaries (GL)
- `make pc.gl` - PC release single-renderer
- `make pc.debug.gl` - PC debug single-renderer
- `make pvr` - Dreamcast release (PVR, default)
- `make debug.pvr` - Dreamcast debug (PVR)

**Dev tool (`./mkdc`)** - single entry point for all operations (pipeline: `unpack` → `cook` → `sync` → `cdi` → `runpc/rundc`):
```
Build commands:  dc, pc, clean
Check commands:  lint, lint-menu, doctor, status
Run commands:    runpc, rundc, shell
Asset commands:  cook, dedup, sync, cdi, strip, unpack

Recipes:
  cook DC assets ... ./mkdc cook --dc
  DC release ....... ./mkdc dc --release && ./mkdc sync && ./mkdc cdi --release
  quick test ....... ./mkdc dc && ./mkdc rundc --minimal
  re-cook audio .... ./mkdc cook --adpcm && ./mkdc sync --only audio
```
Full flag reference: `./mkdc <command> --help`. Highlights:

- `dc [--release] [--rend pvr|gldc] [--snd aica|aldc|off] [--mcmd2] [--with-q2save]` (default `pvr` + `config.mk` SND_BACKEND; `--mcmd2` compiles MCMD2 support)
- `pc [--release] [--rend gl] [--arch 32|64] [--editor] [--mcmd2] [--with-q2save]`
- `cook --png [--pvr] [--dxt] | --adpcm [--wav] [--ogg] | --roq | --mcbsp | --fanstrip | --mcmd2 | --flares | --atlas | presets --dc/--pc`
  (`--dc` expands to png+pvr+adpcm+roq + atlas/mcbsp/fanstrip/flare/glowmask/glowlist; `--pc` expands to dxt+fanstrip; MD2 glcmd fans are rewritten to strips)
- `sync [dc|pc] --only <groups> --mcmd2 --prune [--prune-other] --dry-run` — product-based views (`sync/views.py`):
  default `dc`; groups `textures,pics,models,maps,audio,video,core,cfg,bench`.
  One product per logical asset: models **MD2 by default**, `.mcmd2` only with
  `--mcmd2` (`.mcmd2 if present else .md2`), + `.glowmask`; maps
  `mcbsp > bsp`, pics atlas (`ui_atlas.def` entries) + `STANDALONE_PICS` +
  metadata, flares `.flare` only on DC (curated `.json` on PC; `.fusemap.json`
  only with hidden `--with-fusemap`). `sync`, `build` and `cdi` share the view.
  `--prune` deletes stale mirror files of the selected view/groups (loose
  non-atlas pics, DC JSON/fusemap, orphan models/maps/audio/video); respects
  `--dry-run` and leaves the other platform's formats in the shared mirror.
  `--prune-other` (implies `--prune`) also deletes the other platform's
  exclusive formats in the selected groups (`dds`/`wav`/`ogg` on DC,
  `pvr`/`adpcm` on PC; including the blob-shadow skin). `q2stuff` cook inputs
  (blob_shadow, crosshair, flares/sprites+maps JSON, glow.zip, spinner2,
  quake_sound) are staged into `assets/` at unpack completion and at cook
  start, before atlas and texture conversion; configs/bench/mapfixes stay
  in sync/cook-mcbsp.
  Legacy sync per-format flags (`--pvr`, `--adpcm`, `--mcbsp`, `--dc/--pc`, `--remove`)
  were removed (no backward compatibility); `cook` keeps its per-format flags and
  presets (including `--remove`).
- `cdi [--minimal] [--force] [--update-bin] [--rend pvr|gldc] [--snd ...] [--mcmd2] [--release]` (B5 default; `--update-bin` implies `--minimal` and refreshes only the persistent minimal tree; full disc repacks with plain `cdi`; escape: `MKDC_CDI_LEGACY_STAGE=1`; `--mcmd2` packages `.mcmd2` instead of default MD2)
- `lint` (SH-4 vector-macro operand types), `lint-menu` (menu syntax), `doctor`, `status`
```
Source manifests (all same pattern language, see `lib/manifest.py`):
`stuff/dreamcast/manifests/minimum.txt` (minimal whitelist), `core.txt` (sync `--only core`
file list, fallback built-in), `dc-exclude.txt` (never-on-DC filter with `!`
exceptions for engine-critical files), `pc-exclude.txt` (draft, unenforced).
Disc stages assemble from sources (staging + q2stuff + build/); the mirror
is a run/dev dir, not the disc source. Mirror-only survivors carried
explicitly: `config.cfg` (runtime state), `pics/pop.lmp`, recorded `.dm2` demos
— see `_MIRROR_CARRY`/`_MIRROR_CARRY_DIRS` in `sync/cdi.py`.

All commands implemented in Python (`stuff/tools/python/`). The `mkdc` wrapper prefers the KOSAIO container's `python3` (host `python3` is the fallback after `MKDC_PYTHON=host`); container paths/env are translated (`MKDC_IN_CONTAINER=1`, `MKDC_PROJECT_DIR`). Host-only commands (`runpc`, `rundc`, `shell`) stay on host Python.

### Object Lists (per objs_common.mk)

| List | Contents |
|------|----------|
| `BACKEND_OBJS_` | HAL glue shared by both platforms |
| `COMMON_OBJS_` | Core engine (memory, filesystem, system, cpu, netchan, pmove, vmusave, wrappers) |
| `GAME_OBJS_` | Game logic (mostly Yamagi, some Makroncast overrides) |
| `CLIENT_OBJS_` | Client (input, screen, console, menu, cin/roq video, vid glue) |
| `SERVER_OBJS_` | Server (mostly Yamagi, with Makroncast overrides) |
| `SOUND_CORE_OBJS_` | Sound engine + ADPCM/WAV decoders + `sfx_stream` (always except `SND_BACKEND=off`) |
| `SOUND_OBJS_` | `SOUND_CORE_OBJS_` + `SOUND_PLATFORM_OBJS_` (or `snd_cvar` + `snd_null` + `music_null` when off) |
| `REFRESH_FILES_OBJS_` | Decoders shared by both renderers: models (`models`, `model_validate`, `fanstrip`, `particles`, `pvs`), textures (`pcx`, `loader`, `wal`), utils (`resize`, `common`); `mcmd2.o` is added separately by the Makefile (`MCMD2_OBJS_`) only with `MCMD2=1` |
| `REFRESH_LOADER_OBJS_` | Renderer-agnostic geometry builders: `r_bsp`, `r_mcbsp`, `r_lightmap` |
| `REFRESH_MANAGER_OBJS_` | Shared renderer logic (16 modules: `r_flare`, `r_palette`, `r_image`, `r_model`, `r_light`, `r_lmatlas`, `r_lmdyn`, `r_cull`, `r_sky`, `r_warp`, `r_world`, `r_alias`, `r_misc`, `r_cvar`, `r_particle`, `r_shadows`) |
| `GL_OBJS_` | GL renderer (`gl_atlas`, `gl_buffer`, `gl_cvar`, `gl_draw`, `gl_flare`, `gl_image`, `gl_light`, `gl_lightmap`, `gl_main`, `gl_mesh`, `gl_misc`, `gl_scrap`, `gl_surf`, `gl_warp`) |
| `PVR_OBJS_` | Native PVR renderer, DC-only (`objs_dreamcast.mk`: 19 modules incl. `pvr_flare`, `pvr_shadow`; `pvr_glstub` only with `WITH_SDL2=yes`) |
| `EDITOR_OBJS_` | In-game flare editor, PC-only (`src/editor/`, linked with `make EDITOR=1` → `-DFLARE_EDITOR`) |
| `METRICS_OBJS_` | Metrics engine + `cvars_stub.o` (debug-only, when `MODE=debug`) |
| `CORE_OBJS_LIST` | Aggregate of all the above except the renderers (renderer appended at link per `BUILD_TYPE`) |

### Platform Object Selection

| List                    | PC (`objs_pc.mk`)                                              | Dreamcast (`objs_dreamcast.mk`)                                                                                       |
| -------------------------| ----------------------------------------------------------------| ---------------------------------------------------------------------------------------------------------------------|
| `PLATFORM_OBJS_`        | `main_pc.o`, `sys_pc.o`, `fs_pc.o`, `fs_vmu.o`, `os_sig_pc.o`, `net_pc.o`, `cpu_pc.o`, `ramcast.o` | `main_dc.o`, `sys_dc.o`, `fs_dc.o`, `fs_vmu.o`, `os_misc_dc.o`, `net_dc.o`, `cpu_dc.o`, `ramcast.o` |
| `CLIENT_PLATFORM_OBJS_` | input (`in_pc` + `in_sdl_common`), display (`vid_sdl_common/pc`, `gfx_gl_pc`), `roq_pc/null`, `dds.o`; plus PC-only PK3 (`pk3`, `unzip`, `ioapi`, `miniz/*` via `BACKEND_OBJS_`) and curl (`qcurl`, `download`) | `INPUT_DC_OBJS_` (`in_sdl_dc` + `in_sdl_common` if `WITH_SDL2=yes`, else `in_maple_dc`) + `VID_COMMON_DC_OBJS_` (`vid_sdl_common` or `vid_kos_common`) + `DC_DISPLAY_OBJS_` (per rend: `pvr→vid_pvr_dc+gfx_pvr_dc`; `gl→vid_sdl_dc or vid_kos_dc + gfx_gl_dc`) + `pvr.o` + `roq_dc/null` |
| `SOUND_PLATFORM_OBJS_`  | `al_pc.o`, `al_shared.o`                                       | `kos_stream.o` + `aica_dc.o` (`SND_BACKEND=aica`, no `-lAL`) / `kos_stream.o` + `al_dc.o` + `al_shared.o` (`aldc`, `-lAL -lpthread`) / nothing (`off`) |

- `REFRESH_MANAGER_OBJS_` + `REFRESH_LOADER_OBJS_` are shared and always linked (via `CORE_OBJS_LIST`).
- Renderer appended at link per `BUILD_TYPE` — see Renderer Architecture
  (`gl` → `GL_OBJS_`, PC always; `pvr` → `PVR_OBJS_`, DC-only).

### Platform Detection (`arch.h`)
At compile time, `src/backends/cpu/arch.h` auto-selects between `arch_pc.h`/`limits_pc.h` (PLATFORM_PC / `__linux__`) and `arch_sh4.h`/`limits_dc.h` (PLATFORM_DC).

Engine source must test only `PLATFORM_PC` / `PLATFORM_DC` (never `#ifndef PLATFORM_DC` for PC code: a future platform would inherit it). The Makefile also passes `-DPLATFORM_LINUX` / `-DPLATFORM_DREAMCAST`; those are compatibility defines required by external headers (ramcast internal headers), not used by engine source.

### Build Modes
Both modes compile into the same `quake2/` mirror with suffixed names.
**`debug` is the default** (`./mkdc dc`/`./mkdc pc`, and `./mkdc cdi`'s boot
ELF); pass `--release` (or Make `MODE=release`) to select release:
- **`debug`** (suffix `_debug`): `-g -DDC_DEBUG -DDEBUG_BUILD -DENABLE_METRICS=1`
- **`release`** (suffix `_release`): `-O2 -DNDEBUG` (metrics default to 0 via `metrics.h`)

### External Libraries
| Library | PC | Dreamcast |
|---------|----|-----------|
| ramcast | `-lramcast_pc` (64-bit) / `-lramcast_pc32` (32-bit) + `-lramcast_wrap_*` | `-lramcast_dc` + `-lramcast_wrap_dc` |
| SDL2 | via kosaio `sdl2-std.mk` | via kosaio `sdl2-dc.mk` |
| zlib | `-lz` | `-lz` |
| OpenGL | `-lGL` | `-lGL` solo con `BUILD_TYPE=gl` (GLdc; PVR no linka GL) |
| `OpenAL` | `-lopenal` (salvo `SND_BACKEND=off`) | ALDC `-lAL -lpthread` solo con `SND_BACKEND=aldc` (`aica`/`off` no linkan OpenAL) |
| SH-4 | - | `-lsh4zam` |
| Dreamcast video | core `dreamroqlib.o` compilado de `../reference/libdreamroq` (`USE_ROQ=yes`) | `-ldreamroq` |
| Otros | `-lcurl` (`USE_CURL=yes`) | `-lkosfat -lppp` |

---

## Renderer Architecture (3 Layers)

The refresh (renderer) system has a shared core plus two submission backends, selected at link time
via `BUILD_TYPE` (`./mkdc --rend pvr|gldc`; `gl` is PC-only):
`gl` → `GL_OBJS_` + `-DRENDERER_GL` (DC target `*_gldc_*` + `-DDC_GLDC`);
`pvr` → `PVR_OBJS_` + `-DRENDERER_PVR`, strips `-lGL` (`pvr_glstub.c` only linked with `WITH_SDL2=yes` to satisfy SDL2-DC GL refs).

- **Shared** (`refresh/` + `models/` + `textures/` + `utils/`, always linked):
  managers (`r_image`, `r_model`, `r_alias`, `r_world`, `r_cull`, `r_sky`, `r_warp`,
  `r_flare`, `r_shadows`, `r_particle`, `r_cvar`, `r_light`, `r_lmdyn`, `r_lmatlas`,
  `r_misc`, `r_palette`), loaders (`r_bsp`, `r_mcbsp`, `r_lightmap`).
- **GL** (`gl/`, `BUILD_TYPE=gl`): `gl_main`, `gl_surf`, `gl_warp`, `gl_image`,
  `gl_lightmap`, … (see GL Renderer Files).
- **PVR** (`pvr/`, `BUILD_TYPE=pvr`, DC-only): `pvr_main`, `pvr_surf`, `pvr_warp`,
  `pvr_image`, `pvr_lightmap`, … (see PVR Renderer Files).

The include chain is:
```
  gl/header/local.h  ──→  r_local.h  ──→  r_shared.h  ──→  ref.h
  pvr/pvr_local.h    ──→  r_local.h  ──→  r_shared.h  ──→  ref.h
```

### CVAR System

Cvars are registered by dedicated files:

| File | Function | Scope |
|------|----------|-------|
| `refresh/r_cvar.c` | `R_RegisterShared()` | Shared renderer cvars (`r_*`) |
| `gl/gl_cvar.c` | `R_RegisterGL()` | GL-only cvars |
| `pvr/pvr_cvar.c` | `R_RegisterPVR()` | PVR-only cvars (`pvr_*`) |

`R_RegisterGL()` / `R_RegisterPVR()` call `R_RegisterShared()` first. Historic `gl_*` cvars
were migrated to `r_*` (aliases in `gl/header/local.h`).

Key shared cvars: `r_dynamic` (dlights: `0`=off, `1`=Q2 per-luxel bake, `2`=Q3 additive default),
`r_shadows` (`0`=none, `1`=planar, `2`=blob default), `r_flare`/`r_lens` (light flares),
`r_lightmap*` (lightmap modes), `r_cull`, `r_intensity`. PVR adds `pvr_lightmaps` (static
lightmap multiply gate).

### The `ri` Interface (`refimport_t`)

The engine exposes services to the renderer through a single `refimport_t ri` struct (declared `extern` in `ref.h`, defined in each renderer's `main.c`):

```c
typedef struct {
    void (*Cvar_Get)(...);
    void (*Cmd_AddCommand)(...);
    void (*FS_LoadFile)(...);
    // ... dozens of function pointers
} refimport_t;
```

Shared modules (like `r_cvar.c`, `r_model.c`, `r_misc.c`) access engine services via `ri.Cvar_Get()`, `ri.FS_LoadFile()`, etc.

### Shared Types

The shared header `r_shared.h` defines the geometry types used by the GL renderer:

- **`image_t`** - texture upload state.
- **`msurface_t`** - surface geometry + `lightmaptexturenum` + `polys`.
- **`model_t`** - fully shared.

### MCMD Model Loading (resident, phase 2; opt-in build)

Animated models ship as classic MD2 by default. `MCMD` containers
(`players|models/**/*.mcmd2`, `cook --mcmd2`, best v1-lossless/Q-lossy per
file) are opt-in: compile with `./mkdc dc|pc --mcmd2` (Make
`MCMD2=1` -> `-DWITH_MCMD2` + `mcmd2.o`) and package with `sync --mcmd2` /
`cdi --mcmd2`. The default binary compiles MCMD2 support
out (no `mcmd2.o`, no loader/validator/renderer remaps, no `r_mcmd2`, no
MCMD debug stats; `MCMD2` menu entries are hidden via `#ifdef WITH_MCMD2`).
The engine
(`Mod_ForName`) prefers `x.mcmd2` over `x.md2` when MCMD2 support is
compiled in, and keeps the container
hunk-resident: frames decode on demand into a per-model LRU slot pool
(`MCMD_EnsureFrames`, `MCMD_POOL_SLOTS` = 12 in `mcmd2.h` (Fase 5 verdict:
8 thrashed — Cold 161→389, Steps 15k→40.6k, 42.6→34.2fps on base2/demo1):
slots 0/1 are
the draw pair the lerp path indexes, 2.. cache phases for entities
sharing a model — without it every shared-model draw re-integrated from
the run head, ~60ms/frame in enemy-dense scenes), so residency ~= the
cook ratio (~65% of MD2) plus (POOL-2) slots. Extradata starts with a
classic-compatible `dmdl_t` (`ident=MCMD_MAGIC`); both draws remap the
entity to slots 0/1 around the untouched lerp path. Reference
implementation + spec live in `stuff/experiments/mcmd2lab/` (`SPEC.md`;
verify: 198/198, incl. resume-from-cache; engine `mcmd2.c` uses a word-fed bit
reader that is bit-exact vs the lab loop — differential harness:
240 shipped files, 37k full + 195k resume decodes identical — plus a
`steps_decoded` diagnostic counter).

### GL Renderer Files

`src/backends/video/gl/` (14 files, `gl_*.c`, `GL_OBJS_`). Key files:
`gl_main.c` (entry, `ri` interface), `gl_surf.c` (world), `gl_cvar.c`, `gl_image.c` /
`gl_lightmap.c` (upload), `gl_flare.c` (flares). The rest mirror the shared modules
1:1 (`draw`, `light`, `mesh`, `misc`, `scrap`, `warp`, `atlas`, `buffer`).

### PVR Renderer Files (native, DC-only)

`src/backends/video/pvr/` (20 files, `pvr_*.c`, `PVR_OBJS_`). Key files:
`pvr_main.c` (entry, `ri` interface), `pvr_surf.c` (world, 3 dlight paths per
`r_dynamic`), `pvr_cvar.c` (`pvr_*`), `pvr_backend.c` / `pvr_context.c` / `pvr_alloc.c`
(TA submission, frame context), `pvr_clip.c` / `pvr_rmath.c` (near-plane clip,
SH-4 math), `pvr_image.c` / `pvr_lightmap.c` (upload), `pvr_flare.c`, `pvr_shadow.c`,
`pvr_glstub.c` (stubs for SDL2-DC GL refs, linked only with `WITH_SDL2=yes` — PVR links no `-lGL`). The rest mirror
the shared modules (`alias`, `sprite`, `draw`, `particle`, `sky`, `warp`, `light`).

### Light flares (`r_flare`)

Shared table/logic in `refresh/r_flare.c/.h` (`r_flare`, `r_flare_intens/dist`, `r_lens`,
`r_lens_dist/intens`), per-renderer emitters (`gl/gl_flare.c`, `pvr/pvr_flare.c`).
LOS traces are staggered 1-in-3 round-robin (shared, both renderers).
Authoring: curated JSONs in `q2stuff/flares/maps/` → `cook --flares` bakes `maps/*.flare` →
`sync` installs `.flare` everywhere; curated `maps/*.json` only in the PC view
(editor source). In-game PC-only editor in `src/editor/` (`make EDITOR=1`).

### Blob shadows (`r_shadows`)

Shared pool/selection in `refresh/r_shadows.c`: `r_shadows` (`0`=none, `1`=planar Q2,
`2`=blob default), `r_shadow_alpha`, `r_shadow_dist`, `r_max_blob_shadows` (priority-selected).
Uses asset `models/objects/blob_shadow/tris.md2` (staged from `q2stuff` before
cook, then shipped as a normal model+texture). Per-renderer
emitters: `R_DrawBlobShadowQuad` (GL) / `PVR_DrawBlobShadowQuad` (`pvr_shadow.c`).

### MCBSP Map Loading (streamed)

Maps ship ONLY as pre-cooked `MCB1` containers (`maps/*.mcbsp`); raw `.bsp`
files exist only for bench/dev maps. Neither the renderer nor the collision
model buffers the whole container:

- `collision.c` `CM_TryLoadMCBSP()` and `gl/gl_mcbsp.c`
  `Mod_LoadBrushModelMCBSP()` open the file, stream the 32-byte header +
  section directory, then **seek + read each section into a single reusable
  scratch** (sized to the largest section, Hunk_Alloc'd per map load).
  Bulk sections (vertexes, edges, surfedges, lightdata, vis, texnames) read
  straight into their destination array via `MCBR_ReadDirect()`; pointer /
  relocation sections convert out of the scratch. No whole-file buffer is
  ever resident.
- `r_model.c` `Mod_ForName()` peeks the brush-map magic and dispatches:
  `MCB1` → streamed MCBSP load; raw `IBSP38` → classic hunk parse (bench/dev).
  `MD2`/`SP2` keep the classic `FS_LoadFileHunk` path.
- `fs_api.c` `FS_FSeek()` was added for this: raw files and PAK members share
  a seekable `FILE*` (PAK entries open as a sub-view of the `.pak`); PK3
  members fall back to reopen-and-discard.

The `.bsp` → `.mcbsp` fallback row in `FS_LoadFileInternal()` (fs_api.c)
still serves a `.mcbsp` when a raw `.bsp` is requested, covering any path
that still calls `FS_LoadFile`/`FS_LoadFileHunk` with a `.bsp` name.

### Texture deduplication (`textures/cmon/`)

Identical textures repeated across per-map folders (buttons, lights, metals)
are deduplicated into a single `textures/cmon/` copy to save disc space:

- `./mkdc dedup` fingerprints every cooked PNG (SHA-256) into
  `build/textures.db` and reports the dedup opportunity per output format
  (PNG / PVR for DC / DDS for PC), collisions (same basename, different
  content — never mergeable) and `_glow` consistency risk.
- `./mkdc dedup --apply` moves the canonical copy of each safe basename to
  `textures/cmon/` in staging (PNG/PVR/DDS) and mirror (PVR), deleting the
  per-folder duplicates.
- **Only basenames byte-identical in EVERY folder are moved.** Collisions stay
  per-folder. `_glow` twins move only with their base (so a rewrite never
  orphans a glow), and special engine-meaningful prefixes (`*` water/lava,
  `sky`) are never relocated because the runtime matches them by name.
- The bake step (`cook --mcbsp`) rewrites the texinfo name from `folder/name`
  to `cmon/name` (constant `DEDUP_TEXDIR` in `cook/dedup.py`) for every
  texture in the DB `movable` table, so the engine resolves the shared copy
  with zero runtime cost (no engine change). The short folder name leaves more
  of `csurface_t.name[16]` for the basename in collision surfaces. Re-bake
  maps with `--force` after `dedup --apply`.

---

## Backend Architecture (HAL Pattern)

Platform-specific code is isolated behind **HAL (Hardware Abstraction Layer) interfaces**. Each HAL header (`src/backends/hal_*.h`) defines a pure API contract implemented separately for PC and Dreamcast.

```
Engine code  →  *_main.c dispatcher  →  HAL_*() calls  →  *_pc.c / *_dc.c
```

### Bridge Headers

| Bridge Header | Purpose | Key Functions |
|---|---|---|
| `backends/hal_cpu.h` | CPU intrinsics, memory ops | `CPU_SetupFPU()`, `CPU_Memcpy32()`, `CPU_FlushCache()` |
| `backends/hal_fs.h` | Low-level file I/O | `IO_FOpen/FRead/FSeek/FTell/FClose()` |
| `backends/hal_input.h` | Input polling | `HID_Init/Shutdown/Update/Read()` - returns `input_state_t` (mouse, joystick) |
| `backends/hal_ram.h` | Memory allocation system | `MEM_Alloc/Calloc/Realloc/Free()`, island management, tagged alloc, optimized SH-4 ops (Store Queue), stats |
| `backends/hal_sound.h` | Audio HAL | `SND_Init/Paint/Update/Submit/GetSamples()` + music streaming |
| `backends/hal_system.h` | OS services | `OS_Milliseconds/DebugPrintf/Error/Quit/Reboot()` |
| `video/display/header/hal_video.h` | Windowing, context | `Display_Init/InitGraphics/SwapBuffers/GetDesktopMode()` |
| `video/display/header/hal_gfx.h` | Graphics HAL (2D/3D) | Textures, state (blend/cull/depth), frame lifecycle, palette, world/entity draw |

**Notable exception**: Networking (`net/`) has no bridge header - `net_pc.c` and `net_dc.c` each implement the full `NET_*()` API directly, selected at link time.

DC networking is lazy: `KOS_INIT_FLAGS` in `main_dc.c` omits `INIT_NET` (no boot-time
BBA/LAN/W5500/SCIF probe and no 60 s DHCP stall), and `net_dc.c` starts KOS net
init on a 16 KiB background thread the first time multiplayer is requested
(`NET_Config(true)` / `net_up`). `net_driver` selects `auto` (BBA→LAN→W5500,
hardware only), `bba`, `lan`, `w5500`, `modem` (KOS libppp + `net_modem_number`,
`net_modem_blind`, `net_ppp_user/pass`, linked with `-lppp`) or `scif` (serial
PPP, refused with `WITH_SERIAL=yes` or SD mounted on SCIF). `netinfo` reports
state/IP and the W5500 probe is skipped when SD is mounted on SCIF.

### Backend Directory Layout

Each `src/backends/<subsystem>/` follows this pattern:

- **`*_main.c`** - Shared dispatcher (always linked). Calls bridge functions, adds engine-level logic.
- **`*_pc.c`** - PC/Linux implementation of the bridge interface.
- **`*_dc.c`** - Dreamcast/KOS implementation of the bridge interface.

| Subsystem     | Files                                                                                                                                                                                                                                                                                           | PC Implementation                                 | Dreamcast Implementation                             |     |
| ---------------| -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------| ---------------------------------------------------| ------------------------------------------------------| -----|
| `cpu/`        | `cpu_pc.c`, `cpu_dc.c` + `arch.h`, `arch_pc.h`, `arch_sh4.h`, `limits_pc.h`, `limits_dc.h`                                                                                                                                                                                                      | standard memcpy, x87 FPU                          | SH-4 Store Queues, FPSCR tuning                      |     |
| `filesystem/` | `fs_main.c`, `fs_pc.c`, `fs_dc.c`                                                                                                                                                                                                                                                               | stdio wrappers                                    | KOS native fs_* calls                                |     |
| `input/`      | `in_main.c`, `in_pc.c`, `in_sdl_dc.c`, `in_maple_dc.c`, `in_sdl_common.c`                                                                                                                                                                                                                                            | SDL2 joystick + shared event loop                 | Maple bus polling + shared event loop                |     |
| `net/`        | `net_pc.c`, `net_dc.c` (no bridge, direct API)                                                                                                                                                                                                                                                  | BSD sockets (IPv4+6)                              | KOS UDP/IPv4 + loopback; lazy stack init (BBA/LAN/W5500/PPP modem) |     |
| `os/`         | `main_pc.c`, `main_dc.c`, `os_sig_pc.c`, `os_misc_dc.c`                                                                                                                                                                                                                                         | Entry + ramcast init + signal handling            | KOS entry + tight memory islands + misc OS utils     |     |
| `ram/`        | `ram_main.c`, `ramcast.c`, `metrics_ram.c`                                                                                                                                                                                                                                         | ramcast library wrappers (shared, both platforms) | ramcast library wrappers                             |     |
| `sound/`      | `snd_main/cvar/null`, `kos_stream`, `sfx_stream`, `AL/`, `aica/`, `music/`, `codecs/`, `files/` (see Sound Subsystem) | OpenAL output (`-lopenal`) | AICA nativo (default) / ALDC (fallback) / null (`off`) |     |
| `system/`     | `sys_main.c`, `sys_pc.c`, `sys_dc.c`                                                                                                                                                                                                                                                            | XDG, dlopen, dir listing                          | KOS timing, serial debug                             |     |
| `video/`      | `vid.c/h`, `ref.h`, `cin/`, `display/`, `gl/` (14), `pvr/` (20, DC), `refresh/`, `models/`, `textures/`, `utils/` (see Renderer Architecture + Decoders) | GL + SDL | PVR nativo / GLdc + SDL o KOS |     |

### Graphics Backend

The video subsystem has multiple layers:

1. **`display/header/hal_video.h`** - Windowing layer: `Display_Init/InitGraphics/SwapBuffers()`. Implemented by `display/vid_sdl_common.c` (shared) + `vid_sdl_pc.c` / `vid_sdl_dc.c` / `vid_kos_common.c` / `vid_kos_dc.c` / `vid_pvr_dc.c`.

2. **`display/header/hal_gfx.h`** - Graphics rendering HAL: textures, state, frame lifecycle, palette, draw calls. Implemented by `display/gfx_gl_pc.c` / `gfx_gl_dc.c` (OpenGL/GLdc) / `gfx_pvr_dc.c` (native PVR).

3. **`display/vid_main.c`** - Glue layer connecting the engine's `GLimp_*` interface to the bridges:
   - `GLimp_Init()` → `Display_Init()`
   - `GLimp_EndFrame()` → `GFX_EndScene()` + `Display_SwapBuffers()`

### Video Decoders & Loaders

| Dir | File | Format / Role | Platform |
|-----|------|---------------|----------|
| `textures/` | `pcx.c` | PCX images | Both |
| `textures/` | `wal.c` | WAL textures (Quake 2 native) | Both |
| `textures/` | `loader.c` | Unified texture loader (PNG/JPEG/TGA/BMP via stb + format dispatch) | Both |
| `textures/` | `dds.c` | DDS (DirectDraw Surface) | PC only |
| `textures/` | `pvr.c` | PVR (PowerVR native,incl. `MKOO` orig-dims chunk + twiddled raw uploads) | DC only |
| `models/` | `models.c` | MD2/SP2 model loader | Both |
| `models/` | `mcmd2.c/.h` | MCMD2 compressed-model decoder (opt-in `MCMD2=1` build) | Both |
| `models/` | `particles.c` | Particle texture management | Both |
| `models/` | `pvs.c` | PVS (Potentially Visible Set) data | Both |
| `utils/` | `common.c` / `resize.c` | Shared file I/O utilities, image rescaling | Both |
| `cin/` | `cin.c` / `player.c` | CIN cinematics (Quake 2) | Both |
| `cin/` | `roq_pc.c` / `roq_dc.c` / `roq_null.c` | RoQ cinematics (`USE_ROQ`, `roq_*` per platform or null) | per `USE_ROQ` |
| `refresh/` | `r_palette.c` | Palette loading + gamma tables | Both |

### Input Subsystem

`in_main.c` is the shared dispatcher. It handles CVAR setup, calls `HID_Init/Shutdown/Update/Read()`, and accumulates mouse/joystick deltas for `IN_Move()`.

`in_sdl_common.c` contains `HID_UpdateCommon()` - the shared SDL event loop that processes keyboard, mouse, joystick, hat, and trigger events. Used by `in_pc.c` and, on DC with `WITH_SDL2=yes`, by `in_sdl_dc.c`.

| Input File | Role |
|---|---|
| `in_main.c` | Shared: input CVARs, init/shutdown, move logic, exponential joystick curve |
| `in_pc.c` | PC: SDL2 joystick init, button mapping, delegates to `HID_UpdateCommon()` |
| `in_sdl_dc.c` | DC SDL2 fallback (`WITH_SDL2=yes`): Maple device init via SDL joystick, Dreamcast button mapping, delegates to `HID_UpdateCommon()` |
| `in_maple_dc.c` | DC default (`WITH_SDL2=no`): native Maple pad/keyboard/mouse (F1-F3) |
| `in_sdl_common.c` | Shared: SDL event loop (keyboard, mouse, joystick, hat, trigger) |

### Sound Subsystem

Three backends via `SND_BACKEND` (`config.mk`, default `aica`; `off` links `snd_null` + `music_null`):

| Sound File | Role |
|---|---|
| `client/sound/sound.c` | Engine-level sound API: `S_Init`, `S_StartSound`, `S_Update`, spatial audio |
| `snd_main.c` | Backend dispatcher: `Backend_Snd_*` / `Backend_Mus_*` wrappers |
| `snd_cvar.c` | Sound/music CVAR registration (`s_*`, `s_music_*`) |
| `AL/al_shared.c` | Shared OpenAL logic: buffer tracking, SFX upload (`AL_UploadSfx`), raw samples |
| `AL/al_pc.c` | PC OpenAL device init + `SND_*` (linked `-lopenal`) |
| `AL/al_dc.c` | Dreamcast ALDC fallback (`SND_BACKEND=aldc`, `-lAL -lpthread`) |
| `AL/al_common.h` | Shared OpenAL header (format helpers) |
| `aica/aica_dc.c` | Dreamcast native AICA (`SND_BACKEND=aica`, default): `SND_*` + `AL_*` over KOS `snd_sfx_*` (mono Yamaha-ADPCM); no OpenAL link |
| `kos_stream.c/.h` | DC gapless music/cinematic streaming via KOS `snd_stream` circular SPU buffer (music: AICA hardware 4-bit ADPCM by default via the direct callback + `snd_stream_start_adpcm`, ring `s_music_buffersize` KB/ch, default 16 and clamped 8..32, no SH-4 decode; the hardware-path file I/O, open/prefill, poll, pause and volume run in a 16 KB-stack KOS thread (`music_io_thread`) via a request mailbox so lazy-load frame hitches don't starve the ring and the main thread never blocks on SD; `adpcm_music.c` uses `IO_*` + `fs_dc.c` I/O mutex and a caller-owned `ADPCM_Music_Init` struct to avoid ramcast from the thread; `s_music_hwadpcm 0` falls back to the software ADPCM→PCM16 path with a 32 KB/ch ring, main-thread poll; shuffle modes pre-open/prefetch the next track in small per-poll chunks and switch at EOF without stopping the AICA (no gap/synchronous prefill hitch); cinema small-buffer mode) |
| `sfx_stream.c` | DC long-SFX pool (past the 65534-sample AICA limit): resident 4-bit ADPCM in per-map Hunk arena, 3 `snd_stream` voices streamed as raw 4-bit ADPCM via the direct callback + `snd_stream_start_adpcm` (AICA hardware decode) |
| `music/music_main.c` | Music streaming: track list, ADPCM decode, `MUS_*` implementation |
| `music/music_null.c` | Music stubs (when `SND_BACKEND=off`) |
| `codecs/adpcm_sfx.c/.h` | IMA ADPCM SFX decoder (`ADPCM_Decode`) |
| `codecs/adpcm_music.c/.h` | IMA ADPCM music struct decoder (`ADPCM_Music_Read`) |
| `files/wav.c` | WAVE subset loader |
| `files/adpcm.c` | Native ADPCM loader (11025 Hz mono) |
| `snd_null.c` | No-op sound backend + engine API stubs (when `SND_BACKEND=off`) |

Cooked audio ships as IMA ADPCM (`cook --adpcm`, `s_khz` default 11 kHz mono).

### Diagnostics, Logs & Metrics (Debug-only)

Plan/estado detallado: `IA/archivado/PLAN-diagnostico-logs-reportes-metricas.md`.
Release no enlaza nada de diagnóstico: `DIAG_OBJS_`/`METRICS_OBJS_` solo se
añaden con `MODE=debug` (`objs_common.mk`); callsites en release quedan en
no-op/gateados (`metrics.h`, `ENABLE_METRICS`). `fs_vmu` sí es siempre-linked
para los guardados de partida (API en `filesystem.h`, sin header propio).

- **Núcleo aislado**: `src/backends/diag/diag.{c,h}` (callbacks emit/tiempo/
  contexto) y `diag_report.{c,h}` (registro de tipos de reporte + sink de
  streaming con límite/truncado). Sin cabeceras de Quake ni `Com_Printf`.
- **Adaptador Quake**: `src/client/cl_diag.c` conecta `Diag`/`DiagReport` con
  `Com_Printf`, `cl.refdef`/`r_dlight_marked` y `fs_sd`; registra los tipos
  (`MKMETR`, `MKFRZ`, `MKLOAD`, `CRASH`, `STATUS`, `SDLOG`) y concentra
  FRZ/crash/status/savelogs/`sdinfo`/comandos. Los overlays viven solos en
  `src/client/cl_metrics.c`.
- **Almacenamiento**: `src/backends/filesystem/fs_sd.c` (debug, DC) escribe
  reportes de texto en `/sd/quake2/<ID>nn.txt` (primer hueco `00..99`) y
  `SDLOG.txt` (fallback `/sd/SDLOG.txt`); en PC `fs_sd` es stub y el texto
  queda en consola/qconsole/serial. Nada de diagnóstico usa VMU.
- **Logs**: `Com_Printf`/`Com_DPrintf` son el embudo estándar de Quake
  (`src/common/clientserver.c`; sin `Com_VPrintf`/`Com_LogFailure`).
  `Sys_DebugPrintf` enruta al pipeline tras `Com_LogReady()`; antes va crudo
  a `OS_DebugPrintf`. `qconsole.log` es común PC/DC: `logfile` `0=off`,
  `1=overwrite` (default, buffered), `2=append`; `log_sync 1` hace
  flush+sync por línea (opt-in, caro en DC); `log_serial` controla el eco
  serial/stdout; sin timestamps. Ring de 16 KiB, `logflush`/`savelogs`/
  `sdinfo` solo debug DC. En DC, `Com_Error(ERR_FATAL)`/`Sys_Error` flushan
  el log, escriben `CRASHnn.txt` si hay SD (debug) y cierran el log sin
  truncarlo; en PC sigue el cierre estándar.
- **Métricas**: catálogo declarativo en `src/backends/metrics/metrics.c`
  (`kind` timer/counter/gauge, `unit`, `category`, `persistent`); snapshot/
  macros/resolved IDs en `src/common/header/metrics.h`. Publishers por
  bridge declarados una sola vez en `metrics_bridges.inc` (RAM, VRAM, PVR,
  SRAM, dispatcher). `metrics_load.c` mantiene la tabla compacta `MLOAD` de
  512 filas; `loadreport` es independiente de `cl_metrics_profiling` (salvo
  `MLOAD-COUNTER`). Overlays: `cl_metrics_mem` (memoria compacta: `0=off`,
  `1=pools`, `2=reservado`, `3=kos`, `4=vram`, `5=sram`, `6=all`),
  `cl_metrics_profiling` (perfilado estable entre FPS y HUD, orden fijo,
  top-N) y `cl_metrics_threshold` (µs; oculta timers por debajo).
- **Comandos/menu debug**: `mkdc_dev.menu` secciones `[perf_metrics]` y
  `[perf_reports]` (medidores, dump/save de métricas, load/freeze reports,
  logfile/log_sync, `savelogs`/`logflush`/`sdinfo`, herramientas `mem_*`).
  `stuff/tools/python/loadreport.py` parsea `MLOAD*` (serial/qconsole/SD).
  `fs_vmu`/comandos `vmu_*` y `savevmu`/`loadvmu` son de partidas, no de
  diagnóstico.

---

## Memory Architecture (Ramcast)

Makroncast **completely replaces** Yamagi's zone.c memory system with the **ramcast** library (external, linked via `-lramcast_pc`/`-lramcast_dc`).

### Key files

| File                          | Role                                                                                                                                                                                                                                                                 |
| -------------------------------| ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `src/common/header/memory.h`  | Memory abstraction layer. Blocks `zone.h` via `#define CO_ZONE_H`. Provides `Z_Malloc`/`Z_TagMalloc`/`Z_Free` as inline wrappers around `MEM_*`. Defines memory tags (`TAG_MODEL`, `TAG_TEXTURE`, etc.). Overrides `malloc/free/calloc/realloc` via linker `--wrap`. |
| `src/common/memory.c`         | Native module: Hunk wrappers, `Mem_Analyze_f()`, `Hunk_Begin_f/Alloc_f/End_f()`                                                                                                                                                                                      |
| `src/backends/hal_ram.h`      | Bridge API: island management, tagged alloc, SH-4 Store Queue ops, stats                                                                                                                                                                                             |
| `src/backends/ram/ram_main.c` | Shared island definitions + `MEM_InitIslands()` with platform-specific RAM distribution (16MB / 32MB / PC per `PC_RAM_MB`). Compiled **without** the forced include to avoid header conflicts. |
| `src/backends/ram/ramcast.c`  | `MEM_*` thin wrappers - delegate to ramcast library (identical on both platforms)                                                                                                                                                                                    |

### Memory Islands

Both platforms use the ramcast island system, initialized in `ram_main.c`
(`MEM_InitIslands`):

- **StaticPool** (`globals_island`) - fused former GlobalPersist + SystemPool:
  small persistent globals, model registry, FS load scratch, music thread stack
  (`TAG_GLOBALS`). 512 KB on the 16 MB DC tier; otherwise 512 KB (32-bit) / 1 MB (64-bit).
- **ManagedHeap** - ramcast general heap (carved by `Mem_Init`): 2.5 MB default on
  the 16 MB DC tier, 8 MB default on larger/PC pools (unless `heap_size` given).
- **HunkPool** (`hunk_island`) - map data; gets the remainder of the audited pool.

### Memory Tags

Numeric tags for tracking allocations by subsystem (base `RAM_TAG_USER_BASE`, 0-1024
reserved by ramcast). Full list in `src/common/header/memory.h`:

| Tag | Subsystem |
|-----|-----------|
| `TAG_NONE` | Untagged |
| `TAG_UI` | User interface |
| `TAG_MODEL` | Model data |
| `TAG_MAP` | Map geometry |
| `TAG_TEXTURE` | Texture data |
| `TAG_FILESYSTEM` | File cache |
| `TAG_SOUND` | Audio buffers |
| `TAG_CINEMATIC` | Video playback |
| `TAG_CLIENT` | Client state |
| `MK_TAG_GAME` / `MK_TAG_LEVEL` | Game/level data (legacy `TAG_GAME` 765 / `TAG_LEVEL` 766 intercepted in `Z_TagMalloc`/`Z_FreeTags`) |
| `TAG_RENDERER` / `TAG_RENDER_STATIC` / `TAG_SURFACE_CACHE` / `TAG_RENDER_TEMP` / `TAG_FRAMEBUFFER` | Renderer allocations |
| `TAG_CMD`, `TAG_CVAR`, `TAG_LIBS`, `TAG_TEMP`, `TAG_VAR` | Engine/third-party scratch and registries |
| `TAG_GLOBALS`, `TAG_SYSTEM`, `TAG_SAVEGAME` | Static-pool globals, system, VMU save payloads |

### SH-4 Optimized Operations

`hal_ram.h` exposes SH-4 Store Queue accelerated operations (no-op on PC):
- `MEM_ZeroSQ()` / `MEM_CopySQ()`
- `MEM_CopyVRAM()` - VRAM-to-RAM copy
- `MEM_Upload8to16()` - Palette-expanded texture upload (8-to-16-bit with RGB565 LUT)

---

## VMU Checkpoint Saves (MKVL)

Classic Quake II `.sav` files (full edict dump, ~MBs) don't fit a 128 KB VMU. Makroncast instead
stores a compact **checkpoint** per map in the `MKVL` v1 container (`MKQ2U` file + `AUTO`/`MKQ2_SYS`
on DC, `save/<slot>/MKQ2U` on PC), sized for one VMU block (~10 KB budget):

- `src/common/vmusave.c` + `src/common/header/vmusave.h` — libc-only LE codec: map/monster
  name↔id tables (39 maps, 26 classes), MONREC/K2REC/K5REC/PLAYER records, pflags/mflags bits,
  ammo-cap tail. `VMU_IMPL_VERSION 22`.
- `src/game/savegame/savegame_vmu*.c/.h` — game side: edict↔lump tracking built during
  `SpawnEntities` (static 2048-entry arrays, zero heap on hot path) + classification
  (`vmucls_t`: DOOR/TRAIN/WALL/ITEM/TRIG1/MON/LASER); `vmubuild` snapshots live edicts
  (bitmask for non-spawn state, k2 damaged walls, k5 player drops); `vmuapply` restores
  onto a fresh map (incl. `world_only` for backtrack). `G_VMU_RepairAfterLoad`
  re-points the class table after a classic `ReadLevel` (which bypasses SpawnEntities
  and frees the string arena, dangling every tracked pointer).
- `src/server/sv_savevmu.c` — server transport: unit stash in fixed BSS slots
  (≤8 maps, evict-oldest; not zone — the DC managed heap is near-full at
  map-load), transient unit serialization in a hunk-high block sized to the
  unit; `vmub` build scratch and `vmuapply` temp arrays are static BSS too
  (payload scratch/stash/apply/unit stay off Zone). Only fs_vmu's transient
  VMS package copy still uses Zone. VMU file I/O, console commands; never
  fatal on missing VMU/blocks/errors.
  DC card names are `Q2_SLOT0..7`, `Q2_AUTO`, `Q2_SYS`; legacy unprefixed
  names stay readable and are removed on overwrite. Writes and menu scans
  run on a 16 KiB-stack worker thread (`fs_vmu.c`, mailbox, 4-write queue)
  so the menu/runtime stay responsive; `SV_Frame` drains completions and
  `FS_VMU_WaitWrites()` flushes before loads/quit.
- Animated VMS icon: `cook/vmuicon.py` restyles the m_cursor PNGs into
  `pics/vmu_save_icon{0,1,2}.vmi` (32 B ARGB4444 palette + 512 B 4bpp bitmap;
  green classic-cover emblem on black, `VMU_ICON_SRC_PICS`/`VMU_ICON_PICS`
  in `model/formats.py`); the DC `pics` view ships them loose and `fs_vmu.c`
  loads them with `FS_LoadFile` when writing a save (3 frames, `icon_cnt=3`).
  No icon bitmaps embedded in the executable.
- `src/client/vmu_q2.xbm` — 48×32 1-bit save icon art.
- VMU LCD screen icons: `cook/vmuicon.py` resizes curated
  `stuff/q2stuff/vmu_icons/*.png` to loose `.lcd` files (`VLCD` 8-byte
  header: u16 LE width/height, then 1bpp rows row-major MSB-left top-left,
  1 = lit; `VMU_LCD_ICONS`/`VMU_LCD_SCROLL_ICONS`/`VMU_LCD_ALL` in
  `model/formats.py`). `idlogo.png` → 48x32 `pics/vmu_idlogo.lcd`, loaded on
  demand by `SCR_PlayRoq` for `video/idlog.roq` (`FS_VMU_LCDShowFile`),
  drawn on every VMU LCD with `vmu_draw_lcd_rotated` and freed immediately;
  `q2logo.png` → wide 32-row `pics/vmu_q2logo.lcd` (trailing blank gap leaves
  space before the repeat), scrolled left→right with UV wrap
  at 10 px/s as the **default idle animation** whenever no gameplay/demo
  screen or static idlog icon is active (menus, console, loading,
  non-idlog cinematics); loaded lazily once from disc and kept (small, not
  embedded). Gameplay/demo animation: all `m_cursor0..14` frames packed side
  by side into one 48x32-per-frame atlas `pics/vmu_cursor.lcd` (720x32,
  2888 B, `VMU_LCD_CURSOR_*`), played at 100 ms/frame while
  `FS_VMU_LCDUpdate(gameplay_session, gameplay_show, ms)` reports a visible
  gameplay/demo screen; its atlas is loaded with the session and freed on
  exit/cinematics (`FS_VMU_LCDGameplayStop`). `roq_dc` keeps the default
  scroll running via its render callback during non-idlog movies and
  suppresses it while the static idlog icon owns the screen
  (`roq_vmu_static`). Never embedded in the executable.
- Reference lab outside the hot path: `stuff/experiments/vmulab/` (SPEC, codec, KOS VMS
  simulator, world simulator, `dump.py` inspector against real `MKQ2U` + `.bsp`).

---

## Palette Interface

The palette system (in `src/backends/video/refresh/r_palette.c` / `r_shared.h`) feeds both renderers' color pipeline:

- `pal_base` - original 256-entry palette as `uint32_t*` (from game assets).
- `pal_gammatable` - gamma-corrected lookup (`uint8_t*`).
- `pal_rgba` / `pal_current_rgba` - gamma-corrected 32-bit tables (`uint32_t*`); `pal_current_rgba` is the active palette (gamma + overbright applied). `pal_quant5` holds the 5-bit quantized channel table (`uint8_t*`).
- `Palette_UpdateGamma()` - rebuilds tables when `vid_gamma` or overbright changes. PVR programs palette RAM (bank 0 standard + banks 1..3 custom-palette cache, see `pvr/pvr_image.c`); GL uses `glColorTable`.

---

## Key Components & Files
- **`src/`**: All Makroncast source code (`client/`, `server/`, `game/`, `common/`, `backends/`, `editor/` — PC-only flare editor).
- **`objs_common.mk` / `objs_pc.mk` / `objs_dreamcast.mk`**: Source-to-object mapping (shared / PC / DC).
- **`config.mk`**: Build configuration (platform, sound backend, ROQ/curl, RAM, serial, ramcast options).
- **`config.py.example`**: Python defaults for tooling (paths, texture formats, container, sound, video).
- **`config.local.py`**: Local overrides (gitignored).
- **`mkdc`**: Thin bash wrapper that calls the Python toolchain (`./mkdc <cmd> --help`); runs it inside KOSAIO by default, host fallback (`MKDC_PYTHON=host` forces host; `runpc`/`rundc`/`shell` host-only).
- **`stuff/tools/python/`**: Python toolchain (CLI dispatcher, build, run, cook, sync, CDI, lint, doctor, status).
- **`stuff/experiments/`**: Reference labs outside the engine: `mcmd2lab/` (MCMD2 encoder/decoder/verify), `mcbsplab/` (MCB1 viewer + face-fusion review), `vmulab/` (VMU save codec/simulators).
- **`stuff/q2stuff/`**: Curated assets: `configs/` (`mkdc.menu` prod, `mkdc_dev.menu` dev, `mkq2.cfg`), `flares/maps/` (curated flare JSONs), blob-shadow model.
- **`stuff/dreamcast/` + `stuff/pc/`**: Per-platform homes (manifests, emu, converters).

## Build Instructions
- `./mkdc pc` or `./mkdc pc --arch 32` - PC build (`--mcmd2` for MCMD2 support)
- `./mkdc dc` - Dreamcast build (MD2-only by default; `--mcmd2` enables MCMD2)
- `./mkdc cdi` - Package the Dreamcast CDI from sources
- `make pc` or `make pc.gl` - Direct Makefile targets (`MCMD2=1` opts into MCMD2)
- `./mkdc cook --png --pvr` - Full texture cook pipeline (WAL→PNG→PVR)
- `./mkdc cook --fanstrip` - MD2 glcmd fan→strip pass (`--dc`/`--pc` include it; `--mcmd2` also runs it)
- `./mkdc cook --mcmd2` - Explicit MCMD2 bake (not part of default cook/sync)
- `./mkdc sync` - Sync DC mirror view (default, MD2); `./mkdc sync --mcmd2` selects `.mcmd2`; `./mkdc sync pc` for PC

The build uses `WRAP_LDFLAGS` (`--wrap=malloc --wrap=free --wrap=calloc --wrap=realloc --wrap=memalign`) to route heap allocations through ramcast. The generic interceptors live in `libramcast_wrap_*` (ramcast repo, `src/wrap/`); Makroncast policy (`TAG_LIBS` + cinema-arena fallback, registered by `MEM_WrapInit()`) lives in `src/common/wrappers.c`.

## Environment Constants
- **OS**: Linux (Development) / KallistiOS (Target)
- **Compiler**: gcc (PC) / sh-elf-gcc (Dreamcast via KOS)
- **Tooling**: Python 3 + Pillow (`stuff/tools/requirements.txt`) for
  `./mkdc`; preferred inside the KOSAIO container (`python3-pil`), host
  Python only as fallback and for `runpc`/`rundc`/`shell` (`MKDC_PYTHON=host`
  forces host).
- **External Libraries**: ramcast, SDL2, zlib, OpenGL, OpenAL, sh4zam, dreamroq

### Known-good DC toolchain snapshot (2026-12-29)
Recorded from the working `KOSAIO` container (used to validate the current
build); update deliberately when upgrading the toolchain:

| Component | Revision / hash |
|---|---|
| KOS | `2c959905c17a4185189a65256724426d09e07b33` (`2c95990`, 2026-12-26, version 2.3.0) |
| sh4zam (kos-ports 1.0.0) | `a17755714930fca95c228ad715873afe9ff50d78` (header API `0.11.0`) |
| ramcast | `a4bb038c5f91ff93bd095678333fbf852ba56cf5` (2026-12-28) |
| kos-ports | `eb864debbfdf44b0fbcc14fd2db07247b3bfb6df` |
| sh-elf-gcc | 15.2.0 |
| `libkallisti.a` sha256 | `90c1566e1fde65a5400467eb183561bb0c7f9abc78d6e70621247931c33702ce` |
| `libsh4zam.a` sha256 | `54639d6188c5f769d8126209c622d15419223df07a0c220d763579dd7227b90e` |
| `libramcast_dc.a` sha256 | `41a8a6b764b653e982cfdda3b3c5eb1263e5315d6affa5bda69b08be2f5d66d0` |
| `libramcast_wrap_dc.a` sha256 | `0a230e78746a364e057e92d273d89bb6849c10c05779e357606f035d3cb5eb24` |
| `libramcast_debug_dc.a` sha256 | `72e1e87aa8608d4bab1482b96dc765f2a38cb4bd1c8c934eee88678d86230101` |

Context: the container KOS tree is `2c95990-dirty` only from local kos-chain
build-config edits (`utils/kos-chain/Makefile.*.cfg`), the untracked generated
`.kos-manifest/`, and `utils/bincnv/`. Host `reference/` checkouts are
different/newer (`reference/KallistiOS` `06c34108...`, `reference/sh4zam`
`1565dfde...`); do not confuse them with the installed container libraries.

### Development notes
- The DC toolchain lives in the `KOSAIO` container ([KOSAIO / KallistiOS
  All-In-One](https://github.com/Shockblast/kosaio), a container-based
  Dreamcast toolchain/SDK manager; required setup: `kosaio install kos`,
  `kosaio clone kos-ports`, `kosaio install sh4zam libzip libdreamroq ramcast`):
  `./mkdc dc` compiles
  Dreamcast (PVR + AICA) and `./mkdc pc` compiles PC. For now that container
  does NOT ship the GLdc/ALDC headers/libraries, so `gldc` and `aldc` cannot be
  built there; omit those variants until installed. Still run `./mkdc lint`
  and review DC-only diffs when the toolchain can't cover them.
- License headers are provenance-tracked in
  `stuff/dreamcast/headers_provenance.json` (upstream Id/Yamagi header first,
  Makroncast modifications below). Run `./mkdc lint-headers` after touching
  `src/`; `--fix` restores lost upstream headers from `MKDC_YQUAKE2_REF`.
- Dreamcast can boot loose from SD: copy the `gamedata/quake2/` mirror to
  `/sd/quake2/` and launch its `.bin` from DreamShell's **File Manager**;
  `Sys_GetWorkDir` probes `/pc` → `/sd/quake2` → `/sd` → `/cd`. CDI from SD
  uses DreamShell's **ISO Loader** with **Homebrew** and **IP.BIN Cut** enabled.
  Known limitation: music playback stutters when reading from an SD card over
  the serial-port adapter for both loose-SD and CDI-on-SD (CDI worst); GDEMU
  music is untested.
- Serial logs need a `*_debug` binary + `WITH_SERIAL=yes` in `config.mk`
  (config.mk.example default is `no`; set `yes` for serial capture/Flycast terminal,
  keep `no` for DreamShell/SD, where SCIF traffic can
  disturb the SD card in SPI mode). KOS stdout routes through dbgio; without
  dcload the `null` fallback also mutes the Flycast terminal, so
  `WITH_SERIAL=yes` forces `scif` outside dcload-ip. `Com_Printf`
  auto-echoes to serial via `Sys_ConsoleOutput`, so never add a second
  `Sys_DebugPrintf` for the same line.
- The user can't type in the emulator: expose test hooks as menu entries and
  switch at runtime with `menu_load mkdc_dev.menu` (back with
  `menu_load mkdc.menu`) — no rebuild, no repackaging needed. Menus are
  versioned in `stuff/q2stuff/configs/` (`sync --only cfg` installs both);
  `cdi --minimal --update-bin` refreshes binaries + boot menus/cfgs in the
  persistent minimal tree only, while a full CDI requires plain `cdi`.
- Engine init order is `Qcommon_Init → Sys_Init → OS_Init`; register console
  commands there. `Sys_InitCPU()` is defined but never called.
- Stack/boot mode (DC): the engine runs on a dedicated game thread with a
  32 KB heap stack while the KOS kernel thread (64 KB `THD_KERNEL_STACK_SIZE`)
  waits in `thd_join` (`main_dc.c`). An alternative unified mode (engine on the kernel thread
  with its stack enlarged at runtime by patching kthread fields + ramcast
  `stack_margin`; no KOS rebuild) was A/B-tested on HW and **rejected
  and removed**: it showed PVR tile-square artifacts, lightmap flicker
  and cinematic artifacts that the dedicated thread does not, at
  identical fps and identical PVR error counters (ISP_OUTOFMEM/OPB
  overflow events occur in both modes and are not the artifact cause).
  No mechanism for the difference was found in the KOS thread code —
  scheduling, wakes, priority and FPU context are identical for both
  thread kinds; only stack address and reent/TLS placement differ.
  Measured heap-stack peak via `mem_peaks` (post-BSS-opt, 2026-12-12):
  menu 13 KB, base1 14 KB, power2+`give all` 17 KB, +unit1/train 21 KB,
  and cinematics in the same session leave the peak at 21 KB — the old
  32 KB peak was the 32 KiB `Con_CheckResize` stack `tbuf`, removed by
  the DC `CON_TEXTSIZE 8192`. The game stack is now 32 KB (was 64 KB;
  briefly 48 KiB) with a per-frame detector (`MEM_GameStackOverflowed()`
  checked in `Qcommon_Mainloop`) that prints a one-time console+serial
  `ERROR` when the high-water comes within 1 KiB of the bottom: 11 KB
  of margin over everything measured, and a loud signal instead of
  silent heap corruption if a future path goes deeper (Zone runs
  near-full on power2, hence the reclaim). Caveat: the Flycast
  fidelity observation below was made under the unified build —
  re-verify emulator fps behavior under the legacy thread before
  trusting Flycast timedemos again.
  Measured side effect in Flycast (unified build): emulation was
  performance-faithful — zones that drop to ~15 fps on real hardware no
  longer held ~56 fps in the emulator, so Flycast timedemos were a valid
  proxy again. Pre-change emulator fps figures are not comparable. The
  `mm_sbrk` ceiling compiled into KOS guards at top-64 KB (the stock
  kernel stack), and post-pool heap growth relies on the audited ~0
  growth (watch `mem_peaks`).

## Backend/HAL Boundary Rules

`src/backends/` is the single source of truth for interaction with the
operating system, platform APIs and external libraries:

- Outside `src/backends/` do not include platform headers (`<kos.h>`,
  `<dc/...>`, `<windows.h>`, `<sys/stat.h>`, `<SDL...>`, `<GL/...>`, etc.)
  and do not call `fopen/fclose/fread/fwrite/fseek/ftell/fflush/fprintf/
  fputs/fgets`, `stat`, `getenv/setenv`, `time/localtime`, `pvr_*`, `kos_*`,
  `thd_*` or `mutex_*` directly. Use the HAL/bridge (`IO_*`, `Sys_*`,
  `MEM_*`, `CPU_*`, `NET_*`, `SND_*`, `Display_*`/`GFX_*`).
- File I/O in common code goes through `hal_fs.h` (`IO_FOpen`, `IO_FRead`,
  `IO_FWrite`, `IO_FSeek`, `IO_FTell`, `IO_FClose`, `IO_FFlush`); formatted
  helpers `Q_FWritef` and `Q_FGets` live in `shared.c`. Do not mix stdio
  functions with `IO_FOpen` handles (on DC the handle is an encoded fd).
- `clientserver.c`/`cvar.c`/`frame.c` use the `FS_Log*` and
  `FS_GetWritePath` backend helpers; platform-specific buffering policy lives
  in `fs_dc.c`/`fs_pc.c`.
- Backend capability queries (`SND_PreferCookedAdpcm`, `SND_HasLongSfxStream`,
  `SND_OverlapVoices`, `SND_NativeAdpcm`, etc.) keep platform branches out of
  engine sound code.
- Use `Q_strlcpy`/`Q_strlcat`/`Com_sprintf`/`snprintf`; never raw
  `strcpy/strcat/sprintf/vsprintf/gets`.
- `./mkdc lint` enforces these checks via `lint/guardrails.py` (backend
  boundary + unsafe strings + platform-ifdef report). `./mkdc ci` runs the
  full local test suite used by GitHub Actions.
- Platform `#ifdef`s for pure product/UI differences may remain, but they must
  not contain system/API calls; classify new ones explicitly in review.

---

## Code Style
- No anonymous (bare `{}`) blocks to scope locals mid-function or inside
  `case` labels: declare all locals at the top of the function, next to the
  existing declarations. Consistent with the codebase and safe for the
  SH-4 toolchain.

---

## Debugging Methodology

General principles for any "works on PC, broken on DC" or renderer bug.
Environment facts (serial setup, toolchain, dev menus) live under
Environment Constants; past SH-4 bugs live under SH-4 / Dreamcast Pitfalls.

### 1. Discriminate by what WORKS
- **UI ok, world broken** → bug is in the shared world path (`r_lightmap.c`,
  `r_warp.c`, loaders), not in 2D/draw code.
- **PC ok, DC broken** → suspect DC-only code (`arch_sh4.h`, `cpu_dc.c`,
  `pvr/`, `textures/pvr.c`, cook flags). Shared C code is proven by PC.
- **Both DC renderers (PVR + GLdc) broken identically** → bug is in code
  both execute (shared refresh, `DotProduct`, loaders, MCBSP), NOT in either
  backend. Do not audit `gl_surf.c` vs `pvr_surf.c` separately first.
- **View-dependent symptom** (warning/error only looking somewhere) → the
  culprit runs only for visible geometry (per-surface/per-entity code,
  flowing scroll, dlights, sky faces). Correlate log timestamps with camera.

### 2. Verify before synthesizing
- Read the exact lines (`file:line`), don't trust summaries. Check git
  history (`git log -S`, `git blame`) for WHEN a behavior changed.
- For view-dependent symptoms, correlate log timestamps with camera.
  Prefer serial logs over the in-game console (it scrolls) — see Development notes.

### 3. Joint live debug (PC)
The game client ignores stdin (`Sys_ConsoleInput` only runs dedicated), so a
debugger drives it via `call (void)Cbuf_AddText("cmd\n")` while stopped.
`runpc --tmux` shares one live session between owner (plays) and guest
(inspects); impl in `stuff/tools/python/run/engine.py` (`_exec_shared`
uses only ancient tmux primitives: `has-session` + `new -d` + `attach`).
Owner's terminal IS the session (`mkdc-q2`); guest uses
`tmux capture-pane -t mkdc-q2 -p` (read) + `send-keys` (write).
Re-attach with `tmux attach -t mkdc-q2`, reset with `tmux kill-session`.
Protocol: guest never touches a running game unannounced — owner says
"mira", guest inspects (`p`/`call`/backtrace), guest says "sigue".
While the guest holds it stopped, the game (and its clock) is frozen.
(No gdbserver path: a second tracer can never attach to a ptraced
process, and tmux already covers the joint case with a better UX.)

### 4. Performance optimization & source-port comparison
- **Start from measurements, not guesses**: read the latest metrics dumps
  (`metrics_dump`/`metrics_dump_save`, `logs/MKMETR*.TXT`) and compare at the
  same viewpoint. Normalize by workload unit (`us/index`, `us/entity`,
  `us/frame`) because scene entity counts change between dumps. Timers nest:
  `R_AliasEmit1` includes `R_AliasXform`; `R_AliasXform` is also reused by
  the masked-glow walk. Debug-only instrumentation inflates dumps: timers
  need `cl_metrics_profiling != 0`, `PVR_MetricCount` calls are compiled out
  in release, and `SCR_Overlay`/`SCR_Menu` are debug/menu costs. When a dump
  is taken from the menu/console, `metrics_dump` prints the last retained
  sample (`has_value`) for metrics not updated in that frame — don't read
  stale persistent entries as current-frame timings.
- **Classify the bottleneck before editing**: CPU instruction count vs
  SQ/TA submit (`PVR_RegMs`, `RndMs`) vs vertex-buffer pressure
  (`PVR_VtxBuf`/`PVR_TAHot`, which also suppresses glows via
  `PVR_GlowAllowed`). Past analysis (`IA/archivado/analisis-ps2.md` §8.1)
  found alias emit submit/SQ-bound; micro-optimizing instructions when the
  vertex buffer is near full has diminishing returns. For alias work,
  `bench_items` stresses many small entities, `bench_enemies` stresses
  large models + MCMD decode + TA pressure, `base1` is world/lightmap-bound.
- **Visual-neutral first**: keep geometry, UVs, colors, primitive order and
  EOL flags identical; put risky fast paths behind conservative tests with
  an exact fallback (e.g. `all_front` bbox test with padded bounds, fallback
  to per-vertex vis). Validate same `R_AliasPrims`/`R_AliasIdx`/`R_AliasClip`/
  `R_AliasDrop` counts and test near-plane crossings, glowmasks, shell models
  and the viewmodel. One optimization at a time, with a baseline dump and an
  A/B dump; commit stable tested changes (`area: description`) before the
  next experiment and leave unrelated working-tree edits out of the commit.
- **Source-port comparison**: reference ports live under
  `/home/daniel/Documents/projects/q2_sourceports/` (notably `quake2-ps2`,
  `quakespasm-dc`, plus `q2dos`/`quake2-q2p`/etc.) and the platform/library
  references (KOS, sh4zam, libdreamroq) under
  `/home/daniel/Documents/projects/reference/`. Existing port analysis:
  `q2_sourceports/analisis-ps2.md` (mirror in `IA/archivado/analisis-ps2.md`).
  Compare the actual code paths, not just feature lists, and separate
  hardware-specific ideas (PS2 VU1/DMA/GS, GLdc GL pipeline) from portable
  ones. Concrete example: PS2/quakespasm-dc expand glcmds to triangle lists,
  but on PVR that increases vertex count and hurts the 1 MB TA vertex buffer;
  Makroncast strips + per-unique-vertex hoist are the right fit. Always
  check the real PVR paths (`pvr_alias.c`, `pvr_context.c`, `pvr_surf.c`)
  and KOS headers before porting an idea.
- **Verification gate**: compile the real variants via `./mkdc pc` and
  `./mkdc dc` (PVR + AICA; `gldc`/`aldc` are not installed in the container
  for now) and run `./mkdc lint`. Final validation is user-side
  HW/Flycast: `./mkdc dc` + `./mkdc cdi` (or `cdi --minimal --update-bin`), then check both the metrics
  dump and the visual cases above.

## SH-4 / Dreamcast Pitfalls

Distilled from bugs fixed in this repo. Each item is a rule plus why it matters and the fix.
Gate: run `./mkdc lint` before concluding any DC-vs-PC behavioral bug is not type-related,
and after touching physics/prediction/message code.

- **FPSCR.PR=1 + FTRV/FIPR**: sh4zam inline asm requires PR=0 but the
  compiler doesn't know it. Any `double` (constants like `40.0`, `M_PI`,
  `cos/sin/tan`, `GLdouble` math) in a function that also runs FTRV/FIPR
  — directly or via macros like `DotProduct` — lets the scheduler place
  the FPU op inside the PR=1 window (`FTRV with FPSCR.PR=1` on Flycast;
  TA hang on real HW). Fix: float-only
  (`40.0f`, `(float)M_PI`, `cosf/sinf/tanf/sqrtf/fabsf`) in render paths.
  `PVR_BeginFrame` re-asserts PR=0 and counts violations on serial.
- **TA strip discipline**: every submitted strip must end with EOL. Never
  `return`/`break`/`goto` out of a vertex loop after committing non-EOL
  verts — it desyncs the TA stream and corrupts later primitives.
  Route all near-plane cases through `PVR_ClipAndSubmitTriangle` (drop / fast-path /
  clip, always terminated). Audit any new emitter for this.
- **Recompute beats caching past the operand cache**: the D-cache is ~16 KB.
  Cache only working sets that fit; stream the rest (a 32 KB per-draw clip cache
  measured net-zero vs transform-on-the-fly: the evictions cost more than the saved FTRVs).
- **Column-major bank slips**: sh4zam matrices use `elem2D[c][r]`.
  When filling by hand, verify each element against the spec; on mismatch,
  compare term by term with the `cpu_pc.c` reference implementation.
- **Bitmask width**: `1u << i` is UB for `i >= 32` (`PVR_MAX_POLY_VERTS`
  is 64). Use `uint64_t` + `1ull`.
- **KOS asserts POT texture dims**: `pvr_poly_compile` aborts
  (`Invalid texture U/V size`) on any non-POT width OR height, even
  stride. Cook rule: VQ only square-POT exact; everything else raw
  stride (`write_stride_pvr`, `FMT_RAW`) with POTxPOT dims (skins AND world
  rescale to nearest POT box, so tiling stays seamless with a slight stretch
  like the GL build — edge-padding streaks on REPEAT). Non-square POT pairs
  (2:1/4:1) stretch to square + VQ; the `.pvr` carries a trailing `MKOO`
  chunk (12 B: orig dims) so `LoadPVR` bakes world UVs against ORIGINAL dims
  while uploading the square blob (`width/height` = orig, `upload_*` = file).
  No map rebake is needed. Raw POT uploads are
  twiddled at load (`pvr_txr_load_ex`) so REPEAT works; the translucent
  world/water pass uses MODULATEALPHA so vertex alpha (TRANS33=0.33,
  TRANS66=0.66, like GL) drives blending.
- **Duplicate symbols**: do NOT use `-Wl,--allow-multiple-definition`; it
  lets a stub shadow real code by link order. One definition per symbol;
  check `objs_*.mk` order when in doubt. The link must stay clean without
  the flag.
- **Cull-vs-project**: if `r_cull 0` fixes disappearing surfaces, the
  frustum planes (built via `CPU_*` SH-4 paths) disagree with the
  projection — compare against the `cpu_pc.c` reference implementation
  term by term.
- **Vector macros assume float[3]**: `arch_sh4.h` redefines `DotProduct`,
  `VectorCopy/Subtract/Add/Clear/Negate` as 12-byte `shz_vec3_t` struct
  ops. The generic PC macros are element-wise and type-agnostic, so passing
  `short[3]` (`pmove.origin/velocity`, `cmd->angles`, `predicted_origins`)
  or `int[3]` works on PC and silently over-reads/overwrites 6 bytes on DC.
  Symptom: sane values on PC vs garbage-scale values on DC from the
  same code (e.g. `prediction miss: -16714367`, impossible as a sum of
  shorts). Fix: explicit element-wise ops at those callsites (precedents:
  the NOTE comments in `CL_BaseMove` (`cl_input.c:475`) and `PM_SnapPosition`
  (`pmove.c:1175`)).
  Sibling of the same family: `long` is 32-bit on SH-4 (ILP32) vs 64-bit
  on PC (LP64) — never use it for 64-bit quantities or pointer tagging.
