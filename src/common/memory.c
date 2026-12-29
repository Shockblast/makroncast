/*
 * Makroncast - memory.c
 * 
 * [Native Makroncast Module]
 * 
 * Unified Memory Architecture (UMA) for Makroncast.
 * Provides hunk allocation and analysis using the bridge_ram backend.
 */

#define MEMORY_IMPLEMENTATION

#include <stdio.h>
#include <string.h>
#include <malloc.h>
#include <stdint.h>

#ifdef PLATFORM_DC
#include <kos.h>
#include <dc/sq.h>
#endif

#include "header/common.h"
#include "header/memory.h"

/*
 * Hunk Implementation (Sequential Bump Allocator)
 * Maps to ramcast Sequential Islands for O(1) allocation.
 */
static size_t hunk_size_at_end = 0;
static size_t hunk_begin_used = 0;
static size_t hunk_preserve_mark = 0;

/* Low-end persistent prefix preserved across map transitions. */
void Hunk_SetPreserveMark(size_t mark) {
	hunk_preserve_mark = mark;
}

size_t Hunk_GetPreserveMark(void) {
	return hunk_preserve_mark;
}

/* Map transition reset: drop high-end temporaries, then rewind the low
 * bump to the persistent model-pool mark. Keeps the pool allocations
 * (and their data) intact; everything above the mark is reusable. */
void Hunk_ResetMap(void) {
	if (!hunk_island) return;

	if (hunk_preserve_mark == 0) {
		MEM_ClearIsland(hunk_island);
		return;
	}

	Hunk_HighReset_f();
	if (MEM_IslandRelease(hunk_island, hunk_preserve_mark) != 0) {
		/* A failed mark release means persistent model pointers would be
		 * dangling if we cleared the island; fail loudly instead. */
		Com_Error(ERR_FATAL,
			"Hunk_ResetMap: release to preserve mark %zu failed",
			hunk_preserve_mark);
	}
}


void *Hunk_Begin_f(size_t maxsize) {
	if (!hunk_island) {
		Com_Printf("Hunk_Begin: Warning, hunk_island not initialized. Creating emergency 4MB island.\n");
		hunk_island = MEM_CreateIsland("HunkEmergency",
		                      MEM_MB(4), TAG_MAP, ISL_TRANSIENT);
	}

	/* Snapshot island usage so Hunk_End_f can compute the delta
	   (only this model's allocations, not the entire pool).
	   Mark is O(1) on the handle; GetIslandUsed(TAG_MAP) walks stats
	   and assumes a single island per tag. */
	hunk_begin_used = MEM_IslandMark(hunk_island);

	/* Return current bump position as a marker (0-byte alloc does not advance). */
	return MEM_IslandAlloc(hunk_island, 0);
}

void *Hunk_Alloc_f(size_t size) {
	if (!hunk_island) return NULL;

	/* Quake 2 expects 32-byte alignment for hunk blocks */
	size_t aligned = ALIGN_UP(size, 32);
	void *ptr = MEM_IslandAlloc(hunk_island, aligned);

	if (!ptr && size > 0) {
		size_t used = MEM_GetIslandUsed(TAG_MAP);
		size_t cap = MEM_GetIslandCapacity(TAG_MAP);
		/* No largest-free-block query behind the bridge, but the
		 * verdict is still sound: free >= ask yet alloc failed
		 * means no single contiguous run fits (fragmentation or
		 * alignment), otherwise it is plain exhaustion. */
		Com_Error(ERR_FATAL, "Hunk_Alloc: Failed to allocate %zu bytes "
			"(Used: %zu/%zu, free %zu) -- %s",
			size, used, cap, (cap > used) ? cap - used : 0,
			(cap > used && cap - used >= aligned) ?
			"likely FRAGMENTATION (free total fits, no run does)" :
			"EXHAUSTION (free total too small)");
	}

	if (ptr) {
		Mem_Zero(ptr, aligned);
	}

	return ptr;
}

size_t Hunk_End_f(void) {
	if (!hunk_island) return 0;
	size_t current = MEM_IslandMark(hunk_island);
	hunk_size_at_end = current - hunk_begin_used;
	return hunk_size_at_end;
}

size_t Hunk_HighMark_f(void) {
	if (!hunk_island) return 0;
	return MEM_IslandHighMark(hunk_island);
}

void *Hunk_HighAlloc_f(size_t size) {
	if (!hunk_island) return NULL;
	size_t aligned = ALIGN_UP(size, 32);
	void *ptr = MEM_IslandAllocHigh(hunk_island, aligned);
	if (ptr) {
		Mem_Zero(ptr, aligned);
	}
	return ptr;
}

int Hunk_HighRelease_f(size_t mark) {
	if (!hunk_island) return -1;
	return MEM_IslandHighRelease(hunk_island, mark);
}

void Hunk_HighReset_f(void) {
	if (!hunk_island) return;
	size_t cap = MEM_GetIslandCapacity(TAG_MAP);
	if (cap) {
		MEM_IslandHighRelease(hunk_island, cap);
	}
}

/*
 * Mem_GetMCBScratch
 *
 * Single cached streaming scratch shared by the collision and renderer
 * MCBSP loaders (both want 64 KB, sequential use only). Allocated once
 * on the first map load — collision runs first, while the zone is still
 * empty — and kept resident: the previous alloc/free cycle failed on DC
 * at the renderer load, after the client precache had consumed/fragmented
 * the zone ("no zone for 64 KB scratch"), then succeeded on retry after
 * the ERR_DROP cleanup freed it. Never freed (see memory.h).
 */
byte *Mem_GetMCBScratch(int bytes) {
	static byte *mcb_scratch_cache;
	static int mcb_scratch_size;

	if (bytes <= 0) {
		return NULL;
	}

	if (!mcb_scratch_cache) {
		mcb_scratch_cache = Z_TagMalloc((size_t)bytes, TAG_TEMP);
		if (mcb_scratch_cache) {
			mcb_scratch_size = bytes;
		}
	}

	if (bytes > mcb_scratch_size) {
		return NULL;
	}

	return mcb_scratch_cache;
}

/*
 * Mem_InvalidateHunkBuffers
 *
 * Nulls the handles of the hunk-resident scratch buffers (fatpvs,
 * pvs_decompressed). Must be called immediately BEFORE each
 * Mem_ClearIsland(hunk_island): the island wipe reuses the memory, and
 * without this the stale handles would make their owners write into
 * reclaimed space. Both owners re-create lazily on their next use
 * (SV_FatPVS / Mod_DecompressVis), so there is no cross-transition window.
 *
 * NOTE: the client-side buffers (cls_parse_entities, r_particles,
 * cls_particles) deliberately do NOT live in the hunk - they are read every
 * frame and a live map change would leave them stale (crashed AL_AddLoopSounds
 * on the 3rd map). They stay in the managed heap instead.
 */
extern void KOS_Stream_InvalidateHunkRing(void) __attribute__((weak));

void Mem_InvalidateHunkBuffers(void) {
	SV_ResetFatPVSBuffer();
	Mod_ResetPVSBuffer();
	if (KOS_Stream_InvalidateHunkRing)
		KOS_Stream_InvalidateHunkRing();
}

/*
 * Memory Analysis (Called via command)
 *
 * Fragmentation only. Current usage lives in mem_stats (ramcast lib
 * snapshot) and session peaks in mem_peaks (debug): this command
 * answers neither twice, only how splintered the managed heap is.
 */
void Mem_Analyze_f(void) {
	size_t largest_free, total_free;
	int score = MEM_AnalyzeFragmentation(&largest_free, &total_free);

	Com_Printf("\n=== Memory Fragmentation Analysis ===\n");
	Com_Printf("Fragmentation Score: %d / 100 (0=Perfect, 100=Critical)\n", score);
	Com_Printf("Largest Free Block:  %s\n", MEM_FormatSize(largest_free));
	Com_Printf("Total Free Memory:   %s\n", MEM_FormatSize(total_free));
	Com_Printf("(usage: mem_stats | peaks: mem_peaks [debug])\n");
	Com_Printf("=====================================\n");
}

/* On-demand guard sweep (ramcast canaries): prints live violations
 * without aborting. Use to bisect a corruption window: run after boot,
 * after the suspect spawn, after killserver, after re-init. First phase
 * reporting violations owns the overflow. */
void Mem_Check_f(void) {
	int bad = MEM_CheckAllGuards();

	Com_Printf("mem_check: %d guard violation(s)\n", bad);
}

static void Mem_DumpBuffersConsole(mem_island_t island, const char *label)
{
	mem_buffer_t b;

	if (!island)
	{
		return;
	}
	b = MEM_BufferFirst(island);
	if (!b)
	{
		return;
	}
	Com_Printf("[%s buffers]\n", label);
	for (; b; b = MEM_BufferNext(b))
	{
		Com_Printf("  [BUF] '%-32s' tag=%d type=%s size=%u cap=%u\n",
			MEM_BufferName(b), MEM_BufferTag(b),
			(MEM_BufferType(b) == BUF_STATIC) ? "STATIC" : "DYNAMIC",
			(unsigned)MEM_BufferSize(b),
			(unsigned)MEM_BufferCapacity(b));
	}
}

void Mem_Buffers_f(void)
{
	if (Cmd_Argc() > 1)
	{
		const char *name = Cmd_Argv(1);
		if (!Q_stricmp(name, "static") || !Q_stricmp(name, "globals"))
			Mem_DumpBuffersConsole(globals_island, "StaticPool");
		else if (!Q_stricmp(name, "hunk"))
			Mem_DumpBuffersConsole(hunk_island, "HunkPool");
		else
			Com_Printf("Unknown island: %s (use: static, hunk, or no arg for all)\n", name);
	}
	else
	{
		Mem_DumpBuffersConsole(globals_island, "StaticPool");
		Mem_DumpBuffersConsole(hunk_island, "HunkPool");
	}
}

void Mem_BufferFind_f(void)
{
	if (Cmd_Argc() != 2)
	{
		Com_Printf("Usage: mem_buffer_find <name>\n");
		return;
	}

	const char *name = Cmd_Argv(1);
	mem_buffer_t found = NULL;

	found = Mem_BufferFind(globals_island, name);
	if (!found && hunk_island)
		found = Mem_BufferFind(hunk_island, name);

	if (found)
	{
		Com_Printf("Buffer '%s': data=%p size=%zu capacity=%zu tag=%d type=%s\n",
			Mem_BufferName(found),
			Mem_BufferData(found),
			Mem_BufferSize(found),
			Mem_BufferCapacity(found),
			Mem_BufferTag(found),
			Mem_BufferType(found) == BUF_STATIC ? "STATIC" : "DYNAMIC");
	}
	else
	{
		Com_Printf("Buffer '%s' not found.\n", name);
	}
}

static void DumpRegions(mem_island_t island, const char *label)
{
	mem_region_t r = Mem_RegionFirst(island);
	if (!r)
	{
		Com_Printf("[%s regions] (none)\n", label);
		return;
	}

	Com_Printf("[%s regions]\n", label);
	for (; r; r = Mem_RegionNext(r))
	{
		const char *name = Mem_RegionName(r);
		Com_Printf(" - %-16s %s used / %s size\n",
			name ? name : "(?)",
			MEM_FormatSize(Mem_RegionUsed(r)),
			MEM_FormatSize(Mem_RegionSize(r)));
	}
}

void Mem_Regions_f(void)
{
	if (Cmd_Argc() > 1)
	{
		const char *name = Cmd_Argv(1);
		if (!Q_stricmp(name, "static") || !Q_stricmp(name, "globals"))
			DumpRegions(globals_island, "globals");
		else if (!Q_stricmp(name, "hunk"))
			DumpRegions(hunk_island, "hunk");
		else
			Com_Printf("Unknown island: %s (use: static, hunk, or no arg for all)\n", name);
		return;
	}

	DumpRegions(globals_island, "globals");
	if (hunk_island)
		DumpRegions(hunk_island, "hunk");
}

/*
 * MEM_ZoneRegionTrack / MEM_ZoneRegionUntrack
 *
 * Names a managed-heap ("zone") allocation for the mem-tree by
 * anchoring a region on ramcast's internal "System" island and committing
 * it immediately (so `used` reads live from the start, unlike load-scoped
 * hunk regions that fill in as the loader advances).
 *
 * Off-PC (Dreamcast) this is a no-op returning NULL: region nodes would
 * only cost internal-island memory there. Inspect on PC with mem_regions.
 */
mem_region_t MEM_ZoneRegionTrack(const char *name, void *ptr, size_t size,
                                 int tag)
{
#ifdef PLATFORM_PC
	static mem_island_t system_island = NULL;

	if (!name || !ptr || size == 0)
		return NULL;
	if (!system_island)
	{
		system_island = MEM_FindIsland("System");
		if (!system_island)
			return NULL;
	}
	mem_region_t r = MEM_RegionCreate(system_island, name, ptr, size, tag);
	if (r)
		MEM_RegionCommit(ptr, size);
	return r;
#else
	(void)name; (void)ptr; (void)size; (void)tag;
	return NULL;
#endif
}

void MEM_ZoneRegionUntrack(mem_region_t region)
{
#ifdef PLATFORM_PC
	MEM_RegionDestroy(region);
#else
	(void)region;
#endif
}
