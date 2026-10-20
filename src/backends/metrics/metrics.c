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

#define MAX_METRICS 64
#define METRICS_FRAME_INTERVAL 60

typedef struct {
	char name[32];
	uint64_t start_time;
	uint64_t total_time;
	uint64_t min_time;
	uint64_t max_time;
	uint32_t count;
	int active_depth;
	qboolean persistent;
	qboolean is_timer;
	qboolean is_gauge;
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
	}
	num_metrics_display = 0;
	Com_Printf("Metrics reset.\n");
}

/* One-shot serial dump of last frame's timers (overlay unreadable over
 * screenshots for 40+ rows; the user can't type in the emulator, so this
 * runs from the dev menu). Counter gauges ("PVR_2D.." / "PVR_Vtx.."
 * prefixes) print as integers; other gauges live in the mem overlay. */
void Metrics_Dump_f(void) {
	int i, shown = 0;

	Com_Printf("metrics last frame timers (ms):\n");
	for (i = 0; i < num_metrics_display; i++) {
		const metric_display_t *m = &metrics_display[i];
		if (m->is_gauge)
			continue;
		Com_Printf("  %-16s %7.3f (%u)\n", m->name, m->total_time_ms,
			   (unsigned)m->count);
		shown++;
	}
	if (!shown)
		Com_Printf("  (none -- enable cl_metrics_profiling)\n");

	Com_Printf("metrics counters:\n");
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
		Com_Printf("  %-16s %.0f\n", m->name, m->total_time_ms);
		shown++;
	}
	if (!shown)
		Com_Printf("  (none)\n");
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
			if (metrics[i].total_time < (uint64_t)cl_metrics_threshold->value) has_data = false;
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
				if (metrics[i].is_timer) {
					metrics_display[display_idx].total_time_ms = (double)metrics[i].total_time / 1000.0;
					metrics_display[display_idx].min_time_ms = (metrics[i].min_time == (uint64_t)-1) ? 0 : (double)metrics[i].min_time / 1000.0;
					metrics_display[display_idx].max_time_ms = (double)metrics[i].max_time / 1000.0;
				} else {
					metrics_display[display_idx].total_time_ms = (double)metrics[i].total_time;
					metrics_display[display_idx].min_time_ms = 0;
					metrics_display[display_idx].max_time_ms = 0;
				}
				metrics_display[display_idx].count = metrics[i].count;
				metrics_display[display_idx].is_gauge = metrics[i].is_gauge;
			}
		}

		if (!metrics[i].is_gauge) {
			if (!metrics[i].persistent) {
				metrics[i].total_time = 0;
				metrics[i].count = 0;
				metrics[i].min_time = -1;
				metrics[i].max_time = 0;
			}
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
	int id = FindMetric(name, false, true, false);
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
		uint64_t end_time = Sys_Microseconds();
		uint64_t elapsed = end_time - metrics[id].start_time;

		metrics[id].total_time += elapsed;
		metrics[id].count++;

		if (elapsed < metrics[id].min_time) metrics[id].min_time = elapsed;
		if (elapsed > metrics[id].max_time) metrics[id].max_time = elapsed;

		metrics[id].active_depth--;
	}
}

void Metrics_AccumulateTime(const char *name, uint64_t us) {
	int id = FindMetric(name, true, true, false);
	if (id == -1) return;

	metrics[id].total_time += us;
	metrics[id].count++;
}

void Metrics_AccumulateCount(const char *name, uint64_t count) {
	int id = FindMetric(name, true, false, false);
	if (id == -1) return;

	metrics[id].total_time += count;
	metrics[id].count++;
}
