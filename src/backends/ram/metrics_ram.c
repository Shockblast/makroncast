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
 * NOTE on includes: the forced-include rule in Makefile:37 is overridden
 * for backends/ram/ (Makefile:268), so we include common.h explicitly here.
 * Include path is just "common.h" (not "header/common.h") because
 * WRAP_INC in objs_common.mk:9 already adds -I$(MAKRONCAST_SRC)/common/header.
 * No need to include bridge_ram.h: header/memory.h already includes it
 * transitively.
 *
 * NOTE: RAM_TAG_Cv-Cmd preserves the behaviour of the original
 * cl_memory.c:75 (sum of TAG_CVAR + TAG_CMD into a single gauge). The
 * wart is pre-existing; this implementation does not introduce it.
 * Splitting into two separate gauges (RAM_TAG_Cv + RAM_TAG_Cmd) is left
 * for follow-up.
 */

#include "common.h"
#include "../backends/metrics/metrics_common.h"
#include "memory.h"
#include "../backends/video/metrics_vram.h"
#include "../../client/refresh/r_shared.h"
#include "../../client/sound/header/sound.h"

#ifdef PLATFORM_DC
#include <kos.h>
extern size_t KOS_GetSystemUsedRam(void);
#endif

/* === Budget cvars (lazy-inited in Bridge_RAM_PublishMetrics) === */
static cvar_t *cl_metrics_hunk_budget = NULL;
static cvar_t *cl_metrics_heap_budget = NULL;
static int     prev_hunk_over = 0;
static int     prev_heap_over = 0;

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

void Bridge_RAM_PublishMetrics(void) {
	if (!cl_metrics_mem || !cl_metrics_mem->value) return;

	/* Lazy cvar init */
	if (!cl_metrics_hunk_budget) {
		cl_metrics_hunk_budget = Cvar_Get("cl_metrics_hunk_budget", "4.5", CVAR_ARCHIVE);
		cl_metrics_heap_budget = Cvar_Get("cl_metrics_heap_budget", "2.5", CVAR_ARCHIVE);
	}

	size_t hunk_used = Mem_GetIslandUsed(TAG_MAP);
	size_t heap_used = Mem_GetIslandUsed(RAM_TAG_NONE);

	Metrics_SetGauge("RAM_Pool_Total",     (double)Mem_GetTotalUsed());
	Metrics_SetGauge("RAM_Managed_Used",   (double)heap_used);
	Metrics_SetGauge("RAM_Managed_Cap",    (double)Mem_GetIslandCapacity(RAM_TAG_NONE));
	Metrics_SetGauge("RAM_Hunk_Used",      (double)hunk_used);
	Metrics_SetGauge("RAM_Hunk_Cap",       (double)Mem_GetIslandCapacity(TAG_MAP));

	{
		size_t bsp = 0, mdl = 0, spr = 0;
		Mod_GetModelMemory(&bsp, &mdl, &spr);
		Metrics_SetGauge("RAM_TAG_BSP",    (double)bsp);
		Metrics_SetGauge("RAM_TAG_Mdl",    (double)mdl);
		Metrics_SetGauge("RAM_TAG_Spr",    (double)spr);
	}
	Metrics_SetGauge("RAM_TAG_Tex",        (double)Bridge_VRAM_GetUsed());
	Metrics_SetGauge("RAM_TAG_Snd",        (double)S_GetSoundRamStats());
	Metrics_SetGauge("RAM_TAG_UI",         (double)Mem_GetUsedByTag(TAG_UI));

	/* Tags not previously tracked (added by investigation) */
	Metrics_SetGauge("RAM_TAG_Temp",       (double)Mem_GetUsedByTag(TAG_TEMP));
	Metrics_SetGauge("RAM_TAG_Render",     (double)Mem_GetUsedByTag(TAG_RENDERER));
	Metrics_SetGauge("RAM_TAG_Cin",        (double)Mem_GetUsedByTag(TAG_CINEMATIC));
	Metrics_SetGauge("RAM_TAG_FS",         (double)Mem_GetUsedByTag(TAG_FILESYSTEM));
	Metrics_SetGauge("RAM_TAG_Client",     (double)Mem_GetUsedByTag(TAG_CLIENT));
	Metrics_SetGauge("RAM_TAG_Cv-Cmd",     (double)(Mem_GetUsedByTag(TAG_CVAR) + Mem_GetUsedByTag(TAG_CMD)));
	Metrics_SetGauge("RAM_TAG_Game",       (double)(Mem_GetUsedByTag(MK_TAG_GAME) + Mem_GetUsedByTag(MK_TAG_LEVEL)));

	/* Other = total heap minus all tagged blocks and their overhead
	   (catches tag-0 Z_Malloc blocks + block header overhead). */
	{
		size_t tagged_total = 1;  /* start at 1 to avoid div-by-zero below */
		tagged_total += Mem_GetUsedByTag(TAG_UI);
		tagged_total += Mem_GetUsedByTag(TAG_TEMP);
		tagged_total += Mem_GetUsedByTag(TAG_RENDERER);
		tagged_total += Mem_GetUsedByTag(TAG_CINEMATIC);
		tagged_total += Mem_GetUsedByTag(TAG_FILESYSTEM);
		tagged_total += Mem_GetUsedByTag(TAG_CLIENT);
		tagged_total += Mem_GetUsedByTag(TAG_CVAR) + Mem_GetUsedByTag(TAG_CMD);
		tagged_total += Mem_GetUsedByTag(MK_TAG_GAME) + Mem_GetUsedByTag(MK_TAG_LEVEL);
		tagged_total += Mem_GetUsedByTag(TAG_SOUND);
		tagged_total += Mem_GetUsedByTag(TAG_RENDER_STATIC);
		tagged_total += Mem_GetUsedByTag(TAG_SURFACE_CACHE);

		double other = (double)heap_used - (double)tagged_total;
		if (other < 0) other = 0;
		Metrics_SetGauge("RAM_TAG_Other", other);
	}

#ifdef PLATFORM_DC
	{
		size_t kos = KOS_GetSystemUsedRam();
		size_t managed_cap = Mem_GetIslandCapacity(RAM_TAG_NONE);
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
