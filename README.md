# Makroncast

<p align="center">
  <img src="logo.png" alt="Makroncast logo" width="400">
</p>

**Makroncast** is a heavily Dreamcast-tuned fork of **Yamagi Quake II**
targeted at the **Sega Dreamcast**. Rendering, memory management, audio, asset
formats, saves, networking, diagnostics and tooling were reworked around the
console's **SH-4 CPU**, **PowerVR2 GPU** and **16 MB of RAM**, while keeping a
PC build for development.

All engine code lives in `src/`. Upstream Yamagi Quake II is not vendored in
this repository; the codebase is self-contained and nothing external is compiled.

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
  - animated models as MD2 by default, with optional compressed `MCMD2`
    `.mcmd2` containers (`--mcmd2`) that store animation frames compactly and
    decode them on demand, cutting model *residency* to roughly 65% of MD2 at
    a significant CPU cost (see the trade-off warning below);
  - textures as PVR (VQ/raw, `MKOO` original-dims chunk, palette handling);
    duplicate textures are deduplicated into `textures/cmon/`; UI atlas,
    glow masks/lists and flare data are pre-baked;
  - audio as IMA ADPCM (4-bit AICA format), video as RoQ, and assets packed
    for the Dreamcast's PAK-only runtime (no PK3/ZIP overhead).
- **Audio**: native **AICA** backend (default on DC) using KOS `snd_sfx_*` and
  hardware ADPCM decoding; gapless music/cinematic streaming through
  `snd_stream` (music I/O runs on the game thread by default for SD/SCIF
  safety, with an optional 16 KB I/O thread via `s_music_iothread 1`); shuffle
  modes pre-open/prefetch the next track incrementally and switch at EOF
  without stopping the AICA; a long-SFX stream pool for sounds beyond the
  65534-sample AICA limit; ALDC OpenAL fallback or silent `off`. PC uses
  desktop OpenAL.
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

> **Warning — MCMD2 trade-off:** MCMD2 (`.mcmd2`) is a compressed model
> container: animation frames are stored compactly and decoded on demand into
> a small per-model slot pool instead of keeping full MD2 frames in RAM. It
> reduces model memory residency to roughly 65% of MD2, but the SH-4 CPU cost
> of decoding frames during animation outweighs that saving in normal play.
> **The RAM saving is not worth the CPU cost**: MD2 remains the default and is
> recommended; treat `--mcmd2` as experimental or for builds genuinely blocked
> by RAM.

## Screenshots

Running on real Dreamcast hardware connected to a CRT TV (native PowerVR
renderer, AICA audio and VMU LCD output):

<p align="center">
  <img src="screenshots/hardware-controllers-vmu.webp" alt="Dreamcast controllers with VMU LCD icons" width="45%">
  <img src="screenshots/hardware-tv-gameplay-controller.webp" alt="Quake II gameplay on a CRT TV with a Dreamcast controller" width="45%">
</p>
<p align="center">
  <img src="screenshots/vmu-id-logo.webp" alt="Dreamcast VMU LCD showing the id logo" width="20%">
  <img src="screenshots/vmu-idle-q2-logo.webp" alt="Dreamcast VMU LCD idle animation" width="20%">
</p>
<p align="center">
  <img src="screenshots/hardware-tv-gameplay-1.webp" alt="Quake II gameplay on a CRT TV" width="45%">
  <img src="screenshots/hardware-tv-gameplay-2.webp" alt="Quake II gameplay on a CRT TV" width="45%">
</p>
<p align="center">
  <img src="screenshots/hardware-tv-flares.webp" alt="Quake II light flares on a CRT TV" width="60%">
</p>

## Requirements

