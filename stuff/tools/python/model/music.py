"""Music soundtrack selection helpers (SND_MUSIC_SKIP)."""

from __future__ import annotations

import fnmatch

import config


def is_music_skipped(rel_or_name: str) -> bool:
    """True when a music file matches config.cfg.SND_MUSIC_SKIP.

    Patterns are case-insensitive globs matched against the basename (e.g.
    ``track64.*``) or, when they contain a slash, against the path inside
    music/ (e.g. ``n64/track64.*``). rel_or_name may be a bare filename or a
    path like ``music/track64.ogg``.
    """
    patterns = getattr(config.cfg, "SND_MUSIC_SKIP", ()) or ()
    if not patterns:
        return False

    rel = rel_or_name.replace("\\", "/").lower()
    name = rel.rsplit("/", 1)[-1]
    idx = rel.find("music/")
    music_rel = rel[idx + len("music/"):] if idx >= 0 else rel

    for raw in patterns:
        pat = str(raw).strip().lower()
        if not pat:
            continue
        if "/" in pat:
            if fnmatch.fnmatch(music_rel, pat) or fnmatch.fnmatch(rel, pat):
                return True
        elif fnmatch.fnmatch(name, pat):
            return True
    return False
