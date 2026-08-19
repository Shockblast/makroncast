/*
 * Makroncast - gl_cvar.c
 * 
 * GL renderer-specific CVAR and command registration.
 * Shared cvars are registered in r_cvar.c via R_RegisterShared().
 */

#include "header/local.h"

/* GL-specific cvar pointers */
cvar_t *r_norefresh;
cvar_t *gl_overbrightbits;

cvar_t *gl_particle_min_size;
cvar_t *gl_particle_max_size;
cvar_t *gl_particle_size;
cvar_t *gl_particle_att_a;
cvar_t *gl_particle_att_b;
cvar_t *gl_particle_att_c;
cvar_t *gl_particle_square;

cvar_t *gl_particle_method;
cvar_t *gl_multitexture;
cvar_t *gl_lightmapcopies;
cvar_t *gl_discardfb;

cvar_t *gl_drawbuffer;
cvar_t *gl_shadows;
cvar_t *gl_stencilshadow;
cvar_t *gl_dynamic;
cvar_t *gl_nobind;
cvar_t *gl_round_down;
cvar_t *gl_picmip;
cvar_t *gl_showtris;
cvar_t *gl_showbbox;
cvar_t *gl_ztrick;
cvar_t *gl_zfix;
cvar_t *gl_finish;
cvar_t *r_clear;
cvar_t *gl_polyblend;
cvar_t *gl_flashblend;
cvar_t *gl_glow;
cvar_t *gl_saturatelighting;
cvar_t *gl_texturemode;
cvar_t *gl_texturealphamode;
cvar_t *gl_texturesolidmode;
cvar_t *gl_anisotropic;
cvar_t *gl_msaa_samples;

cvar_t *gl_stereo;
cvar_t *gl_stereo_separation;
cvar_t *gl_stereo_anaglyph_colors;
cvar_t *gl_stereo_convergence;

cvar_t *gl_znear;
cvar_t *gl_minlight;
cvar_t *r_item_lightpulse;
cvar_t *r_weaponlight;
cvar_t *gl_waterwarp;
cvar_t *gl_waterwarp_method;
cvar_t *intensity;

cvar_t *gl_nolerp_list;
cvar_t *r_lerp_list;
cvar_t *r_2D_unfiltered;
cvar_t *r_videos_unfiltered;
cvar_t *r_ui_atlas;

extern void R_Strings(void);

