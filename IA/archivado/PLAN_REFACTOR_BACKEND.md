# Makroncast Backend Refactoring Plan

## Overview

Remove the `Bridge_*` naming convention, eliminate compiler-magic includes, simplify the backend architecture for cleaner Quake 2 integration, and consolidate bundled library code.

**Context**: The original 4-Tier adaptation strategy (proxy includes, module replacement) has been eliminated - all code is now native Makroncast under `src/`. This refactoring completes the transition by removing the last compiler-magic mechanisms (forced include, magic include paths) and the "bridge" abstraction naming, then simplifying the dispatcher layer.

> **Note**: This plan assumes a target of `solo` mode (single engine) - not dual-mode (`solo` is the default, as there is no yquake2 code to dual-link with).

---

## Phase 0: Eliminate Forced Include + Magic Include Paths

Remove the two remaining compiler-magic mechanisms: the forced `-include common.h` and the `WRAP_INC` `-I` flags that allow short include paths.

### 0.1 What to Remove

| Mechanism | Location | Lines |
|---|---|---|
| `MAKRONCAST_CFLAGS := -include src/common/header/common.h` | `Makefile` | 39 |
| `$(MAKRONCAST_CFLAGS)` in compilation rule | `Makefile` | 245 |
| Exceptions for launcher/ram (no longer needed) | `Makefile` | 250-252 |
| `$(WRAP_INC)` reference in FINAL_INC | `Makefile` | 158 |
| `WRAP_CFLAGS` dead definition (unused) | `objs_common.mk` | 8-9 |

### 0.2 Include Fixes

**A. Add explicit `#include "header/common.h"` to 11 files that depend on forced include:**

| File | Include to add |
|---|---|
| `src/game/header/local.h` | `#include "../../common/header/common.h"` |
| `src/backends/cpu/cpu_pc.c` | `#include "../../common/header/common.h"` |
| `src/backends/cpu/cpu_dc.c` | `#include "../../common/header/common.h"` |
| `src/backends/filesystem/fs_pc.c` | `#include "../../common/header/common.h"` |
| `src/backends/filesystem/fs_dc.c` | `#include "../../common/header/common.h"` |
| `src/backends/system/sys_main.c` | `#include "../../common/header/common.h"` |
| `src/backends/sound/music/music_null.c` | `#include "../../../common/header/common.h"` |
| `src/backends/os/os_misc_dc.c` | `#include "../../common/header/common.h"` |
| `src/backends/metrics/cvars_stub.c` | `#include "../../common/header/common.h"` |
| `src/backends/metrics/metrics.c` | `#include "../../common/header/common.h"` |
| `src/backends/metrics/metrics_dispatcher.c` | `#include "../../common/header/common.h"` |

**B. Fix 34 short `#include` directives across 22 files that rely on `WRAP_INC` `-I` flags:**

