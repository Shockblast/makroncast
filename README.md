# Makroncast

**Makroncast** is a heavily Dreamcast-tuned fork of **Yamagi Quake II**
targeted at the **Sega Dreamcast**. It is not a straight source port:
rendering, memory management, audio, asset formats, saves, networking,
diagnostics and tooling were reworked around the console's **SH-4 CPU**,
**PowerVR2 GPU** and **16 MB of RAM**, while keeping a PC build for
development.

All engine code lives in `src/`. The `yquake2/` submodule is kept only as a
reference (headers, upstream sources and game assets) and is never compiled.

## Features

- **Native PowerVR renderer (default)**: purpose-built TA submission with
  strip discipline, near-plane clipping, vertex-buffer pressure handling,
  multiple per-`r_dynamic` world dlight paths, palette RAM banks/custom
  palettes, twiddled texture uploads, PVR textures with VQ/raw formats,
  Q3-style additive dlights, light flares with staggered LOS traces, blob
  shadows, sky/warp effects and UI atlas rendering.
- **GLdc fallback + PC OpenGL build**: the GL renderer remains available for
  Dreamcast (`--rend gldc`) and as a desktop development build (`./mkdc pc`).
- **SH-4 performance work**: SH4ZAM vector/math paths, Store Queue accelerated
  memory zero/copy/VRAM uploads, SH-4-aware fast paths (FPU PR=0 discipline,
  SH-4 safe clipping/math), cache-conscious streaming and culling, and
  minimal-overhead render paths tuned against hardware metrics.
- **Memory architecture for 16 MB (and 32 MB upgrades)**: Yamagi's zone
  allocator is replaced by the **ramcast** allocator with fixed islands
  (`StaticPool`, `ManagedHeap`, `HunkPool`), tagged allocations and SH-4
  store-queue operations. RAM is detected at boot and island sizes scale
  automatically for both 16 MB consoles and 32 MB RAM-upgraded units. Map,
  model and audio residency are streamed/resident by budget, BSS and
  game-thread stack were trimmed (32 KB game stack with overflow detector),
  and debug builds expose memory/VRAM/heap metrics.
- **Cooked assets tailored for Dreamcast**:
  - maps as streamed `MCB1` `.mcbsp` (per-section seeking, no whole-file
    buffer; raw `.bsp` only for bench/dev maps);
  - animated models as MD2 by default, with optional resident `MCMD` `.mcmd2`
    containers (`--mcmd2`, roughly 65% of MD2 *residency* — see the trade-off
    warning below);
  - textures as PVR (VQ/raw, `MKOO` original-dims chunk, palette handling);
    duplicate textures are deduplicated into `textures/cmon/`; UI atlas,
    glow masks/lists and flare data are pre-baked;
  - audio as IMA ADPCM (4-bit AICA format), video as RoQ, and assets packed
    for the Dreamcast's PAK-only runtime (no PK3/ZIP overhead).
- **Audio**: native **AICA** backend (default on DC) using KOS `snd_sfx_*` and
  hardware ADPCM decoding; gapless music/cinematic streaming through
  `snd_stream` with a dedicated 16 KB I/O thread; a long-SFX stream pool for
  sounds beyond the 65534-sample AICA limit; ALDC OpenAL fallback or silent
  `off`. PC uses desktop OpenAL.
- **VMU integration**: compact per-map checkpoints (`MKQ2U` / `MKVL` container,
  ~10 KB per save, one VMU block) instead of multi-MB `.sav` dumps, written
  asynchronously so the game stays responsive; animated VMS save icon; VMU LCD
  display support (id logo, scrolling Quake II logo and default idle
  animation). Classic saves remain opt-in via `--with-q2save`.
- **Dreamcast platform integration**: native Maple pad/keyboard/mouse input
  (SDL2 fallback), lazy network initialization (BBA / LAN / W5500 / PPP modem /
  SCIF, no boot-time DHCP stall), direct-boot CDI packaging, debugging over
  SD/serial, debug-only reports/metrics/overlays, in-game dev menu and SH-4
  lint.
- **Dev tooling and PC support**: `./mkdc` pipeline (`unpack` → `cook` →
  `sync` → `cdi` → `runpc`/`rundc`), incremental asset views, minimal
  quick-test tree, in-game flare editor (PC), experiment labs
  (`mcmd2lab`, `mcbsplab`, `vmulab`, `bsplab`, `pvrlab`, `sdlab`) and a
  debugger-friendly PC build.

