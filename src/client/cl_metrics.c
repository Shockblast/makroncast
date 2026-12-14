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
#include "../common/header/vmusave.h"

#ifdef PLATFORM_DC
#include <dc/maple.h>
#include <dc/vmufs.h>
#include <dc/pvr.h>
#include <dc/sd.h>
#include <fat/fs_fat.h>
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
 * FREEZE REPORT (VMU): grouped metrics_dump + mapname + viewpos.
 * VMU-only by design: the overlay is untouched (x1.5 shows only a few
 * rows). Reuses the MKLOAD pattern (metrics_load.c): same minimal
 * icon-less VMS package (128 B header + payload, CRC, VMUFS_OVERWRITE),
 * own MKFRZnn file (first free 00..99) so the load report is not overwritten.
 * ======================================================================== */

#define FRZ_VMU_NAME "MKFRZ"
#define FRZ_VMU_BUFSIZE (16 * 1024)
#define FRZ_PACKED_MAX (128 + FRZ_VMU_BUFSIZE)

extern int r_dlight_marked;
#if defined(PLATFORM_DC) && defined(RENDERER_PVR)
__attribute__((weak)) size_t PVR_VramTrackedBytes(void);
__attribute__((weak)) int PVR_VramAllocCount(void);
__attribute__((weak)) int PVR_VramAllocPeak(void);
__attribute__((weak)) int PVR_AliasGlowPeak(void);
#endif

/* Zone buffers, allocated lazily (see Frz_EnsureBuf): the freeze paths
   are rare diagnostic commands, so 32 KiB should not sit in BSS forever.
   frz_buf is freed by every synchronous consumer and by the phase-2
   flush; the packed VMU image is alloc/freed inside Frz_VMUWrite. */
static char *frz_buf;
static int frz_pos;
static qboolean frz_in_save;
static qboolean frz_pending_vmu;
/* Static VMU packing buffer for the crash/status paths: writing those
   reports must not depend on a 16 KiB zone alloc succeeding while the
   heap is the thing that just failed (power2 peaked 2543/2560 KB). */
static uint8_t frz_crash_packed[FRZ_PACKED_MAX];

static void (*frz_sink)(const char *);

