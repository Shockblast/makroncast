/*
 * Makroncast - pvr_lightmap.c
 *
 * Lightmap registration stubs for the native PVR renderer.
 *
 * The native PVR build does not use lightmap textures: the world is lit
 * per-vertex, reading surf->samples directly (set by the loader). These
 * no-ops satisfy the LM_* callbacks invoked from the shared loaders
 * (r_mcbsp.c / r_bsp.c) and r_model.c. The GL implementations live in
 * gl/gl_lightmap.c; the shared geometry builder LM_BuildPolygonFromSurface
 * lives in refresh/r_lightmap.c.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

void
LM_BeginBuildingLightmaps(model_t *m) { (void)m; }

void
LM_CreateSurfaceLightmap(msurface_t *surf) { (void)surf; }

void
LM_EndBuildingLightmaps(void) {}

void
R_RebuildWorldLightmaps(model_t *mod) { (void)mod; }

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */