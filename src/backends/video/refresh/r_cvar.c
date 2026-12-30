/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * Refresher setup and main part of the frame generation
 *
 * =======================================================================
 */

/*
 * Makroncast - r_cvar.c
 * 
 * Shared CVAR and command registration for all renderers.
 * Called once by whichever renderer initializes first.
 */

#include "r_shared.h"

#ifdef FLARE_EDITOR
#include "r_flare.h"
#endif

/* =========== Shared cvar pointer definitions =========== */

cvar_t *r_cull;
cvar_t *r_customheight;
cvar_t *r_customwidth;
cvar_t *r_drawentities;
cvar_t *r_drawworld;
cvar_t *r_farsee;
cvar_t *r_fixsurfsky;
cvar_t *r_flare_dist;
cvar_t *r_flare_intens;
cvar_t *r_flare_variant;
cvar_t *r_flare;
cvar_t *r_fullbright;
cvar_t *r_fulldark;
cvar_t *r_gunfov;
cvar_t *r_laser_2d;  /* 0=3D tube, 1=2D billboard */
cvar_t *r_lefthand;
cvar_t *r_lens_dist;
cvar_t *r_lens_intens;
cvar_t *r_lens_variant;
cvar_t *r_lens;
cvar_t *r_lerpmodels;
cvar_t *r_lightlevel;
cvar_t *r_lightmap_format;
cvar_t *r_lightmap;
cvar_t *r_lockpvs;
cvar_t *r_max_blob_shadows; /* max blob shadows drawn per frame (priority-selected) */
cvar_t *r_mode;
cvar_t *r_modulate;
cvar_t *r_novis;
cvar_t *r_palettedtexture;
cvar_t *r_retexturing;
cvar_t *r_scale8bittextures;
cvar_t *r_shadow_dist; /* max blob shadow distance from view (0 = unlimited) */
cvar_t *r_shadow_alpha; /* blob shadow opacity at ground, fades to 0.5 with height */
cvar_t *r_shadows;   /* 0=none, 1=planar projection (Q2), 2=blob */
cvar_t *r_speeds;
cvar_t *r_texturemode;
cvar_t *r_validation;
cvar_t *r_vsync;
cvar_t *vid_fullscreen;
cvar_t *vid_gamma;
cvar_t *vid_smooth;
cvar_t *flushmap;

/* Renderer-shared cvars (GL + PVR), historically gl_* in the GL build; the
 * r_* names are the ones registered (gl/header/local.h keeps #define aliases
 * so the GL code reads the same pointers). */
cvar_t *r_norefresh;
cvar_t *r_overbrightbits;
cvar_t *r_particle_min_size;
cvar_t *r_particle_max_size;
cvar_t *r_particle_size;
cvar_t *r_particle_att_a;
cvar_t *r_particle_att_b;
cvar_t *r_particle_att_c;
cvar_t *r_particle_square;
cvar_t *r_particle_method;
cvar_t *r_particle_quads;
cvar_t *r_particle_centered;
cvar_t *r_particle_look;
cvar_t *r_intensity;
cvar_t *r_dynamic;
cvar_t *r_dlights_atlasmax;
cvar_t *r_dlights_surfsmax;
cvar_t *r_dlight_cutoff;
cvar_t *r_dlight_fastcull;
cvar_t *r_dlight_q3_blend;
cvar_t *r_dlight_gain;
cvar_t *r_lightmap_saturation;
cvar_t *r_lightstyle_epsilon;
cvar_t *r_polyblend;
cvar_t *r_flashblend;
cvar_t *r_glow;
cvar_t *r_glow_dist;
cvar_t *r_glow_maxents;
cvar_t *r_alias_maxdist;
cvar_t *r_item_lightpulse;
cvar_t *r_weaponlight;
cvar_t *r_minlight;
cvar_t *r_clear;
cvar_t *r_lerp_list;
cvar_t *r_2D_unfiltered;
cvar_t *r_videos_unfiltered;
cvar_t *r_ui_atlas;
cvar_t *r_subdivide_size; /* warp tessellation step (default 64, Q2 vanilla) */
cvar_t *r_fanrotate; /* 1=rotate non-fan-valid rings to a valid origin (default) */
cvar_t *r_fanstrip; /* 1=rewrite alias glcmd fans as strips at load (default) */
#ifdef WITH_MCMD2
cvar_t *r_mcmd2; /* 1=prefer MCMD containers over MD2 (default); 0=force MD2 */
#endif
cvar_t *r_model_pool; /* 1=persistent low-hunk model pools */

