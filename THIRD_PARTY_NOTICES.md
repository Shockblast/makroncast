# Third-Party Notices

Makroncast is a Dreamcast-focused fork of **Yamagi Quake II**, which is itself
derived from the **Quake II** source code released by id Software.

Unless a source file states otherwise, the engine and game code in this
repository is distributed under the **GNU General Public License, version 2**
(GPL-2.0); see [`LICENSE`](LICENSE) for the full text. Copyright notices in
individual source files are retained.

This document lists third-party code incorporated into the repository, external
libraries/toolchains used to build or run Makroncast, and reference ports/tools
consulted during development. Applicable license texts are in
[`LICENSES/`](LICENSES/).

## 1. Engine sources, adapted logic, and references

Makroncast's engine and game code is derived from the Quake II source release
and Yamagi Quake II. The list below records the engines and ports inspected
during development and what was taken from each: adapted code, logic/patterns
that influenced Makroncast, or reference-only study. Each project remains
under its own license; original copyright and license headers in source files
are retained.

- **Quake II** — id Software (original engine and game code; GPL-2.0):
  [id-Software/Quake-2](https://github.com/id-Software/Quake-2).
- **Yamagi Quake II** — upstream fork base (GPL-2.0):
  [yquake2/yquake2](https://github.com/yquake2/yquake2).
- **ioq3** — Q3-style dynamic-light logic adapted from ioq3 (GPL-2.0):
  [ioquake/ioq3](https://github.com/ioquake/ioq3). The projected dlight pass
  (`ProjectDlightTexture` in `renderergl1/tr_shade.c`) was ported to Quake II
  polygons in `src/backends/video/gl/gl_surf.c` (`R_RenderDlightsQ3`) and
  mirrored in `src/backends/video/pvr/pvr_surf.c`; the inverse-square dlight
  blob and related helpers follow Q3 (`src/backends/video/refresh/r_light.c`),
  and the blob-shadow approach is inspired by Q3's `cg_shadows`
  (`src/backends/video/refresh/r_shadows.c`).
- **Q2Pro** and **zeq2** — the OpenAL backend in
  `src/backends/sound/AL/al_pc.c` is adapted from Q2Pro and zeq2.
- **Q2REPRO** — menu and skin ordering patterns noted in `src/client/menu/`
  (GPL-2.0): [Quake-Backup/q2repro](https://github.com/Quake-Backup/q2repro).
- **Q2DOS** — dlight-space transform / light-cutoff ideas noted in
  `src/backends/video/refresh/r_light.c`, `r_shared.h`, `gl/gl_surf.c` and
  `pvr/pvr_surf.c` (GPL-2.0; individual author-marked files may be
  BSD-2-Clause): [maraakate/q2dos](https://github.com/maraakate/q2dos).
- **KMQuake2** — `.ent` collision support and target/fact2/savegame ideas noted
  in `src/common/collision.c`, `src/game/g_target.c` and
  `src/game/savegame/`.
- **QuakeSpasm-DC / QuakeSpasm** — PVR rendering precedents noted in
  `src/backends/video/pvr/pvr_warp.c` and `pvr/pvr_backend.c`, and the
  near-plane clipping helper in `src/backends/video/pvr/pvr_clip.c` is adapted
  from QuakeSpasm-DC's `Quake/pvr_clip.c` (GPL-2.0):
  [maximqaxd/quakespasm](https://github.com/maximqaxd/quakespasm).
- **r1q2 / Q2Pro** — download retry/protocol patterns noted in
  `src/backends/filesystem/curl/download.c` and `src/client/cl_download.c`.
- **yquake2remaster** — upstream Yamagi remaster reference (GPL-2.0):
  [yquake2/yquake2remaster](https://github.com/yquake2/yquake2remaster).
- **nuquake_enhanced** — Dreamcast Quake port reference (GPL-2.0):
  [Quake-Backup/nuquake_enhanced](https://github.com/Quake-Backup/nuquake_enhanced).
- **q2proto** — Quake II protocol abstraction reference (GPL-2.0):
  [res2k/q2proto](https://github.com/res2k/q2proto).
- **quake2-ps2** — PlayStation 2 Quake II port reference (GPL-2.0):
  [glampert/quake2-ps2](https://github.com/glampert/quake2-ps2).
- **quake2-q2p** — QuDos Quake II port reference (GPL-2.0):
  [Shockblast/quake2-q2p](https://github.com/Shockblast/quake2-q2p).
- **quake2-bruceleeto** — Dreamcast Quake II port reference (no standalone
  license file in the local checkout; reference only): luxel-prefetch loop
  pattern noted in `src/backends/video/refresh/r_light.c`:
  [Bruceleeto/Quake2](https://github.com/Bruceleeto/Quake2).
- **pvr-studio** — PVR texture viewer/converter reference tool (not bundled;
  MIT, see upstream third-party/derived-file notes):
  [spacestate1/pvr-studio](https://github.com/spacestate1/pvr-studio).
- **DreamShell** — Dreamcast loader/OS environment for testing/reference (not
  linked or distributed; PolyForm Noncommercial 1.0.0):
  [DC-SWAT/DreamShell](https://github.com/DC-SWAT/DreamShell).

Additional code inherited through the Yamagi/Quake II lineage is covered by
GPL-2.0 and keeps its original copyright and license headers in the source
files. Reference documentation such as Dreamcast hardware/API notes and the
KallistiOS Handbook was consulted as documentation only; no code from them is
incorporated here.

### Bundled compression and image libraries

- **MiniZip / unzip** (`src/backends/filesystem/unzip/`):
  Copyright (C) 1998-2026 Gilles Vollant, Even Rouault, Mathias Svensson and
  contributors; zlib-style license, with reduced Info-ZIP `crypt.c` portions
  under the Info-ZIP license (Copyright (c) 1990-2000 Info-ZIP).
  See [`LICENSES/zlib.txt`](LICENSES/zlib.txt) and
  [`LICENSES/Info-ZIP.txt`](LICENSES/Info-ZIP.txt).
- **miniz 3.1.2** (`src/backends/filesystem/unzip/miniz/`):
  Copyright 2013-2014 RAD Game Tools and Valve Software; Copyright 2010-2014
  Rich Geldreich and Tenacious Software LLC; MIT license and public-domain
  (Unlicense) dedication. See [`LICENSES/miniz.txt`](LICENSES/miniz.txt).
- **stb_image.h** (`stuff/experiments/mcbsplab/`, `stuff/experiments/mcmd2lab/`):
  Copyright (c) 2017 Sean Barrett; dual-licensed MIT / Public Domain
  (Unlicense). See [`LICENSES/stb_image.txt`](LICENSES/stb_image.txt).

## 2. External libraries and toolchains

These are not part of this repository; they are linked into Makroncast
binaries or required by the build/runtime environment. Their own licenses
apply.

| Component | Role | License | Upstream |
|---|---|---|---|
| **KallistiOS (KOS)** | Dreamcast SDK, kernel and libc/runtime | KOS License (BSD-3-Clause-style) — [`LICENSES/KallistiOS.txt`](LICENSES/KallistiOS.txt) | [KallistiOS](https://github.com/KallistiOS/KallistiOS) |
| **GLdc** | Optional GLdc renderer (`--rend gldc`) | BSD-2-Clause — [`LICENSES/GLdc.txt`](LICENSES/GLdc.txt) | [simulant/GLdc](https://gitlab.com/simulant/GLdc) |
| **ALDC** | Optional OpenAL implementation (`--snd aldc`) | MIT — [`LICENSES/ALDC.txt`](LICENSES/ALDC.txt) | [simulant/aldc](https://gitlab.com/simulant/aldc) |
| **SH4ZAM** | SH-4 math/vector library | MIT — [`LICENSES/SH4ZAM.txt`](LICENSES/SH4ZAM.txt) | [gyrovorbis/sh4zam](https://github.com/gyrovorbis/sh4zam) |
| **libdreamroq** | RoQ video decoder (DC library; PC build compiles its core) | KOS License — [`LICENSES/libdreamroq.txt`](LICENSES/libdreamroq.txt) | [Shockblast/libdreamroq](https://github.com/Shockblast/libdreamroq) |
| **ramcast** | Memory allocator/island manager | MIT — [`LICENSES/ramcast.txt`](LICENSES/ramcast.txt) | [Shockblast/ramcast](https://github.com/Shockblast/ramcast) |
| **SDL2** | PC window/input backend and optional SDL2-DC fallback | zlib license | [libsdl-org/SDL](https://github.com/libsdl-org/SDL) |
| **libcurl** | Optional HTTP downloads on PC (`USE_CURL=yes`) | curl license | [curl/curl](https://github.com/curl/curl) |
| **OpenAL** | Desktop OpenAL on PC (OpenAL Soft) | LGPL-2.0-or-later | [kcat/openal-soft](https://github.com/kcat/openal-soft) |
| **zlib** | System compression library (and zlib-style API used by miniz) | zlib license — [`LICENSES/zlib.txt`](LICENSES/zlib.txt) | [madler/zlib](https://github.com/madler/zlib) |
| **OpenGL** | Host GL implementation for PC builds | system/vendor license | provided by the host system |

KallistiOS add-ons and `kos-ports` packages (for example SDL2, zlib, cURL,
and other KOS libraries) are built from the KallistiOS/kos-ports ecosystem;
each package keeps its own license. See
[KallistiOS/kos-ports](https://github.com/KallistiOS/kos-ports).

## 3. Curated assets in `stuff/q2stuff/`

`stuff/q2stuff/` contains curated inputs that feed the Makroncast cook/sync
pipeline. It mixes original Makroncast assets with third-party/community
material; see [`stuff/q2stuff/README.md`](stuff/q2stuff/README.md) for the
directory map and detailed credits.

| Path | Origin / credit | License / notes |
|---|---|---|
| `blob_shadow/`, `spinner2/`, `configs/`, `benchmaps/`, `flares/maps/` | Created/maintained for Makroncast | GPL-2.0 (project assets) |
| `crosshair/` | Yamagi Quake II | GPL-2.0 (Yamagi Quake II) |
| `mapfixes/` | Yamagi Quake II entity fixes + Makroncast quest edits; `rogue/`, `xatrix/` staged from yquake2remaster (BjossiAlfreds fixes) | GPL-2.0 |
| `flares/sprites/f_flare0.png` | OpenGameArt [Flare effect](https://opengameart.org/content/flare-effect) | CC0 (public domain) |
| `flares/sprites/f_lens0.png`, in-map flare logic | Q2P Quake II port assets/logic | Credited to Q2P/upstream; verify upstream terms |
| `flares/sprites/f_flare1.png`, `f_lens1.png` | Generated with Claude Web | No third-party license claimed; project asset |
| `glow/glow.zip` | 4Luke's baseq2 PAK ([Quake 2 Glows](https://www.moddb.com/addons/quake-2-glows)); ctank filename fix only | Upstream pack credited to 4Luke; no standalone license file in this repo — review before redistribution |
| `quake_sound/*.wav` | Excerpts of the original Quake `world/quake.wav` (id Software / rights holders) | **Not GPL**; game asset included for pipeline convenience — verify terms or replace before shipping |
| `vmu_icons/idlogo.png`, `vmu_icons/q2logo.png` | id Software marks/artwork (Quake II wordmark, id logo) | **Not GPL**; included for pipeline convenience — verify redistribution terms |

## Notes

- If you redistribute Makroncast binaries or source, keep `LICENSE`,
  `THIRD_PARTY_NOTICES.md`, and the relevant texts in `LICENSES/` with the
  distribution.
- Quake II game data is not included in this repository and requires a legal
  copy of the original game. Copy the entire `baseq2/` directory into
  `gamedata/baseq2/` (not just `pak0.pak`); `pak0.pak` and the base `.pak`
  files must come from the original Quake II release (the Steam re-release is
  only an optional source for the `music/` soundtrack).
- No KOS binaries, precompiled libraries/toolchain artifacts, emulators, or
  console BIOS/firmware are included in this repository; users must provide
  and provision them separately.
- Some curated sources under `stuff/q2stuff/` (notably id Software marks/audio
  and the third-party glow/flare material) are **not** GPL-licensed; review
  section 3 and the corresponding upstream terms before redistributing them,
  or replace them with your own assets.
- Individual source files can carry their own copyright/license notices; in
  case of conflict, the notice in the source file applies to that file.
