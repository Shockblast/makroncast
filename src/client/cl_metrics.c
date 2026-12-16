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

#ifdef PLATFORM_DC
#include "../backends/hal_fs.h"
#include <errno.h>
#include <dc/pvr.h>
#include <sys/stat.h>
#endif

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

/* ========================================================================
 * FREEZE REPORT (SD): grouped metrics_dump + mapname + viewpos.
 * SD-only (debug): streamed via fs_sd to /sd/quake2/MKFRZnn.txt.
 * ======================================================================== */

#define FRZ_SD_NAME "MKFRZ"
#define FRZ_BUFSIZE (16 * 1024)

extern int r_dlight_marked;
#if defined(PLATFORM_DC) && defined(RENDERER_PVR)
__attribute__((weak)) size_t PVR_VramTrackedBytes(void);
__attribute__((weak)) int PVR_VramAllocCount(void);
__attribute__((weak)) int PVR_VramAllocPeak(void);
__attribute__((weak)) int PVR_AliasGlowPeak(void);
#endif

/* Zone buffer, allocated lazily (see Frz_EnsureBuf): the freeze paths
   are rare diagnostic commands, so 16 KiB should not sit in BSS forever.
   frz_buf is freed by every synchronous consumer and by the phase-2
   SD flush. */
static char *frz_buf;
static int frz_pos;
static qboolean frz_in_save;
static qboolean frz_pending_sd;

static void (*frz_sink)(const char *);

static qboolean
Frz_EnsureBuf(void)
{
	if (!frz_buf)
		frz_buf = Z_TagMalloc(FRZ_BUFSIZE, TAG_CLIENT);

	return frz_buf != NULL;
}

static void
Frz_FreeBuf(void)
{
	if (frz_buf)
	{
		Z_Free(frz_buf);
		frz_buf = NULL;
	}
	frz_pos = 0;
}

static void
Frz_Append(const char *line)
{
	int room;
	int n;

	if (!frz_buf)
		return;
	room = FRZ_BUFSIZE - frz_pos - 1;
	if (room <= 1)
		return;
	n = (int)strlen(line);
	if (n > room)
		n = room;
	memcpy(frz_buf + frz_pos, line, (size_t)n);
	frz_pos += n;
	frz_buf[frz_pos] = '\0';
}

static void
Frz_Emit(const char *line)
{
	if (frz_sink)
		frz_sink(line);
	else
		Frz_Append(line);
}

/* File-only grouping (overlay unchanged). Emit order:
 * PVR TA -> alias/entities -> world -> lights -> frame/misc. */
static int
Frz_Group(const char *name)
{
	if (!strncmp(name, "PVR_", 4))
		return 1;
	if (!strncmp(name, "MCMD_", 5))
		return 2;
	if (!strncmp(name, "RAM_", 4) || !strncmp(name, "VRAM_", 5) ||
	    !strncmp(name, "SRAM_", 5) || !strncmp(name, "MEM_", 4))
		return 3;
	if (!strncmp(name, "R_Alias", 7) || !strncmp(name, "R_Glow", 6) ||
	    !strncmp(name, "R_DrawEntities", 14) ||
	    !strncmp(name, "R_DrawViewModel", 15) ||
	    !strncmp(name, "R_Beam", 6) || !strncmp(name, "R_Sprite", 8))
		return 4;
	if (!strncmp(name, "R_DrawWorld", 11) || !strncmp(name, "R_World", 7) ||
	    !strncmp(name, "R_Brush", 7) || !strncmp(name, "R_Strip", 7) ||
	    !strncmp(name, "R_AlphaSurf", 11) || !strncmp(name, "R_EntLM", 7))
		return 5;
	if (!strncmp(name, "R_Dlight", 8) || !strncmp(name, "R_Flash", 7) ||
	    !strncmp(name, "R_Light", 7) || !strncmp(name, "R_Shad", 6) ||
	    !strncmp(name, "R_Flare", 7) || !strncmp(name, "R_PolyBlend", 11) ||
	    !strncmp(name, "R_WorldLightmap", 15) ||
	    !strncmp(name, "R_EntLightmap", 14) ||
	    !strncmp(name, "R_WorldGlow", 11) || !strncmp(name, "R_GlowEmit", 10))
		return 6;
	if (!strncmp(name, "R_Render", 8) || !strncmp(name, "R_Frame", 7) ||
	    !strncmp(name, "R_Begin", 7) || !strncmp(name, "R_End", 5))
		return 7;
	if (!strncmp(name, "HW_", 3))
		return 9;
	if (!strncmp(name, "R_", 2))
		return 8;
	return 10;
}

