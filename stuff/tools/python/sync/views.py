"""Canonical sync views: what ships to each target (dc / pc).

Sync is product-based, not extension-based: every logical asset family
resolves to a single preferred artifact per view, matching how the
engine loads it:

  models : <base>.md2 by default; with --mcmd2 <base>.mcmd2 if present,
           else <base>.md2 (+ .glowmask sidecar)
  maps   : <map>.mcbsp if present, else <map>.bsp (never both) +
           original demos (demos/*.dm2 -> baseq2/demos/)
  flares : compiled <map>.flare everywhere; curated <map>.json only on PC
           (editor source); <map>.fusemap.json only via an explicit dev flag
  pics   : atlas textures declared in ui_atlas.def + STANDALONE_PICS +
           metadata; never the loose per-pic copies already inside the atlas
  textures: one cooked format per view (pvr on DC, dds on PC), excluding pics
  audio  : adpcm on DC; wav+ogg sources + adpcm music on PC
           (both backends play music from .adpcm only; .ogg is source/reference)
  video  : roq on both

`sync`, `build` and the from-sources CDI stage all consume these views so
there is a single definition of the DC/PC asset set.
"""

from dataclasses import dataclass

from model.formats import (
    STANDALONE_PICS, VMU_ICON_PICS, VMU_ICON_EXT,
    VMU_LCD_ALL, VMU_LCD_EXT,
)

DEFAULT_VIEW = "dc"

# Public logical groups accepted by `sync --only` (comma-separated).
SYNC_GROUPS = (
    "textures",
    "pics",
    "models",
    "maps",
    "audio",
    "video",
    "core",
    "cfg",
    "bench",
)

# Execution order: bench runs after maps so it can re-evaluate bench maps
# from q2stuff/benchmaps and correct a stale/unbaked product.
SYNC_GROUP_ORDER = (
    "textures",
    "pics",
    "models",
    "maps",
    "audio",
    "video",
    "core",
    "cfg",
    "bench",
)

PICS_METADATA = ("ui_atlas.def", "16to8.dat", "pop.lmp")
ATLAS_DEF = "ui_atlas.def"
FUSEMAP_JSON_SUFFIX = ".fusemap.json"


@dataclass(frozen=True)
class ViewSpec:
    name: str
    texture_ext: str
    audio_exts: tuple[str, ...]
    video_exts: tuple[str, ...] = (".roq",)
    model_order: tuple[str, ...] = (".md2",)
    map_order: tuple[str, ...] = (".mcbsp", ".bsp")
    flare_json: bool = False
    lowercase: bool = True


DC_VIEW = ViewSpec(
    name="dc",
    texture_ext=".pvr",
    audio_exts=(".adpcm",),
    video_exts=(".roq",),
    flare_json=False,
)

PC_VIEW = ViewSpec(
    name="pc",
    texture_ext=".dds",
    audio_exts=(".wav", ".ogg"),
    video_exts=(".roq",),
    flare_json=True,
)

VIEWS = {
    "dc": DC_VIEW,
    "pc": PC_VIEW,
}


def get_view(name: str) -> ViewSpec:
    key = (name or DEFAULT_VIEW).strip().lower()
    if key not in VIEWS:
        raise ValueError(f"unknown sync view '{name}' (expected: {', '.join(VIEWS)})")
    return VIEWS[key]


def other_view(view: ViewSpec) -> ViewSpec:
    """The opposite platform view (used by --prune-other)."""
    return PC_VIEW if view.name == "dc" else DC_VIEW


def parse_only(value) -> tuple[str, ...]:
    """Parse a comma-separated --only group list into an ordered tuple."""
    if value is None:
        return SYNC_GROUP_ORDER
    if isinstance(value, (set, list, tuple)):
        items = [str(v) for v in value]
    else:
        items = str(value).split(",")
    selected = []
    for raw in items:
        name = raw.strip().lower()
        if not name:
            continue
        if name == "all":
            return SYNC_GROUP_ORDER
        if name not in SYNC_GROUPS:
            raise ValueError(
                f"unknown sync group '{name}' (expected: {', '.join(SYNC_GROUPS)})"
            )
        if name not in selected:
            selected.append(name)
    if not selected:
        return SYNC_GROUP_ORDER
    return tuple(g for g in SYNC_GROUP_ORDER if g in selected)


__all__ = [
    "DEFAULT_VIEW", "SYNC_GROUPS", "SYNC_GROUP_ORDER", "PICS_METADATA",
    "ATLAS_DEF", "FUSEMAP_JSON_SUFFIX", "STANDALONE_PICS",
    "VMU_ICON_PICS", "VMU_ICON_EXT", "VMU_LCD_ALL", "VMU_LCD_EXT", "ViewSpec",
    "DC_VIEW", "PC_VIEW", "VIEWS", "get_view", "other_view", "parse_only",
]
