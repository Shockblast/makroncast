/*
 * Makroncast - hal_ram.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#ifndef BRIDGE_RAM_H
#define BRIDGE_RAM_H

#include <stddef.h>
#include <stdint.h>

/* Memory statistics struct (must stay ABI-identical to ramcast MemStats
 * in ramcast/include/ramcast/memory.h: same fields, same order). */
typedef struct {
	size_t total_ram;
	size_t total_used;
	size_t total_free;
	size_t total_islands;
	size_t managed_used;
	size_t managed_free;
	size_t total_reserved; /* pool carved into islands (floor offset) */
	int    fragmentation_score;
	size_t largest_free_block; /* largest free managed-heap block */
} MemStats;

/*
 * RAM/Memory Backend Interface (Bridge)
 * Implemented by ram_pc.c, ram_dc.c
 *
 * All functions use the MEM_ prefix to avoid naming
 * conflicts with the underlying library (ramcast).
 * The memory.h header provides Mem_* inline wrappers.
 */

/* ── Opaque island handle ── */
typedef void *mem_island_t;

/* ── Opaque buffer handle ── */
typedef void *mem_buffer_t;

/* ── Opaque named-region handle (sub-range inside an island) ── */
typedef void *mem_region_t;

/* ── Island type ── */
typedef enum {
	ISL_STATIC    = 0,
	ISL_TRANSIENT = 1
} mem_type_t;

/* ── Buffer type ── */
typedef enum {
	BUF_STATIC  = 0,
	BUF_DYNAMIC = 1
} mem_buf_type_t;

/* ── Tag constants ── */
#define RAM_TAG_NONE       0
#define RAM_TAG_SYSTEM     1
#define RAM_TAG_ENTITIES   2
#define RAM_TAG_USER_BASE  1025

/* ── Size helpers ── */
#define MEM_KB(x) ((size_t)(x) * 1024)
#define MEM_MB(x) ((size_t)(x) * 1024 * 1024)

/* ── Compiler attributes ── */
#define MEM_ATTR_MALLOC          __attribute__((__malloc__))
#define MEM_ATTR_RETURNS_NONNULL __attribute__((returns_nonnull))
#define MEM_ATTR_INLINE          __always_inline
#define MEM_ATTR_NORETURN        __attribute__((noreturn))
#define MEM_ATTR_HOT             __attribute__((hot))
#define MEM_ATTR_COLD            __attribute__((cold))
#define MEM_ATTR_PURE            __attribute__((pure))
#define MEM_ATTR_CONST           __attribute__((const))

/* ── Alignment helpers ── */
#define SH4_CACHE_LINE 32

#define MEM_ALIGN_SIZE(size, align) \
	(((size) + ((align) - 1)) & ~((align) - 1))

#define MEM_ALIGN_32(x) \
	(((x) + (SH4_CACHE_LINE - 1)) & ~(SH4_CACHE_LINE - 1))

#define MEM_IS_ALIGNED(ptr, align) \
	(((uintptr_t)(ptr) & ((align) - 1)) == 0)

#define MEM_ALIGN_UP(ptr, align) \
	((void *)(((uintptr_t)(ptr) + ((align) - 1)) & ~((align) - 1)))

#define MEM_ALIGNAS_SIZE(SIZE)  __attribute__((__aligned__(SIZE)))
#define MEM_ALIGNAS_TYPE(TYPE)  __attribute__((__aligned__(__alignof__(TYPE))))
#define MEM_PACKED              __attribute__((packed))

/* ── Branch prediction ── */
#define MEM_LIKELY(x)   __builtin_expect(!!(x), 1)
#define MEM_UNLIKELY(x) __builtin_expect(!!(x), 0)

/* ── Generic alignment convenience aliases ── */
#define ALIGN_UP(x, align)      MEM_ALIGN_SIZE(x, align)
#define ALIGN_CACHE(x)          MEM_ALIGN_SIZE(x, ARCH_CACHE_LINE)
#define ALIGN_32(x)             MEM_ALIGN_32(x)
#define ALIGN_4(x)              MEM_ALIGN_SIZE(x, 4)
#define IS_ALIGNED(x, align)    MEM_IS_ALIGNED(x, align)

/* ================================================================
 *  INITIALIZATION
 * ================================================================ */
size_t   MEM_GetTotalRAM(void);
int      MEM_InitIslands(size_t total_ram, size_t heap_size, size_t stack_margin);

/* ================================================================
 *  CORE ALLOCATION
 * ================================================================ */
void *   MEM_Alloc(size_t size)             MEM_ATTR_MALLOC;
void *   MEM_Calloc(size_t n, size_t size)  MEM_ATTR_MALLOC;
void *   MEM_Realloc(void *ptr, size_t size);
void     MEM_Free(void *ptr);
size_t   MEM_BlockSize(void *ptr);
char *   MEM_StrDup(const char *str)        MEM_ATTR_MALLOC;