- **Python 3** — required to run `./mkdc` (the wrapper invokes
  `stuff/tools/python/makroncast.py`). Install the Python dependencies,
  including [Pillow](https://python-pillow.org/), with
  `pip install -r stuff/tools/requirements.txt`.
- **Linux host** with `podman` installed.
- A running build container named `KOSAIO` (override with `MKDC_CONTAINER` or
  `config.local.py`) created by [KOSAIO](https://github.com/Shockblast/kosaio)
  (**KallistiOS All-In-One**), a container-based toolchain/SDK manager for
  Dreamcast development. The container provides the KallistiOS toolchain
  (`sh-elf-gcc`), KOS, kos-ports libraries and Dreamcast utilities;
  `./mkdc dc`, `./mkdc pc`, `./mkdc cdi` and `./mkdc shell` run inside it via
  Podman. Known-good container revisions are recorded in `AGENTS.md`
  under *Known-good DC toolchain snapshot* (KOS `2c95990...`, sh4zam
  `a177557...`, ramcast `a4bb038...`).
- **Quake II game data**: the game is not distributed with Makroncast. Copy the
  **entire `baseq2/` directory** from an original Quake II installation into
  `gamedata/` (so it ends up as `gamedata/baseq2/`); the full tree is required,
  not just `pak0.pak`. Expected layout:

  ```text
  gamedata/
  └── baseq2/
      ├── pak0.pak
      ├── pak1.pak
      ├── pak2.pak
      ├── ...            # loose baseq2 files (configs, maps.lst, etc.)
      └── music/         # OPTIONAL: Ogg Vorbis (.ogg) soundtrack
          ├── track02.ogg
          ├── ...
          └── track21.ogg
  ```

  **Important:** `pak0.pak` (and the base-game `.pak` files) must come from the
  **original Quake II release**. The optional `music/` folder can contain Ogg
  Vorbis tracks from the original Quake II CD or from the **Quake II
  re-release on Steam**; the re-release is only a source for that optional
  soundtrack, not for the base `.pak` data. `cook --adpcm` converts SFX and
  music to `.adpcm` for the Dreamcast runtime (`cook --adpcm --ogg` converts
  only the soundtrack); the game works without music if the folder is absent.

  **Soundtrack (optional):** the original campaign uses **`track02.ogg`
  through `track21.ogg`** (20 tracks, mapped by the base-game maps). The
  re-release's `music/` folder also bundles Quake II 64 tracks
  (`track64`..`track79`) and the remaster-only `d_ddtblu`; those are **not**
  used by the base campaign, so `SND_MUSIC_SKIP` in `config.py.example` skips
  them by default during cook/sync/CDI (avoiding ~120 MB of ADPCM on disc and
  keeping them out of random/shuffle). You can copy just
  `track02`..`track21`, replace them with your own `trackNN.ogg` tracks
  (`.adpcm` also works), or add extra tracks (`track22.ogg`, ...) for the
  shuffle playlist. To include the N64 tracks or a custom file matching a skip
  pattern, edit/clear `SND_MUSIC_SKIP` in `config.local.py` (the
  cooked/playable format is `.adpcm`; `.ogg` is the source).

- **Helper tools**: provisioned locally under ignored directories or on
  `PATH`. Their default paths live in `config.py.example`; override them in
  `config.local.py` or with `MKDC_*` environment variables. Run
  `./mkdc doctor` to check what is present.

  | Tool | Used for | Obtain / default location |
  |---|---|---|
  | **ffmpeg** | Required for cinematics (`CIN → RoQ`) and audio cooking (WAV/OGG → PCM WAV for `wav2adpcm`, optional EBU R128 normalization). **Not** used for PNG conversion. | Standard [FFmpeg](https://ffmpeg.org/) build with `idcin` decoding and `roq`/`roqvideo` encoding — official/static GPL builds include them (the repo's tested binary is FFmpeg 7.0.2-static); a distro FFmpeg 8.x was also verified. No Quake-specific build is required, though older/minimal builds without `idcin`/`roq` need a different one. Auto-detected from `PATH`, falling back to `stuff/tools/bin/ffmpeg` (`FFMPEG_PATH`; override in `config.local.py` or `MKDC_FFMPEG_PATH`). Not needed for PC-only DXT texture cooking or pure compilation. |
  | **Compressonator CLI** (optional) | PC DDS/DXT1/DXT5 texture compression (`cook --dxt` / `cook --pc`). **Not** required for Dreamcast builds; the PC engine can also run with native WAL/PCX textures without DDS cooking. Not a replacement for `ffmpeg`; not used for PVR or PNG decoding. | [AMD GPUOpen Compressonator](https://github.com/GPUOpen-Tools/compressonator) CLI; default `stuff/pc/tools/compressonatorcli/compressonatorcli-bin` (`CMPCLI_PATH`). Only needed when you explicitly want PC DDS/DXT textures. |
  | **pvrtex** | PNG → Dreamcast `.pvr`/`.dt` texture encoding (`cook --pvr`). | KallistiOS utility (`utils/pvrtex`): prefers the `KOSAIO` container binary, falling back to `stuff/dreamcast/tools/pvrtex`, `PATH`, or `MKDC_PVRTEX` override. Falls back to raw stride output if unavailable. |
  | **wav2adpcm** | PCM WAV → AICA 4-bit ADPCM (`cook --adpcm`). | KallistiOS utility (`utils/wav2adpcm`): prefers the `KOSAIO` container binary, falling back to `stuff/dreamcast/tools/wav2adpcm` (`WAV2ADPCM_PATH`) or `PATH`. |
  | **mkdcdisc** | Dreamcast CDI packaging (`./mkdc cdi`). | [simulant/mkdcdisc](https://gitlab.com/simulant/mkdcdisc): uses the `KOSAIO` container binary when it supports the required modern CLI flags, otherwise skips it and uses `stuff/dreamcast/tools/mkdcdisc`, `stuff/tools/bin/mkdcdisc` or `PATH`. |
  | **Emulators** (optional) | `./mkdc rundc` launch/debug: Flycast (default; CDI), Nitrocast, nulldc3, Deecy; `dc-tool-ser` for Deecy dcload. | Configure paths in `config.local.py` (see `config.py.example`). Not needed to compile or package a CDI. |

- `gldc` and `aldc` builds additionally need their GLdc/ALDC headers and
  libraries available to the container; the default `pvr` + `aica` path only
  needs the standard KOS toolchain.

  > **Warning — GLdc/ALDC RAM overhead:** `gldc` and `aldc` are optional
  > compatibility/fallback paths and consume more RAM than the default
  > `pvr` + `aica` build, leaving less memory available for game/map data.
  > Prefer `pvr` + `aica` (especially on 16 MB consoles).

- **PC builds**: the desktop SDL2, OpenAL, zlib, libcurl and OpenGL
  development libraries (64-bit and 32-bit multilib) must be installed and
  compiled **inside the KOSAIO container**, not on the host. The KOSAIO image
  normally provisions them, so `./mkdc pc` and `./mkdc pc --arch 32` work out
  of the box; `ramcast`'s Linux PC libraries are built there too by
  `kosaio install ramcast`. If something is missing, inspect the available
  tools/libraries with `kosaio list`, then install/refresh them inside KOSAIO
  (see the setup commands above). Building PC outside KOSAIO requires those
  development packages in that environment.

> **Not included in this project:** no KOS binaries, precompiled libraries,
> emulators, or console BIOS/firmware are distributed in this repository.
> The KOS toolchain and prebuilt libraries (for example inside `KOSAIO`) and
> any emulator/BIOS files must be provisioned separately by the user.

### Setting up the KOSAIO build environment

If you do not already have a `KOSAIO` container, provision it once:

1. Install **Podman** (or Docker) on Linux.
2. Clone and set up [KOSAIO](https://github.com/Shockblast/kosaio) following
   the instructions in its README. From the **KOSAIO checkout** (not this
   repository): copy `kosaio.cfg.template` to `kosaio.cfg`, set
   `PROJECTS_HOST_DIR` to the directory containing this repository and
   `CONTAINER_NAME="KOSAIO"` (or override the name with `MKDC_CONTAINER` /
   `config.local.py`), run `./kosaio-setup.sh` to build the image and create
   the container, then `./kosaio-shell` to enter it. The `kosaio` host wrapper
   is also installed on `PATH` by the setup script.
3. Inside the KOSAIO container, install the toolchain and libraries used by
   Makroncast:

   ```sh
   kosaio clone kos
   # optional: kosaio config kos to pick the KOS branch/config
   kosaio build kos-chain      # SH-4 toolchain (slow)
   kosaio build kos            # KallistiOS libraries
   kosaio clone kos-ports
   kosaio install sh4zam
   kosaio install libzip
   kosaio install libdreamroq
   kosaio install ramcast
   ```

   `kosaio build kos-chain` and `kosaio build kos` are the long steps (they
   build GCC and KOS). `libdreamroq` is needed for Dreamcast RoQ playback; the
   other libraries are the ones linked by the engine. KOSAIO installs
   dependencies and builds everything inside the container; use `kosaio list`
   to see available tools/libraries and their status (`kosaio info <id>` for
   details). To
   install or refresh the container's system development packages — including
   the desktop SDL2/OpenAL/zlib/libcurl/GL libraries used by PC builds — run:

   ```sh
   kosaio list
   kosaio install-deps system
   ```

   KOSAIO also offers source-built SDL2 packages (`kosaio install sdl2` and
   `kosaio install sdl2-32`), but Makroncast's default Makefile links the
   system SDL2 via `$(KOSAIO_MK)/sdl2-std*.mk`.
4. Back on the host, verify the environment with `./mkdc doctor`.

## Quick Start

### First full Dreamcast build

```sh
# 1. Copy the entire original Quake II baseq2/ directory to gamedata/baseq2/
#    (including optional music/), then verify the setup:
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

### Running on Dreamcast: CDI or directly from SD

The run mirror `gamedata/quake2/` is self-contained. Besides packaging a
CDI, the game can be loaded directly from an SD card without a CDI: copy the
`gamedata/quake2/` folder to the SD root, leaving:

```text
/sd/quake2/
├── makroncast_dc_pvr_aica_release.bin   # or the variant you want
└── baseq2/
    └── ...
```

Then launch the desired `.bin` from DreamShell's **File Manager**. The engine
auto-detects `/sd/quake2` (it probes `/pc` → `/sd/quake2` → `/sd` → `/cd`) and
uses it as `basedir`. To load a CDI from SD with DreamShell, use **ISO Loader**
and enable the **Homebrew** and **IP.BIN Cut** options.

> **Known limitation — music streaming from SD:** when the game runs from an
> SD card over the serial-port SD adapter, continuous music playback can still
> underrun/stutter due to SD bandwidth and latency. This affects both loose SD
> direct loading and a CDI stored on SD (the CDI path is the worst case).
> Shuffle track transitions pre-open/prefetch the next track in small
> poll-sized reads to avoid a synchronous prefill burst, but that does not fix
> sustained SD underruns. Music playback on GDEMU has not been tested yet.

### Optional MCMD2 containers (experimental, not recommended)

MCMD2 (`.mcmd2`) is an alternative cooked format for animated models:
animation frames are compressed (per-file lossless or quantized profile) and
decoded on demand into a small per-model LRU slot pool at runtime, trading RAM
residency (roughly 65% of MD2) for CPU work. **It is not worth it for normal
Dreamcast builds** — the decode cost during animation costs more than the
memory saved, so MD2 remains the default and recommended format. The commands
below are only for experiments or RAM-bound special cases:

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
The default emulator paths are under `stuff/dreamcast/emu/` — Flycast is
expected at `stuff/dreamcast/emu/flycast` (likewise `nitrocast`, `nulldc3`
and `Deecy`); override them in `config.local.py` (`FLYCAST_BIN`, etc.) or with
`MKDC_*` environment variables. Emulator binaries, BIOS files and each
emulator's own configuration (plugins, video/audio settings, controller
mappings, BIOS paths, etc.) are provided and configured by the user; their
setup is outside the scope of this project.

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

- **Build mode:** **debug is the default** for `./mkdc dc` and `./mkdc pc`
  (`<mode>` = `debug`). Pass `--release` to build the `_release` variant (or
  `--debug` to be explicit). `./mkdc cdi` also packages the debug ELF by
  default; pass `--release` for the release CDI.

Other opt-ins:

- `--mcmd2`: compile MCMD2 support and package `.mcmd2` assets.
- `--with-q2save`: include classic `.sav` save/load support.
- `--rend`/`--snd` are accepted by `dc` and `cdi`; `pc` is GL-only.

## `./mkdc` Commands

| Group | Commands | Purpose |
|---|---|---|
| Build | `dc`, `pc`, `clean` | Compile engine variants and clean artifacts |
| Assets | `unpack`, `cook`, `dedup`, `sync`, `cdi`, `strip` | Staging, conversion, mirror sync and CDI packaging |
| Check | `lint`, `lint-menu`, `lint-headers`, `doctor`, `status` | SH-4/menu/header lint and environment/mirror diagnostics |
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
- Source license headers follow upstream provenance (`Id Software` → `Yamagi`
  → `Makroncast`) and are tracked in
  `stuff/dreamcast/headers_provenance.json`; check them with
  `./mkdc lint-headers`.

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
- `screenshots/` — hardware photos used by this README.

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

## License

Makroncast engine and game code is released under the **GPL version 2**, same
as Yamagi Quake II. See [LICENSE](LICENSE) for the full license text.

Third-party components, external libraries, reference ports/tools and their
licenses are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), with
applicable license texts in [LICENSES/](LICENSES/).

## Issues, corrections, and credits

Found a bug, have a question, or spotted an error or missing attribution in the
licensing/credits information? Please open an issue at
[Shockblast/makroncast/issues](https://github.com/Shockblast/makroncast/issues).
Corrections and missing credits are welcome; for licensing or attribution
mistakes, please include the file path and details so they can be reviewed.
