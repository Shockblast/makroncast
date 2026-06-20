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

	size_t total_pool_used  = Mem_GetTotalUsed();              // All islands + managed heap
	size_t managed_used     = Mem_GetIslandUsed(RAM_TAG_NONE);  // Managed heap only (first-fit)
	size_t managed_cap      = Mem_GetIslandCapacity(RAM_TAG_NONE);

#ifdef PLATFORM_DC
	size_t kos_used = KOS_GetSystemUsedRam();
	size_t elf_overhead = (kos_used > managed_cap) ? (kos_used - managed_cap) : 0;
#endif

	DrawStringScaled(x, y, "--- Memory Stats ---", scale);

	// Managed heap (zone replacement — first‑fit allocator)
	DrawMemoryTextMB("Managed Used", x, y + 10, managed_used, scale);
	DrawMemoryTextMB("Managed Cap ", x, y + 20, managed_cap, scale);

	// Per‑tag breakdown (from managed heap + islands)
	DrawMemoryTextKB("- R-Static", x, y + 40, Mem_GetUsedByTag(TAG_RENDER_STATIC), scale);
	DrawMemoryTextKB("- R-Vid-FB", x, y + 50, Mem_GetUsedByTag(TAG_FRAMEBUFFER), scale);
	DrawMemoryTextKB("- Tex     ", x, y + 60, Mem_GetUsedByTag(TAG_TEXTURE), scale);
	DrawMemoryTextKB("- Mdl     ", x, y + 70, Mem_GetUsedByTag(TAG_MODEL), scale);

	DrawMemoryTextKB("- Maps    ", x, y + 80, Mem_GetUsedByTag(TAG_MAP), scale);
	DrawMemoryTextKB("- Snd-Cache", x, y + 90, Mem_GetUsedByTag(TAG_SOUND), scale);
	DrawMemoryTextKB("- UI      ", x, y + 100, Mem_GetUsedByTag(TAG_UI), scale);
	DrawMemoryTextKB("- FS      ", x, y + 110, Mem_GetUsedByTag(TAG_FILESYSTEM), scale);

	DrawMemoryTextKB("- Client  ", x, y + 120, Mem_GetUsedByTag(TAG_CLIENT), scale);
	DrawMemoryTextKB("- Cin     ", x, y + 130, Mem_GetUsedByTag(TAG_CINEMATIC), scale);
	DrawMemoryTextKB("- Libs    ", x, y + 140, Mem_GetUsedByTag(TAG_LIBS), scale);
	DrawMemoryTextKB("- Cv/Cmd  ", x, y + 150, Mem_GetUsedByTag(TAG_CVAR) + Mem_GetUsedByTag(TAG_CMD), scale);

#ifdef PLATFORM_DC
	// ELF / KOS overhead (memory used outside ramcast pool)
	DrawMemoryTextKB("ELF+Bin  ", x, y + 170, elf_overhead, scale);
	DrawMemoryTextKB("KOS Used ", x, y + 180, kos_used, scale);
#endif

	// Total pool usage across all islands
	DrawMemoryTextKB("Pool Total", x, y + 190, total_pool_used, scale);

	// Shift to right side to avoid ZFast stats
	x = 160;
	y = 8 + 35 * scale; // Align with header

#ifdef PLATFORM_DC
	size_t snd_ram_free = S_GetSoundRamStats();
	size_t snd_ram_total = MEM_MB(2); // 2MB AICA
	size_t snd_ram_used = snd_ram_total - snd_ram_free;

	DrawStringScaled(x, y, "--- AICA Memory ---", scale);
	DrawMemoryTextKB("Used     ", x, y + 10, snd_ram_used, scale);
	DrawMemoryTextKB("Free     ", x, y + 20, snd_ram_free, scale);
#endif

	// PVR VRAM (Texture Memory) - only available when using GL renderer
	#if defined(RENDERER_GL)
	extern int R_GetVRAMStats(int *used, int *vram_free, int *free_contig);
	int vram_used = 0, vram_free = 0, vram_free_contig = 0;

	if (R_GetVRAMStats(&vram_used, &vram_free, &vram_free_contig))
	{
		y += 40; // Space after AICA section (or from top if no AICA)
		DrawStringScaled(x, y, "--- PVR VRAM ---", scale);
		DrawMemoryTextKB("Used     ", x, y + 10, vram_used, scale);
		DrawMemoryTextKB("Free     ", x, y + 20, vram_free, scale);
		DrawMemoryTextKB("Free Cont", x, y + 30, vram_free_contig, scale);
	}
	#endif
}
