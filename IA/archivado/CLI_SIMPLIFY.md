# CLI Simplification Plan

## Current Problem

Flags `--tex`, `--snd`, `--vid` are redundant. Format flags (`--pvr`, `--dxt`, `--adpcm`, `--roq`)
already imply which subsystem they belong to. `--q2` is a blunt tool that copies/removes critical
engine files (colormap.pcx, conchars.pcx).

---

## Changes Made (✅ implemented)

| Change | Status | Details |
|---|---|---|
| `--sfx` → `--wav` | ✅ | En cook y sync |
| `--ost` → `--ogg` | ✅ | En cook y sync |
| `--cin` en sync | ✅ | Copia/elimina .cin |
| `--bsp` | ✅ | Copia/elimina .bsp + .ent |
| `--core` | ✅ | 4 archivos: default.cfg, maps.lst, colormap.pcx, conchars.pcx |
| Auto-inyección `--core` | ✅ | En explicit mode copy (no en remove ni manifest) |
| Auto-mapping flags→subcomandos | ✅ | `--wal` → `--tex`, `--wav` → `--snd`, etc. |
| `_ext_set_for_flags()` | ✅ | Soporta wal, tga, bsp, wav, ogg, cin, png, dxt, adpcm, roq, md2 |

---

## Changes Pending (❌ not implemented)

### Remove redundant flags from CLI

| Flag | Reason | Target file |
|---|---|---|
| `--tex` | Implied by format flags | `assets_sync.py` argparse |
| `--snd` | Implied by format flags | `assets_sync.py` argparse |
| `--vid` | Implied by format flags | `assets_sync.py` argparse |
| `--q2` | Too blunt, copies engine files | `assets_sync.py` + `makroncast.py` |

### Remove manifest mode

The `--manifest` flag and `dev_assets.txt`/`release_assets.txt` are redundant
with explicit format flags. Remove:

- `dev_assets.txt`
- `release_assets.txt`
- `_sync_from_manifest()` in `assets_sync.py`
- `--manifest` flag from argparse
- Manifest mode branch in `cmd_sync()`

Users use format flags directly: `sync --wal --bsp --md2`. `--core` auto-injects
engine-critical files. `--cfg` and `--bench` cover configs and benchmarks.

### Add missing format flag

| Flag | Ext | Subsystem | Purpose |
|---|---|---|---|
| `--pcx` | `.pcx` | textures | pics, sprites, models |

### Protected files in `_remove_from_mirror`

Files that `--remove` should never delete:

```
pics/colormap.pcx
pics/conchars.pcx
default.cfg
maps.lst
*8to16*
*pop*
```

---

## CLI After Changes

### Cook

```bash
cook --png-conv           WAL/PCX/TGA → PNG
cook --pvr                PNG → PVR VQ (DC)
cook --dxt                PNG → DDS DXT (PC)
cook --adpcm              WAV + OGG → ADPCM 4-bit
cook --adpcm --wav        Only SFX → ADPCM
cook --adpcm --ogg        Only OST → ADPCM
cook --roq                CIN → RoQ
cook --lower-case         Lowercase staging directory
```

No flags are positional. Combine any: `cook --png-conv --pvr --dxt`

### Sync

```bash
# Core files (auto-injected, also usable explicitly)
sync --core               Copy essential engine files
sync --core --remove      Remove core files (explicit opt-in)

# Individual formats (imply subsystem, --tex/--snd/--vid hidden)
sync --wal                Copy only .wal files
sync --pcx                Copy only .pcx files
sync --tga                Copy only .tga files
sync --bsp                Copy only .bsp maps
sync --md2                Copy only .md2 models
sync --wav                Copy only .wav SFX
sync --ogg                Copy only .ogg OST
sync --cin                Copy only .cin videos

# Converted formats
sync --png                Copy intermediate PNGs
sync --dxt                Copy DDS (PC textures)
sync --adpcm              Copy ADPCM audio
sync --roq                Copy RoQ videos

# Combined examples
sync --wal --bsp --md2             # All game assets (auto-injects core)
sync --png --dxt                   # PC-ready textures
sync --adpcm --wav                 # Only converted SFX
sync --wal --remove                # Remove .wal files safely (core protected)
sync --core --remove               # Explicitly remove core files

# Other
sync --cfg                Inject configs from stuff/configs/
sync --bench              Copy benchmark maps
sync --manifest PATH      Custom manifest (ignores format flags)
sync --lowercase          Lowercase mirror
sync --type debug|release Target mirror
```

### Auto-injected `--core`

Every `sync --tex/snd/vid/cfg/bench` (explicit mode) automatically copies core
files after the requested formats. `--sync --manifest` mode does NOT auto-inject
yet (pending).

---

## Implementation Order (pending items)

1. **Remove manifest mode**: Delete `dev_assets.txt`, `release_assets.txt`,
   `_sync_from_manifest()`, `--manifest` flag. Simplify `cmd_sync()` to always
   use explicit mode (format flags).
2. **`_remove_from_mirror`**: Add protected file list (`colormap.pcx`, `conchars.pcx`,
   `default.cfg`, `maps.lst`, `*8to16*`, `*pop*`).
3. **Remove `--tex`/`--snd`/`--vid`/`--q2`** from argparse help (keep internal).
4. **Add `--pcx`** as a format flag.
5. **Update help text** in `makroncast.py` and `assets_sync.py`.