void
R_RegisterShared(void)
{
	r_lefthand = Cvar_Get("hand", "0", CVAR_USERINFO | CVAR_ARCHIVE);
	r_gunfov = Cvar_Get("r_gunfov", "90", CVAR_ARCHIVE);
	r_farsee = Cvar_Get("r_farsee", "0", CVAR_LATCH | CVAR_ARCHIVE);
	r_fullbright = Cvar_Get("r_fullbright", "0", 0);
	r_fulldark = Cvar_Get("r_fulldark", "0", 0);
	r_drawentities = Cvar_Get("r_drawentities", "1", 0);
	r_drawworld = Cvar_Get("r_drawworld", "1", 0);
	r_novis = Cvar_Get("r_novis", "0", 0);
	r_lerpmodels = Cvar_Get("r_lerpmodels", "1", 0);
	r_speeds = Cvar_Get("r_speeds", "0", 0);
	r_lightlevel = Cvar_Get("r_lightlevel", "0", 0);
	r_modulate = Cvar_Get("r_modulate", "1", CVAR_ARCHIVE);
	r_mode = Cvar_Get("r_mode", "1", CVAR_ARCHIVE);
	r_lightmap = Cvar_Get("r_lightmap", "0", 0);
	r_cull = Cvar_Get("r_cull", "1", 0);
	r_fixsurfsky = Cvar_Get("r_fixsurfsky", "0", CVAR_ARCHIVE);
	r_retexturing = Cvar_Get("r_retexturing", "1", CVAR_ARCHIVE);
	r_validation = Cvar_Get("r_validation", "0", CVAR_ARCHIVE);
	r_scale8bittextures = Cvar_Get("r_scale8bittextures", "0", CVAR_ARCHIVE);
	r_vsync = Cvar_Get("r_vsync", "1", CVAR_ARCHIVE);
	r_customwidth = Cvar_Get("r_customwidth", "640", CVAR_ARCHIVE);
	r_customheight = Cvar_Get("r_customheight", "480", CVAR_ARCHIVE);
	r_palettedtexture = Cvar_Get("r_palettedtextures", "-1", CVAR_ARCHIVE);
	r_texturemode = Cvar_Get("r_texturemode", "GL_LINEAR_MIPMAP_LINEAR", CVAR_ARCHIVE);
	vid_fullscreen = Cvar_Get("vid_fullscreen", "0", CVAR_ARCHIVE);
	vid_gamma = Cvar_Get("vid_gamma", "1.0", CVAR_ARCHIVE);
	vid_smooth = Cvar_Get("vid_smooth", "0", CVAR_ARCHIVE);
	r_lockpvs = Cvar_Get("r_lockpvs", "0", 0);
	r_lightmap_format = Cvar_Get("r_lightmap_format", "0", CVAR_ARCHIVE);
	r_shadows = Cvar_Get("r_shadows", "2", CVAR_ARCHIVE);
	r_shadow_alpha = Cvar_Get("r_shadow_alpha", "0.75", CVAR_ARCHIVE);
	r_max_blob_shadows = Cvar_Get("r_max_blob_shadows", "32", CVAR_ARCHIVE);
	r_shadow_dist = Cvar_Get("r_shadow_dist", "768", CVAR_ARCHIVE);
	r_laser_2d = Cvar_Get("r_laser_2d", "1", CVAR_ARCHIVE);
	r_flare = Cvar_Get("r_flare", "1", CVAR_ARCHIVE);
	r_flare_intens = Cvar_Get("r_flare_intens", "1", CVAR_ARCHIVE);
	r_flare_dist = Cvar_Get("r_flare_dist", "1024", CVAR_ARCHIVE);
	/* -1 = auto (per-flare flags in map .flare), 0..9 = variant N (f_flareN) */
	r_flare_variant = Cvar_Get("r_flare_variant", "-1", CVAR_ARCHIVE);
	r_lens = Cvar_Get("r_lens", "1", CVAR_ARCHIVE);
	r_lens_dist = Cvar_Get("r_lens_dist", "256", CVAR_ARCHIVE);
	r_lens_intens = Cvar_Get("r_lens_intens", "1", CVAR_ARCHIVE);
	r_lens_variant = Cvar_Get("r_lens_variant", "-1", CVAR_ARCHIVE);
	flushmap = Cvar_Get("flushmap", "0", 0);

	/* Renderer-shared cvars (GL + PVR). Registered once here so both builds
	 * read the same config values directly as r_*. */
	r_norefresh = Cvar_Get("r_norefresh", "0", 0);
	r_overbrightbits = Cvar_Get("r_overbrightbits", "0", CVAR_ARCHIVE);

	r_particle_min_size = Cvar_Get("r_particle_min_size", "2", CVAR_ARCHIVE);
	r_particle_max_size = Cvar_Get("r_particle_max_size", "40", CVAR_ARCHIVE);
	r_particle_size = Cvar_Get("r_particle_size", "40", CVAR_ARCHIVE);
	r_particle_att_a = Cvar_Get("r_particle_att_a", "1.0", CVAR_ARCHIVE);
	r_particle_att_b = Cvar_Get("r_particle_att_b", "0.0", CVAR_ARCHIVE);
	r_particle_att_c = Cvar_Get("r_particle_att_c", "0.01", CVAR_ARCHIVE);
	r_particle_square = Cvar_Get("r_particle_square", "0", CVAR_ARCHIVE);
	r_particle_method = Cvar_Get("r_particle_method", "0", CVAR_ARCHIVE);
	r_particle_quads = Cvar_Get("r_particle_quads", "1", CVAR_ARCHIVE);
	r_particle_centered = Cvar_Get("r_particle_centered", "1", CVAR_ARCHIVE);
	r_particle_look = Cvar_Get("r_particle_look", "0", CVAR_ARCHIVE);
	r_intensity = Cvar_Get("r_intensity", "1", CVAR_ARCHIVE);

	r_dynamic = Cvar_Get("r_dynamic", "2", 0); /* 0=off, 1=Q2 per-luxel bake, 2=Q3 additive (no dynamic atlas) */
	r_dlights_atlasmax = Cvar_Get("r_dlights_atlasmax", "4", CVAR_ARCHIVE);
	r_dlights_surfsmax = Cvar_Get("r_dlights_surfsmax", "256", CVAR_ARCHIVE);
	r_dlight_cutoff = Cvar_Get("r_dlight_cutoff", "64", CVAR_ARCHIVE);
	r_dlight_fastcull = Cvar_Get("r_dlight_fastcull", "0", CVAR_ARCHIVE);
	r_dlight_q3_blend = Cvar_Get("r_dlight_q3_blend", "0", CVAR_ARCHIVE);
	r_dlight_gain = Cvar_Get("r_dlight_gain", "1", CVAR_ARCHIVE);
	r_lightmap_saturation = Cvar_Get("r_lightmap_saturation", "1", CVAR_ARCHIVE);
	r_lightstyle_epsilon = Cvar_Get("r_lightstyle_epsilon", "0.3", CVAR_ARCHIVE);
	r_polyblend = Cvar_Get("r_polyblend", "1", 0);
	r_flashblend = Cvar_Get("r_flashblend", "0", 0);
	r_glow = Cvar_Get("r_glow", "1", CVAR_ARCHIVE);
	r_glow_dist = Cvar_Get("r_glow_dist", "0", CVAR_ARCHIVE);
	r_glow_maxents = Cvar_Get("r_glow_maxents", "16", CVAR_ARCHIVE);
	r_alias_maxdist = Cvar_Get("r_alias_maxdist", "1200", CVAR_ARCHIVE);
	r_item_lightpulse = Cvar_Get("r_item_lightpulse", "1", CVAR_ARCHIVE);
	r_weaponlight = Cvar_Get("r_weaponlight", "0.1", CVAR_ARCHIVE);
	r_minlight = Cvar_Get("r_minlight", "0", CVAR_ARCHIVE);
	r_clear = Cvar_Get("r_clear", "0", 0);
	/* textures that should always be filtered, even if r_2D_unfiltered or an unfiltered gl mode is used */
	r_lerp_list = Cvar_Get("r_lerp_list", "", CVAR_ARCHIVE);
	/* don't bilerp any 2D elements */
	r_2D_unfiltered = Cvar_Get("r_2D_unfiltered", "0", CVAR_ARCHIVE);
	/* don't bilerp videos */
	r_videos_unfiltered = Cvar_Get("r_videos_unfiltered", "0", CVAR_ARCHIVE);

	r_ui_atlas = Cvar_Get("r_ui_atlas", "1", CVAR_ARCHIVE);

	/* Warp subdivision step (live tessellation tuning). */
	r_subdivide_size = Cvar_Get("r_subdivide_size", "64", CVAR_ARCHIVE);
	r_fanrotate = Cvar_Get("r_fanrotate", "1", CVAR_ARCHIVE);
	r_fanstrip = Cvar_Get("r_fanstrip", "1", CVAR_ARCHIVE);
#ifdef WITH_MCMD2
	r_mcmd2 = Cvar_Get("r_mcmd2", "1", CVAR_ARCHIVE);
#endif
	r_model_pool = Cvar_Get("r_model_pool", "1", 0);

	Cmd_AddCommand("imagelist", R_ImageList_f);
	Cmd_AddCommand("screenshot", R_ScreenShot);
	Cmd_AddCommand("modellist", Mod_Modellist_f);
	Cmd_AddCommand("modelpool", Mod_ModelPool_f);

#ifdef FLARE_EDITOR
	ED_Register();
#endif
}
