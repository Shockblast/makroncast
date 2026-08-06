/*
 * Makroncast - metrics_ram.c
 *
 * [Native Makroncast Module]
 *
 * RAM bridge: publishes memory gauges through the metrics subsystem.
 * Invoked once per frame from Metrics_DispatchAll (metrics_dispatcher.c).
 *
 * Gauge naming convention: <TOPIC>_<Sub>_<Detail>
 *   RAM_Pool_Total       total bytes used across all islands + managed heap
 *   RAM_Managed_Used     bytes used by the first-fit managed heap
 *   RAM_Managed_Cap      capacity of the managed heap
 *   RAM_TAG_<Tag>        bytes used by a specific allocation tag
 *   RAM_KOS_Used         (DC only) KOS-reported system RAM used
 *   RAM_ELF_Overhead     (DC only) KOS RAM minus managed capacity
 *
 * Per-bridge enable: cl_metrics_ram (0/1). When 0, no gauges are published
 * and the memory overlay shows nothing for the RAM category.
 *
 * NOTE: this file is debug-only (linked via BRIDGE_METRICS_OBJS_ when
 * MODE=debug). The cl_metrics_ram cvar pointer lives in cvars_stub.c and
 * is always linked, so the early-return is safe in release too.
 *
 * NOTE: RAM_TAG_Cv-Cmd preserves the behaviour of the original
 * cl_memory.c:75 (sum of TAG_CVAR + TAG_CMD into a single gauge). The
 * wart is pre-existing; this implementation does not introduce it.
 * Splitting into two separate gauges (RAM_TAG_Cv + RAM_TAG_Cmd) is left
 * for follow-up.
 */

#include "../../common/header/common.h"
#include "../../backends/metrics/metrics_common.h"
#include "../../common/header/memory.h"
#include "../../backends/video/display/metrics_vram.h"
#include "../../backends/video/refresh/r_shared.h"
#include "../../client/sound/header/sound.h"
extern size_t AL_GetTotalBytes(void);

#ifdef PLATFORM_DC
#include <kos.h>
extern size_t KOS_GetSystemUsedRam(void);
#endif

/* === Budget cvars (lazy-inited in MEM_PublishMetrics) === */
static cvar_t *cl_metrics_hunk_budget = NULL;
static cvar_t *cl_metrics_heap_budget = NULL;
static int     prev_hunk_over = 0;
static int     prev_heap_over = 0;
static size_t  peak_managed = 0;
static size_t  peak_hunk    = 0;
static size_t  peak_global  = 0;

static size_t ComputeBudget(cvar_t *cvar, size_t default_mb) {
	if (!cvar || cvar->value <= 0) return MEM_MB(default_mb);
	return MEM_MB((size_t)cvar->value);
}

static void CheckIslandBudget(const char *name, size_t used, size_t budget, int *prev_over)
{
	if (!budget) return;
	int over = (used > budget) ? 1 : 0;
	if (over != *prev_over) {
		if (over) {
			size_t over_bytes = used - budget;
			Com_Printf("%s WARNING: %.1f MB / %.1f MB (%.0f%%, +%lu KB over)\n",
				name,
				used / 1048576.0, budget / 1048576.0,
				(double)used * 100.0 / budget,
				(unsigned long)(over_bytes / 1024));
		} else {
			size_t under_bytes = budget - used;
			Com_Printf("%s OK: %.1f MB (%.0f%%, under budget by %lu KB)\n",
				name,
				used / 1048576.0,
				(double)used * 100.0 / budget,
				(unsigned long)(under_bytes / 1024));
		}
		*prev_over = over;
	}
}

static void Cmd_MemSnapshot_f(void);
static void Cmd_MemPeaks_f(void);

