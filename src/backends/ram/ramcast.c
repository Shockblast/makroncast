/*
 * Makroncast - ramcast.c 
 *
 * RAM backend - platform-independent implementation.
 * Thin wrappers that delegate every call to the ramcast library.
 * Shared verbatim by both PC and Dreamcast (only the ramcast
 * library differs per platform); selected at link time.
 *
 * This file is compiled WITHOUT the common.h / hal_ram.h headers to
 * avoid conflicts between hal_ram.h and ramcast.h (mem_island_t etc.).
 *
 * The __always_inline guard keeps ramcast's RAMCAST_INLINE usable even
 * when the C library headers (glibc / newlib) don't pre-define it.
 */

#ifndef __always_inline
#define __always_inline
#endif
#include <ramcast/ramcast.h>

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

mem_island_t MEM_CreateIsland(const char *name, size_t size, int tag, mem_type_t type)
{
	return Mem_CreateIsland(name, size, tag, type);
}

void *MEM_IslandAlloc(mem_island_t island, size_t size)
{
	return Mem_IslandAlloc(island, size);
}

void MEM_ClearIsland(mem_island_t island)
{
	Mem_ClearIsland(island);
}

void MEM_EraseIsland(mem_island_t island)
{
	Mem_EraseIsland(island);
}

size_t MEM_IslandMark(mem_island_t island)
{
	return Mem_IslandMark((ramcast_island_t)island);
}

int MEM_IslandRelease(mem_island_t island, size_t mark)
{
	return Mem_IslandRelease((ramcast_island_t)island, mark);
}

void MEM_DestroyIsland(mem_island_t island)
{
	Mem_DestroyIsland(island);
}

void MEM_SetFallback(mem_island_t primary, mem_island_t fallback)
{
	Mem_SetFallback((ramcast_island_t)primary, (ramcast_island_t)fallback);
}

mem_island_t MEM_FindIsland(const char *name)
{
	return (mem_island_t)Mem_FindIsland(name);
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

/* ---- Adaptive / protection ---- */

void *MEM_AllocAdaptive(size_t size, int primary_tag, int fallback_tag)
{
	return Mem_AllocAdaptive(size, primary_tag, fallback_tag);
}

int MEM_CheckGuards(mem_island_t island)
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

const char *MEM_FormatSize(size_t bytes)
{
	return mem_format_size(bytes);
}

/* ---- Buffer API ---- */

void *MEM_BufferCreate(mem_island_t island, const char *name, size_t size, int tag)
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

mem_island_t MEM_BufferIsland(void *buf)
{
	return (mem_island_t)Mem_BufferIsland((ramcast_buffer_t)buf);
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

void *MEM_BufferFind(mem_island_t island, const char *name)
{
	return (void *)Mem_BufferFind((ramcast_island_t)island, name);
}

void *MEM_BufferFirst(mem_island_t island)
{
	return (void *)Mem_BufferFirst((ramcast_island_t)island);
}

void *MEM_BufferNext(void *buf)
{
	return (void *)Mem_BufferNext((ramcast_buffer_t)buf);
}

int MEM_BufferCount(mem_island_t island)
{
	return Mem_BufferCount((ramcast_island_t)island);
}

void MEM_DumpBuffers(mem_island_t island)
{
	Mem_DumpBuffers((ramcast_island_t)island);
}

void MEM_DumpAllBuffers(void)
{
	Mem_DumpAllBuffers();
}

void MEM_IslandLock(mem_island_t island)
{
	Mem_IslandLock((ramcast_island_t)island);
}

void MEM_IslandUnlock(mem_island_t island)
{
	Mem_IslandUnlock((ramcast_island_t)island);
}

/* ---- Named Region API ---- */

mem_region_t MEM_RegionCreate(mem_island_t island, const char *name, void *base, size_t size, int tag)
{
	return (mem_region_t)Mem_RegionCreate((ramcast_island_t)island, name, base, size, tag);
}

void MEM_RegionDestroy(mem_region_t region)
{
	Mem_RegionDestroy((ramcast_region_t)region);
}

void MEM_RegionClear(mem_island_t island)
{
	Mem_RegionClear((ramcast_island_t)island);
}

mem_region_t MEM_RegionCommit(void *ptr, size_t bytes)
{
	return (mem_region_t)Mem_RegionCommit(ptr, bytes);
}

void MEM_RegionReset(mem_region_t region)
{
	Mem_RegionReset((ramcast_region_t)region);
}

size_t MEM_RegionUsed(mem_region_t region)
{
	return Mem_RegionUsed((ramcast_region_t)region);
}

size_t MEM_RegionSize(mem_region_t region)
{
	return Mem_RegionSize((ramcast_region_t)region);
}

const char *MEM_RegionName(mem_region_t region)
{
	return Mem_RegionName((ramcast_region_t)region);
}

mem_region_t MEM_RegionFirst(mem_island_t island)
{
	return (mem_region_t)Mem_RegionFirst((ramcast_island_t)island);
}

mem_region_t MEM_RegionNext(mem_region_t region)
{
	return (mem_region_t)Mem_RegionNext((ramcast_region_t)region);
}
