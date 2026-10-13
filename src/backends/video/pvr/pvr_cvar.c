/*
 * Makroncast - pvr_cvar.c
 *
 * Native PVR renderer CVAR and command registration.
 *
 * All cvars the PVR renderer consumes are renderer-shared and are registered
 * once by R_RegisterShared() (refresh/r_cvar.c) under their r_* names --
 * the same names the GL build reads through the #define aliases in
 * gl/header/local.h. No PVR-specific cvars exist yet; R_RegisterPVR() is the
 * hook where future PVR-only cvars would be added.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

/* Water/liquid diagnostic overrides (bisection without a keyboard):
 *  pvr_water_alpha: -1 = per-surface TRANS33/66 alpha (normal); >=0 forces
 *    that alpha on all warp water (1.0 = fully opaque).
 *  pvr_water_nowarp: 0 = animated turb sine (normal); 1 = static UVs.
 * If forcing alpha 1.0 fixes the pattern -> blend/alpha bug; if the pattern
 * stays broken -> UV/triangulation bug. If static UVs look right -> sine
 * indexing bug; otherwise -> triangulation/divisor bug. */
cvar_t *pvr_water_alpha;
cvar_t *pvr_water_nowarp;

void R_RegisterPVR(void)
{
	/* Register shared cvars + commands first */
	R_RegisterShared();

	pvr_water_alpha = Cvar_Get("pvr_water_alpha", "-1", 0);
	pvr_water_nowarp = Cvar_Get("pvr_water_nowarp", "0", 0);
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */