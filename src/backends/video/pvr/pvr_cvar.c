/*
 * Makroncast - pvr_cvar.c
 *
 * Native PVR renderer CVAR and command registration.
 *
 * All cvars the PVR renderer consumes are renderer-shared and are registered
 * once by R_RegisterShared() (refresh/r_cvar.c) under their r_* names --
 * the same names the GL build reads through the #define aliases in
 * gl/header/local.h. PVR-only cvars (no GL equivalent) live here.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

cvar_t *r_pvr_lightmaps;

void R_RegisterPVR(void)
{
	/* Register shared cvars + commands first */
	R_RegisterShared();

	/* 0 = per-vertex lighting (default, cheapest VRAM), 1 = static
	 * lightmap multiply pass (needs atlas VRAM; falls back to vertex
	 * mode automatically when the atlases don't fit). */
	r_pvr_lightmaps = Cvar_Get("r_pvr_lightmaps", "0", CVAR_ARCHIVE);
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */