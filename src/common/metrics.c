/*
 * Makroncast - metrics.c
 * 
 * [Native Makroncast Module]
 * 
 * Performance tracking and metric logging for Dreamcast.
 * Provides real-time instrumentation for frame profiling and resource usage.
 */

#ifndef PLATFORM_PC
#include <kos.h>
#endif

#include "header/common.h"
#include "header/metrics.h"

#define MAX_METRICS 32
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
} metric_t;

static metric_t metrics[MAX_METRICS];
static int num_metrics = 0;
static int current_metric_stack[MAX_METRICS];
static int stack_ptr = 0;

static metric_display_t metrics_display[MAX_METRICS];
static int num_metrics_display = 0;

cvar_t *cl_stats_metrics = NULL;
cvar_t *cl_stats_mem = NULL;
cvar_t *cl_metrics_threshold = NULL;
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

void Metrics_Init(void) {
	Mem_Set(metrics, 0, sizeof(metrics));
	num_metrics = 0;
	stack_ptr = 0;
	num_metrics_display = 0;

	cl_stats_metrics = Cvar_Get("cl_stats_metrics", "1", 0);
	cl_stats_mem = Cvar_Get("cl_stats_mem", "0", 0);
	cl_metrics_threshold = Cvar_Get("cl_metrics_threshold", "0", 0);
	Cmd_AddCommand("metrics_reset", Metrics_Reset_f);
}

qboolean Metrics_Enabled(void) {
	return (cl_stats_metrics && cl_stats_metrics->value != 0);
}

static int FindMetric(const char *name, qboolean persistent, qboolean is_timer) {
	for (int i = 0; i < num_metrics; i++) {
		if (strncmp(metrics[i].name, name, 31) == 0) {
			return i;
		}
	}
	
	if (num_metrics < MAX_METRICS) {
		strncpy(metrics[num_metrics].name, name, 31);
		metrics[num_metrics].min_time = -1; // Max uint64
		metrics[num_metrics].max_time = 0;
		metrics[num_metrics].persistent = persistent;
		metrics[num_metrics].is_timer = is_timer;
		Com_Printf("Metrics: Registered '%s' (id=%d)\n", name, num_metrics);
		return num_metrics++;
	}
	
	return -1;
}

void Metrics_StartFrame(void) {
	frame_start_time = timer_us_gettime64();
}

void Metrics_EndFrame(void) {
	for (int i = 0; i < num_metrics; i++) {
		// Include if it ran this frame OR it's persistent and has data
		qboolean has_data = (metrics[i].count > 0);
		if (metrics[i].persistent && metrics[i].total_time > 0) has_data = true;

		// Apply threshold (only for timers)
		if (has_data && metrics[i].is_timer && cl_metrics_threshold && cl_metrics_threshold->value > 0) {
			if (metrics[i].total_time < (uint64_t)cl_metrics_threshold->value) has_data = false;
		}

		if (has_data) {
			// Find if this metric is already in the display list
			int display_idx = -1;
			for (int j = 0; j < num_metrics_display; j++) {
				if (strncmp(metrics_display[j].name, metrics[i].name, 31) == 0) {
					display_idx = j;
					break;
				}
			}

			// If not found, add a new slot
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
			}
		}

		if (!metrics[i].persistent) {
			// Reset stats for next frame
			metrics[i].total_time = 0;
			metrics[i].count = 0;
			metrics[i].min_time = -1;
			metrics[i].max_time = 0;
		}
	}
	stack_ptr = 0; // Emergency stack reset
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

#ifdef ENABLE_METRICS
void _Metrics_Begin(const char *name) {
	int id = FindMetric(name, false, true);
	if (id == -1) return;
	
	// Push to stack
	if (stack_ptr < MAX_METRICS) {
		current_metric_stack[stack_ptr++] = id;
		metrics[id].start_time = timer_us_gettime64();
		metrics[id].active_depth++;
	}
}

void _Metrics_End(void) {
	if (stack_ptr > 0) {
		int id = current_metric_stack[--stack_ptr];
		uint64_t end_time = timer_us_gettime64();
		uint64_t elapsed = end_time - metrics[id].start_time;
		
		metrics[id].total_time += elapsed;
		metrics[id].count++;
		
		if (elapsed < metrics[id].min_time) metrics[id].min_time = elapsed;
		if (elapsed > metrics[id].max_time) metrics[id].max_time = elapsed;
		
		metrics[id].active_depth--;
	}
}

void Metrics_AccumulateTime(const char *name, uint64_t us) {
	int id = FindMetric(name, true, true);
	if (id == -1) return;
	
	metrics[id].total_time += us;
	metrics[id].count++;
}

void Metrics_AccumulateCount(const char *name, uint64_t count) {
	int id = FindMetric(name, true, false);
	if (id == -1) return;
	
	metrics[id].total_time += count;
	metrics[id].count++;
}
#endif
