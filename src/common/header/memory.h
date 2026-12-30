/*
 * Makroncast - memory.h
 * 
 * [Native Makroncast Module]
 * 
 * Quake II Unified Memory & Buffer Wrapper for Makroncast.
 * Maps Quake II's internal memory management calls to the bridge_ram
 * backend (ram_pc on PC, ram_dc on Dreamcast) and provides optimized
 * Sizebuf logic for the SH-4.
 */

#ifndef Q_MEMORY_H
#define Q_MEMORY_H

// Prevent Yamagi's zone.h from being included to avoid conflicts.
// We provide all necessary Z_* wrappers below.
#define CO_ZONE_H

#include "shared.h"
#include "../../backends/hal_ram.h"
#include <stdbool.h>
#include <string.h>
#include <stdint.h>

/*
 * Forwarding macros - route all legacy Mem_* calls through the bridge.
 * Only the backend implementation files (ram/ram_*.c) link directly to ramcast.
 */
#define Mem_GetTotalRAM             MEM_GetTotalRAM
#define Mem_InitIslands             MEM_InitIslands

#define Mem_Alloc                   MEM_Alloc
#define Mem_Calloc                  MEM_Calloc
#define Mem_Realloc                 MEM_Realloc
#define Mem_Free                    MEM_Free
#define Mem_StrDup                  MEM_StrDup

#define Mem_AllocTagged             MEM_AllocTagged
#define Mem_CallocTagged            MEM_CallocTagged
#define Mem_FreeTag                 MEM_FreeTag
#define Mem_EraseTag                MEM_EraseTag
#define Mem_GetUsedByTag            MEM_GetUsedByTag

#define Mem_CreateIsland            MEM_CreateIsland
#define Mem_IslandAlloc             MEM_IslandAlloc
#define Mem_ClearIsland             MEM_ClearIsland
#define Mem_EraseIsland             MEM_EraseIsland
#define Mem_IslandMark              MEM_IslandMark
#define Mem_IslandRelease           MEM_IslandRelease
#define Mem_IslandHighMark          MEM_IslandHighMark
#define Mem_IslandAllocHigh         MEM_IslandAllocHigh
#define Mem_IslandHighRelease       MEM_IslandHighRelease
#define Mem_DestroyIsland           MEM_DestroyIsland
#define Mem_SetFallback             MEM_SetFallback
#define Mem_FindIsland              MEM_FindIsland
#define Mem_Owns                    MEM_Owns
#define Mem_IsManaged               MEM_IsManaged
#define Mem_IsIslandPtr             MEM_IsIslandPtr
#define Mem_IsReady                 MEM_IsReady

#define Mem_GetIslandUsed           MEM_GetIslandUsed
#define Mem_GetIslandCapacity       MEM_GetIslandCapacity
#define Mem_GetIslandFree           MEM_GetIslandFree
#define Mem_GetManagedUsed          MEM_GetManagedUsed
#define Mem_GetManagedCapacity      MEM_GetManagedCapacity
#define Mem_GetTotalUsed            MEM_GetTotalUsed

#define Mem_AllocAdaptive           MEM_AllocAdaptive
#define Mem_CheckGuards             MEM_CheckGuards
#define Mem_CheckAllGuards          MEM_CheckAllGuards
#define Mem_AnalyzeFragmentation    MEM_AnalyzeFragmentation

#define Mem_Set                     MEM_Set
#define Mem_Set8                    MEM_Set8
#define Mem_Set16                   MEM_Set16
#define Mem_Set32                   MEM_Set32
#define Mem_Copy                    MEM_Copy
#define Mem_Move                    MEM_Move
#define Mem_Zero                    MEM_Zero
#define Mem_ZeroSQ                  MEM_ZeroSQ
#define Mem_CopySQ                  MEM_CopySQ
#define Mem_CopyVRAM                MEM_CopyVRAM
#define Mem_Upload8to16             MEM_Upload8to16

#define Mem_Stats                   MEM_Stats
#define Mem_DumpMap                 MEM_DumpMap
#define Mem_DumpTag                 MEM_DumpTag
#define mem_format_size             MEM_FormatSize

