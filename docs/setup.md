# Setup and Configuration

This page covers the build environment, helper tools and configuration options.
For the build/run workflow itself, see the [Quick Start](../README.md#quick-start)
and [`./mkdc` reference](mkdc.md).

## Setting up the KOSAIO build environment

If you do not already have a `KOSAIO` container, provision it once:

1. Install **Podman** on Linux. Makroncast invokes `podman` directly; Docker is
   not supported.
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
   details). Known-good container revisions are recorded in
   [`AGENTS.md`](../AGENTS.md) under *Known-good DC toolchain snapshot*.

   Install the Python dependency used by the `./mkdc` tooling inside the
   container as well (the wrapper runs its Python inside KOSAIO by default):

   ```sh
   apt-get install -y python3-pil
   # or: pip install -r stuff/tools/requirements.txt
   ```

   The `./mkdc` wrapper runs its Python tooling inside the KOSAIO container
   (translated to the project's container mount) and falls back to the host
   `python3` only when Podman or the container is unavailable. `runpc`,
   `rundc` and `shell` always use host Python because they need the host
   session/emulators; `MKDC_PYTHON=host` forces host Python for any command.
4. Back on the host, verify the environment with `./mkdc doctor`.

To install or refresh the container's system development packages — including
the desktop SDL2/OpenAL/zlib/libcurl/GL libraries used by PC builds — run:

```sh
kosaio list
kosaio install-deps system
```

KOSAIO also offers source-built SDL2 packages (`kosaio install sdl2` and
`kosaio install sdl2-32`), but Makroncast's default Makefile links the system
SDL2 via `$(KOSAIO_MK)/sdl2-std*.mk`.

## PC builds

The desktop SDL2, OpenAL, zlib, libcurl and OpenGL development libraries
(64-bit and 32-bit multilib) must be installed and compiled **inside the
KOSAIO container**, not on the host. The KOSAIO image normally provisions them,
so `./mkdc pc` and `./mkdc pc --arch 32` work out of the box; `ramcast`'s Linux
PC libraries are built there too by `kosaio install ramcast`. If something is
missing, inspect the available tools/libraries with `kosaio list`, then
install/refresh them inside KOSAIO. Building PC outside KOSAIO requires those
development packages in that environment.

The PC RoQ cinematic path compiles the sibling `../reference/libdreamroq`
checkout (`DREAMROQ_DIR` in `objs_pc.mk`). Clone it next to the repository:

```sh
git clone https://github.com/Shockblast/libdreamroq.git ../reference/libdreamroq
```

Override `DREAMROQ_DIR` in `config.mk` or on the make command line if it lives
elsewhere.

> **Not included in this project:** no KOS binaries, precompiled libraries,
> emulators, or console BIOS/firmware are distributed in this repository.
> The KOS toolchain and prebuilt libraries (for example inside `KOSAIO`) and
> any emulator/BIOS files must be provisioned separately by the user.

## Helper tools

Helper tools are provisioned locally under ignored directories or on `PATH`.
Their default paths live in `config.py.example`; override them in
`config.local.py` or with `MKDC_*` environment variables. Run `./mkdc doctor`
to check what is present.

| Tool | Used for | Obtain / default location |
|---|---|---|
| **ffmpeg** | Required for cinematics (`CIN → RoQ`) and audio cooking (WAV/OGG → PCM WAV for `wav2adpcm`, optional EBU R128 normalization). **Not** used for PNG conversion. | Standard [FFmpeg](https://ffmpeg.org/) build with `idcin` decoding and `roq`/`roqvideo` encoding — official/static GPL builds include them (the repo's tested binary is FFmpeg 7.0.2-static); a distro FFmpeg 8.x was also verified. No Quake-specific build is required, though older/minimal builds without `idcin`/`roq` need a different one. Preferred from the KOSAIO container (running directly inside it or via `podman exec` from the host, paths translated to the project mount), falling back to the host `PATH` and then `stuff/tools/bin/ffmpeg`. An explicit `FFMPEG_PATH` (override in `config.local.py` or `MKDC_FFMPEG_PATH`) forces that host binary and skips the container. Not needed for PC-only DXT texture cooking or pure compilation. |
| **Compressonator CLI** (optional) | PC DDS/DXT1/DXT5 texture compression (`cook --dxt` / `cook --pc`). **Not** required for Dreamcast builds; the PC engine can also run with native WAL/PCX textures without DDS cooking. Not a replacement for `ffmpeg`; not used for PVR or PNG decoding. | [AMD GPUOpen Compressonator](https://github.com/GPUOpen-Tools/compressonator) CLI; default `stuff/pc/tools/compressonatorcli/compressonatorcli-bin` (`CMPCLI_PATH`). Only needed when you explicitly want PC DDS/DXT textures. |
| **pvrtex** | PNG → Dreamcast `.pvr`/`.dt` texture encoding (`cook --pvr`). | KallistiOS utility (`utils/pvrtex`): prefers the `KOSAIO` container binary, falling back to `stuff/dreamcast/tools/pvrtex`, `PATH`, or `MKDC_PVRTEX` override. Falls back to raw stride output if unavailable. |
| **wav2adpcm** | PCM WAV → AICA 4-bit ADPCM (`cook --adpcm`). | KallistiOS utility (`utils/wav2adpcm`): prefers the `KOSAIO` container binary, falling back to `stuff/dreamcast/tools/wav2adpcm` (`WAV2ADPCM_PATH`) or `PATH`. |
| **mkdcdisc** | Dreamcast CDI packaging (`./mkdc cdi`). | [simulant/mkdcdisc](https://gitlab.com/simulant/mkdcdisc): uses the `KOSAIO` container binary when it supports the required modern CLI flags, otherwise skips it and uses `stuff/dreamcast/tools/mkdcdisc`, `stuff/tools/bin/mkdcdisc` or `PATH`. |
| **Emulators** (optional) | `./mkdc rundc` launch/debug: Flycast (default; CDI), Nitrocast, nulldc3, Deecy; `dc-tool-ser` for Deecy dcload. | Configure paths in `config.local.py` (see `config.py.example`). Not needed to compile or package a CDI. |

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
