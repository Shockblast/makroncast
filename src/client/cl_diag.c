/*
 * Makroncast - cl_diag.c
 *
 * Quake adapter + diagnostic reports (debug-only): binds the isolated
 * diag/diag_report core to Com_Printf/Diag context/SD storage, keeps the
 * existing FRZ/crash/status/savelogs commands and text format, and
 * implements the compatibility entry points used by the rest of the engine.
 */

#include "header/client.h"
#include "../common/header/metrics.h"
#include "../backends/diag/diag.h"
#include "../backends/diag/diag_report.h"
#include "../backends/filesystem/header/filesystem.h"

#ifdef PLATFORM_DC
#include <errno.h>
#include <dc/pvr.h>
#include <sys/stat.h>
#endif

extern int r_dlight_marked;

static fs_sd_file_t diag_sd_file;

static void *
DiagSD_OpenSlot(void *user, const char *id, char *path, size_t pathlen,
	int *status, int *err)
{
	fs_sd_file_t *f = (fs_sd_file_t *)user;

	if (!f)
	{
		return NULL;
	}
	if (!FS_SD_OpenSlot(id, f))
	{
		*status = f->status;
		*err = f->err;
		if (path && pathlen)
			Q_strlcpy(path, f->path, pathlen);
		return NULL;
	}
	*status = f->status;
	*err = f->err;
	if (path && pathlen)
		Q_strlcpy(path, f->path, pathlen);
	return f;
}

static void *
DiagSD_OpenFixed(void *user, const char *path, int *status, int *err)
{
	fs_sd_file_t *f = (fs_sd_file_t *)user;

	if (!f)
	{
		return NULL;
	}
	if (!FS_SD_OpenFixed(path, f))
	{
		*status = f->status;
		*err = f->err;
		return NULL;
	}
	*status = f->status;
	*err = f->err;
	return f;
}

static int
DiagSD_Write(void *handle, const char *data, size_t len, int *status, int *err)
{
	fs_sd_file_t *f = (fs_sd_file_t *)handle;

	if (!f)
	{
		return 0;
	}
	if (!FS_SD_Write(f, data, len))
	{
		*status = f->status;
		*err = f->err;
		return 0;
	}
	*status = f->status;
	*err = f->err;
	return 1;
}

static int
DiagSD_Close(void *handle, int *status, int *err)
{
	fs_sd_file_t *f = (fs_sd_file_t *)handle;
	int rc;

	if (!f)
	{
		return 0;
	}
	rc = FS_SD_Close(f);
	*status = f->status;
	*err = f->err;
	return rc == FS_SD_OK ? 1 : 0;
}

static const char *
DiagSD_StatusName(int status)
{
	return FS_SD_StatusName(status);
}

static const char *
DiagSD_ErrName(int err)
{
	return FS_SD_ErrName(err);
}

static void
DiagQuakeEmit(const char *line)
{
	Com_Printf("%s", line);
}

static uint32_t
DiagQuakeNowMs(void)
{
	return (uint32_t)Sys_Milliseconds();
}

static int
DiagQuakeContext(diag_context_t *ctx)
{
	const char *csmap;
	const char *dot;

	if (!ctx)
	{
		return 0;
	}
	Q_strlcpy(ctx->map, "?", sizeof(ctx->map));
	csmap = cl.configstrings[CS_MODELS + 1];
	if (csmap && csmap[0])
	{
		if (!strncmp(csmap, "maps/", 5))
			csmap += 5;
		Q_strlcpy(ctx->map, csmap, sizeof(ctx->map));
		dot = strchr(ctx->map, '.');
		if (dot)
			*(char *)dot = '\0';
	}
	ctx->view[0] = cl.refdef.vieworg[0];
	ctx->view[1] = cl.refdef.vieworg[1];
	ctx->view[2] = cl.refdef.vieworg[2];
	ctx->ang[0] = cl.refdef.viewangles[0];
	ctx->ang[1] = cl.refdef.viewangles[1];
	ctx->ang[2] = cl.refdef.viewangles[2];
	ctx->ent = cl.refdef.num_entities;
	ctx->dl = cl.refdef.num_dlights;
	ctx->part = cl.refdef.num_particles;
	ctx->marked = r_dlight_marked;
	return 1;
}

static const diag_report_type_t diag_report_types[] = {
	{ "MKMETR", "metrics dump", 0 },
	{ "MKFRZ", "freeze report", 0 },
	{ "MKLOAD", "load report", 0 },
	{ "CRASH", "crash report", 0 },
	{ "STATUS", "load status checkpoint", 0 },
	{ "SDLOG", "SD/log diagnostic", 0 },
};

void
CL_DiagInit(void)
{
	static int initialized;
	diag_adapter_t adapter;
	diag_report_storage_t storage;
	size_t i;

	if (initialized)
	{
		return;
	}
	initialized = 1;

	memset(&adapter, 0, sizeof(adapter));
	adapter.emit = DiagQuakeEmit;
	adapter.now_ms = DiagQuakeNowMs;
	adapter.context = DiagQuakeContext;
	Diag_Init(&adapter);

	memset(&storage, 0, sizeof(storage));
	storage.user = &diag_sd_file;
	storage.open_slot = DiagSD_OpenSlot;
	storage.open_fixed = DiagSD_OpenFixed;
	storage.write = DiagSD_Write;
	storage.close = DiagSD_Close;
	storage.status_name = DiagSD_StatusName;
	storage.err_name = DiagSD_ErrName;
	DiagReport_Init(&storage);

	for (i = 0; i < sizeof(diag_report_types) / sizeof(diag_report_types[0]); i++)
	{
		DiagReport_Register(&diag_report_types[i]);
	}
}

/* ========================================================================
 * FREEZE REPORT (SD): grouped metrics_dump + mapname + viewpos.
 * SD-only (debug): streamed via fs_sd to /sd/quake2/MKFRZnn.txt.
 * ======================================================================== */

#define FRZ_SD_NAME "MKFRZ"
#define FRZ_BUFSIZE (16 * 1024)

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
static qboolean frz_truncated;
static qboolean frz_in_save;
static qboolean frz_pending_sd;

static const char frz_trunc_marker[] = "FRZ-TRUNCATED (buffer full)\n";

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
	int reserve;

	if (!frz_buf || frz_truncated)
		return;
	room = FRZ_BUFSIZE - frz_pos - 1;
	n = (int)strlen(line);
	reserve = (int)sizeof(frz_trunc_marker) - 1;
	if ((n <= 0) || (n + reserve > room))
	{
		frz_truncated = true;
		return;
	}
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

/* Map + view context for reports. Strong impl used by metrics.c; the
 * actual values come from the shared diag context adapter. */
void
Metrics_ViewContext(char *map, size_t mapsize, vec3_t org, vec3_t ang)
{
	diag_context_t ctx;

	Diag_GetContext(&ctx);
	if (map && mapsize)
		Q_strlcpy(map, ctx.map, mapsize);
	if (org) {
		org[0] = ctx.view[0];
		org[1] = ctx.view[1];
		org[2] = ctx.view[2];
	}
	if (ang) {
		ang[0] = ctx.ang[0];
		ang[1] = ctx.ang[1];
		ang[2] = ctx.ang[2];
	}
}

