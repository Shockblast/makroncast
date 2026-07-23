/*
 * Makroncast - sw_cvar.c
 * 
 * Software renderer-specific CVAR registration.
 * Shared cvars are registered in r_cvar.c via R_RegisterShared().
 */

#include "header/local.h"

/* SW-specific cvar pointers */

cvar_t *r_colorlight;
cvar_t *sw_aliasstats;
cvar_t *sw_clearcolor;
cvar_t *sw_drawflat;
cvar_t *sw_draworder;
cvar_t *sw_stipplealpha;
cvar_t *sw_surfcacheoverride;
cvar_t *sw_waterwarp;
cvar_t *sw_overbrightbits;
cvar_t *sw_lighting_quality;
cvar_t *sw_custom_particles;
cvar_t *sw_texture_filtering;
cvar_t *sw_gunzposition;
cvar_t *sw_mipcap;
cvar_t *sw_mipscale;
cvar_t *sw_scale;
cvar_t *r_dspeeds;

void
R_RegisterSW(void)
{
	/* Register shared cvars + commands first */
	R_RegisterShared();

	sw_aliasstats =			ri.Cvar_Get("sw_polymodelstats", "0", 0);
	sw_clearcolor =			ri.Cvar_Get("sw_clearcolor", "2", 0);
	sw_drawflat =			ri.Cvar_Get("sw_drawflat", "0", 0);
	sw_draworder =			ri.Cvar_Get("sw_draworder", "0", 0);
	sw_mipcap =				ri.Cvar_Get("sw_mipcap", "0", 0);
	sw_mipscale =			ri.Cvar_Get("sw_mipscale", "1", 0);
	sw_stipplealpha =		ri.Cvar_Get("sw_stipplealpha", "0", CVAR_ARCHIVE);
	sw_surfcacheoverride =	ri.Cvar_Get("sw_surfcacheoverride", "0", 0);
	sw_waterwarp =			ri.Cvar_Get("sw_waterwarp", "1", 0);
	sw_overbrightbits =		ri.Cvar_Get("sw_overbrightbits", "1", CVAR_ARCHIVE);
	sw_lighting_quality =	ri.Cvar_Get("sw_lighting_quality", "1", CVAR_ARCHIVE);
	/* sw_lighting_quality: 0 = Dreamcast/fast (monochrome, single colormap lookup)
	 *                      1 = PC/Yamagi (full color, authentic R/G/B per-channel) */
	sw_custom_particles =	ri.Cvar_Get("sw_custom_particles", "0", CVAR_ARCHIVE);
	sw_texture_filtering =	ri.Cvar_Get("sw_texture_filtering", "0", CVAR_ARCHIVE);
	sw_gunzposition =		ri.Cvar_Get("sw_gunzposition", "8", CVAR_ARCHIVE);
	sw_scale =				ri.Cvar_Get("sw_scale", "0", CVAR_ARCHIVE); /* 0 = auto */
	r_colorlight =			ri.Cvar_Get("sw_colorlight", "0", CVAR_ARCHIVE);
	r_dspeeds =				ri.Cvar_Get("r_dspeeds", "0", 0);

	r_mode->modified = true; /* force us to do mode specific stuff later */
	vid_gamma->modified = true; /* force us to rebuild the gamma table later */
	sw_overbrightbits->modified = true; /* force us to rebuild palette later */
}