| File | Current include | Correct relative |
|---|---|---|
| `src/client/vid/header/ref.h:11` | `"common.h"` | `"../../../common/header/common.h"` |
| `src/client/refresh/r_shared.h:39` | `"ref.h"` | `"../vid/header/ref.h"` |
| `src/client/sound/sound.c:31` | `"local.h"` | `"header/local.h"` |
| `src/client/vid/vid.c:8` | `"header/client.h"` | `"../header/client.h"` |
| `src/client/refresh/soft/sw_alias.c:61` | `"anorms.h"` | `"../constants/anorms.h"` |
| `src/backends/ram/metrics_ram.c:38` | `"common.h"` | `"../../common/header/common.h"` |
| `src/backends/ram/metrics_ram.c:40` | `"memory.h"` | `"../../common/header/memory.h"` |
| `src/backends/video/metrics_vram.c:39` | `"memory.h"` | `"../../common/header/memory.h"` |
| `src/backends/metrics/metrics_common.h:28` | `"metrics.h"` | `"../../common/header/metrics.h"` |
| `src/backends/video/files/cin.c:19-22` | `"client.h"`, `"metrics.h"`, `"ref.h"` | `"../../../client/header/client.h"`, `"../../../common/header/metrics.h"`, `"../../../client/vid/header/ref.h"` |
| `src/backends/video/files/palette.c:10-11` | `"r_shared.h"`, `"client.h"` | `"../../../client/refresh/r_shared.h"`, `"../../../client/header/client.h"` |
| `src/backends/video/files/stb.c:33,57,67` | `"r_shared.h"`, `"refresh/files/stb_image_resize.h"`, `"refresh/files/stb_image.h"` | `"../../../client/refresh/r_shared.h"`, same with `../../../client/` prefix |
| `src/backends/video/files/pvr.c:11` | `"r_shared.h"` | `"../../../client/refresh/r_shared.h"` |
| `src/backends/video/files/pcx.c:27` | `"r_shared.h"` | `"../../../client/refresh/r_shared.h"` |
| `src/backends/video/files/particles.c:8` | `"r_shared.h"` | `"../../../client/refresh/r_shared.h"` |
| `src/backends/video/files/pvs.c:8` | `"r_shared.h"` | `"../../../client/refresh/r_shared.h"` |
| `src/backends/video/files/wal.c:27` | `"r_shared.h"` | `"../../../client/refresh/r_shared.h"` |
| `src/backends/video/files/models.c:27` | `"r_shared.h"` | `"../../../client/refresh/r_shared.h"` |
| `src/backends/video/files/dds.c:10` | `"r_shared.h"` | `"../../../client/refresh/r_shared.h"` |
| `src/backends/video/vid_sdl_common.c:2` | `"header/ref.h"` | `"../../client/vid/header/ref.h"` |
| `src/backends/video/vid_main.c:3` | `"header/ref.h"` | `"../../client/vid/header/ref.h"` |
| `src/backends/video/vid_sdl_pc.c:2` | `"header/ref.h"` | `"../../client/vid/header/ref.h"` |
| `src/backends/video/vid_sdl_dc.c:2` | `"header/ref.h"` | `"../../client/vid/header/ref.h"` |
| `src/backends/video/files/common.c:8` | `"header/ref.h"` | `"../../../client/vid/header/ref.h"` |
| `src/backends/video/files/roq.c:22` | `"client.h"` | `"../../../client/header/client.h"` |
| `src/backends/filesystem/fs_main.c:34` | `"unzip.h"` | `"../../common/unzip/unzip.h"` |
| `src/backends/sound/AL/al_common.h:9` | `"stb_vorbis.h"` | `"../deco/stb_vorbis.h"` |
| `src/backends/sound/deco/vorbis.h:28` | `"local.h"` | `"../../../client/sound/header/local.h"` |
| `src/backends/sound/music/music_null.c:12` | `"vorbis.h"` | `"../deco/vorbis.h"` |
| `src/backends/sound/AL/al_pc.c:39` | `"client.h"` | `"../../client/header/client.h"` |
| `src/backends/sound/snd_cvar.c:6` | `"client.h"` | `"../../client/header/client.h"` |
| `src/backends/sound/deco/adpcm_music.c:18` | `"client.h"` | `"../../../client/header/client.h"` |
| `src/backends/sound/deco/adpcm_sfx.c:11` | `"client.h"` | `"../../../client/header/client.h"` |
| `src/backends/sound/files/ogg.c:2` | `"client.h"` | `"../../../client/header/client.h"` |
| `src/backends/sound/files/adpcm.c:7` | `"client.h"` | `"../../../client/header/client.h"` |
| `src/backends/sound/files/wav.c:7` | `"client.h"` | `"../../../client/header/client.h"` |
| `src/backends/sound/music/music_main.c:2` | `"client.h"` | `"../../../client/header/client.h"` |
| `src/client/refresh/gl1/gl1_image.c:90` | `"metrics_vram.h"` | `"../../../backends/video/metrics_vram.h"` |
| `src/client/refresh/gl1/gl1_lightmap.c:28` | `"metrics_vram.h"` | `"../../../backends/video/metrics_vram.h"` |
| `src/client/refresh/r_model.c:2` | `"metrics_vram.h"` | `"../../backends/video/metrics_vram.h"` |

**C. Files that need NO changes:**
- `src/backends/sound/deco/stb_vorbis.c` - standalone library (2 lines, no Quake dependencies)
- All `launcher/` files - already compile with their own minimal includes

### 0.3 Verification

```bash
./mkdc pc --rend soft     # test PC soft renderer
./mkdc pc --rend gl       # test PC GL renderer
./mkdc pc --arch 32 --rend soft  # test PC 32-bit
```

Build all four PC variants before touching Dreamcast.

### 0.4 Scope

| Category | Files | Changes |
|---|---|---|
| Makefile | 1 | 5 lines removed |
| Include paths corrected | 22 | ~34 `#include` directives |
| Common.h added explicitly | 11 | 11 new includes |
| **Total** | **~23 + Makefile** | |

