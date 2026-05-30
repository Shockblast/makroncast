#ifndef BRIDGE_RAM_H
#define BRIDGE_RAM_H

#include <stddef.h>
#include <stdint.h>

/*
 * RAM/Memory Backend Interface (Bridge)
 * Implemented by ram_pc.c, ram_dc.c
 *
 * All functions use the Bridge_RAM_ prefix to avoid naming
 * conflicts with the underlying library (ramcast).
 * The memory.h header provides Mem_* inline wrappers.
 */

/* ── Opaque island handle ── */
typedef void *mem_island_t;

/* ── Island type ── */
typedef enum {
	ISL_STATIC    = 0,
	ISL_TRANSIENT = 1
} mem_type_t;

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

/* ── Branch prediction ── */
#define MEM_LIKELY(x)   __builtin_expect(!!(x), 1)
#define MEM_UNLIKELY(x) __builtin_expect(!!(x), 0)

/* ── Generic alignment convenience aliases ── */
#define ALIGN_UP(x, align)      MEM_ALIGN_SIZE(x, align)
#define ALIGN_CACHE(x)          MEM_ALIGN_SIZE(x, ARCH_CACHE_LINE)
#define ALIGN_32(x)             MEM_ALIGN_32(x)
#define ALIGN_4(x)              MEM_ALIGN_SIZE(x, 4)
#define IS_ALIGNED(x, align)    MEM_IS_ALIGNED(x, align)

/* ── Memory barriers ── */
#define MEM_COMPILER_BARRIER() __asm__ __volatile__("" ::: "memory")

#ifdef PLATFORM_DC
#define MEM_BARRIER()  __asm__ __volatile__("synco" ::: "memory")
#else
#define MEM_BARRIER()  MEM_COMPILER_BARRIER()
#endif

/* ================================================================
 *  INITIALIZATION
 * ================================================================ */
void     Bridge_RAM_Init(size_t initial_size);
void     Bridge_RAM_InitManagedHeap(size_t size);
void     Bridge_RAM_SetStackSafetyMargin(size_t size);
size_t   Bridge_RAM_GetTotalRAM(void);
int      Bridge_RAM_InitIslands(size_t total_ram);

/* ================================================================
 *  CORE ALLOCATION
 * ================================================================ */
void *   Bridge_RAM_Alloc(size_t size)             MEM_ATTR_MALLOC;
void *   Bridge_RAM_Calloc(size_t n, size_t size)  MEM_ATTR_MALLOC;
void *   Bridge_RAM_Realloc(void *ptr, size_t size) MEM_ATTR_MALLOC;
void     Bridge_RAM_Free(void *ptr);
char *   Bridge_RAM_StrDup(const char *str)        MEM_ATTR_MALLOC;

/* ================================================================
 *  TAGGED ALLOCATION
 * ================================================================ */
void *   Bridge_RAM_AllocTagged(size_t size, int tag) MEM_ATTR_MALLOC;
void     Bridge_RAM_FreeTag(int tag);
void     Bridge_RAM_EraseTag(int tag);
size_t   Bridge_RAM_GetUsedByTag(int tag);

/* ================================================================
 *  ISLAND MANAGEMENT
 * ================================================================ */
mem_island_t Bridge_RAM_CreateIsland(const char *name, size_t size, int tag, mem_type_t type);
mem_island_t Bridge_RAM_CreateSequentialIsland(const char *name, size_t size, int tag, mem_type_t type);
void *   Bridge_RAM_IslandAlloc(mem_island_t island, size_t size);
void     Bridge_RAM_ClearIsland(mem_island_t island);
void     Bridge_RAM_EraseIsland(mem_island_t island);
void     Bridge_RAM_DestroyIsland(mem_island_t island);
void     Bridge_RAM_SetFallback(mem_island_t primary, mem_island_t fallback);

size_t   Bridge_RAM_GetIslandUsed(int tag);
size_t   Bridge_RAM_GetIslandCapacity(int tag);
size_t   Bridge_RAM_GetIslandFree(int tag);
size_t   Bridge_RAM_GetTotalUsed(void);

/* ================================================================
 *  ADAPTIVE / PROTECTION
 * ================================================================ */
void *   Bridge_RAM_AllocAdaptive(size_t size, int primary_tag, int fallback_tag);
int      Bridge_RAM_CheckGuards(mem_island_t island);
int      Bridge_RAM_CheckAllGuards(void);
void     Bridge_RAM_Check(const char *msg);
int      Bridge_RAM_AnalyzeFragmentation(size_t *largest_free_block, size_t *total_free_bytes);

/* ================================================================
 *  OPTIMIZED MEMORY OPERATIONS
 * ================================================================ */
void *   Bridge_RAM_Set(void *dest, int val, size_t count);
void *   Bridge_RAM_Set8(void *dest, uint8_t val, size_t count);
void *   Bridge_RAM_Set16(void *dest, uint16_t val, size_t count);
void *   Bridge_RAM_Set32(void *dest, uint32_t val, size_t count);
void *   Bridge_RAM_Copy(void *dest, const void *src, size_t count);
void *   Bridge_RAM_Move(void *dest, const void *src, size_t count);
void     Bridge_RAM_Zero(void *dest, size_t size);

/* SH-4 Store Queue acceleration (no-op on PC) */
void     Bridge_RAM_ZeroSQ(void *dest, size_t size);
void     Bridge_RAM_CopySQ(void *dest, const void *src, size_t size);
void     Bridge_RAM_CopyVRAM(void *dest, const void *src, size_t size);
void     Bridge_RAM_Upload8to16(void *vram_dest, const void *src_8bpp,
                                int width, int height, int dest_stride,
                                const uint16_t *lut_rgb565);

/* ================================================================
 *  STATISTICS & DEBUG
 * ================================================================ */
void          Bridge_RAM_Stats(void);
void          Bridge_RAM_DumpMap(void);
void          Bridge_RAM_DumpTag(int tag, size_t min_size);
const char *  Bridge_RAM_FormatSize(size_t bytes);
void          Bridge_RAM_SetPrintFunc(void (*func)(const char *, ...));

#endif /* BRIDGE_RAM_H */