void MEM_CvarsInit(void) {
	cl_metrics_hunk_budget = Cvar_Get("cl_metrics_hunk_budget", "4.5", CVAR_ARCHIVE);
	cl_metrics_heap_budget = Cvar_Get("cl_metrics_heap_budget", "2.5", CVAR_ARCHIVE);
	Cmd_AddCommand("mem_snapshot", Cmd_MemSnapshot_f);
	Cmd_AddCommand("mem_peaks", Cmd_MemPeaks_f);
}

void MEM_PublishMetrics(void) {
	size_t hunk_used = Mem_GetIslandUsed(TAG_MAP);
	size_t heap_used = Mem_GetManagedUsed();

	/* Peak tracking is always recorded (even with cl_metrics_mem off) so
	   'mem_peaks' reports the real session peak after running the menu/maps. */
	if (heap_used > peak_managed) peak_managed = heap_used;
	if (hunk_used > peak_hunk)    peak_hunk    = hunk_used;
	{
		size_t g = Mem_GetIslandUsed(TAG_GLOBALS);
		if (g > peak_global) peak_global = g;
	}

	if (!cl_metrics_mem || !cl_metrics_mem->value) return;

	Metrics_SetGauge("RAM_Pool_Total",     (double)Mem_GetTotalUsed());
	Metrics_SetGauge("RAM_Global_Used",    (double)Mem_GetIslandUsed(TAG_GLOBALS));
	Metrics_SetGauge("RAM_Global_Cap",     (double)Mem_GetIslandCapacity(TAG_GLOBALS));
	Metrics_SetGauge("RAM_Managed_Used",   (double)heap_used);
	Metrics_SetGauge("RAM_Managed_Cap",    (double)Mem_GetManagedCapacity());
	Metrics_SetGauge("RAM_Hunk_Used",      (double)hunk_used);
	Metrics_SetGauge("RAM_Hunk_Cap",       (double)Mem_GetIslandCapacity(TAG_MAP));

	{
		size_t bsp = 0, mdl = 0, spr = 0;
		Mod_GetModelMemory(&bsp, &mdl, &spr);
		Metrics_SetGauge("RAM_TAG_BSP",    (double)bsp);
		Metrics_SetGauge("RAM_TAG_Lightmap", (double)(r_worldmodel ? r_worldmodel->lightdata_filelen : 0));
		Metrics_SetGauge("RAM_TAG_Mdl",    (double)mdl);
		Metrics_SetGauge("RAM_TAG_Spr",    (double)spr);
	}
	Metrics_SetGauge("RAM_TAG_Tex",        (double)VRAM_GetUsed());
	Metrics_SetGauge("RAM_TAG_Snd",        (double)Mem_GetUsedByTag(TAG_SOUND));
	Metrics_SetGauge("AICA_Used",          (double)AL_GetTotalBytes());
	Metrics_SetGauge("RAM_TAG_UI",         (double)Mem_GetUsedByTag(TAG_UI));

	/* Tags not previously tracked (added by investigation) */
	Metrics_SetGauge("RAM_TAG_Temp",       (double)Mem_GetUsedByTag(TAG_TEMP));
	Metrics_SetGauge("RAM_TAG_Render",     (double)Mem_GetUsedByTag(TAG_RENDERER));
	Metrics_SetGauge("RAM_TAG_Cin",        (double)Mem_GetUsedByTag(TAG_CINEMATIC));
	Metrics_SetGauge("RAM_TAG_FB",         (double)Mem_GetUsedByTag(TAG_FRAMEBUFFER));
	Metrics_SetGauge("RAM_TAG_FS",         (double)Mem_GetUsedByTag(TAG_FILESYSTEM));
	Metrics_SetGauge("RAM_TAG_Client",     (double)Mem_GetUsedByTag(TAG_CLIENT));
	Metrics_SetGauge("RAM_TAG_Cv-Cmd",     (double)(Mem_GetUsedByTag(TAG_CVAR) + Mem_GetUsedByTag(TAG_CMD)));
	Metrics_SetGauge("RAM_TAG_Game",       (double)Mem_GetUsedByTag(MK_TAG_GAME));
	Metrics_SetGauge("RAM_TAG_Level",      (double)Mem_GetUsedByTag(MK_TAG_LEVEL));

	/* Other = total heap minus all tagged blocks and their overhead. This
	   catches genuinely untagged blocks (Mem_Alloc) + block header overhead.
	   TAG_VAR (Z_Malloc/Z_Calloc) and the remaining registered tags must be
	   subtracted too, otherwise the engine's generic allocations inflate
	   "Other" and it stops meaning "untagged + overhead". */
	{
		size_t tagged_total = 1;  /* start at 1 to avoid div-by-zero below */
		tagged_total += Mem_GetUsedByTag(TAG_VAR);
		tagged_total += Mem_GetUsedByTag(TAG_UI);
		tagged_total += Mem_GetUsedByTag(TAG_TEMP);
		tagged_total += Mem_GetUsedByTag(TAG_MODEL);
		tagged_total += Mem_GetUsedByTag(TAG_TEXTURE);
		tagged_total += Mem_GetUsedByTag(TAG_RENDERER);
		tagged_total += Mem_GetUsedByTag(TAG_CINEMATIC);
		tagged_total += Mem_GetUsedByTag(TAG_FILESYSTEM);
		tagged_total += Mem_GetUsedByTag(TAG_CLIENT);
		tagged_total += Mem_GetUsedByTag(TAG_CVAR) + Mem_GetUsedByTag(TAG_CMD);
		tagged_total += Mem_GetUsedByTag(MK_TAG_GAME);
		tagged_total += Mem_GetUsedByTag(MK_TAG_LEVEL);
		tagged_total += Mem_GetUsedByTag(TAG_SOUND);
		tagged_total += Mem_GetUsedByTag(TAG_RENDER_STATIC);
		tagged_total += Mem_GetUsedByTag(TAG_SURFACE_CACHE);
		tagged_total += Mem_GetUsedByTag(TAG_RENDER_TEMP);
		tagged_total += Mem_GetUsedByTag(TAG_FRAMEBUFFER);
		tagged_total += Mem_GetUsedByTag(TAG_GLOBALS);
		tagged_total += Mem_GetUsedByTag(TAG_SYSTEM);

		double other = (double)heap_used - (double)tagged_total;
		if (other < 0) other = 0;
		Metrics_SetGauge("RAM_TAG_Other", other);
	}

#ifdef PLATFORM_DC
	{
		size_t kos = KOS_GetSystemUsedRam();
		size_t managed_cap = Mem_GetManagedCapacity();
		Metrics_SetGauge("RAM_KOS_Used",     (double)kos);
		Metrics_SetGauge("RAM_ELF_Overhead", (double)(kos > managed_cap ? kos - managed_cap : 0));
	}
#endif

	/* Budget warnings (one-shot on crossing) */
	CheckIslandBudget("HUNK", hunk_used,
		ComputeBudget(cl_metrics_hunk_budget, 5), &prev_hunk_over);
	CheckIslandBudget("HEAP", heap_used,
		ComputeBudget(cl_metrics_heap_budget, 3), &prev_heap_over);
}