---


### Naming Table

| Current | New | Files affected |
|---------|-----|----------------|
| `Bridge_CPU_*` | `CPU_*` | `cpu_*.c`, `cpu_main.c`, `arch_*.h`, soft renderer, `shared.c` |
| `Bridge_FS_*` | `IO_*` | `fs_main.c`, `fs_pc.c`, `fs_dc.c`, `bridge_fs.h` |
| `Bridge_GFX_*` | `GFX_*` | `gfx_gl_pc.c`, `gfx_pvr_dc.c`, renderers (gl1/soft), `vid_main.c` |
| `Bridge_In_*` | `HID_*` | `in_main.c`, `in_pc.c`, `in_dc.c`, `in_sdl_common.c` |
| `Bridge_RAM_*` | `MEM_*` | `ram_*.c`, `memory.h` (macros become direct), `wrappers.c`, `metrics_ram.c` |
| `Bridge_Snd_*` | `SND_*` | `snd_main.c`, `al_*.c`, `snd_null.c` |
| `Bridge_Music_*` | `MUS_*` | `snd_main.c`, `music_main.c`, `snd_null.c` |
| `Bridge_Sys_*` | `OS_*` | `sys_main.c`, `sys_pc.c`, `sys_dc.c` |
| `Bridge_Vid_*` | `Display_*` | `vid_main.c`, `vid_sdl_*.c` |
| `Bridge_VRAM_*` | `VRAM_*` | `metrics_vram.c`, `metrics_vram.h` |
| `bridge_*.h` | `hal_*.h` | 8 header files |
| `BRIDGE_METRICS_OBJS_` | `METRICS_OBJS_` | `objs_common.mk` |
| `BRIDGE_METRICS_STUB_OBJS_` | `METRICS_STUB_OBJS_` | `objs_common.mk` |

### Steps

1. Rename 8 bridge headers: `src/backends/bridge_*.h` → `src/backends/hal_*.h`
2. Update all `#include` references across the codebase
3. Rename all function definitions and calls using the table above
4. Rename `BRIDGE_METRICS_*` → `METRICS_*` in `objs_common.mk`
5. Update gdb scripts in `stuff/scripts/gdb/`
6. Update docs in `IA/`

**Scope**: ~68 files, ~700 function references. Mechanical (sed/rename).

---

## Phase 2: Eliminate Pass-Through Dispatchers

> **Prerequisite**: The old Tier system (proxy includes, module replacement) has already been removed. All code is native Makroncast. This phase eliminates the remaining unnecessary dispatcher indirections.

### Problem

Several `*_main.c` files are trivial wrappers that add no logic:

```c
// sys_main.c - 73 lines of 1:1 wrappers
void Sys_Init(void) { Bridge_Sys_Init(); }   // → OS_Init()
int  Sys_Milliseconds(void) { return Bridge_Sys_Milliseconds(); }  // → OS_Milliseconds()

// cpu_main.c - 11 lines total
void Sys_InitCPU(void) { Bridge_CPU_SetupFPU(); }  // → CPU_SetupFPU()

// snd_main.c - 93 lines of 1:1 wrappers
void Backend_Snd_Init(void) { Bridge_Snd_Init(&info); }  // → SND_Init()
```

These dispatchers exist only to decouple the engine API from the Bridge naming. After Phase 1, the naming is clean enough to eliminate them.

### Strategy

For each subsystem, evaluate whether the `*_main.c` dispatcher has real logic or is pure pass-through:

| File | Has real logic? | Action |
|------|----------------|--------|
| `cpu/cpu_main.c` | No (1 call) | Delete. Move `Sys_InitCPU` into `cpu_pc.c`/`cpu_dc.c` (link-time selection) |
| `system/sys_main.c` | No (all pass-through) | Delete. Implement `Sys_*` directly in `sys_pc.c`/`sys_dc.c` (link-time selection) |
| `sound/snd_main.c` | No (all pass-through) | Delete. The `Backend_Snd_*`/`Backend_Mus_*` API is replaced by direct `SND_*`/`MUS_*` calls |
| `input/in_main.c` | Yes (cvars, joystick curve, move logic) | Keep. Rename Bridge calls to `HID_*` |
| `video/vid_main.c` | Yes (GLimp interface, config setup) | Keep. Rename Bridge calls to `Display_*`/`GFX_*` |
| `filesystem/fs_main.c` | Yes (2353 lines of engine FS logic) | Keep. Split into submodules instead (Phase 4). Rename Bridge calls to `IO_*` |
| `ram/ram_main.c` | Yes (island init logic) | Keep. Rename Bridge calls to `MEM_*` |

