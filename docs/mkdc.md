# `./mkdc` Reference

`./mkdc` is the single entry point for building, cooking, syncing, packaging
and running Makroncast. Run `./mkdc <command> --help` for per-command flags.

## Commands

| Group | Commands | Purpose |
|---|---|---|
| Build | `dc`, `pc`, `clean` | Compile engine variants and clean artifacts |
| Assets | `unpack`, `cook`, `dedup`, `sync`, `cdi`, `strip` | Staging, conversion, mirror sync and CDI packaging |
| Check | `lint`, `lint-menu`, `lint-headers`, `doctor`, `status` | SH-4/menu/header lint and environment/mirror diagnostics |
| Run | `runpc`, `rundc`, `shell` | Launch the PC game/emulators or open the build container |

A typical pipeline is:

```text
gamedata/baseq2/ --unpack--> gamedata/assets/ --cook--> cooked staging
    --sync--> gamedata/quake2/ (run mirror)     --cdi--> release/*.cdi
```

## Directories

- `gamedata/assets/` is the **staging** directory (cook inputs and outputs).
- `gamedata/quake2/` is the **single run mirror** shared by DC and PC views;
  debug and release binaries coexist with `_debug`/`_release` suffixes.
- `gamedata/minimal/` is the persistent minimal quick-test tree.
- `release/` holds the generated CDI images; `build/` holds objects/binaries.

## Incremental recipes

```sh
# Re-cook audio and re-sync only audio.
./mkdc cook --adpcm && ./mkdc sync --only audio

# Re-bake one map and sync maps/models.
./mkdc cook --mcbsp --force --name base1 && ./mkdc sync --only maps,models

# Clean stale files from the DC mirror; also remove PC-only formats.
./mkdc sync --prune
./mkdc sync --prune-other

# Inspect what is built / check the environment.
./mkdc status
./mkdc doctor
```
