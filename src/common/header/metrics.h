#ifndef METRICS_H
#define METRICS_H

#include "shared.h"

// Toggle this to enable/disable metrics globally
// Toggle this to enable/disable metrics globally
// #define ENABLE_METRICS 1

#ifdef ENABLE_METRICS
    void _Metrics_Begin(const char *name);
    void _Metrics_End(void);
    
    void Metrics_Init(void);
    void Metrics_StartFrame(void);
    void Metrics_EndFrame(void);

    #define Metrics_Begin(name) _Metrics_Begin(name)
    #define Metrics_End()       _Metrics_End()
#else
    #define Metrics_Begin(name) ((void)0)
    #define Metrics_End()       ((void)0)
    #define Metrics_Init()      ((void)0)
    #define Metrics_StartFrame() ((void)0)
    #define Metrics_EndFrame()   ((void)0)
#endif

// UI Exposure API (Always available, returns empty/safe values if disabled)
typedef struct {
    char name[32];
    double total_time_ms;
    uint32_t count;
    double min_time_ms;
    double max_time_ms;
} metric_display_t;

int Metrics_GetCount(void);
const metric_display_t* Metrics_GetDisplay(int index);

#endif