/* ── mem_snapshot: diagnostic for tracking tag growth between maps ── */

typedef size_t (*snap_source_fn_t)(void);

static size_t snap_src_hunk(void) { return Mem_GetIslandUsed(TAG_MAP); }
static size_t snap_src_heap(void) { return Mem_GetManagedUsed(); }

typedef struct {
	const char *name;
	int         tag1;
	int         tag2;           /* 0 = single-tag */
	snap_source_fn_t src_fn;    /* non-NULL overrides tag1/tag2 */
} snap_entry_t;

static size_t snap_src_global(void) { return Mem_GetIslandUsed(TAG_GLOBALS); }

static const snap_entry_t snap_entries[] = {
	{ "Hunk",       0,               0,       snap_src_hunk },
	{ "Managed",    0,               0,       snap_src_heap },
	{ "Global",     0,               0,       snap_src_global },
	{ "TAG_UI",     TAG_UI,          0,       NULL },
	{ "TAG_Temp",   TAG_TEMP,        0,       NULL },
	{ "TAG_Render", TAG_RENDERER,    0,       NULL },
	{ "TAG_Cin",    TAG_CINEMATIC,   0,       NULL },
	{ "TAG_FS",     TAG_FILESYSTEM,  0,       NULL },
	{ "TAG_Client", TAG_CLIENT,      0,       NULL },
	{ "TAG_Cv-Cmd", TAG_CVAR,        TAG_CMD, NULL },
	{ "TAG_Game",   MK_TAG_GAME,     0,       NULL },
	{ "TAG_Level",  MK_TAG_LEVEL,    0,       NULL },
	{ "TAG_Snd",    TAG_SOUND,       0,       NULL },
	{ "TAG_FB",     TAG_FRAMEBUFFER, 0,       NULL },
	{ "TAG_VAR",    TAG_VAR,         0,       NULL },
	{ "TAG_Model",  TAG_MODEL,       0,       NULL },
	{ "TAG_Tex",    TAG_TEXTURE,     0,       NULL },
	{ "TAG_Other",  0,               0,       NULL },
};

#define NUM_SNAP (sizeof(snap_entries) / sizeof(snap_entries[0]))
static size_t snap_prev[NUM_SNAP];
static int    snap_taken = 0;

static size_t snap_value(const snap_entry_t *e)
{
	if (e->src_fn)
		return e->src_fn();

	if (e->tag2)
		return Mem_GetUsedByTag(e->tag1) + Mem_GetUsedByTag(e->tag2);

	if (e->tag1)
		return Mem_GetUsedByTag(e->tag1);

	/* TAG_Other: total heap minus sum of all tracked tags */
	{
		size_t heap = snap_src_heap();
		size_t tracked = 0;
		int track_tags[] = {
			TAG_VAR, TAG_UI, TAG_TEMP, TAG_MODEL, TAG_TEXTURE,
			TAG_RENDERER, TAG_CINEMATIC, TAG_FILESYSTEM, TAG_CLIENT,
			TAG_CVAR, TAG_CMD,
			MK_TAG_GAME, MK_TAG_LEVEL, TAG_SOUND, TAG_RENDER_STATIC,
			TAG_SURFACE_CACHE, TAG_RENDER_TEMP,
			TAG_FRAMEBUFFER, TAG_GLOBALS, TAG_SYSTEM
		};
		for (int i = 0; i < (int)(sizeof(track_tags)/sizeof(track_tags[0])); i++)
			tracked += Mem_GetUsedByTag(track_tags[i]);
		return (heap > tracked) ? heap - tracked : 0;
	}
}

static void Cmd_MemSnapshot_f(void)
{
	if (!snap_taken) {
		for (int i = 0; i < NUM_SNAP; i++)
			snap_prev[i] = snap_value(&snap_entries[i]);
		snap_taken = 1;
		Com_Printf("mem snapshot taken (call again after map change to see delta)\n");
		return;
	}

	Com_Printf("=== mem delta ===\n");
	for (int i = 0; i < NUM_SNAP; i++)
	{
		size_t cur = snap_value(&snap_entries[i]);
		int delta = (int)(cur - snap_prev[i]);
		Com_Printf("  %-14s %+6d\n", snap_entries[i].name, delta);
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
	Com_Printf("[RAM] Peak Hunk:   %zu KB / %zu KB\n",
		peak_hunk    / 1024, Mem_GetIslandCapacity(TAG_MAP)      / 1024);
	Com_Printf("[RAM] Peak Managed: %zu KB / %zu KB\n",
		peak_managed / 1024, Mem_GetManagedCapacity() / 1024);
	Com_Printf("[RAM] Peak Global: %zu KB / %zu KB\n",
		peak_global  / 1024, Mem_GetIslandCapacity(TAG_GLOBALS)  / 1024);
}


