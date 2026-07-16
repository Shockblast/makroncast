#include <ramcast/ramcast.h>

/*
 * RAM backend — PC implementation.
 * Thin wrappers that delegate every call to the ramcast library.
 * This file is compiled WITHOUT the -include common.h override
 * (see objs.mk) to avoid conflicts between bridge_ram.h and ramcast.h.
 */

void Bridge_RAM_Init(size_t initial_size)
{
	Mem_Init(initial_size);
}

void Bridge_RAM_InitManagedHeap(size_t size)
{
	Mem_InitManagedHeap(size);
}

void Bridge_RAM_SetStackSafetyMargin(size_t size)
{
	Mem_SetStackSafetyMargin(size);
}

size_t Bridge_RAM_GetTotalRAM(void)
{
	return Mem_GetTotalRAM();
}

/* ---- Core allocation ---- */

void *Bridge_RAM_Alloc(size_t size)
{
	return Mem_Alloc(size);
}

void *Bridge_RAM_Calloc(size_t n, size_t size)
{
	return Mem_Calloc(n, size);
}

void *Bridge_RAM_Realloc(void *ptr, size_t size)
{
	return Mem_Realloc(ptr, size);
}

void Bridge_RAM_Free(void *ptr)
{
	Mem_Free(ptr);
}

size_t Bridge_RAM_BlockSize(void *ptr)
{
	return Mem_BlockSize(ptr);
}

char *Bridge_RAM_StrDup(const char *str)
{
	return Mem_StrDup(str);
}

/* ---- Tagged allocation ---- */

void *Bridge_RAM_AllocTagged(size_t size, int tag)
{
	return Mem_AllocTagged(size, tag);
}

void *Bridge_RAM_CallocTagged(size_t n, size_t size, int tag)
{
	void *ptr = Mem_AllocTagged(n * size, tag);
	if (ptr) Mem_Zero(ptr, n * size);
	return ptr;
}

void Bridge_RAM_FreeTag(int tag)
{
	Mem_FreeTag(tag);
}

void Bridge_RAM_EraseTag(int tag)
{
	Mem_EraseTag(tag);
}

size_t Bridge_RAM_GetUsedByTag(int tag)
{
	return Mem_GetUsedByTag(tag);
}

/* ---- Islands ---- */

mem_island_t Bridge_RAM_CreateIsland(const char *name, size_t size, int tag, mem_type_t type)
{
	return Mem_CreateIsland(name, size, tag, type);
}

void *Bridge_RAM_IslandAlloc(mem_island_t island, size_t size)
{
	return Mem_IslandAlloc(island, size);
}

void Bridge_RAM_ClearIsland(mem_island_t island)
{
	Mem_ClearIsland(island);
}

void Bridge_RAM_EraseIsland(mem_island_t island)
{
	Mem_EraseIsland(island);
}

void Bridge_RAM_DestroyIsland(mem_island_t island)
{
	Mem_DestroyIsland(island);
}

void Bridge_RAM_SetFallback(mem_island_t primary, mem_island_t fallback)
{
	Mem_SetFallback(primary, fallback);
}

size_t Bridge_RAM_GetIslandUsed(int tag)
{
	return Mem_GetIslandUsed(tag);
}

size_t Bridge_RAM_GetIslandCapacity(int tag)
{
	return Mem_GetIslandCapacity(tag);
}

size_t Bridge_RAM_GetIslandFree(int tag)
{
	return Mem_GetIslandFree(tag);
}

size_t Bridge_RAM_GetTotalUsed(void)
{
	return Mem_GetTotalUsed();
}

/* ---- Adaptive / protection ---- */

void *Bridge_RAM_AllocAdaptive(size_t size, int primary_tag, int fallback_tag)
{
	return Mem_AllocAdaptive(size, primary_tag, fallback_tag);
}

int Bridge_RAM_CheckGuards(mem_island_t island)
{
	return Mem_CheckGuards(island);
}

int Bridge_RAM_CheckAllGuards(void)
{
	return Mem_CheckAllGuards();
}

void Bridge_RAM_Check(const char *msg)
{
	extern void Mem_Check(const char *msg);
	Mem_Check(msg);
}

int Bridge_RAM_AnalyzeFragmentation(size_t *largest_free_block, size_t *total_free_bytes)
{
	return Mem_AnalyzeFragmentation(largest_free_block, total_free_bytes);
}

/* ---- Optimized memory ops ---- */

void *Bridge_RAM_Set(void *dest, int val, size_t count)
{
	return Mem_Set(dest, val, count);
}

void *Bridge_RAM_Set8(void *dest, uint8_t val, size_t count)
{
	return Mem_Set8(dest, val, count);
}

void *Bridge_RAM_Set16(void *dest, uint16_t val, size_t count)
{
	return Mem_Set16(dest, val, count);
}

void *Bridge_RAM_Set32(void *dest, uint32_t val, size_t count)
{
	return Mem_Set32(dest, val, count);
}

void *Bridge_RAM_Copy(void *dest, const void *src, size_t count)
{
	return Mem_Copy(dest, src, count);
}

void *Bridge_RAM_Move(void *dest, const void *src, size_t count)
{
	return Mem_Move(dest, src, count);
}

void Bridge_RAM_Zero(void *dest, size_t size)
{
	Mem_Zero(dest, size);
}

void Bridge_RAM_ZeroSQ(void *dest, size_t size)
{
	Mem_ZeroSQ(dest, size);
}

void Bridge_RAM_CopySQ(void *dest, const void *src, size_t size)
{
	Mem_CopySQ(dest, src, size);
}

void Bridge_RAM_CopyVRAM(void *dest, const void *src, size_t size)
{
	Mem_CopyVRAM(dest, src, size);
}

void Bridge_RAM_Upload8to16(void *vram_dest, const void *src_8bpp,
                            int width, int height, int dest_stride,
                            const uint16_t *lut_rgb565)
{
	Mem_Upload8to16(vram_dest, src_8bpp, width, height,
	                dest_stride, lut_rgb565);
}

/* ---- Statistics / debug ---- */

void Bridge_RAM_Stats(void)
{
	Mem_Stats();
}

void Bridge_RAM_DumpMap(void)
{
	Mem_DumpMap();
}

void Bridge_RAM_DumpTag(int tag, size_t min_size)
{
	Mem_DumpTag(tag, min_size);
}

const char *Bridge_RAM_FormatSize(size_t bytes)
{
	return mem_format_size(bytes);
}

void Bridge_RAM_SetPrintFunc(void (*func)(const char *, ...))
{
	Mem_SetPrintFunc(func);
}
