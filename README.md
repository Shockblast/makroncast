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
this repository.

## Status

- **Single-player campaign:** playable from start to finish on real Dreamcast
  hardware (16 MB console, CRT output).
- **Save/load:** works, using the VMU.
- **Multiplayer:** not working yet.
- **Known limitations:** music streaming from an SD card can stutter; GDEMU
  music playback is untested.

## Features

- **Complete single-player campaign with VMU saves:** compact per-map
  checkpoints (`MKQ2U` / `MKVL`, ~10 KB each, one VMU block), animated VMS save
  icon and VMU LCD icons; classic `.sav` saves remain opt-in via
  `--with-q2save`.
- **Native PowerVR renderer (default):** purpose-built TA submission with
  strip discipline, near-plane clipping, lightmaps/dlights, light flares, blob
  shadows, sky/warp effects and UI atlas rendering; GLdc fallback on Dreamcast
  and an OpenGL PC build for development.
- **Native AICA audio:** hardware ADPCM SFX, gapless music/cinematic streaming,
  a long-SFX stream pool beyond the AICA 65534-sample limit, ALDC OpenAL
  fallback or silent `off`; desktop OpenAL on PC.
- **Dreamcast platform integration:** native Maple pad/keyboard/mouse input
  (optional SDL2 fallback), direct-boot CDI or loose-SD loading, and lazy
  network-stack initialization (networking code exists, but multiplayer is not
  playable yet).
- **16 MB-first memory design:** ramcast allocator with fixed islands and
  tagged allocations, automatic scaling for 32 MB RAM upgrades, streamed maps
  and budgeted model/audio residency.
- **Cooked Dreamcast assets:** streamed `MCB1` maps, MD2 animated models by
  default (optional experimental `MCMD2` containers — not recommended, see
  below), PVR textures, IMA ADPCM audio, RoQ video and PAK-only runtime
  packing.
- **Dev tooling and PC support:** `./mkdc` pipeline (`unpack` → `cook` →
  `sync` → `cdi` → `runpc`/`rundc`), in-game flare editor (PC), debug
  reports/metrics/overlays, SH-4 lint and standalone experiment labs
  (`mcmd2lab`, `mcbsplab`, `vmulab`, `bsplab`, `pvrlab`, `sdlab`).

## Technical highlights

- SH4ZAM vector/math paths, Store Queue accelerated memory zero/copy/VRAM
  uploads, SH-4-safe clipping/math and cache-conscious streaming/culling.
- Palette RAM banks/custom palettes, twiddled PVR texture uploads, multiple
  per-`r_dynamic` world-dlight paths, Q3-style additive dlights and staggered
  LOS flare traces.
- Texture deduplication into `textures/cmon/`, pre-baked UI atlas/glow/flare
  data and SH-4-specific diagnostics: memory/VRAM/PVR/heap metrics overlays,
  crash/report files to SD, `qconsole.log` and an in-game dev menu.
- Architecture reference and implementation notes: [`AGENTS.md`](AGENTS.md).

## Screenshots

Running on real Dreamcast hardware connected to a CRT TV (native PowerVR
renderer, AICA audio and VMU LCD output):

<p align="center">
  <img src="screenshots/hardware-controllers-vmu.webp" alt="Dreamcast controllers with VMU LCD icons" width="45%">
  <img src="screenshots/hardware-tv-gameplay-controller.webp" alt="Quake II gameplay on a CRT TV with a Dreamcast controller" width="45%">
</p>
<p align="center">
  <img src="screenshots/hardware-tv-the-end.webp" alt="Quake II 'THE END' screen on a CRT TV next to a Dreamcast console" width="20%">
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

- **Python 3** with the dependencies in
  [`stuff/tools/requirements.txt`](stuff/tools/requirements.txt) (Pillow).
  `./mkdc` prefers the Python toolchain inside the KOSAIO container
  (`python3-pil` or `pip install -r stuff/tools/requirements.txt` there);
  host Python is only the fallback if Podman/container is unavailable (and
  is required for the host-session commands `runpc`, `rundc` and `shell`;
  `MKDC_PYTHON=host` forces host Python for any command).
- **Linux host with Podman.** `./mkdc` runs the build toolchain inside a Podman
  container and invokes `podman` directly; Docker is not supported.