static qboolean
Frz_EnsureBuf(void)
{
	if (!frz_buf)
		frz_buf = Z_TagMalloc(FRZ_VMU_BUFSIZE, TAG_CLIENT);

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
	room = FRZ_VMU_BUFSIZE - frz_pos - 1;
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
/* Dump-to-SD: same text payload as the VMU saves, written to /sd/quake2 as
 * <NAME>NN.txt (first free slot). Mount is attempted once; absent
 * card/driver just skips silently (VMU remains the fallback for
 * crash reports). Payload I/O goes through the HAL IO_* layer
 * (fs_dc/fs_pc); only mount adoption and fs_fat_sync durability
 * flushing stay libkosfat-specific here. Note: SD-adapter SPI
 * shares the serial port on some setups -- dumps are rare, short
 * writes, unlike continuous serial logging. Diagnostics are
 * boundary-level only (crash/stall dumps, load checkpoints):
 * per-entity/per-field traces were removed after the train
 * investigation -- future traces go through these dump functions,
 * not scattered call sites. */
static qboolean
Metrics_EnsureSDMounted(void)
{
	static qboolean sd_tried;
	static qboolean sd_ok;

	if (!sd_tried)
	{
		/* Static for the same lifetime reason as Sys_DCMountSD:
		 * libkosfat keeps the bd pointer in the mounted fs. */
		static kos_blockdev_t bd;
		struct stat sd_stat;
		/* Dreamcast SD adapters live on the SCI (expansion bay)
		 * interface; sd_init()'s SCIF default is the modem port.
		 * Try SCI first, SCIF as fallback for serial-port cards. */
		static const sd_init_params_t sd_params[2] = {
			{ SD_IF_SCI, true },
			{ SD_IF_SCIF, true },
		};
		char work[MAX_OSPATH];
		qboolean live_sd;
		int attempt;
		uint8_t ptype;

		sd_tried = true;

		/* Never bring up a second FAT driver over the card the game
		 * itself is running from. DreamShell/mounting quirks aside, two
		 * libkosfat mounts (or a mount racing the loader's view) can
		 * corrupt the directory: the field report was a game folder
		 * that vanished after writing a report and powering off. If
		 * /sd is already mounted we just adopt it (normal I/O); if it
		 * is not and the game lives there, fall back to VMU-only. */
		Sys_GetWorkDir(work, sizeof(work));
		live_sd = (strncmp(work, "/sd", 3) == 0);

		/* Sys_DCMountSD may already have mounted /sd at boot. A
		 * second fs_fat_mount("/sd") always fails in the VFS
		 * handler add (and its shutdown path frees the fresh
		 * blockdev), so just adopt the existing mount. */
		if (stat("/sd", &sd_stat) == 0 && S_ISDIR(sd_stat.st_mode))
		{
			sd_ok = true;
			Com_Printf("metrics: SD already mounted%s\n",
				live_sd ? " (live game card, adopt only)" : "");
		}
		if (!sd_ok && live_sd)
			Com_Printf("metrics: game lives on /sd, not remounting the live card (VMU only)\n");

		for (attempt = 0; attempt < 2 && !sd_ok && !live_sd; attempt++)
		{
			/* Partition-0 blockdev: see Sys_DCMountSD. The
			 * whole-device variant (start_block=0) makes
			 * libkosfat parse the MBR as the FAT boot sector
			 * on partitioned cards, failing every mount. */
			if (sd_init_ex(&sd_params[attempt]) != 0)
				continue;
			if (sd_blockdev_for_partition(0, &bd, &ptype) != 0 &&
			    sd_blockdev_for_device(&bd) != 0)
				continue;
			if (fs_fat_init() == 0 &&
			    fs_fat_mount("/sd", &bd, FS_FAT_MOUNT_READWRITE) == 0)
			{
				sd_ok = true;
				Com_Printf("metrics: SD mounted (%s)\n",
					attempt ? "SCIF" : "SCI");
			}
		}
		if (!sd_ok)
			Com_Printf("metrics: SD unavailable, VMU only\n");
	}
	return sd_ok;
}

qboolean
Metrics_WriteTextToSD(const char *name, const char *text, size_t len)
{
	char path[64];
	FILE *f;
	int slot;

	if (!Metrics_EnsureSDMounted() || !text || !len)
		return false;

	/* Game folder on SD (created on first dump; exists when booting
	   loose files from /sd/quake2, see Sys_GetWorkDir). */
	mkdir("/sd/quake2", 0777);

	for (slot = 0; slot <= 99; slot++)
	{
		Com_sprintf(path, sizeof(path), "/sd/quake2/%s%02d.txt", name, slot);
		f = IO_FOpen(path, "rb");
		if (!f)
			break;
		IO_FClose(f);
	}
	if (slot > 99)
		return false;

	f = IO_FOpen(path, "wb");
	if (!f)
		return false;
	IO_FWrite(text, 1, len, f);
	IO_FClose(f);
	fs_fat_sync("/sd");
	Com_Printf("SD: wrote %s (%u KB)\n", path, (unsigned)(len / 1024));
	return true;
}

#else
qboolean
Metrics_WriteTextToSD(const char *name, const char *text, size_t len)
{
	(void)name; (void)text; (void)len;
	return false;
}
#endif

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

#ifdef PLATFORM_DC
/* The packed VMU image is a zone buffer alloc/freed per write: this is
 * a rare diagnostic path, so it must not hold 16 KiB of BSS forever.
 * OOM fails the export with a message (console text still shown),
 * never fatal. vmufs_readdir can fail too (internal malloc) but that
 * is not fatal: the write goes ahead anyway (fallback to the fixed
 * base name). On a readable directory, the first free MKFRZ00..99
 * slot is used so repeated saves don't overwrite. */
static qboolean
Frz_VMUWrite(const char *text, size_t len, uint8_t *packed_static, const char *force_name)
{
	maple_device_t *dev;
	cvar_t *port;
	int p;
	int u;
	char name[16];
	uint8_t *packed;
	size_t need;
	size_t padded;
	uint16_t crc;
	int wr;
	vmu_dir_t *dirs;
	int ndirs;
	int i;
	int slot;
	int taken;
	int existing;
	char fn[VMU_FILENAME_SIZE + 1];
	qboolean ok;

	if (!text || len == 0)
		return false;
	if (len > FRZ_VMU_BUFSIZE - 1)
		len = FRZ_VMU_BUFSIZE - 1;
	port = Cvar_Get("vmu_port", "a1", CVAR_ARCHIVE);
	if (!port || strlen(port->string) < 2) {
		Com_Printf("frzreport_save: no VMU port configured.\n");
		return false;
	}
	p = (port->string[0] | 32) - 'a';
	u = port->string[1] - '0';
	if (p < 0 || p > 3 || u < 0 || u > 5) {
		Com_Printf("frzreport_save: bad vmu_port '%s'.\n", port->string);
		return false;
	}
	dev = maple_enum_dev(p, u);
	if (!dev) {
		Com_Printf("frzreport_save: no memory card.\n");
		return false;
	}
	Q_strlcpy(name, FRZ_VMU_NAME, sizeof(name));
	need = 128 + len;
	if (packed_static)
		packed = packed_static;
	else
	{
		packed = Z_TagMalloc(FRZ_PACKED_MAX, TAG_CLIENT);
		if (!packed) {
			Com_Printf("frzreport_save: OOM packing report.\n");
			return false;
		}
	}
	Mem_Zero(packed, need);
	memset(packed, ' ', 5);
	memcpy(packed, "Q2 FRZ ", 7);
	memset(packed + 16, ' ', 32);
	memcpy(packed + 16, "Quake2 freeze report", 20);
	memset(packed + 48, 0, 16);
	memcpy(packed + 48, "MAKRONCAST_Q2", 13);
	packed[64] = 0;
	packed[65] = 0;
	packed[66] = 1;
	packed[67] = 0;
	packed[68] = 0;
	packed[69] = 0;
	packed[72] = (uint8_t)(len & 0xFF);
	packed[73] = (uint8_t)((len >> 8) & 0xFF);
	packed[74] = (uint8_t)((len >> 16) & 0xFF);
	packed[75] = (uint8_t)((len >> 24) & 0xFF);
	memcpy(packed + 128, text, len);
	crc = mkvl_crc16(packed, need);
	packed[70] = (uint8_t)(crc & 0xFF);
	packed[71] = (uint8_t)((crc >> 8) & 0xFF);
	padded = (need + 511) / 512;
	existing = 0;
	if (force_name)
		Q_strlcpy(name, force_name, sizeof(name));
	else if (vmufs_readdir(dev, &dirs, &ndirs) >= 0) {
		for (slot = 0; slot <= 99; slot++) {
			Com_sprintf(name, sizeof(name), "%s%02d",
				FRZ_VMU_NAME, slot);
			taken = 0;
			for (i = 0; i < ndirs; i++) {
				if (dirs[i].filetype == 0x00)
					continue;
				memcpy(fn, dirs[i].filename, VMU_FILENAME_SIZE);
				fn[VMU_FILENAME_SIZE] = '\0';
				if (!strcmp(fn, name)) {
					taken = 1;
					break;
				}
			}
			if (!taken)
				break;
		}
		free(dirs);
		if (slot > 99) {
			Com_Printf("frzreport_save: no free slot "
				"(MKFRZ00..99 used).\n");
			goto fail;
		}
	}
	if (vmufs_free_blocks(dev) + existing < (int)padded) {
		Com_Printf("frzreport_save: need %d blocks, not enough free.\n",
			(int)padded);
		goto fail;
	}
	wr = vmufs_write(dev, name, packed, need, VMUFS_OVERWRITE);
	if (wr < 0) {
		Com_Printf("frzreport_save: write failed.\n");
		goto fail;
	}
	Com_Printf("VMU: wrote %s (%d blocks). Copy to SD with DreamShell.\n",
		name, (int)padded);
	ok = true;
	goto done;

fail:
	ok = false;
done:
	if (!packed_static)
		Z_Free(packed);
	return ok;
}
#endif

static void
Frz_SaveVMU_f(void)
{
	if (frz_in_save)
		return;
	frz_in_save = true;
	Frz_Build();
	if (!frz_buf)
	{
		Com_Printf("(frz: report unavailable, heap OOM)\n");
		frz_in_save = false;
		frz_pending_vmu = false;
		return;
	}
	Com_Printf("%s", frz_buf);
	/* SD only: the duplicate VMU export cost a synchronous Maple
	 * write on a render-path flush (visible stutter). */
	Metrics_WriteTextToSD("MKFRZ", frz_buf, strlen(frz_buf));
	frz_in_save = false;
	frz_pending_vmu = false;
	Frz_FreeBuf();
}

void
FrzReport_Init(void)
{
	Cmd_AddCommand("frzreport", Frz_Report_f);
	Cmd_AddCommand("frzreport_save", Frz_SaveVMU_f);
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
		frz_pending_vmu = true;
	}
	else
	{
		Com_Printf("(frz: snapshot lost, heap OOM)\n");
	}
}

