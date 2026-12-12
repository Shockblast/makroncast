/*
 * Makroncast - metrics_ram.c
 *
 * [Native Makroncast Module]
 *
 * RAM bridge: publishes memory gauges through the metrics subsystem.
 * Invoked once per frame from Metrics_DispatchAll (metrics_dispatcher.c).
 *
 * Gauge naming convention: <TOPIC>_<Category>_<Detail>
 *   RAM_Pool_Total       total bytes used across all islands + managed heap
 *   RAM_Global_*         globals island (persistent globals + static buffers)
 *   RAM_Zone_*           the managed heap = Quake's classic "zone" allocator
 *   RAM_Hunk_*           hunk island (map data, models, collision, vis)
 *   SRAM_*               sound memory (2 MB AICA SRAM on DC, synthetic on PC)
 *   RAM_KOS_*            (DC only) heap used, sbrk peak, headroom, static
 *
 * NOTE: the finer per-tag (RAM_TAG_*) and hunk sub-breakdown gauges were
 * removed - that granularity lives in ramcast's named regions/buffers
 * (inspect with mem_dumptag/mem_regions/mem_buffers in debug builds).
 * The mem_tags[] table below is retained ONLY so `mem_snapshot` / `mem_peaks` can report
 * tag growth between maps.
 *
 * Every island reports the uniform triad Used / Cap / Free so the overlay
 * does not need to remember where each pool lives.
 *
 * Per-bridge enable: cl_metrics_mem (0/1). When 0, no gauges are published
 * and the memory overlay shows nothing for the RAM category.
 *
 * NOTE: this file is debug-only (linked via BRIDGE_METRICS_OBJS_ when
 * MODE=debug). The cl_metrics_mem cvar pointer lives in cvars_stub.c and
 * is always linked, so the early-return is safe in release too.
 *
 * ── Tag -> pool residency ────────────────────────────────────────────
 * Islands are keyed by tag (ramcast Mem_BufferCreate(island, ..., tag)),
 * so Mem_GetIslandUsed(TAG_X) == Mem_GetUsedByTag(TAG_X) for any tag that
 * has a dedicated island. Where each tag's bytes actually live:
 *
 *   Hunk island (TAG_MAP):            everything from Hunk_Alloc -
 *                                     renderer model extradata (parsed
 *                                     brush lumps + lightmaps + per-load
 *                                     section scratch), parsed collision
 *                                     arrays (CM_GetHunkBytes), vis/PVS
 *                                     rows, per-map scratch.
 *                                     Raw BSP/MD2/SPR file buffers that
 *                                     went through FS_LoadFileHunk also
 *                                     land here (classic/dev paths).
 *                                     Reported by RAM_Hunk_* gauges.
 *   Hunk island (TAG_SURFACE_CACHE):  software surface cache buffer
 *                                     (sw_surf.c). NOT included in
 *                                     Mem_GetIslandUsed(TAG_MAP) - its tag
 *                                     differs from the island tag, so read
 *                                     it with Mem_GetUsedByTag().
 *   Globals island (TAG_GLOBALS):     persistent globals BSS + static
 *                                     buffers: model_registry/mod_novis
 *                                     (TAG_MODEL), fs cache, cmd_text.
 *                                     Reported by RAM_Global_* gauges.
 *   Managed heap / zone (rest):       TAG_VAR (Z_Malloc/Z_Calloc/Z_Realloc),
 *                                     TAG_UI, TAG_TEMP, TAG_TEXTURE,
 *                                     TAG_RENDERER, TAG_CINEMATIC,
 *                                     TAG_FILESYSTEM, TAG_CLIENT, TAG_CVAR,
 *                                     TAG_CMD, MK_TAG_GAME, MK_TAG_LEVEL,
 *                                     TAG_SOUND, TAG_RENDER_STATIC,
 *                                     TAG_RENDER_TEMP, TAG_FRAMEBUFFER,
 *                                     TAG_SYSTEM, TAG_LIBS (wrappers.c).
 *                                     Reported by RAM_TAG_* gauges.
 *
 * RAM_TAG_Other = zone (managed heap) minus ONLY the zone-resident tags,
 * listed in mem_tags[] below. Island-resident tags (TAG_MODEL, TAG_GLOBALS,
 * TAG_SURFACE_CACHE, TAG_MAP) are excluded so "Other" keeps meaning
 * "untagged heap blocks + allocator overhead" instead of being clamped to
 * zero by cross-pool double counting.
 */