/* ================================================================
 *  TAGGED ALLOCATION
 * ================================================================ */
void *   MEM_AllocTagged(size_t size, int tag) MEM_ATTR_MALLOC;
void *   MEM_CallocTagged(size_t n, size_t size, int tag) MEM_ATTR_MALLOC;
void     MEM_FreeTag(int tag);
void     MEM_EraseTag(int tag);
size_t   MEM_GetUsedByTag(int tag);
void     MEM_GetTagStats(MemStats *stats, int tag);

/* ================================================================
 *  ISLAND MANAGEMENT
 * ================================================================ */
mem_island_t MEM_CreateIsland(const char *name, size_t size, int tag, mem_type_t type);
void *   MEM_IslandAlloc(mem_island_t island, size_t size);
void     MEM_ClearIsland(mem_island_t island);
void     MEM_EraseIsland(mem_island_t island);
size_t   MEM_IslandMark(mem_island_t island);
int      MEM_IslandRelease(mem_island_t island, size_t mark);
size_t   MEM_IslandHighMark(mem_island_t island);
void *   MEM_IslandAllocHigh(mem_island_t island, size_t size);
int      MEM_IslandHighRelease(mem_island_t island, size_t mark);
void     MEM_DestroyIsland(mem_island_t island);
void     MEM_SetFallback(mem_island_t primary, mem_island_t fallback);
/* Finds an island by name ("System" = managed heap). NULL if not found. */
mem_island_t MEM_FindIsland(const char *name);

/* Ownership queries (snapshot, no lock). For malloc/free wrappers. */
int      MEM_Owns(const void *ptr);
int      MEM_IsManaged(const void *ptr);
int      MEM_IsIslandPtr(const void *ptr);
int      MEM_IsReady(void);

size_t   MEM_GetIslandUsed(int tag);
size_t   MEM_GetIslandCapacity(int tag);
size_t   MEM_GetIslandFree(int tag);
void     MEM_GetIslandStats(int tag, size_t *used, size_t *cap);
size_t   MEM_GetTotalUsed(void);

/* Managed heap (default Mem_Alloc pool, not a tagged island) */
size_t   MEM_GetManagedUsed(void);
size_t   MEM_GetManagedCapacity(void);
void     MEM_GetManagedStats(size_t *used, size_t *cap);
void     MEM_GetMetricsPoolStats(int tag_global, int tag_hunk,
	size_t *global_used, size_t *global_cap,
	size_t *zone_used, size_t *zone_cap,
	size_t *hunk_used, size_t *hunk_cap);

/* ================================================================
 *  ADAPTIVE / PROTECTION
 * ================================================================ */
void *   MEM_AllocAdaptive(size_t size, int primary_tag, int fallback_tag);
int      MEM_CheckGuards(mem_island_t island);
int      MEM_CheckAllGuards(void);
void     MEM_Check(const char *msg);
int      MEM_AnalyzeFragmentation(size_t *largest_free_block, size_t *total_free_bytes);

/* ================================================================
 *  OPTIMIZED MEMORY OPERATIONS
 * ================================================================ */
void *   MEM_Set(void *dest, int val, size_t count);
void *   MEM_Set8(void *dest, uint8_t val, size_t count);
void *   MEM_Set16(void *dest, uint16_t val, size_t count);
void *   MEM_Set32(void *dest, uint32_t val, size_t count);
void *   MEM_Copy(void *dest, const void *src, size_t count);
void *   MEM_Move(void *dest, const void *src, size_t count);
void     MEM_Zero(void *dest, size_t size);

/* SH-4 Store Queue acceleration (no-op on PC) */
void     MEM_ZeroSQ(void *dest, size_t size);
void     MEM_CopySQ(void *dest, const void *src, size_t size);
void     MEM_CopyVRAM(void *dest, const void *src, size_t size);
void     MEM_Upload8to16(void *vram_dest, const void *src_8bpp,
                                int width, int height, int dest_stride,
                                const uint16_t *lut_rgb565);

/* ================================================================
 *  STATISTICS & DEBUG
 * ================================================================ */
void          MEM_Stats(void);
void          MEM_DumpMap(void);
void          MEM_DumpTag(int tag, size_t min_size);
typedef void (*mem_emit_fn)(const char *line);
void          MEM_StatsEmit(mem_emit_fn emit);
void          MEM_DumpTagEmit(int tag, size_t min_size, mem_emit_fn emit);
void          MEM_DumpMapEmit(mem_emit_fn emit);
const char *  MEM_FormatSize(size_t bytes);

/* ================================================================
 *  BUFFER API (named, taggable buffers within islands)
 * ================================================================ */

/* Creation */
mem_buffer_t MEM_BufferCreate(mem_island_t island, const char *name, size_t size, int tag);
mem_buffer_t MEM_BufferCreateDynamic(const char *name, size_t initial_size, size_t max_size, int tag);

