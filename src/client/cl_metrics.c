/*
 * Makroncast - cl_metrics.c
 *
 * Client-side metric overlays (debug-only).
 *
 *   SCR_DrawProfilingOverlay  -- timers/counters + render gauges (PVR_*);
 *                                cl_metrics_profiling 1..5; 6 alias of 5
 *   SCR_DrawMemOverlay        -- compact memory/PVR gauge rows (cl_metrics_mem 1..6)
 *
 * Both use metric metadata (kind/unit/category) from metrics.c. The memory
 * overlay collapses Used/Cap/Free gauges into one compact row per pool; the
 * underlying metric names/reports are unchanged.
 */

#include "header/client.h"
#include "../common/header/metrics.h"

void DrawStringScaled(int x, int y, const char *s, float factor);
float SCR_GetConsoleScale(void);

static qboolean
ShouldDisplayTimer(const metric_display_t *m, int mode)
{
	if (mode == 6)
	{
		mode = 5;  /* alias: 6 = All */
	}

	switch (mode)
	{
		case 1:
			return (m->category == METRIC_CAT_GAME ||
				m->category == METRIC_CAT_SYSTEM ||
				m->category == METRIC_CAT_FS);
		case 2:
			return (m->category == METRIC_CAT_RENDER);
		case 3:
			return (m->category == METRIC_CAT_UI);
		case 4:
			return (m->category == METRIC_CAT_SOUND);
		default:
			return true;
	}
}

static void
ProfileRowText(const metric_display_t *m, char *buf, size_t bufsize)
{
	char value[48];

	if (!m->has_value)
	{
		snprintf(buf, bufsize, "%-23s -", m->name);
		return;
	}
	Metrics_FormatValue(m->frame_value, m->unit, value, sizeof(value));
	if (m->frame_count > 1)
	{
		snprintf(buf, bufsize, "%-23s %s x%u",
			m->name, value, (unsigned)m->frame_count);
	}
	else
	{
		snprintf(buf, bufsize, "%-23s %s", m->name, value);
	}
}

