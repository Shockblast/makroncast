/*
 * Makroncast - metrics.c
 *
 * [Native Makroncast Module]
 *
 * Performance tracking and metric logging for Dreamcast.
 * Provides real-time instrumentation for frame profiling and resource usage.
 *
 * Moved from src/common/ to src/backends/metrics/ as part of the
 * conditional-compilation refactor. See PLAN_REFACTOR_METRICS.md.
 *
 * NOTE: this file is debug-only. It is only compiled in MODE=debug
 * (see BRIDGE_METRICS_OBJS_ in objs_common.mk). The #ifdef ENABLE_METRICS
 * that wrapped the instrumentation functions has been removed.
 *
 */

#include "../../common/header/common.h"

#ifdef PLATFORM_DC
#include <kos.h>
#endif

#include "metrics_common.h"

/* Registry capacity. The PVR-DC build registers ~125 unique names
 * (timers + accumulators + by-id counters + gauges); at 96 the tail
 * (MCMD_*, alias sub-timers) silently never registers -- see base1
 * metrics_dump sparseness. 160 leaves headroom; debug-only BSS. */
#define MAX_METRICS 160
#define METRICS_FRAME_INTERVAL 60

typedef struct {
	char name[32];
	uint64_t start_time;
	uint64_t total_time;
	uint64_t min_time;
	uint64_t max_time;
	/* Session peak (single worst sample). Unlike min/max above it is
	 * NOT cleared per frame: it survives in the display struct as
	 * max_time_ms so one dump reveals spikes without catching the
	 * exact frame (e.g. occasional S_Music I/O stalls). Cleared only
	 * by metrics_reset. */
	uint64_t peak_time;
	uint32_t count;
	int active_depth;
	qboolean persistent;
	qboolean is_timer;
	qboolean is_gauge;
	/* Current-frame accumulation for persistent Accumulate* entries.
	 * Snapshot into the display struct at EndFrame, then cleared;
	 * lifetime totals above are preserved. */
	uint64_t frame_total;
	uint32_t frame_count;
} metric_t;

static metric_t metrics[MAX_METRICS];
static int num_metrics = 0;
static int current_metric_stack[MAX_METRICS];
static int stack_ptr = 0;

static metric_display_t metrics_display[MAX_METRICS];
static int num_metrics_display = 0;

static uint64_t frame_start_time = 0;

void Metrics_Reset_f(void) {
	for (int i = 0; i < num_metrics; i++) {
		metrics[i].total_time = 0;
		metrics[i].count = 0;
		metrics[i].min_time = -1;
		metrics[i].max_time = 0;
		metrics[i].peak_time = 0;
		metrics[i].frame_total = 0;
		metrics[i].frame_count = 0;
	}
	num_metrics_display = 0;
	Com_Printf("Metrics reset.\n");
}

/* One-shot serial dump (overlay unreadable over screenshots for 40+
 * rows; the user can't type in the emulator, so this runs from the
 * dev menu). Three sections:
 *   1. last-frame timers (Begin/End, ms),
 *   2. last-frame counters (Accumulate* activity this frame, raw),
 *   3. lifetime counters (Accumulate* totals since reset, raw).
 * Counter gauges ("PVR_2D.." / "PVR_Vtx.." prefixes) print as integers;
 * other gauges live in the mem overlay.
 * Timer lines carry max=<session peak ms>: spikes are visible without
 * catching the exact frame (cleared only by metrics_reset, so reset on
 * each A/B state or the peak mixes both).
 * See IA/PLAN-metricas-timers-vs-acumulados.md.
 *
 * SD export (debug) streams the exact same text via Metrics_DumpEmit:
 * metrics_dump (console) vs metrics_dump_save (file MKMETR in SD). */
static fs_sd_file_t metrics_sd_file;

static void
Metrics_EmitConsole(const char *line)
{
	Com_Printf("%s", line);
}

static void
Metrics_EmitSD(const char *line)
{
	if (metrics_sd_file.fp && metrics_sd_file.status == FS_SD_OK)
		FS_SD_Write(&metrics_sd_file, line, strlen(line));
}

/* Unified grouped dump emitter (strong impl in cl_metrics.c, always
 * linked there; absent on dedicated builds -> flat fallback below). */
__attribute__((weak)) void Metrics_DumpUnifiedEmit(void (*emit)(const char *));

/* Map + view context. The strong impl lives in cl_metrics.c (it owns
 * cl.refdef); this weak "?" fallback keeps dedicated builds linking. */
