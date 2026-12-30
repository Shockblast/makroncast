/*
 * Makroncast - ram_main.c 
 *
 */

#include <stddef.h>
#include <stdio.h>
#ifndef __always_inline
#define __always_inline
#endif
#include <ramcast/ramcast.h>

/*
 * MEM_KB / MEM_MB used to live in ramcast/types.h; after the multiplatform
 * refactor they are private to makroncast's hal_ram.h. We don't include
 * hal_ram.h here (it would conflict with ramcast.h on MemStats/MEM_*),
 * so define them locally with #ifndef guards.
 */
#ifndef MEM_KB
#define MEM_KB(x) ((size_t)(x) * 1024)
#endif
#ifndef MEM_MB
#define MEM_MB(x) ((size_t)(x) * 1024 * 1024)
#endif

/*
 * RAM backend - shared island definitions and unified init.
 * This file is compiled WITHOUT the -include common.h override
 * (see objs.mk) to avoid conflicts between hal_ram.h and ramcast.h.
 */

/* Global memory islands (declared extern in memory.h) */
ramcast_island_t globals_island = NULL;
ramcast_island_t hunk_island    = NULL;

/* Game-thread stack region for high-water measurement. Set by main_dc.c
   after carving the stack; scanned by MEM_GameStackHighWater(). */
void  *g_game_stack_base = NULL;
size_t g_game_stack_size = 0;

#define GAME_STACK_PATTERN 0xA5A5A5A5u

void MEM_StreamInvalidateHunkRing(void)
{
#ifdef PLATFORM_DC
	extern void KOS_Stream_InvalidateHunkRing(void) __attribute__((weak));
	if (KOS_Stream_InvalidateHunkRing)
		KOS_Stream_InvalidateHunkRing();
#endif
}

static size_t game_stack_peak = 0;
#ifdef PLATFORM_DC
static uint32_t kos_sbrk_peak = 0;
#include <unistd.h>
extern uint32_t _arch_mem_top;
#endif

/* Audited usable pool (ramcast core.c). Smaller than the nominal total_ram
   on Dreamcast: the kernel, ELF BSS and launcher already occupy part of the
   RAM, and ramcast's audit reserves only what is really available. */
extern size_t ramcast_pool_total;
extern uint8_t *ramcast_pool;

/* Wrap policy (wrappers.c): TAG_LIBS + cinema fallback. Defined there to
 * keep this TU free of common.h (which conflicts with ramcast.h). */
void MEM_WrapInit(void);

#if defined(PLATFORM_DC) && defined(DEBUG_BUILD)
/* Ramcast debug-log capture (cl_diag.c): debug-only. Weak setter: absent
 * (NULL) when libramcast_debug is not linked. */
extern void Mem_SetDebugCallback(void (*fn)(int level, const char *msg)) __attribute__((weak));
extern void Frz_RamcastLogCapture(int level, const char *msg);
#endif

/*
 *  MEM_InitIslands
 *
 *  Creates the standard memory islands based on total physical RAM.
 *  Must be called after Mem_Init.
 *
 *   total_ram <= 16 MB: globals 512 KB, heap 2.5 MB (if heap_size == 0).
 *   larger:             globals 512 KB on 32-bit / 1 MB on 64-bit,
 *                       heap 8 MB (if heap_size == 0).
 *   The hunk gets the remainder.
 *
 *  The hunk is sized against the audited pool (ramcast_pool_total), not the
 *  nominal total_ram, so the islands + managed heap always fit.
 *
 *  StaticPool (globals_island) holds model_registry, mod_novis,
 *  fs_load_scratch and small persistent buffers; per-frame renderer and
 *  client buffers live in the managed heap/hunk. The DC tier fits after
 *  ELF BSS and the KOS kernel stack.
 *
 *  Returns 0 on success, -1 on failure.
 */
