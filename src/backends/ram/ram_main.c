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
 * hal_ram.h here (would conflict with ramcast.h on mem_island_t etc.),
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
mem_island_t globals_island = NULL;
mem_island_t hunk_island    = NULL;

/* Game-thread stack region for high-water measurement. Set by main_dc.c
   after carving the stack; scanned by MEM_GameStackHighWater(). */
void  *g_game_stack_base = NULL;
size_t g_game_stack_size = 0;

#define GAME_STACK_PATTERN 0xA5A5A5A5u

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
 *  Creates the three standard memory islands based on total physical RAM.
 *  Must be called after Mem_Init.
 *
 *   RAM distribution tiers (globals and heap are fixed; hunk gets the rest):
 *
 *   total_ram         globals   heap     hunk       notes
 *   ---------------   -------   -------  -------    ------------------------
 *   <= 16 MB          512 KB    4 MB     resto      DC
 *   <= 32 MB          512K/1MB  8 MB     resto      DC mod 32 MB / PC 32 MB
 *   > 32 MB           512K/1MB  8 MB     resto      PC
 *
 *   globals = 512 KB on 32-bit, 1 MB on 64-bit (sizeof(void*)). The DC 16 MB
 *   tier is always 512 KB.
 *
 *   NOTE: heap_size=0 defaults to 4 MB on the 16 MB tier and 8 MB on the
 *   rest (see below). Older versions of this table claimed 1/4/4 MB, but
 *   the code always used 8 MB everywhere until the 16 MB tier was cut to
 *   4 MB so the maps fit in the hunk (see the <= 16 MB branch).
 *
 *   The hunk is sized against the AUDITED pool (ramcast_pool_total), not the
 *   nominal total_ram. The old formula `total_ram - globals - heap - 4 MB`
 *   left a fixed nominal margin that still overcommitted the smaller usable
 *   pool on DC: Mem_CreateIsland("HunkPool") came back NULL and main_dc
 *   crashed at the MEM_IslandAlloc(hunk_island, ...). Sizing from the pool
 *   guarantees the islands + managed heap always fit.
 *
 *   StaticPool (globals_island) fuses the former GlobalPersist (512 KB)
 *   and SystemPool (512 KB on DC). Its real residency is ~466 KB (32-bit) /
 *   ~650 KB (64-bit): model_registry + mod_novis (~276 KB 32-bit with the
 *   536-byte model_t and 512 slots), fs_load_scratch (128 KB), the small
 *   persistent buffers (cmd_text/cmd_defer, sfx_registry, loopbacks,
 *   palette); the unused audio_mix 64 KB buffer was removed. The 256 KB fs_cache dead reservation was removed
 *   from main_dc (it reserved StaticPool space nothing ever used). The
 *   renderer vertex/scrap buffers and the client per-frame buffers
 *   (cls_parse_entities, r_particles, cls_particles, cl_lightstyle) moved to
 *   the managed heap, and only the hunk scratch buffers (fatpvs,
 *   pvs_decompressed) went to hunk_island, so 512 KB leaves ~115 KB of
 *   headroom on the DC tier. The DC tier fits after ELF BSS (~3 MB) and KOS
 *   kernel stack (64 KB).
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
						ISL_STATIC
					);

	hunk_island = Mem_CreateIsland(
						"HunkPool",
						hunk_size,
						RC_TAG_USER_BASE + 3,
						ISL_TRANSIENT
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

/* Stack-overflow early warning (DC): 1 when the watermark comes within
   1 KiB of the stack bottom. A real overflow past the base saturates
   the scan at full capacity, so it also trips this on the next check. */
int MEM_GameStackOverflowed(void)
{
#ifdef PLATFORM_DC
	size_t used;

	if (!g_game_stack_base || !g_game_stack_size)
		return 0;
	used = MEM_GameStackHighWater();
	return (used + 1024 >= g_game_stack_size);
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
