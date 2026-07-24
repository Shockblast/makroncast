/*
 * Makroncast - r_cvar.c
 * 
 * Shared CVAR and command registration for all renderers.
 * Called once by whichever renderer initializes first.
 */

#include "r_shared.h"

/* =========== Shared cvar pointer definitions =========== */

cvar_t *r_lefthand;
cvar_t *r_gunfov;
cvar_t *r_farsee;
cvar_t *r_fullbright;
cvar_t *r_drawentities;
cvar_t *r_drawworld;
cvar_t *r_novis;
cvar_t *r_lerpmodels;
cvar_t *r_speeds;
cvar_t *r_lightlevel;
cvar_t *r_modulate;
cvar_t *r_mode;
cvar_t *r_lightmap;
cvar_t *r_cull;
cvar_t *r_fixsurfsky;
cvar_t *r_retexturing;
cvar_t *r_validation;
cvar_t *r_scale8bittextures;
cvar_t *r_vsync;
cvar_t *r_customwidth;
cvar_t *r_customheight;
cvar_t *r_palettedtexture;
cvar_t *vid_fullscreen;
cvar_t *vid_gamma;
cvar_t *vid_smooth;
cvar_t *r_lockpvs;
cvar_t *r_lightmap_downsample;
cvar_t *r_lightmap_format;
cvar_t *r_shadows;   /* 0=none, 1=blob, 2=planar projection */
cvar_t *r_laser_2d;  /* 0=3D tube, 1=2D billboard */
cvar_t *flushmap;

void
R_RegisterShared(void)
{
	r_lefthand = ri.Cvar_Get("hand", "0", CVAR_USERINFO | CVAR_ARCHIVE);
	r_gunfov = ri.Cvar_Get("r_gunfov", "90", CVAR_ARCHIVE);
	r_farsee = ri.Cvar_Get("r_farsee", "0", CVAR_LATCH | CVAR_ARCHIVE);
	r_fullbright = ri.Cvar_Get("r_fullbright", "0", 0);
	r_drawentities = ri.Cvar_Get("r_drawentities", "1", 0);
	r_drawworld = ri.Cvar_Get("r_drawworld", "1", 0);
	r_novis = ri.Cvar_Get("r_novis", "0", 0);
	r_lerpmodels = ri.Cvar_Get("r_lerpmodels", "1", 0);
	r_speeds = ri.Cvar_Get("r_speeds", "0", 0);
	r_lightlevel = ri.Cvar_Get("r_lightlevel", "0", 0);
	r_modulate = ri.Cvar_Get("r_modulate", "1", CVAR_ARCHIVE);
	r_mode = ri.Cvar_Get("r_mode", "1", CVAR_ARCHIVE);
	r_lightmap = ri.Cvar_Get("r_lightmap", "0", 0);
	r_cull = ri.Cvar_Get("r_cull", "1", 0);
	r_fixsurfsky = ri.Cvar_Get("r_fixsurfsky", "0", CVAR_ARCHIVE);
	r_retexturing = ri.Cvar_Get("r_retexturing", "1", CVAR_ARCHIVE);
	r_validation = ri.Cvar_Get("r_validation", "0", CVAR_ARCHIVE);
	r_scale8bittextures = ri.Cvar_Get("r_scale8bittextures", "0", CVAR_ARCHIVE);
	r_vsync = ri.Cvar_Get("r_vsync", "1", CVAR_ARCHIVE);
	r_customwidth = ri.Cvar_Get("r_customwidth", "640", CVAR_ARCHIVE);
	r_customheight = ri.Cvar_Get("r_customheight", "480", CVAR_ARCHIVE);
	//r_palettedtexture = ri.Cvar_Get("r_palettedtextures", "1", CVAR_ARCHIVE);
	vid_fullscreen = ri.Cvar_Get("vid_fullscreen", "0", CVAR_ARCHIVE);
	vid_gamma = ri.Cvar_Get("vid_gamma", "1.0", CVAR_ARCHIVE);
	vid_smooth = ri.Cvar_Get("vid_smooth", "0", CVAR_ARCHIVE);
	r_lockpvs = ri.Cvar_Get("r_lockpvs", "0", 0);
	r_lightmap_downsample = ri.Cvar_Get("r_lightmap_downsample", "0", CVAR_ARCHIVE);
	r_lightmap_format = ri.Cvar_Get("r_lightmap_format", "0", CVAR_ARCHIVE);
	r_shadows = ri.Cvar_Get("r_shadows", "0", CVAR_ARCHIVE);
	r_laser_2d = ri.Cvar_Get("r_laser_2d", "0", CVAR_ARCHIVE);
	flushmap = ri.Cvar_Get("flushmap", "0", 0);

	ri.Cmd_AddCommand("imagelist", R_ImageList_f);
	ri.Cmd_AddCommand("screenshot", R_ScreenShot);
	ri.Cmd_AddCommand("modellist", Mod_Modellist_f);
}
