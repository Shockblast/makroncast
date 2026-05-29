# Makroncast Project Summary (Context for AI)
# ============================================

## Project Overview
**Makroncast** is a high-performance fork of **Yamagi Quake II** targetted at the **Sega Dreamcast**.
The core objective is to optimize the software renderer and engine for the **SH-4 CPU** architecture using **KallistiOS (KOS)**.

## Architecture: The 4-Tier Adaptation Strategy
To keep the upstream `yquake2/` directory unmodified, we use a tiered system:

1. **Tier 1: Global Overrides**
   - **Mechanism:** `-include src/common/header/common.h` via `WRAP_CFLAGS`.
   - **Purpose:** Redefine constants (e.g., `MAX_EDICTS`) or force architecture-specific math globally.

2. **Tier 2: Linker Wrappers (`--wrap`)**
   - **Mechanism:** Use `-Wl,--wrap=function_name` in `WRAP_LDFLAGS`.
   - **Purpose:** Replace specific global functions (like `SV_PrepWorldFrame`) without touching the source file.

3. **Tier 3: Proxy Includes (Virtual Forking)**
   - **Mechanism:** Create a new `.c` file in `src/`, `#define` original names, `#include` the Yamagi file, then `#undef` and implement new logic.
   - **Purpose:** Override internal behaviors in complex files while keeping the rest of the logic.

4. **Tier 4: Full Module Replacement**
   - **Mechanism:** Replace the object file in `objs.mk` with a custom version from `src/`.
   - **Purpose:** Complete rewrite of performance-critical modules (Renderer, Sound, Input).

## Renderer Architecture (3 Layers)

The refresh (renderer) system has three layers, selected at link time:

```
                          ┌─────────────────────────┐
                          │  r_shared.h / r_local.h  │  Shared types & decls
                          │  r_cvar.c / r_image.c    │  Shared implementations
                          │  r_model.c / r_cull.c    │
                          │  r_light.c / r_sky.c     │
                          │  r_warp.c / r_misc.c     │
                          └─────────────────────────┘
                                      │
                 ┌────────────────────┴────────────────────┐
                 │                                         │
    ┌────────────────────────┐            ┌────────────────────────┐
    │  gl1/  (OpenGL)        │            │  soft/  (Software)     │
    │  gl1_cvar.c            │            │  sw_cvar.c             │
    │  gl1_main.c            │            │  sw_main.c             │
    │  gl1_image.c, ...      │            │  sw_image.c, ...       │
    │  header/local.h        │            │  header/local.h        │
    └────────────────────────┘            └────────────────────────┘
```

- **Shared layer** (`src/client/refresh/r_*.c`): Always linked (via `REFRESH_MANAGER_OBJS_` in `CORE_OBJS_LIST`).
- **GL1 layer** (`src/client/refresh/gl1/`): Linked when building the GL target.
- **Soft layer** (`src/client/refresh/soft/`): Linked when building the Soft target.

Both `GL1_REFRESH_OBJS_` and `SOFT_REFRESH_OBJS_` are mutualy exclusive — only one is added to the link line (see `Makefile`).

The include chain for each renderer is:
```
  gl1/header/local.h  ──→  r_local.h  ──→  r_shared.h  ──→  ref.h
  soft/header/local.h ──→  r_local.h  ──→  r_shared.h  ──→  ref.h
```

### CVAR System

Cvars are registered by dedicated files, one per layer:

| File | Function | Scope |
|------|----------|-------|
| `r_cvar.c` | `R_RegisterShared()` | Shared between both renderers |
| `gl1/gl1_cvar.c` | `R_RegisterGL()` | GL-only cvars |
| `soft/sw_cvar.c` | `R_RegisterSW()` | Soft-only cvars |

Each renderer-specific function calls `R_RegisterShared()` first, so shared cvars are always registered before renderer-specific ones:

```
  R_RegisterGL() → calls R_RegisterShared() → registers shared cvars + commands
                 → then registers GL-specific cvars

  R_RegisterSW() → calls R_RegisterShared() → registers shared cvars + commands
                 → then registers SW-specific cvars
```

The shared command list (`imagelist`, `screenshot`, `modellist`) is registered once by `R_RegisterShared()`.

**Naming convention**: Shared cvar pointers use the `r_` prefix (e.g., `r_lefthand`, `r_lightmap`). GL code that historically used `gl_lefthand` or `gl_lightmap` now has `#define` aliases in `gl1/header/local.h`.