void
SCR_DrawProfilingOverlay(void)
{
	const metric_display_t *list[192];
	int mode;
	int count;
	int num;
	int i;
	float scale;
	int step;
	int top;
	int bottom;
	int rows;
	int cols;
	int chars;
	int capacity;
	int show;
	int hidden;
	int row;
	int col;
	int x;
	int y;
	char buf[128];

	if (!cl_metrics_profiling || cl_metrics_profiling->value <= 0)
	{
		return;
	}
	mode = (int)cl_metrics_profiling->value;
	count = Metrics_GetCount();
	if (count == 0)
	{
		return;
	}

	/* Fixed order: render gauges first (PVR hardware stats; must stay
	 * visible instead of falling into the "+N hidden" tail), then timers
	 * by catalog name, then counters by catalog name. Never sort by frame
	 * value: rows must stay in place to be readable. Memory gauges belong
	 * to cl_metrics_mem, not here. */
	num = 0;
	for (i = 0; i < count && num < (int)(sizeof(list) / sizeof(list[0])); i++)
	{
		const metric_display_t *m = Metrics_GetDisplay(i);
		if (!m || m->kind != METRIC_KIND_GAUGE ||
		    m->category != METRIC_CAT_RENDER || !ShouldDisplayTimer(m, mode))
			continue;
		list[num++] = m;
	}
	for (i = 0; i < count && num < (int)(sizeof(list) / sizeof(list[0])); i++)
	{
		const metric_display_t *m = Metrics_GetDisplay(i);
		if (!m || m->kind != METRIC_KIND_TIMER || !ShouldDisplayTimer(m, mode))
			continue;
		list[num++] = m;
	}
	for (i = 0; i < count && num < (int)(sizeof(list) / sizeof(list[0])); i++)
	{
		const metric_display_t *m = Metrics_GetDisplay(i);
		if (!m || m->kind != METRIC_KIND_COUNTER || !ShouldDisplayTimer(m, mode))
			continue;
		list[num++] = m;
	}
	if (num == 0)
	{
		return;
	}

	scale = SCR_GetConsoleScale();
	step = (int)(10 * scale);
	if (step < 1)
	{
		step = 1;
	}

	/* Start at the same top padding as the FPS metrics. */
	top = (int)SCR_GetHUDPadY(scale);
	/* Stop before the HUD status bar (HUD strings reach yb -68 plus 8 px). */
	bottom = viddef.height - top - (int)(scale * 76.0f);
	if (bottom < top)
	{
		bottom = top;
	}
	rows = (bottom - top) / step + 1;
	if (rows < 1)
	{
		rows = 1;
	}

	/* Two columns when the console scale leaves enough width (480p scale 1). */
	chars = (int)(viddef.width / (8.0f * scale));
	cols = (chars >= 76) ? 2 : 1;
	capacity = rows * cols;
	if (capacity < 1)
	{
		return;
	}

	show = num;
	hidden = 0;
	if (show > capacity)
	{
		show = capacity - 1;  /* leave the last slot for "+N hidden" */
		if (show < 0)
		{
			show = 0;
		}
		hidden = num - show;
	}

	for (i = 0; i < show; i++)
	{
		col = i / rows;
		row = i % rows;
		if (col >= cols)
		{
			break;
		}
		x = (col == 0) ? 8 : (viddef.width / 2 + 8);
		y = top + row * step;
		ProfileRowText(list[i], buf, sizeof(buf));
		DrawStringScaled(x, y, buf, scale);
	}

	if (hidden > 0 && show < capacity)
	{
		char more[48];
		col = show / rows;
		row = show % rows;
		x = (col == 0) ? 8 : (viddef.width / 2 + 8);
		y = top + row * step;
		snprintf(more, sizeof(more), "+%d hidden", hidden);
		DrawStringScaled(x, y, more, scale);
	}
}

/* ========================================================================
 * COMPACT MEMORY / PVR OVERLAY
 * ======================================================================== */

static qboolean
GaugeValue(const char *name, double *out)
{
	const metric_display_t *m;
	int id;

	if (!out)
	{
		return false;
	}
	id = Metrics_GaugeId(name);
	if (id < 0)
	{
		return false;
	}
	m = Metrics_GetDisplayById(id);
	if (!m || !m->updated)
	{
		return false;
	}
	*out = m->frame_value;
	return true;
}

/* Draw one formatted row. Returns step (0 if text is empty). */
static int
DrawRow(int y, int step, float scale, const char *text)
{
	if (!text || !text[0])
	{
		return 0;
	}
	DrawStringScaled(8, y, text, scale);
	return step;
}

/* `used/cap` and `free` share one unit (KB for RAM/SRAM/PVR, MB for VRAM). */
static void
FormatUsedCapFree(const char *label, const char *used_name, const char *cap_name,
	const char *free_name, const char *extra_name, const char *extra_label,
	double div, const char *unit, char *out, size_t outsz, int *drawn)
{
	double used, cap, freev, extra;
	int len;

	*drawn = 0;
	if (!GaugeValue(used_name, &used) || !GaugeValue(cap_name, &cap))
	{
		return;
	}
	if (free_name && GaugeValue(free_name, &freev))
	{
		len = snprintf(out, outsz, "%-10s %6.0f/%4.0f %s free %4.0f %s",
			label, used / div, cap / div, unit, freev / div, unit);
	}
	else
	{
		len = snprintf(out, outsz, "%-10s %6.0f/%4.0f %s",
			label, used / div, cap / div, unit);
	}
	if (extra_name && extra_label && len > 0 && (size_t)len < outsz &&
	    GaugeValue(extra_name, &extra))
	{
		snprintf(out + len, outsz - (size_t)len, " %s %4.0f %s",
			extra_label, extra / div, unit);
	}
	*drawn = 1;
}

static void
DrawRamPoolRow(const char *label, const char *used_name, const char *cap_name,
	const char *free_name, const char *extra_name, const char *extra_label,
	int y, int step, float scale, int *drawn, int *any)
{
	char line[128];
	int ok;

	*drawn = 0;
	FormatUsedCapFree(label, used_name, cap_name, free_name,
		extra_name, extra_label, 1024.0, "KB", line, sizeof(line), &ok);
	if (!ok)
	{
		return;
	}
	if (DrawRow(y, step, scale, line))
	{
		*drawn += step;
		*any = 1;
	}
}

static void
DrawRamKosRow(int y, int step, float scale, int *drawn, int *any)
{
	double used, sbrk, head, stat;
	char line[128];

	*drawn = 0;
	if (!GaugeValue("RAM_KOS_Used", &used) ||
	    !GaugeValue("RAM_KOS_Sbrk", &sbrk) ||
	    !GaugeValue("RAM_KOS_Headroom", &head) ||
	    !GaugeValue("RAM_KOS_Static", &stat))
	{
		return;
	}
	snprintf(line, sizeof(line),
		"RAM KOS    %6.0f KB sbrk %6.0f head %5.0f static %5.0f",
		used / 1024.0, sbrk / 1024.0, head / 1024.0, stat / 1024.0);
	if (DrawRow(y, step, scale, line))
	{
		*drawn += step;
		*any = 1;
	}
}

static void
DrawVramRow(int y, int step, float scale, int *drawn, int *any)
{
	double used, budget, freev, pct, over;
	char line[128];
	char overstr[16];

	*drawn = 0;
	if (!GaugeValue("VRAM_Used", &used) ||
	    !GaugeValue("VRAM_Budget", &budget))
	{
		return;
	}
	freev = 0;
	pct = 0;
	over = 0;
	GaugeValue("VRAM_Free", &freev);
	GaugeValue("VRAM_Pct", &pct);
	if (GaugeValue("VRAM_Over", &over) && over != 0)
	{
		snprintf(overstr, sizeof(overstr), " OVER");
	}
	else
	{
		overstr[0] = '\0';
	}
	snprintf(line, sizeof(line),
		"VRAM PVR   %6.1f/%4.1f MB free %4.1f MB %3.0f%%%s",
		used / (1024.0 * 1024.0), budget / (1024.0 * 1024.0),
		freev / (1024.0 * 1024.0), pct, overstr);
	if (DrawRow(y, step, scale, line))
	{
		*drawn += step;
		*any = 1;
	}
}

static void
DrawPvrRows(int y, int step, float scale, int *drawn, int *any)
{
	double frame_ms, fps, max_ms, min_fps;
	double reg_ms, rnd_ms, vtx_used, vtx_max, err_isp, err_total;
	char line[160];

	*drawn = 0;
	if (GaugeValue("PVR_FrameMs", &frame_ms) &&
	    GaugeValue("PVR_Fps", &fps) &&
	    GaugeValue("PVR_FrameMsMax", &max_ms) &&
	    GaugeValue("PVR_FpsMin", &min_fps))
	{
		snprintf(line, sizeof(line),
			"PVR frame  %5.1f ms max %5.1f ms %4.1f fps min %4.1f fps",
			frame_ms, max_ms, fps, min_fps);
		if (DrawRow(y, step, scale, line))
		{
			*drawn += step;
			*any = 1;
			y += step;
		}
	}

	if (GaugeValue("PVR_RegMs", &reg_ms) &&
	    GaugeValue("PVR_RndMs", &rnd_ms))
	{
		if (GaugeValue("PVR_VtxBuf", &vtx_used) &&
		    GaugeValue("PVR_VtxBufMax", &vtx_max))
		{
			snprintf(line, sizeof(line),
				"PVR TA     reg %5.1f ms rnd %5.1f ms vtx %4.0f/%4.0f KB",
				reg_ms, rnd_ms, vtx_used / 1024.0, vtx_max / 1024.0);
		}
		else
		{
			snprintf(line, sizeof(line),
				"PVR TA     reg %5.1f ms rnd %5.1f ms",
				reg_ms, rnd_ms);
		}
		if (GaugeValue("PVR_ErrISP", &err_isp) &&
		    GaugeValue("PVR_ErrTotal", &err_total) &&
		    (err_isp != 0 || err_total != 0))
		{
			char err[48];
			snprintf(err, sizeof(err), " err %.0f/%.0f", err_isp, err_total);
			Q_strlcat(line, err, sizeof(line));
		}
		if (DrawRow(y, step, scale, line))
		{
			*drawn += step;
			*any = 1;
		}
	}
}

