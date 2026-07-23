# Scripts Refactor Plan

## 1. Rename `--png-conv` → `--png`

### Files to modify

| File | Change |
|------|--------|
| `makroncast.py` | `tex_fmts` tuple: `("--png-conv", ...)` → `("--png", ...)` |
| `makroncast.py` | Flags dict: `"png_conv": "--png-conv" in args` → `"png": "--png" in args` |
| `makroncast.py` | Help text |
| `assets_tex.py` | `cmd_cook_tex()`: param `png_conv` → `png` |
| `assets_tex.py` | `main()`: argument parser |
| `build.py` | `cmd_build()`: `"png_conv": True` → `"png": True` |

---

## 2. Add `--remove` to `cook --png`

**Behavior**: When `--remove` is combined with `--png`, delete existing `.png` files in the staging area instead of converting.

`cook --png` → convert WAL/PCX/TGA → PNG
`cook --png --remove` → no conversion, only delete existing PNGs

### Files to modify

| File | Change |
|------|--------|
| `makroncast.py` | `_cmd_cook()`: detect `--remove` when `is_tex`, call removal function |
| `assets_tex.py` | New function `_remove_pngs(staging_dir)` |

---

## 3. Create `lib/report.py` — Unified Conversion Reporting

Standard format for all conversion output:

**Per file:**
```
  textures/wall_01.wal | WAL 2.1K → PNG 1.0K | -1.1K (52%)
```

**Error:**
```
  textures/bad_wall.wal | FAIL: error message
```

**Summary:**
```
Total: 15 WAL → PNG | 304.5K → 152.2K | -152.3K (50%)
```

### Helpers

```python
def conv_line(rel_path, src_ext, src_size, dst_ext, dst_size) → str
def conv_error(rel_path, src_ext, msg) → str
def conv_summary(src_ext, dst_ext, total_src, total_dst, count) → str
def human_size(bytes) → str   # 1523 → "1.5K"
```

---

## 4. Standardize Converter Libraries

Convert all `lib/` converters to a **uniform contract**:

### New contract for each converter

```python
def convert_single(src, dst, **kwargs) -> dict:
    """Returns {'ok': bool, 'rel': str, 'src_size': int, 'dst_size': int}"""

def batch_convert(input_dir, output_dir, **kwargs) -> dict:
    """Returns {'ok': int, 'fail': int, 'items': [dict...], 'total_src': int, 'total_dst': int}"""
```

### Library changes

| File | Changes |
|------|---------|
| `lib/wal2png.py` | Uniform signatures, use `report.*` for output, `Pool.imap` (ordered) |
| `lib/pcx2png.py` | Same |
| `lib/tga2png.py` | Same |
| `lib/pvrconv.py` | Same (already has structured return, update format) |
| `lib/wav2adpcm.py` | **DELETE** — dead code, fully replaced by `assets_snd.py` |

### Remove `multiprocessing.Pool.imap_unordered` from libs

Replace with `Pool.imap` (preserves task order) so output is deterministic.

---

## 5. Standardize Orchestrator Reports

Update each `assets_*.py` to aggregate stats from the libraries and call `report.conv_summary()`.

| File | Conversion | Summary line |
|------|-----------|--------------|
| `assets_tex.py` | WAL→PNG, PCX→PNG, TGA→PNG, PNG→PVR, PNG→DDS | Per subdir summary |
| `assets_snd.py` | WAV→ADPCM, OGG→ADPCM | Per type summary |
| `assets_vid.py` | CIN→RoQ | Total summary |
| `assets_md2.py` | MD2→MD2LITE | Already has good summary, unify format |
| `assets_bsp.py` | BSP→BSPLITE | Already has good summary, unify format |

---

## 6. Create `lib/batch_flags.py` — Declarative Flag Parser

Centralize all flag definitions and parsing logic into a single module.

### Why

- Eliminates ~100 lines of manual `"--flag" in args` boilerplate across the codebase
- Provides auto-generated help for all commands
- Validates flags at parse time (no silent ignores)
- Flags are defined once, used everywhere

### Design

```python
@dataclass
class FlagDef:
    name: str              # "--pvr" (long) or "-j" (short)
    type: str = "bool"     # "bool", "value", "flag"
    group: str | None = None  # "tex", "snd", "vid", ...
    desc: str = ""         # For auto-help

class ParsedCommand:
    group: str | None      # Detected format group
    flags: dict            # All parsed flags (bool or string values)
    args: list[str]        # Remaining positional args
    errors: list[str]      # Parse errors
```

### Usage

```python
# Before
tex_fmts = ("--png", "--pvr", "--dxt", "--dt")
is_tex = any(f in args for f in tex_fmts)
flags = {"png": "--png" in args, "pvr": "--pvr" in args}
j = _flag_value(args, "--jobs") or _flag_value(args, "-j")

# After
parsed = batch_flags.parse("cook", args)
# parsed.group → "tex"
# parsed.flags → {"jobs": 4}
# Auto-help on error or --help
```

### Scope

| File | Change |
|------|--------|
| `lib/batch_flags.py` | **New** — declarative flag parser + definitions |
| `makroncast.py` | `_cmd_cook()`, `_cmd_sync()` simplified |
| `build.py` | Could use for flag parsing |
| `run.py` | Could use for flag parsing |

---

## Implementation Order

```
Phase 1 — Foundation (no external impact)
  1a. lib/report.py        (new)
  1b. lib/batch_flags.py   (new)

Phase 2 — Library Standardization (lib/*.py)
  2a. lib/wal2png.py
  2b. lib/pcx2png.py
  2c. lib/tga2png.py
  2d. lib/pvrconv.py
  2e. lib/wav2adpcm.py     (DELETE)

Phase 3 — Orchestrator Updates (assets_*.py)
  3a. assets_tex.py        (rename --png, add --remove, unify reports)
  3b. assets_snd.py        (unify reports)
  3c. assets_vid.py        (unify reports)
  3d. assets_md2.py        (unify reports)
  3e. assets_bsp.py        (unify reports)

Phase 4 — CLI + Build
  4a. makroncast.py        (use batch_flags, rename --png, wire --remove)
  4b. build.py             (rename --png)

Phase 5 — Cleanup
  5a. Update IA/makroncast.md if needed
  5b. Test all conversion commands
```
