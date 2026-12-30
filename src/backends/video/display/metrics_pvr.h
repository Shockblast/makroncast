/*
 * Makroncast - metrics_pvr.h
 *
 * Internal PVR diagnostics API (debug-only). Keeps PVR/KOS headers out of
 * client/cl_diag.c.
 */

#ifndef METRICS_PVR_H
#define METRICS_PVR_H

/* Emit FRZ-PVR diagnostic lines through the given sink. Backend does the
 * PVR stat calls; on non-PVR/PC it emits the same placeholder line. */
void Metrics_PVRFrzEmit(void (*emit)(const char *line));

#endif /* METRICS_PVR_H */
