# Makroncast Project Summary (Context for AI)
# ============================================

## Project Overview
**Makroncast** is a high-performance fork of **Yamagi Quake II** targetted at the **Sega Dreamcast**.
The core objective is to optimize the software renderer and engine for the **SH-4 CPU** architecture using **KallistiOS (KOS)**.

## Architecture: Standalone Codebase

Makroncast started as a fork of Yamagi Quake II with a 4-tier adaptation strategy to keep `yquake2/` unmodified. Over time, **all code was migrated to standalone Makroncast files** - the Tier system is no longer used.

### What remains from the original architecture:

| Mechanism | Current Status | Purpose |
|---|---|---|
| Tier 3: Proxy Includes (`#define` + `#include` + `#undef`) | ❌ Eliminated | All previous proxies converted to standalone files |
| Tier 4: Full Module Replacement | ❌ Obsolete | All files are now native Makroncast; no replacements needed |

### Current file structure

**All source code lives in `src/`.** No objects are compiled from `yquake2/src/`. The yquake2 submodule remains only for:
- Reference headers (included via `-I` paths for compatibility)
- Tooling references (documentation, build scripts, game assets)

### Mirror Layout

All runtime files (assets and binaries) live in a single `gamedata/quake2/` directory. Both debug and release binaries coexist with `_debug`/`_release` suffixes (e.g. `makroncast_dc_gldc_debug.bin`). Assets are stored once - no more duplication across `q2debug/` and `q2release/`.

### Build matrix (3 renderers x 2 sound backends)

| # | Plataforma | `--rend` | `--snd` | Binario | Renderer / Sonido |
|---|---|---|---|---|---|
| 1 | PC | `gl` | - | `makroncast_pc{32,64}_gl_<mode>` | OpenAL desktop |
| 2 | DC | `gldc` | `aica` (default) | `makroncast_dc_gldc_aica_<mode>.<bin/elf>` | GLdc + AICA nativo |
| 3 | DC | `gldc` | `aldc` | `makroncast_dc_gldc_<mode>.<bin/elf>` | GLdc + ALDC (fallback) |
| 4 | DC | `pvr` | `aica` (default) | `makroncast_dc_pvr_aica_<mode>.<bin/elf>` | PVR nativo + AICA nativo |
| 5 | DC | `pvr` | `aldc` | `makroncast_dc_pvr_<mode>.<bin/elf>` | PVR nativo + ALDC (fallback) |

The DC GLdc binary was renamed from `makroncast_dc_gl_*` to `makroncast_dc_gldc_*` to distinguish it
from desktop GL. `gl` is PC-only; on DC the renderer is always `gldc` (no alias).

## Build System

### File Structure
The build is split into three object-definition files, included by the `Makefile` based on platform:

| File                | Purpose                                                                                            |
| ---------------------| ----------------------------------------------------------------------------------------------------|
| `objs_common.mk`    | Object lists shared by both platforms (common, game, client, server, sound, refresh, metrics)      |
| `objs_pc.mk`        | PC/Linux-specific object lists (`PLATFORM_OBJS_`, `CLIENT_PLATFORM_OBJS_`, `SOUND_PLATFORM_OBJS_`) |
| `objs_dreamcast.mk` | Dreamcast-specific object lists (same categories)                                                  |

### Configuration
`config.mk` (included by `Makefile`) and `config.py.example` (Python defaults):

```
# config.mk
PLATFORM := pc           # dreamcast or pc
SND_BACKEND := aica      # aica | aldc | off (aica = Dreamcast native AICA, default)
PC_RAM_MB := 512         # Memory pool size for PC
PC_ARCH := 64            # 64 (native) or 32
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

**Dev tool (`./mkdc`)** - single entry point for all operations:
```
Usage: ./mkdc <command> [options]

Build commands:
  dc [--release] [--rend pvr|gldc] [--snd aica|aldc|off]   Compile Dreamcast binary → quake2/ (pvr + config.mk SND_BACKEND, default aica)
  pc [--release] [--rend gl]       Compile PC binaries → quake2/
  pc --arch 32                     Compile PC 32-bit (default: 64)
  clean [--debug] [--release] [...]     Remove build artifacts
  build [--release] [--rend pvr|gldc] [--snd aica|aldc|off] [--skip-assets]   Full Dreamcast build (pvr + config.mk SND_BACKEND + assets + CDI by default)

Run commands:
  runpc [--debug|--release] [--rend gl] [--arch 32|64] [--gdb]
  rundc [--debug|--release] [--rend pvr|gldc] [--snd aica|aldc|off] [--emulator flycast] [--minimal] [--gdb] [--cdi]
  shell [<cmd>]

