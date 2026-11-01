"""Read Makefile-side defaults from the project config.mk.

mkdc commands accept --snd to override the sound backend, but when the
flag is omitted the build must honor config.mk (SND_BACKEND := ...) —
not silently force aica. The Makefile can no longer see config.mk's
value because mkdc always passed an explicit SND_BACKEND on the CLI.

Single source: PROJECT_ROOT/config.mk, line `SND_BACKEND := off|aldc|aica`
(`=` / `?=` spellings also accepted, trailing comments stripped).
Missing file or missing/invalid value falls back to "aica" (the
Makefile `?=` default for Dreamcast).
"""

from __future__ import annotations

import re
from pathlib import Path

VALID_SNDS = ("off", "aldc", "aica")

_FALLBACK_SND = "aica"

_SND_RE = re.compile(r"^\s*SND_BACKEND\s*[:?+]?=\s*([A-Za-z0-9_]+)")


def default_snd(project_root: Path) -> str:
    """Return the configured SND_BACKEND, or "aica" when unset/invalid."""
    try:
        text = (project_root / "config.mk").read_text()
    except OSError:
        return _FALLBACK_SND
    for line in text.splitlines():
        line = line.split("#", 1)[0]
        m = _SND_RE.match(line)
        if m:
            snd = m.group(1).strip().lower()
            if snd in VALID_SNDS:
                return snd
            break
    return _FALLBACK_SND
