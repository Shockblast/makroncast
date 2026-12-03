/*
 * Makroncast - cl_metrics.c
 *
 * [Native Makroncast Module]
 *
 * Client-side metric overlays for real-time profiling.
 *
 * Two overlays share this file:
 *   1. SCR_DrawProfilingOverlay  -- timers/counters (cl_metrics_profiling 1..5; 6 alias of 5)
 *   2. SCR_DrawMemOverlay        -- gauges (cl_metrics_mem 1..6)
 *
 * Both iterate the same metric_display_t[] storage and filter by is_gauge:
 *   - Profiling: skips gauges.
 *   - Memory:    skips timers/counters.
 *
 * Distributed bridges (backends/<bridge>/metrics_*.c) populate the storage
 * via Metrics_SetGauge. Each bridge is enabled by its cl_metrics_<topic> cvar.
 *
 * Memory overlay layout: 2 columns. Left = RAM_* gauges; right = SRAM_*, VRAM_*
 * gauges. This preserves the visual layout of the original cl_memory.c.
 */

#include "header/client.h"
#include "../common/header/metrics.h"

void DrawStringScaled(int x, int y, const char *s, float factor);
float SCR_GetConsoleScale(void);

/* ========================================================================
 * PROFILING OVERLAY (timers + counters)
 * ======================================================================== */

static qboolean ShouldDisplayTimer(const char *name, int mode)
{
	if (mode == 6) mode = 5;  /* alias: 6 = All (symmetry with cl_metrics_mem) */

	/* Mode 1: Game Loop & System (High Level) */
	if (mode == 1) {
		return (strncmp(name, "SV_", 3) == 0 ||
				strncmp(name, "CL_", 3) == 0 ||
				strncmp(name, "FS_", 3) == 0 ||
				strncmp(name, "G_", 2) == 0 ||
				strncmp(name, "Sys_", 4) == 0);
	}

	/* Mode 2: World Rendering */
	if (mode == 2) {
		return (strncmp(name, "R_", 2) == 0 ||
				strncmp(name, "RE_", 3) == 0 ||
				strncmp(name, "D_", 2) == 0);
	}

	/* Mode 3: UI & 2D */
	if (mode == 3) {
		return (strncmp(name, "SCR_", 4) == 0 ||
				strncmp(name, "M_", 2) == 0 ||
				strncmp(name, "CON_", 4) == 0 ||
				strcmp(name, "HUD") == 0 ||
				strcmp(name, "Menu") == 0);
	}

	/* Mode 4: Sound System */
	if (mode == 4) {
		return (strncmp(name, "S_", 2) == 0);
	}

	/* Mode 5 (and 6 alias): All */
	return true;
}

void SCR_DrawProfilingOverlay(void)
{
	if (!cl_metrics_profiling || cl_metrics_profiling->value <= 0) return;
	int mode = (int)cl_metrics_profiling->value;
	int count = Metrics_GetCount();
	if (count == 0) return;

	float scale = SCR_GetConsoleScale();
	/* Row step tracks the glyph size (8px * scale) with vanilla
	 * 2px leading: the old fixed 10px step overlapped rows as soon
	 * as the console scale went above 1. */
	int step = (int)(10 * scale);
	int x = 8, y = 8;
	if (step < 1)
	{
		step = 1;
	}

	for (int i = 0; i < count; i++) {
		const metric_display_t *m = Metrics_GetDisplay(i);
		if (!m || m->is_gauge) continue;        /* profiling shows non-gauges only */
		if (!ShouldDisplayTimer(m->name, mode)) continue;

		char buf[128];
		if (m->is_timer)
			snprintf(buf, sizeof(buf), "%-16s: %7.4f (%u)",
					m->name, m->frame_value, (unsigned)m->frame_count);
		else
			snprintf(buf, sizeof(buf), "%-16s: %7.0f (%u)",
					m->name, m->frame_value, (unsigned)m->frame_count);
		DrawStringScaled(x, y, buf, scale);
		y += step;
	}
}

/* ========================================================================
 * MEMORY OVERLAY (gauges)
 * ======================================================================== */

static qboolean ShouldDisplayMemGauge(const char *name, int mode)
{
	if (mode == 6) return true;  /* all */

	if (mode == 1) {
		return (strncmp(name, "RAM_Pool_",     9) == 0 ||
				strncmp(name, "RAM_Zone_",     9) == 0 ||
				strncmp(name, "RAM_Sys_",      8) == 0 ||
				strncmp(name, "RAM_Hunk_",     9) == 0 ||
				strncmp(name, "RAM_Global_",  11) == 0);
	}
	if (mode == 2) {
		/* Reserved: per-tag granularity lives in ramcast's named
		   regions/buffers (see Mem_DumpBuffers/Mem_DumpTag). The
		   overlay keeps only the live pool triad. */
		return false;
	}
	if (mode == 3) {
		return (strncmp(name, "RAM_KOS_", 8) == 0 ||
				strncmp(name, "RAM_ELF_", 8) == 0);
	}
	if (mode == 4) {
		return (strncmp(name, "VRAM_", 5) == 0);
	}
	if (mode == 5) {
		return (strncmp(name, "SRAM_", 5) == 0);
	}
	return false;
}

void SCR_DrawMemOverlay(void)
{
	if (!cl_metrics_mem || cl_metrics_mem->value <= 0) return;
	int mode = (int)cl_metrics_mem->value;
	int count = Metrics_GetCount();
	if (count == 0) return;

	float scale = SCR_GetConsoleScale();
	/* Same scale-tracking row step as the profiling overlay above. */
	int step = (int)(10 * scale);

	int y = 8;
	int any_gauges_for_mode = 0;
	if (step < 1)
	{
		step = 1;
	}

	for (int i = 0; i < count; i++) {
		const metric_display_t *m = Metrics_GetDisplay(i);
		if (!m || !m->is_gauge) continue;
		if (!ShouldDisplayMemGauge(m->name, mode)) continue;

		any_gauges_for_mode = 1;

		double bytes = m->total_time_ms;
		char buf[128];
		/* Exact KB integers: caps move ±100 KB per boot (sbrk variance)
		   and MiB-labeled-as-MB plus 2-decimal rounding made the overlay
		   disagree with mem_peaks/mem_stats. KB is exact. */
		snprintf(buf, sizeof(buf), "%-20s: %8.0f KB", m->name, bytes / 1024.0);

		DrawStringScaled(8, y, buf, scale);
		y += step;
	}

	if (!any_gauges_for_mode) {
		const char *hint = NULL;
		if (mode == 2) hint = "(per-tag detail: Mem_DumpTag in debug builds)";
		else if (mode == 3) hint = "(KOS gauges are DC-only)";
		else if (mode == 4) hint = "(VRAM bridge not loaded)";
		else if (mode == 5) hint = "(SRAM bridge not loaded)";
		if (hint) {
			DrawStringScaled(8, 8, hint, scale);
		}
	}
}