#include "../../common/header/common.h"
#include "../../backends/metrics/metrics_common.h"
#include "../../common/header/memory.h"
#include "../../backends/video/refresh/r_shared.h"
#include "../../client/sound/header/sound.h"
extern size_t AL_GetTotalBytes(void);

#ifdef PLATFORM_DC
#include <kos.h>
extern size_t KOS_GetSystemUsedRam(void);
#endif

/* === Session peaks (always recorded, even with cl_metrics_mem off) === */
static size_t  peak_zone   = 0;
static size_t  peak_hunk   = 0;
static size_t  peak_global = 0;

static size_t ComputeFree(size_t cap, size_t used) {
	return cap > used ? cap - used : 0;
}

/* ── Single source of truth for zone tags ─────────────────────────────
 * Drives: (1) RAM_TAG_* gauge publication, (2) RAM_TAG_Other computation,
 * and (3) the per-tag rows of mem_snapshot. Adding a tag touches only this
 * table - nothing else needs to be kept in sync. */
typedef struct {
	const char *gauge;    /* full gauge name: "RAM_TAG_<Label>" */
	const char *label;    /* short label used by mem_snapshot */
	int         tag;
	int         tag2;     /* 0 = single tag, otherwise summed */
} mem_tag_t;

static const mem_tag_t mem_tags[] = {
	{ "RAM_TAG_UI",      "UI",      TAG_UI,            0 },
	{ "RAM_TAG_Temp",    "Temp",    TAG_TEMP,          0 },
	{ "RAM_TAG_Render",  "Render",  TAG_RENDERER,      0 },
	{ "RAM_TAG_RStatic", "RStatic", TAG_RENDER_STATIC, 0 },
	{ "RAM_TAG_RTemp",   "RTemp",   TAG_RENDER_TEMP,   0 },
	{ "RAM_TAG_Cin",     "Cin",     TAG_CINEMATIC,     0 },
	{ "RAM_TAG_FB",      "FB",      TAG_FRAMEBUFFER,   0 },
	{ "RAM_TAG_FS",      "FS",      TAG_FILESYSTEM,    0 },
	{ "RAM_TAG_Client",  "Client",  TAG_CLIENT,        0 },
	{ "RAM_TAG_Cv",      "Cv",      TAG_CVAR,          0 },
	{ "RAM_TAG_Cmd",     "Cmd",     TAG_CMD,           0 },
	{ "RAM_TAG_Game",    "Game",    MK_TAG_GAME,       0 },
	{ "RAM_TAG_Level",   "Level",   MK_TAG_LEVEL,      0 },
	{ "RAM_TAG_Snd",     "Snd",     TAG_SOUND,         0 },
	{ "RAM_TAG_Var",     "Var",     TAG_VAR,           0 },
	{ "RAM_TAG_Tex",     "Tex",     TAG_TEXTURE,       0 },
	{ "RAM_TAG_Libs",    "Libs",    TAG_LIBS,          0 },
	{ "RAM_TAG_Sys",     "Sys",     TAG_SYSTEM,        0 },
};
#define NUM_TAGS ((int)(sizeof(mem_tags) / sizeof(mem_tags[0])))

static size_t MemTagUsed(int i) {
	return Mem_GetUsedByTag(mem_tags[i].tag)
		+ (mem_tags[i].tag2 ? Mem_GetUsedByTag(mem_tags[i].tag2) : 0);
}

static void Cmd_MemSnapshot_f(void);
static void Cmd_MemPeaks_f(void);
static void Cmd_MemStack_f(void);