static void
Frz_Build(void)
{
	char line[256];
	char vbuf[48];
	diag_context_t ctx;
	int count;
	int i;
	int g;
	int shown;

	frz_pos = 0;
	frz_truncated = false;

	/* Sink mode (metrics_dump) streams line by line and never touches
	   frz_buf; only the capture paths need the zone buffer. */
	if (!frz_sink)
	{
		if (!Frz_EnsureBuf())
			return;
		frz_buf[0] = '\0';
	}

	Diag_GetContext(&ctx);

	Com_sprintf(line, sizeof(line),
		"FRZ-BEGIN map=%s view=(%.0f %.0f %.0f) ang=(%.0f %.0f %.0f) "
		"ent=%d dl=%d part=%d marked=%d\n",
		ctx.map,
		ctx.view[0], ctx.view[1], ctx.view[2],
		ctx.ang[0], ctx.ang[1], ctx.ang[2],
		ctx.ent, ctx.dl, ctx.part, ctx.marked);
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
	for (g = 0; g < METRIC_CAT_COUNT; g++) {
		shown = 0;
		for (i = 0; i < count; i++) {
			const metric_display_t *m;
			m = Metrics_GetDisplay(i);
			if (!m || !m->name[0])
				continue;
			/* metrics_dump is often invoked from the menu/console:
			 * the last frame may not have run the 3D renderer, so
			 * render timers keep updated=false but retain the last
			 * sample in has_value/frame_value. Show that last sample
			 * instead of dropping every timer from the dump. */
			if (!m->updated &&
			    !(Metrics_Enabled() && m->has_value))
				continue;
			if ((int)m->category != g)
				continue;
			if (!shown) {
				Com_sprintf(line, sizeof(line), "FRZ-GROUP %s\n",
					Metrics_CategoryName((metric_category_t)g));
				Frz_Emit(line);
				shown = 1;
			}
			Metrics_FormatValue(m->frame_value, m->unit, vbuf, sizeof(vbuf));
			if (m->kind == METRIC_KIND_GAUGE)
				Com_sprintf(line, sizeof(line), "FRZ %s %s\n",
					m->name, vbuf);
			else if (m->kind == METRIC_KIND_TIMER)
				Com_sprintf(line, sizeof(line), "FRZ %s %s (%u) max=%.3f\n",
					m->name, vbuf,
					(unsigned)m->frame_count, m->max_value);
			else
				Com_sprintf(line, sizeof(line), "FRZ %s %s (%u)\n",
					m->name, vbuf, (unsigned)m->frame_count);
			Frz_Emit(line);
		}
	}
	/* Lifetime totals (persistent counters/timers only): the grouped pass
	 * above shows last-frame values; session totals live here. */
	Frz_Emit("FRZ-GROUP lifetime\n");
	shown = 0;
	for (i = 0; i < count; i++) {
		const metric_display_t *m;
		m = Metrics_GetDisplay(i);
		if (!m || !m->name[0] || m->kind == METRIC_KIND_GAUGE ||
		    !m->persistent)
			continue;
		if (m->total_count == 0)
			continue;
		shown = 1;
		Metrics_FormatValue(m->total_value, m->unit, vbuf, sizeof(vbuf));
		Com_sprintf(line, sizeof(line), "FRZ-LIFE %s %s (%u)\n",
			m->name, vbuf, (unsigned)m->total_count);
		Frz_Emit(line);
	}
	if (!shown)
		Frz_Emit("FRZ-LIFE (none)\n");

	Com_sprintf(line, sizeof(line), "FRZ-END map=%s\n", ctx.map);
	Frz_Emit(line);

	/* Explicit truncation marker: a full 16 KiB capture buffer must never
	   silently drop the tail of the report. */
	if (frz_truncated && frz_buf)
	{
		int mlen = (int)sizeof(frz_trunc_marker) - 1;
		int room = FRZ_BUFSIZE - frz_pos - 1;
		if (room >= mlen)
		{
			memcpy(frz_buf + frz_pos, frz_trunc_marker, (size_t)mlen);
			frz_pos += mlen;
			frz_buf[frz_pos] = '\0';
		}
	}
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
	diag_report_file_t f;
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
		if (!DiagReport_OpenFixed(tried[i], &f))
		{
			diag_err = f.err;
			Com_Printf("sdlog: open %s FAILED (%s errno=%d %s)\n",
				tried[i], FS_SD_StatusName(f.status),
				diag_err, FS_SD_ErrName(diag_err));
			continue;
		}
		if (!DiagReport_WriteRaw(&f, report, (size_t)len))
		{
			diag_err = f.err;
			close_rc = DiagReport_Close(&f);
			Com_Printf("sdlog: write header %s FAILED (%s errno=%d %s)\n",
				tried[i], FS_SD_StatusName(f.status),
				diag_err, FS_SD_ErrName(diag_err));
			continue;
		}
		if (ring1_len > 0)
		{
			if (!DiagReport_WriteRaw(&f, "---- console ring ----\n", 23) ||
			    !DiagReport_WriteRaw(&f, ring1, ring1_len) ||
			    (ring2_len > 0 && !DiagReport_WriteRaw(&f, ring2, ring2_len)))
			{
				diag_err = f.err;
				close_rc = DiagReport_Close(&f);
				Com_Printf("sdlog: write ring %s FAILED (%s errno=%d %s)\n",
					tried[i], FS_SD_StatusName(f.status),
					diag_err, FS_SD_ErrName(diag_err));
				continue;
			}
		}
		close_rc = DiagReport_Close(&f);
		if (!close_rc)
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
Frz_Report_f(void)
{
	Frz_Build();
	if (frz_buf)
		Diag_Emit(frz_buf);
	else
		Diag_Emit("(frz: report unavailable, heap OOM)\n");
	Frz_FreeBuf();
}

static diag_report_file_t frz_save_file;

static void
Frz_EmitConsoleAndFile(const char *line)
{
	Diag_Emit(line);
	DiagReport_Write(&frz_save_file, line);
}

static void
Frz_SaveSD_f(void)
{
	if (frz_in_save)
		return;
	frz_in_save = true;
	DiagReport_OpenSlot(FRZ_SD_NAME, &frz_save_file);
	frz_sink = Frz_EmitConsoleAndFile;
	Frz_Build();
	frz_sink = NULL;
	DiagReport_Close(&frz_save_file);
	DiagReport_PrintResult("frzreport_save", &frz_save_file);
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
	Diag_Emit("FRZ: stall detected, snapshot...\n");
	Frz_Build();
	if (frz_buf)
	{
		Diag_Emit(frz_buf);
		frz_pending_sd = true;
	}
	else
	{
		Diag_Emit("(frz: snapshot lost, heap OOM)\n");
	}
}

void
FrzReport_Flush(void)
{
	diag_report_file_t f;

	if (!frz_pending_sd || frz_in_save)
		return;
	if (!frz_buf)
	{
		frz_pending_sd = false;
		return;
	}
	frz_in_save = true;
	DiagReport_OpenSlot(FRZ_SD_NAME, &f);
	DiagReport_WriteRaw(&f, frz_buf, strlen(frz_buf));
	DiagReport_Close(&f);
	if (!f.ok)
		DiagReport_PrintResult("frzreport_save", &f);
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
	diag_context_t ctx;
	diag_report_file_t f;
	size_t len;
	int qrc;
	int qerr = 0;

	if (crash_report_done)
		return;
	crash_report_done = 1;

	qrc = Com_LogLastFlush(&qerr);
	Diag_GetContext(&ctx);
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
		ctx.map, ctx.view[0], ctx.view[1], ctx.view[2],
		ctx.ang[0], ctx.ang[1], ctx.ang[2]);
	len = strlen(report);

	Diag_Emit(report);
	DiagReport_OpenSlot("CRASH", &f);
	DiagReport_WriteRaw(&f, report, len);
	DiagReport_Close(&f);
	if (!f.ok)
		DiagReport_PrintResult("crash report", &f);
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
	diag_context_t ctx;
	diag_report_file_t f;
	size_t len;

	Diag_GetContext(&ctx);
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
		ctx.map, ctx.view[0], ctx.view[1], ctx.view[2],
		ctx.ang[0], ctx.ang[1], ctx.ang[2]);
	len = strlen(status);
	DiagReport_OpenSlot("STATUS", &f);
	DiagReport_WriteRaw(&f, status, len);
	DiagReport_Close(&f);
	if (!f.ok)
	{
		/* No SD: keep the checkpoint text visible in console/qconsole/serial. */
		Diag_Emit(status);
		DiagReport_PrintResult("status checkpoint", &f);
	}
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
