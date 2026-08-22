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
 *   <= 16 MB          768 KB    8 MB     resto      DC (StaticPool shrunken)
 *   <= 32 MB          2 MB      8 MB     resto      DC mod 32 MB / PC 32 MB
 *   > 32 MB           4 MB      8 MB     resto      PC
 *
 *   NOTE: heap_size=0 defaults to 8 MB on every tier (see below). An older
 *   version of this table claimed 1/4/4 MB, but the code always used 8 MB;
 *   TODO: settle the final heap size after measuring the real session peak
 *   with 'mem_peaks'.
 *
 *   StaticPool (globals_island) fuses the former GlobalPersist (512 KB)
 *   and SystemPool (512 KB on DC). Its real residency is ~656 KB after the
 *   relocation plan: model_registry + mod_novis (~272 KB), the 256 KB FS
 *   cache, and the small persistent buffers (cmd_text/cmd_defer, audio_mix,
 *   sfx_registry, loopbacks, palette). The renderer vertex/scrap buffers and
 *   the client per-frame buffers (cls_parse_entities, r_particles,
 *   cls_particles, cl_lightstyle) moved to the managed heap, and only the
 *   hunk scratch buffers (fatpvs, pvs_decompressed) went to hunk_island, so
 *   768 KB leaves headroom on the DC tier. The DC tier fits after ELF BSS
 *   (~3 MB) and KOS kernel stack (64 KB).
 *
 *  Returns 0 on success, -1 on failure.
 */
int MEM_InitIslands(size_t total_ram, size_t heap_size, size_t stack_margin)
{
	size_t globals_size, hunk_size;

	if (total_ram <= MEM_MB(16))
	{
		globals_size = MEM_KB(768);

		if (heap_size == 0)
			heap_size = MEM_MB(8);
	}
	else if (total_ram <= MEM_MB(32))
	{
		globals_size = MEM_MB(2);

		if (heap_size == 0)
			heap_size = MEM_MB(8);
	}
	else
	{
		globals_size = MEM_MB(4);
		if (heap_size == 0)
			heap_size = MEM_MB(8);
	}

	if (total_ram < globals_size + heap_size)
		hunk_size = 0;
	else
		hunk_size = total_ram - globals_size - heap_size - MEM_MB(4);

	/* Leave a small margin for ramcast internal metadata */
	if (hunk_size > MEM_KB(64))
		hunk_size -= MEM_KB(64);
	else
		hunk_size = 0;

	MemConfig config = {
		.pool_addr = NULL,
		.pool_size = total_ram,
		.heap_size = heap_size,
		.stack_margin = stack_margin,
	};

	fprintf(stderr, "Warning HunkPool: size=%zu KB\n", hunk_size / 1024);

	Mem_Init(&config);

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

	Mem_Free(heap_probe);
	Mem_Free(heap_probe2);

	if (!globals_island || !hunk_island)
		return -1;

	return 0;
}
