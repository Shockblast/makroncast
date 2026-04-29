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

## Key Components & Files
- **`yquake2/`**: Unmodified upstream source.
- **`src/`**: Dreamcast-specific code and overrides.
  - `src/backends/dreamcast/`: System entry point, network, and misc DC logic.
  - `src/client/refresh/soft/`: Optimized software renderer (SH-4 specific).
  - `src/client/sound/`: KOS-based sound driver.
- **`objs.mk`**: Defines the source-to-object mapping, explicitly choosing between Yamagi or Makroncast implementations.
- **`config.mk`**: Build configuration (Architecture, Features).

## SH-4 Optimization Techniques
- **`fipr` / `fmac`**: Use of SH-4 specific floating-point instructions for dot products and matrix math.
- **Prefetching (`pref`)**: Manual cache management to reduce stalls during VRAM/RAM access.
- **Store Queues (SQ)**: Planned for fast vertex/texture transfers (skipping D-Cache).
- **Endianness**: Dreamcast is Little Endian (same as x86), so many `LittleLong` conversion loops can be bypassed.
- **Stack Management**: Reducing large buffers on the stack to prevent overflows in KOS threads (L1 cache constraints).

## Current Focus (from TODO)
- [ ] Optimizing `models.c` (Tier 4) with prefetching and SQ.
- [ ] Implementing `sh4zam` (Inline Assembly) for `DotProduct`.
- [ ] Reducing `MAXPRINTMSG` in `common.c` to save stack space.
- [ ] Fixing Z-buffer artifacts in `sw_polyset.c`.

## Build Instructions
Run `make` to build for the target platform. The build uses `WRAP_CFLAGS` and `WRAP_LDFLAGS` to inject the overrides.

## Environment Constants
- **OS**: Linux (Development) / KallistiOS (Target)
- **Compiler**: sh-elf-gcc
- **Libraries**: KOS, Raylib (PC Backend for testing)