After this, the architecture becomes:

```
For simple subsystems (CPU, System, Sound):
  Engine API call → *_pc.c / *_dc.c direct implementation (link-time selection)

For complex subsystems (Input, Video, Filesystem, Memory):
  Engine API call → *_main.c dispatcher → HAL_*() → *_pc.c / *_dc.c
```

### Network

`net_pc.c` / `net_dc.c` already use direct link-time selection (no bridge, no dispatcher). This confirms the pattern works.

---

## Phase 3: Consolidate Library Code

### 3.1 unzip / miniz

**Current**: 15 files in `src/common/unzip/` and `src/common/unzip/miniz/`. Included ad-hoc by `fs_main.c`. Uses raw stdio (not through `IO_*`).

**Plan**:
- Move to `src/libs/unzip/`
- Create `src/libs/unzip/unzip_api.h` that wraps MiniZip in a clean API:
  ```c
  typedef struct pk3_s pk3_t;
  pk3_t*  PK3_Open(const char *path);
  void    PK3_Close(pk3_t *pk3);
  int     PK3_NumFiles(pk3_t *pk3);
  int     PK3_FindFile(pk3_t *pk3, const char *name);
  int     PK3_ReadFile(pk3_t *pk3, int index, void *buffer, int size);
  ```
- Replace direct `unzOpen`/`unzReadCurrentFile`/etc. in `fs_main.c` with `PK3_*` calls
- `IOAPI_NO_64` stays in build flags for now

### 3.2 stb_vorbis / vorbis.h

**Current**:
- `src/backends/sound/deco/stb_vorbis.h` (5681 lines, bundled)
- `src/backends/sound/deco/stb_vorbis.c` (implementation stub)
- `src/backends/sound/deco/vorbis.h` - `OGG_*` API that duplicates `Music_*` API
- `src/backends/sound/deco/` - unclear name ("deco"? decoders?)

**Plan**:
- Rename `deco/` → `codecs/` (descriptive: "audio codecs")
- Move `stb_vorbis.h`/`.c` to `src/libs/stb_vorbis/` (generic library location)
- Eliminate `vorbis.h` (`OGG_*` API). The `Music_*` API in `music_main.c` is the canonical one:
  - `OGG_InitTrackList()` → `Music_InitTrackList()` (already exists)
  - `OGG_PlayTrack()` → `Music_PlayTrack()` (already exists)
  - `OGG_Stream()` → already calls `Music_Stream()` internally
  - `OGG_LoadAsWav()` → move to `files/ogg.c` as a static/internal function, remove from header
- Update `fs_main.c` to not include `vorbis.h` (it only needed `OGG_LoadAsWav`)

### 3.3 AL directory naming

**Current**: `src/backends/sound/AL/al_main.c`, `al_pc.c`, `al_dc.c`, `al_common.h`.

The `AL/` directory name is fine (OpenAL), but `al_main.c` is misleading: it implements shared Bridge functions, not the "main" entry point.

**Plan**:
- Rename `al_main.c` → `al_shared.c` (shared OpenAL logic: buffer tracking, upload, RawSamples)
- Keep `al_pc.c` and `al_dc.c` as-is (platform init/shutdown + `SND_*` implementation)
- Remove `#include "stb_vorbis.h"` from `al_common.h` - it is only needed in `music_main.c` and `files/ogg.c`

### 3.4 music_null.c header comment

**Current**: Line 1 says `"Makroncast - ogg_null.c"`.
**Fix**: Update comment to match filename.

---

## Phase 4: Split `fs_main.c`

**Current**: `src/backends/filesystem/fs_main.c` - 2353 lines mixing:
- PAK file handling
- PK3 (ZIP) file handling  
- Search path management
- High-level `FS_*` API
- Low-level `IO_*` (Bridge_FS_*) calls

**Plan**: Split into focused modules:

| New file | Contents | ~Lines |
|----------|----------|--------|
| `fs_main.c` | Engine API (`FS_*`), search paths, init/shutdown | ~600 |
| `fs_pak.c` | PAK format open/read/close | ~400 |
| `fs_pk3.c` | PK3 format open/read/close (uses `PK3_*` from Phase 3) | ~500 |
| `fs_io.c` | Low-level `IO_*` wrappers (rename from Bridge_FS_*) | ~200 |