int MEM_InitIslands(size_t total_ram, size_t heap_size, size_t stack_margin)
{
	size_t globals_size, hunk_size;

	size_t globals_arch = (sizeof(void *) == 8) ? MEM_MB(1) : MEM_KB(512);

	if (total_ram <= MEM_MB(16))
	{
		globals_size = MEM_KB(512);

		if (heap_size == 0)
			heap_size = MEM_MB(2) + MEM_KB(512);
	}
	else
	{
		globals_size = globals_arch;

		if (heap_size == 0)
			heap_size = MEM_MB(8);
	}

	MemConfig config = {
		.pool_addr = NULL,
		.pool_size = total_ram,
		.heap_size = heap_size,
		.stack_margin = stack_margin,
	};

	Mem_Init(&config);

#if defined(PLATFORM_DC) && defined(DEBUG_BUILD)
	if (Mem_SetDebugCallback)
		Mem_SetDebugCallback(Frz_RamcastLogCapture);
#endif

	/* Third-party malloc/free routing (libramcast_wrap): TAG_LIBS plus
	 * the cinema-arena fallback. No-op when WITH_RAMCAST_WRAP=no (the
	 * wrap lib is linked but --wrap flags are off, so plain malloc
	 * never reaches it). */
	MEM_WrapInit();

	if (ramcast_pool_total < MEM_MB(8)) {
		fprintf(stderr, "CRITICAL: ramcast pool too small: %zu KB (min 8 MB)\n",
			ramcast_pool_total / 1024);
		return -1;
	}

	/* Hunk = audited pool minus the managed heap (carved by Mem_Init) and the
	   StaticPool, leaving a small safety margin for island headers/guards
	   (~100 B). Cut to 8 KB after verifying on hardware-class loads that
	   the old 64 KB was idle air (see RAM map tail); every KB counts when
	   power2 +common models needs ~10.6 MB of hunk on a 16 MB pool. Do not raise without
	   re-measuring: this margin is what stands between the hunk island
	   and the internal universe. */
	/* NOTE: the ramcast base libs are built with RAMCAST_INTERNAL_KB=8
	   (game release uses ~3 KB for buffer headers, see mem_peaks
	   "Internal"). Rebuilding the toolchain lib with a larger value
	   (e.g. 512 for full tracker sessions) shrinks the hunk 1:1 here. */
	const size_t HUNK_MARGIN = MEM_KB(1);
	size_t pool_total = ramcast_pool_total ? ramcast_pool_total : total_ram;

	if (pool_total < globals_size + heap_size + HUNK_MARGIN)
		hunk_size = 0;
	else
		hunk_size = pool_total - globals_size - heap_size - HUNK_MARGIN;

#ifdef DEBUG_BUILD
	fprintf(stderr, "Warning HunkPool: size=%zu KB (pool=%zu KB)\n",
		hunk_size / 1024, pool_total / 1024);
#endif

	/* Allocate debug probes to discover address ranges */
	void *heap_probe  = Mem_Alloc(1);
	void *heap_probe2 = Mem_Alloc(1);

	/* StaticPool: fuses former GlobalPersist + SystemPool into one island */
	globals_island = Mem_CreateIsland(
						"StaticPool",
						globals_size,
						RC_TAG_USER_BASE + 20,
						RAMCAST_ISL_STATIC
					);

	hunk_island = Mem_CreateIsland(
						"HunkPool",
						hunk_size,
						RC_TAG_USER_BASE + 3,
						RAMCAST_ISL_TRANSIENT
					);

#ifdef DEBUG_BUILD
	void *stat_probe = globals_island ? Mem_IslandAlloc(globals_island, 1) : NULL;
	void *hunk_probe = hunk_island    ? Mem_IslandAlloc(hunk_island, 1)    : NULL;

	/* Dump layout to stderr (ram_main has no access to Com_Printf) */
	fprintf(stderr, "\n=== RAMCAST MEMORY LAYOUT (ram_main) ===\n");
	fprintf(stderr, "Mem_Init done. pool_size=%zu MB heap_size=%zu MB\n",
		total_ram / (1024*1024), heap_size / (1024*1024));
	fprintf(stderr, "ManagedHeap probes: %p / %p\n", heap_probe, heap_probe2);
	fprintf(stderr, "StaticPool:  %p (probe=%p) size=%zu KB\n",
		(void*)globals_island, stat_probe, globals_size / 1024);
	fprintf(stderr, "HunkPool:    %p (probe=%p) size=%zu KB\n",
		(void*)hunk_island, hunk_probe, hunk_size / 1024);
	fprintf(stderr, "sizeof(size_t)=%zu sizeof(void*)=%zu\n",
		sizeof(size_t), sizeof(void*));
	fprintf(stderr, "=========================================\n\n");
#endif

	Mem_Free(heap_probe);
	Mem_Free(heap_probe2);

	if (!globals_island || !hunk_island)
		return -1;

	return 0;
}

/*
 * Game-thread stack high-water. The stack grows down from
 * base+size; the first word (from the bottom) that no longer holds
 * the fill pattern marks the deepest excursion. Word pattern (not
 * byte): a stray data byte must match a full word to fool the scan.
 */