/* Buffer API */
#define Mem_BufferCreate            MEM_BufferCreate
#define Mem_BufferCreateDynamic     MEM_BufferCreateDynamic
#define Mem_BufferData              MEM_BufferData
#define Mem_BufferName              MEM_BufferName
#define Mem_BufferSize              MEM_BufferSize
#define Mem_BufferCapacity          MEM_BufferCapacity
#define Mem_BufferTag               MEM_BufferTag
#define Mem_BufferType              MEM_BufferType
#define Mem_BufferIsland            MEM_BufferIsland
#define Mem_BufferLoad              MEM_BufferLoad
#define Mem_BufferZero              MEM_BufferZero
#define Mem_BufferFill              MEM_BufferFill
#define Mem_BufferResize            MEM_BufferResize
#define Mem_BufferDestroy           MEM_BufferDestroy
#define Mem_BufferFind              MEM_BufferFind
#define Mem_BufferFirst             MEM_BufferFirst
#define Mem_BufferNext              MEM_BufferNext
#define Mem_BufferCount             MEM_BufferCount
#define Mem_DumpBuffers             MEM_DumpBuffers
#define Mem_DumpAllBuffers          MEM_DumpAllBuffers
#define Mem_IslandLock              MEM_IslandLock
#define Mem_IslandUnlock            MEM_IslandUnlock

/* Named Region API */
#define Mem_RegionCreate            MEM_RegionCreate
#define Mem_RegionDestroy           MEM_RegionDestroy
#define Mem_RegionClear             MEM_RegionClear
#define Mem_RegionCommit            MEM_RegionCommit
#define Mem_RegionReset             MEM_RegionReset
#define Mem_RegionUsed              MEM_RegionUsed
#define Mem_RegionSize              MEM_RegionSize
#define Mem_RegionName              MEM_RegionName
#define Mem_RegionFirst             MEM_RegionFirst
#define Mem_RegionNext              MEM_RegionNext
#define Mem_ZoneRegionTrack         MEM_ZoneRegionTrack
#define Mem_ZoneRegionUntrack       MEM_ZoneRegionUntrack
#define Mem_RegionClearTracked      MEM_RegionClearTracked
#define Mem_RegionTrackHunk         MEM_RegionTrackHunk

/*
 * Memory Tags (Quake II Specific)
 * These are shifted to avoid collision with ramcast internal tags (0-1024).
 * 
 * Note: TAG_GAME and TAG_LEVEL are defined to match Yamagi Quake II's 
 * legacy values (765/766) to avoid redefinition warnings in game headers.
 * They are intercepted in Z_TagMalloc/Z_FreeTags and mapped to bridge tags.
 */
#define TAG_NONE			RAM_TAG_NONE
#define TAG_UI				(RAM_TAG_USER_BASE + 1)
#define TAG_MODEL			(RAM_TAG_USER_BASE + 2)
#define TAG_MAP				(RAM_TAG_USER_BASE + 3)
#define TAG_TEXTURE			(RAM_TAG_USER_BASE + 4)
#define TAG_FILESYSTEM		(RAM_TAG_USER_BASE + 5)
#define TAG_RENDER_STATIC	(RAM_TAG_USER_BASE + 6)
#define TAG_FRAMEBUFFER		(RAM_TAG_USER_BASE + 7)
#define TAG_RENDER_TEMP		(RAM_TAG_USER_BASE + 8)
#define TAG_SURFACE_CACHE	(RAM_TAG_USER_BASE + 9)
#define TAG_RENDERER		(RAM_TAG_USER_BASE + 22) /* Renderer Global Tables */
#define TAG_CINEMATIC		(RAM_TAG_USER_BASE + 10)
#define TAG_SOUND			(RAM_TAG_USER_BASE + 11)
#define TAG_CMD				(RAM_TAG_USER_BASE + 12)
#define TAG_CVAR			(RAM_TAG_USER_BASE + 13)
#define TAG_LIBS			(RAM_TAG_USER_BASE + 14)
#define TAG_CLIENT			(RAM_TAG_USER_BASE + 15)
#define TAG_TEMP			(RAM_TAG_USER_BASE + 16)
#define TAG_VAR				(RAM_TAG_USER_BASE + 17)

/* Legacy Tag Interception */
#define TAG_GAME			765
#define TAG_LEVEL			766

#define MK_TAG_GAME			(RAM_TAG_USER_BASE + 18)
#define MK_TAG_LEVEL		(RAM_TAG_USER_BASE + 19)

#define TAG_GLOBALS			(RAM_TAG_USER_BASE + 20)
#define TAG_SYSTEM			(RAM_TAG_USER_BASE + 21)

/* VMU saves: plain-C payload on the managed heap (10 KB typical,
   unit stash capped ~20 KB). Transient: freed after writing to VMU
   (payload) or on new game / wipe / load (stash). Never on hunk. */
