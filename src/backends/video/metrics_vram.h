/*
 * Makroncast - metrics_vram.h
 *
 * [Native Makroncast Module]
 *
 * Internal API of the distributed VRAM tracking bridge.
 * Co-located with the video bridge (not in backends/metrics/).
 *
 * Implements manual byte accounting for textures and lightmaps,
 * replicating the Dreamcast PVR2 behavior (8 MB).
 *
 * Compiled only in MODE=debug. In release, Metrics_SetGauge() and the
 * external hooks are no-ops, so the .o can be linked at zero cost.
 *
 * NOTE on types: the header does NOT include "client/refresh/r_shared.h" to
 * avoid coupling. The image_t struct is forward-declared here; the full
 * definition lives in the .c (the only callsite that uses it).
 */

#ifndef METRICS_VRAM_H
#define METRICS_VRAM_H

#include <stddef.h>   /* size_t */

/* Forward-declaration: image_t lives in client/refresh/r_shared.h. */
struct image_s;
typedef struct image_s image_t;

/* === Cvars and registration (called from cvars_stub.c) === */
void Bridge_VRAM_CvarsInit(void);

/* === Renderer hooks (called from gl1_image.c, gl1_lightmap.c) === */
void Bridge_VRAM_Account(const image_t *img);
void Bridge_VRAM_Disaccount(const image_t *img);
void Bridge_VRAM_AccountLightmap(size_t bytes);
void Bridge_VRAM_ResetLightmaps(void);

/* === Audit (hook in r_model.c::RE_EndRegistration + console vram_recompute) === */
void Bridge_VRAM_Recompute(void);

/* === Getter for current VRAM usage (used by RAM bridge tags) === */
size_t Bridge_VRAM_GetUsed(void);

/* NOTE: there is no Bridge_VRAM_PublishMetrics. Publishing is event-driven
 * (see §4.5): each Account/Disaccount/etc. pushes the 4 gauges via the
 * private PushAllGauges() helper in the .c. There is no per-frame dispatcher. */

#endif /* METRICS_VRAM_H */
