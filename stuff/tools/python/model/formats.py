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
TEX_PC_DDS = FormatGroup("dxt", frozenset({".dds"}))
MODEL_MD2 = FormatGroup("md2", frozenset({".md2", ".glowmask"}))
MODEL_MCMD2 = FormatGroup("mcmd2", frozenset({".mcmd2", ".glowmask"}))
MODEL_SP2 = FormatGroup("sp2", frozenset({".sp2"}))
MAP_BSP = FormatGroup("bsp", frozenset({".bsp"}))
MAP_ENT = FormatGroup("ent", frozenset({".ent"}))
MAP_MCBSP = FormatGroup("mcbsp", frozenset({".mcbsp"}))
MAP_FLARE = FormatGroup("flare", frozenset({".flare"}))
SND_SOURCE_WAV = FormatGroup("wav", frozenset({".wav"}))
SND_SOURCE_OGG = FormatGroup("ogg", frozenset({".ogg"}))
SND_ADPCM = FormatGroup("adpcm", frozenset({".adpcm"}))
VID_SOURCE_CIN = FormatGroup("cin", frozenset({".cin"}))
VID_ROQ = FormatGroup("roq", frozenset({".roq"}))

TEX_FORMAT_GROUPS = (Q2_NATIVE, TEX_SOURCE_WAL, TEX_SOURCE_PCX, TEX_SOURCE_TGA,
                     TEX_INTERMEDIATE, TEX_DREAMCAST_PVR, TEX_PC_DDS,
                     MODEL_MD2, MODEL_MCMD2, MODEL_SP2, MAP_BSP)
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
    "png": TEX_INTERMEDIATE, "pvr": TEX_DREAMCAST_PVR,
    "dxt": TEX_PC_DDS, "md2": MODEL_MD2, "mcmd2": MODEL_MCMD2, "sp2": MODEL_SP2,
    "bsp": MAP_BSP, "ent": MAP_ENT,
    "mcbsp": MAP_MCBSP, "flare": MAP_FLARE, "flares": MAP_FLARE,
    "wav": SND_SOURCE_WAV, "ogg": SND_SOURCE_OGG, "adpcm": SND_ADPCM,
    "cin": VID_SOURCE_CIN, "roq": VID_ROQ, "q2": Q2_NATIVE,
}

BLOB_SHADOW_SUBDIRS = frozenset({"blob_shadow"})

# Flare/lens glow sprites: any file under sprites/ whose basename starts
# with this prefix cooks to TEX_FMT_FLARE (argb4444, smooth alpha) instead
# of the directory default. Future variants (f_flare1, f_lens1, ...) are
# picked up automatically, no cook changes needed.
FLARE_TEX_PREFIX = "f_"


def is_flare_sprite(path: str) -> bool:
    parts = PurePosixPath(path.replace("\\", "/")).parts
    return "sprites" in parts and PurePosixPath(path).name.startswith(FLARE_TEX_PREFIX)


def is_blob_shadow(path: str) -> bool:
    parts = PurePosixPath(path.replace("\\", "/")).parts
    return any(sd in parts for sd in BLOB_SHADOW_SUBDIRS)

# Pics excluded from the UI atlas (atlas_pack.py --preset menu). These are
# loaded loose at runtime (palette/font/menu backgrounds/inventory/screens)
# and must ship alongside the atlas textures. Shared by cook/atlas_pack and
# the sync pics resolver so the two cannot drift.
STANDALONE_PICS = frozenset({
    "quit", "conback", "victory", "colormap", "inventory", "conchars", "help",
})

# Animated VMU save icon frames: cook/vmuicon.py restyles the menu cursor
# PNGs (VMU_ICON_SRC_PICS) into raw .vmi frames shipped loose on DC so
# fs_vmu.c builds the VMS header at runtime without embedding bitmaps in
# the executable.
VMU_ICON_SRC_PICS = ("m_cursor0", "m_cursor2", "m_cursor5")
VMU_ICON_PICS = ("vmu_save_icon0", "vmu_save_icon1", "vmu_save_icon2")
VMU_ICON_EXT = ".vmi"
VMU_ICON_SIZE = 32

# VMU LCD screen icons: 1bpp raw bitmaps in .lcd files, each with an
# 8-byte header: magic "VLCD" + u16 LE width + u16 LE height, followed by
# height rows of ceil(width/8) bytes (row-major, MSB-left, top-left
# origin, 1 = lit pixel). cook/vmuicon.py resizes curated sources from
# stuff/q2stuff/vmu_icons/ into pics/<out><ext>; shipped loose on DC and
# loaded on demand (never embedded in the executable).
#   VMU_LCD_ICONS        static icons fit/centered in the 48x32 screen
#   VMU_LCD_SCROLL_ICONS wide strips scrolled horizontally (UV wrap) on
#                         the 48x32 screen, with VMU_LCD_SCROLL_GAP blank
#                         columns before the next repeat (q2logo is the
#                         default idle animation)
VMU_LCD_MAGIC = b"VLCD"
VMU_LCD_HEADER_BYTES = 8
VMU_LCD_W = 48
VMU_LCD_H = 32
VMU_LCD_BYTES = (VMU_LCD_W // 8) * VMU_LCD_H
VMU_LCD_EXT = ".lcd"
VMU_LCD_ICONS = (
    # (stuff/q2stuff/vmu_icons source stem, pics output stem)
    ("idlogo", "vmu_idlogo"),
)
VMU_LCD_SCROLL_ICONS = (
    ("q2logo", "vmu_q2logo"),
)
VMU_LCD_SCROLL_GAP = 16

# Gameplay/demo VMU LCD animation: every m_cursor frame packed side by
# side (48x32 each) into one .lcd atlas (pics/vmu_cursor.lcd); shown while
# a gameplay/demo session is active and visible. The q2logo scrolling
# strip (VMU_LCD_SCROLL_ICONS) is the default animation when no gameplay
# screen (or static idlog icon) is active.
VMU_LCD_CURSOR_SRC_PREFIX = "m_cursor"
VMU_LCD_CURSOR_FRAMES = 15
VMU_LCD_CURSOR_OUT = "vmu_cursor"
VMU_LCD_ALL = (VMU_LCD_ICONS + VMU_LCD_SCROLL_ICONS
               + ((None, VMU_LCD_CURSOR_OUT),))

SKIP_EXTS = frozenset({".py", ".sh", ".psd", ".xcf"})

PROTECTED_PATTERNS = [
    "pics/colormap.pcx",
    "pics/conchars.pcx",
    "pics/pop.lmp",
    "default.cfg",
    "maps.lst",
    "*8to16*",
    "models/objects/blob_shadow/*",
]

ATLAS_FORMAT_PRIORITY = [".dds", ".pvr", ".png", ".tga", ".pcx"]