size_t MEM_GameStackCapacity(void)
{
	return g_game_stack_size;
}

size_t MEM_GameStackHighWater(void)
{
#ifdef PLATFORM_DC
	uint32_t *words;
	size_t nwords;
	size_t i;
	if (!g_game_stack_base || !g_game_stack_size)
		return 0;
	words = (uint32_t *)g_game_stack_base;
	nwords = g_game_stack_size / 4;
	for (i = 0; i < nwords; i++)
	{
		if (words[i] != GAME_STACK_PATTERN)
			break;
	}
	return g_game_stack_size - i * 4;
#else
	return 0;
#endif
}

void MEM_GameStackNote(void)
{
	size_t used = MEM_GameStackHighWater();
	if (used > game_stack_peak)
		game_stack_peak = used;
}

size_t MEM_GameStackPeak(void)
{
	return game_stack_peak;
}

/* Re-baseline the stack/sbrk session peaks for the next measurement window.
 * The stack fill-pattern high-water cannot be lowered without rewriting
 * live frames, so the stack peak restarts at the current watermark; the
 * KOS sbrk peak restarts at the current program break. */
void MEM_ResetPeaks(void)
{
	game_stack_peak = MEM_GameStackHighWater();
#ifdef PLATFORM_DC
	kos_sbrk_peak = (uint32_t)sbrk(0);
#endif
}

/* Stack-overflow early warning (DC): 1 when the watermark comes within
   1 KiB of the stack bottom. A real overflow past the base saturates
   the scan at full capacity, so it also trips this on the next check. */
int MEM_GameStackOverflowed(void)
{
#ifdef PLATFORM_DC
	uint32_t *words;
	size_t nwords;
	size_t i;
	size_t limit;

	if (!g_game_stack_base || !g_game_stack_size)
		return 0;
	words = (uint32_t *)g_game_stack_base;
	nwords = g_game_stack_size / 4;
	/* Only the bottom 1 KiB matters for the warning: scanning the whole
	 * stack (15-20 KB) every frame was the expensive part. */
	limit = 1024 / 4 + 1;
	if (limit > nwords)
		limit = nwords;
	for (i = 0; i < limit; i++)
	{
		if (words[i] != GAME_STACK_PATTERN)
			return 1;
	}
	return 0;
#else
	return 0;
#endif
}

/*
 * KOS sbrk high-water. Samples _arch_mem_top-relative growth on every
 * call (per-frame from MEM_PublishMetrics in debug builds, plus map
 * load / mem_stack checkpoints). Answers whether the KOS heap ever
 * grows into the top-of-RAM margin during a real session.
 */
size_t MEM_KOSSbrkHighWater(void)
{
#ifdef PLATFORM_DC
	uint32_t now = (uint32_t)sbrk(0);
	if (now > kos_sbrk_peak)
		kos_sbrk_peak = now;
	return (size_t)kos_sbrk_peak;
#else
	return 0;
#endif
}

size_t MEM_KOSHeadroomLeft(void)
{
#ifdef PLATFORM_DC
	size_t peak = MEM_KOSSbrkHighWater();
	size_t top = (size_t)_arch_mem_top;
	return top > peak ? top - peak : 0;
#else
	return 0;
#endif
}

/*
 * sbrk peak relative to the RAM base (0x8C000000). The raw peak is an
 * absolute address (~0x8CFxxxxx) and reads as nonsense in KB; the
 * relative value matches the audit/sbrk logs 1:1.
 */
size_t MEM_KOSSbrkUsed(void)
{
#ifdef PLATFORM_DC
	size_t peak = MEM_KOSSbrkHighWater();
	size_t base = 0x8C000000u;
	return peak > base ? peak - base : 0;
#else
	return 0;
#endif
}

/* Internal universe (buffer headers, debug tracker) actually consumed.
 * Tracks headroom in the 8 KiB release Internal Island. */
size_t MEM_InternalUsed(void)
{
#ifdef PLATFORM_DC
	extern size_t ramcast_internal_used;
	return ramcast_internal_used;
#else
	return 0;
#endif
}

/*
 * Static pre-pool footprint: binary + KOS drivers below sbrk(0) at boot.
 * Constant for the session; the honest version of the old ELF_Overhead
 * gauge (which compared live KOS heap against zone capacity and read 0).
 */
size_t MEM_KOSStatic(void)
{
#ifdef PLATFORM_DC
	size_t base = 0x8C000000u;
	size_t pool = (size_t)ramcast_pool;
	return pool > base ? pool - base : 0;
#else
	return 0;
#endif
}
