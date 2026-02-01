#include <kos.h>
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
} metric_t;

static metric_t metrics[MAX_METRICS];
static int num_metrics = 0;
static int current_metric_stack[MAX_METRICS];
static int stack_ptr = 0;

static metric_display_t metrics_display[MAX_METRICS];
static int num_metrics_display = 0;

static cvar_t *r_debug;

static uint64_t frame_start_time = 0;

void Metrics_Init(void) {
	Mem_Set(metrics, 0, sizeof(metrics));
	num_metrics = 0;
	stack_ptr = 0;
	num_metrics_display = 0;

	r_debug = Cvar_Get("r_debug", "0", 0);
}

static int FindMetric(const char *name) {
	for (int i = 0; i < num_metrics; i++) {
		if (strncmp(metrics[i].name, name, 31) == 0) {
			return i;
		}
	}
	
	if (num_metrics < MAX_METRICS) {
		strncpy(metrics[num_metrics].name, name, 31);
		metrics[num_metrics].min_time = -1; // Max uint64
		metrics[num_metrics].max_time = 0;
		return num_metrics++;
	}
	
	return -1;
}

void Metrics_StartFrame(void) {
	frame_start_time = timer_us_gettime64();
}

void Metrics_EndFrame(void) {
	static int frame_counter = 0;
	frame_counter++;

	num_metrics_display = 0;
	for (int i = 0; i < num_metrics; i++) {
		if (metrics[i].count > 0) {
			strncpy(metrics_display[num_metrics_display].name, metrics[i].name, 31);
			metrics_display[num_metrics_display].total_time_ms = (double)metrics[i].total_time / 1000.0;
			metrics_display[num_metrics_display].count = metrics[i].count;
			metrics_display[num_metrics_display].min_time_ms = (metrics[i].min_time == (uint64_t)-1) ? 0 : (double)metrics[i].min_time / 1000.0;
			metrics_display[num_metrics_display].max_time_ms = (double)metrics[i].max_time / 1000.0;
			
		//	if (frame_counter % METRICS_FRAME_INTERVAL == 0) {
		//		Com_Printf("METRIC [%s]: Avg %.2fms, Min %.2fms, Max %.2fms (Total Count: %d)\n",
		//			metrics[i].name, 
		//			metrics_display[num_metrics_display].total_time_ms / metrics[i].count,
		//			metrics_display[num_metrics_display].min_time_ms,
		//			metrics_display[num_metrics_display].max_time_ms,
		//			metrics[i].count);
		//	}

			num_metrics_display++;
		}

		// Reset stats for next frame
		metrics[i].total_time = 0;
		metrics[i].count = 0;
		metrics[i].min_time = -1;
		metrics[i].max_time = 0;
	}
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
	int id = FindMetric(name);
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
#endif