void MEM_CvarsInit(void) {
	Cmd_AddCommand("mem_snapshot", Cmd_MemSnapshot_f);
	Cmd_AddCommand("mem_peaks", Cmd_MemPeaks_f);
	Cmd_AddCommand("mem_stack", Cmd_MemStack_f);
}

void MEM_PublishMetrics(void) {
	size_t global_used = Mem_GetIslandUsed(TAG_GLOBALS);
	size_t global_cap  = Mem_GetIslandCapacity(TAG_GLOBALS);
	size_t zone_used   = Mem_GetManagedUsed();
	size_t zone_cap    = Mem_GetManagedCapacity();
	size_t hunk_used   = Mem_GetIslandUsed(TAG_MAP);
	size_t hunk_cap    = Mem_GetIslandCapacity(TAG_MAP);

	/* Peak tracking is always recorded (even with cl_metrics_mem off) so
	   'mem_peaks' reports the real session peak after running the menu/maps. */
	if (zone_used   > peak_zone)   peak_zone   = zone_used;
	if (hunk_used   > peak_hunk)   peak_hunk   = hunk_used;
	if (global_used > peak_global) peak_global = global_used;

	if (!cl_metrics_mem || !cl_metrics_mem->value) return;

	/* Pools - uniform triad Used / Cap / Free per island */
	Metrics_SetGauge("RAM_Pool_Total",    (double)Mem_GetTotalUsed());
	Metrics_SetGauge("RAM_Global_Used",   (double)global_used);
	Metrics_SetGauge("RAM_Global_Cap",    (double)global_cap);
	Metrics_SetGauge("RAM_Global_Free",   (double)ComputeFree(global_cap, global_used));
	Metrics_SetGauge("RAM_Zone_Used",     (double)zone_used);
	Metrics_SetGauge("RAM_Zone_Cap",      (double)zone_cap);
	Metrics_SetGauge("RAM_Zone_Free",     (double)ComputeFree(zone_cap, zone_used));
	Metrics_SetGauge("RAM_Hunk_Used",     (double)hunk_used);
	Metrics_SetGauge("RAM_Hunk_Cap",      (double)hunk_cap);
	Metrics_SetGauge("RAM_Hunk_Free",     (double)ComputeFree(hunk_cap, hunk_used));

	/* Global persistent buffers - single total, not itemized */
	Metrics_SetGauge("RAM_Global_Buf",    (double)Mem_GetUsedByTag(TAG_MODEL));

	/* Zone tags + Other are NOT published as gauges anymore - that granular
	   breakdown lives in ramcast's named regions/buffers (mem_dumptag /
	   mem_regions in debug builds). mem_tags[] below is only kept so
	   `mem_snapshot` / `mem_peaks` can still report tag growth between maps.
	 */

	/* Sound SRAM: 2 MB real AICA SRAM on DC, synthetic cap on PC. */
	{
		size_t cap  = MEM_MB(2);
		size_t used = AL_GetTotalBytes();
		Metrics_SetGauge("SRAM_Used", (double)used);
		Metrics_SetGauge("SRAM_Cap",  (double)cap);
		Metrics_SetGauge("SRAM_Free", (double)ComputeFree(cap, used));
	}

#ifdef PLATFORM_DC
	{
		size_t kos = KOS_GetSystemUsedRam();
		size_t kos_peak = MEM_KOSSbrkUsed();
		Metrics_SetGauge("RAM_KOS_Used",     (double)kos);
		Metrics_SetGauge("RAM_KOS_Sbrk",     (double)kos_peak);
		Metrics_SetGauge("RAM_KOS_Headroom", (double)MEM_KOSHeadroomLeft());
		Metrics_SetGauge("RAM_KOS_Static",   (double)MEM_KOSStatic());
	}
#endif
}

/* ── mem_snapshot: diagnostic for tracking tag growth between maps ── */

enum {
	SNAP_HUNK = 0,
	SNAP_ZONE,
	SNAP_GLOBAL,
	SNAP_TAGS_BEGIN,
	SNAP_OTHER = SNAP_TAGS_BEGIN + NUM_TAGS,
	NUM_SNAP
};

