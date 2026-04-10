/*
 * Makroncast - cl_metrics.c
 * 
 * [Native Makroncast Module]
 * 
 * Client-side metrics overlay for real-time profiling.
 * Displays detailed timing information for various engine stages, 
 * helping identify performance bottlenecks on Dreamcast hardware.
 */

#include "header/client.h"
#include "../common/header/metrics.h"

// Engine drawing functions
void DrawStringScaled(int x, int y, const char *s, float factor);
float SCR_GetConsoleScale(void);

// Helper to check if we should display this metric
static qboolean ShouldDisplayMetric(const char *name, int mode) {

	// Mode 1: Game Loop & System (High Level)
	if (mode == 1) { 
		return (strncmp(name, "SV_", 3) == 0 ||
				strncmp(name, "CL_", 3) == 0 ||
				strncmp(name, "FS_", 3) == 0 ||
				strncmp(name, "G_", 2) == 0 ||
				strncmp(name, "Sys_", 4) == 0);
	}

	// Mode 2: World Rendering (3D Optimization Focus)
	if (mode == 2) { 
		return (strncmp(name, "R_", 2) == 0 ||
				strncmp(name, "RE_", 3) == 0 ||
				strncmp(name, "D_", 2) == 0);
	}
	
	// Mode 3: UI & 2D
	if (mode == 3) { 
		return (strncmp(name, "SCR_", 4) == 0 ||
				strncmp(name, "M_", 2) == 0 ||
				strncmp(name, "CON_", 4) == 0 ||
				strcmp(name, "HUD") == 0 || // Custom Labels
				strcmp(name, "Menu") == 0);
	}

	// Mode 4: Sound System
	if (mode == 4) { 
		return (strncmp(name, "S_", 2) == 0);
	}

	// mode 5: All
	return true;
}

void SCR_DrawMetricsOverlay(void)
{
	float scale = SCR_GetConsoleScale();
	int x = 8, y = 8; 
	int count = Metrics_GetCount();
	int display_mode = (int)cl_stats_metrics->value;

	if (count == 0 || display_mode <= 0)
	{
		return;
	}

	for (int i = 0; i < count; i++)
	{
		const metric_display_t *m = Metrics_GetDisplay(i);
		char buf[128];
		
		if (!m || !ShouldDisplayMetric(m->name, display_mode))
		{
			continue;
		}

		if (m->count > 1)
		{
			snprintf(buf, sizeof(buf), "%-16s: %6.3f (%u)",
					m->name, m->total_time_ms, (unsigned)m->count);
		}
		else
		{
			snprintf(buf, sizeof(buf), "%-16s: %6.3f (%u)",
					m->name, m->total_time_ms, (unsigned)m->count);
		}
		DrawStringScaled(x, y, buf, scale);
		y += 10;
	}
}