void
FrzReport_Flush(void)
{
	if (!frz_pending_vmu || frz_in_save)
		return;
	if (!frz_buf)
	{
		frz_pending_vmu = false;
		return;
	}
	frz_in_save = true;
	/* SD only (see Frz_SaveVMU_f): no synchronous VMU write here. */
	Metrics_WriteTextToSD("MKFRZ", frz_buf, strlen(frz_buf));
	frz_in_save = false;
	frz_pending_vmu = false;
	Frz_FreeBuf();
}

#ifdef PLATFORM_DC
/* Ramcast debug-log capture (canary builds): ring of recent log lines;
 * on the PANIC line, flushes them to the VMU via Frz_CrashReport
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

/* One-shot VMU/SD crash report for fatal engine errors (hooked from
 * Com_Error ERR_FATAL in clientserver.c and Sys_Error in sys_main.c).
 * The text buffer is static BSS on purpose: on a crash path the heap
 * may be the problem, so the report must not depend on allocating it
 * (the VMU packing buffer is the static frz_crash_packed).
 * Latched: the Com_Error -> Sys_Error sequence fires both hooks for a
 * single crash and must produce exactly one VMU slot. Hardware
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
	size_t len;

	if (crash_report_done)
		return;
	crash_report_done = 1;

	Metrics_ViewContext(mapname, sizeof(mapname), vieworg, viewang);
	Com_sprintf(report, sizeof(report),
		"CRASH %s\n%s\n"
		"stack used=%zu cap=%zu peak=%zu KiB\n"
		"zone used=%zu cap=%zu KiB hunk used=%zu cap=%zu KiB "
		"global used=%zu cap=%zu KiB\n"
		"map=%s view=(%.0f %.0f %.0f) ang=(%.0f %.0f %.0f)\n",
		kind ? kind : "?",
		text ? text : "(no message)",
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
	Metrics_WriteTextToSD("CRASH", report, len);
	if (!Frz_VMUWrite(report, len, frz_crash_packed, NULL))
		Com_Printf("crash report: VMU export failed; serial text above.\n");
}
/* Load-boundary checkpoint (SV_Map hooks in sv_init.c): writes a STATUS
 * text file to SD as each map load starts/ends. If a load dies by HW
 * trap or driver abort — paths no error hook can survive — the last
 * STATUS file brackets the crash (load_start without its load_end)
 * and carries the island/stack state at load entry. SD-only since
 * the SD mount works at boot: synchronous VMU (Maple) writes here
 * taxed every load and could stutter gameplay; SD dumps under
 * /sd/quake2/STATUS* are the diagnostic channel now. */
static void
Frz_StatusReportImpl(const char *phase, const char *level)
{
	static char status[1024];
	char mapname[MAX_QPATH];
	float vieworg[3];
	float viewang[3];
	size_t len;
	qboolean ok;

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
	ok = Metrics_WriteTextToSD("STATUS", status, len);
	if (!ok)
		Com_Printf("status checkpoint: SD write failed (phase %s).\n",
			phase ? phase : "?");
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
