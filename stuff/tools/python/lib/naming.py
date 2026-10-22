"""Single source of truth for Dreamcast game binary names.

Matrix: renderer (gldc|pvr) x sound (aldc|aica|off) x mode (debug|release).

`aldc` keeps the legacy suffix-less names so the launcher, the CDI flows
and the minimal-tree whitelist keep working untouched; `aica`/`off`
append their suffix so every variant coexists in build/ and the mirror.

The Makefile mirrors this rule with SND_SUFFIX (see its comment); keep
both in sync — a mismatch silently syncs/links the wrong binary.
"""

GAME_PREFIX = "makroncast_dc"

RENDS = ("gldc", "pvr")
SNDS = ("aldc", "aica", "off")

_SND_SUFFIX = {
    "aldc": "",
    "aica": "_aica",
    "off": "_off",
}


def _check(rend: str, snd: str, type_: str):
    if rend not in RENDS:
        raise ValueError(f"rend must be {'|'.join(RENDS)}, got '{rend}'")
    if snd not in SNDS:
        raise ValueError(f"snd must be {'|'.join(SNDS)}, got '{snd}'")
    if type_ not in ("debug", "release"):
        raise ValueError(f"type must be debug|release, got '{type_}'")


def dc_stem(rend: str, snd: str = "aldc", type_: str = "debug") -> str:
    """makroncast_dc_{rend}[_aica|_off]_{type} (no extension)."""
    _check(rend, snd, type_)
    return f"{GAME_PREFIX}_{rend}{_SND_SUFFIX[snd]}_{type_}"


def dc_bin(rend: str, snd: str = "aldc", type_: str = "debug") -> str:
    """Mirror-ready .bin filename."""
    return dc_stem(rend, snd, type_) + ".bin"


def dc_elf(rend: str, snd: str = "aldc", type_: str = "debug") -> str:
    """build/-ready .elf filename (direct-boot 1ST_READ.BIN source)."""
    return dc_stem(rend, snd, type_) + ".elf"


def dc_matrix(rends=RENDS, snds=("aldc", "aica"), types=("debug", "release")):
    """Default build matrix: both renderers x aldc+aica x both modes."""
    return [(r, s, t) for t in types for r in rends for s in snds]


def direct_cdi_name(minimal: bool, rend: str, snd: str = "aldc", type_: str = "debug") -> str:
    """Direct-boot CDI filename (never collides with launcher CDIs)."""
    _check(rend, snd, type_)
    rel = "" if type_ == "debug" else "_release"
    base = f"{GAME_PREFIX}_{rend}{_SND_SUFFIX[snd]}{rel}"
    if minimal:
        base = f"{GAME_PREFIX}_min_{rend}{_SND_SUFFIX[snd]}{rel}"
    return base + ".cdi"