---

## Risk & Effort Estimate

| Phase | Files changed | Effort | Risk | Test strategy |
|-------|--------------|--------|------|---------------|
| 0 | ~24 | Medium | Medium | `./mkdc pc --rend soft` + `./mkdc pc --rend gl` (both 32/64) |
| 1 | ~68 | Medium (mechanical but large) | Low | Build PC debug+release, Dreamcast, run game |
| 2 | ~14 | Small | Medium | Link-time errors if wrong; verify both platforms build |
| 3 | ~25 | Medium | Medium | Test PK3 loading, OGG playback, ADPCM |
| 4 | ~5 (+3 new) | Medium | Medium-High | Full filesystem test: PAK, PK3, search paths |

Total estimate: **2-4 days** for a careful implementation with testing.

---

## Suggested Order

```
Phase 0 → Phase 1 → Phase 2 → Phase 3 → Phase 4
```

Phase 0 MUST go first - explicit includes are a prerequisite for renaming Bridge_* headers (Phase 1) and for safely touching any file. Phase 2 and 3 can be done in parallel after Phase 1. Phase 4 depends on Phase 3 (PK3 API).

---

## Appendix: Detailed Name Mapping

### CPU (`bridge_cpu.h` → `hal_cpu.h`)
```
Bridge_CPU_SetupFPU               → CPU_SetupFPU
Bridge_CPU_Memcpy32               → CPU_Memcpy32
Bridge_CPU_Memset                  → CPU_Memset
Bridge_CPU_Memset16                → CPU_Memset16
Bridge_CPU_Memset32                → CPU_Memset32
Bridge_CPU_FlushCache              → CPU_FlushCache
Bridge_CPU_Prefetch                → CPU_Prefetch
Bridge_CPU_ConcatTransforms        → CPU_ConcatTransforms
Bridge_CPU_LoadAliasTransform      → CPU_LoadAliasTransform
Bridge_CPU_TransformAliasVertex    → CPU_TransformAliasVertex
Bridge_CPU_LoadViewBasis           → CPU_LoadViewBasis
Bridge_CPU_TransformVector         → CPU_TransformVector
Bridge_CPU_RotateBmodel            → CPU_RotateBmodel
Bridge_CPU_BuildAliasTransform     → CPU_BuildAliasTransform
```

Then remove the `#define Sys_SetupFPU Bridge_CPU_SetupFPU` macros in `arch_*.h` - they become direct `CPU_SetupFPU()` calls.

### Filesystem I/O (`bridge_fs.h` → `hal_io.h`)
```
Bridge_FS_FOpen   → IO_FOpen
Bridge_FS_FRead   → IO_FRead
Bridge_FS_FSeek   → IO_FSeek
Bridge_FS_FTell   → IO_FTell
Bridge_FS_FClose  → IO_FClose
```

### GFX (`bridge_gfx.h` → `hal_gfx.h`)
```
Bridge_GFX_Init             → GFX_Init
Bridge_GFX_Shutdown         → GFX_Shutdown
Bridge_GFX_SetBlend         → GFX_SetBlend
Bridge_GFX_SetCull          → GFX_SetCull
Bridge_GFX_SetDepth         → GFX_SetDepth
Bridge_GFX_SetScissor       → GFX_SetScissor
Bridge_GFX_Tex_Upload       → GFX_TexUpload
Bridge_GFX_Tex_Bind         → GFX_TexBind
Bridge_GFX_Tex_Free         → GFX_TexFree
Bridge_GFX_BeginFrame       → GFX_BeginFrame
Bridge_GFX_EndFrame         → GFX_EndFrame
Bridge_GFX_GetDrawableSize  → GFX_GetDrawableSize
Bridge_GFX_BeginScene       → GFX_BeginScene
Bridge_GFX_EndScene         → GFX_EndScene
Bridge_GFX_SetPalette       → GFX_SetPalette
Bridge_GFX_DrawQuad2D       → GFX_DrawQuad2D
Bridge_GFX_InitSoftwareBuffer   → GFX_InitSoftwareBuffer
Bridge_GFX_ShutdownSoftwareBuffer → GFX_ShutdownSoftwareBuffer
Bridge_GFX_ReserveVRAM      → GFX_ReserveVRAM (DC only)
Bridge_GFX_ReleaseVRAM      → GFX_ReleaseVRAM (DC only)
Bridge_GFX_GetReservedVRAM  → GFX_GetReservedVRAM (DC only)
Bridge_GFX_DrawWorld        → GFX_DrawWorld
Bridge_GFX_DrawEntity       → GFX_DrawEntity
```

### Input/HID (`bridge_input.h` → `hal_hid.h`)
```
Bridge_In_Init          → HID_Init
Bridge_In_Shutdown      → HID_Shutdown
Bridge_In_Update        → HID_Update
Bridge_In_Read          → HID_Read
Bridge_In_UpdateCommon  → HID_UpdateCommon
```

Additional functions found in in_pc.c/in_sdl_common.c:
```
Bridge_In_TranslateKey       → HID_TranslateKey
Bridge_In_IsSpecialKey       → HID_IsSpecialKey
Bridge_In_HandleJoystickEvent → HID_HandleJoystickEvent
```

### RAM / Memory (`bridge_ram.h` → `hal_mem.h`)
```
Bridge_RAM_Init         → MEM_Init
Bridge_RAM_Alloc        → MEM_Alloc
Bridge_RAM_Free         → MEM_Free
... (all 40+ functions)
```

The existing `#define Mem_* Bridge_RAM_*` macros in `memory.h` become redundant aliases. Decide: keep `Mem_*` as the engine-facing API or switch to `MEM_*` directly. Since the engine already uses `Mem_Alloc`, `Mem_Free`, etc., keep `Mem_*` as the public API and make `MEM_*` the implementation:

```c
// memory.h
#define Mem_Alloc    MEM_Alloc    // was: Bridge_RAM_Alloc
#define Mem_Free     MEM_Free     // was: Bridge_RAM_Free
```

### Sound (`bridge_sound.h` → `hal_snd.h`)
```
Bridge_Snd_Init        → SND_Init
Bridge_Snd_Shutdown    → SND_Shutdown
Bridge_Snd_Paint       → SND_Paint
Bridge_Snd_Update      → SND_Update
Bridge_Snd_Submit      → SND_Submit
Bridge_Snd_GetSamples  → SND_GetSamples
Bridge_Snd_RawSamples  → SND_RawSamples
```

### Music (`bridge_sound.h`)
```
Bridge_Music_Play      → MUS_Play
Bridge_Music_Stop      → MUS_Stop
Bridge_Music_Pause     → MUS_Pause
Bridge_Music_SetVolume → MUS_SetVolume
Bridge_Music_Update    → MUS_Update
```

### System / OS (`bridge_system.h` → `hal_os.h`)
```
Bridge_Sys_Init            → OS_Init
Bridge_Sys_Shutdown        → OS_Shutdown
Bridge_Sys_Milliseconds    → OS_Milliseconds
Bridge_Sys_DebugPrintf     → OS_DebugPrintf
Bridge_Sys_Error           → OS_Error
Bridge_Sys_Quit            → OS_Quit
Bridge_Sys_Reboot          → OS_Reboot
```

### Video / Display (`bridge_video.h` → `hal_display.h`)
```
Bridge_Vid_Init             → Display_Init
Bridge_Vid_Shutdown         → Display_Shutdown
Bridge_Vid_InitGraphics     → Display_InitGraphics
Bridge_Vid_ShutdownGraphics  → Display_ShutdownGraphics
Bridge_Vid_SwapBuffers      → Display_SwapBuffers
Bridge_Vid_GetRefreshRate   → Display_GetRefreshRate
Bridge_Vid_GetDesktopMode   → Display_GetDesktopMode
Bridge_Vid_AppActivate      → Display_AppActivate
Bridge_Vid_GrabInput        → Display_GrabInput
```

### VRAM Metrics (`metrics_vram.h`)
```
Bridge_VRAM_Account         → VRAM_Account
Bridge_VRAM_Disaccount      → VRAM_Disaccount
Bridge_VRAM_GetUsed         → VRAM_GetUsed
Bridge_VRAM_GetBpp          → VRAM_GetBpp
Bridge_VRAM_ComputeImageBytes → VRAM_ComputeImageBytes
Bridge_VRAM_AccountLightmap → VRAM_AccountLightmap
Bridge_VRAM_ResetLightmaps  → VRAM_ResetLightmaps
Bridge_VRAM_Recompute       → VRAM_Recompute
Bridge_VRAM_CvarsInit       → VRAM_CvarsInit
Bridge_VRAM_PublishMetrics  → VRAM_PublishMetrics
```
