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

/* Audited usable pool (ramcast core.c). Smaller than the nominal total_ram
   on Dreamcast: the kernel, ELF BSS and launcher already occupy part of the
   RAM, and ramcast's audit reserves only what is really available. */
extern size_t ramcast_pool_total;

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
 *   and SystemPool (512 KB on DC). Its real residency is ~397 KB (32-bit) /
 *   ~581 KB (64-bit): model_registry + mod_novis (~205 KB 32-bit), the small
 *   persistent buffers (cmd_text/cmd_defer, audio_mix, sfx_registry,
 *   loopbacks, palette). The 256 KB fs_cache dead reservation was removed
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

	/* StaticPool budget: 512 KB on 32-bit (DC/PC32), 1 MB on 64-bit (PC64).
	   The real residency is ~397 KB (32-bit; the 256 KB fs_cache dead
	   reservation was removed from main_dc) / ~581 KB (64-bit), so 512 KB /
	   1 MB leaves ~115 KB / ~440 KB of headroom. Every KB the globals shrink
	   goes straight to the hunk, which is the constrained island. */
	size_t globals_arch = (sizeof(void *) == 8) ? MEM_MB(1) : MEM_KB(512);

	if (total_ram <= MEM_MB(16))
	{
		globals_size = MEM_KB(512);

		/* 4 MB managed heap on the 16 MB tier (was 8 MB): the maps need
		   ~9-11 MB of hunk (base1/base2 on PC), and 8 MB heap left only
		   7 MB of hunk -> Hunk_Alloc failed on map load. 4 MB heap + 512 KB
		   globals + 64 KB margin leaves ~11.7 MB for the hunk, which fits
		   base1/base2/base3 and power1 (~11.25 MB, ~460 KB headroom).
		   power2 needs ~14 MB of hunk -> only playable on a 32 MB machine.
		   The 32-bit zone peak is ~2.7 MB, so 4 MB gives headroom. */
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

	/* Verify the audited pool is reasonable. On DC, if the pool is too small
	   (< 8 MB), the hunk will be insufficient for most maps and the game will
	   crash on map load. This check catches configuration errors early. */
	if (ramcast_pool_total < MEM_MB(8)) {
		fprintf(stderr, "CRITICAL: ramcast pool too small: %zu KB (min 8 MB)\n",
			ramcast_pool_total / 1024);
		return -1;
	}

	/* Hunk = audited pool minus the managed heap (carved by Mem_Init) and the
	   StaticPool, leaving a small safety margin for island headers/guards
	   (~100 B; 64 KB is more than enough). power1 needs ~11.25 MB of hunk on
	   a 16 MB pool, so every KB counts - a 256 KB margin left only 13 KB of
	   headroom for it. */
	const size_t HUNK_MARGIN = MEM_KB(64);
	size_t pool_total = ramcast_pool_total ? ramcast_pool_total : total_ram;

	if (pool_total < globals_size + heap_size + HUNK_MARGIN)
		hunk_size = 0;
	else
		hunk_size = pool_total - globals_size - heap_size - HUNK_MARGIN;

#if !defined(PLATFORM_DC) || defined(DEBUG_BUILD)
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

	void *stat_probe = globals_island ? Mem_IslandAlloc(globals_island, 1) : NULL;
	void *hunk_probe = hunk_island    ? Mem_IslandAlloc(hunk_island, 1)    : NULL;

#if !defined(PLATFORM_DC) || defined(DEBUG_BUILD)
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