Asset commands:
  cook --png [--pvr] [--dxt] [--jobs N]  Textures
  cook --adpcm [--wav] [--ogg] [--jobs N]     Audio
  cook --roq [--name NAME]                     Video
  cook --mcbsp [--jobs N] [--force] [--name NAME]   Bake IBSP38 → MCB1 .mcbsp (pre-parsed maps)
  cook --mcmd2 [--jobs N] [--force] [--name NAME]   Bake MD2 → MCMD .mcmd2 (compressed models, best v1/Q per file)
  cook --flares [--import] [--name NAME] [--force]  Compile curated flare JSONs (q2stuff/flares/maps/) → staging maps/*.flare
  cook --lower-case                            Lowercase staging
  dedup [--json] [--db PATH]                   Analyze texture duplicates (measurement, read-only)
  dedup --apply                                Move duplicates to textures/common/ (staging + mirror)
  sync --wal|--pcx|--tga|--bsp|--md2           Game assets → quake2/
  sync --mcmd2                                Compressed models → quake2/ (engine prefers over .md2)
  sync --mcbsp                                Pre-parsed maps → quake2/
  sync --flare                                Flare binaries + curated JSONs → quake2/ (both spellings --flare/--flares)
  sync --wav|--ogg|--cin                       Audio & video → quake2/
  sync --png|--dxt|--adpcm|--roq               Converted formats → quake2/
  sync --core|--cfg|--bench                    Core files, configs, bench
  sync --blob-shadows                          Blob shadow assets → quake2/ (copy from q2stuff, direct)
  sync [flags] --remove                        Remove instead of copy
  unpack                                      Extract PAKs to staging
  cdi                                         Package CDI from sources (B5; escape: MKDC_CDI_LEGACY_STAGE=1)
  cdi --minimal                               Quick-test CDI (whitelist from minimum.txt + dc-exclude.txt, no mirror changes)
  cdi --update-bin                            Quick-test CDI, refresh binaries + boot menus/cfgs from sources (no full rebuild)
  cdi --rend pvr|gldc [--snd aica|aldc|off] [--release]   Direct-boot CDI (game ELF as 1ST_READ.BIN, pvr+config.mk SND_BACKEND by default; own output name)
  strip [--keep-png]                          Strip debug assets from quake2/

Check/view commands:
  lint          Audit SH-4 vector-macro operand types (short/int misuse)
  doctor [--json]  Read-only sanity checks (env, tools, bins, manifests, menus, reproducibility)
  status [--minimal] [--json]  Read-only census: staging vs mirror per format, bins, CDIs
```
Source manifests (all same pattern language, see `lib/manifest.py`):
`stuff/dreamcast/manifests/minimum.txt` (minimal whitelist), `core.txt` (sync --core
file list, fallback built-in), `dc-exclude.txt` (never-on-DC filter with `!`
exceptions for engine-critical files), `pc-exclude.txt` (draft, unenforced).
Disc stages assemble from sources (staging + q2stuff + build/); the mirror
is a run/dev dir, not the disc source. Mirror-only survivors carried
explicitly: `config.cfg` (runtime state), `pics/pop.lmp`, mirror-only `.md2`
(extra asset packs removed from `unpack`) — see `_MIRROR_CARRY`/`_FALLBACK_EXTS` in `sync/cdi.py`.

All commands implemented in Python (`stuff/tools/python/`). The `mkdc` wrapper calls the Python dispatcher directly.

### Object Lists (per objs_common.mk)

| List | Contents |
|------|----------|
| `COMMON_OBJS_` | Core engine (memory, filesystem, system, cpu, netchan, pmove, unzip) |
| `GAME_OBJS_` | Game logic (mostly Yamagi, some Makroncast overrides) |
| `CLIENT_OBJS_` | Client (input, screen, console, menu, cin/roq video, metrics) |
| `SERVER_OBJS_` | Server (mostly Yamagi, with Makroncast overrides) |
| `SOUND_CORE_OBJS_` | Sound engine + decoders (ogg, wav, adpcm) - always except `SND_BACKEND=off` |
| `SOUND_OBJS_` | `SOUND_CORE_OBJS_` + `SOUND_PLATFORM_OBJS_` or fallback `snd_null` |
| `REFRESH_FILES_OBJS_` | Shared file decoders (pcx, wal, stb, palette, particles, models, pvs, common) |
| `REFRESH_MANAGER_OBJS_` | Shared renderer logic (image, model, light, cull, sky, warp, misc, cvar) |
| `GL_OBJS_` | GL1 renderer (atlas, buffer, cvar, draw, image, light, lightmap, main, mesh, misc, model, scrap, surf, warp) |
| `METRICS_OBJS_` | Metrics engine (debug-only, when `MODE=debug`) |
| `METRICS_STUB_OBJS_` | Always-linked cvar stubs for metrics callsites |
| `CORE_OBJS_LIST` | Aggregate of all the above (used as base for both render targets) |

### Platform Object Selection

| List                    | PC (`objs_pc.mk`)                                                                        | Dreamcast (`objs_dreamcast.mk`)                                                           |
| -------------------------| ------------------------------------------------------------------------------------------| -------------------------------------------------------------------------------------------|
| `PLATFORM_OBJS_`        | `main_pc.o`, `sys_pc.o`, `fs_pc.o`, `os_sig_pc.o`, `net_pc.o`, `cpu_pc.o`, `ramcast.o`   | `main_dc.o`, `sys_dc.o`, `fs_dc.o`, `os_misc_dc.o`, `net_dc.o`, `cpu_dc.o`, `ramcast.o`   |
| `CLIENT_PLATFORM_OBJS_` | `in_pc.o`, `in_sdl_common.o`, `vid_sdl_common.o`, `vid_sdl_pc.o`, `gfx_gl_pc.o`, `dds.o` | `in_sdl_dc.o` (`WITH_SDL2=yes`) or `in_maple_dc.o` (default), `in_sdl_common.o` or `vid_kos_common.o`, `vid_sdl_dc.o` or `vid_kos_dc.o`, `gfx_gl_dc.o`/`gfx_pvr_dc.o`, `pvr.o` |
| `SOUND_PLATFORM_OBJS_`  | `al_pc.o`, `al_shared.o`                                                                 | `al_dc.o`, `al_shared.o` (aldc) / `aica_dc.o` (aica, `SND_BACKEND=aica`: sin `-lAL`/`-lpthread`) |

- `REFRESH_MANAGER_OBJS_` is shared and always linked (via `CORE_OBJS_LIST`).
- `GL_OBJS_` linked when `BUILD_TYPE=gl` (the only renderer; the soft renderer was removed).

### Platform Detection (`arch.h`)
At compile time, `src/backends/cpu/arch.h` auto-selects between `arch_pc.h`/`limits_pc.h` (PLATFORM_PC / `__linux__`) and `arch_sh4.h`/`limits_dc.h` (PLATFORM_DC).

### Build Modes
Both modes compile into the same `quake2/` mirror with suffixed names:
- **`debug`** (suffix `_debug`): `-g -DDC_DEBUG -DDEBUG_BUILD -DENABLE_METRICS=1`
- **`release`** (suffix `_release`): `-O2` (metrics default to 0 via `metrics.h`)

### External Libraries
| Library | PC | Dreamcast |
|---------|----|-----------|
| ramcast | `-lramcast_pc` (64-bit) / `-lramcast_pc32` (32-bit) | `-lramcast_dc` |
| SDL2 | via kosaio `sdl2-std.mk` | via kosaio `sdl2-dc.mk` |
| zlib | `-lz` | `-lz` |
| OpenGL | `-lGL` | - |
| `OpenAL` | libopenal.so.1 (dlopen) | ALDC `-lAL -lpthread` solo con `SND_BACKEND=aldc` (`aica`/`off` no linkan OpenAL) |
| SH-4 | - | `-lsh4zam` |
| Dreamcast video | - | `-ldreamroq` |

---

## Renderer Architecture (2 Layers)

The refresh (renderer) system has two layers, selected at link time:

```
                           ┌──────────────────────────────┐
                           │  r_shared.h / r_local.h       │  Shared types & decls
                           │  r_cvar.c / r_image.c         │  Shared implementations
                           │  r_model.c / r_cull.c         │
                           │  r_light.c / r_sky.c          │
                           │  r_warp.c / r_misc.c          │
                           │  r_shadows.c                  │
                           └──────────────────────────────┘
                                       │
                                       ▼
                     ┌──────────────────────────────┐
                     │  gl1/  (OpenGL / GLdc)       │
                     │  gl1_cvar.c                  │
                     │  gl1_main.c                  │
                     │  gl1_image.c, ...            │
                     │  header/local.h              │
                     │  gl1_atlas.c                 │
                     └──────────────────────────────┘
```

- **Shared layer** (`src/backends/video/refresh/r_*.c`): Always linked (via `REFRESH_MANAGER_OBJS_` in `CORE_OBJS_LIST`).
- **GL1 layer** (`src/backends/video/gl/`): Linked when building the GL target. This is the only renderer; the software renderer was removed.

The include chain is:
```
  gl/header/local.h  ──→  r_local.h  ──→  r_shared.h  ──→  ref.h
```

### CVAR System

Cvars are registered by dedicated files:

| File | Function | Scope |
|------|----------|-------|
| `r_cvar.c` | `R_RegisterShared()` | Shared renderer cvars |
| `gl/gl_cvar.c` | `R_RegisterGL()` | GL-only cvars |

`R_RegisterGL()` calls `R_RegisterShared()` first, so shared cvars are always registered before renderer-specific ones:

```
  R_RegisterGL() → calls R_RegisterShared() → registers shared cvars + commands
                 → then registers GL-specific cvars
```

The shared command list (`imagelist`, `screenshot`, `modellist`) is registered once by `R_RegisterShared()`.

**Naming convention**: Shared cvar pointers use the `r_` prefix (e.g., `r_lefthand`, `r_lightmap`). GL code that historically used `gl_lefthand` or `gl_lightmap` now has `#define` aliases in `gl/header/local.h`.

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

### MCMD Model Loading (resident, phase 2)

Animated models ship ONLY as `MCMD` containers (`players|models/**/*.mcmd2`,
`cook --mcmd2`, best v1-lossless/Q-lossy per file). The engine
(`Mod_ForName`) prefers `x.mcmd2` over `x.md2` and keeps the container
hunk-resident: frames decode on demand into a per-model LRU slot pool
(`MCMD_EnsureFrames`, `MCMD_POOL_SLOTS` = 8 in `mcmd2.h`: slots 0/1 are
the draw pair the lerp path indexes, 2.. cache phases for entities
sharing a model — without it every shared-model draw re-integrated from
the run head, ~60ms/frame in enemy-dense scenes), so residency ~= the
cook ratio (~65% of MD2) plus (POOL-2) slots. Extradata starts with a
classic-compatible `dmdl_t` (`ident=MCMD_MAGIC`); both draws remap the
entity to slots 0/1 around the untouched lerp path. Reference
implementation + spec live outside the repo in `mcmd2lab/` (verify:
198/198, incl. resume-from-cache; engine `mcmd2.c` uses a word-fed bit
reader that is bit-exact vs the lab loop — differential harness:
240 shipped files, 37k full + 195k resume decodes identical — plus a
`steps_decoded` diagnostic counter).

### GL1 Renderer Files

Located in `src/backends/video/gl/`:

| File | Purpose |
|------|---------|
| `gl1_main.c` | Entry point, `ri` interface, `R_RegisterGL()` |
| `gl1_cvar.c` | GL-specific cvars |
| `gl1_atlas.c` | Texture atlas packing / lightmap atlas |
| `gl1_image.c` | Texture upload, binding, lighting |
| `gl1_lightmap.c` | Lightmap management |
| `gl1_model.c` | Model drawing (alias, brush, sprite) |
| `gl1_mesh.c` | Mesh/subdivision drawing |
| `gl1_surf.c` | Surface / world rendering |
| `gl1_warp.c` | Warped surfaces (water, lava, etc.) |
| `gl1_draw.c` | Draw functions (pic, char, fill) |
| `gl1_light.c` | Dynamic lighting |
| `gl1_misc.c` | Miscellaneous GL state, gamma |
| `gl1_scrap.c` | Scrap texture atlas allocation |
| `gl1_buffer.c` | Vertex buffer management |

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

### Texture deduplication (`textures/common/`)

Identical textures repeated across per-map folders (buttons, lights, metals)
are deduplicated into a single `textures/common/` copy to save disc space:

- `./mkdc dedup` fingerprints every cooked PNG (SHA-256) into
  `build/textures.db` and reports the dedup opportunity per output format
  (PNG / PVR for DC / DDS for PC), collisions (same basename, different
  content — never mergeable) and `_glow` consistency risk.
- `./mkdc dedup --apply` moves the canonical copy of each safe basename to
  `textures/common/` in staging (PNG/PVR/DDS) and mirror (PVR), deleting the
  per-folder duplicates.
- **Only basenames byte-identical in EVERY folder are moved.** Collisions stay
  per-folder. `_glow` twins move only with their base (so a rewrite never
  orphans a glow), and special engine-meaningful prefixes (`*` water/lava,
  `sky`) are never relocated because the runtime matches them by name.
- The bake step (`cook --mcbsp`) rewrites the texinfo name from `folder/name`
  to `common/name` for every texture in the DB `movable` table, so the engine
  resolves the shared copy with zero runtime cost (no engine change). Re-bake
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
| `hal_cpu.h` | CPU intrinsics, memory ops | `CPU_SetupFPU()`, `CPU_Memcpy32()`, `CPU_FlushCache()` |
| `hal_fs.h` | Low-level file I/O | `IO_FOpen/FRead/FSeek/FTell/FClose()` |
| `hal_gfx.h` | Graphics HAL (2D/3D) | Textures, state (blend/cull/depth), frame lifecycle, palette, world/entity draw |
| `hal_input.h` | Input polling | `HID_Init/Shutdown/Update/Read()` - returns `input_state_t` (mouse, joystick) |
| `hal_ram.h` | Memory allocation system | `MEM_Alloc/Calloc/Realloc/Free()`, island management, tagged alloc, optimized SH-4 ops (Store Queue), stats |
| `hal_sound.h` | Audio HAL | `SND_Init/Paint/Update/Submit/GetSamples()` + music streaming |
| `hal_system.h` | OS services | `OS_Milliseconds/DebugPrintf/Error/Quit/Reboot()` |
| `hal_video.h` | Windowing, context | `Display_Init/InitGraphics/SwapBuffers/GetDesktopMode()` |

**Notable exception**: Networking (`net/`) has no bridge header - `net_pc.c` and `net_dc.c` each implement the full `NET_*()` API directly, selected at link time.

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
| `net/`        | `net_pc.c`, `net_dc.c` (no bridge, direct API)                                                                                                                                                                                                                                                  | BSD sockets (IPv4+6)                              | Minimal KOS UDP                                      |     |
| `os/`         | `main_pc.c`, `main_dc.c`, `os_sig_pc.c`, `os_misc_dc.c`                                                                                                                                                                                                                                         | Entry + ramcast init + signal handling            | KOS entry + tight memory islands + misc OS utils     |     |
| `ram/`        | `ram_main.c`, `ramcast.c`, `ramview.c`, `metrics_ram.c`                                                                                                                                                                                                                                         | ramcast library wrappers (shared, both platforms) | ramcast library wrappers                             |     |
| `sound/`      | `snd_main.c`, `snd_null.c`, `snd_cvar.c`, `AL/al_shared.c`, `AL/al_pc.c`, `AL/al_dc.c`, `AL/al_common.h`, `music/music_main.c`, `music/music_null.c`, `codecs/stb_vorbis.c`, `codecs/stb_vorbis.h`, `codecs/adpcm_sfx.c`, `codecs/adpcm_music.c`, `files/ogg.c`, `files/wav.c`, `files/adpcm.c` | OpenAL output (AL/al_pc.c + AL/al_shared.c)       | OpenAL output via ALDC (AL/al_dc.c + AL/al_shared.c) |     |
| `system/`     | `sys_main.c`, `sys_pc.c`, `sys_dc.c`                                                                                                                                                                                                                                                            | XDG, dlopen, dir listing                          | KOS timing, serial debug                             |     |
| `video/`      | `vid_main.c`, `vid_sdl_common.c`, `vid_sdl_pc.c`, `vid_sdl_dc.c`, `gfx_gl_pc.c`, `gfx_pvr_dc.c`, `files/*` (see below)                                                                                                                                                                          | GL + SDL                                          | PVR + SDL                                            |     |

### Graphics Backend

The video subsystem has multiple layers:

1. **`hal_video.h`** - Windowing layer: `Display_Init/InitGraphics/SwapBuffers()`. Implemented by `vid_sdl_common.c` (shared) + `vid_sdl_pc.c` / `vid_sdl_dc.c`.

2. **`hal_gfx.h`** - Graphics rendering HAL: textures, state, frame lifecycle, palette, draw calls. Implemented by `gfx_gl_pc.c` (OpenGL) / `gfx_pvr_dc.c` (PVR via GLdc).

3. **`vid_main.c`** - Glue layer connecting the engine's `GLimp_*` interface to the bridges:
   - `GLimp_Init()` → `Display_Init()`
   - `GLimp_EndFrame()` → `GFX_EndScene()` + `Display_SwapBuffers()`

### Video File Decoders

Located in `src/backends/video/files/`:

| Decoder | Format | Platform |
|---------|--------|----------|
| `pcx.c` | PCX images | Both |
| `wal.c` | WAL textures (Quake 2 native) | Both |
| `stb.c` | PNG, JPEG, TGA, BMP via stb_image | Both |
| `dds.c` | DDS (DirectDraw Surface) | PC only |
| `pvr.c` | PVR (PowerVR native) | Dreamcast only |
| `cin.c` | CIN cinematics (Quake 2) | Both |
| `roq.c` | RoQ cinematics (Dreamcast) | Dreamcast only |
| `palette.c` | Palette loading + gamma tables | Both |
| `models.c` | MD2 model loader | Both |
| `pvs.c` | PVS (Potentially Visible Set) data | Both |
| `particles.c` | Particle texture management | Both |
| `common.c` | Shared file I/O utilities | Both |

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

Both platforms use **OpenAL** for audio output. No native KOS audio backend exists.

| Sound File | Role |
|---|---|
| `client/sound/sound.c` | Engine-level sound API: `S_Init`, `S_StartSound`, `S_Update`, spatial audio (habla `AL_*` bajo `USE_OPENAL` en ambas variantes DC) |
| `snd_main.c` | Backend dispatcher: `Backend_Snd_*` / `Backend_Mus_*` wrappers |
| `snd_cvar.c` | Sound/music CVAR registration |
| `AL/al_shared.c` | Shared OpenAL logic (solo ALDC): buffer tracking, SFX upload (`AL_UploadSfx`), raw samples |
| `AL/al_pc.c` | PC OpenAL device init + `SND_*` implementation |
| `AL/al_dc.c` | Dreamcast ALDC: device init + `SND_*` + `AL_*` playback (fallback, `SND_BACKEND=aldc`) |
| `AL/al_common.h` | Shared OpenAL header (format helpers) |
| `aica/aica_dc.c` | Dreamcast AICA nativo: `SND_*` + `AL_*` sobre KOS `snd_sfx_*` (`SND_BACKEND=aica`; música/cine/longs reutilizan `kos_stream`/`sfx_stream`) |
| `music/music_main.c` | Music streaming: track list, OGG/ADPCM decode, `MUS_*` implementation |
| `music/music_null.c` | Music stubs (when `SND_BACKEND=off`) |
| `codecs/stb_vorbis.c` / `.h` | Ogg Vorbis decoder (stb_vorbis, bundled single-file library) |
| `codecs/adpcm_sfx.c` / `adpcm_music.c` | IMA ADPCM SFX/music decoders |
| `files/ogg.c` | OGG-to-WAV bulk decoder (`Music_LoadAsWav`) |
| `files/wav.c` | WAV file loader |
| `files/adpcm.c` | IMA ADPCM file loader |
| `snd_null.c` | No-op sound backend + engine API stubs (when `SND_BACKEND=off`) |

### Metrics Subsystem (Debug-only)

Debug-only performance instrumentation, linked when `MODE=debug` (`-DENABLE_METRICS=1`):

| File | Role |
|---|---|
| `metrics.c` | Core: timer/gauge registration, `Metrics_Begin/End`, `Metrics_StartFrame/EndFrame`, `Metrics_SetGauge` |
| `metrics_common.h` | Runtime API: gauges, dispatch, cvar init |
| `metrics_dispatcher.c` | Per-frame publisher: calls `MEM_PublishMetrics()` via weak stubs |
| `cvars_stub.c` | Always-linked: `cl_metrics_profiling`, `cl_metrics_mem`, `cl_metrics_threshold`, `cl_metrics_ram` |

Additional metrics modules:
- `src/backends/ram/metrics_ram.c` - RAM usage gauges per tag
- `src/backends/video/metrics_vram.c` - VRAM tracking

---

## Memory Architecture (Ramcast)

Makroncast **completely replaces** Yamagi's zone.c memory system with the **ramcast** library (external, linked via `-lramcast_pc`/`-lramcast_dc`).

### Key files

| File                          | Role                                                                                                                                                                                                                                                                 |
| -------------------------------| ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `src/common/header/memory.h`  | Memory abstraction layer. Blocks `zone.h` via `#define CO_ZONE_H`. Provides `Z_Malloc`/`Z_TagMalloc`/`Z_Free` as inline wrappers around `MEM_*`. Defines memory tags (`TAG_MODEL`, `TAG_TEXTURE`, etc.). Overrides `malloc/free/calloc/realloc` via linker `--wrap`. |
| `src/common/memory.c`         | Native module: Hunk wrappers, `Mem_Analyze_f()`, `Hunk_Begin_f/Alloc_f/End_f()`                                                                                                                                                                                      |
| `src/backends/hal_ram.h`      | Bridge API: island management, tagged alloc, SH-4 Store Queue ops, stats                                                                                                                                                                                             |
| `src/backends/ram/ram_main.c` | Shared island definitions + `MEM_InitIslands()` with platform-specific RAM distribution (16MB / 32MB / PC 512MB+). Compiled **without** the forced include to avoid header conflicts.                                                                                |
| `src/backends/ram/ramcast.c`  | `MEM_*` thin wrappers - delegate to ramcast library (identical on both platforms)                                                                                                                                                                                    |

### Memory Islands

Both platforms use the ramcast island system, initialized in `ram_main.c`:

- **SystemPool** - System/FS cache (e.g., 4MB PC, 256KB Dreamcast 16MB mode)
- **GlobalPersist** - Persistent globals, BSS relocation (e.g., 16MB PC, 2MB Dreamcast)
- **ManagedHeap** - General heap allocations (e.g., 64-128MB PC, 3MB Dreamcast)
- **HunkPool** - Map data (e.g., 128-256MB PC, 5MB Dreamcast)

### Memory Tags

Numeric tags for tracking allocations by subsystem (base at `RAM_TAG_USER_BASE = 1025`):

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
| `TAG_SERVER` / `TAG_GAME` / `TAG_LEVEL` | Server/game/level data |
| `TAG_RENDERER` / `TAG_RENDER_STATIC` / `TAG_SURFACE_CACHE` / `TAG_RENDER_TEMP` | Renderer allocations |

Legacy Yamagi tags `TAG_GAME` (765) and `TAG_LEVEL` (766) are intercepted in `Z_TagMalloc`/`Z_FreeTags` and mapped to `MK_TAG_GAME`/`MK_TAG_LEVEL`.

### SH-4 Optimized Operations

`hal_ram.h` exposes SH-4 Store Queue accelerated operations (no-op on PC):
- `MEM_ZeroSQ()` / `MEM_CopySQ()`
- `MEM_CopyVRAM()` - VRAM-to-RAM copy
- `MEM_Upload8to16()` - Palette-expanded texture upload (8-to-16-bit with RGB565 LUT)

---

## Palette Interface

The palette system (in `src/backends/video/files/palette.c` / `r_shared.h`) is the core of the Software renderer's color pipeline:

- `pal_base[256]` - original palette from the game assets.
- `pal_gammatable[256]` - gamma-corrected lookup.
- `pal_rgba[256]`, `pal_rgb565[256]`, `pal_argb1555[256]` - pre-computed color tables.
- `pal_current_rgba[256]` - active palette (gamma + overbright applied).
- `Palette_UpdateGamma()` - rebuilds tables when `vid_gamma` or overbright changes.

---

## Key Components & Files
- **`yquake2/`**: Upstream source (submodule, no longer compiled). Kept for reference headers, tooling, and game assets.
- **`src/`**: All Makroncast source code (client, server, game, common, backends).
- **`objs_common.mk`**: Shared source-to-object mapping.
- **`objs_pc.mk`**: PC-specific object lists.
- **`objs_dreamcast.mk`**: Dreamcast-specific object lists.
- **`config.mk`**: Build configuration (Platform, Features, RAM, Arch).
- **`config.py.example`**: Python defaults for tooling (paths, texture formats, container, sound, video).
- **`config.local.py`**: Local overrides (gitignored).
- **`mkdc`**: Thin bash wrapper (~5 lines) that calls the Python toolchain.
- **`stuff/tools/python/`**: Python toolchain (CLI dispatcher, build, run, cook, sync, CDI, libs). Per-platform homes: `stuff/dreamcast/` (manifests, emu, DC converters), `stuff/pc/` (pc-exclude, DDS converter) — future `ps2/`, `gamecube/` follow the dreamcast shape.

## Build Instructions
- `./mkdc pc` or `./mkdc pc --arch 32` - PC build
- `./mkdc dc` - Dreamcast build
- `./mkdc build` - Full Dreamcast build (binaries + assets + CDI)
- `make pc` or `make pc.gl` - Direct Makefile targets
- `./mkdc cook --png --pvr` - Full texture cook pipeline (WAL→PNG→PVR)
- `./mkdc sync --wal --bsp --md2` - Sync original assets to mirror

The build uses `WRAP_LDFLAGS` (`--wrap=malloc --wrap=free --wrap=calloc --wrap=realloc`) to route heap allocations through ramcast.

## Environment Constants
- **OS**: Linux (Development) / KallistiOS (Target)
- **Compiler**: gcc (PC) / sh-elf-gcc (Dreamcast via KOS)
- **External Libraries**: ramcast, SDL2, zlib, OpenGL, OpenAL, sh4zam, dreamroq

## Code Style
- No anonymous (bare `{}`) blocks to scope locals mid-function or inside
  `case` labels: declare all locals at the top of the function, next to the
  existing declarations. Consistent with the codebase and safe for the
  SH-4 toolchain.

---

## Debugging Methodology (distilled Oct-2026 render-fix session)

Apply this workflow to any "works on PC, broken on DC" or renderer bug:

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
- Prefer serial logs over in-game console (it scrolls). Serial needs a
  `*_debug` binary + `WITH_SERIAL=yes` in `config.mk`; `Com_Printf`
  auto-echoes to serial via `Sys_ConsoleOutput`, so never add a second
  `Sys_DebugPrintf` for the same line (double output).
- No DC toolchain in the dev container: verify with `gcc -fsyntax-only`
  on PC-compilable TUs, review DC-only diffs by hand, and let the user
  run `./mkdc dc` + `cdi --update-bin`.
- `Sys_InitCPU()` is DEAD CODE (defined, never called). Init lives in
  `Qcommon_Init → Sys_Init → OS_Init`; register console commands there.

### 3. SH-4 pitfalls checklist (all bitten before)
- **FPSCR.PR=1 + FTRV/FIPR**: sh4zam inline asm requires PR=0 but the
  compiler doesn't know it. Any `double` (constants like `40.0`, `M_PI`,
  `cos/sin/tan`, `GLdouble` math) in a function that also runs FTRV/FIPR
  — directly or via macros like `DotProduct` — lets the scheduler place
  the FPU op inside the PR=1 window. Flycast warns
  `FTRV with FPSCR.PR=1`; real HW hangs the TA. Fix: float-only
  (`40.0f`, `(float)M_PI`, `cosf/sinf/tanf/sqrtf/fabsf`) in render paths.
  `PVR_BeginFrame` re-asserts PR=0 and counts violations on serial.
- **TA strip discipline**: every submitted strip must end with EOL. Never
  `return`/`break`/`goto` out of a vertex loop after committing non-EOL
  verts — it desyncs the TA stream and corrupts LATER primitives
  (classic: wall↔sky texture swaps changing with camera). Route all
  near-plane cases through `PVR_ClipAndSubmitTriangle` (drop / fast-path /
  clip, always terminated). Audit any new emitter for this.
- **Recompute beats caching past the operand cache**: the D-cache is ~16 KB.
  A per-draw clip cache (extra 32 KB streaming pass + indexed gathers)
  measured net-zero vs transform-on-the-fly: the evictions cost more than
  the saved FTRVs. Cache only working sets that fit; stream the rest.
- **Column-major bank slips**: sh4zam matrices use `elem2D[c][r]`.
  When filling by hand, verify EACH element against the spec comment
  (the `im_c` in `CPU_RotatePointAroundVector` stored `m` instead of
  `m^T`, skewing all frustum planes — caught by term-by-term comparison
  with the `cpu_pc.c` reference, not by testing).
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
- **Duplicate symbols**: `-Wl,--allow-multiple-definition` lets a stub
  (e.g. `R_SetSky` in `pvr_main.c`) shadow real code by link order.
  One definition per symbol; check `objs_*.mk` order when in doubt.
- **Silent serial**: KOS stdout (fd 1) routes through dbgio; the
  `dbgio_dev_select("null")` fallback (no dcload) mutes the Flycast
  terminal too. `WITH_SERIAL=yes` forces `scif` outside dcload-ip.
  Default `no` stays safe for DreamShell/SD (SCIF/SPI conflict).
- **Cull-vs-project**: if `r_cull 0` fixes disappearing surfaces, the
  frustum planes (built via `CPU_*` SH-4 paths) disagree with the
  projection — compare against the `cpu_pc.c` reference implementation
  term by term.
- **Vector macros assume float[3]**: `arch_sh4.h` redefines `DotProduct`,
  `VectorCopy/Subtract/Add/Clear/Negate` as 12-byte `shz_vec3_t` struct
  ops. The generic PC macros are element-wise and type-agnostic, so passing
  `short[3]` (`pmove.origin/velocity`, `cmd->angles`, `predicted_origins`)
  or `int[3]` works on PC and silently over-reads/overwrites 6 bytes on DC.
  Fingerprint: sane values on PC vs garbage-scale values on DC from the
  same code (e.g. `prediction miss: -16714367`, impossible as a sum of
  shorts). Fix: explicit element-wise ops at those callsites (precedents:
  the NOTE comments in `CL_BaseMove` (`cl_input.c:475`) and `PM_SnapPosition`
  (`pmove.c:1175`)). Gate (mandatory, not optional): `./mkdc lint` fails on
  any short/int operand to those six macros — run it before concluding any
  DC-vs-PC behavioral bug is not type-related, and after touching
  physics/prediction/message code.
  Sibling of the same family: `long` is 32-bit on SH-4 (ILP32) vs 64-bit
  on PC (LP64) — never use it for 64-bit quantities or pointer tagging.
- **Dev-menu testing**: the user can't type in the emulator; expose test
  hooks as menu entries and switch at runtime with `menu_load mkdc_dev.menu`
  (back with `menu_load mkdc.menu`) — no rebuild, no repackaging needed.
  Menus are versioned in `stuff/q2stuff/configs/` (`mkdc.menu` prod,
  `mkdc_dev.menu` dev; `sync --cfg` installs both). `cdi --update-bin`
  refreshes `*.bin` + boot menus/cfgs from sources, so menu edits ship
  without `--force` (the old stale-menu footgun is gone; pre-B3 minimal
  trees still need `cdi --minimal --force` once).
