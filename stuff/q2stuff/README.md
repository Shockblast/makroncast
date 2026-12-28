# q2stuff

Curated source assets and settings that are not extracted from the base game
data. This directory is **not** a runtime mirror: its contents feed the toolchain
(`unpack`, `cook`, `sync`, `lint-menu`) and reach the game only through the
normal cooked/staged pipeline.

Cookable inputs are staged into `gamedata/assets/` at unpack completion and at
cook start, before atlas and texture conversion. Configs, bench maps and map
fixes stay in their own phases.

## Contents

| Path | Contents | Pipeline role |
|---|---|---|
| `benchmaps/` | Benchmark maps in `maps/*.bsp` (dev maps, not shipped) and their sources in `raw/*.map` | `sync --only bench` |
| `blob_shadow/` | Simplified blob shadow model (`tris.md2`) and skin (`skin.pcx`/`skin.png`), created for Makroncast | Staged to `models/objects/blob_shadow/`; used by `r_shadows` blob mode |
| `configs/` | Production and development menus/configs (`mkdc.menu`, `mkdc_dev.menu`, `mkq2.cfg`, `editor.cfg`, `weapons.cfg`) | `sync --only cfg`; linted by `./mkdc lint-menu` |
| `crosshair/` | Crosshair model (`tris.md2`, `skin.pcx`), original from Yamagi Quake II | Staged to `models/crosshair/` |
| `flares/` | Flare/lens sprites (`sprites/`) and per-map flare definitions (`maps/*.json`) | `cook --flares`; see [flares/README.md](flares/README.md) for format and credits |
| `glow/` | `glow.zip`, a maximal-deflate archive of glow assets extracted from 4Luke's baseq2 PAK ([Quake 2 Glows](https://www.moddb.com/addons/quake-2-glows)) | Extracted at root of staging (path layout preserved); see [glow.zip changelog](#glowzip-changelog) |
| `mapfixes/` | Map entity lump fixes, originally from Yamagi Quake with Makroncast-specific modifications (e.g. `city3`, `power2`; `baseq2/`, `juggernaut/` live, `rogue/`, `xatrix/` pending) | Read directly by `cook --mcbsp`; see [mapfixes/README.md](mapfixes/README.md). Raw `.ent` files are never shipped |
| `quake_sound/` | Pre-cooked pieces of the original Quake `world/quake.wav` (`quake_{start,mid,end}.wav`), prepared to make engine playback lighter | Staged to `sound/world/` and cooked into the audio group |
| `spinner2/` | Spinner key item art and model, created in Makroncast to fix a problem in `city2` and `city3` involving VMU saves and the key itself | Materialized by `cook.spinner2` into the spinner model and item icon |
| `vmu_icons/` | Curated VMU screen icon sources (`idlogo.png`, `q2logo.png`, both id Software marks included for convenience; see [vmu_icons/README.md](vmu_icons/README.md)) | Read directly by `cook/vmuicon.py` into loose 1bpp `pics/*.lcd` (loaded on demand, not embedded): `idlogo.png` is the 48x32 VMU LCD icon shown during `idlog.roq`; `q2logo.png` becomes a wide 32-row strip with a trailing blank gap, scrolled left-to-right with UV wrap as the default idle VMU animation (menus, loading, non-idlog cinematics). The gameplay/demo animation atlas is baked from the game's `m_cursor0..14` frames (`pics/vmu_cursor.lcd`) |

## Provenance & licensing

This directory mixes original Makroncast work with assets from several
external sources. See [`THIRD_PARTY_NOTICES.md`](../../THIRD_PARTY_NOTICES.md)
for the full project inventory. In short:

- **Original Makroncast content** (`blob_shadow/`, `spinner2/`, `configs/`,
  `benchmaps/`, `flares/maps/` JSON curation): GPL-2.0, like the rest of the
  project.
