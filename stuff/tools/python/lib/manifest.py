"""Manifest parsing and path matching shared by the asset tools.

Both `unused_assets.txt` (blacklist) and `minimum.txt` (whitelist) use the
same pattern language:

    path/          -> match an entire directory (the directory itself + contents)
    path/file      -> match a specific file
    *.ext          -> match all files with an extension
    prefix*.ext    -> glob by name + extension
    !path          -> exclude from the surrounding pattern (must come after it)

`parse_manifest` returns a list of (pattern, is_exclude) tuples in file
order; `matches` decides whether a relative path satisfies a pattern.
"""

import fnmatch


def parse_manifest(path):
    """Read a manifest file into an ordered list of (pattern, is_exclude)."""
    patterns = []
    with open(path) as fh:
        for line in fh:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            if line.startswith("!"):
                patterns.append((line[1:], True))
            else:
                patterns.append((line, False))
    return patterns


def matches(pattern: str, rel_path: str) -> bool:
    """Return True when rel_path matches a single manifest pattern.

    Case-insensitive: source PAKs/dirs may carry upper-case names (e.g.
    D_DDTBLU.ogg) while staging/cooking lowercases everything to match the
    Dreamcast filesystem.
    """
    rel_path = rel_path.replace("\\", "/").lower()
    pat = pattern.replace("\\", "/").lower()
    if pat.endswith("/"):
        return rel_path.startswith(pat) or rel_path == pat.rstrip("/")
    return fnmatch.fnmatchcase(rel_path, pat)


def classify(patterns, rel_path: str):
    """Return 'include', 'exclude' or None for a path across an ordered list.

    Includes win in blacklist mode; excludes win in whitelist mode. The
    caller chooses which matters by how it iterates, but this keeps the
    matching rules in one place.
    """
    included = False
    for pat, is_exclude in patterns:
        if matches(pat, rel_path):
            if is_exclude:
                return "exclude"
            included = True
    return "include" if included else None