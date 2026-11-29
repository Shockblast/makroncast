#!/usr/bin/env python3
"""Linter for .menu v2 files (sections, key = value, $cvar, row/wide).

Mirrors the C parser (src/client/menu/ui_script.c): naive // comments
(no quote awareness — a // inside quotes is cut by the engine too),
/* */ blocks, #ifdef nesting. Anything it flags would also misbehave
(or warn) at runtime, plus style checks the engine can't do.

Usage:
    ./mkdc lint-menu [file.menu ...]   (default: stuff/q2stuff/configs/*.menu)

Exit 0 when clean (warnings allowed), 1 on errors.
"""

import re
import shlex
import sys
from pathlib import Path

WIDGETS = {
    "action", "range", "toggle", "bitmap", "blank", "separator",
    "style", "values", "pairs", "field", "bind", "row", "wide", "col", "model",
    "models", "skins",
    "align", "_loadgame", "_savegame", "_strings",
}
# Minimum argc (command counted) mirrored from the C Parse_* guards.
ARITY = {
    "action": 3, "range": 5, "toggle": 3, "bitmap": 2,
    "values": 4, "pairs": 5, "field": 3, "bind": 3, "style": 2,
    "separator": 1, "blank": 1, "row": 1, "wide": 1, "col": 1, "align": 2, "model": 2,
    "models": 3, "skins": 3,
    "_loadgame": 2, "_savegame": 2, "_strings": 4,
}
V1_MENU = {"begin", "end", "title", "background", "banner", "plaque",
           "space", "item_h", "grid", "cell"}
V1_GLOBAL = {"begin", "end", "background", "color", "space", "item_h",
             "cursor", "font", "weapon"}
SETTINGS_MENU = {"grid", "flow", "origin", "item_h", "spacing_y", "val_x",
                 "char_w", "margin", "pad_x", "pad_y", "cursor",
                 "title", "background", "banner", "plaque"}
SETTINGS_GLOBAL = {"background", "color", "cursor", "item_h",
                   "spacing_y", "val_x", "char_w", "margin"}
LEGACY_WIDGET = {"loadgame": "_loadgame", "savegame": "_savegame",
                 "strings": "_strings"}
# 3rd token (index 2) is the cvar slot for these widgets.
CVAR_SLOT = {"range", "toggle", "values", "pairs", "models", "skins"}
CVAR_FIRST = {"model"}
GRID_ONLY = {"row", "wide", "col"}


def repo_root():
    here = Path(__file__).resolve()
    for parent in (here,) + tuple(here.parents):
        if (parent / "src").is_dir() and (parent / "stuff").is_dir():
            return parent
    return here.parents[4]


def note_nav_targets(cmd, toks, push_targets, load_targets, idx):
    """Collect pushmenu/menu_load targets from action/bitmap commands."""
    rest = toks[2:]
    if not rest:
        return
    first = " ".join(rest).split(";", 1)[0]
    try:
        parts = shlex.split(first, posix=True)
    except ValueError:
        parts = first.split()
    if len(parts) >= 2 and parts[0] == "pushmenu":
        push_targets.append((idx, parts[1]))
    elif len(parts) >= 2 and parts[0] == "menu_load":
        load_targets.append((idx, parts[1]))


def strip_comments(line, in_block):
    """Mirror the C parser: quote-aware // cut, /* */ can span lines."""
    if in_block:
        end = line.find("*/")
        if end < 0:
            return "", True
        line = line[end + 2:]
        in_block = False
    while "/*" in line:
        a, b = line.split("/*", 1)
        if "*/" in b:
            _, d = b.split("*/", 1)
            line = a + d
        else:
            line = a
            in_block = True
            break
    out, quote, i = [], None, 0
    while i < len(line):
        ch = line[i]
        if quote:
            out.append(ch)
            if ch == quote:
                quote = None
        elif ch in ("'", '"'):
            quote = ch
            out.append(ch)
        elif line.startswith("//", i):
            break
        else:
            out.append(ch)
        i += 1
    return "".join(out), in_block