static const char *
Frz_GroupName(int g)
{
	const char *n;

	n = "misc";
	if (g == 1)
		n = "pvr-ta";
	else if (g == 2)
		n = "mcmd";
	else if (g == 3)
		n = "mem";
	else if (g == 4)
		n = "alias-entities";
	else if (g == 5)
		n = "world";
	else if (g == 6)
		n = "lights";
	else if (g == 7)
		n = "frame";
	else if (g == 8)
		n = "render-other";
	else if (g == 9)
		n = "hw-counters";
	return n;
}

/* Map + view context shared by the reports (freeze uses it above,
 * metrics_dump via metrics.c). Strong impl: cl state lives here. */
void
Metrics_ViewContext(char *map, size_t mapsize, vec3_t org, vec3_t ang)
{
	const char *csmap;
	const char *dot;

	if (map && mapsize) {
		Q_strlcpy(map, "?", mapsize);
		csmap = cl.configstrings[CS_MODELS + 1];
		if (csmap && csmap[0]) {
			if (!strncmp(csmap, "maps/", 5))
				csmap += 5;
			Q_strlcpy(map, csmap, mapsize);
			dot = strchr(map, '.');
			if (dot)
				*(char *)dot = '\0';
		}
	}
	if (org) {
		org[0] = cl.refdef.vieworg[0];
		org[1] = cl.refdef.vieworg[1];
		org[2] = cl.refdef.vieworg[2];
	}
	if (ang) {
		ang[0] = cl.refdef.viewangles[0];
		ang[1] = cl.refdef.viewangles[1];
		ang[2] = cl.refdef.viewangles[2];
	}
}

