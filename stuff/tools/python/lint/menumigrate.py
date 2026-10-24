#!/usr/bin/env python3
"""One-shot v1 -> v2 .menu migrator (already applied, kept for reference).

v1: begin/end, positional settings (space/item_h/title/...), bare cvars.
v2: [sections], key = value, $cvar sigil, row/wide (no cell/begin/end).

Not part of the build. Usage:
    python3 menumigrate.py baseq2/mkdc.menu baseq2/mkdc_dev.menu
Run from the repo root, then review the diff line by line.
Idempotent on v2 files except it re-emits (no-op if no v1 constructs left).
"""

import re
import sys


def migrate(path):
    out = []
    for raw in open(path).read().splitlines():
        s = raw.strip()
        # comments, preprocessor, empty: keep byte-for-byte
        if (not s or s.startswith("//") or s.startswith("#")
                or s.startswith("/*") or s.startswith("*/")
                or s.startswith("*")):
            out.append(raw)
            continue
        m = re.match(r"^(\s*)(\S+)(.*)$", raw)
        assert m
        ind, cmd, rest = m.group(1), m.group(2), m.group(3)
        if cmd in ("grid", "item_h", "spacing_y", "val_x", "char_w",
                   "title", "background", "banner", "plaque", "cursor",
                   "color") and rest.lstrip().startswith("="):
            out.append(raw)  # already v2
            continue
        if cmd == "begin":
            t = rest.split()
            out.append(f"{ind}[{t[0]}]" if t else raw)
            continue
        if cmd == "end" and not rest.strip():
            continue  # sections need no terminator
        if cmd in ("font", "weapon"):
            out.append(f"{ind}// v2: dropped dead '{cmd}' (no reader)")
            continue
        if cmd == "space":
            t = rest.split()
            mm = {"x": "val_x", "y": "spacing_y",
                  "char": "char_w"}.get(t[0] if t else "")
            if mm and len(t) >= 2:
                out.append(f"{ind}{mm} = {t[1]}")
                continue
            out.append(raw)
            continue
        if cmd == "item_h" and rest.strip():
            out.append(f"{ind}item_h ={rest}")
            continue
        if cmd in ("background", "title", "banner") and rest.strip():
            out.append(f"{ind}{cmd} ={rest}")
            continue
        if cmd == "plaque" and rest.strip():
            out.append(f"{ind}plaque ={rest}")
            continue
        if cmd == "grid" and rest.strip():
            out.append(f"{ind}grid ={rest}")
            continue
        if cmd == "color":
            t = rest.split()
            if len(t) >= 2:
                out.append(f"{ind}color = {t[0]} {t[1]}")
                continue
            out.append(raw)
            continue
        if cmd == "cursor" and rest.strip():
            out.append(f"{ind}cursor ={rest}")
            continue
        if cmd == "cell":
            out.append(f"{ind}// v2 TODO: '{s}' -> row/wide")
            continue
        if cmd in ("range", "toggle", "values", "pairs"):
            # $ before the cvar (3rd token, quote-aware)
            out.append(re.sub(
                r'^(\s*(?:range|toggle|values|pairs)\s+'
                r'(?:"[^"]*"|\S+)\s+)(\$?\S+)',
                lambda m: m.group(1) + (m.group(2)
                                        if m.group(2).startswith("$")
                                        else "$" + m.group(2)),
                raw, count=1))
            continue
        if cmd == "field":
            # drop unsupported --center/--integer, $ the cvar (last token)
            r2 = re.sub(r"\s+--(center|integer)\b", "", rest)
            r2 = re.sub(r"(\S+)\s*$",
                        lambda m: m.group(1)
                        if m.group(1).startswith(("$", "--"))
                        else "$" + m.group(1),
                        r2, count=1)
            out.append(f"{ind}field{r2}")
            continue
        out.append(raw)
    return "\n".join(out) + "\n"


for f in sys.argv[1:]:
    text = migrate(f)
    open(f, "w").write(text)
    print("migrated", f)