### The `ri` Interface (`refimport_t`)

The engine exposes services to the renderer through a single `refimport_t ri` struct (declared `extern` in `ref.h`, defined in each renderer's `main.c`):

```c
typedef struct {
    void (*Cvar_Get)(...);
    void (*Cmd_AddCommand)(...);
    void (*FS_LoadFile)(...);
    // ... dozens of function pointers
} refimport_t;
```

Shared modules (like `r_cvar.c`, `r_model.c`, `r_misc.c`) access engine services via `ri.Cvar_Get()`, `ri.FS_LoadFile()`, etc.

### Shared Types with Renderer-Specific Fields

The shared header `r_shared.h` defines types that contain **both** GL and Software fields in the same struct:

- **`image_t`** — has `texnum` (GL) and `pixels[4]` (Soft) side by side.
- **`msurface_t`** — has `lightmaptexturenum` + `polys` (GL) and `cachespots` + `nextalphasurface` (Soft).
- **`model_t`** — fully shared.

This avoids separate copies of geometry data when both renderers are compiled for the same architecture.

### Palette Interface

The palette system (in `palette.c` / `r_shared.h`) is the core of the Software renderer's color pipeline:

- `pal_base[256]` — original palette from the game assets.
- `pal_gammatable[256]` — gamma-corrected lookup.
- `pal_rgba[256]`, `pal_rgb565[256]`, `pal_argb1555[256]` — pre-computed color tables.
- `pal_current_rgba[256]` — active palette (gamma + overbright applied).
- `Palette_UpdateGamma()` — rebuilds tables when `vid_gamma` or overbright changes.

### Bridge Pattern for Platform Abstraction

Platform-specific code is isolated behind **bridge interfaces**. Each bridge header (`src/backends/bridge_*.h`) defines a pure API contract implemented separately for PC and Dreamcast.

```
Engine code  →  *_main.c dispatcher  →  Bridge_*() calls  →  *_pc.c / *_dc.c
```

| Bridge Header | Purpose | Key Functions |
|---|---|---|
| `bridge_cpu.h` | CPU intrinsics, memory ops | `Bridge_CPU_SetupFPU()`, `Bridge_CPU_Memcpy32()`, `Bridge_CPU_FlushCache()` |
| `bridge_fs.h` | Low-level file I/O | `Bridge_FS_FOpen/FRead/FSeek/FTell/FClose()` |
| `bridge_gfx.h` | Graphics HAL (2D/3D) | Textures, state (blend/cull/depth), frame lifecycle, palette, world/entity draw |
| `bridge_input.h` | Input polling | `Bridge_In_Init/Shutdown/Update/Read()` — returns `input_state_t` (mouse, joystick, buttons) |
| `bridge_sound.h` | Audio HAL | `Bridge_Snd_Init/Paint/Submit/GetSamples()` + music streaming |
| `bridge_system.h` | OS services | `Bridge_Sys_Milliseconds/DebugPrintf/Error/Quit/Reboot()` |
| `bridge_video.h` | Windowing, context | `Bridge_Vid_Init/InitGraphics/SwapBuffers/GetDesktopMode()` |

#### Backend Directory Layout

Each `src/backends/<subsystem>/` follows this pattern:

- **`*_main.c`** — Shared dispatcher (always linked). Calls bridge functions, adds engine-level logic.
- **`*_pc.c`** — PC/Linux implementation of the bridge interface.
- **`*_dc.c`** — Dreamcast/KOS implementation of the bridge interface.

| Subsystem | PC Implementation | Dreamcast Implementation |
|---|---|---|
| `cpu/` | `cpu_pc.c` — standard memcpy, x87 FPU | `cpu_dc.c` — SH-4 Store Queues, FPSCR tuning |
| `filesystem/` | `fs_pc.c` — stdio wrappers | `fs_dc.c` — KOS native fs_* calls |
| `input/` | `in_sdl.c` — SDL2 events (shared) | `in_dc.c` — Maple bus polling + PuruPuru |
| `net/` | `net_pc.c` — BSD sockets (IPv4+6) | `net_dc.c` — Minimal KOS UDP |
| `os/` | `main_pc.c` — Linux entry + ramcast | `main_dc.c` — KOS entry + tight memory islands |
| `sound/` | `snd_openal_pc.c` | `snd_kos_dc.c` or `snd_openal_dc.c` |
| `system/` | `sys_pc.c` — XDG, dlopen, dir listing | `sys_dc.c` — KOS timing, serial debug |

**Notable exception**: Networking (`net/`) has no bridge header — `net_pc.c` and `net_dc.c` each implement the full `NET_*()` API directly, selected at link time (Tier 4).

#### Video Backend (4 Layers)

The video subsystem is the most layered:

1. **`bridge_video.h`** — Windowing layer: `Bridge_Vid_Init/InitGraphics/SwapBuffers()`. Implemented by `vid_sdl_common.c` (shared) + `vid_sdl_pc.c` / `vid_sdl_dc.c`.

2. **`bridge_gfx.h`** — Graphics rendering HAL: textures, state, frame lifecycle, palette, draw calls. Implemented by `gfx_gl_pc.c` (OpenGL) / `gfx_pvr_dc.c` (PVR via GLdc).

3. **`vid_main.c`** — Glue layer connecting the engine's `GLimp_*` interface to the bridges:
   - `GLimp_Init()` → `Bridge_Vid_Init()`
   - `GLimp_EndFrame()` → `Bridge_GFX_EndScene()` + `Bridge_Vid_SwapBuffers()`

4. **`gl1_bridge_backend.c`** — Renderer-specific bridge: connects the GL1 renderer's `RI_*` interface to `Bridge_GFX_*`:
   - `RI_InitContext()` → `Bridge_GFX_Init()`
   - `RI_EndFrame()` → `R_ApplyGLBuffer()` + `Bridge_GFX_EndFrame()`

#### Platform Selection

The build system selects platform files via `objs.mk`:

| Object List | Contents |
|---|---|
| `LINUX_OBJS_` | `main_pc.o`, `sys_pc.o`, `fs_pc.o`, `net_pc.o`, `cpu_pc.o` |
| `DREAMCAST_OBJS_` | `main_dc.o`, `sys_dc.o`, `fs_dc.o`, `net_dc.o`, `cpu_dc.o`, `in_dc.o` |
| `CLIENT_PC_OBJS_` | `in_sdl.o`, `vid_sdl_common.o`, `vid_sdl_pc.o`, `gfx_gl_pc.o` |
| `CLIENT_DC_OBJS_` | `in_sdl.o`, `vid_sdl_common.o`, `vid_sdl_dc.o`, `gfx_pvr_dc.o` |

At compile time, `arch.h` auto-selects between `arch_pc.h`/`limits_pc.h` and `arch_sh4.h`/`limits_dc.h` based on `PLATFORM_PC` / `__linux__`.

#### Renderer Bridge Backend

The file `src/client/refresh/gl1/gl1_bridge_backend.c` bridges the GL1 renderer's `RI_*` interface to `Bridge_GFX_*`. It also detects GL extensions at init (point parameters, paletted texture, anisotropic filtering, NPOT, multitexture).

#### Memory Architecture (Ramcast)

Both platforms use the **ramcast** memory island system, initialized in `main_pc.c` / `main_dc.c`:

- **PC**: 4 islands — SystemPool (4MB), GlobalPersist (16MB), ManagedHeap (64-128MB), HunkPool (128-256MB)
- **Dreamcast**: Same 4 islands but far tighter — e.g., 16MB mode: SystemPool (256KB), GlobalPersist (2MB), ManagedHeap (3MB), HunkPool (5MB)

## Key Components & Files
- **`yquake2/`**: Unmodified upstream source.
- **`src/`**: Dreamcast-specific code and overrides.
- **`objs.mk`**: Defines the source-to-object mapping, explicitly choosing between Yamagi or Makroncast implementations.
  - `REFRESH_MANAGER_OBJS_` — shared renderer objects.
  - `GL_COMMON_OBJS_` + `GL1_REFRESH_OBJS_` — GL renderer objects.
  - `SOFT_REFRESH_OBJS_` — Soft renderer objects.
- **`config.mk`**: Build configuration (Architecture, Features).

## Build Instructions
Run `./mkdc dc` or `./mkdc pc` to build for the target platform. The build uses `WRAP_CFLAGS` and `WRAP_LDFLAGS` to inject the overrides.

## Environment Constants
- **OS**: Linux (Development) / KallistiOS (Target)
- **Compiler**: sh-elf-gcc
- **Libraries**: deps folder for references only