void R_RegisterGL(void)
{
	/* Register shared cvars + commands first */
	R_RegisterShared();

	r_norefresh = Cvar_Get("r_norefresh", "0", 0);

	gl_overbrightbits = Cvar_Get("gl_overbrightbits", "0", CVAR_ARCHIVE);

	gl_particle_min_size = Cvar_Get("gl_particle_min_size", "2", CVAR_ARCHIVE);
	gl_particle_max_size = Cvar_Get("gl_particle_max_size", "40", CVAR_ARCHIVE);
	gl_particle_size = Cvar_Get("gl_particle_size", "40", CVAR_ARCHIVE);
	gl_particle_att_a = Cvar_Get("gl_particle_att_a", "1.0", CVAR_ARCHIVE);
	gl_particle_att_b = Cvar_Get("gl_particle_att_b", "0.0", CVAR_ARCHIVE);
	gl_particle_att_c = Cvar_Get("gl_particle_att_c", "0.01", CVAR_ARCHIVE);
	gl_particle_square = Cvar_Get("gl_particle_square", "0", CVAR_ARCHIVE);

	gl_shadows = Cvar_Get("r_shadows", "0", CVAR_ARCHIVE);
	gl_stencilshadow = Cvar_Get("gl_stencilshadow", "0", CVAR_ARCHIVE);
	gl_dynamic = Cvar_Get("gl_dynamic", "1", 0);
	gl_nobind = Cvar_Get("gl_nobind", "0", 0);
	gl_round_down = Cvar_Get("gl_round_down", "1", 0);
	gl_picmip = Cvar_Get("gl_picmip", "0", 0);
	gl_showtris = Cvar_Get("gl_showtris", "0", 0);
	gl_showbbox = Cvar_Get("gl_showbbox", "0", 0);
	gl_ztrick = Cvar_Get("gl_ztrick", "0", 0);
	gl_zfix = Cvar_Get("gl_zfix", "0", 0);
	gl_finish = Cvar_Get("gl_finish", "0", CVAR_ARCHIVE);
	r_clear = Cvar_Get("r_clear", "0", 0);
	gl_polyblend = Cvar_Get("gl_polyblend", "1", 0);
	gl_flashblend = Cvar_Get("gl_flashblend", "0", 0);
	gl_glow = Cvar_Get("gl_glow", "1", CVAR_ARCHIVE);
	gl_znear = Cvar_Get("gl_znear", "4", CVAR_ARCHIVE);
	gl_minlight = Cvar_Get("gl_minlight", "0", CVAR_ARCHIVE);
	r_item_lightpulse = Cvar_Get("r_item_lightpulse", "1", CVAR_ARCHIVE);
	r_weaponlight = Cvar_Get("r_weaponlight", "1", CVAR_ARCHIVE);

	gl_texturemode = Cvar_Get("gl_texturemode", "GL_LINEAR_MIPMAP_NEAREST", CVAR_ARCHIVE);
	gl_texturealphamode = Cvar_Get("gl_texturealphamode", "default", CVAR_ARCHIVE);
	gl_texturesolidmode = Cvar_Get("gl_texturesolidmode", "default", CVAR_ARCHIVE);
	gl_anisotropic = Cvar_Get("r_anisotropic", "16", CVAR_ARCHIVE);

	gl_particle_method = Cvar_Get("gl_particle_method", "0", CVAR_ARCHIVE);
	gl_multitexture = Cvar_Get("gl_multitexture", "1", CVAR_ARCHIVE);
	gl_lightmapcopies = Cvar_Get("gl_lightmapcopies", "0", CVAR_ARCHIVE);
	gl_discardfb = Cvar_Get("gl_discardfb", "0", CVAR_ARCHIVE);

	gl_drawbuffer = Cvar_Get("gl_drawbuffer", "GL_BACK", 0);

	gl_saturatelighting = Cvar_Get("gl_saturatelighting", "0", 0);

	gl_msaa_samples = Cvar_Get("r_msaa_samples", "0", CVAR_ARCHIVE);

	/* don't bilerp characters and crosshairs */
	gl_nolerp_list = Cvar_Get("r_nolerp_list", "pics/conchars.pcx pics/ch1.pcx pics/ch2.pcx pics/ch3.pcx", CVAR_ARCHIVE);
	/* textures that should always be filtered, even if r_2D_unfiltered or an unfiltered gl mode is used */
	r_lerp_list = Cvar_Get("r_lerp_list", "", CVAR_ARCHIVE);
	/* don't bilerp any 2D elements */
	r_2D_unfiltered = Cvar_Get("r_2D_unfiltered", "0", CVAR_ARCHIVE);
	/* don't bilerp videos */
	r_videos_unfiltered = Cvar_Get("r_videos_unfiltered", "0", CVAR_ARCHIVE);

	r_ui_atlas = Cvar_Get("r_ui_atlas", "1", CVAR_ARCHIVE);

	gl_stereo = Cvar_Get("gl_stereo", "0", CVAR_ARCHIVE);
	gl_stereo_separation = Cvar_Get("gl_stereo_separation", "-0.4", CVAR_ARCHIVE);
	gl_stereo_anaglyph_colors = Cvar_Get("gl_stereo_anaglyph_colors", "rc", CVAR_ARCHIVE);
	gl_stereo_convergence = Cvar_Get("gl_stereo_convergence", "1", CVAR_ARCHIVE);

	gl_waterwarp = Cvar_Get("gl_waterwarp", "1.0", CVAR_ARCHIVE);
	/* gl_waterwarp_method: water distortion technique.
	 *   0 = GL frustum skew (R_SetPerspective) - works on all platforms.
	 *   1 = software per-pixel mesh warp (rescue from the removed soft
	 *       renderer's D_WarpScreen) - PC only, drawn as a displaced grid
	 *       over the retro-upscaled frame in GFX_EndFrame.
	 * On Dreamcast method 1 has no presentation path, so it falls back to 0. */
	gl_waterwarp_method = Cvar_Get("gl_waterwarp_method", "0", CVAR_ARCHIVE);
	intensity = Cvar_Get("gl_intensity", "2", CVAR_ARCHIVE);

	Cmd_AddCommand("gl_strings", R_Strings);
}