#define TAG_SAVEGAME		(RAM_TAG_USER_BASE + 23)

/*
 * Global Memory Islands (Direct Access)
 */
extern mem_island_t globals_island;			/* StaticPool: globals + FS cache (fused) */
extern mem_island_t hunk_island;            /* The Hunk (Map Data) */

/*
 * Hunk buffer invalidation
 *
 * The hunk-island scratch buffers (fatpvs, pvs_decompressed) must be
 * re-created after every Mem_ClearIsland(hunk_island), or their stale
 * handles would point into reclaimed memory. Mem_InvalidateHunkBuffers()
 * nulls those handles and MUST be called immediately before each hunk
 * clear (currently sv_main.c and collision.c).
 *
 * The client-side buffers (cls_parse_entities, r_particles, cls_particles)
 * are intentionally NOT in the hunk: they are read every frame and a live
 * map transition would leave them stale (this crashed AL_AddLoopSounds on
 * the 3rd map change), so they live in the managed heap instead.
 */
void Mem_InvalidateHunkBuffers(void);

/* Debug-only ramcast companion hooks (weak defaults live in wrappers.c). */
#ifdef DEBUG_BUILD
void Mem_DebugLeakReport(void);
void Mem_DebugCrashDump(void);
void Mem_DebugCheck(void);
void Mem_DebugCanaryReport(void);
#endif
void SV_ResetFatPVSBuffer(void);
void Mod_ResetPVSBuffer(void);

/* Persistent-prefix map reset. Model pools loaded once into the low hunk
 * mark that prefix with Hunk_SetPreserveMark(); every map transition
 * rewinds the low bump to it (instead of clearing the whole island) and
 * resets high-end temporaries. Mark 0 behaves like the old full clear. */
void Hunk_SetPreserveMark(size_t mark);
size_t Hunk_GetPreserveMark(void);
void Hunk_ResetMap(void);

/*
 * Z_Malloc / Z_TagMalloc Wrappers
 * Direct mapping to bridge backend managed heap.
 */
static inline void Z_Init(void) { }
static inline void Z_Free(void *ptr) { MEM_Free(ptr); }
static inline void Z_FreeTags(unsigned short tag) { 
	if (tag == 765) tag = MK_TAG_GAME;
	else if (tag == 766) tag = MK_TAG_LEVEL;
	MEM_FreeTag((int)tag); 
}
static inline void *Z_Malloc(size_t size) {
	return MEM_CallocTagged(1, size, TAG_VAR);
}
static inline void *Z_AllocRaw(size_t size) {
	return MEM_AllocTagged(size, TAG_VAR);
}
static inline void *Z_TagMalloc(size_t size, unsigned short tag) { 
	if (tag == 765) tag = MK_TAG_GAME;
	else if (tag == 766) tag = MK_TAG_LEVEL;
	return MEM_CallocTagged(1, size, (int)tag); 
}
static inline void *Z_TagAllocRaw(size_t size, unsigned short tag) {
	if (tag == 765) tag = MK_TAG_GAME;
	else if (tag == 766) tag = MK_TAG_LEVEL;
	return MEM_AllocTagged(size, (int)tag);
}
static inline void *Z_Realloc(void *ptr, size_t size) {
	if (!ptr) return MEM_CallocTagged(1, size, TAG_VAR);
	return MEM_Realloc(ptr, size);
}
static inline void *Z_TagRealloc(void *ptr, size_t size, unsigned short tag) { return MEM_Realloc(ptr, size); }
static inline size_t Z_BlockSize(void *ptr) { return MEM_BlockSize(ptr); }
static inline void Z_Stats_f(void) { MEM_Stats(); }

/* Legacy / Compat macros */
#define Z_Calloc(size)					MEM_CallocTagged(1, (size), TAG_VAR)
#define Z_TagCalloc(size, tag)			MEM_CallocTagged(1, (size), (tag))

/*
 * Standard C memory functions are redirected to ramcast via
 * linker --wrap (see WRAP_LDFLAGS in objs.mk). This ensures
 * malloc/free/calloc/realloc from ALL code (minizip, unzip, Quake, KOS)
 * goes through ramcast for unified memory management.
 */

/*
 * Hunk Wrappers (Optimized for Dreamcast Sequential Islands)
 */