/* Accessors */
void            *MEM_BufferData(mem_buffer_t buf);
const char      *MEM_BufferName(mem_buffer_t buf);
size_t           MEM_BufferSize(mem_buffer_t buf);
size_t           MEM_BufferCapacity(mem_buffer_t buf);
int              MEM_BufferTag(mem_buffer_t buf);
mem_buf_type_t   MEM_BufferType(mem_buffer_t buf);
mem_island_t     MEM_BufferIsland(mem_buffer_t buf);

/* Operations */
void  MEM_BufferLoad(mem_buffer_t buf, const void *data, size_t size);
void  MEM_BufferZero(mem_buffer_t buf);
void  MEM_BufferFill(mem_buffer_t buf, uint8_t val);
int   MEM_BufferResize(mem_buffer_t buf, size_t new_size);
void  MEM_BufferDestroy(mem_buffer_t buf);

/* Navigation */
mem_buffer_t MEM_BufferFind(mem_island_t island, const char *name);
mem_buffer_t MEM_BufferFirst(mem_island_t island);
mem_buffer_t MEM_BufferNext(mem_buffer_t buf);
int          MEM_BufferCount(mem_island_t island);

/* Dump */
void MEM_DumpBuffers(mem_island_t island);
void MEM_DumpAllBuffers(void);

/* Island Lock */
void MEM_IslandLock(mem_island_t island);
void MEM_IslandUnlock(mem_island_t island);

/* ================================================================
 *  NAMED REGION API (hierarchical sub-range tagging inside an island)
 *  Zero-cost if unused. Inspect on PC/debug via mem_regions.
 * ================================================================ */

/* Create a named region over [base, base+size) inside `island`. */
mem_region_t MEM_RegionCreate(mem_island_t island, const char *name,
                              void *base, size_t size, int tag);
void         MEM_RegionDestroy(mem_region_t region);
void         MEM_RegionClear(mem_island_t island);

/* Report `bytes` of the region's range as in use. Returns the region
 * that contains `ptr`, or NULL. */
mem_region_t MEM_RegionCommit(void *ptr, size_t bytes);
void         MEM_RegionReset(mem_region_t region);      /* used = 0 */

size_t       MEM_RegionUsed(mem_region_t region);
size_t       MEM_RegionSize(mem_region_t region);
const char  *MEM_RegionName(mem_region_t region);

/* Navigation within an island */
mem_region_t MEM_RegionFirst(mem_island_t island);
mem_region_t MEM_RegionNext(mem_region_t region);

/* Zone helper: tracks a managed-heap allocation as a named region anchored
 * on the "System" island (committed immediately, so `used` is live from the
 * start). Returns NULL off-PC or if the System island is missing. Pair with
 * MEM_ZoneRegionUntrack() at the free site. */
mem_region_t MEM_ZoneRegionTrack(const char *name, void *ptr, size_t size,
                                 int tag);
void         MEM_ZoneRegionUntrack(mem_region_t region);
/* Stream subsystem may keep hunk-backed ring memory; backend hook. */
void         MEM_StreamInvalidateHunkRing(void);
/* Platform-gated named-region helpers used by common loaders. On PC these
 * forward to the ramcast region API; on DC they are no-ops (u spares
 * internal-island region nodes in the 16 MB budget). */
void         MEM_RegionClearTracked(mem_island_t island);
void         MEM_RegionTrackHunk(mem_island_t island, const char *name,
                                 void *base, size_t size, int tag);

/* ================================================================
 *  GAME-THREAD STACK & KOS SBRK HIGH-WATER (DC measurement)
 *  Backed by ram_main.c (always linked). PC: stubs returning 0.
 *  DC: pattern-filled game stack (main_dc.c) + sbrk peak tracking.
 * ================================================================ */
void   MEM_GameStackNote(void);       /* sample game-stack high-water */
size_t MEM_GameStackHighWater(void);  /* bytes touched since fill */
size_t MEM_GameStackCapacity(void);   /* registered stack size */
size_t MEM_GameStackPeak(void);       /* session peak of HighWater */
int    MEM_GameStackOverflowed(void); /* 1 when high-water is within 1 KiB of capacity (DC) */
size_t MEM_KOSSbrkHighWater(void);    /* peak sbrk(0), samples on call */
size_t MEM_KOSHeadroomLeft(void);     /* _arch_mem_top - sbrk peak */
size_t MEM_KOSSbrkUsed(void);         /* sbrk peak relative to RAM base */
size_t MEM_KOSStatic(void);           /* binary + KOS below sbrk(0) */
size_t MEM_InternalUsed(void);        /* ramcast internal universe used */
void   MEM_ResetPeaks(void);          /* reset stack/sbrk session peaks */

#endif /* BRIDGE_RAM_H */