> **Warning — MCMD2 trade-off:** `.mcmd2` containers reduce model memory
> residency to roughly 65% of MD2, but frames are decompressed on demand and
> add CPU cost during animation. MD2 remains the default; use `--mcmd2` when
> RAM is the constraint, accepting the CPU trade-off.

## Requirements

- **Linux host** with Python 3, [Pillow](https://python-pillow.org/)
  (`pip install -r stuff/tools/requirements.txt`) and `podman`.
- A running build container named `KOSAIO` (override with `MKDC_CONTAINER` or
  `config.local.py`) containing the KallistiOS toolchain and `sh-elf-gcc`.
  `./mkdc dc`, `./mkdc pc`, `./mkdc cdi` and `./mkdc shell` run inside it.
- **Quake II game data**: the game is not distributed with Makroncast. Put an
  original Quake II installation under `gamedata/baseq2/` with this layout:

  ```text
  gamedata/
  └── baseq2/
      ├── pak0.pak
      ├── pak1.pak
      ├── pak2.pak
      ├── ...            # loose baseq2 files (configs, maps.lst, etc.)
      └── music/         # OPTIONAL: Ogg Vorbis (.ogg) soundtrack
          ├── track02.ogg
          └── ...
  ```

  The optional `music/` folder can contain Ogg Vorbis tracks from the original
  Quake II CD or from the **Quake II re-release on Steam**. `cook --adpcm`
  converts SFX and music to `.adpcm` for the Dreamcast runtime (`cook --adpcm
  --ogg` converts only the soundtrack); the game works without music if the
  folder is absent.

- **Helper tools**: provisioned locally under ignored directories or on
  `PATH`. Their default paths live in `config.py.example`; override them in
  `config.local.py` or with `MKDC_*` environment variables. Run
  `./mkdc doctor` to check what is present.

  | Tool | Used for | Obtain / default location |
  |---|---|---|
  | **ffmpeg** | Required for cinematics (`CIN → RoQ`) and audio cooking (WAV/OGG → PCM WAV for `wav2adpcm`, optional EBU R128 normalization). **Not** used for PNG conversion. | Standard [FFmpeg](https://ffmpeg.org/) build with `idcin` decoding and `roq`/`roqvideo` encoding — official/static GPL builds include them (the repo's tested binary is FFmpeg 7.0.2-static); a distro FFmpeg 8.x was also verified. No Quake-specific build is required, though older/minimal builds without `idcin`/`roq` need a different one. Default `stuff/tools/bin/ffmpeg` (`FFMPEG_PATH`). Not needed for PC-only DXT texture cooking or pure compilation. |
  | **Compressonator CLI** | PC DDS/DXT1/DXT5 texture compression (`cook --dxt` / `cook --pc`). Not a replacement for `ffmpeg`; not used for PVR or PNG decoding. | [AMD GPUOpen Compressonator](https://github.com/GPUOpen-Tools/compressonator) CLI; default `stuff/pc/tools/compressonatorcli/compressonatorcli-bin` (`CMPCLI_PATH`). Only needed for PC DDS textures. |
  | **pvrtex** | PNG → Dreamcast `.pvr`/`.dt` texture encoding (`cook --pvr`). | KallistiOS utility (`utils/pvrtex`); `pvrtex` on `PATH`/in the container or `MKDC_PVRTEX` override. Falls back to raw stride output if unavailable. |
  | **wav2adpcm** | PCM WAV → AICA 4-bit ADPCM (`cook --adpcm`). | KallistiOS utility (`utils/wav2adpcm`); default `stuff/dreamcast/tools/wav2adpcm` (`WAV2ADPCM_PATH`). |
  | **mkdcdisc** | Dreamcast CDI packaging (`./mkdc cdi`). | [simulant/mkdcdisc](https://gitlab.com/simulant/mkdcdisc); detected on `PATH` or in `stuff/dreamcast/tools/mkdcdisc`. |
  | **Emulators** (optional) | `./mkdc rundc` launch/debug: Flycast (default; CDI), Nitrocast, nulldc3, Deecy; `dc-tool-ser` for Deecy dcload. | Configure paths in `config.local.py` (see `config.py.example`). Not needed to compile or package a CDI. |

- `gldc` and `aldc` builds additionally need their GLdc/ALDC headers and
  libraries available to the container; the default `pvr` + `aica` path only
  needs the standard KOS toolchain.

  > **Warning — GLdc/ALDC RAM overhead:** `gldc` and `aldc` are optional
  > compatibility/fallback paths and consume more RAM than the default
  > `pvr` + `aica` build, leaving less memory available for game/map data.
  > Prefer `pvr` + `aica` (especially on 16 MB consoles).

- PC builds also need the desktop SDL2/OpenAL/zlib/libcurl development
  libraries available in the build environment.

## Quick Start

### First full Dreamcast build

```sh
# 1. Put Quake II baseq2 data (and optional music/) in gamedata/baseq2/,
#    then verify the setup:
./mkdc doctor

# 2. Extract PAKs + curated q2stuff into gamedata/assets/ (staging):
./mkdc unpack

# 3. Cook the DC assets (textures/PVR, UI atlas, ADPCM audio, RoQ, MCBSP,
#    flares, glow data and fanstrip):
./mkdc cook --dc

# 4. Compile, populate the run mirror and package the CDI:
./mkdc dc --release
./mkdc sync
./mkdc cdi --release
#    -> release/makroncast_dc_pvr_aica_release.cdi
```

### Optional MCMD2 containers

MCMD2 is opt-in and MD2 remains the default:

```sh
./mkdc cook --mcmd2
./mkdc dc --release --mcmd2
./mkdc sync --mcmd2
./mkdc cdi --release --mcmd2
```

### Quick iteration

```sh
# Rebuild only the DC binary, then run the minimal quick-test tree.
./mkdc dc
./mkdc rundc --minimal

# Explicit CDI launch (Flycast is also the default):
./mkdc rundc --emulator flycast
```

`rundc` defaults to **Flycast** (CDI); use `--emulator nitrocast`, `nulldc3` or
`deecy` as needed. `--minimal` uses the persistent `gamedata/minimal/` tree.

> **Emulator debug note:** debug builds/debugging in emulators is not fully
> reliable; prefer real hardware, dcload/Deecy or the PC build for serious
> debugging sessions.

### PC build

```sh
./mkdc pc              # 64-bit debug GL build
./mkdc sync pc         # populate the PC asset view (DDS etc.)
./mkdc runpc           # run it on the host
```

Use `--release`, `--arch 32`, `--editor` (in-game flare editor) or `--mcmd2`
with `./mkdc pc` as needed.

### Incremental recipes

```sh
# Re-cook audio and re-sync only audio.
./mkdc cook --adpcm && ./mkdc sync --only audio

# Re-bake one map and sync maps/models.
./mkdc cook --mcbsp --force --name base1 && ./mkdc sync --only maps,models

# Clean stale files from the DC mirror; also remove PC-only formats.
./mkdc sync --prune
./mkdc sync --prune-other

# Inspect what is built / check the environment.
./mkdc status
./mkdc doctor
```

## Build Variants

| Platform | Renderer | Sound | Command | Binary name |
|---|---|---|---|---|
| DC | `pvr` (default) | `aica` (default) | `./mkdc dc [--release]` | `makroncast_dc_pvr_aica_<mode>.{elf,bin}` |
| DC | `gldc` | `aica` | `./mkdc dc --rend gldc` | `makroncast_dc_gldc_aica_<mode>.{elf,bin}` |
| DC | `pvr` / `gldc` | `aldc` | `./mkdc dc --snd aldc` | `makroncast_dc_<rend>_<mode>.{elf,bin}` |
| DC | `pvr` / `gldc` | `off` | `./mkdc dc --snd off` | `makroncast_dc_<rend>_off_<mode>.{elf,bin}` |
| PC | `gl` | desktop OpenAL | `./mkdc pc [--arch 32\|64]` | `makroncast_pc{32,64}_gl_<mode>` |

Other opt-ins:

- `--mcmd2`: compile MCMD2 support and package `.mcmd2` assets.
- `--with-q2save`: include classic `.sav` save/load support.
- `--rend`/`--snd` are accepted by `dc` and `cdi`; `pc` is GL-only.

## `./mkdc` Commands

| Group | Commands | Purpose |
|---|---|---|
| Build | `dc`, `pc`, `clean` | Compile engine variants and clean artifacts |
| Assets | `unpack`, `cook`, `dedup`, `sync`, `cdi`, `strip` | Staging, conversion, mirror sync and CDI packaging |
| Check | `lint`, `lint-menu`, `doctor`, `status` | SH-4/menu lint and environment/mirror diagnostics |
| Run | `runpc`, `rundc`, `shell` | Launch the PC game/emulators or open the build container |

Per-command flags and examples: `./mkdc <command> --help`. A typical pipeline is:

```
gamedata/baseq2/ --unpack--> gamedata/assets/ --cook--> cooked staging
    --sync--> gamedata/quake2/ (run mirror)     --cdi--> release/*.cdi
```

- `gamedata/assets/` is the **staging** directory (cook inputs and outputs).
- `gamedata/quake2/` is the **single run mirror** shared by DC and PC views;
  debug and release binaries coexist with `_debug`/`_release` suffixes.
- `gamedata/minimal/` is the persistent minimal quick-test tree.
- `release/` holds the generated CDI images; `build/` holds objects/binaries.

## Configuration

- **Makefile build options**: copy `config.mk.example` to `config.mk` (local,
  gitignored) and edit platform, `SND_BACKEND`, `USE_ROQ`, `USE_CURL`, RAM,
  serial, ramcast or MCMD2 options. If `config.mk` is absent, the Makefile
  falls back to `config.mk.example`.
- **Python toolchain options**: defaults live in `config.py.example`; override
  locally in `config.local.py` (gitignored), or via `MKDC_*` environment
  variables (for example `MKDC_CONTAINER`, `MKDC_PROJECT_DIR`). This covers
  container setup, tool/emulator paths, texture/sound/video conversion
  defaults and CDI metadata.
- `config.mk` and `config.local.py` are intentionally not tracked.

## Layout

- `src/` — engine: `client/`, `server/`, `game/`, `common/`, `backends/`
  (HAL: cpu, filesystem, input, net, os, ram, sound, system, video), `editor/`
  (PC-only flare editor).
- `stuff/tools/python/` — the `./mkdc` toolchain (build, run, cook, sync, cdi,
  lint, doctor, status).
- `stuff/experiments/` — standalone reference labs: `mcmd2lab/`, `mcbsplab/`,
  `vmulab/`, `bsplab/`, `pvrlab/`, `sdlab/`.
- `stuff/q2stuff/` — curated assets: menus/cfgs, flare JSONs, blob-shadow
  model, crosshair, glow inputs, spinner2, quake_sound, VMU icons.
- `stuff/dreamcast/` + `stuff/pc/` — per-platform manifests and ignored local
  tool/emulator provisioning.
- `yquake2/` — upstream submodule used only as reference.

See `AGENTS.md` for the architecture reference and implementation details.

## Credits & Acknowledgments

Makroncast stands on the shoulders of giants:

- **id Software**: creators of Quake II.
- **Yamagi Quake II**: [Website](https://www.yamagi.org/quake2/) | [GitHub](https://github.com/yquake2/yquake2)
- **KallistiOS**: the Dreamcast SDK. [Website](https://gamedev.allusion.net/softprj/kos/) | [GitHub](https://github.com/KallistiOS/KallistiOS)
- **SH4ZAM**: SH-4 math and vector library created by **Falco Girgis** and contributors, powering the Dreamcast math paths. [Website](https://sh4zam.com) | [GitHub](https://github.com/gyrovorbis/sh4zam)
- **Flycast**: Dreamcast emulator used for testing and debugging. [GitHub](https://github.com/flyinghead/flycast)

### AI assistance

Development was supported by the following AI models and tools:

- **DeepSeek V4.1 Flash** (OpenCode)
- **Muse Spark 1.3** (OpenCode)
- **Muse Ember 1.1** (OpenCode)
- **Claude** (Web and Antigravity)
- **Gemini** (Web and Antigravity)
- **GitHub Copilot** (Web, from VS Code)

## About Yamagi Quake II

Yamagi Quake II is an enhanced client for id Software's Quake II focused on
offline and co-op gameplay, with broad bug fixes, high-framerate support and a
64-bit clean codebase. Makroncast adapts that foundation for the Dreamcast.

Additional Dreamcast libraries, reference ports and tools are credited in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## License

Makroncast engine and game code is released under the **GPL version 2**, same
as Yamagi Quake II. See [LICENSE](LICENSE) for the full license text.

Third-party components, external libraries, reference ports/tools and their
licenses are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), with
applicable license texts in [LICENSES/](LICENSES/).