void *Hunk_Begin_f(size_t maxsize);
void *Hunk_Alloc_f(size_t size);
size_t Hunk_End_f(void);
size_t Hunk_HighMark_f(void);
void *Hunk_HighAlloc_f(size_t size);
int Hunk_HighRelease_f(size_t mark);
void Hunk_HighReset_f(void);
 
 #define Hunk_Begin(maxsize)				Hunk_Begin_f(maxsize)
 #define Hunk_BeginTag(maxsize, tag)		Hunk_Begin_f(maxsize) 
 
 /* We align the size to 32 bytes to ensure the NEXT allocation in the island is also aligned */
 #define HUNK_ALIGN_SIZE(x)				ALIGN_UP(x, 32)
 
 #define Hunk_Alloc(size)				Hunk_Alloc_f(size)
 #define Hunk_TagAlloc(size, tag)		Hunk_Alloc_f(size)
#define Hunk_Free(ptr)					((void)(ptr))
#define Hunk_End()						Hunk_End_f()
#define Hunk_HighMark()				Hunk_HighMark_f()
#define Hunk_HighAlloc(size)			Hunk_HighAlloc_f(size)
#define Hunk_HighRelease(mark)			Hunk_HighRelease_f(mark)
#define Hunk_HighReset()				Hunk_HighReset_f()

/* Shared MCBSP streaming scratch (collision + renderer loaders):
 * one cached zone block, allocated on first map load and reused by
 * every load. Never freed: alloc/free per load fails on DC once the
 * precache has fragmented/consumed the zone (64 KB contiguous). */
byte *Mem_GetMCBScratch(int bytes);

/*
 * Cinema arena (see wrappers.c): while a blocking cinematic player runs,
 * large third-party mallocs are served from the hunk instead of the
 * managed heap. Set around roq_play; the free side needs no handling
 * (island pointers are no-ops in __wrap_free).
 */
void MEM_CinemaArena(qboolean on);

/*
 * Wrap policy (see wrappers.c): registers TAG_LIBS plus the cinema-arena
 * fallback with libramcast_wrap. Call once after MEM_InitIslands().
 */
void MEM_WrapInit(void);

/*
 * Statistics
 */
#define Mem_Check   MEM_Check
void Mem_Analyze_f(void);
void Mem_Check_f(void);
void Mem_Buffers_f(void);
void Mem_BufferFind_f(void);
void Mem_Regions_f(void);

/*
 * Sizebuf Logic (Game Side)
 */
YQ2_ATTR_NORETURN_FUNCPTR void Com_Error(int code, const char *fmt, ...) PRINTF_ATTR(2, 3);

typedef struct sizebuf_s {
	qboolean	allowoverflow;
	qboolean	overflowed;
	byte	*data;
	int		maxsize;
	int		cursize;
	int		readcount;
} sizebuf_t;

static inline void SZ_Init(sizebuf_t *buf, byte *data, int length) {
	MEM_Zero(buf, sizeof(*buf));
	buf->data = data;
	buf->maxsize = length;
}

static inline void SZ_Clear(sizebuf_t *buf) {
	buf->cursize = 0;
	buf->readcount = 0;
	buf->overflowed = false;
}

static inline void *SZ_GetSpace(sizebuf_t *buf, int length) {
	void *data;

	if (buf->cursize + length > buf->maxsize) {
		if (!buf->allowoverflow) {
			Com_Error(ERR_FATAL, "SZ_GetSpace: overflow without allowoverflow set");
		}
		if (length > buf->maxsize) {
			Com_Error(ERR_FATAL, "SZ_GetSpace: %i is > full buffer size %i",
				length, buf->maxsize);
		}
		SZ_Clear(buf);
		buf->overflowed = true;
	}

	data = buf->data + buf->cursize;
	buf->cursize += length;
	return data;
}

static inline void SZ_Write(sizebuf_t *buf, const void *data, int length) {
	if (length > 0) {
		void *space = SZ_GetSpace(buf, length);
		if (space) {
			MEM_Copy(space, data, length);
		}
	}
}

static inline void SZ_Print(sizebuf_t *buf, const char *data) {
	int len = data ? (int)strlen(data) : 0;
	
	if (buf->cursize > 0 && buf->data[buf->cursize - 1] == 0) {
		buf->cursize--;
	}

	if (buf->cursize + len + 1 > buf->maxsize) {
		buf->overflowed = true;
		return;
	}

	MEM_Copy(buf->data + buf->cursize, data, len + 1);
	buf->cursize += len + 1;
}

#endif /* Q_MEMORY_H */