static void
Frz_Build(void)
{
	char line[256];
	char mapname[MAX_QPATH];
	float vieworg[3];
	float viewang[3];
	int count;
	int i;
	int g;
	int shown;

	frz_pos = 0;

	/* Sink mode (metrics_dump) streams line by line and never touches
	   frz_buf; only the capture paths need the zone buffer. */
	if (!frz_sink)
	{
		if (!Frz_EnsureBuf())
			return;
		frz_buf[0] = '\0';
	}

	Metrics_ViewContext(mapname, sizeof(mapname), vieworg, viewang);

	Com_sprintf(line, sizeof(line),
		"FRZ-BEGIN map=%s view=(%.0f %.0f %.0f) ang=(%.0f %.0f %.0f) "
		"ent=%d dl=%d part=%d marked=%d\n",
		mapname,
		vieworg[0], vieworg[1], vieworg[2],
		viewang[0], viewang[1], viewang[2],
		cl.refdef.num_entities, cl.refdef.num_dlights,
		cl.refdef.num_particles, r_dlight_marked);
	Frz_Emit(line);

#ifdef PLATFORM_DC
	{
		pvr_stats_t st;
		int ok;
		float regms;
		float rndms;
		float framems;

		ok = (pvr_get_stats(&st) == 0);
		if (ok) {
			regms = (float)st.reg_last_time / 1000000.0f;
			rndms = (float)st.rnd_last_time / 1000000.0f;
			framems = (float)st.frame_last_time / 1000000.0f;
			Com_sprintf(line, sizeof(line),
				"FRZ-PVR reg=%.3fms rnd=%.3fms frame=%.3fms fps=%.1f "
				"vtx=%luKB max=%luKB frames=%lu",
				regms, rndms, framems, (double)st.frame_rate,
				(unsigned long)(st.vtx_buffer_used / 1024),
				(unsigned long)(st.vtx_buffer_used_max / 1024),
				(unsigned long)st.frame_count);
			Frz_Emit(line);
#if defined(RENDERER_PVR)
			{
				unsigned long availkb;
				char line2[128];

				availkb = (unsigned long)(pvr_mem_available() / 1024);
				if (PVR_VramTrackedBytes)
					Com_sprintf(line2, sizeof(line2),
						" avail=%luKB tracked=%luKB\n", availkb,
						(unsigned long)(PVR_VramTrackedBytes() / 1024));
				else
					Com_sprintf(line2, sizeof(line2),
						" avail=%luKB tracked=?\n", availkb);
				Frz_Emit(line2);
				if (PVR_VramAllocCount && PVR_VramAllocPeak && PVR_AliasGlowPeak)
				{
					Com_sprintf(line2, sizeof(line2),
						" allocs=%d (peak %d) glowpeak=%d\n",
						PVR_VramAllocCount(), PVR_VramAllocPeak(),
						PVR_AliasGlowPeak());
					Frz_Emit(line2);
				}
			}
#else
			Com_sprintf(line, sizeof(line), "\n");
			Frz_Emit(line);
#endif
		} else {
			Com_sprintf(line, sizeof(line), "FRZ-PVR (no stats)\n");
			Frz_Emit(line);
		}
	}
#else
	Com_sprintf(line, sizeof(line), "FRZ-PVR (PC: sin TA)\n");
	Frz_Emit(line);
#endif

	count = Metrics_GetCount();
	for (g = 1; g <= 10; g++) {
		shown = 0;
		for (i = 0; i < count; i++) {
			const metric_display_t *m;
			m = Metrics_GetDisplay(i);
			if (!m || !m->name[0])
				continue;
			if (Frz_Group(m->name) != g)
				continue;
			if (!shown) {
				Com_sprintf(line, sizeof(line), "FRZ-GROUP %s\n",
					Frz_GroupName(g));
				Frz_Emit(line);
				shown = 1;
			}
			if (m->is_gauge)
				Com_sprintf(line, sizeof(line), "FRZ %s %.0f\n",
					m->name, m->total_time_ms);
			else if (m->is_timer)
				Com_sprintf(line, sizeof(line), "FRZ %s %.4f (%u) max=%.3f\n",
					m->name, m->frame_value,
					(unsigned)m->frame_count, m->max_time_ms);
			else
				Com_sprintf(line, sizeof(line), "FRZ %s %.0f (%u)\n",
					m->name, m->frame_value,
					(unsigned)m->frame_count);
			Frz_Emit(line);
		}
	}
	/* Lifetime totals (persistent counters only): the grouped pass
	 * above shows last-frame values; session totals live here. */
	Frz_Emit("FRZ-GROUP lifetime\n");
	shown = 0;
	for (i = 0; i < count; i++) {
		const metric_display_t *m;
		m = Metrics_GetDisplay(i);
		if (!m || !m->name[0] || m->is_gauge || !m->is_persistent)
			continue;
		if (m->total_count == 0)
			continue;
		shown = 1;
		if (m->is_timer)
			Com_sprintf(line, sizeof(line), "FRZ-LIFE %s %.3f (%u)\n",
				m->name, m->total_value,
				(unsigned)m->total_count);
		else
			Com_sprintf(line, sizeof(line), "FRZ-LIFE %s %.0f (%u)\n",
				m->name, m->total_value,
				(unsigned)m->total_count);
		Frz_Emit(line);
	}
	if (!shown)
		Frz_Emit("FRZ-LIFE (none)\n");

	Com_sprintf(line, sizeof(line), "FRZ-END map=%s\n", mapname);
	Frz_Emit(line);
}

/* Unified dump emitter for metrics.c (metrics_dump): same grouped
 * snapshot as the freeze report, through the caller's sink. */
void
Metrics_DumpUnifiedEmit(void (*emit)(const char *))
{
	frz_sink = emit;
	Frz_Build();
	frz_sink = NULL;
}

#ifdef PLATFORM_DC
/*
 * "save logs to SD" dev command: reports mount/path/log diagnostics both
 * on the Quake console and in /sd/quake2/SDLOG.txt (fallback /sd/SDLOG.txt).
 * All SD writes go through fs_sd; this function only gathers the info and
 * formats the report (static buffers: works even when the zone is full).
 */