__attribute__((weak)) void
Metrics_ViewContext(char *map, size_t mapsize, vec3_t org, vec3_t ang)
{
	if (map && mapsize)
		Q_strlcpy(map, "?", mapsize);
	if (org) {
		org[0] = 0;
		org[1] = 0;
		org[2] = 0;
	}
	if (ang) {
		ang[0] = 0;
		ang[1] = 0;
		ang[2] = 0;
	}
}

static void
Metrics_DumpEmit(void (*emit)(const char *))
{
	char line[128];
	char mapname[MAX_QPATH];
	vec3_t vieworg;
	vec3_t viewang;
	int i;
	int shown;

	/* Unified grouped snapshot (same content as the freeze report:
	 * context header, PVR line, subsystem groups, lifetime totals). */
	if (Metrics_DumpUnifiedEmit)
	{
		Metrics_DumpUnifiedEmit(emit);
		return;
	}

	Metrics_ViewContext(mapname, sizeof(mapname), vieworg, viewang);
	Com_sprintf(line, sizeof(line),
		"METRICS-BEGIN map=%s view=(%.0f %.0f %.0f) ang=(%.0f %.0f %.0f)\n",
		mapname,
		vieworg[0], vieworg[1], vieworg[2],
		viewang[0], viewang[1], viewang[2]);
	emit(line);

	Com_sprintf(line, sizeof(line), "metrics last frame timers (ms):\n");
	emit(line);
	shown = 0;
	for (i = 0; i < num_metrics_display; i++) {
		const metric_display_t *m = &metrics_display[i];
		if (m->is_gauge || !m->is_timer)
			continue;
		Com_sprintf(line, sizeof(line), "  %-16s %7.3f (%u) max=%7.3f\n",
			m->name, m->frame_value, (unsigned)m->frame_count,
			m->max_time_ms);
		emit(line);
		shown++;
	}
	if (!shown) {
		Com_sprintf(line, sizeof(line),
			"  (none -- enable cl_metrics_profiling)\n");
		emit(line);
	}

	Com_sprintf(line, sizeof(line), "metrics last frame counters:\n");
	emit(line);
	shown = 0;
	for (i = 0; i < num_metrics_display; i++) {
		const metric_display_t *m = &metrics_display[i];
		if (m->is_gauge || m->is_timer)
			continue;
		Com_sprintf(line, sizeof(line), "  %-16s %7.0f (%u)\n", m->name,
			m->frame_value, (unsigned)m->frame_count);
		emit(line);
		shown++;
	}
	if (!shown) {
		Com_sprintf(line, sizeof(line), "  (none)\n");
		emit(line);
	}

	Com_sprintf(line, sizeof(line), "metrics lifetime counters:\n");
	emit(line);
	shown = 0;
	for (i = 0; i < num_metrics_display; i++) {
		const metric_display_t *m = &metrics_display[i];
		if (m->is_gauge || !m->is_persistent)
			continue;
		if (m->total_count == 0)
			continue;
		if (m->is_timer)
			Com_sprintf(line, sizeof(line), "  %-16s %7.3f (%u)\n",
				m->name, m->total_value, (unsigned)m->total_count);
		else
			Com_sprintf(line, sizeof(line), "  %-16s %7.0f (%u)\n",
				m->name, m->total_value, (unsigned)m->total_count);
		emit(line);
		shown++;
	}
	if (!shown) {
		Com_sprintf(line, sizeof(line), "  (none)\n");
		emit(line);
	}

	Com_sprintf(line, sizeof(line), "metrics counters:\n");
	emit(line);
	shown = 0;
	for (i = 0; i < num_metrics_display; i++) {
		const metric_display_t *m = &metrics_display[i];
		if (!m->is_gauge)
			continue;
		/* gauges store raw values (counts, bytes); the mem overlay
		 * formats them as MB/KB, here they print as integers */
		if (strncmp(m->name, "PVR_2D", 6) != 0 &&
		    strncmp(m->name, "PVR_Vtx", 7) != 0)
			continue;
		Com_sprintf(line, sizeof(line), "  %-16s %.0f\n", m->name,
			m->total_time_ms);
		emit(line);
		shown++;
	}
	if (!shown) {
		Com_sprintf(line, sizeof(line), "  (none)\n");
		emit(line);
	}

	Com_sprintf(line, sizeof(line), "METRICS-END map=%s\n", mapname);
	emit(line);
}

void Metrics_Dump_f(void) {
	Metrics_DumpEmit(Metrics_EmitConsole);
}

static void
Metrics_PrintSDResult(const char *who, const fs_sd_file_t *f)
{
	if (f->status == FS_SD_OK)
	{
		Com_Printf("SD: wrote %s (%u KB)\n", f->path,
			(unsigned)(f->written / 1024));
	}
	else
	{
		if (f->err)
		{
			Com_Printf("%s: SD %s%s%s (errno=%d %s)\n", who,
				FS_SD_StatusName(f->status),
				f->path[0] ? " for " : "",
				f->path, f->err, FS_SD_ErrName(f->err));
		}
		else
		{
			Com_Printf("%s: SD %s%s%s\n", who,
				FS_SD_StatusName(f->status),
				f->path[0] ? " for " : "", f->path);
		}
	}
}

void Metrics_Dump_Save_f(void) {
	/* Console mirror first: serial + qconsole screenshot fallback. */
	Metrics_Dump_f();

	if (!FS_SD_OpenSlot("MKMETR", &metrics_sd_file))
	{
		Metrics_PrintSDResult("metrics_dump_save", &metrics_sd_file);
		return;
	}
	Metrics_DumpEmit(Metrics_EmitSD);
	FS_SD_Close(&metrics_sd_file);
	Metrics_PrintSDResult("metrics_dump_save", &metrics_sd_file);
}

void Metrics_Init(void) {
	Mem_Zero(metrics, sizeof(metrics));
	num_metrics = 0;
	stack_ptr = 0;
	num_metrics_display = 0;
	Metrics_CvarsInit();   /* defined in cvars_stub.c */
}

static int FindMetric(const char *name, qboolean persistent, qboolean is_timer, qboolean is_gauge) {
	for (int i = 0; i < num_metrics; i++) {
		if (strncmp(metrics[i].name, name, 31) == 0) {
			return i;
		}
	}

	if (num_metrics < MAX_METRICS) {
		strncpy(metrics[num_metrics].name, name, 31);
		metrics[num_metrics].min_time = -1;
		metrics[num_metrics].max_time = 0;
		metrics[num_metrics].persistent = persistent;
		metrics[num_metrics].is_timer = is_timer;
		metrics[num_metrics].is_gauge = is_gauge;
		
		//Com_Printf("Metrics: Registered '%s' (id=%d)\n", name, num_metrics);
		
		return num_metrics++;
	}

	return -1;
}

void Metrics_StartFrame(void) {
	frame_start_time = Sys_Microseconds();
}

void Metrics_EndFrame(void) {
	for (int i = 0; i < num_metrics; i++) {
		qboolean has_data = (metrics[i].count > 0);
		if (metrics[i].persistent && metrics[i].total_time > 0) has_data = true;

		if (has_data && metrics[i].is_timer && cl_metrics_threshold && cl_metrics_threshold->value > 0) {
			uint64_t effective = metrics[i].persistent ? metrics[i].frame_total : metrics[i].total_time;
			if (effective < (uint64_t)cl_metrics_threshold->value) has_data = false;
		}

		if (has_data) {
			int display_idx = -1;
			for (int j = 0; j < num_metrics_display; j++) {
				if (strncmp(metrics_display[j].name, metrics[i].name, 31) == 0) {
					display_idx = j;
					break;
				}
			}

			if (display_idx == -1 && num_metrics_display < MAX_METRICS) {
				display_idx = num_metrics_display++;
				strncpy(metrics_display[display_idx].name, metrics[i].name, 31);
			}

			if (display_idx != -1) {
				metric_display_t *d = &metrics_display[display_idx];
				if (metrics[i].is_timer) {
					metrics_display[display_idx].total_time_ms = (double)metrics[i].total_time / 1000.0;
					metrics_display[display_idx].min_time_ms = (metrics[i].min_time == (uint64_t)-1) ? 0 : (double)metrics[i].min_time / 1000.0;
					/* Session peak (not per-frame max): reveals spikes
					 * without catching the exact frame. */
					metrics_display[display_idx].max_time_ms = (double)metrics[i].peak_time / 1000.0;
				} else {
					metrics_display[display_idx].total_time_ms = (double)metrics[i].total_time;
					metrics_display[display_idx].min_time_ms = 0;
					metrics_display[display_idx].max_time_ms = 0;
				}
				metrics_display[display_idx].count = metrics[i].count;
				metrics_display[display_idx].is_gauge = metrics[i].is_gauge;
				/* Dual reading: kind flag + last-frame snapshot +
				 * lifetime totals (meaningful for persistent
				 * Accumulate* entries; for per-frame timers the
				 * frame values mirror total_time_ms/count). */
				d->is_timer = metrics[i].is_timer;
				d->is_persistent = metrics[i].persistent;
				if (metrics[i].persistent) {
					if (metrics[i].is_timer) {
						d->frame_value = (double)metrics[i].frame_total / 1000.0;
						d->total_value = (double)metrics[i].total_time / 1000.0;
					} else {
						d->frame_value = (double)metrics[i].frame_total;
						d->total_value = (double)metrics[i].total_time;
					}
					d->frame_count = metrics[i].frame_count;
					d->total_count = metrics[i].count;
				} else {
					d->frame_value = d->total_time_ms;
					d->frame_count = d->count;
					d->total_value = d->total_time_ms;
					d->total_count = d->count;
				}
			}
		}

		if (!metrics[i].is_gauge) {
			if (!metrics[i].persistent) {
				metrics[i].total_time = 0;
				metrics[i].count = 0;
				metrics[i].min_time = -1;
				metrics[i].max_time = 0;
			}
			/* Per-frame accumulation always clears; lifetime
			 * totals above survive for persistent entries. */
			metrics[i].frame_total = 0;
			metrics[i].frame_count = 0;
		}
	}
	stack_ptr = 0;
	Metrics_DispatchAll();   /* publish gauges from distributed bridges */
}

