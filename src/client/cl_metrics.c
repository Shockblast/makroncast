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
 * Memory overlay layout: 2 columns. Left = RAM_* gauges; right = AICA_*, VRAM_*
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
	int x = 8, y = 8;

	for (int i = 0; i < count; i++) {
		const metric_display_t *m = Metrics_GetDisplay(i);
		if (!m || m->is_gauge) continue;        /* profiling shows non-gauges only */
		if (!ShouldDisplayTimer(m->name, mode)) continue;

		char buf[128];
		snprintf(buf, sizeof(buf), "%-16s: %7.4f (%u)",
				m->name, m->total_time_ms, (unsigned)m->count);
		DrawStringScaled(x, y, buf, scale);
		y += 10;
	}
}

/* ========================================================================
 * MEMORY OVERLAY (gauges)
 * ======================================================================== */

typedef enum {
	MEM_COL_LEFT  = 0,  /* RAM_*, RAM_KOS_*, RAM_ELF_* */
	MEM_COL_RIGHT = 1   /* AICA_*, VRAM_* */
} mem_column_t;

static mem_column_t MemColumnFor(const char *name)
{
	if (strncmp(name, "AICA_", 5) == 0) return MEM_COL_RIGHT;
	if (strncmp(name, "VRAM_", 5) == 0) return MEM_COL_RIGHT;
	return MEM_COL_LEFT;
}

static qboolean ShouldDisplayMemGauge(const char *name, int mode)
{
	if (mode == 6) return true;  /* all */

	if (mode == 1) {
		return (strncmp(name, "RAM_Pool_",     9) == 0 ||
				strncmp(name, "RAM_Managed_", 12) == 0 ||
				strncmp(name, "RAM_Sys_",      8) == 0 ||
				strncmp(name, "RAM_Hunk_",     9) == 0 ||
				strncmp(name, "RAM_Global_",  11) == 0);
	}
	if (mode == 2) {
		return (strncmp(name, "RAM_TAG_", 8) == 0);
	}
	if (mode == 3) {
		return (strncmp(name, "RAM_KOS_", 8) == 0 ||
				strncmp(name, "RAM_ELF_", 8) == 0);
	}
	if (mode == 4) {
		return (strncmp(name, "VRAM_", 5) == 0);
	}
	if (mode == 5) {
		return (strncmp(name, "AICA_", 5) == 0);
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

	/* 2-column layout matching the original cl_memory.c */
	int y_left  = 8;
	int y_right = 8 + (int)(35 * scale);
	int any_gauges_for_mode = 0;

	for (int i = 0; i < count; i++) {
		const metric_display_t *m = Metrics_GetDisplay(i);
		if (!m || !m->is_gauge) continue;       /* mem shows gauges only */
		if (!ShouldDisplayMemGauge(m->name, mode)) continue;

		any_gauges_for_mode = 1;

		double bytes = m->total_time_ms;
		char buf[128];
		if (bytes >= 1024.0 * 1024.0) {
			snprintf(buf, sizeof(buf), "%-20s: %6.2f MB", m->name, bytes / (1024.0 * 1024.0));
		} else {
			snprintf(buf, sizeof(buf), "%-20s: %6.1f KB", m->name, bytes / 1024.0);
		}

		if (MemColumnFor(m->name) == MEM_COL_RIGHT) {
			DrawStringScaled(160, y_right, buf, scale);
			y_right += 10;
		} else {
			DrawStringScaled(8, y_left, buf, scale);
			y_left += 10;
		}
	}

	if (!any_gauges_for_mode) {
		const char *hint = NULL;
		if (mode == 3) hint = "(KOS gauges are DC-only)";
		else if (mode == 4) hint = "(VRAM bridge not loaded)";
		else if (mode == 5) hint = "(AICA bridge not loaded)";
		if (hint) {
			DrawStringScaled(8, 8, hint, scale);
		}
	}
}
