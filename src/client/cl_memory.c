/*
 * Makroncast - cl_memory.c
 * 
 * [Native Makroncast Module]
 * 
 * Client-side memory overlay for real-time tracking.
 * Displays SH-4 main RAM (Managed/System), AICA sound RAM, and 
 * PVR VRAM usage statistics.
 */

#include "header/client.h"
#include "../common/header/memory.h"

// Engine drawing functions
void Draw_Fill(int x, int y, int w, int h, int c);
void DrawStringScaled(int x, int y, const char *s, float factor);
float SCR_GetConsoleScale(void);

#ifdef PLATFORM_DC
extern size_t KOS_GetSystemUsedRam(void);
#endif

static void DrawMemoryTextKB(const char *label, int x, int y, size_t used, float scale)
{
	// Text
	char stats[128];
	snprintf(stats, sizeof(stats), "%s: %u KB",
			 label, (unsigned int)(used / 1024));
	DrawStringScaled(x, y, stats, scale);
}

static void DrawMemoryTextMB(const char *label, int x, int y, size_t used, float scale)
{
	// Text
	char stats[128];
	snprintf(stats, sizeof(stats), "%s: %.1f MB",
			 label, used / (1024.0f * 1024.0f));
	DrawStringScaled(x, y, stats, scale);
}

void SCR_DrawMemoryOverlay(void)
{
	float scale = SCR_GetConsoleScale();
	int x = 8, y = 8;

	size_t maps_used = Mem_GetUsedByTag(TAG_MAP);
	size_t tex_used = Mem_GetUsedByTag(TAG_TEXTURE);
	// size_t hunk_used = Mem_GetHunkUsed(); // Unused

	size_t total_managed = Mem_GetTotalUsed();

#ifdef PLATFORM_DC
	size_t sys_total = KOS_GetSystemUsedRam();
#else
	size_t sys_total = total_managed;
#endif

	// Calculate explicit sizes
	size_t pool_capacity = Mem_GetIslandCapacity(RAM_TAG_NONE); // Total Managed capacity
	size_t elf_overhead = 0;

	if (sys_total > pool_capacity)
	{
		elf_overhead = sys_total - pool_capacity;
	}

	DrawStringScaled(x, y, "--- Memory Stats ---", scale);

	// Individual text (KB for components)
	DrawMemoryTextMB("Managed Used", x, y + 10, total_managed, scale);
	DrawMemoryTextMB("Managed Cap ", x, y + 20, pool_capacity, scale);

	DrawMemoryTextKB("- R-Static", x, y + 40, Mem_GetUsedByTag(TAG_RENDER_STATIC), scale);
	DrawMemoryTextKB("- R-Vid-FB", x, y + 50, Mem_GetUsedByTag(TAG_FRAMEBUFFER), scale);
	DrawMemoryTextKB("- Tex    ", x, y + 60, tex_used, scale);
	DrawMemoryTextKB("- Mdl    ", x, y + 70, Mem_GetUsedByTag(TAG_MODEL), scale);

	DrawMemoryTextKB("- Maps   ", x, y + 80, maps_used, scale);
	DrawMemoryTextKB("- Snd-Cache", x, y + 90, Mem_GetUsedByTag(TAG_SOUND), scale);
	DrawMemoryTextKB("- UI     ", x, y + 100, Mem_GetUsedByTag(TAG_UI), scale);
	DrawMemoryTextKB("- FS     ", x, y + 110, Mem_GetUsedByTag(TAG_FILESYSTEM), scale);

	DrawMemoryTextKB("- Client ", x, y + 120, Mem_GetUsedByTag(TAG_CLIENT), scale);
	DrawMemoryTextKB("- Cin    ", x, y + 130, Mem_GetUsedByTag(TAG_CINEMATIC), scale);
	DrawMemoryTextKB("- Libs   ", x, y + 140, Mem_GetUsedByTag(TAG_LIBS), scale);
	DrawMemoryTextKB("- Cv/Cmd ", x, y + 150, Mem_GetUsedByTag(TAG_CVAR) + Mem_GetUsedByTag(TAG_CMD), scale);

	DrawMemoryTextKB("Other Heap", x, y + 170, elf_overhead, scale);

	// Real world usage: what we use + what system uses outside our pool
	size_t real_total = total_managed + elf_overhead;
	DrawMemoryTextKB("Used (Real)", x, y + 180, real_total, scale);

	// Total requested from hardware (heap wise)
	DrawMemoryTextKB("Heap Total ", x, y + 190, sys_total, scale);

	// Shift to right side to avoid ZFast stats
	x = 160; 
	y = 8 + 35 * scale; // Align with header

	size_t snd_ram_free = S_GetSoundRamStats();
	size_t snd_ram_total = 2 * 1024 * 1024; // 2MB
	size_t snd_ram_used = snd_ram_total - snd_ram_free;
	
	DrawStringScaled(x, y, "--- AICA Memory ---", scale);
	DrawMemoryTextKB("Used     ", x, y + 10, snd_ram_used, scale);
	DrawMemoryTextKB("Free     ", x, y + 20, snd_ram_free, scale);

	// PVR VRAM (Texture Memory) - only available when using GL renderer
	#if defined(RENDERER_GL)
	extern int R_GetVRAMStats(int *used, int *vram_free, int *free_contig);
	int vram_used = 0, vram_free = 0, vram_free_contig = 0;
	
	if (R_GetVRAMStats(&vram_used, &vram_free, &vram_free_contig))
	{
		y += 40; // Space after AICA section
		DrawStringScaled(x, y, "--- PVR VRAM ---", scale);
		DrawMemoryTextKB("Used     ", x, y + 10, vram_used, scale);
		DrawMemoryTextKB("Free     ", x, y + 20, vram_free, scale);
		DrawMemoryTextKB("Free Cont", x, y + 30, vram_free_contig, scale);
	}
	#endif
}
