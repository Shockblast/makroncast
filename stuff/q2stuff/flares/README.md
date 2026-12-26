# Light flares

Curated light flare sources for Makroncast.

## Layout

- `sprites/` - flare and lens sprite textures (`f_flare0.png`,
  `f_flare1.png`, `f_lens0.png`, `f_lens1.png`). `cook --png --pvr`
  (or `--dxt`) converts them to the cooked texture formats used by the
  renderers.
- `maps/` - per-map flare definitions (JSON). The JSONs were generated in
  two passes: an automated script produced the first pass, then a human
  review pass added, removed, edited and saved entries. `cook --flares`
  bakes them into `.flare` files for the DC view; the JSONs stay in the PC
  view as the in-game editor source (see `src/editor/`).

## Credits

- **Flare effect** (`sprites/f_flare0.png`): sourced from OpenGameArt,
  <https://opengameart.org/content/flare-effect>, released under **CC0**
  (public domain).
- **Lens flare** (`sprites/f_lens0.png`): sourced from the assets of the
  **Q2P** Quake II port.
- **Flare/lens variants 1** (`sprites/f_flare1.png`, `sprites/f_lens1.png`):
  generated with Claude Web.
- **In-map flare logic**: adapted from the **Q2P** Quake II port; the
  cooking script (`cook --flares`) is Makroncast's own.