- **A running KOSAIO container** named `KOSAIO` (override with
  `MKDC_CONTAINER` or `config.local.py`). [KOSAIO](https://github.com/Shockblast/kosaio)
  (**KallistiOS All-In-One**) provides the KallistiOS `sh-elf-gcc` toolchain,
  KOS, kos-ports libraries and Dreamcast utilities. Provision it once as
  described in [`docs/setup.md`](docs/setup.md#setting-up-the-kosaio-build-environment);
  known-good revisions are recorded in [`AGENTS.md`](AGENTS.md) under
  *Known-good DC toolchain snapshot*.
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

- **Helper tools** (`ffmpeg`, `pvrtex`, `wav2adpcm`, `mkdcdisc`, optional
  emulators/Compressonator): `./mkdc doctor` reports what is available; paths
  and fallbacks are listed in [`docs/setup.md`](docs/setup.md#helper-tools).
- **PC builds**: run inside the KOSAIO container, which normally provides the
  SDL2, OpenAL, zlib, libcurl and OpenGL development libraries (64-bit and
  32-bit multilib) plus `ramcast`'s PC libraries. The PC RoQ path compiles the
  sibling `../reference/libdreamroq` checkout (`DREAMROQ_DIR`); see
  [`docs/setup.md`](docs/setup.md#pc-builds) for details.
- **Optional backends**: `gldc` and `aldc` additionally need their GLdc/ALDC
  headers and libraries in the container; the default `pvr` + `aica` path only
  needs the standard KOS toolchain. Both optional backends consume more RAM
  than PVR + AICA — prefer the default on 16 MB consoles.

> **Not included in this project:** no KOS binaries, precompiled libraries,
> emulators, or console BIOS/firmware are distributed in this repository.
> The KOS toolchain and prebuilt libraries (for example inside `KOSAIO`) and
> any emulator/BIOS files must be provisioned separately by the user.

## Quick Start

### Get the source and prerequisites

```sh
git clone https://github.com/Shockblast/makroncast.git
cd makroncast
podman exec KOSAIO apt-get install -y python3-pil   # or pip install -r stuff/tools/requirements.txt in KOSAIO
```

Then:

1. Provision the KOSAIO container once
   ([`docs/setup.md`](docs/setup.md#setting-up-the-kosaio-build-environment)).
2. Copy the original Quake II `baseq2/` directory to `gamedata/baseq2/`.
3. Verify the environment with `./mkdc doctor`.

### First full Dreamcast build

```sh
# 1. Extract PAKs + curated q2stuff into gamedata/assets/ (staging):
./mkdc unpack

# 2. Cook the DC assets (textures/PVR, UI atlas, ADPCM audio, RoQ, MCBSP,
#    flares, glow data and fanstrip):
./mkdc cook --dc

# 3. Compile, populate the run mirror and package the CDI:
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

### Experimental: MCMD2 containers (not recommended)

MCMD2 (`.mcmd2`) is an alternative compressed format for animated models:
frames are stored compactly (per-file lossless or quantized profile) and
decoded on demand into a small per-model LRU slot pool. It cuts model residency
to roughly 65% of MD2, but the SH-4 decode cost outweighs the RAM saved in
normal play. **MD2 remains the default and recommended format**; `--mcmd2` is
only for experiments or RAM-bound special cases:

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
- **`aldc` naming:** the `aldc` OpenAL fallback keeps the legacy suffix-less
  binary name; `aica` and `off` append `_aica` / `_off` so variants coexist.

Other opt-ins:

- `--mcmd2`: compile experimental MCMD2 support and package `.mcmd2` assets
  (not recommended; see above).
- `--with-q2save`: include classic `.sav` save/load support.
- `--rend`/`--snd` are accepted by `dc` and `cdi`; `pc` is GL-only.

## Documentation

- [`docs/setup.md`](docs/setup.md) — KOSAIO provisioning, helper tools, PC
  build environment and configuration.
- [`docs/mkdc.md`](docs/mkdc.md) — `./mkdc` command reference, incremental
  recipes and directory layout.
- [`AGENTS.md`](AGENTS.md) — architecture, format specs and implementation
  notes.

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
