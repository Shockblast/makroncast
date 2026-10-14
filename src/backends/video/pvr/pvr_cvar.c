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

void R_RegisterPVR(void)
{
	/* Register shared cvars + commands first */
	R_RegisterShared();
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */