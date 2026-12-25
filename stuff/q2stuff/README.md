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
| `glow/` | `glow.zip`, a maximal-deflate archive of glow assets extracted from 4Luke's baseq2 PAK ([Quake 2 Glows](https://www.moddb.com/addons/quake-2-glows)) | Extracted at root of staging (path layout preserved) |
| `mapfixes/` | Map entity lump fixes, originally from Yamagi Quake with Makroncast-specific modifications (e.g. `city3`, `power2`; `baseq2/`, `juggernaut/` live, `rogue/`, `xatrix/` pending) | Read directly by `cook --mcbsp`; see [mapfixes/README.md](mapfixes/README.md). Raw `.ent` files are never shipped |
| `quake_sound/` | Pre-cooked pieces of the original Quake `world/quake.wav` (`quake_{start,mid,end}.wav`), prepared to make engine playback lighter | Staged to `sound/world/` and cooked into the audio group |
| `spinner2/` | Spinner key item art and model, created in Makroncast to fix a problem in `city2` and `city3` involving VMU saves and the key itself | Materialized by `cook.spinner2` into the spinner model and item icon |

## Related tooling

- Staging of cook inputs: `stuff/tools/python/cook/q2stuff.py`
- Flare baking/import: `stuff/tools/python/cook/bsp_flares.py`
- Map/entity fixes: `stuff/tools/python/cook/mcbsp.py`
- Menu lint: `stuff/tools/python/lint/menulint.py`
- Spinner materialization: `stuff/tools/python/cook/spinner2.py`
