from dataclasses import dataclass, field
from pathlib import PurePosixPath


@dataclass(frozen=True)
class FormatGroup:
    name: str
    extensions: frozenset[str]
    subdirs: tuple[str, ...] = ()


Q2_NATIVE = FormatGroup("q2", frozenset({".wal", ".pcx", ".tga", ".bsp", ".md2", ".wav", ".ogg", ".cin"}))
TEX_SOURCE_WAL = FormatGroup("wal", frozenset({".wal"}))
TEX_SOURCE_PCX = FormatGroup("pcx", frozenset({".pcx"}))
TEX_SOURCE_TGA = FormatGroup("tga", frozenset({".tga"}))
TEX_INTERMEDIATE = FormatGroup("png", frozenset({".png"}))
TEX_DREAMCAST_PVR = FormatGroup("pvr", frozenset({".pvr"}))
TEX_DREAMCAST_DT = FormatGroup("dt", frozenset({".dt"}))
TEX_PC_DDS = FormatGroup("dxt", frozenset({".dds"}))
MODEL_MD2 = FormatGroup("md2", frozenset({".md2"}))
MODEL_MD2LITE = FormatGroup("md2lite", frozenset({".md2lite"}))
MAP_BSP = FormatGroup("bsp", frozenset({".bsp"}))
MAP_ENT = FormatGroup("ent", frozenset({".ent"}))
MAP_BSPLITE = FormatGroup("bsplite", frozenset({".bsplite"}))
MAP_LIGHT = FormatGroup("light", frozenset({".light"}))
SND_SOURCE_WAV = FormatGroup("wav", frozenset({".wav"}))
SND_SOURCE_OGG = FormatGroup("ogg", frozenset({".ogg"}))
SND_ADPCM = FormatGroup("adpcm", frozenset({".adpcm"}))
VID_SOURCE_CIN = FormatGroup("cin", frozenset({".cin"}))
VID_ROQ = FormatGroup("roq", frozenset({".roq"}))

TEX_FORMAT_GROUPS = (Q2_NATIVE, TEX_SOURCE_WAL, TEX_SOURCE_PCX, TEX_SOURCE_TGA,
                     TEX_INTERMEDIATE, TEX_DREAMCAST_PVR, TEX_DREAMCAST_DT, TEX_PC_DDS,
                     MODEL_MD2, MODEL_MD2LITE, MAP_BSP)
SND_FORMAT_GROUPS = (Q2_NATIVE, SND_SOURCE_WAV, SND_SOURCE_OGG, SND_ADPCM)
VID_FORMAT_GROUPS = (Q2_NATIVE, VID_SOURCE_CIN, VID_ROQ)

TEX_COOK_SUBDIRS = ("textures", "pics", "sprites", "models", "players", "env")
SND_COOK_SUBDIRS = ("sound", "players")
VID_COOK_SUBDIR = "video"

MIRROR_AUDIO_SUBDIRS = ("sound", "music", "players")
MIRROR_VIDEO_SUBDIRS = ("video",)
MIRROR_MAP_SUBDIRS = ("maps",)

FLAG_TO_FORMAT = {
    "wal": TEX_SOURCE_WAL, "pcx": TEX_SOURCE_PCX, "tga": TEX_SOURCE_TGA,
    "png": TEX_INTERMEDIATE, "pvr": TEX_DREAMCAST_PVR, "dt": TEX_DREAMCAST_DT,
    "dxt": TEX_PC_DDS, "md2": MODEL_MD2, "md2lite": MODEL_MD2LITE,
    "bsp": MAP_BSP, "ent": MAP_ENT, "bsplite": MAP_BSPLITE, "light": MAP_LIGHT,
    "wav": SND_SOURCE_WAV, "ogg": SND_SOURCE_OGG, "adpcm": SND_ADPCM,
    "cin": VID_SOURCE_CIN, "roq": VID_ROQ, "q2": Q2_NATIVE,
}

BLOB_SHADOW_SUBDIRS = frozenset({"blob_shadow"})

SKIP_EXTS = frozenset({".py", ".sh", ".psd", ".xcf"})

PROTECTED_PATTERNS = [
    "pics/colormap.pcx",
    "pics/conchars.pcx",
    "pics/pop.lmp",
    "default.cfg",
    "maps.lst",
    "*8to16*",
]

ATLAS_FORMAT_PRIORITY = [".dds", ".pvr", ".png", ".tga", ".pcx"]
