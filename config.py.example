# Makroncast Default Configuration
# =================================
# Override any value by creating config.local.py in the same directory.
# Values can also be overridden via MKDC_* environment variables.

# Note: Path, os are already imported by config.py (the loader).
# These values are exec'd into the loader's namespace.

PROJECT_ROOT = Path(os.environ.get("MKDC_PROJECT_ROOT", Path.cwd()))

# --- Core directories ---
BUILD_DIR       = PROJECT_ROOT / "build"
RELEASE_DIR     = PROJECT_ROOT / "release"
GAMEDATA_DIR    = PROJECT_ROOT / "gamedata"
STUFF_DIR       = PROJECT_ROOT / "stuff"

# --- Staging & mirrors ---
ASSETS_DIR      = GAMEDATA_DIR / "assets"       # unified staging (cook writes here)
Q2DEBUG_DIR     = GAMEDATA_DIR / "q2debug"      # debug mirror
Q2RELEASE_DIR   = GAMEDATA_DIR / "q2release"    # release mirror

# --- Tool paths ---
FFMPEG_PATH     = STUFF_DIR / "dreamcast/bin/ffmpeg"
PVRTEX_PATH     = os.environ.get("MKDC_PVRTEX", "pvrtex")
WAV2ADPCM_PATH  = os.environ.get("MKDC_WAV2ADPCM", "wav2adpcm")

# --- Manifests ---
DEV_ASSETS_MANIFEST     = STUFF_DIR / "dreamcast/dev_assets.txt"
RELEASE_ASSETS_MANIFEST = STUFF_DIR / "dreamcast/release_assets.txt"

# --- Config sources (injected by sync --cfg) ---
CFG_MKDC_DEV    = STUFF_DIR / "configs/mkdc_dev.menu"
CFG_MKQ2_DEV    = STUFF_DIR / "configs/mkq2_dev.cfg"
CFG_MKDC_PROD   = STUFF_DIR / "configs/mkdc.menu"
CFG_MKQ2_PROD   = STUFF_DIR / "configs/mkq2.cfg"
BENCHMAPS_DIR   = STUFF_DIR / "benchmaps/maps"

# --- PC binary names ---
PC32_BIN_BASE   = "makroncast_pc32"
PC64_BIN_BASE   = "makroncast_pc64"

# --- Dreamcast ELF & CDI paths ---
ELF_DC_SOFT_DEBUG   = BUILD_DIR / "makroncast_dc_soft_debug.elf"
ELF_DC_GL_DEBUG     = BUILD_DIR / "makroncast_dc_gl_debug.elf"
CDI_DC_DEBUG         = RELEASE_DIR / "makroncast_dc_debug.cdi"
CDI_DC_RELEASE       = RELEASE_DIR / "makroncast_dc_release.cdi"

# --- Container ---
CONTAINER_NAME  = os.environ.get("MKDC_CONTAINER", "KOSAIO")
PROJECT_DIR     = os.environ.get("MKDC_PROJECT_DIR", "/opt/projects/makroncast")
SOURCE_ENV      = ("source /opt/kosaio/scripts/common/env.sh && "
                   "source /opt/toolchains/dc/kos/environ.sh && "
                   "export PATH=$PATH:/opt/projects/makroncast/stuff/dreamcast/bin")

# --- Emulator ---
FLYCAST_BIN     = STUFF_DIR / "dreamcast/bin/flycast"
NITROCAST_BIN   = STUFF_DIR / "dreamcast/bin/nitrocast"
GDB_HOST        = "localhost"
GDB_PORT        = "3263"
NITROCAST_PARAM = "--gdb-sh4=3263 -n --ram-size=32"

# --- Texture conversion defaults (per directory type) ---
# Formats: rgb565 (opaque), argb1555 (1-bit alpha), argb4444 (4-bit alpha)
TEX_FMT_TEXTURES  = "rgb565"     # textures/ — WALs opacos
TEX_FMT_UI        = "argb1555"   # pics/, sprites/ — 1-bit alpha (index 255)
TEX_FMT_MODELS    = "rgb565"     # models/, players/, env/ — skins opacas

TEX_VQ       = True          # Vector Quantization (POT only)
TEX_CB       = "256"         # Codebook size: 1-256, or "small"
TEX_MIP      = True          # Generate mipmaps
TEX_DITHER   = 0.0           # Dithering amount
TEX_PC_FMT   = ""            # "" | "dxt1" | "dxt5"