void
SCR_DrawMemOverlay(void)
{
	int mode;
	float scale;
	int step;
	int y;
	int any;
	int drawn;

	if (!cl_metrics_mem || cl_metrics_mem->value <= 0)
	{
		return;
	}
	mode = (int)cl_metrics_mem->value;
	scale = SCR_GetConsoleScale();
	step = (int)(10 * scale);
	if (step < 1)
	{
		step = 1;
	}
	y = 8;
	any = 0;
	drawn = 0;

	if (mode == 2)
	{
		DrawStringScaled(8, y, "(per-tag detail: mem_dumptag/mem_regions)", scale);
		return;
	}

	/* Pools */
	if (mode == 1 || mode == 6)
	{
		DrawRamPoolRow("RAM Global", "RAM_Global_Used", "RAM_Global_Cap",
			"RAM_Global_Free", "RAM_Global_Buf", "buf",
			y, step, scale, &drawn, &any);
		y += drawn;
		drawn = 0;
		DrawRamPoolRow("RAM Zone", "RAM_Zone_Used", "RAM_Zone_Cap",
			"RAM_Zone_Free", NULL, NULL,
			y, step, scale, &drawn, &any);
		y += drawn;
		drawn = 0;
		DrawRamPoolRow("RAM Hunk", "RAM_Hunk_Used", "RAM_Hunk_Cap",
			"RAM_Hunk_Free", NULL, NULL,
			y, step, scale, &drawn, &any);
		y += drawn;
		drawn = 0;
		{
			double total;
			if (GaugeValue("RAM_Pool_Total", &total))
			{
				char line[128];
				snprintf(line, sizeof(line), "RAM Total          %6.0f KB",
					total / 1024.0);
				if (DrawRow(y, step, scale, line))
				{
					y += step;
					any = 1;
				}
			}
		}
	}

	/* KOS */
	if (mode == 3 || mode == 6)
	{
		DrawRamKosRow(y, step, scale, &drawn, &any);
		y += drawn;
		drawn = 0;
	}

	/* SRAM */
	if (mode == 5 || mode == 6)
	{
		DrawRamPoolRow("SRAM AICA", "SRAM_Used", "SRAM_Cap",
			"SRAM_Free", NULL, NULL, y, step, scale, &drawn, &any);
		y += drawn;
		drawn = 0;
	}

	/* VRAM */
	if (mode == 4 || mode == 6)
	{
		DrawVramRow(y, step, scale, &drawn, &any);
		y += drawn;
		drawn = 0;
	}

	/* PVR */
	if (mode == 6)
	{
		DrawPvrRows(y, step, scale, &drawn, &any);
	}

	if (!any)
	{
		const char *hint = NULL;
		if (mode == 1)
			hint = "(RAM pool gauges unavailable)";
		else if (mode == 3)
			hint = "(KOS gauges are DC-only)";
		else if (mode == 4)
			hint = "(VRAM bridge not loaded)";
		else if (mode == 5)
			hint = "(SRAM bridge not loaded)";
		if (hint)
		{
			DrawStringScaled(8, 8, hint, scale);
		}
	}
}