void
Metrics_SaveLogs_f(void)
{
	static char report[2048];
	char work[MAX_OSPATH];
	char qpath[MAX_OSPATH];
	char tried[2][64];
	struct stat st;
	int len;
	int sync_rv;
	int sync_err;
	int q_open_err;
	int sd_rc;
	int sd_err;
	int dir_rc;
	int dir_err;
	int sd_ready;
	int diag_ok;
	int diag_err;
	int close_rc;
	int i;
	const char *ring1;
	const char *ring2;
	size_t ring1_len;
	size_t ring2_len;
	fs_sd_file_t f;
	extern FILE *logfile;
	extern cvar_t *logfile_active;

	Sys_GetWorkDir(work, sizeof(work));
	Com_sprintf(qpath, sizeof(qpath), "%s/qconsole.log", FS_Gamedir());

	sd_ready = FS_SD_Ensure();

	/* Write any buffered qconsole text first (without fsync) so the
	 * header below reports the real logfile state. */
	errno = 0;
	(void)Com_LogFlush(0);

	errno = 0;
	Com_Printf("sdlog: basedir=%s gamedir=%s logfile_cvar=%s logfile_open=%s sd=%s\n",
		work, FS_Gamedir(),
		logfile_active ? logfile_active->string : "(null)",
		logfile ? "yes" : "no",
		sd_ready ? "yes" : "no");
	q_open_err = logfile ? 0 : errno;

	errno = 0;
	sd_rc = stat("/sd", &st);
	sd_err = errno;
	Com_Printf("sdlog: stat /sd -> %s (errno=%d %s)\n",
		sd_rc == 0 ? "OK" : "FAILED", sd_err,
		FS_SD_ErrName(sd_err));

	errno = 0;
	dir_rc = stat("/sd/quake2", &st);
	dir_err = errno;
	Com_Printf("sdlog: stat /sd/quake2 -> %s (errno=%d %s)\n",
		dir_rc == 0 ? "OK" : "FAILED", dir_err,
		FS_SD_ErrName(dir_err));

	sync_rv = 0;
	sync_err = 0;
	errno = 0;
	sync_rv = Com_LogFlush(1);
	sync_err = errno;
	Com_Printf("sdlog: qconsole flush+sync -> %s (rc=%d errno=%d %s) %s\n",
		sync_rv == 0 ? "OK" : "FAILED", sync_rv, sync_err,
		FS_SD_ErrName(sync_err), qpath);

	len = snprintf(report, sizeof(report),
		"SDLOG diagnostic\n"
		"basedir=%s\ngamedir=%s\nqconsole=%s\n"
		"logfile_cvar=%s logfile_open=%s qconsole_open_errno=%d\n"
		"zone=%u/%u KB global=%u/%u KB hunk=%u/%u KB\n"
		"stat(/sd)=%d errno=%d %s\n"
		"stat(/sd/quake2)=%d errno=%d %s\n"
		"qconsole_sync=%s rc=%d errno=%d %s\n",
		work, FS_Gamedir(), qpath,
		logfile_active ? logfile_active->string : "(null)",
		logfile ? "yes" : "no", q_open_err,
		(unsigned)(MEM_GetManagedUsed() / 1024),
		(unsigned)(MEM_GetManagedCapacity() / 1024),
		(unsigned)(MEM_GetIslandUsed(TAG_GLOBALS) / 1024),
		(unsigned)(MEM_GetIslandCapacity(TAG_GLOBALS) / 1024),
		(unsigned)(MEM_GetIslandUsed(TAG_MAP) / 1024),
		(unsigned)(MEM_GetIslandCapacity(TAG_MAP) / 1024),
		sd_rc, sd_err, FS_SD_ErrName(sd_err),
		dir_rc, dir_err, FS_SD_ErrName(dir_err),
		sync_rv == 0 ? "OK" : "FAILED",
		sync_rv, sync_err, FS_SD_ErrName(sync_err));
	if (len < 0)
		len = 0;
	if (len >= (int)sizeof(report))
		len = (int)sizeof(report) - 1;

	Com_sprintf(tried[0], sizeof(tried[0]), "/sd/quake2/SDLOG.txt");
	Com_sprintf(tried[1], sizeof(tried[1]), "/sd/SDLOG.txt");

	diag_ok = 0;
	diag_err = 0;
	Com_LogRingChunks(&ring1, &ring1_len, &ring2, &ring2_len);
	for (i = 0; i < 2 && !diag_ok; i++)
	{
		if (!FS_SD_OpenFixed(tried[i], &f))
		{
			diag_err = f.err;
			Com_Printf("sdlog: open %s FAILED (%s errno=%d %s)\n",
				tried[i], FS_SD_StatusName(f.status),
				diag_err, FS_SD_ErrName(diag_err));
			continue;
		}
		if (!FS_SD_Write(&f, report, (size_t)len))
		{
			diag_err = f.err;
			close_rc = FS_SD_Close(&f);
			Com_Printf("sdlog: write header %s FAILED (%s errno=%d %s)\n",
				tried[i], FS_SD_StatusName(f.status),
				diag_err, FS_SD_ErrName(diag_err));
			continue;
		}
		if (ring1_len > 0)
		{
			if (!FS_SD_Write(&f, "---- console ring ----\n", 23) ||
			    !FS_SD_Write(&f, ring1, ring1_len) ||
			    (ring2_len > 0 && !FS_SD_Write(&f, ring2, ring2_len)))
			{
				diag_err = f.err;
				close_rc = FS_SD_Close(&f);
				Com_Printf("sdlog: write ring %s FAILED (%s errno=%d %s)\n",
					tried[i], FS_SD_StatusName(f.status),
					diag_err, FS_SD_ErrName(diag_err));
				continue;
			}
		}
		close_rc = FS_SD_Close(&f);
		if (close_rc != FS_SD_OK)
		{
			diag_err = f.err;
			Com_Printf("sdlog: close/sync %s FAILED (%s errno=%d %s)\n",
				tried[i], FS_SD_StatusName(f.status),
				diag_err, FS_SD_ErrName(diag_err));
			continue;
		}
		diag_ok = 1;
		Com_Printf("sdlog: OK wrote %s (%d bytes + %d ring bytes)\n",
			tried[i], len, (int)(ring1_len + ring2_len));
	}
	if (!diag_ok)
	{
		Com_Printf("sdlog: FAILED could not write SD diagnostic (last errno=%d %s)\n",
			diag_err, FS_SD_ErrName(diag_err));
	}

	/* Final flush+sync so the result lines above land in qconsole.log too. */
	errno = 0;
	sync_rv = Com_LogFlush(1);
	if (sync_rv != 0)
	{
		Com_Printf("sdlog: final qconsole flush+sync FAILED rc=%d errno=%d %s\n",
			sync_rv, errno, FS_SD_ErrName(errno));
	}

	/* If invoked from the menu, reveal the result on screen immediately:
	 * close the menu and switch to the console (also works disconnected,
	 * unlike the legacy toggleconsole path). */
	if (cls.key_dest == key_menu)
	{
		M_ForceMenuOff();
		cls.key_dest = key_console;
	}
}
#endif

