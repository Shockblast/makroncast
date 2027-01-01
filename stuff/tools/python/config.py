from __future__ import annotations

import os
import shlex
import subprocess
import shutil
from dataclasses import dataclass, fields
from pathlib import Path


@dataclass(frozen=True)
class Config:
    # ── Resolved root ──
    PROJECT_ROOT: Path

    # ── Core directories ──
    BUILD_DIR: Path
    RELEASE_DIR: Path
    GAMEDATA_DIR: Path
    STUFF_DIR: Path

    # ── Staging & mirror ──
    ASSETS_DIR: Path
    QUAKE2_DIR: Path

    # ── Derived data paths (NEW, fixes hardcoding) ──
    SOURCE_DIR: Path
    STUFF_ASSETS_DIR: Path
    BLOB_SHADOW_DIR: Path
    BENCHMAPS_DIR: Path
    CONFIGS_DIR: Path
    MANIFESTS_DIR: Path
    BIN_DIR: Path
    OTHERS_DIR: Path

    # ── Tool paths ──
    FFMPEG_PATH: Path
    FFMPEG_EXPLICIT: bool
    CMPCLI_PATH: Path
    PVRTEX_PATH: str
    WAV2ADPCM_PATH: Path
    DC_TOOLS_DIR: Path

    # ── Config sources ──
    CFG_MKDC_DEV: Path
    CFG_MKDC_PROD: Path
    CFG_MKQ2: Path
    CFG_EDITOR: Path

    # ── PC binary names ──
    PC32_BIN_BASE: str
    PC64_BIN_BASE: str

    # ── Build artifacts ──
    ELF_DC_GL_DEBUG: Path  # legacy (pre-gldc); puede quedar vacio
    ELF_DC_GLDC_DEBUG: Path
    ELF_DC_PVR_DEBUG: Path
    CDI_DC: Path

    # ── Container ──
    CONTAINER_NAME: str
    PROJECT_DIR: str
    SOURCE_ENV: str

    # ── Emulator ──
    FLYCAST_BIN: Path
    NITROCAST_BIN: Path
    NULLDC3_BIN: Path
    DEE_BIN: Path
    DC_TOOL_SER: Path
    DCLOAD_CDI: Path
    GDB_HOST: str
    GDB_PORT: str
    NITROCAST_PARAM: str

    # ── Texture defaults ──
    TEX_FMT_TEXTURES: str
    TEX_FMT_UI: str
    TEX_FMT_MODELS: str
    TEX_FMT_FLARE: str
    TEX_FMT_BLOB: str
    TEX_VQ: bool
    TEX_VQ_TEXTURES: bool
    TEX_VQ_UI: bool
    TEX_VQ_MODELS: bool
    TEX_CB: str
    TEX_VQ_SQUARE: bool
    TEX_VQ_SQUARE_EXCEPT: list
    TEX_MIP: bool
    TEX_DITHER: float
    TEX_PC_FMT: str
    TEX_MAX_SIZE_TEXTURES: int
    TEX_MAX_SIZE_MODELS: int
    TEX_MAX_SIZE_UI: int

    # ── Sound defaults ──
    SND_SFX_RATE: int
    SND_OST_RATE: int
    SND_SFX_BITS: int
    SND_OST_BITS: int
    SND_SFX_MONO: bool
    SND_OST_STEREO: bool
    SND_NORMALIZE: bool
    SND_MUSIC_SKIP: list

    # ── Video defaults ──
    VID_BRIGHTNESS: float
    VID_CONTRAST: float
    VID_GAMMA: float
    VID_GPU: str

    # ── Dreamcast CDI metadata (IP.BIN) & layout (defaults al final:
    # dataclass no permite non-default después de default) ──
    CDI_TITLE: str = "MAKRONCAST"
    CDI_AUTHOR: str = "Makroncast"
    CDI_SERIAL: str = "T-00001"
    CDI_VERSION: str = "V1.000"
    CDI_VOLUME_LABEL: str = "MAKRONCAST"
    CDI_LAYOUT: str = "audio-data"

    # ── Methods ──
    def mirror_for(self, type_: str | None = None) -> Path:
        return self.QUAKE2_DIR

    def pc_bin_base(self, arch: int = 64) -> str:
        return self.PC64_BIN_BASE if arch == 64 else self.PC32_BIN_BASE


def _coerce(val: str, target_type: type) -> object:
    if target_type is bool:
        return val.lower() in ("1", "true", "yes")
    if target_type is int:
        return int(val)
    if target_type is float:
        return float(val)
    if target_type is Path:
        return Path(val)
    return val


