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

cvar_t *pvr_lightmaps;
cvar_t *r_dither;

void R_RegisterPVR(void)
{
	/* Register shared cvars + commands first */
	R_RegisterShared();

	/* 1 = static lightmap multiply pass (needs atlas VRAM; falls back to
	 * vertex mode automatically when the atlases don't fit),
	 * 0 = per-vertex lighting (cheapest VRAM). */
	pvr_lightmaps = Cvar_Get("pvr_lightmaps", "1", CVAR_ARCHIVE);

	/* 0 = no menu backdrop (transparent, diagnostic), 1 = classic
	 * DST_COLOR/ZERO multiply stipple, 2 = alpha-blended stipple
	 * (same look, no exotic blend factors). Default 2: the multiply
	 * version drops the whole TR list on some TA implementations. */
	r_dither = Cvar_Get("r_dither", "2", CVAR_ARCHIVE);
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */