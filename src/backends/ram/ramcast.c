/*
 * Makroncast - ramcast.c 
 *
 * RAM backend - platform-independent implementation.
 * Thin wrappers that delegate every call to the ramcast library.
 * Shared verbatim by both PC and Dreamcast (only the ramcast
 * library differs per platform); selected at link time.
 *
 * This file is compiled WITHOUT the common.h / hal_ram.h headers to
 * avoid conflicts between hal_ram.h and ramcast.h (both declare MemStats
 * and the MEM_* bridge; ramcast.h uses ramcast_* types).
 *
 * The __always_inline guard keeps ramcast's RAMCAST_INLINE usable even
 * when the C library headers (glibc / newlib) don't pre-define it.
 */

#ifndef __always_inline
#define __always_inline
#endif
#include <stdio.h>
#include <string.h>
#include <ramcast/ramcast.h>

typedef void (*mem_emit_fn)(const char *line);

size_t MEM_GetTotalRAM(void)
{
	return Mem_GetTotalRAM();
}

/* ---- Core allocation ---- */

void *MEM_Alloc(size_t size)
{
	return Mem_Alloc(size);
}

void *MEM_Calloc(size_t n, size_t size)
{
	return Mem_Calloc(n, size);
}

void *MEM_Realloc(void *ptr, size_t size)
{
	return Mem_Realloc(ptr, size);
}

void MEM_Free(void *ptr)
{
	Mem_Free(ptr);
}

size_t MEM_BlockSize(void *ptr)
{
	return Mem_BlockSize(ptr);
}

char *MEM_StrDup(const char *str)
{
	return Mem_StrDup(str);
}

/* ---- Tagged allocation ---- */

void *MEM_AllocTagged(size_t size, int tag)
{
	return Mem_AllocTagged(size, tag);
}

void *MEM_CallocTagged(size_t n, size_t size, int tag)
{
	return Mem_CallocTagged(n, size, tag);
}

void MEM_FreeTag(int tag)
{
	Mem_FreeTag(tag);
}

void MEM_EraseTag(int tag)
{
	Mem_EraseTag(tag);
}

size_t MEM_GetUsedByTag(int tag)
{
	MemStats stats;
	Mem_GetTagStats(&stats, tag);
	return stats.total_used;
}

void MEM_GetTagStats(MemStats *stats, int tag)
{
	Mem_GetTagStats(stats, tag);
}

/* ---- Islands ---- */

ramcast_island_t MEM_CreateIsland(const char *name, size_t size, int tag, ramcast_type_t type)
{
	return Mem_CreateIsland(name, size, tag, type);
}

void *MEM_IslandAlloc(ramcast_island_t island, size_t size)
{
	return Mem_IslandAlloc(island, size);
}

void MEM_ClearIsland(ramcast_island_t island)
{
	Mem_ClearIsland(island);
}

void MEM_EraseIsland(ramcast_island_t island)
{
	Mem_EraseIsland(island);
}

size_t MEM_IslandMark(ramcast_island_t island)
{
	return Mem_IslandMark((ramcast_island_t)island);
}

int MEM_IslandRelease(ramcast_island_t island, size_t mark)
{
	return Mem_IslandRelease((ramcast_island_t)island, mark);
}

size_t MEM_IslandHighMark(ramcast_island_t island)
{
	return Mem_IslandHighMark((ramcast_island_t)island);
}

void *MEM_IslandAllocHigh(ramcast_island_t island, size_t size)
{
	return Mem_IslandAllocHigh((ramcast_island_t)island, size);
}

int MEM_IslandHighRelease(ramcast_island_t island, size_t mark)
{
	return Mem_IslandHighRelease((ramcast_island_t)island, mark);
}

void MEM_DestroyIsland(ramcast_island_t island)
{
	Mem_DestroyIsland(island);
}

void MEM_SetFallback(ramcast_island_t primary, ramcast_island_t fallback)
{
	Mem_SetFallback((ramcast_island_t)primary, (ramcast_island_t)fallback);
}

ramcast_island_t MEM_FindIsland(const char *name)
{
	return (ramcast_island_t)Mem_FindIsland(name);
}

int MEM_Owns(const void *ptr)
{
	return Mem_Owns(ptr);
}

int MEM_IsManaged(const void *ptr)
{
	return Mem_IsManaged(ptr);
}

int MEM_IsIslandPtr(const void *ptr)
{
	return Mem_IsIslandPtr(ptr);
}

int MEM_IsReady(void)
{
	return Mem_IsReady();
}

size_t MEM_GetIslandUsed(int tag)
{
	MemStats stats;
	Mem_GetTagStats(&stats, tag);
	return stats.total_used;
}

size_t MEM_GetIslandCapacity(int tag)
{
	MemStats stats;
	Mem_GetTagStats(&stats, tag);
	return stats.total_ram;
}

size_t MEM_GetIslandFree(int tag)
{
	MemStats stats;
	Mem_GetTagStats(&stats, tag);
	return stats.total_free;
}

void MEM_GetIslandStats(int tag, size_t *used, size_t *cap)
{
	MemStats stats;
	Mem_GetTagStats(&stats, tag);
	if (used) *used = stats.total_used;
	if (cap) *cap = stats.total_ram;
}

size_t MEM_GetTotalUsed(void)
{
	MemStats stats;
	Mem_GetStats(&stats);
	return stats.total_used;
}

size_t MEM_GetManagedUsed(void)
{
	MemStats stats;
	Mem_GetStats(&stats);
	return stats.managed_used;
}

size_t MEM_GetManagedCapacity(void)
{
	MemStats stats;
	Mem_GetStats(&stats);
	return stats.managed_used + stats.managed_free;
}

void MEM_GetManagedStats(size_t *used, size_t *cap)
{
	MemStats stats;
	Mem_GetStats(&stats);
	if (used) *used = stats.managed_used;
	if (cap) *cap = stats.managed_used + stats.managed_free;
}

/* Debug metrics snapshot: global/hunk island stats and the managed heap
 * in one locked pass over islands/blocks (mirrors Mem_GetTagStats'
 * island+managed-block accounting and Mem_GetStats' managed counters). */
void MEM_GetMetricsPoolStats(int tag_global, int tag_hunk,
	size_t *global_used, size_t *global_cap,
	size_t *zone_used, size_t *zone_cap,
	size_t *hunk_used, size_t *hunk_cap)
{
	size_t gu = 0, gc = 0, hu = 0, hc = 0, zu = 0, zc = 0;
	int managed_seen = 0;

	if (ramcast_pool)
	{
		struct ramcast_island_s *curr;

		RAMCAST_LOCK();
		for (curr = ramcast_island_head; curr; curr = curr->next)
		{
			size_t used;

			if (curr->magic != RAMCAST_ISLAND_MAGIC)
				break;
			used = curr->used + (curr->size - curr->high);
			if (curr->tag == tag_global)
			{
				gu += used;
				gc += curr->size;
			}
			if (curr->tag == tag_hunk)
			{
				hu += used;
				hc += curr->size;
			}
			if (!managed_seen &&
				curr->strategy == RAMCAST_STRATEGY_MANAGED &&
				curr->tag == RC_TAG_NONE)
			{
				ramcast_block_t *block;
				size_t mused = 0;

				managed_seen = 1;
				for (block = ramcast_fast_head; block; block = block->next)
				{
					size_t bsize;

					if (block->free)
						continue;
					bsize = block->size + sizeof(ramcast_block_t);
					mused += bsize;
					if (block->tag == tag_global)
						gu += bsize;
					else if (block->tag == tag_hunk)
						hu += bsize;
				}
				zu = mused;
				zc = curr->size;
			}
		}
		RAMCAST_UNLOCK();
	}

	if (global_used) *global_used = gu;
	if (global_cap) *global_cap = gc;
	if (zone_used) *zone_used = zu;
	if (zone_cap) *zone_cap = zc;
	if (hunk_used) *hunk_used = hu;
	if (hunk_cap) *hunk_cap = hc;
}

/* ---- Adaptive / protection ---- */

void *MEM_AllocAdaptive(size_t size, int primary_tag, int fallback_tag)
{
	return Mem_AllocAdaptive(size, primary_tag, fallback_tag);
}

int MEM_CheckGuards(ramcast_island_t island)
{
	return Mem_CheckGuards(island);
}

int MEM_CheckAllGuards(void)
{
	return Mem_CheckAllGuards();
}

void MEM_Check(const char *msg)
{
	extern void Mem_Check(const char *msg);
	Mem_Check(msg);
}

int MEM_AnalyzeFragmentation(size_t *largest_free_block, size_t *total_free_bytes)
{
	MemStats stats;
	Mem_GetStats(&stats);
	if (largest_free_block) *largest_free_block = stats.largest_free_block;
	if (total_free_bytes)   *total_free_bytes = stats.managed_free;
	return stats.fragmentation_score;
}

/* ---- Optimized memory ops ---- */

void *MEM_Set(void *dest, int val, size_t count)
{
	return Mem_Set(dest, val, count);
}

void *MEM_Set8(void *dest, uint8_t val, size_t count)
{
	return Mem_Set8(dest, val, count);
}

void *MEM_Set16(void *dest, uint16_t val, size_t count)
{
	return Mem_Set16(dest, val, count);
}

void *MEM_Set32(void *dest, uint32_t val, size_t count)
{
	return Mem_Set32(dest, val, count);
}

void *MEM_Copy(void *dest, const void *src, size_t count)
{
	return Mem_Copy(dest, src, count);
}

void *MEM_Move(void *dest, const void *src, size_t count)
{
	return Mem_Move(dest, src, count);
}

void MEM_Zero(void *dest, size_t size)
{
	Mem_Zero(dest, size);
}

void MEM_ZeroSQ(void *dest, size_t size)
{
	Mem_ZeroSQ(dest, size);
}

void MEM_CopySQ(void *dest, const void *src, size_t size)
{
	Mem_CopySQ(dest, src, size);
}

void MEM_CopyVRAM(void *dest, const void *src, size_t size)
{
	memcpy(dest, src, size);
}

void MEM_Upload8to16(void *vram_dest, const void *src_8bpp,
                            int width, int height, int dest_stride,
                            const uint16_t *lut_rgb565)
{
	for (int y = 0; y < height; y++)
	{
		const uint8_t *src = (const uint8_t *)src_8bpp + y * width;
		uint16_t *dst = (uint16_t *)vram_dest + y * dest_stride;
		for (int x = 0; x < width; x++)
			dst[x] = lut_rgb565[src[x]];
	}
}

/* ---- Statistics / debug ---- */

void MEM_Stats(void)
{
	Mem_Stats(NULL, 0);
}

void MEM_DumpMap(void)
{
	Mem_DumpMap();
}

void MEM_DumpTag(int tag, size_t min_size)
{
	Mem_DumpTag(tag, min_size);
}

/*
 * Streaming variants for the engine console/log: ramcast's own Mem_Stats and
 * Mem_DumpTag print through stdio (printf/fprintf(stdout)), which on DC does
 * not reach dbgio or Com_Printf. Callers pass an emit callback that appends
 * lines to their console/log buffer (no Com_Printf/IO is called under the
 * ramcast lock; MEM_DumpTagEmit invokes emit while holding it).
 */
void MEM_StatsEmit(mem_emit_fn emit)
{
	MemStats st;
	struct ramcast_island_s *curr;
	char line[160];

	if (!emit)
		return;
	if (!ramcast_pool)
	{
		emit("Memory system not initialized.\n");
		return;
	}
	Mem_GetStats(&st);

	emit("\n--- ramcast Memory Statistics ---\n");
	snprintf(line, sizeof(line), "Total Available: %s\n",
		ramcast_format_size(st.total_ram));
	emit(line);
	snprintf(line, sizeof(line), "Stack Margin   : %s\n",
		ramcast_format_size(ramcast_stack_margin));
	emit(line);
	snprintf(line, sizeof(line), "\nActive Islands (%zu):\n",
		st.total_islands);
	emit(line);
	emit("----------------------------------------------------------------------\n");

	curr = ramcast_island_head;
	while (curr)
	{
		size_t used;

		if (curr->magic != RAMCAST_ISLAND_MAGIC)
			break;
		/* Mirror ramcast's Mem_Stats: high-end temporaries count as
		 * used for the island breakdown. */
		used = curr->used + (curr->size - curr->high);
		if (curr->strategy == RAMCAST_STRATEGY_MANAGED &&
		    curr->tag == RC_TAG_NONE)
			used = st.managed_used;
		snprintf(line, sizeof(line),
			"  %-16s [%c] Tag %-6d %-12s / %-12s\n",
			curr->name[0] ? curr->name : "NONAME",
			curr->type == RAMCAST_ISL_STATIC ? 'S' : 'T',
			curr->tag,
			ramcast_format_size(used),
			ramcast_format_size(curr->size));
		emit(line);
		curr = curr->next;
	}

	emit("----------------------------------------------------------------------\n");
	snprintf(line, sizeof(line), "Total Used  : %s\n",
		ramcast_format_size(st.total_used));
	emit(line);
	snprintf(line, sizeof(line), "Reserved    : %s\n",
		ramcast_format_size(st.total_reserved));
	emit(line);
	snprintf(line, sizeof(line), "Total Free  : %s\n",
		ramcast_format_size(st.total_free));
	emit(line);
	if (st.fragmentation_score >= 0)
	{
		snprintf(line, sizeof(line), "Fragmentation: %d/100\n",
			st.fragmentation_score);
		emit(line);
	}
#ifdef PLATFORM_DC
	{
		size_t floor_used = (size_t)(ramcast_current_floor - ramcast_pool);
		size_t kos_overhead = (size_t)(ramcast_pool -
			(uint8_t *)0x8C000000u);

		snprintf(line, sizeof(line), "KOS + Binary: %s\n",
			ramcast_format_size(kos_overhead));
		emit(line);
		snprintf(line, sizeof(line), "Total Reserved: %s\n",
			ramcast_format_size(floor_used + kos_overhead));
		emit(line);
	}
#endif
	emit("---------------------------------\n\n");
}

void MEM_DumpTagEmit(int tag, size_t min_size, mem_emit_fn emit)
{
	ramcast_block_t *block;
	char line[192];

	if (!emit)
		return;
	snprintf(line, sizeof(line),
		"--- Memory Dump (Tag %d, Min Size %zu) ---\n",
		tag, min_size);
	emit(line);

	RAMCAST_LOCK();
	block = ramcast_fast_head;
	while (block)
	{
		/* free == 2 is an in-progress Mem_EraseTag wipe; skip it. */
		if (block->free == 0 && block->tag == tag &&
		    block->size >= min_size)
		{
			uint8_t *data = (uint8_t *)(block + 1);
			size_t i;
			int off;

			off = snprintf(line, sizeof(line), "  %p: %zu bytes | ",
				(void *)data, block->size);
			if (off < 0)
				off = 0;
			for (i = 0; i < 8 && i < block->size &&
			     off < (int)sizeof(line) - 4; i++)
			{
				int n = snprintf(line + off,
					sizeof(line) - (size_t)off,
					"%02x ", data[i]);
				if (n > 0)
					off += n;
			}
			if (off < (int)sizeof(line) - 1)
			{
				line[off++] = '\n';
				line[off] = '\0';
			}
			emit(line);
		}
		block = block->next;
	}
	RAMCAST_UNLOCK();
}

void MEM_DumpMapEmit(mem_emit_fn emit)
{
#ifdef PLATFORM_DC
	extern uint32_t _arch_mem_top;
	extern char end[];
	const int SECTORS_PER_LINE = 8;
	const size_t SECTOR_SIZE = RAMCAST_KB(128);
	const uintptr_t linker_end = (uintptr_t)end;
	const uintptr_t mem_top = (uintptr_t)_arch_mem_top;
	const uintptr_t stack_boundary = mem_top - ramcast_stack_margin;
	const size_t ram_total = (size_t)(mem_top - RAMCAST_RAM_BASE);
	const int total_mb = (int)((ram_total + RAMCAST_MB(1) - 1) /
		RAMCAST_MB(1));
	char line[192];
	int mb;

	if (!emit)
		return;
	snprintf(line, sizeof(line),
		"\n--- Physical RAM Map (%zuMB Grid) ---\n",
		ram_total / RAMCAST_MB(1));
	emit(line);
	emit("Legend: [B]inary, [H]eap(KOS), [I]sland, [M]anaged, [f]ree, [S]tack, [.]Empty\n");
	emit("Line = 1MB | Character = 128KB\n\n");

	for (mb = 0; mb < total_mb; mb++)
	{
		int s;

		snprintf(line, sizeof(line), "%02dMB: [", mb);
		emit(line);
		for (s = 0; s < SECTORS_PER_LINE; s++)
		{
			uintptr_t addr = (uintptr_t)RAMCAST_RAM_BASE +
				((uintptr_t)mb * RAMCAST_MB(1)) +
				((uintptr_t)s * SECTOR_SIZE);
			char c = '.';

			if (addr < linker_end)
			{
				c = 'B';
			}
			else if (addr < (uintptr_t)ramcast_pool)
			{
				c = 'H';
			}
			else if (addr >= stack_boundary)
			{
				c = 'S';
			}
			else
			{
				struct ramcast_island_s *isl = ramcast_island_head;
				while (isl)
				{
					uintptr_t isl_end = (uintptr_t)isl->base +
						isl->size;
					if (addr >= (uintptr_t)isl->base &&
					    addr < isl_end)
					{
						c = (isl->strategy ==
						     RAMCAST_STRATEGY_MANAGED) ?
							'M' : 'I';
						break;
					}
					isl = isl->next;
				}
				if (c == '.' &&
				    addr >= (uintptr_t)ramcast_pool &&
				    addr < (uintptr_t)ramcast_current_floor)
				{
					c = 'f';
				}
			}
			snprintf(line, sizeof(line), "%c", c);
			emit(line);
		}
		if ((mb + 1) % 4 == 0)
			emit("] \n");
		else
			emit("] ");
	}
	emit("\n-------------------------------\n\n");
#else
	if (emit)
		emit("(memory map is Dreamcast-only)\n");
#endif
}

const char *MEM_FormatSize(size_t bytes)
{
	return mem_format_size(bytes);
}

/* ---- Buffer API ---- */

void *MEM_BufferCreate(ramcast_island_t island, const char *name, size_t size, int tag)
{
	return (void *)Mem_BufferCreate((ramcast_island_t)island, name, size, tag);
}

void *MEM_BufferCreateDynamic(const char *name, size_t initial_size, size_t max_size, int tag)
{
	return (void *)Mem_BufferCreateDynamic(name, initial_size, max_size, tag);
}

void *MEM_BufferData(void *buf)
{
	return Mem_BufferData((ramcast_buffer_t)buf);
}

const char *MEM_BufferName(void *buf)
{
	return Mem_BufferName((ramcast_buffer_t)buf);
}

size_t MEM_BufferSize(void *buf)
{
	return Mem_BufferSize((ramcast_buffer_t)buf);
}

size_t MEM_BufferCapacity(void *buf)
{
	return Mem_BufferCapacity((ramcast_buffer_t)buf);
}

int MEM_BufferTag(void *buf)
{
	return Mem_BufferTag((ramcast_buffer_t)buf);
}

int MEM_BufferType(void *buf)
{
	return (int)Mem_BufferType((ramcast_buffer_t)buf);
}

ramcast_island_t MEM_BufferIsland(void *buf)
{
	return (ramcast_island_t)Mem_BufferIsland((ramcast_buffer_t)buf);
}

void MEM_BufferLoad(void *buf, const void *data, size_t size)
{
	Mem_BufferLoad((ramcast_buffer_t)buf, data, size);
}

void MEM_BufferZero(void *buf)
{
	Mem_BufferZero((ramcast_buffer_t)buf);
}

void MEM_BufferFill(void *buf, uint8_t val)
{
	Mem_BufferFill((ramcast_buffer_t)buf, val);
}

int MEM_BufferResize(void *buf, size_t new_size)
{
	return Mem_BufferResize((ramcast_buffer_t)buf, new_size);
}

void MEM_BufferDestroy(void *buf)
{
	Mem_BufferDestroy((ramcast_buffer_t)buf);
}

void *MEM_BufferFind(ramcast_island_t island, const char *name)
{
	return (void *)Mem_BufferFind((ramcast_island_t)island, name);
}

void *MEM_BufferFirst(ramcast_island_t island)
{
	return (void *)Mem_BufferFirst((ramcast_island_t)island);
}

void *MEM_BufferNext(void *buf)
{
	return (void *)Mem_BufferNext((ramcast_buffer_t)buf);
}

int MEM_BufferCount(ramcast_island_t island)
{
	return Mem_BufferCount((ramcast_island_t)island);
}

void MEM_DumpBuffers(ramcast_island_t island)
{
	Mem_DumpBuffers((ramcast_island_t)island);
}

void MEM_DumpAllBuffers(void)
{
	Mem_DumpAllBuffers();
}

void MEM_IslandLock(ramcast_island_t island)
{
	Mem_IslandLock((ramcast_island_t)island);
}

void MEM_IslandUnlock(ramcast_island_t island)
{
	Mem_IslandUnlock((ramcast_island_t)island);
}

/* ---- Named Region API ---- */

ramcast_region_t MEM_RegionCreate(ramcast_island_t island, const char *name, void *base, size_t size, int tag)
{
	return (ramcast_region_t)Mem_RegionCreate((ramcast_island_t)island, name, base, size, tag);
}

void MEM_RegionDestroy(ramcast_region_t region)
{
	Mem_RegionDestroy((ramcast_region_t)region);
}

void MEM_RegionClear(ramcast_island_t island)
{
	Mem_RegionClear((ramcast_island_t)island);
}

ramcast_region_t MEM_RegionCommit(void *ptr, size_t bytes)
{
	return (ramcast_region_t)Mem_RegionCommit(ptr, bytes);
}

void MEM_RegionReset(ramcast_region_t region)
{
	Mem_RegionReset((ramcast_region_t)region);
}

size_t MEM_RegionUsed(ramcast_region_t region)
{
	return Mem_RegionUsed((ramcast_region_t)region);
}

size_t MEM_RegionSize(ramcast_region_t region)
{
	return Mem_RegionSize((ramcast_region_t)region);
}

const char *MEM_RegionName(ramcast_region_t region)
{
	return Mem_RegionName((ramcast_region_t)region);
}

ramcast_region_t MEM_RegionFirst(ramcast_island_t island)
{
	return (ramcast_region_t)Mem_RegionFirst((ramcast_island_t)island);
}

ramcast_region_t MEM_RegionNext(ramcast_region_t region)
{
	return (ramcast_region_t)Mem_RegionNext((ramcast_region_t)region);
}

/* Zone helper: named region on the System island (PC only; no-op on DC). */
ramcast_region_t MEM_ZoneRegionTrack(const char *name, void *ptr,
                                     size_t size, int tag)
{
#ifndef PLATFORM_DC
	static ramcast_island_t system_island = NULL;
	ramcast_region_t r;

	if (!name || !ptr || size == 0)
		return NULL;
	if (!system_island)
	{
		system_island = (ramcast_island_t)MEM_FindIsland("System");
		if (!system_island)
			return NULL;
	}
	r = (ramcast_region_t)MEM_RegionCreate(system_island, name, ptr,
		size, tag);
	if (r)
		MEM_RegionCommit(ptr, size);
	return r;
#else
	(void)name; (void)ptr; (void)size; (void)tag;
	return NULL;
#endif
}

void MEM_ZoneRegionUntrack(ramcast_region_t region)
{
#ifndef PLATFORM_DC
	MEM_RegionDestroy(region);
#else
	(void)region;
#endif
}

void MEM_RegionClearTracked(ramcast_island_t island)
{
#ifndef PLATFORM_DC
	MEM_RegionClear(island);
#else
	(void)island;
#endif
}

void MEM_RegionTrackHunk(ramcast_island_t island, const char *name,
                         void *base, size_t size, int tag)
{
#ifndef PLATFORM_DC
	ramcast_region_t r;
	if (!base || size == 0)
		return;
	r = (ramcast_region_t)MEM_RegionCreate(island, name, base, size, tag);
	if (r)
		MEM_RegionCommit(base, size);
#else
	(void)island; (void)name; (void)base; (void)size; (void)tag;
#endif
}