static void
Frz_PrintSDResult(const char *who, int ok, const fs_sd_result_t *res)
{
	if (ok)
	{
		Com_Printf("SD: wrote %s (%u KB)\n", res->path,
			(unsigned)(res->written / 1024));
	}
	else
	{
		if (res->err)
		{
			Com_Printf("%s: SD %s%s%s (errno=%d %s)\n", who,
				FS_SD_StatusName(res->status),
				res->path[0] ? " for " : "",
				res->path, res->err, FS_SD_ErrName(res->err));
		}
		else
		{
			Com_Printf("%s: SD %s%s%s\n", who,
				FS_SD_StatusName(res->status),
				res->path[0] ? " for " : "", res->path);
		}
	}
}

static void
Frz_Report_f(void)
{
	Frz_Build();
	if (frz_buf)
		Com_Printf("%s", frz_buf);
	else
		Com_Printf("(frz: report unavailable, heap OOM)\n");
	Frz_FreeBuf();
}

static void
Frz_SaveSD_f(void)
{
	fs_sd_result_t res;
	int ok;

	if (frz_in_save)
		return;
	frz_in_save = true;
	Frz_Build();
	if (!frz_buf)
	{
		Com_Printf("(frz: report unavailable, heap OOM)\n");
		frz_in_save = false;
		frz_pending_sd = false;
		return;
	}
	Com_Printf("%s", frz_buf);
	ok = FS_SD_SaveSlotText(FRZ_SD_NAME, frz_buf, strlen(frz_buf), &res);
	Frz_PrintSDResult("frzreport_save", ok, &res);
	frz_in_save = false;
	frz_pending_sd = false;
	Frz_FreeBuf();
}