def tokenize(line):
    """Quote-aware split (only for the linter's own arity checks)."""
    out, cur, quote = [], "", None
    for ch in line:
        if quote:
            cur += ch
            if ch == quote:
                quote = None
        elif ch in ("'", '"'):
            quote = ch
            cur += ch
        elif ch.isspace():
            if cur:
                out.append(cur)
                cur = ""
        else:
            cur += ch
    if cur:
        out.append(cur)
    return out


def lint_file(path):
    errors, warns = [], []
    pending = []
    push_targets = []
    load_targets = []
    sections = set()
    section, items, grid = None, 0, False
    ifdepth = 0
    in_block = False

    # Glyph geometry the C layout assumes (8px font): boxes narrower
    # than this overlap when scaled, so flag them at author time.
    GLYPH_PX = 8
    glob_spacing = {"item_h": 12, "spacing_y": 4, "char_w": 8}
    sec_spacing = {}
    sec_compact = set()

    def eff(sec, key):
        return sec_spacing.get(sec, {}).get(key, glob_spacing[key])

    def check_spacing(name, lineno, label):
        ih = eff(name, "item_h")
        sy = eff(name, "spacing_y")
        cw = eff(name, "char_w")
        if cw < GLYPH_PX:
            warns.append(
                f"{path}:{lineno}: {label} char_w={cw} < glyph {GLYPH_PX}: "
                f"chars overlap (advance {cw}*scale vs quad {GLYPH_PX}*scale)"
            )
        if name in sec_compact:
            if ih < GLYPH_PX:
                errors.append(
                    f"{path}:{lineno}: {label} compact + item_h={ih} < glyph {GLYPH_PX}: "
                    "rows overlap (compact drops spacing_y)"
                )
        elif ih + sy < GLYPH_PX:
            errors.append(
                f"{path}:{lineno}: {label} item_h={ih} + spacing_y={sy} < glyph {GLYPH_PX}: "
                "rows overlap"
            )
        elif ih < GLYPH_PX:
            warns.append(
                f"{path}:{lineno}: {label} item_h={ih} < glyph {GLYPH_PX}: "
                "relies on spacing_y gap; compact menus need item_h >= 8"
            )

    def close_section(lineno):
        if section is not None and section != "global" and items == 0:
            errors.append(f"{path}:{lineno}: section '[{section}]' has no widgets")
        if section is not None and section != "global":
            check_spacing(section, lineno, f"[{section}]")

    with open(path, encoding="utf-8", errors="replace") as f:
        lines = f.read().splitlines()
    for idx, raw in enumerate(lines, 1):
        line, in_block = strip_comments(raw, in_block)
        if not line.strip():
            continue

        toks = tokenize(line)
        if not toks:
            continue
        cmd = toks[0]
        if cmd.startswith("#"):
            if cmd == "#ifdef" or cmd == "#ifndef":
                ifdepth += 1
            elif cmd == "#else":
                if ifdepth == 0:
                    errors.append(f"{path}:{idx}: #else without #if")
            elif cmd == "#endif":
                if ifdepth == 0:
                    errors.append(f"{path}:{idx}: #endif without #if")
                else:
                    ifdepth -= 1
            elif cmd not in ("#else",):
                warns.append(f"{path}:{idx}: unknown preprocessor '{cmd}'")
            continue
        if cmd.startswith("["):
            if len(cmd) < 3 or not cmd.endswith("]"):
                errors.append(f"{path}:{idx}: malformed section '{cmd}'")
                continue
            close_section(idx)
            section, items, grid = cmd[1:-1], 0, False
            sections.add(section)
            if len(toks) > 1:
                warns.append(f"{path}:{idx}: trailing tokens after section")
            continue
        if len(toks) >= 3 and toks[1] == "=":
            key = cmd
            allowed = SETTINGS_MENU if section not in (None, "global") else SETTINGS_GLOBAL
            if key not in allowed:
                errors.append(f"{path}:{idx}: unknown setting '{key}'")
            if key == "grid" and section not in (None, "global"):
                grid = True
            if key in ("item_h", "spacing_y", "char_w"):
                try:
                    val = int(toks[2])
                except ValueError:
                    val = None
                if val is not None:
                    if section not in (None, "global"):
                        sec_spacing.setdefault(section, {})[key] = val
                    else:
                        glob_spacing[key] = val
            continue
        if section in (None, "global"):
            if cmd in WIDGETS:
                errors.append(f"{path}:{idx}: widget '{cmd}' outside any section")
            elif cmd in V1_GLOBAL or cmd in V1_MENU:
                errors.append(f"{path}:{idx}: '{cmd}' is v1 format (use key = ... or [section])")
            elif cmd not in ("",):
                errors.append(f"{path}:{idx}: unknown global command '{cmd}'")
            continue
        # inside a menu section
        if cmd in V1_MENU or cmd in (V1_GLOBAL - {"color", "cursor", "space", "item_h", "background"}):
            errors.append(f"{path}:{idx}: '{cmd}' is v1 format")
            continue
        if cmd in LEGACY_WIDGET:
            errors.append(f"{path}:{idx}: rename '{cmd}' to '_{cmd}'")
            continue
        if cmd in ("_loadgame", "_savegame", "_strings"):
            pending.append(cmd)
            items += 1
            continue
        if cmd not in WIDGETS:
            errors.append(f"{path}:{idx}: unknown menu command '{cmd}'")
            continue
        if len(toks) < ARITY.get(cmd, 1):
            errors.append(f"{path}:{idx}: '{cmd}' needs more arguments")
            continue
        if cmd in GRID_ONLY and not grid:
            warns.append(f"{path}:{idx}: '{cmd}' without grid in this menu")
        if cmd == "style" and "--compact" in toks and section not in (None, "global"):
            sec_compact.add(section)
        if cmd in CVAR_SLOT and len(toks) >= 3 and not toks[2].startswith("$"):
            warns.append(f"{path}:{idx}: cvar '{toks[2]}' without $ sigil (style)")
        if cmd in CVAR_FIRST and len(toks) >= 2 and not toks[1].startswith("$"):
            warns.append(f"{path}:{idx}: cvar '{toks[1]}' without $ sigil (style)")
        if cmd == "field" and len(toks) >= 2 and not toks[-1].startswith(("$", "--")):
            # last token is the cvar slot
            warns.append(f"{path}:{idx}: cvar '{toks[-1]}' without $ sigil (style)")
        if cmd in ("action", "bitmap"):
            note_nav_targets(cmd, toks, push_targets, load_targets, idx)
        items += 1
    if ifdepth > 0:
        errors.append(f"{path}:{ifdepth}: unclosed #if (depth {ifdepth})")
    close_section(len(lines) + 1)
    check_spacing(None, len(lines) + 1, "[global]")
    for lineno, target in push_targets:
        if target not in sections:
            errors.append(f"{path}:{lineno}: pushmenu '{target}' has no [{target}] in this file")
    cfgdir = Path(path).parent
    for lineno, target in load_targets:
        if not (cfgdir / target).exists():
            errors.append(f"{path}:{lineno}: menu_load '{target}' file not found")
    if pending:
        kinds = sorted(set(pending))
        warns.append(f"{path}: {len(pending)} internal widget(s) ({', '.join(kinds)}) with no backend yet (placeholder)")
    return errors, warns


def cmd_lint_menu(args):
    if args and args[0] in ("--help", "-h"):
        print("Usage: ./mkdc lint-menu [file.menu ...]")
        print("  Lint .menu v2 files (default: stuff/q2stuff/configs/*.menu).")
        print("  Exits 1 on errors, 0 with warnings only.")
        return
    root = repo_root()
    files = [Path(a) for a in args] if args else sorted((root / "stuff/q2stuff/configs").glob("*.menu"))
    all_errors, all_warns = [], []
    for path in files:
        e, w = lint_file(path)
        all_errors.extend(e)
        all_warns.extend(w)
    for w in all_warns:
        print(f"  warn: {w}")
    if all_errors:
        print(f"menu-lint: {len(all_errors)} error(s):")
        for e in all_errors:
            print(f"  {e}")
        sys.exit(1)
    print(f"menu-lint: OK ({len(files)} file(s), {len(all_warns)} warning(s))")


if __name__ == "__main__":
    cmd_lint_menu(sys.argv[1:])