static size_t snap_prev[NUM_SNAP];
static int    snap_taken = 0;

static size_t snap_value(int i)
{
	if (i == SNAP_HUNK)   return Mem_GetIslandUsed(TAG_MAP);
	if (i == SNAP_ZONE)   return Mem_GetManagedUsed();
	if (i == SNAP_GLOBAL) return Mem_GetIslandUsed(TAG_GLOBALS);
	if (i >= SNAP_TAGS_BEGIN && i < SNAP_OTHER)
		return MemTagUsed(i - SNAP_TAGS_BEGIN);

	/* RAM_TAG_Other: zone minus sum of all zone-resident tags */
	{
		size_t zone   = Mem_GetManagedUsed();
		size_t tagged = 0;
		for (int t = 0; t < NUM_TAGS; t++)
			tagged += MemTagUsed(t);
		return zone > tagged ? zone - tagged : 0;
	}
}

static const char *snap_name(int i)
{
	if (i == SNAP_HUNK)   return "Hunk";
	if (i == SNAP_ZONE)   return "Zone";
	if (i == SNAP_GLOBAL) return "Global";
	if (i == SNAP_OTHER)  return "Other";
	return mem_tags[i - SNAP_TAGS_BEGIN].label;
}

static void Cmd_MemSnapshot_f(void)
{
	if (!snap_taken) {
		for (int i = 0; i < NUM_SNAP; i++)
			snap_prev[i] = snap_value(i);
		snap_taken = 1;
		Com_Printf("mem snapshot taken (call again after map change to see delta)\n");
		return;
	}

	Com_Printf("=== mem delta ===\n");
	for (int i = 0; i < NUM_SNAP; i++)
	{
		size_t cur = snap_value(i);
		int delta = (int)(cur - snap_prev[i]);
		Com_Printf("  %-14s %+6d\n", snap_name(i), delta);
		snap_prev[i] = cur;
	}
	Com_Printf("=== (snapshot reset) ===\n");
	snap_taken = 0;
}

extern void MEM_PrintPeaks(void);

static void Cmd_MemPeaks_f(void) {
	MEM_PrintPeaks();
}

void MEM_PrintPeaks(void) {
	Com_Printf("[RAM] Peak Zone:   %zu KB / %zu KB\n",
		peak_zone   / 1024, Mem_GetManagedCapacity()      / 1024);
	Com_Printf("[RAM] Peak Hunk:   %zu KB / %zu KB\n",
		peak_hunk   / 1024, Mem_GetIslandCapacity(TAG_MAP) / 1024);
	Com_Printf("[RAM] Peak Global: %zu KB / %zu KB\n",
		peak_global / 1024, Mem_GetIslandCapacity(TAG_GLOBALS) / 1024);
#ifdef PLATFORM_DC
	Com_Printf("[RAM] Peak KOS sbrk:   %zu KB rel (headroom %zu KB)\n",
		MEM_KOSSbrkUsed() / 1024, MEM_KOSHeadroomLeft() / 1024);
	Com_Printf("[RAM] KOS static:      %zu KB (binary + drivers, const)\n",
		MEM_KOSStatic() / 1024);
	Com_Printf("[RAM] Peak GameStack:  %zu KB / %zu KB\n",
		MEM_GameStackPeak() / 1024, MEM_GameStackCapacity() / 1024);
	Com_Printf("[RAM] Internal:        %zu KB used\n",
		MEM_InternalUsed() / 1024);
#endif
}

static void Cmd_MemStack_f(void)
{
#ifdef PLATFORM_DC
	MEM_GameStackNote();
	Com_Printf("[RAM] GameStack: %zu KB / %zu KB (peak %zu KB)\n",
		MEM_GameStackHighWater() / 1024,
		MEM_GameStackCapacity() / 1024,
		MEM_GameStackPeak() / 1024);
#else
	Com_Printf("[RAM] GameStack: tracking is Dreamcast-only (no registered stack region)\n");
#endif
}