void
FrzReport_Init(void)
{
	Cmd_AddCommand("frzreport", Frz_Report_f);
	Cmd_AddCommand("frzreport_save", Frz_SaveSD_f);
#ifdef PLATFORM_DC
	Cmd_AddCommand("savelogs", Metrics_SaveLogs_f);
#endif
}

/* Two-phase auto-save. Phase 1 (render path, cheap): snapshot into
 * the zone buffer + serial, mark the dump pending. Phase 2
 * (FrzReport_Flush, from PVR_EndFrame): the SD write outside
 * BeginFrame, then the buffer is freed. If the phase-1 alloc fails
 * (e.g. under the heap leak this report exists to diagnose) the
 * snapshot is skipped loudly instead of flushing garbage. */
void
FrzReport_AutoHook(void)
{
	if (frz_in_save)
		return;
	Com_Printf("FRZ: stall detected, snapshot...\n");
	Frz_Build();
	if (frz_buf)
	{
		Com_Printf("%s", frz_buf);
		frz_pending_sd = true;
	}
	else
	{
		Com_Printf("(frz: snapshot lost, heap OOM)\n");
	}
}

void
FrzReport_Flush(void)
{
	fs_sd_result_t res;
	int ok;

	if (!frz_pending_sd || frz_in_save)
		return;
	if (!frz_buf)
	{
		frz_pending_sd = false;
		return;
	}
	frz_in_save = true;
	ok = FS_SD_SaveSlotText(FRZ_SD_NAME, frz_buf, strlen(frz_buf), &res);
	if (!ok)
		Frz_PrintSDResult("frzreport_save", ok, &res);
	frz_in_save = false;
	frz_pending_sd = false;
	Frz_FreeBuf();
}

#ifdef PLATFORM_DC
/* Ramcast debug-log capture (canary builds): ring of recent log lines;
 * on the PANIC line, flushes them to SD via Frz_CrashReport
 * before ramcast aborts. Best-effort synchronous write from the panic
 * context — the process is dying anyway; the crash latch inside
 * Frz_CrashReport keeps re-entrant panics single-shot. */
static char frz_panic_log[2048];
static int frz_panic_log_len;

void
Frz_RamcastLogCapture(int level, const char *line)
{
	size_t ll;

	(void)level;
	if (!line)
		return;

	ll = strlen(line);
	if (ll > 200)
		ll = 200;
	if (frz_panic_log_len + (int)ll >= (int)sizeof(frz_panic_log) - 1)
	{
		memmove(frz_panic_log, frz_panic_log + 1024,
			(size_t)(frz_panic_log_len - 1024));
		frz_panic_log_len -= 1024;
	}
	memcpy(frz_panic_log + frz_panic_log_len, line, ll);
	frz_panic_log_len += (int)ll;
	frz_panic_log[frz_panic_log_len] = '\0';

	if (strstr(line, "PANIC:"))
		Frz_CrashReport("canary_panic", frz_panic_log);
}

/* One-shot SD crash report for fatal engine errors (hooked from
 * Com_Error ERR_FATAL in clientserver.c and Sys_Error in sys_main.c).
 * The text buffer is static BSS on purpose: on a crash path the heap
 * may be the problem, so the report must not depend on allocating it.
 * Latched: the Com_Error -> Sys_Error sequence fires both hooks for a
 * single crash and must produce exactly one SD slot. Hardware
 * exceptions (SH-4 traps owned by the KOS kernel) are out of scope:
 * drivers may be mid-transfer and no safe write is possible there. */