- **Yamagi-derived content** (`crosshair/`, base `mapfixes/`, plus
  `rogue/`/`xatrix/` fixes staged from yquake2remaster): GPL-2.0, credited to
  Yamagi Quake II and the respective fix authors.
- **Flare sprites** (`flares/sprites/`): `f_flare0.png` is CC0 from
  OpenGameArt; `f_lens0.png` is from the Q2P Quake II port assets;
  `f_flare1.png`/`f_lens1.png` were generated with Claude Web; in-map flare
  logic adapts the Q2P port. See [flares/README.md](flares/README.md).
- **`glow/glow.zip`**: extracted from 4Luke's baseq2 PAK
  ([Quake 2 Glows](https://www.moddb.com/addons/quake-2-glows)); see the
  changelog below. No standalone license file accompanies the upstream pack
  in this repository; it is credited to its author and should be reviewed
  before redistribution.
- **`quake_sound/`**: excerpts of the original Quake `world/quake.wav`, a
  game asset belonging to id Software / its rights holders. It is **not**
  GPL-licensed and is included only as a convenience for the cook pipeline;
  verify redistribution terms or replace it with your own audio before
  shipping.
- **`vmu_icons/`**: `idlogo.png` and `q2logo.png` contain id Software
  marks/artwork and are included for convenience; they are **not**
  GPL-licensed. See [vmu_icons/README.md](vmu_icons/README.md). The
  gameplay/demo VMU animation (`pics/vmu_cursor.lcd`) is generated from the
  game's `m_cursor` frames at cook time and is not stored here.

## glow.zip changelog

Upstream: 4Luke's baseq2 PAK ([Quake 2 Glows](https://www.moddb.com/addons/quake-2-glows)).
The archive is extracted at the root of staging with its path layout preserved;
cook derives each glow twin from the model skin name (`<skin stem>_glow.*`).

- **2026-12-26 - ctank glow filenames fixed (content untouched).**
  The upstream archive shipped two ctank entries with names that did not
  match the engine's `<skin stem>_glow` lookup:
  - `models/monsters/ctank/ctskin_glow.png` was the glow art for
    `models/monsters/ctank/skin.pcx` (the commander's normal skin).
  - `models/monsters/ctank/skin_glow.png` was a sparse glow mask for
    `models/monsters/ctank/pain.pcx` (the commander's pain skin).

  The engine requests `ctank/skin_glow.wal` and `ctank/pain_glow.wal`, so
  `ctskin_glow` was an orphan and the sparse pain mask was incorrectly
  loaded as the normal skin glow. Renamed inside `glow.zip`:

  | Old name | New name | Content |
  |---|---|---|
  | `models/monsters/ctank/ctskin_glow.png` | `models/monsters/ctank/skin_glow.png` | unchanged (normal skin glow) |
  | `models/monsters/ctank/skin_glow.png` | `models/monsters/ctank/pain_glow.png` | unchanged (pain skin glow) |

  No pixel data was altered; the rest of the archive is byte-identical
  (recompressed at deflate level 9, smaller than upstream). Derived
  artifacts must be refreshed with `./mkdc cook --png --pvr --dxt`,
  `./mkdc cook --glowmask --force --name tank` and
  `./mkdc cook --glowlist --force` (or a full `./mkdc` pipeline):
  `models/monsters/tank/tris.glowmask` now has `(55, 35, 40, 9)` glow
  tris for skins 0..3, and `textures/glow.list` lists
  `models/monsters/ctank/skin_glow.wal` and
  `models/monsters/ctank/pain_glow.wal` (no `ctskin_glow.wal`).

## Related tooling

- Staging of cook inputs: `stuff/tools/python/cook/q2stuff.py`
- Flare baking/import: `stuff/tools/python/cook/bsp_flares.py`
- Map/entity fixes: `stuff/tools/python/cook/mcbsp.py`
- Menu lint: `stuff/tools/python/lint/menulint.py`
- Spinner materialization: `stuff/tools/python/cook/spinner2.py`