int Metrics_GetCount(void) {
	return num_metrics_display;
}

const metric_display_t* Metrics_GetDisplay(int index) {
	if (index >= 0 && index < num_metrics_display) {
		return &metrics_display[index];
	}
	return NULL;
}

void Metrics_SetGauge(const char *name, double value) {
	int id = FindMetric(name, true, false, true);   /* persistent, not timer, is_gauge */
	if (id == -1) return;
	metrics[id].total_time = (uint64_t)value;
	metrics[id].count = 1;
}

/* Instrumentation functions (no #ifdef -- the .o is debug-only) */
void _Metrics_Begin(const char *name) {
	int id;

	/* Recording gate: with profiling off, skip the registry scan and
	 * the clock read entirely (the fs_api precedent). A -1 sentinel
	 * keeps End paired if the cvar flips mid-frame. Gauges stay
	 * ungated: SetGauge feeds cl_metrics_mem, not this cvar. */
	if (!Metrics_Enabled()) {
		if (stack_ptr < MAX_METRICS)
			current_metric_stack[stack_ptr++] = -1;
		return;
	}

	id = FindMetric(name, false, true, false);
	if (id == -1) return;

	if (stack_ptr < MAX_METRICS) {
		current_metric_stack[stack_ptr++] = id;
		metrics[id].start_time = Sys_Microseconds();
		metrics[id].active_depth++;
	}
}

void _Metrics_End(void) {
	if (stack_ptr > 0) {
		int id = current_metric_stack[--stack_ptr];
		uint64_t end_time;
		uint64_t elapsed;

		if (id < 0)
			return;   /* sentinel from a disabled _Metrics_Begin */

		end_time = Sys_Microseconds();
		elapsed = end_time - metrics[id].start_time;

		metrics[id].total_time += elapsed;
		metrics[id].count++;

		if (elapsed < metrics[id].min_time) metrics[id].min_time = elapsed;
		if (elapsed > metrics[id].max_time) metrics[id].max_time = elapsed;
		if (elapsed > metrics[id].peak_time) metrics[id].peak_time = elapsed;

		metrics[id].active_depth--;
	}
}

void Metrics_AccumulateTime(const char *name, uint64_t us) {
	int id;

	if (!Metrics_Enabled())
		return;

	id = FindMetric(name, true, true, false);
	if (id == -1) return;

	metrics[id].total_time += us;
	metrics[id].count++;
	metrics[id].frame_total += us;
	metrics[id].frame_count++;
}

void Metrics_AccumulateCount(const char *name, uint64_t count) {
	int id;

	if (!Metrics_Enabled())
		return;

	id = FindMetric(name, true, false, false);
	if (id == -1) return;

	metrics[id].total_time += count;
	metrics[id].count++;
	metrics[id].frame_total += count;
	metrics[id].frame_count++;
}

/* Hot-callsite fast path: id resolved once (same registry slot as
 * AccumulateCount), then per-event update with no name scan. */
int Metrics_CounterId(const char *name) {
	return FindMetric(name, true, false, false);
}

void Metrics_CountById(int id, uint64_t count) {
	if (!Metrics_Enabled() || id < 0 || id >= num_metrics)
		return;

	metrics[id].total_time += count;
	metrics[id].count++;
	metrics[id].frame_total += count;
	metrics[id].frame_count++;
}
