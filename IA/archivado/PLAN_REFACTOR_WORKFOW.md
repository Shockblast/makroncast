# Makroncast Dev Tools — Python Migration Plan
# ==============================================

## Problem Statement

The dev toolchain is split across **bash** (task_*.sh, mkdc, mkdc-assets) and **Python**
(process.py, builder.py, lib/*.py). This causes:

- **Duplicated logic:** paths defined in `constants.sh` (bash) and hardcoded in Python
- **Fragile parsing:** `task_cook` has a bug when type is invalid, bash `$1`/`$2` indexing
- **Hard to test:** bash functions are not unit-testable
- **Slow to iterate:** changing the pipeline requires touching both languages
- **Scattered entry points:** `mkdc`, `mkdc-assets`, and the user must know which is which

---

## Target Architecture (single entry point)

```
project root/
├── mkdc                          Thin bash wrapper (~5 lines)
├── stuff/dreamcast/tools/python/
│   ├── makroncast.py             CLI entry point (argparse dispatcher)
│   ├── build.py                  Compilation: dc, pc, launcher, clean
│   ├── run.py                    Execution/debug: rundc, runpc, gdbpc, gdbdc, shell
│   ├── assets-tex.py             Textures: WAL→PNG→PVR/DT/DDS
│   ├── assets-snd.py             Audio: WAV→ADPCM
│   ├── assets-vid.py             Video: CIN→RoQ
│   ├── assets-sync.py            Mirror sync (replaces builder.py --no-cdi)
│   ├── assets-cdi.py             CDI packaging (replaces builder.py cdi logic)
│   ├── assets-cfg.py             Config files + benchmark maps
│   ├── assets-unpack.py          PAK extraction
│   ├── config.py                 Central paths and defaults
│   └── lib/                      Libs (wal2png, pcx2png, pvrconv, ...)
└── stuff/dreamcast/tools/tasks/  DELETE (all absorbed into Python)
```

---

## CLI Design (`./mkdc <command>`)

### Build commands (build.py)

```
./mkdc dc                       Compile DC binaries (GL + Soft, debug)
./mkdc dc --release             Compile DC binaries (GL + Soft, release)
./mkdc dc --rend gl             Compile DC GL renderer only
./mkdc dc --rend soft           Compile DC Software renderer only
./mkdc pc                       Compile PC binaries (GL + Soft, debug)
./mkdc pc --release             Compile PC binaries (GL + Soft, release)
./mkdc pc --arch 32             Compile PC 32-bit (default: 64)
./mkdc pc --rend gl             Compile PC GL renderer only
./mkdc pc --rend soft           Compile PC Software renderer only
./mkdc launcher                 Compile DC boot loader
./mkdc clean                    Show --help (no default action)
./mkdc clean --help             Show flag reference
./mkdc clean --debug            Objects + binaries (debug)
./mkdc clean --release          Objects + binaries (release)
./mkdc clean --compiled         All binaries (debug+release), keep assets
./mkdc clean --assets           Asset staging + mirrors, keep binaries
./mkdc clean --debug --compiled      Debug binaries only
./mkdc clean --release --compiled    Release binaries only
./mkdc clean --debug --assets        Debug objects + assets
./mkdc clean --debug --release       All objects + binaries + assets
```

### Asset commands (assets-*.py)

```
./mkdc unpack [--type debug|release]
  Extract PAKs into staging area

./mkdc cook --help              Show full flag reference
./mkdc cook                     Show --help (no default action)

--tex formats:
  --png-conv   WAL/PCX/TGA → PNG
  --pvr        PNG → PVR VQ (DC, params from config.py)
  --dxt        PNG → DDS DXT (PC, params from config.py)

--snd formats:
  --adpcm      WAV/OGG → ADPCM 4-bit
  --sfx        Only sound effects (combines with --adpcm)
  --ost        Only music tracks (combines with --adpcm)

--vid formats:
  --roq        CIN → RoQ

Composition examples:
  ./mkdc cook --tex --png-conv --pvr       Full: WAL→PNG→PVR
  ./mkdc cook --tex --dxt                  Existing PNGs→DDS only
  ./mkdc cook --tex --png-conv             Only WAL→PNG, stops there
  ./mkdc cook --snd --adpcm                SFX + OST to ADPCM
  ./mkdc cook --snd --adpcm --ost          Only OST to ADPCM
  ./mkdc cook --vid --roq                  Transcode videos

./mkdc sync                     Sync with default manifest (dev_assets.txt)
./mkdc sync --help              Show full flag reference
./mkdc sync --manifest PATH     Use custom manifest (ignores format flags)
./mkdc sync --type release      Sync for release (uses release_assets.txt)
./mkdc sync --tex [--q2] [--png] [--dxt] [--type debug|release]
  --q2    All original formats (.wal .bsp .md2 .pcx .tga)
  --png   Copy intermediate PNG
  --dxt   Copy DDS
./mkdc sync --snd [--q2] [--adpcm] [--sfx] [--ost] [--type debug|release]
  --q2       All original audio (.wav .ogg)
  --adpcm    Copy converted ADPCM (sfx + ost)
  --sfx      Only sound effects (combines with --adpcm)
  --ost      Only music tracks (combines with --adpcm)
./mkdc sync --vid [--q2] [--roq] [--type debug|release]
  --q2    All original videos (.cin)
  --roq   Copy converted videos (.roq)
./mkdc sync --cfg [--type debug|release]    Inject configs from stuff/configs/
                                (mkdc.menu, mkq2.cfg, maps.lst)
./mkdc sync --bench             Copy benchmark maps (from stuff/benchmaps/)
./mkdc sync --lowercase         Lowercase filenames in mirror

Two exclusive modes:
  - Manifest mode (no format flags): copies exactly what's in the manifest.
    Default manifests: dev_assets.txt (debug), release_assets.txt (release).
  - Explicit mode (--tex/--snd/--vid/--bench): copies by extension, ignores manifest.
  --q2 covers all original formats (.wal, .bsp, .md2, .wav, .ogg, .cin).
  Format flags (--png, --adpcm, --roq) add converted variants.

./mkdc cdi                          Package CDI (debug)
./mkdc cdi --release                Package CDI (release)

./mkdc strip                        Strip debug-heavy assets from mirror
./mkdc strip --keep-png             Keep intermediate PNGs
```

### Run/debug commands (run.py)

```
./mkdc runpc --help              Show full flag reference
./mkdc runpc                     Show --help (no default action)
./mkdc runpc --debug             Run PC debug binary (default)
./mkdc runpc --release           Run PC release binary
./mkdc runpc --rend soft         Software renderer
./mkdc runpc --rend gl           GL renderer (default)
./mkdc runpc --arch 32           32-bit (default: 64)
./mkdc runpc --arch 64           64-bit
./mkdc runpc --gdb               Run under GDB
./mkdc runpc --gdb --rend soft   Debug software renderer
./mkdc runpc --gdb --release     Debug release binary
./mkdc runpc --gdb --arch 32     Debug 32-bit binary
./mkdc runpc --gdb -- <args>     Debug with extra args
./mkdc runpc -- <args>           Pass extra args to the game

./mkdc rundc --help              Show full flag reference
./mkdc rundc                     Show --help (no default action)
./mkdc rundc --debug             Launch debug CDI (default)
./mkdc rundc --release           Launch release CDI
./mkdc rundc --rend soft         Software renderer (nitrocast only, default)
./mkdc rundc --rend gl           GL renderer (nitrocast only)
./mkdc rundc --emulator flycast  Use Flycast (ignores --rend, defaults to GL)
./mkdc rundc --gdb               Launch with GDB (nitrocast only)
./mkdc rundc --gdb --rend gl     Debug GL renderer
./mkdc rundc --gdb --release     Debug release binary

./mkdc shell                     Enter build container shell
./mkdc shell <cmd>               Run command in container
```

### Build (full flow)

```
./mkdc build                        Full DC build: compile + assets + CDI (debug)
./mkdc build --release              Full DC release build
./mkdc build --skip-assets          Compiled-only (no asset pipeline)
```

---

## File Mapping (old → new)

### Python scripts (moved/merged)

| Old file | New file | Reason |
|---|---|---|
| `scripts/process.py` | `assets-tex.py` + `assets-snd.py` + `assets-vid.py` | Split by domain |
| `scripts/builder.py` | `assets-sync.py` + `assets-cdi.py` | Sync and CDI are separate concerns |
| — | `makroncast.py` | New: CLI dispatcher with argparse |
| — | `build.py` | New: absorbs `task_build.sh` |
| — | `run.py` | New: absorbs `task_run.sh` |
| — | `assets-cfg.py` | New: absorbs config sync from `task_assets.sh` |
| — | `assets-unpack.py` | New: PAK extraction from `process.py`/`task_assets.sh` |
| — | `config.py` | New: replaces `constants.sh` |

### Bash task files (deleted, logic absorbed)

| Old file | Absorbed by |
|---|---|
| `tasks/task_assets.sh` | `assets-tex.py`, `assets-snd.py`, `assets-vid.py`, `assets-cfg.py`, `assets-unpack.py` |
| `tasks/task_dist.sh` | `assets-sync.py`, `build.py` |
| `tasks/task_build.sh` | `build.py`, `config.py` |
| `tasks/task_run.sh` | `run.py`, `config.py` |
| `tasks/constants.sh` | `config.py` |

### Python lib files (some merged)

| File | Purpose | Status |
|---|---|---|
| `lib/wal2png.py` | WAL texture → PNG | KEEP |
| `lib/pcx2png.py` | PCX image → PNG | KEEP |
| `lib/tga2png.py` | TGA image → PNG | KEEP |
| `lib/pvrconv.py` | PNG → PVR/DT/DDS via pvrtex (unified) | NEW (replaces 3 files) |
| `lib/png2dt.py` | PNG → DT (stride) | DELETE (merged into pvrconv.py) |
| `lib/png2pvr.py` | PNG → PVR VQ | DELETE (merged into pvrconv.py) |
| `lib/png2dds.py` | PNG → DDS DXT | DELETE (merged into pvrconv.py) |
| `lib/wav2adpcm.py` | WAV → ADPCM (via wav2adpcm tool) |
| `lib/pakextract.py` | PAK file extraction |
| `lib/palette_ref.py` | Palette reference data |
| `lib/__init__.py` | Package init |

### Bash scripts (KEEP / DELETE)

| File | Status | Reason |
|---|---|---|
| `mkdc` | KEEP | Thin wrapper: sources `config.sh`, calls `python3 makroncast.py` |
| `mkdc-assets` | DELETE | Merged into `mkdc` |
| `config.sh` | KEEP | Read by `config.py` for environment |
| `config.py.example` | ✅ git | Python defaults for asset tooling (textures, paths) |
| `config.py` | ❌ gitignore | Local user overrides |
| `enter_container.sh` | DELETE | Logic absorbed into `config.py` → `enter_container()` |
| `run_emu.sh` | KEEP | Called via subprocess, stable |

---

## `config.py` Design

Three-layer config system:

| File | Tracked | Purpose |
|---|---|---|
| `config.mk` | ✅ git | Build-only (PLATFORM, WITH_SOUND, PC_RAM_MB, PC_ARCH) |
| `config.py.example` | ✅ git | Python defaults for asset tooling (textures, paths) |
| `config.py` | ❌ gitignore | Local user overrides (same vars as example) |

**`config.mk`** (unchanged from today, build-only):

```makefile
PLATFORM := pc
WITH_SOUND := yes
PC_RAM_MB := 512
PC_ARCH := 64
```

**`config.py.example`** (tracked, Python defaults):

```python
# Texture conversion defaults (overridable per directory type)
# Formats: rgb565 (opaque), argb1555 (1-bit alpha), argb4444 (4-bit alpha)
TEX_FMT_TEXTURES  = "rgb565"    # textures/ — WALs opacos
TEX_FMT_UI        = "argb1555"  # pics/, sprites/ — 1-bit alpha (index 255)
TEX_FMT_MODELS    = "rgb565"    # models/, players/, env/ — skins opacas

TEX_VQ       = True          # Vector Quantization (POT only)
TEX_CB       = "256"         # Codebook size: 1-256, or "small"
TEX_MIP      = True          # Generate mipmaps
TEX_DITHER   = 0.0           # Dithering amount
TEX_PC_FMT   = ""            # "" | "dxt1" | "dxt5"

# Core directories
BUILD_DIR       = "build"
RELEASE_DIR     = "release"
GAMEDATA_DIR    = "gamedata"
STUFF_DIR       = "stuff"

# Staging (single, independent of build type)
ASSETS_DIR      = "assets"          # unified staging area
Q2DEBUG_DIR     = "q2debug"         # debug mirror
Q2RELEASE_DIR   = "q2release"       # release mirror

# Tool paths
FFMPEG_PATH     = "stuff/dreamcast/bin/ffmpeg"
PVRTEX_PATH     = "pvrtex"          # in PATH or container
WAV2ADPCM_PATH  = "wav2adpcm"       # in PATH or container

# Manifests (relative to STUFF_DIR)
DEV_ASSETS_MANIFEST = "dreamcast/dev_assets.txt"
RELEASE_ASSETS_MANIFEST = "dreamcast/release_assets.txt"

# Config sources (injected by sync --cfg, not from staging)
CFG_MKDC_DEV    = "configs/mkdc_dev.menu"
CFG_MKQ2_DEV    = "configs/mkq2_dev.cfg"
CFG_MKDC_PROD   = "configs/mkdc.menu"
CFG_MKQ2_PROD   = "configs/mkq2.cfg"
BENCHMAPS_DIR   = "benchmaps/maps"

# Container
CONTAINER_NAME  = "KOSAIO"
PROJECT_DIR     = "/opt/projects/makroncast"  # inside container
```

**Resolution order:**
1. CLI flags win (e.g. `--fmt argb4444`)
2. `config.py` (local user override, not tracked)
3. `config.py.example` (fallback defaults, tracked)

**`config.py`** runtime loading:

```python
import os, sys
from pathlib import Path

PROJECT_ROOT = Path.cwd()

# Load defaults from config.py.example
exec(open(PROJECT_ROOT / "config.py.example").read())

# Apply local overrides from config.py (if exists)
local_cfg = PROJECT_ROOT / "config.py"
if local_cfg.exists():
    exec(open(local_cfg).read())

# CLI flags override via argparse (done per-command)
```

All values overridable via environment variables (`MKDC_TEX_FMT=argb1555`).

---



## Migration Phases

### Phase 1: Foundation
- [ ] Create `config.py` with all paths from `constants.sh`
- [ ] Create `makroncast.py` with argparse dispatcher
- [ ] Create `build.py` with `dc`, `pc`, `launcher`, `clean` commands. `dc` and
      `pc` accept `--rend gl|soft` to compile a single renderer.
- [ ] Create `run.py` with `runpc`, `rundc`, `gdbpc`, `gdbdc`, `shell` commands
- [ ] Simplify `mkdc` to thin wrapper
- [ ] Delete `mkdc-assets`, `task_build.sh`, `task_run.sh`
- [ ] **Test:** `./mkdc dc`, `./mkdc pc`, `./mkdc clean` match old behavior

### Phase 2: Asset pipeline (cook)
- [ ] Create `assets-tex.py` — multi-format texture conversion:
      WAL→PNG, PCX→PNG, TGA→PNG, PNG→PVR(VQ), PNG→DT(stride), PNG→DDS
      Flags: `--fmt`, `--vq`, `--cb`, `--mip`, `--dither`, `--pc-fmt`
      **Never deletes source files** — all formats coexist in staging
- [ ] Create `assets-snd.py` — WAV→ADPCM conversion (from `process.py`)
- [ ] Create `assets-vid.py` — CIN→RoQ conversion (from `process.py`)
- [ ] Create `assets-unpack.py` — PAK extraction (from `process.py`)
- [ ] Wire `cook tex|snd|vid` into `makroncast.py`
- [ ] **Test:** `./mkdc cook tex --fmt rgb565 --vq yes --jobs 4 --type debug`

### Phase 3: Asset pipeline (sync + CDI)
- [ ] Create `assets-sync.py` — mirror sync with extension-based platform
      filtering. Sync commands accept `--q2`/`--png`/`--dxt` (tex) and
      `--q2`/`--sfx`/`--ost` (snd) to filter by extension.
- [ ] Create `assets-cdi.py` — CDI packaging via mkdcdisc (from `builder.py`)
- [ ] Create `assets-cfg.py` — config + benchmark sync (from `task_assets.sh`)
- [ ] Wire `sync`, `cdi` commands into `makroncast.py`
- [ ] **Test:** `./mkdc sync --tex --q2 --png --type debug` copies originals + PNGs

### Phase 4: Polish
- [ ] Add `strip` command
- [ ] Add progress bars for long operations
- [ ] Clean up: delete `task_assets.sh`, `task_dist.sh`, `process.py`, `builder.py`
- [ ] Final integration test: `./mkdc build --release` produces working CDI

---

## Key Design Decisions

### Container execution
Commands that need the KOS toolchain (`make`, `pvrtex`, `wav2adpcm`) run inside a
Podman container. Currently `enter_container.sh` wraps this:

```bash
# enter_container.sh (actual, simplified)
podman exec -it $CONTAINER_NAME bash -c "cd $PROJECT_DIR && source $SOURCE_ENV && $CMD"
```

**Python can do this directly** with `subprocess.run()`. There is nothing special
about bash for interacting with Podman — it's just running a binary with arguments.
Python actually does it better because:

- Can capture stdout/stderr separately (`capture_output=True, text=True`)
- `check=True` raises a clear exception on failure (vs bash `|| true` which swallows errors)
- Can control `-it` (interactive for shell) or not (batch commands like `make`)
- Proper argument handling with spaces (vs unsafe `$@` in bash)

Instead of calling `enter_container.sh` as a subprocess, **we replicate its logic**
directly in `config.py` (~10 lines):

```python
import subprocess, shutil, os

SOURCE_ENV = "source /opt/toolchains/dc/kos/environ.sh && " \
             "export PATH=$PATH:/opt/projects/makroncast/stuff/dreamcast/bin"

def enter_container(cmd: str, interactive: bool = False) -> subprocess.CompletedProcess:
    """Run a command inside the KOS Podman container."""
    if not shutil.which("podman"):
        raise RuntimeError("podman not found on host")

    # Check container is running, start it if needed
    result = subprocess.run(
        ["podman", "inspect", "-f", "{{.State.Running}}", CONTAINER_NAME],
        capture_output=True, text=True
    )
    if result.returncode != 0:
        raise RuntimeError(f"Container '{CONTAINER_NAME}' not found")
    if result.stdout.strip() != "true":
        subprocess.run(["podman", "start", CONTAINER_NAME], check=True)

    # Run command inside container
    podman_args = ["podman", "exec"]
    if interactive:
        podman_args.append("-it")
    podman_args += [CONTAINER_NAME, "bash", "-c",
                    f"cd {PROJECT_DIR} && {SOURCE_ENV} && {cmd}"]

    return subprocess.run(podman_args, check=True)
```

**Usage from any module:**
```python
from config import enter_container

# Build (non-interactive)
enter_container("make PLATFORM=dreamcast debug.binaries -j$(nproc)")

# Shell (interactive)
enter_container("bash", interactive=True)
```

This removes the dependency on `enter_container.sh` while preserving all its
functionality, adding type safety + error handling.

### Texture pipeline (coexistence model)

**Core principle: cook generates formats, never deletes originals.**
All formats coexist in `assets_*/` — the staging area is a superset. The
sync step selects formats via flags (`--q2`, `--png`, `--adpcm`, etc.).

**Two independent steps — compose with format flags:**

`--png-conv`: ONLY converts WAL/PCX/TGA→PNG. No target formats generated.
`--pvr`, `--dxt`: ONLY convert existing PNGs→target format.

Combine for the full pipeline:

```
./mkdc cook --tex --png-conv               Only WAL→PNG
./mkdc cook --tex --pvr                    Only PNG→PVR (uses config.py per-directory fmt)
./mkdc cook --tex --png-conv --pvr         Full: WAL→PNG→PVR
./mkdc cook --tex --png-conv --dxt         WAL→PNG + DDS
```

Format is auto-selected by source directory (textures/ → rgb565, pics/ → argb1555,
sprites/ → argb1555, models/ → rgb565). Configurable via TEX_FMT_* in config.py.

```
Step 1: --png-conv (WAL/PCX/TGA → PNG)
  WAL  ─→ bar.png  (textures/)
  PCX  ─→ bar.png  (models/, players/, sprites/, pics/)
  TGA  ─→ bar.png  (env/)

Step 2: PNG → platform formats (always runs on --pvr or --dxt)
  bar.png (from textures/)
    ├── POT? → pvrtex → bar.pvr  (rgb565 + VQ + mip, DC)
    ├── POT? → pvrtex → bar.dds  (DXT1/DXT5, if --pc-fmt dxt)
    └── NPOT? → pvrtex → bar.dt  (stride, no compression, DC)

  pic.png (from pics/ or sprites/)
    ├── POT? → pvrtex → pic.pvr  (argb1555 + VQ + mip, DC)
    └── NPOT? → pvrtex → pic.dt  (stride, no compression, DC)
```

Result in staging:
```
assets_debug/textures/e1u1/
  bar.wal    ← original (always present)
  bar.png    ← intermediate PNG (kept for PC use)
  bar.pvr    ← VQ for DC (POT only)
  bar.dt     ← stride for DC (NPOT only)
  bar.dds    ← DXT for PC (only if --pc-fmt dxt1/dxt5)
```

**Sync — two exclusive modes:**

Manifest mode (no format flags):
```
./mkdc sync                         Uses default manifest for build type
                                      debug   → stuff/dreamcast/dev_assets.txt
                                      release → stuff/dreamcast/release_assets.txt
./mkdc sync --manifest PATH         Copies exactly what's in the manifest

Config files are NOT in manifests. They're injected separately:
./mkdc sync --cfg --type debug      Copies from stuff/configs/ (mkdc_dev.menu → mkdc.menu, ...)
./mkdc sync --cfg --type release    Copies from stuff/configs/ (mkdc.menu, mkq2.cfg, ...)

Explicit mode (format flags, ignores manifest):
```
./mkdc sync --tex --q2              All originals: .wal .bsp .md2 .pcx .tga
./mkdc sync --tex --png             .png only
./mkdc sync --tex --dxt             .dds only
./mkdc sync --tex --q2 --png        Originals + PNG
./mkdc sync --snd --q2              All originals: .wav .ogg
./mkdc sync --snd --adpcm           .adpcm (both sfx + ost)
./mkdc sync --snd --adpcm --sfx     .adpcm (sfx only)
./mkdc sync --snd --adpcm --ost     .adpcm (ost only)
./mkdc sync --vid --q2              Original videos: .cin
./mkdc sync --vid --roq             Converted videos: .roq
./mkdc sync --bench                 Benchmark maps from stuff/benchmaps/
```

**Format selection by directory (from config.py):**

| Directory | Config var | Default | Content |
|---|---|---|---|
| `textures/` | `TEX_FMT_TEXTURES` | `rgb565` | WALs, opacos |
| `pics/` | `TEX_FMT_UI` | `argb1555` | UI, 1-bit alpha (index 255) |
| `sprites/` | `TEX_FMT_UI` | `argb1555` | Sprites, 1-bit alpha |
| `models/` | `TEX_FMT_MODELS` | `rgb565` | Skins opacas |
| `players/` | `TEX_FMT_MODELS` | `rgb565` | Skins opacas |
| `env/` | `TEX_FMT_MODELS` | `rgb565` | Skies opacas |

| Variable | Default | Description |
|---|---|---|
| `TEX_FMT_TEXTURES` | `rgb565` | Format for textures/ (opaque WALs) |
| `TEX_FMT_UI` | `argb1555` | Format for pics/, sprites/ (1-bit alpha) |
| `TEX_FMT_MODELS` | `rgb565` | Format for models/, players/, env/ (opaque) |
| `TEX_VQ` | `yes` | Vector Quantization (POT only) |
| `TEX_CB` | `256` | Codebook size |
| `TEX_MIP` | `yes` | Mipmaps in .pvr/.dds |
| `TEX_DITHER` | `0.0` | Dithering amount |
| `TEX_PC_FMT` | `""` | Optional DDS for PC: "", dxt1, dxt5 |

**Runtime loading order** (controlled by `r_retexturing` cvar):

```
DC (r_retexturing 1):
  R_LoadImage("textures/e1u1/bar.wal")
    1. bar.pvr  ← VQ (POT, priority)
    2. bar.dt   ← stride (NPOT)
    3. bar.wal  ← original (fallback)

PC (r_retexturing 1):
  R_LoadImage("textures/e1u1/bar.wal")
    1. bar.dds  ← DXT (if --pc-fmt dxt)
    2. bar.png  ← PNG via stb_image
    3. bar.tga  ← TGA (compat)
    4. bar.pcx  ← PCX (fallback)
    5. bar.wal  ← original (fallback)
```

### Sound pipeline (unified ADPCM)

**Core principle: same ADPCM 4-bit file for both platforms.**
No format separation — cook generates ADPCM for all audio, sync copies
everywhere. The engine decodes ADPCM on the appropriate hardware.

**Conversion flow:**

```
SFX (sound/weapons/shotgf1b.wav)
  └── wav2adpcm → shotgf1b.adpcm  (4-bit YAMAHA ADPCM, same for DC/PC)
  .wav stays as original source

OST (music/track01.ogg)
  └── ffmpeg → /tmp/track01.wav → wav2adpcm → track01.adpcm
  Intermediate .wav is temp (cleaned after conversion).
  .ogg stays as original source and fallback for both platforms.
```

**Engine-side decode path:**

```
DC (snd_openal_dc.c → GLdc → AICA):
  Bridge_Snd_* loads .adpcm → sends to AICA hw decoder
  AICA expands 4-bit→16-bit PCM in hardware (zero CPU cost)

PC (snd_openal_pc.c → OpenAL):
  Bridge_Snd_* loads .adpcm → expands 4-bit→16-bit PCM in software
  (~15 ops/sample, YAMAHA ADPCM lookup table)
  Submits 16-bit PCM buffer to OpenAL

Fallback (both):
  If .adpcm not found → load .ogg (Vorbis via stb_vorbis)
  OST: only .ogg fallback (no .wav music support)
  SFX: .wav also viable as legacy source

**SFX vs OST split:**

| Flag | Description |
|---|---|
| `cook snd --sfx` | Convert WAV→ADPCM (sound effects) |
| `cook snd --ost` | Decode OGG→WAV→ADPCM (music tracks) |
| `cook snd` (no flag) | Both --sfx + --ost |

Default behavior (no flag) runs both, matching current pipeline.

### Unified staging (`assets/`)

A single staging directory replaces `assets_debug/` and `assets_release/`:

```
assets/           ← cook writes here, independent of build type
q2debug/          ← sync --type debug copies from assets/ + injects configs
q2release/        ← sync --type release copies from assets/ + injects configs
```

Config files (`mkdc.menu`, `mkq2.cfg`, `maps.lst`) are NOT stored in staging.
They are injected directly from `stuff/configs/` by `sync --cfg --type debug|release`.

Benefits:
- Cook once, sync to both mirrors
- No duplicated staging space
- Config files stay in their authoritative source (`stuff/configs/`)
- `strip` operates on `q2debug/` or `q2release/`, never touches `assets/`

**ADPCM decoder source (engine-side):**

The PC ADPCM decoder already exists in KallistiOS (`utils/wav2adpcm/wav2adpcm.c`),
public domain code by superctr. The key functions are:

| Function | File | Purpose |
|---|---|---|
| `ymz_step()` | KOS `wav2adpcm.c:65` | Decode single 4-bit nibble → 16-bit PCM sample |
| `adpcm2pcm()` | KOS `wav2adpcm.c:86` | Decode full ADPCM buffer → 16-bit PCM buffer |

For the engine, a shared `adpcm.c` in `src/backends/sound/` will contain:

```c
// Decode ADPCM 4-bit buffer to 16-bit PCM
// Handles mono and interleaved stereo
void ADPCM_Decode(const uint8_t *adpcm, size_t adpcm_bytes,
                  int16_t *pcm, int channels);
```

Called by:
- **PC:** `snd_openal_pc.c` → `ADPCM_Decode()` → `alBufferData()` (16-bit PCM)
- **DC:** not used (AICA hardware decoder)

### `strip` command

Removes assets that are only needed for development from the mirror:

| Removed | Reason |
|---|---|
| Cinematic videos (except idlog) | Heavy, not needed for gameplay testing |
| Benchmark maps | Only for performance analysis |
| Demo files (.dm2) | Recorded gameplay, not needed |
| Save files | Player-specific |
| Source textures (.wal .pcx .tga) | Only converted formats needed |
| Intermediate PNGs | Only if --keep-png not set |

```
./mkdc strip --help             Show flag reference
./mkdc strip                    Strip debug-heavy assets (default)
./mkdc strip --type release     Strip from release mirror
./mkdc strip --keep-png         Keep intermediate PNGs
```

### Error handling
Every subprocess call uses `subprocess.run(check=True)` with clear error messages.
No more silent `|| true` swallows.

### Testing
Each `assets-*.py` module has a `main()` for standalone testing:
```bash
python3 assets-tex.py --type debug --jobs 4 --fmt rgb565 --vq yes
```

---

## Questions to resolve

1. **Container by default?** `build.py` commands (make) always need container.
   `cook tex` needs container only if `pvrtex` isn't in host PATH.
   Proposal: auto-detect, fall back to container if tool not found, allow
   `--no-container` flag.

2. **`config.py.example` tracked, `config.py` ignored** — `config.mk` stays
   build-only. Texture/path defaults in Python. User overrides in local
   `config.py` without parsing Makefiles. Proposal: described above.

3. **`task_clean_assets`** (from task_assets.sh) currently cleans asset staging
   and mirrors. This logic goes in `build.py`'s `clean` command.
   Proposal: `clean --assets` in `build.py`.

4. **`r_retexturing` at runtime** — the engine-side loader chain needs
   implementation in engine code. Separate from dev tools migration.