void
Frz_CrashReport(const char *kind, const char *text)
{
	static char report[1536];
	static int crash_report_done;
	char mapname[MAX_QPATH];
	float vieworg[3];
	float viewang[3];
	fs_sd_result_t res;
	size_t len;
	int ok;
	int qrc;
	int qerr = 0;

	if (crash_report_done)
		return;
	crash_report_done = 1;

	qrc = Com_LogLastFlush(&qerr);
	Metrics_ViewContext(mapname, sizeof(mapname), vieworg, viewang);
	Com_sprintf(report, sizeof(report),
		"CRASH %s\n%s\n"
		"qconsole_flush=%s errno=%d %s\n"
		"stack used=%zu cap=%zu peak=%zu KiB\n"
		"zone used=%zu cap=%zu KiB hunk used=%zu cap=%zu KiB "
		"global used=%zu cap=%zu KiB\n"
		"map=%s view=(%.0f %.0f %.0f) ang=(%.0f %.0f %.0f)\n",
		kind ? kind : "?",
		text ? text : "(no message)",
		qrc == 0 ? "OK" : "FAILED", qerr, FS_SD_ErrName(qerr),
		MEM_GameStackHighWater() / 1024,
		MEM_GameStackCapacity() / 1024,
		MEM_GameStackPeak() / 1024,
		Mem_GetManagedUsed() / 1024,
		Mem_GetManagedCapacity() / 1024,
		Mem_GetIslandUsed(TAG_MAP) / 1024,
		Mem_GetIslandCapacity(TAG_MAP) / 1024,
		Mem_GetIslandUsed(TAG_GLOBALS) / 1024,
		Mem_GetIslandCapacity(TAG_GLOBALS) / 1024,
		mapname, vieworg[0], vieworg[1], vieworg[2],
		viewang[0], viewang[1], viewang[2]);
	len = strlen(report);

	Com_Printf("%s", report);
	ok = FS_SD_SaveSlotText("CRASH", report, len, &res);
	if (!ok)
		Frz_PrintSDResult("crash report", ok, &res);
}
/* Load-boundary checkpoint (SV_Map hooks in sv_init.c): writes a STATUS
 * text file to SD as each map load starts/ends. If a load dies by HW
 * trap or driver abort — paths no error hook can survive — the last
 * STATUS file brackets the crash (load_start without its load_end)
 * and carries the island/stack state at load entry. SD-only
 * (/sd/quake2/STATUS*), debug diagnostics. */
static void
Frz_StatusReportImpl(const char *phase, const char *level)
{
	static char status[1024];
	char mapname[MAX_QPATH];
	float vieworg[3];
	float viewang[3];
	size_t len;
	fs_sd_result_t res;
	int ok;

	Metrics_ViewContext(mapname, sizeof(mapname), vieworg, viewang);
	Com_sprintf(status, sizeof(status),
		"STATUS %s level=%s\n"
		"stack used=%zu cap=%zu peak=%zu KiB\n"
		"zone used=%zu cap=%zu KiB hunk used=%zu cap=%zu KiB "
		"global used=%zu cap=%zu KiB\n"
		"map=%s view=(%.0f %.0f %.0f) ang=(%.0f %.0f %.0f)\n",
		phase ? phase : "?",
		level ? level : "?",
		MEM_GameStackHighWater() / 1024,
		MEM_GameStackCapacity() / 1024,
		MEM_GameStackPeak() / 1024,
		Mem_GetManagedUsed() / 1024,
		Mem_GetManagedCapacity() / 1024,
		Mem_GetIslandUsed(TAG_MAP) / 1024,
		Mem_GetIslandCapacity(TAG_MAP) / 1024,
		Mem_GetIslandUsed(TAG_GLOBALS) / 1024,
		Mem_GetIslandCapacity(TAG_GLOBALS) / 1024,
		mapname, vieworg[0], vieworg[1], vieworg[2],
		viewang[0], viewang[1], viewang[2]);
	len = strlen(status);
	ok = FS_SD_SaveSlotText("STATUS", status, len, &res);
	if (!ok)
		Frz_PrintSDResult("status checkpoint", ok, &res);
}

void
Frz_StatusReport(const char *phase, const char *level)
{
	/* Off by default: synchronous SD writes inside map loads tax
	   every load; enable for diagnostics via cl_status_vmu 1
	   (legacy cvar name; reports now go to SD). Boundary
	   checkpoints only -- no per-entity tracing here. */
	if (!cl_status_vmu || !cl_status_vmu->value)
		return;
	Frz_StatusReportImpl(phase, level);
}
#else
void
Frz_CrashReport(const char *kind, const char *text)
{
	(void)kind;
	(void)text;
}

void
Frz_StatusReport(const char *phase, const char *level)
{
	(void)phase;
	(void)level;
}
#endif
