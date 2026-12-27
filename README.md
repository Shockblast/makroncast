# Makroncast

**Makroncast** is a fork of **Yamagi Quake II** tailored for the **Sega Dreamcast**.
It brings Yamagi's stability, bug fixes, and improvements to the console: two renderers
(OpenGL/GLdc and native PowerVR), a native AICA sound backend, pre-cooked asset containers
(MCBSP maps, MCMD2 models) that fit the 16 MB RAM, VMU checkpoint saves, and a Python
asset/build pipeline (`./mkdc`) that produces bootable CDI discs.

All engine code lives in `src/` (standalone Makroncast files; `yquake2/` is kept only
as a reference submodule and is never compiled).

## Features

- **Two renderers, link-time selected** (`./mkdc --rend pvr|gldc`): native PowerVR
  (default on DC, TA submission with near-plane clipping) and GLdc; OpenGL on PC.
  Shared core (`refresh/`: world/cull/sky/warp, Q3-style additive dlights, light flares,
  blob shadows) plus per-renderer submission (`gl/`, `pvr/`).
- **Three sound backends** (`SND_BACKEND`): native AICA (default on DC, KOS `snd_sfx_*`
  + gapless `snd_stream` music/cinema + long-SFX pool), ALDC OpenAL fallback, and `off`.
- **Cooked assets for 16 MB**: maps ship as streamed `MCB1` `.mcbsp` (seek-per-section,
  no whole-file buffer), animated models as MD2 by default with optional resident
  `MCMD` `.mcmd2` containers (`--mcmd2`, ~65% of MD2), textures as PVR
  (VQ/raw + `MKOO` orig-dims chunk), audio as IMA ADPCM. Duplicated
  textures dedup into `textures/common/`.
- **VMU checkpoint saves** (`MKQ2U`): compact per-map checkpoints in the `MKVL` v1
  container (~10 KB budget, one VMU block) instead of multi-MB classic `.sav` dumps.
- **Dev tooling**: `./mkdc` pipeline (`unpack` → `cook` → `sync` → `cdi` → `runpc/rundc`),
  SH-4 lint, in-game flare editor (PC), dev menu (`menu_load mkdc_dev.menu`), debug-only
  metrics (`metrics_dump`, bound to `p`).

## Quickstart

```sh
# Full Dreamcast disc (binaries + assets + CDI)
./mkdc build --release

# Optional MCMD2 build: bake containers, compile support, package them
./mkdc cook --mcmd2 && ./mkdc build --release --mcmd2

# Quick iteration: compile + run in Flycast
./mkdc dc && ./mkdc rundc --minimal

# PC build
./mkdc pc

# Re-cook audio after changing sources
./mkdc cook --adpcm && ./mkdc sync --only audio

# Sync the DC mirror (default) or the PC mirror
./mkdc sync
./mkdc sync pc

# Sync + remove stale artifacts no longer belonging to the DC view
./mkdc sync --prune

# DC-only mirror: also remove PC formats (.dds, .wav, .ogg, ...)
./mkdc sync --prune-other

# Sanity checks
./mkdc status / ./mkdc doctor
```

Per-command flags: `./mkdc <command> --help`. Build options live in `config.mk`
(platform, `SND_BACKEND`, `USE_ROQ`, RAM, serial, ramcast).

You need the Quake II game data (PAKs) — see `unpack` and the manifests in
`stuff/dreamcast/manifests/`.

## Layout

- `src/` — engine: `client/`, `server/`, `game/`, `common/`, `backends/` (HAL:
  cpu, filesystem, input, net, os, ram, sound, system, video), `editor/`.
- `stuff/tools/python/` — the `./mkdc` toolchain (build, run, cook, sync, cdi…).
- `stuff/experiments/` — reference labs: `mcmd2lab/`, `mcbsplab/`, `vmulab/`.
- `stuff/q2stuff/` — curated assets (menus, flare data, blob-shadow model, cfgs).
- `gamedata/quake2/` — single run mirror (suffixed `_debug`/`_release` binaries + assets).

See `AGENTS.md` for the full architecture reference (for AI agents and contributors).

## Credits & Acknowledgments

This project stands on the shoulders of giants:

*   **id Software**: Creators of Quake II.
*   **Yamagi Quake II**: [Website](https://www.yamagi.org/quake2/) | [GitHub](https://github.com/yquake2/yquake2)
*   **KallistiOS**: The Independent Dreamcast Development Environment used as the SDK. [Website](https://gamedev.allusion.net/softprj/kos/) | [GitHub](https://github.com/KallistiOS/KallistiOS)
*   **Flycast**: Multi-platform Dreamcast emulator used for testing and debugging. [GitHub](https://github.com/flyinghead/flycast)

## About Yamagi Quake II

Yamagi Quake II is an enhanced client for id Software's Quake II with a focus on offline and coop gameplay. It features many bug fixes, reliable support for high framerates, and a 64-bit clean codebase. Makroncast adapts this robust foundation for the Dreamcast hardware.

## License

This project is released under the **GPL version 2**, same as Yamagi Quake II.
See the [LICENSE](LICENSE) file for more information.