def _load_config() -> Config:
    project_root = Path(os.environ.get("MKDC_PROJECT_ROOT", Path.cwd()))

    # ── 1. Load defaults from config.py.example ──
    ns: dict = {"Path": Path, "os": os, "PROJECT_ROOT": project_root}
    example = project_root / "config.py.example"
    if example.exists():
        exec(compile(open(example).read(), str(example), "exec"), ns)

    # ── 2. Apply local overrides ──
    local = project_root / "config.local.py"
    if local.exists():
        exec(compile(open(local).read(), str(local), "exec"), ns)

    # ── 3. Apply MKDC_* env vars ──
    valid_field_names = {f.name for f in fields(Config)}
    for k, v in os.environ.items():
        if k.startswith("MKDC_"):
            py_key = k[5:]
            if py_key in valid_field_names:
                field_type = next(f.type for f in fields(Config) if f.name == py_key)
                ns[py_key] = _coerce(v, field_type)

    # ── 4. Build Config from namespace ──
    kwargs = {}
    for f in fields(Config):
        if f.name in ns:
            kwargs[f.name] = ns[f.name]

    # ── 5. Compute derived paths if not already set ──
    gamedata = kwargs.get("GAMEDATA_DIR", project_root / "gamedata")
    stuff = kwargs.get("STUFF_DIR", project_root / "stuff")
    q2stuff = stuff / "q2stuff"
    kwargs.setdefault("SOURCE_DIR", gamedata / "baseq2")
    kwargs.setdefault("STUFF_ASSETS_DIR", q2stuff)
    kwargs.setdefault("BLOB_SHADOW_DIR", q2stuff / "blob_shadow")
    kwargs.setdefault("BENCHMAPS_DIR", q2stuff / "benchmaps" / "maps")
    kwargs.setdefault("CONFIGS_DIR", q2stuff / "configs")
    kwargs.setdefault("MANIFESTS_DIR", stuff / "dreamcast" / "manifests")
    kwargs.setdefault("BIN_DIR", stuff / "tools" / "bin")
    dcemu = stuff / "dreamcast" / "emu"
    kwargs.setdefault("DEE_BIN", dcemu / "Deecy")
    kwargs.setdefault("NULLDC3_BIN", dcemu / "nulldc3")
    kwargs.setdefault("DC_TOOL_SER", stuff / "dreamcast" / "tools" / "dc-tool-ser")
    kwargs.setdefault("DCLOAD_CDI", dcemu / "dcload-serial.cdi")
    kwargs.setdefault("DC_TOOLS_DIR", stuff / "dreamcast" / "tools")
    kwargs.setdefault("OTHERS_DIR", stuff / "tools" / "extra")

    # FFmpeg: an explicit FFMPEG_PATH (local config or MKDC_FFMPEG_PATH)
    # forces that host binary. Otherwise lib.container_tools probes the
    # KOSAIO container first; FFMPEG_PATH is the host fallback (system PATH,
    # then tools/bin).
    explicit_ffmpeg = bool(kwargs.get("FFMPEG_PATH"))
    if not explicit_ffmpeg:
        system_ffmpeg = shutil.which("ffmpeg")
        kwargs["FFMPEG_PATH"] = (
            Path(system_ffmpeg) if system_ffmpeg else kwargs["BIN_DIR"] / "ffmpeg"
        )
    else:
        kwargs["FFMPEG_PATH"] = Path(kwargs["FFMPEG_PATH"])
    kwargs["FFMPEG_EXPLICIT"] = explicit_ffmpeg

    return Config(**kwargs)


cfg = _load_config()


# ── Legacy helpers (kept for compatibility) ──


def in_container() -> bool:
    """True when this Python process runs inside the KOSAIO container."""
    if os.environ.get("MKDC_IN_CONTAINER") == "1":
        return True
    return (shutil.which("podman") is None
            and os.path.isdir("/opt/kosaio")
            and os.path.isdir("/opt/toolchains/dc"))


def enter_container(cmd: str, interactive: bool = False) -> subprocess.CompletedProcess:
    script = f"cd {shlex.quote(cfg.PROJECT_DIR)} && {cfg.SOURCE_ENV} && {cmd}"

    if in_container():
        return subprocess.run(["bash", "-c", script], check=True)

    if not shutil.which("podman"):
        raise RuntimeError("podman not found on host")

    result = subprocess.run(
        ["podman", "inspect", "-f", "{{.State.Running}}", cfg.CONTAINER_NAME],
        capture_output=True, text=True
    )
    if result.returncode != 0:
        raise RuntimeError(f"Container '{cfg.CONTAINER_NAME}' not found")
    if result.stdout.strip() != "true":
        subprocess.run(["podman", "start", cfg.CONTAINER_NAME], check=True)

    podman_args = ["podman", "exec"]
    if interactive:
        podman_args.append("-it")
    podman_args += [cfg.CONTAINER_NAME, "bash", "-c", script]

    return subprocess.run(podman_args, check=True)


def pc_bin_base(arch: int = 64) -> str:
    return cfg.PC64_BIN_BASE if arch == 64 else cfg.PC32_BIN_BASE


def lowercase_tree(root: str):
    for parent, dirs, files in os.walk(root, topdown=False):
        for name in files:
            src = os.path.join(parent, name)
            dst = os.path.join(parent, name.lower())
            if src != dst:
                if os.path.exists(dst):
                    os.remove(src)
                else:
                    os.rename(src, dst)
        for name in dirs:
            src = os.path.join(parent, name)
            dst = os.path.join(parent, name.lower())
            if src != dst and not os.path.exists(dst):
                os.rename(src, dst)
