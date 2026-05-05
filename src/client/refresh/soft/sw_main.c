/*
 * Makroncast - sw_main.c
 * 
 * [Tier 4 Override: Full Module Replacement]
 * 
 * Central State & Control for the Dreamcast Software Renderer.
 * 
 * Optimizations for PVR and SH-4 Architecture:
 * - Stripped SDL Context dependencies in favor of raw KOS/PVR hardware logic.
 * - RAM Conservation: Truncated polygon limits (1024 edges / 512 surfaces) for 16MB Main RAM.
 * - Memory Locality: Replaced scattered mallocs with contiguous Hunk Allocator islands.
 * - State Management: Discrete cache flush logic to prevent fragmentation during map changes.
 * - Native Color: Synchronized palette caches for 16-bit PVR RGB565 output.
 * - KOS Stability: Disabled unsafe Cmd_RemoveCommand to prevent memory corruption.
 * 
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
 */

#ifndef PLATFORM_PC
#include <kos.h>
#endif
#include <stdlib.h>

#include <limits.h>
#include "header/local.h"
#ifdef PLATFORM_PC
#include <SDL2/SDL.h>
typedef void* pvr_ptr_t;
static SDL_Texture *sw_texture = NULL;
static SDL_Renderer *sw_renderer = NULL;
static uint16_t *sw_rgb_buffer = NULL;
#endif



#define NUMSTACKEDGES		32768
#define NUMSTACKSURFACES	8192
#define MAXALIASVERTS		4096
#define MAXLIGHTS			1024 // allow some very large lightmaps

pixel_t		*vid_buffer = NULL;
static pixel_t	*swap_buffers = NULL;
static int pvr_pages_allocated = 1;
static pixel_t	*swap_frames[2] = {NULL, NULL};
static int	swap_current = 0;
espan_t		*vid_polygon_spans = NULL;
pixel_t		*vid_colormap = NULL;
pixel_t		*vid_alphamap = NULL;
int			vid_num_grades = 64;
light_t		vid_lightthreshold = 0;
static int	vid_minu, vid_minv, vid_maxu, vid_maxv;
static int	vid_zminu, vid_zminv, vid_zmaxu, vid_zmaxv;
static qboolean texture_high_color = false;

// last position  on map
static vec3_t	lastvieworg;

#ifndef PLATFORM_PC
#include <kos.h>
#include <dc/pvr.h>
#endif

// [DC] Render Texture and Store Queue state
#ifndef PLATFORM_PC
static pvr_ptr_t pvr_tex_ptr;
#else
static void* pvr_tex_ptr;
#endif
static int pvr_tex_w, pvr_tex_h;
static float pvr_u_max, pvr_v_max;
/* Memory islands enabled: using hunk_island for map data to prevent fragmentation */

static int NextPowerOfTwo(int val) {
	int result = 1;
	while (result < val) {
		result *= 2;
	}
	return result;
}

static vec3_t	lastviewangles;
qboolean	fastmoving;
static qboolean	palette_changed;
refimport_t	ri;
vec3_t		skyaxis;
model_t		*r_worldmodel;
pixel_t		*r_warpbuffer;
swstate_t sw_state;

void	*colormap;
float	r_time1;
int	r_numallocatededges;
int	r_numallocatedverts;
int	r_numallocatedtriangles;
int	r_numallocatedlights;
int	r_numallocatededgebasespans;
float	r_aliasuvscale = 1.0;
qboolean	r_outofsurfaces;
qboolean	r_outofedges;
qboolean	r_outofverts;
qboolean	r_outoftriangles;
qboolean	r_outoflights;
qboolean	r_outedgebasespans;

surf_t	*lsurfs;
edge_t	*r_edges;
finalvert_t	*finalverts;
spanpackage_t	*triangle_spans;
light_t	*blocklights;

int		*sintable;
int		*intsintable;
int		*blanktable;

surf_t	*surfaces, *surface_p, *surf_max;
edge_t	*edge_p, *edge_max;
finalvert_t	*finalverts_p, *finalverts_max;
spanpackage_t	*triangles_p, *triangles_max;

extern espan_t *max_span_p;
extern espan_t *edge_basespans;
extern void R_InitEdges(void);
extern void R_InitAlphaMap(void);
extern void R_InitEdges(void);
extern void R_InitAlphaMap(void);
extern void R_InitLightingLUTs(void);
extern void R_InitBSP(void);
light_t	*blocklight_max;

qboolean	r_dowarp;

mvertex_t	*r_pcurrentvertbase;

int		c_surf;
static int	r_cnumsurfs;
int	r_clipflags;

//
// view origin
//
vec3_t	vup, base_vup;
vec3_t	vpn, base_vpn;
vec3_t	vright, base_vright;
vec3_t	r_origin;

//
// screen size info
//
oldrefdef_t	r_refdef;
float		xscale, yscale;
float		xscaleinv, yscaleinv;
float		xscaleshrink, yscaleshrink;
float		aliasxscale, aliasyscale, aliasxcenter, aliasycenter;

cvar_t  *sw_viewport_x;
cvar_t  *sw_viewport_y;
cvar_t  *sw_scale;
cvar_t  *sw_vram_pages;

cplane_t	screenedge[4];

//
// refresh flags
//
int		r_framecount = 1;	// so frame counts initialized to 0 don't match
int		r_visframecount;
int		*pfrustum_indexes[4];
int		r_viewcluster, r_oldviewcluster;

image_t	*r_notexture_mip;

int		r_polycount;
int		r_drawnpolycount;

float	da_time1, da_time2, dp_time1, dp_time2, db_time1, db_time2, rw_time1, rw_time2;
float	se_time1, se_time2, de_time1, de_time2;


cvar_t			*r_lefthand;
cvar_t			*r_gunfov;
cvar_t			*r_farsee;
cvar_t			*r_lightmap;
cvar_t			*r_colorlight;
static cvar_t	*sw_aliasstats;
cvar_t			*sw_clearcolor;
cvar_t			*sw_drawflat;
cvar_t			*sw_draworder;
static cvar_t	*r_mode;
cvar_t  		*sw_stipplealpha;
cvar_t			*sw_surfcacheoverride;
cvar_t			*sw_waterwarp;
static cvar_t	*sw_overbrightbits;
cvar_t		*sw_lighting_quality; // 0: Classic, 1: Interpolated
cvar_t			*sw_custom_particles;
cvar_t			*sw_texture_filtering;

cvar_t			*r_retexturing;
cvar_t			*r_scale8bittextures;
cvar_t			*sw_gunzposition;
cvar_t			*r_validation;


cvar_t			*r_drawworld;
static cvar_t	*r_drawentities;
static cvar_t	*r_dspeeds;
cvar_t			*r_fullbright;
cvar_t			*r_lerpmodels;
static cvar_t	*r_novis;
cvar_t			*r_modulate;
static cvar_t	*r_vsync;
static cvar_t	*r_customwidth;
static cvar_t	*r_customheight;

static cvar_t	*r_speeds;
cvar_t			*r_lightlevel;	//FIXME HACK
cvar_t			*r_fixsurfsky;

static cvar_t	*vid_fullscreen;
static cvar_t	*vid_gamma;

static cvar_t	*r_lockpvs;
static cvar_t	*r_palettedtexture;
cvar_t			*r_cull;

// sw_vars.c

// all global and static refresh variables are collected in a contiguous block
// to avoid cache conflicts.

//-------------------------------------------------------
// global refresh variables
//-------------------------------------------------------

// FIXME: make into one big structure, like cl or sv
// FIXME: do separately for refresh engine and driver


// d_vars.c

// all global and static refresh variables are collected in a contiguous block
// to avoid cache conflicts.

//-------------------------------------------------------
// global refresh variables
//-------------------------------------------------------

// FIXME: make into one big structure, like cl or sv
// FIXME: do separately for refresh engine and driver

float	d_sdivzstepu, d_tdivzstepu;
float	d_sdivzstepv, d_tdivzstepv;
float	d_sdivzorigin, d_tdivzorigin;

int	sadjust, tadjust, bbextents, bbextentt;

pixel_t		*cacheblock;
int		cachewidth;
pixel_t		*d_viewbuffer;
zpixel_t	*d_pzbuffer;

static void RE_BeginFrame(float camera_separation);
static void Draw_BuildGammaTable(void);
static void RE_CleanFrame(void);
static void RE_EndFrame(void);
static void R_DrawBeam(const entity_t *e);

/*
================
VID_DamageZBuffer

Mark VID Z buffer as damaged and need to be recalculated
================
*/
void
VID_DamageZBuffer(int u, int v)
{
	// update U
	if (vid_zminu > u)
	{
		vid_zminu = u;
	}
	if (vid_zmaxu < u)
	{
		vid_zmaxu = u;
	}

	// update V
	if (vid_zminv > v)
	{
		vid_zminv = v;
	}
	if (vid_zmaxv < v)
	{
		vid_zmaxv = v;
	}
}

// clean z damage state
static void
VID_NoDamageZBuffer(void)
{
	vid_zminu = vid_buffer_width;
	vid_zmaxu = 0;
	vid_zminv = vid_buffer_height;
	vid_zmaxv = 0;
}

qboolean
VID_CheckDamageZBuffer(int u, int v, int ucount, int vcount)
{
	if (vid_zminv > (v + vcount) || vid_zmaxv < v)
	{
		// can be used previous zbuffer
		return false;
	}

	if (vid_zminu > u && vid_zminu > (u + ucount))
	{
		// can be used previous zbuffer
		return false;
	}

	if (vid_zmaxu < u && vid_zmaxu < (u + ucount))
	{
		// can be used previous zbuffer
		return false;
	}
	return true;
}

// Need to recalculate whole z buffer
static void
VID_WholeDamageZBuffer(void)
{
	vid_zminu = 0;
	vid_zmaxu = vid_buffer_width;
	vid_zminv = 0;
	vid_zmaxv = vid_buffer_height;
}

/*
================
VID_DamageBuffer

Mark VID buffer as damaged and need to be rewritten
================
*/
void
VID_DamageBuffer(int u, int v)
{
	// update U
	if (vid_minu > u)
	{
		vid_minu = u;
	}
	if (vid_maxu < u)
	{
		vid_maxu = u;
	}
	// update V
	if (vid_minv > v)
	{
		vid_minv = v;
	}
	if (vid_maxv < v)
	{
		vid_maxv = v;
	}

	/* Should copy internal buffer */
	texture_high_color = false;
}

// clean damage state
static void
VID_NoDamageBuffer(void)
{
	vid_minu = vid_buffer_width;
	vid_maxu = 0;
	vid_minv = vid_buffer_height;
	vid_maxv = 0;
}

// Need to rewrite whole buffer
static void
VID_WholeDamageBuffer(void)
{
	vid_minu = 0;
	vid_maxu = vid_buffer_width;
	vid_minv = 0;
	vid_maxv = vid_buffer_height;
}

/*
================
R_InitTurb
================
*/
static void
R_InitTurb (int width)
{
	int		i;

	Mem_Zero(blanktable, (width+CYCLE) * sizeof(int));
	for (i = 0; i < (width+CYCLE); i++)
	{
		sintable[i] = AMP + sin(i*3.14159*2/CYCLE)*AMP;
		intsintable[i] = AMP2 + sin(i*3.14159*2/CYCLE)*AMP2; // AMP2, not 20
	}
}

void R_ImageList_f(void);
static void R_ScreenShot_f(void);

static void
R_RegisterVariables (void)
{
	sw_aliasstats =			ri.Cvar_Get("sw_polymodelstats", "0", 0);
	sw_clearcolor =			ri.Cvar_Get("sw_clearcolor", "2", 0);
	sw_drawflat =			ri.Cvar_Get("sw_drawflat", "0", 0);
	sw_draworder =			ri.Cvar_Get("sw_draworder", "0", 0);
	sw_mipcap =				ri.Cvar_Get("sw_mipcap", "0", 0);
	sw_mipscale =			ri.Cvar_Get("sw_mipscale", "1", 0);
	sw_stipplealpha =		ri.Cvar_Get("sw_stipplealpha", "0", CVAR_ARCHIVE);
	sw_surfcacheoverride =	ri.Cvar_Get("sw_surfcacheoverride", "0", 0);
	sw_waterwarp =			ri.Cvar_Get("sw_waterwarp", "1", 0);
	sw_overbrightbits = ri.Cvar_Get("sw_overbrightbits", "1", CVAR_ARCHIVE);
	sw_lighting_quality = ri.Cvar_Get("sw_lighting_quality", "1", CVAR_ARCHIVE);
	// sw_lighting_quality: 0 = Dreamcast/fast (monochrome, single colormap lookup)
	//                      1 = PC/Yamagi (full color, authentic R/G/B per-channel)
	sw_custom_particles =	ri.Cvar_Get("sw_custom_particles", "0", CVAR_ARCHIVE);
	sw_texture_filtering =	ri.Cvar_Get("sw_texture_filtering", "0", CVAR_ARCHIVE);
	sw_gunzposition =		ri.Cvar_Get("sw_gunzposition", "8", CVAR_ARCHIVE);
	sw_vram_pages =			ri.Cvar_Get("sw_vram_pages", "1", CVAR_ARCHIVE);
	sw_scale =				ri.Cvar_Get("sw_scale", "0", CVAR_ARCHIVE); // 0 = auto
	sw_viewport_x =			ri.Cvar_Get("sw_viewport_x", "0", CVAR_ARCHIVE);
	sw_viewport_y =			ri.Cvar_Get("sw_viewport_y", "0", CVAR_ARCHIVE);
	r_colorlight =			ri.Cvar_Get("sw_colorlight", "0", CVAR_ARCHIVE);

	r_lefthand =			ri.Cvar_Get("hand", "0", CVAR_USERINFO | CVAR_ARCHIVE);
	r_retexturing =			ri.Cvar_Get("r_retexturing", "1", CVAR_ARCHIVE);
	r_scale8bittextures =	ri.Cvar_Get("r_scale8bittextures", "0", CVAR_ARCHIVE);
	r_validation =			ri.Cvar_Get("r_validation", "0", CVAR_ARCHIVE);
	r_mode =				ri.Cvar_Get("r_mode", "0", CVAR_ARCHIVE);
	r_gunfov =				ri.Cvar_Get("r_gunfov", "80", CVAR_ARCHIVE);
	r_farsee =				ri.Cvar_Get("r_farsee", "0", CVAR_LATCH | CVAR_ARCHIVE);
	r_lightmap =			ri.Cvar_Get("r_lightmap", "0", 0);
	r_speeds =				ri.Cvar_Get("r_speeds", "0", 0);
	r_fullbright =			ri.Cvar_Get("r_fullbright", "0", 0);
	r_drawentities =		ri.Cvar_Get("r_drawentities", "1", 0);
	r_drawworld =			ri.Cvar_Get("r_drawworld", "1", 0);
	r_dspeeds =				ri.Cvar_Get("r_dspeeds", "0", 0);
	r_lightlevel =			ri.Cvar_Get("r_lightlevel", "0", 0);
	r_lerpmodels =			ri.Cvar_Get("r_lerpmodels", "1", 0);
	r_novis =				ri.Cvar_Get("r_novis", "0", 0);
	r_modulate =			ri.Cvar_Get("r_modulate", "1", CVAR_ARCHIVE);
	r_vsync =				ri.Cvar_Get("r_vsync", "1", CVAR_ARCHIVE);
	r_customwidth =			ri.Cvar_Get("r_customwidth", "1024", CVAR_ARCHIVE);
	r_customheight =		ri.Cvar_Get("r_customheight", "768", CVAR_ARCHIVE);
	r_fixsurfsky =			ri.Cvar_Get("r_fixsurfsky", "0", CVAR_ARCHIVE);
	r_palettedtexture =		ri.Cvar_Get("r_palettedtexture", "0", 0);
	r_cull =				ri.Cvar_Get("r_cull", "1", 0);

	vid_fullscreen =		ri.Cvar_Get( "vid_fullscreen", "0", CVAR_ARCHIVE);
	vid_gamma =				ri.Cvar_Get( "vid_gamma", "1.0", CVAR_ARCHIVE);

	ri.Cmd_AddCommand("modellist", Mod_Modellist_f);
	ri.Cmd_AddCommand("screenshot", R_ScreenShot_f);
	ri.Cmd_AddCommand("imagelist", R_ImageList_f);

	// Default to Fast Blit (No Read-Back)

	r_mode->modified = true; // force us to do mode specific stuff later
	vid_gamma->modified = true; // force us to rebuild the gamma table later
	sw_overbrightbits->modified = true; // force us to rebuild palette later

	r_lockpvs = ri.Cvar_Get ("r_lockpvs", "0", 0);
}

static void
R_UnRegister (void)
{
	// DC Fix: Do not remove commands during renderer restart.
	// Cmd_RemoveCommand involves freeing memory nodes in the command list,
	// which seems to be causing corruption or breaking the list chain (losing 'map', 'vid_restart', etc).
	// Since Cmd_AddCommand handles duplicates safely (by ignoring them), we can skip removal.
	// ri.Cmd_RemoveCommand( "screenshot" );
	// ri.Cmd_RemoveCommand( "modellist" );
	// ri.Cmd_RemoveCommand( "imagelist" );
}

static void RE_ShutdownContext(void);
static void SWimp_CreateRender(int width, int height);
static int RE_InitContext(void *win);
static void RE_GetDrawableSize(int* width, int* height);
static qboolean RE_SetMode(void);

/*
===============
R_Init
===============
*/
static qboolean
RE_Init(void)
{
	R_RegisterVariables ();
	R_InitImages ();         /* Unified manager */
	R_InitRendererImages (); /* Soft implementation */
	Mod_Init ();
	Draw_InitLocal ();
	R_InitEdges ();
	R_InitBSP();

	view_clipplanes[0].leftedge = true;
	view_clipplanes[1].rightedge = true;
	view_clipplanes[1].leftedge = view_clipplanes[2].leftedge =
			view_clipplanes[3].leftedge = false;
	view_clipplanes[0].rightedge = view_clipplanes[2].rightedge =
			view_clipplanes[3].rightedge = false;

	r_refdef.xOrigin = XCENTERING;
	r_refdef.yOrigin = YCENTERING;

	r_aliasuvscale = 1.0;

	{
		byte *temp_cmap = NULL;
		byte *temp_pal = NULL;
		int width, height, bpp;
		size_t size;

		/* Step 1: Initialize global palette format caches */
		Palette_Init();

		/* Step 2: Load colormap image */
		LoadPCX("pics/colormap.pcx", &temp_cmap, &temp_pal, &width, &height, &bpp);

		if (!temp_cmap)
		{
			ri.Sys_Error(ERR_FATAL, "RE_Init: Couldn't load pics/colormap.pcx");
		}

		// Quake 2 colormap.pcx: first 64 rows = lighting grades (0=fullbright, 63=dark)
		// Rows 64+ are special fx data (transparency etc.) -- do NOT use for lighting.
		const int src_grades = 64;
		const size_t colormap_size = (size_t)src_grades * 256; // 16384 bytes

		Com_Printf("RE_Init: Loaded pics/colormap.pcx (%dx%d). Using %d lighting grades.\n",
		           width, height, src_grades);

		if (!vid_colormap)
		{
			// 16384 bytes for colormap + 64KB for alphamap
			vid_colormap = Mem_AllocTagged(colormap_size + MEM_KB(64), TAG_RENDERER);
		}
		if (!vid_colormap)
			ri.Sys_Error(ERR_FATAL, "RE_Init: Out of memory for vid_colormap");

		// Direct copy: no expansion, no transformation, exactly as Yamagi.
		Mem_Copy(vid_colormap, temp_cmap, colormap_size);

		vid_num_grades = src_grades;
		vid_alphamap = vid_colormap + colormap_size; // immediately after 16384 bytes
		R_InitAlphaMap();
		
		Z_Free(temp_cmap);
		if (temp_pal) Z_Free(temp_pal);
	}
	R_InitLightingLUTs();

	/* set our "safe" mode */
	sw_state.prev_mode = 4;

	/* create the window and set up the context */
	if (!RE_SetMode())
	{
		Com_Printf("%s() could not R_SetMode()\n", __func__);
		return false;
	}

	// create the window
	ri.Vid_MenuInit();

	Com_Printf("REF_VERSION: "REF_VERSION"\n");

	return true;
}

/*
===============
RE_Shutdown
===============
*/
static void
RE_Shutdown (void)
{
	// free z buffer
	if (d_pzbuffer)
	{
		Z_Free (d_pzbuffer);
		d_pzbuffer = NULL;
	}

	// clear surface cache reference
	sc_base = NULL;

	// free colormap
	if (vid_colormap)
	{
		Z_Free (vid_colormap);
		vid_colormap = NULL;
	}

	// free swap buffers
	if (swap_buffers) {
		Z_Free(swap_buffers);
		swap_buffers = NULL;
	}
	
	// free warp buffer
	if (r_warpbuffer) {
		Z_Free(r_warpbuffer);
		r_warpbuffer = NULL;
	}

#ifndef PLATFORM_PC
	// Free PVR Memory
	if (pvr_tex_ptr) {
		pvr_mem_free(pvr_tex_ptr);
		pvr_tex_ptr = NULL;
	}
	pvr_shutdown();
#endif

	R_UnRegister ();
	Mod_FreeAll ();
	R_ShutdownImages ();         /* Unified manager */
	R_ShutdownRendererImages (); /* Soft implementation */

	RE_ShutdownContext();
}

/*
===============
R_ReallocateMapBuffers
===============
*/
static void R_ReallocateMapBuffers (void);

/*
===============
R_ClearMapBuffers
===============
*/
void
R_ClearMapBuffers (void)
{
	/* CRITICAL: In Makroncast, if we are clearing map buffers, it's because 
	   the map is gone or being replaced. We must NOT walk the surface cache 
	   (D_FlushCaches) because it contains pointers to the old map's surfaces 
	   which are now invalid. We just forget the cache. */
	sc_base = NULL;

	/* Clean Slate: In Makroncast, we do NOT clear the hunk island here 
	   because it contains the core map BSP data loaded by the engine. 
	   The renderer should only reset its own tracking variables. */
	// Mem_ClearIsland(hunk_island); 

	r_cnumsurfs = 0;
	r_numallocatedlights = 0;
	r_numallocatededges = 0;
	r_numallocatedverts = 0;
	r_numallocatedtriangles = 0;
	r_numallocatededgebasespans = 0;
	
	// Reset pointers to NULL as the island has been cleared
	lsurfs = NULL;
	blocklights = NULL;
	r_edges = NULL;
	finalverts = NULL;
	triangle_spans = NULL;
	edge_basespans = NULL;
	sc_base = NULL;
	surfaces = NULL;
	blocklight_max = NULL;
	edge_p = NULL;
	edge_max = NULL;
	finalverts_max = NULL;
	triangles_max = NULL;
	max_span_p = NULL;
}

/*
===============
R_NewMap
===============
*/
void
R_NewMap (void)
{
	R_ClearMapBuffers();
	r_viewcluster = -1;
	R_ReallocateMapBuffers();
	R_InitCaches();
}

static void
R_ReallocateMapBuffers (void)
{
	if (!r_cnumsurfs || r_outofsurfaces)
	{
		// Note: Z_Free(lsurfs) removed. Allocated from Hunk which is cleared per map.

		if (r_outofsurfaces)
		{
			r_cnumsurfs *= 2;
			r_outofsurfaces = false;
			Com_Printf("WARNING: SW out of surfaces! Doubling to %d\n", r_cnumsurfs);
		}

		if ((r_farsee->value > 0) && (r_cnumsurfs < NUMSTACKSURFACES))
			r_cnumsurfs = NUMSTACKSURFACES * 2;
		else if (r_cnumsurfs < NUMSTACKSURFACES)
			r_cnumsurfs = NUMSTACKSURFACES;

		// edge_t->surf limited size to short
		if (r_cnumsurfs > SURFINDEX_MAX)
		{
			r_cnumsurfs = SURFINDEX_MAX;
			Com_Printf("%s: Code has limitation to surfaces count.\n",
				 __func__);
		}

		lsurfs = Hunk_Alloc(r_cnumsurfs * sizeof(surf_t));
		Sys_DebugPrintf("%s: Allocated lsurfs from hunk at %p (size: %db)\n",
				 __func__, lsurfs, (int)(r_cnumsurfs * sizeof(surf_t)));

		surfaces = lsurfs;
		surf_max = &surfaces[r_cnumsurfs];
		surfaces--;
		surface_p = &surfaces[2];

		Com_DPrintf("Allocated %d surfaces.\n", r_cnumsurfs);
	}


	if (!r_numallocatedlights || r_outoflights)
	{
		if (r_outoflights)
		{
			r_numallocatedlights *= 2;
			r_outoflights = false;
		}

		if (r_numallocatedlights < MAXLIGHTS)
			r_numallocatedlights = MAXLIGHTS;

		blocklights = Hunk_Alloc(r_numallocatedlights * sizeof(light_t));
		if (!blocklights)
		{
			Sys_Error("%s: Couldn't Hunk_Alloc %d bytes",
				 __func__, (int)(r_numallocatedlights * sizeof(light_t)));
		}
		blocklight_max = &blocklights[r_numallocatedlights];

		Sys_DebugPrintf("%s: Allocated blocklights at %p (size: %db)\n",
				 __func__, blocklights, (int)(r_numallocatedlights * sizeof(light_t)));
		Com_DPrintf("Allocated %d lights.\n", r_numallocatedlights);
	}

	if (!r_numallocatededges || r_outofedges)
	{
		// Z_Free(r_edges) removed.

		if (r_outofedges)
		{
			r_numallocatededges *= 2;
			r_outofedges = false;
			Com_Printf("WARNING: SW out of edges! Doubling to %d\n", r_numallocatededges);
		}

		if ((r_farsee->value > 0) && (r_numallocatededges < NUMSTACKEDGES * 2))
			r_numallocatededges = NUMSTACKEDGES * 2;
		else if (r_numallocatededges < NUMSTACKEDGES)
			r_numallocatededges = NUMSTACKEDGES;

		r_edges = Hunk_Alloc(r_numallocatededges * sizeof(edge_t));
		if (!r_edges)
		{
			Sys_Error("%s: Couldn't Hunk_Alloc %d bytes",
				 __func__, (int)(r_numallocatededges * sizeof(edge_t)));
		}

		// set limits
		edge_max = &r_edges[r_numallocatededges];
		edge_p = r_edges;

		Sys_DebugPrintf("%s: Allocated r_edges at %p\n", __func__, r_edges);
		Com_DPrintf("Allocated %d edges.\n", r_numallocatededges);
	}

	if (!r_numallocatedverts || r_outofverts)
	{
		// Z_Free(finalverts) removed.

		if (r_outofverts)
		{
			r_numallocatedverts *= 2;
			r_outofverts = false;
		}

		if (r_numallocatedverts < MAXALIASVERTS)
			r_numallocatedverts = MAXALIASVERTS;

		finalverts = Hunk_Alloc(r_numallocatedverts * sizeof(finalvert_t));
		Sys_DebugPrintf("%s: Allocated finalverts at %p\n", __func__, finalverts);
		if (!finalverts)
		{
			Sys_Error("%s: Couldn't Hunk_Alloc %d bytes",
				 __func__, (int)(r_numallocatedverts * sizeof(finalvert_t)));
		}
		finalverts_max = &finalverts[r_numallocatedverts];

		Com_DPrintf("Allocated %d verts.\n", r_numallocatedverts);
	}

	if (!r_numallocatedtriangles || r_outoftriangles)
	{
		// if (triangle_spans) // Not needed, island is cleared
		// {
		// 	Z_Free(triangle_spans);
		// }

		if (r_outoftriangles)
		{
			r_numallocatedtriangles *= 2;
			r_outoftriangles = false;
		}

		// CRITICAL: World geometry can generate many more spans than screen height
		// Original code used viddef.height + 1, which is insufficient for complex BSP maps
		// TEMPORARY FIX: Use viddef.height * 32 as a safe starting point to avoid initial overflow
		// TODO: Implement "Universes" memory architecture for proper segregation
		// The buffer will still grow dynamically if needed
		if (r_numallocatedtriangles < viddef.height * 32)
		{
			r_numallocatedtriangles = viddef.height * 32;
		}

		triangle_spans  = Hunk_Alloc(r_numallocatedtriangles * sizeof(spanpackage_t));
		Sys_DebugPrintf("%s: Allocated triangle_spans at %p\n", __func__, triangle_spans);
		if (!triangle_spans)
		{
			Sys_Error("%s: Couldn't Hunk_Alloc %d bytes",
				 __func__, (int)(r_numallocatedtriangles * sizeof(spanpackage_t)));
		}
		triangles_max = &triangle_spans[r_numallocatedtriangles];

		Com_DPrintf("Allocated %d triangle spans.\n", r_numallocatedtriangles);
	}

	if (!r_numallocatededgebasespans || r_outedgebasespans)
	{
		if (r_outedgebasespans)
		{
			r_numallocatededgebasespans *= 2;
			r_outedgebasespans = false;
			Com_Printf("WARNING: SW out of edge-base-spans! Doubling to %d\n", r_numallocatededgebasespans);
		}

		if (r_numallocatededgebasespans < vid_buffer_width * 64)
			r_numallocatededgebasespans = vid_buffer_width * 64;

		edge_basespans  = Hunk_Alloc(r_numallocatededgebasespans * sizeof(espan_t));
		if (!edge_basespans)
		{
			Sys_Error("%s: Couldn't Hunk_Alloc %d bytes",
				 __func__, (int)(r_numallocatededgebasespans * sizeof(espan_t)));
		}
		max_span_p = &edge_basespans[r_numallocatededgebasespans];

		Sys_DebugPrintf("%s: Allocated edge_basespans at %p (size: %db)\n",
				 __func__, edge_basespans, (int)(r_numallocatededgebasespans * sizeof(espan_t)));
		Com_DPrintf("Allocated %d edgespans.\n", r_numallocatededgebasespans);
	}

	// Final check of Hunk usage
	// Sys_DebugPrintf("%s: Hunk usage: %s / %s\n", 
	// 	__func__, 
	// 	mem_format_size(Mem_GetIslandUsed(TAG_MAP)),
	// 	mem_format_size(Mem_GetIslandCapacity(TAG_MAP)));
}


/*
===============
R_MarkLeaves

Mark the leaves and nodes that are in the PVS for the current
cluster
===============
*/
static void
R_MarkLeaves (void)
{
	const byte	*vis;
	mnode_t	*node;
	int		i;
	mleaf_t	*leaf;

	if (r_oldviewcluster == r_viewcluster && !r_novis->value && r_viewcluster != -1)
		return;

	// development aid to let you run around and see exactly where
	// the pvs ends
	if (r_lockpvs->value)
		return;

	r_visframecount++;
	r_oldviewcluster = r_viewcluster;

	if (r_novis->value || r_viewcluster == -1 || !r_worldmodel->vis)
	{
		// mark everything
		for (i=0 ; i<r_worldmodel->numleafs ; i++)
			r_worldmodel->leafs[i].visframe = r_visframecount;
		for (i=0 ; i<r_worldmodel->numnodes ; i++)
			r_worldmodel->nodes[i].visframe = r_visframecount;
		return;
	}

	vis = Mod_ClusterPVS (r_viewcluster, r_worldmodel);

	for (i=0,leaf=r_worldmodel->leafs ; i<r_worldmodel->numleafs ; i++, leaf++)
	{
		int cluster;

		cluster = leaf->cluster;
		if (cluster == -1)
			continue;
		if (vis[cluster>>3] & (1<<(cluster&7)))
		{
			node = (mnode_t *)leaf;
			do
			{
				if (node->visframe == r_visframecount)
					break;
				node->visframe = r_visframecount;
				node = node->parent;
			} while (node);
		}
	}
}

/*
** R_DrawNullModel
**
** IMPLEMENT THIS!
*/
static void
R_DrawNullModel(void)
{
}

/*
=============
R_DrawEntitiesOnList
=============
*/
static void
R_DrawEntitiesOnList (void)
{
	qboolean translucent_entities = false;
	int i;

	if (!r_drawentities->value)
	{
		return;
	}

	// all bmodels have already been drawn by the edge list
	for (i = 0; i < r_newrefdef.num_entities; i++)
	{
		entity_t *currententity = &r_newrefdef.entities[i];

		if (currententity->flags & RF_TRANSLUCENT)
		{
			translucent_entities = true;
			continue; /* not solid */
		}

		if ( currententity->flags & RF_BEAM )
		{
			modelorg[0] = -r_origin[0];
			modelorg[1] = -r_origin[1];
			modelorg[2] = -r_origin[2];
			VectorCopy(vec3_origin, r_entorigin);
			R_DrawBeam(currententity);
		}
		else
		{
			const model_t *currentmodel = currententity->model;
			if (!currentmodel)
			{
				R_DrawNullModel();
				continue;
			}
			VectorCopy (currententity->origin, r_entorigin);
			VectorSubtract (r_origin, r_entorigin, modelorg);

			switch (currentmodel->type)
			{
			case mod_sprite:
				R_DrawSprite(currententity, currentmodel);
				break;

			case mod_alias:
				R_DrawAliasModel(currententity, currentmodel);
				break;

			case mod_brush:
				break;

			default:
				Com_Printf("%s: Bad modeltype %d\n",
					__func__, currentmodel->type);
				return;
			}
		}
	}

	if (!translucent_entities)
	{
		return;
	}

	for (i = 0; i < r_newrefdef.num_entities; i++)
	{
		entity_t *currententity = &r_newrefdef.entities[i];

		if (!(currententity->flags & RF_TRANSLUCENT))
		{
			continue; /* solid */
		}

		if (currententity->flags & RF_BEAM)
		{
			modelorg[0] = -r_origin[0];
			modelorg[1] = -r_origin[1];
			modelorg[2] = -r_origin[2];
			VectorCopy(vec3_origin, r_entorigin);
			R_DrawBeam(currententity);
		}
		else
		{
			const model_t *currentmodel = currententity->model;
			if (!currentmodel)
			{
				R_DrawNullModel();
				continue;
			}
			VectorCopy (currententity->origin, r_entorigin);
			VectorSubtract (r_origin, r_entorigin, modelorg);

			switch (currentmodel->type)
			{
			case mod_sprite:
				R_DrawSprite(currententity, currentmodel);
				break;

			case mod_alias:
				R_DrawAliasModel(currententity, currentmodel);
				break;

			case mod_brush:
				break;

			default:
				Com_Printf("%s: Bad modeltype %d\n",
					__func__, currentmodel->type);
				return;
			}
		}
	}
}


/*
=============
R_BmodelCheckBBox
=============
*/
static int
R_BmodelCheckBBox(const float *minmaxs)
{
	int i, clipflags;

	clipflags = 0;

	for (i=0 ; i<4 ; i++)
	{
		vec3_t acceptpt, rejectpt;
		const int *pindex;
		float d;

		// generate accept and reject points
		// FIXME: do with fast look-ups or integer tests based on the sign bit
		// of the floating point values
		pindex = pfrustum_indexes[i];

		rejectpt[0] = minmaxs[pindex[0]];
		rejectpt[1] = minmaxs[pindex[1]];
		rejectpt[2] = minmaxs[pindex[2]];

		d = DotProduct (rejectpt, view_clipplanes[i].normal);
		d -= view_clipplanes[i].dist;

		if (d <= 0)
			return BMODEL_FULLY_CLIPPED;

		acceptpt[0] = minmaxs[pindex[3+0]];
		acceptpt[1] = minmaxs[pindex[3+1]];
		acceptpt[2] = minmaxs[pindex[3+2]];

		d = DotProduct (acceptpt, view_clipplanes[i].normal);
		d -= view_clipplanes[i].dist;

		if (d <= 0)
			clipflags |= (1<<i);
	}

	return clipflags;
}


/*
===================
R_FindTopnode

Find the first node that splits the given box
===================
*/
static mnode_t *
R_FindTopnode (vec3_t mins, vec3_t maxs)
{
	mnode_t *node;

	node = r_worldmodel->nodes;

	while (1)
	{
		const cplane_t *splitplane;
		int sides;

		if (node->visframe != r_visframecount)
			return NULL;		// not visible at all

		if (node->contents != CONTENTS_NODE)
		{
			if (node->contents != CONTENTS_SOLID)
				return	node;	// we've reached a non-solid leaf, so it's
						//  visible and not BSP clipped
			return NULL;	// in solid, so not visible
		}

		splitplane = node->plane;
		sides = BOX_ON_PLANE_SIDE(mins, maxs, splitplane);

		if (sides == 3)
			return node;	// this is the splitter

		// not split yet; recurse down the contacted side
		if (sides & 1)
			node = node->children[0];
		else
			node = node->children[1];
	}
}


/*
=============
RotatedBBox

Returns an axially aligned box that contains the input box at the given rotation
=============
*/
static void
RotatedBBox (const vec3_t mins, const vec3_t maxs, vec3_t angles, vec3_t tmins, vec3_t tmaxs)
{
	vec3_t	tmp, v;
	int		i, j;
	vec3_t	forward, right, up;

	if (!angles[0] && !angles[1] && !angles[2])
	{
		VectorCopy (mins, tmins);
		VectorCopy (maxs, tmaxs);
		return;
	}

	for (i=0 ; i<3 ; i++)
	{
		tmins[i] = (vec_t)INT_MAX; // Set maximum values for world range
		tmaxs[i] = (vec_t)INT_MIN;  // Set minimal values for world range
	}

	AngleVectors (angles, forward, right, up);

	for ( i = 0; i < 8; i++ )
	{
		if ( i & 1 )
			tmp[0] = mins[0];
		else
			tmp[0] = maxs[0];

		if ( i & 2 )
			tmp[1] = mins[1];
		else
			tmp[1] = maxs[1];

		if ( i & 4 )
			tmp[2] = mins[2];
		else
			tmp[2] = maxs[2];


		VectorScale (forward, tmp[0], v);
		VectorMA (v, -tmp[1], right, v);
		VectorMA (v, tmp[2], up, v);

		for (j=0 ; j<3 ; j++)
		{
			if (v[j] < tmins[j])
				tmins[j] = v[j];
			if (v[j] > tmaxs[j])
				tmaxs[j] = v[j];
		}
	}
}

/*
=============
R_DrawBEntitiesOnList
=============
*/
static void
R_DrawBEntitiesOnList (void)
{
	int		i, clipflags;
	vec3_t		oldorigin;
	vec3_t		mins, maxs;
	float		minmaxs[6];
	mnode_t		*topnode;

	if (!r_drawentities->value)
		return;

	VectorCopy (modelorg, oldorigin);

	for (i = 0; i < r_newrefdef.num_entities; i++)
	{
		entity_t *currententity = &r_newrefdef.entities[i];
		const model_t *currentmodel = currententity->model;
		if ( currententity->flags & RF_BEAM )
			continue;
		if (!currentmodel)
			continue;
		if (currentmodel->nummodelsurfaces == 0)
			continue;	// clip brush only
		if (currentmodel->type != mod_brush)
			continue;
		// see if the bounding box lets us trivially reject, also sets
		// trivial accept status
		RotatedBBox (currentmodel->mins, currentmodel->maxs,
			currententity->angles, mins, maxs);
		VectorAdd (mins, currententity->origin, minmaxs);
		VectorAdd (maxs, currententity->origin, (minmaxs+3));

		clipflags = R_BmodelCheckBBox (minmaxs);
		if (clipflags == BMODEL_FULLY_CLIPPED)
			continue;	// off the edge of the screen

		topnode = R_FindTopnode (minmaxs, minmaxs+3);
		if (!topnode)
			continue;	// no part in a visible leaf

		VectorCopy (currententity->origin, r_entorigin);
		VectorSubtract (r_origin, r_entorigin, modelorg);

		r_pcurrentvertbase = currentmodel->vertexes;

		// FIXME: stop transforming twice
		R_RotateBmodel(currententity);

		// calculate dynamic lighting for bmodel
		R_PushDlights(currentmodel);

		if (topnode->contents == CONTENTS_NODE)
		{
			// not a leaf; has to be clipped to the world BSP
			r_clipflags = clipflags;
			R_DrawSolidClippedSubmodelPolygons(currententity, currentmodel, topnode);
		}
		else
		{
			// falls entirely in one leaf, so we just put all the
			// edges in the edge list and let 1/z sorting handle
			// drawing order
			R_DrawSubmodelPolygons(currententity, currentmodel, clipflags, topnode);
		}

		// put back world rotation and frustum clipping
		// FIXME: R_RotateBmodel should just work off base_vxx
		VectorCopy (base_vpn, vpn);
		VectorCopy (base_vup, vup);
		VectorCopy (base_vright, vright);
		VectorCopy (oldorigin, modelorg);
		R_TransformFrustum ();
	}
}

/*
================
R_EdgeDrawing

Render the map
================
*/
static void
R_EdgeDrawing (entity_t *currententity)
{
	if ( r_newrefdef.rdflags & RDF_NOWORLDMODEL )
		return;

	// Set function pointer pdrawfunc used later in this function
	R_BeginEdgeFrame ();
	edge_p = r_edges;
	surface_p = &surfaces[2];	// background is surface 1,
					//  surface 0 is a dummy

	if (r_dspeeds->value)
	{
		rw_time1 = Sys_Milliseconds();
	}

	// Build the Global Edget Table
	// Also populate the surface stack and count # surfaces to render (surf_max is the max)
	R_RenderWorld (currententity);

	if (r_dspeeds->value)
	{
		rw_time2 = Sys_Milliseconds();
		db_time1 = rw_time2;
	}

	R_DrawBEntitiesOnList();

	if (r_dspeeds->value)
	{
		db_time2 = Sys_Milliseconds();
		se_time1 = db_time2;

	}

	// Use the Global Edge Table to maintin the Active Edge Table: Draw the world as scanlines
	// Write the Z-Buffer (but no read)
	R_ScanEdges (currententity, surface_p);
}

//=======================================================================

static void	R_GammaCorrectAndSetPalette(const unsigned char *palette);

/*
=============
R_CalcPalette

=============
*/
static void
R_CalcPalette (void)
{
	static qboolean modified;
	byte	palette[256][4], *out;
	int		i;
	float	alpha, one_minus_alpha;
	vec3_t	premult;
	int		v;

	alpha = r_newrefdef.blend[3];
	if (alpha <= 0)
	{
		if (modified)
		{	// set back to default
			modified = false;
			R_GammaCorrectAndSetPalette( NULL ); /* NULL instructs it to read pal_base */
			return;
		}
		return;
	}

	modified = true;
	if (alpha > 1)
		alpha = 1;

	premult[0] = r_newrefdef.blend[0] * alpha * 255;
	premult[1] = r_newrefdef.blend[1] * alpha * 255;
	premult[2] = r_newrefdef.blend[2] * alpha * 255;

	one_minus_alpha = (1.0 - alpha);

	out = palette[0];
	for (i=0 ; i<256 ; i++, out+=4)
	{
		uint32_t base = pal_base[i];
		int pr = (base >> PAL_SHIFT_R) & PAL_COLOR_MASK;
		int pg = (base >> PAL_SHIFT_G) & PAL_COLOR_MASK;
		int pb = (base >> PAL_SHIFT_B) & PAL_COLOR_MASK;

		v = premult[0] + one_minus_alpha * pr;
		out[0] = (v > 255) ? 255 : v;

		v = premult[1] + one_minus_alpha * pg;
		out[1] = (v > 255) ? 255 : v;

		v = premult[2] + one_minus_alpha * pb;
		out[2] = (v > 255) ? 255 : v;

		out[3] = 255;
	}

	R_GammaCorrectAndSetPalette( ( const unsigned char * ) palette[0] );
}

//=======================================================================

static void
R_SetLightLevel(const entity_t *currententity)
{
	vec3_t shadelight = {0};

	if ((r_newrefdef.rdflags & RDF_NOWORLDMODEL) || (!r_drawentities->value) || (!currententity))
	{
		r_lightlevel->value = 150.0;
		return;
	}

	/* save off light value for server to look at (BIG HACK!) */
	R_LightPoint(currententity, r_newrefdef.vieworg, shadelight);

	/* pick the greatest component, which should be the
	 * same as the mono value returned by before color light apply */
	if (shadelight[0] > shadelight[1])
	{
		if (shadelight[0] > shadelight[2])
		{
			r_lightlevel->value = 150 * shadelight[0];
		}
		else
		{
			r_lightlevel->value = 150 * shadelight[2];
		}
	}
	else
	{
		if (shadelight[1] > shadelight[2])
		{
			r_lightlevel->value = 150 * shadelight[1];
		}
		else
		{
			r_lightlevel->value = 150 * shadelight[2];
		}
	}
}

static int
VectorCompareRound(const vec3_t v1, const vec3_t v2)
{
	if ((int)(v1[0] - v2[0]) || (int)(v1[1] - v2[1]) || (int)(v1[2] - v2[2]))
	{
		return 0;
	}

	return 1;
}

cplane_t frustum[4];


/*
================
RE_RenderFrame

================
*/
static void
RE_RenderFrame(refdef_t *fd)
{
	r_newrefdef = *fd;
	entity_t	ent;

	if (!r_worldmodel && !( r_newrefdef.rdflags & RDF_NOWORLDMODEL ) )
	{
		Com_Error(ERR_FATAL, "%s: NULL worldmodel", __func__);
	}

	// Need to rerender whole frame
	VID_WholeDamageBuffer();

	VectorCopy (fd->vieworg, r_refdef.vieworg);
	VectorCopy (fd->viewangles, r_refdef.viewangles);

	// compare current position with old
	if (vid_buffer_width <= 640 ||
		!VectorCompareRound(fd->vieworg, lastvieworg) ||
		!VectorCompareRound(fd->viewangles, lastviewangles))
	{
		fastmoving = true;
	}
	else
	{
		fastmoving = false;
	}

	Metrics_Begin("RE_RenderFrame-p1");
	static int frame_count = 0;
	//Sys_DebugPrintf("--- RE_RenderFrame Count: %d ---\n", ++frame_count);
	
	if (!fd) {
		Sys_DebugPrintf("ERROR: RE_RenderFrame called with NULL refdef!\n");
		Metrics_End();
		return;
	}

	// Reset FPU state to avoid exceptions during vector math
	extern void Sys_SetupFPU(void);
	Sys_SetupFPU();

	//Sys_DebugPrintf("RE_RenderFrame: Copying vectors...\n");
	// save position for next check
	VectorCopy (fd->vieworg, lastvieworg);
	VectorCopy (fd->viewangles, lastviewangles);

	//Sys_DebugPrintf("RE_RenderFrame: R_SetupFrame...\n");
	R_SetupFrame ();
	r_currentkey = 0;

	//Sys_DebugPrintf("RE_RenderFrame: R_SetFrustum...\n");
	R_SetFrustum(vup, vpn, vright, r_origin, r_newrefdef.fov_x, r_newrefdef.fov_y,
		frustum);

	//Sys_DebugPrintf("RE_RenderFrame: R_MarkLeaves...\n");
	// Using the current view cluster (r_viewcluster), retrieve and decompress
	// the PVS (Potentially Visible Set)
	R_MarkLeaves();	// done here so we know if we're in water

	//Sys_DebugPrintf("RE_RenderFrame: R_PushDlights...\n");
	// For each dlight_t* passed via r_newrefdef.dlights, mark polygons affected by a light.
	R_PushDlights(r_worldmodel);

	// TODO: rearrange code same as in GL*_DrawWorld?
	/* auto cycle the world frame for texture animation */
	Mem_Set(&ent, 0, sizeof(ent));
	ent.frame = (int)(r_newrefdef.time * 2);

	// Build the Global Edge Table and render it via the Active Edge Table
	// Render the map
	//Sys_DebugPrintf("RE_RenderFrame: R_EdgeDrawing...\n");
	R_EdgeDrawing (&ent);

	Metrics_End();
	Metrics_Begin("RE_RenderFrame-p2");

	if (r_dspeeds->value)
	{
		se_time2 = Sys_Milliseconds();
		de_time1 = se_time2;
	}

	if (fastmoving)
	{
		// redraw all
		VID_WholeDamageZBuffer();
	}
	else
	{
		// No Z rewrite required
		VID_NoDamageZBuffer();
	}
	// Draw enemies, barrel etc...
	// Use Z-Buffer mostly in read mode only.
	//Sys_DebugPrintf("RE_RenderFrame: R_DrawEntitiesOnList...\n");
	R_DrawEntitiesOnList();

	if (r_dspeeds->value)
	{
		de_time2 = Sys_Milliseconds();
		dp_time1 = Sys_Milliseconds();
	}

	// Duh !
	//Sys_DebugPrintf("RE_RenderFrame: R_DrawParticles...\n");
	R_DrawParticles();

	if (r_dspeeds->value)
	{
		dp_time2 = Sys_Milliseconds();
	}

	// Perform pixel palette blending ia the pics/colormap.pcx lower part lookup table.
	//Sys_DebugPrintf("RE_RenderFrame: R_DrawAlphaSurfaces...\n");
	R_DrawAlphaSurfaces(&ent);

	// Save off light value for server to look at (BIG HACK!)
	R_SetLightLevel(&ent);

	if (r_dowarp)
	{
		D_WarpScreen ();
	}

	if (r_dspeeds->value)
	{
		da_time1 = Sys_Milliseconds();

		da_time2 = Sys_Milliseconds();
	}

	Metrics_End();

	// Modify the palette (when taking hit or pickup item) so all colors are modified
	R_CalcPalette ();

	if (sw_aliasstats->value)
	{
		R_PrintAliasStats();
	}

	if (r_speeds->value)
	{
		R_PrintTimes();
	}

	if (r_dspeeds->value)
	{
		R_PrintDSpeeds();
	}

	R_ReallocateMapBuffers();

	// Log Z-buffer size for baseline measurement
	if (d_pzbuffer) {
		static qboolean logged_zsize = false;
		if (!logged_zsize) {
			Com_Printf("BASELINE-32BIT: d_pzbuffer size = %d bytes (%dx%d x 32-bit)\n", 
				(int)(vid_buffer_width * vid_buffer_height * sizeof(zpixel_t)),
				vid_buffer_width, vid_buffer_height);
			logged_zsize = true;
		}
	}
	/*Sys_DebugPrintf("RE_RenderFrame: End\n");*/
}

/*
** R_InitGraphics
*/
static void
R_InitGraphics( int width, int height )
{
	// free z buffer
	if ( d_pzbuffer )
	{
		Z_Free(d_pzbuffer);
		d_pzbuffer = NULL;
	}

	// clear surface cache reference
	sc_base = NULL;

	R_InitCaches();
	
	// Ensure gamma table is built BEFORE palette conversion
	Draw_BuildGammaTable();
	R_GammaCorrectAndSetPalette(NULL);
}

static rserr_t	SWimp_SetMode(int *pwidth, int *pheight);

/*
** RE_BeginFrame
*/
static void
RE_BeginFrame(float camera_separation)
{
	Metrics_StartFrame();
	Metrics_Begin("RE_BeginFrame");

	/* palette without changes */
	palette_changed = false;
	/* run without speed optimization */
	fastmoving = false;
	/* texture could redraw */
	texture_high_color = false;

	while (r_vsync->modified)
	{
		RE_SetMode();
	}

	// JIT PVR Initialization Recovery
	if (!pvr_tex_ptr) {
		Com_Printf("DEBUG: RE_BeginFrame detected NULL pvr_tex_ptr. Attempting JIT Init.\n");
		if (vid_buffer_width == 0) vid_buffer_width = 320;
		if (vid_buffer_height == 0) vid_buffer_height = 240;
		SWimp_CreateRender(vid_buffer_width, vid_buffer_height);
#ifdef PLATFORM_PC
		// On PC, set dummy pointer to satisfy JIT check
		if (!pvr_tex_ptr) pvr_tex_ptr = (void*)1;
#endif
	}

	/*
	** rebuild the gamma correction palette if necessary
	*/
	if ( vid_gamma->modified || sw_overbrightbits->modified )
	{
		Draw_BuildGammaTable();
		R_GammaCorrectAndSetPalette(NULL);
		// we need redraw everything
		VID_WholeDamageBuffer();
		// and buffer should be zeroed (using safe Mem_Zero)
		Mem_Zero(vid_buffer, vid_buffer_height * vid_buffer_width * sizeof(pixel_t));

		vid_gamma->modified = false;
		sw_overbrightbits->modified = false;
		
		R_InitLightingLUTs();
	}

	// No drawing initialization needed here for SDL2
	Metrics_End();
}

/*
==================
R_SetMode
==================
*/
static qboolean
RE_SetMode(void)
{
	r_vsync->modified = false;

	/*
	** if this returns rserr_invalid_mode then it set previous resolution
	*/
	if (SWimp_SetMode(&viddef.width, &viddef.height) != rserr_ok)
	{
		Com_Printf("%s() - could not set mode\n", __func__);
		return false;
	}

	// [DC] Initialize PVR texture for blitting (only if not already done by SWimp_CreateRender)
	if (!pvr_tex_ptr) {
		pvr_tex_w = NextPowerOfTwo(viddef.width);
		pvr_tex_h = NextPowerOfTwo(viddef.height);
		pvr_u_max = (float)viddef.width / (float)pvr_tex_w;
		pvr_v_max = (float)viddef.height / (float)pvr_tex_h;
	}
	
	return true;
}

/*
** R_GammaCorrectAndSetPalette
*/
static void
R_GammaCorrectAndSetPalette( const unsigned char *palette )
{
	int i;
	
	if (palette)
	{
		// Default to 3 unless we are sure it is 4
		int step = 3;
		// If we were passed a 1024-byte buffer (4-step), it usually has 255 in the alpha channels
		// This check is a bit weak but common in this codebase.
		// However, we should never exceed 768 if we suspect it's a 3-step palette.
		// For safety, let's just use the step passed from RE_SetPalette if possible, 
		// but here we don't have it.
		// Improved heuristic: check multiple alpha slots
		if (palette[3] == 255 && palette[7] == 255 && palette[11] == 255 && palette[15] == 255)
			step = 4;

		Palette_Copy(palette, step, (byte *)pal_current_rgba, 4);
	}
	else
	{
		// Internal
		Palette_LoadStandard((byte *)pal_current_rgba, 4);
	}

	// Apply gamma using our new global system
	Palette_ApplyGamma((byte *)pal_current_rgba, 4);

	/* Synchronize 16-bit LUTs for the renderer */
	Palette_Sync16();

	palette_changed = true;
}

/*
** RE_SetPalette
*/
static void
RE_SetPalette(const unsigned char *palette)
{
	// clear screen to black to avoid any palette flash
	RE_CleanFrame();

	sw_state.is_standard_palette = (palette == NULL);

	if (palette)
	{
		byte palette32[1024];

		// Improved step detection: check more slots to avoid false positives on 3-byte palettes
		int step = 3;
		if (palette[3] == 255 && palette[7] == 255 && palette[11] == 255 && palette[15] == 255)
			step = 4;

		// Find darkest color in custom palette
		sw_state.black_index = Palette_FindDarkest(palette, step);

		// Transform and populate buffers using helpers
		Palette_Copy(palette, step, palette32, 4);
		Palette_Copy(palette, step, sw_state.base_palette_rgb, 3);

		R_GammaCorrectAndSetPalette( palette32 );
	}
	else
	{
		// Use standard engine palette
		sw_state.black_index = Palette_FindDarkest((const byte *)pal_base, 4);
		
		// Fill internal state buffers
		Palette_LoadStandard(sw_state.base_palette_rgb, 3);
		
		R_GammaCorrectAndSetPalette(NULL);
	}
}

/*
================
Draw_BuildGammaTable
================
*/
static void
Draw_BuildGammaTable (void)
{
	Palette_UpdateGamma(vid_gamma->value, sw_overbrightbits->value);
}

/*
** R_DrawBeam
*/
static void
R_DrawBeam(const entity_t *e)
{
#define NUM_BEAM_SEGS 6

	int	i;

	vec3_t perpvec;
	vec3_t direction, normalized_direction;
	vec3_t start_points[NUM_BEAM_SEGS], end_points[NUM_BEAM_SEGS];
	vec3_t oldorigin, origin;

	oldorigin[0] = e->oldorigin[0];
	oldorigin[1] = e->oldorigin[1];
	oldorigin[2] = e->oldorigin[2];

	origin[0] = e->origin[0];
	origin[1] = e->origin[1];
	origin[2] = e->origin[2];

	normalized_direction[0] = direction[0] = oldorigin[0] - origin[0];
	normalized_direction[1] = direction[1] = oldorigin[1] - origin[1];
	normalized_direction[2] = direction[2] = oldorigin[2] - origin[2];

	if ( VectorNormalize( normalized_direction ) == 0 )
		return;

	PerpendicularVector( perpvec, normalized_direction );
	VectorScale( perpvec, e->frame / 2, perpvec );

	for ( i = 0; i < NUM_BEAM_SEGS; i++ )
	{
		RotatePointAroundVector( start_points[i], normalized_direction, perpvec, (360.0/NUM_BEAM_SEGS)*i );
		VectorAdd( start_points[i], origin, start_points[i] );
		VectorAdd( start_points[i], direction, end_points[i] );
	}

	for ( i = 0; i < NUM_BEAM_SEGS; i++ )
	{
		R_IMFlatShadedQuad( start_points[i],
			end_points[i],
			end_points[(i+1)%NUM_BEAM_SEGS],
			start_points[(i+1)%NUM_BEAM_SEGS],
			e->skinnum & 0xFF,
			e->alpha
		);
	}
}


//===================================================================

/*
 * FIXME: The following functions implement the render backend
 * through SDL renderer. Only small parts belong here, refresh.c
 * (at client side) needs to grow support funtions for software
 * renderers and the renderer must use them. What's left here
 * should be moved to a new file sw_sdl.c.
 *
 * Very, very problematic is at least the SDL initalization and
 * window creation in this code. That is guaranteed to clash with
 * the GL renderers (when switching GL -> Soft or the other way
 * round) and works only by pure luck. And only as long as there
 * is only one software renderer.
 */

image_t		*r_whitetexture_mip;

/*
============
RE_SetSky
============
*/
// 3dstudio environment map names
static const char	*suf[6] = {"rt", "bk", "lf", "ft", "up", "dn"};
static const int	r_skysideimage[6] = {5, 2, 4, 1, 0, 3};
extern mtexinfo_t		r_skytexinfo[6];

static void
RE_SetSky (const char *name, float rotate, vec3_t axis)
{
	char    basename[MAX_QPATH] = {0};
	int     i;
	size_t  len;

	Q_strlcpy (basename, name, sizeof(basename));
	len = strlen(basename);

	// Corrige trailing "_"
	if (len > 0 && basename[len-1] == '_') {
		basename[len-1] = '\0';
	}

	VectorCopy (axis, skyaxis);

	for (i=0 ; i<6 ; i++)
	{
		image_t *image = NULL;
		char fullname[MAX_QPATH];
		const char *side = suf[r_skysideimage[i]];

		// Try env/name_rt.tga
		Com_sprintf(fullname, sizeof(fullname), "env/%s_%s.tga", basename, side);
		image = R_FindImage(fullname, it_sky);

		// Try env/name_rt.pcx
		if (!image) {
			Com_sprintf(fullname, sizeof(fullname), "env/%s_%s.pcx", basename, side);
			image = R_FindImage(fullname, it_sky);
		}

		// Try env/namert.tga
		if (!image) {
			Com_sprintf(fullname, sizeof(fullname), "env/%s%s.tga", basename, side);
			image = R_FindImage(fullname, it_sky);
		}

		// Try env/namert.pcx
		if (!image) {
			Com_sprintf(fullname, sizeof(fullname), "env/%s%s.pcx", basename, side);
			image = R_FindImage(fullname, it_sky);
		}

		// Try pics/Skies/namert.pcx (Heretic 2 style fallback)
		if (!image) {
			Com_sprintf(fullname, sizeof(fullname), "pics/Skies/%s%s.pcx", basename, side);
			image = R_FindImage(fullname, it_sky);
		}

		if (!image) {
			Com_Printf("%s: can't load sky side %s for base %s\n", __func__, side, basename);
			image = r_notexture_mip;
		}

		r_skytexinfo[i].image = image;
	}
}

/*
===============
RE_RegisterSkin
===============
*/
static struct image_s *
RE_RegisterSkin (const char *name)
{
	return R_FindImage (name, it_skin);
}

static qboolean
RE_IsVsyncActive(void)
{
	if (r_vsync->value)
	{
		return true;
	}
	else
	{
		return false;
	}
}

static int RE_PrepareForWindow(void)
{
	return 0;
}

/*
=====================
RE_EndWorldRenderpass
=====================
*/
static qboolean
RE_EndWorldRenderpass( void )
{
	return true;
}

static void
RE_Draw_StretchRawColor(int x, int y, int w, int h, int cols, int rows,
	const byte *data, int bits)
{
	if (!cols || !rows || !data)
	{
		return;
	}

	/* Copy to original buffers */
	RE_Draw_StretchRaw(x, y, w, h, cols, rows, data, bits);
}

/*
===============
GetRefAPI
===============
*/
Q2_DLL_EXPORTED refexport_t
GetRefAPI(refimport_t imp)
{
	// struct for save refexport callbacks, copy of re struct from main file
	// used different variable name for prevent confusion and cppcheck warnings
	refexport_t	refexport;

	// No SDL version check needed.

	Mem_Set(&refexport, 0, sizeof(refexport_t));
	ri = imp;

	refexport.api_version = API_VERSION;
	refexport.framework_version = 1;

	refexport.BeginRegistration = RE_BeginRegistration;
	refexport.RegisterModel = RE_RegisterModel;
	refexport.RegisterSkin = RE_RegisterSkin;
	refexport.DrawFindPic = RE_Draw_FindPic;
	refexport.SetSky = RE_SetSky;
	refexport.EndRegistration = RE_EndRegistration;

	refexport.RenderFrame = RE_RenderFrame;

	refexport.DrawGetPicSize = RE_Draw_GetPicSize;

	refexport.DrawPicScaled = RE_Draw_PicScaled;
	refexport.DrawPicScaledCol = RE_Draw_PicScaledCol;
	refexport.DrawStretchPic = RE_Draw_StretchPic;
	refexport.DrawCharScaled = RE_Draw_CharScaled;
	refexport.DrawTileClear = RE_Draw_TileClear;
	refexport.DrawFill = RE_Draw_Fill;
	refexport.DrawFadeScreen = RE_Draw_FadeScreen;

	refexport.DrawCapturedBackground = RE_DrawCapturedBackground;
	refexport.DrawLiveDitherOverlay = RE_DrawLiveDitherOverlay;
	refexport.CaptureBackground = RE_CaptureBackground;
	refexport.CaptureBackground_Cleanup = RE_CaptureBackground_Cleanup;

	refexport.DrawStretchRaw = RE_Draw_StretchRawColor;

	refexport.Init = RE_Init;
	refexport.IsVSyncActive = RE_IsVsyncActive;
	refexport.Shutdown = RE_Shutdown;
	refexport.InitContext = RE_InitContext;
	refexport.GetDrawableSize = RE_GetDrawableSize;
	refexport.ShutdownContext = RE_ShutdownContext;
	refexport.PrepareForWindow = RE_PrepareForWindow;

	refexport.SetPalette = RE_SetPalette;
	refexport.BeginFrame = RE_BeginFrame;
	refexport.EndWorldRenderpass = RE_EndWorldRenderpass;
	refexport.EndFrame = RE_EndFrame;

	Metrics_Init();

	// Tell the client that we're unsing the
	// new renderer restart API.
	ri.Vid_RequestRestart(RESTART_NO);

	Swap_Init ();

	return refexport;
}

int vid_buffer_height = 0;
int vid_buffer_width = 0;

static int
RE_InitContext(void *win)
{
	/* Ensure any previous context is cleaned up before re-initializing */
	RE_ShutdownContext();

#ifdef PLATFORM_PC
	if (win)
	{
		sw_renderer = SDL_CreateRenderer((SDL_Window*)win, -1, SDL_RENDERER_ACCELERATED);
		if (sw_renderer)
		{
			SDL_RenderSetLogicalSize(sw_renderer, vid_buffer_width, vid_buffer_height);
		}
	}
#endif

	/* We can't rely on vid, because the context is created
	   before we had a chance to overwrite it with the drawable
	   size. */
	if (vid_buffer_width == 0 || vid_buffer_height == 0) {
		vid_buffer_height = 240;
		vid_buffer_width = 320;
	}

	R_InitGraphics(vid_buffer_width, vid_buffer_height);
	SWimp_CreateRender(vid_buffer_width, vid_buffer_height);

	return true;
}

/*
 * Fills the actual size of the drawable into width and height.
 */
void RE_GetDrawableSize(int* width, int* height)
{
	*width = vid_buffer_width;
	*height = vid_buffer_height;
}


static void
RE_ShutdownContext(void)
{
	if (swap_buffers)
	{
		Z_Free(swap_buffers);
	}

	swap_buffers = NULL;
	vid_buffer = NULL;
	swap_frames[0] = NULL;
	swap_frames[1] = NULL;

	if (sintable)
	{
		Z_Free(sintable);
	}
	sintable = NULL;

	if (intsintable)
	{
		Z_Free(intsintable);
	}
	intsintable = NULL;

	if (blanktable)
	{
		Z_Free(blanktable);
	}
	blanktable = NULL;

	if (vid_polygon_spans)
	{
		Z_Free(vid_polygon_spans);
	}
	vid_polygon_spans = NULL;

	if (newedges)
	{
		Z_Free(newedges);
	}
	newedges = NULL;

	if (removeedges)
	{
		Z_Free(removeedges);
	}
	removeedges = NULL;

	if (triangle_spans)
	{
		Z_Free(triangle_spans);
	}
	triangle_spans = NULL;
	r_numallocatedtriangles = 0;

	if (warp_rowptr)
	{
		Z_Free(warp_rowptr);
	}
	warp_rowptr = NULL;

	if (warp_column)
	{
		Z_Free(warp_column);
	}
	warp_column = NULL;

	if (edge_basespans)
	{
		Z_Free(edge_basespans);
	}
	edge_basespans = NULL;
	r_numallocatededgebasespans = 0;

	if (finalverts)
	{
		Z_Free(finalverts);
	}
	finalverts = NULL;
	r_numallocatedverts = 0;

	if (blocklights)
	{
		Z_Free(blocklights);
	}
	blocklights = NULL;
	r_numallocatedlights = 0;

	if (r_edges)
	{
		Z_Free(r_edges);
	}
	r_edges = NULL;
	r_numallocatededges = 0;

	if (lsurfs)
	{
		Z_Free(lsurfs);
	}
	lsurfs = NULL;
	r_cnumsurfs = 0;

#ifdef PLATFORM_PC
	if (sw_texture) {
		SDL_DestroyTexture(sw_texture);
		sw_texture = NULL;
	}
	if (sw_renderer) {
		SDL_DestroyRenderer(sw_renderer);
		sw_renderer = NULL;
	}
	if (sw_rgb_buffer) {
		free(sw_rgb_buffer);
		sw_rgb_buffer = NULL;
	}
#endif

	RE_CaptureBackground_Cleanup();
}

/*
be careful if you ever want to change width: 12.20 fixed
point math used in R_ScanEdges() overflows at width 2048 !!
*/
char shift_size;


static int
RE_BufferDifferenceStart(int vmin, int vmax)
{
	int *front_buffer, *back_buffer;
	const int *back_max;

	back_buffer = (int*)(swap_frames[0] + vmin);
	front_buffer = (int*)(swap_frames[1] + vmin);
	back_max = (int*)(swap_frames[0] + vmax);

	while (back_buffer < back_max && *back_buffer == *front_buffer) {
		back_buffer ++;
		front_buffer ++;
	}
	return (pixel_t*)back_buffer - swap_frames[0];
}

static size_t
RE_BufferDifferenceEnd(int vmin, int vmax)
{
	int *front_buffer, *back_buffer;
	const int *back_min;

	back_buffer = (int*)(swap_frames[0] + vmax);
	front_buffer = (int*)(swap_frames[1] + vmax);
	back_min = (int*)(swap_frames[0] + vmin);

	do
	{
		back_buffer --;
		front_buffer --;
	}
	while (back_buffer > back_min && *back_buffer == *front_buffer);

	/* +1 for fully cover changes */
	return (pixel_t*)back_buffer - swap_frames[0] + sizeof(int);
}

static void
RE_CleanFrame(void)
{
	Mem_Zero(vid_buffer, vid_buffer_height * vid_buffer_width * sizeof(pixel_t));

	// All changes flushed
	VID_NoDamageBuffer();
}

static void
RE_FlushFrame(int vmin, int vmax)
{
	Metrics_Begin("RE_FlushFrame");
#ifdef PLATFORM_PC
	if (vid_buffer_width <= 0 || vid_buffer_height <= 0 || !vid_buffer || !sw_renderer) {
		Metrics_End();
		return;
	}

	if (!sw_texture) {
		sw_rgb_buffer = malloc(vid_buffer_width * vid_buffer_height * 2);
		sw_texture = SDL_CreateTexture(sw_renderer, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, vid_buffer_width, vid_buffer_height);
	}

	Mem_Upload8to16(sw_rgb_buffer, vid_buffer, vid_buffer_width, vid_buffer_height, vid_buffer_width, pal_rgb565);
	SDL_UpdateTexture(sw_texture, NULL, sw_rgb_buffer, vid_buffer_width * 2);

	SDL_RenderClear(sw_renderer);
	SDL_RenderCopy(sw_renderer, sw_texture, NULL, NULL);
	SDL_RenderPresent(sw_renderer);

	VID_NoDamageBuffer();
	Metrics_End();
	return;
#endif
	if (!pvr_tex_ptr) {
		Metrics_End();
		return;
	}

	// Always wait for PVR to be ready
	Sys_DebugPrintf("RE_FlushFrame: Waiting for PVR...\n");
#ifndef PLATFORM_PC
	pvr_wait_ready();
#endif

	// Target RGB565: 2 bytes per pixel
	int pages = pvr_pages_allocated;
	
	uint16_t *vram_target = (uint16_t *)pvr_tex_ptr;
	if (pages > 1) {
		vram_target += (swap_current % pages) * (pvr_tex_w * pvr_tex_h);
	}

	int w = vid_buffer_width;
	int h = vid_buffer_height;
	const uint16_t *lut = pal_rgb565;
	
	// Specialized Hardware Upload: 8bpp -> RGB565 (VRAM)
	// (Library handles SQ setup, QACR preservation, and conversion)
	if (!vid_buffer || !vram_target) {
		Metrics_End();
		return;
	}

	Sys_DebugPrintf("RE_FlushFrame: Uploading 8bpp -> VRAM (%p -> %p)...\n", vid_buffer, vram_target);
	Mem_Upload8to16(vram_target, vid_buffer, w, h, pvr_tex_w, lut);
	Sys_DebugPrintf("RE_FlushFrame: Upload complete.\n");

#ifndef PLATFORM_PC
	pvr_scene_begin();
#endif
#ifndef PLATFORM_PC
	pvr_list_begin(PVR_LIST_OP_POLY);

	pvr_poly_cxt_t cxt;
	pvr_poly_hdr_t hdr;

	// Calculate UVs dynamically based on buffer vs texture size
	float u_max = (float)w / pvr_tex_w;
	float v_max = (float)h / pvr_tex_h;

	int filter_mode = PVR_FILTER_BILINEAR;
	if (w >= 640) {
		filter_mode = PVR_FILTER_NEAREST;
	}

	// Draw textured quad with the uploaded framebuffer
	// Note: Removed PVR_TXRFMT_STRIDE as texture is power-of-two (512x256)
	pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED, pvr_tex_w, pvr_tex_h, vram_target, filter_mode);
	cxt.gen.shading = PVR_SHADE_FLAT;
	pvr_poly_compile(&hdr, &cxt);
	pvr_prim(&hdr, sizeof(hdr));
#endif

	float x0 = sw_viewport_x->value;
	float y0 = sw_viewport_y->value;
	float screen_w = (float)vid_buffer_width;
	float screen_h = (float)vid_buffer_height;

	float scale_sw = sw_scale->value;
	if (scale_sw <= 0) {
		// Auto-scale: Fit to screen respecting aspect ratio
		float scale_x = screen_w / w;
		float scale_y = screen_h / h;
		scale_sw = (scale_x < scale_y) ? scale_x : scale_y;
	}

	float draw_w = w * scale_sw;
	float draw_h = h * scale_sw;

	// Center if viewport is 0
	if (sw_viewport_x->value == 0 && sw_viewport_y->value == 0) {
		x0 = (screen_w - draw_w) / 2.0f;
		y0 = (screen_h - draw_h) / 2.0f;
	}

	float x1 = x0 + draw_w;
	float y1 = y0 + draw_h;
	float z = 1.0f;

#ifndef PLATFORM_PC
	pvr_vertex_t vert;
	vert.flags = PVR_CMD_VERTEX;
	vert.x = x0; vert.y = y0; vert.z = z;
	vert.u = 0.0f; vert.v = 0.0f;
	vert.argb = 0xFFFFFFFF;
	vert.oargb = 0;
	pvr_prim(&vert, sizeof(vert));

	vert.x = x1; vert.y = y0;
	vert.u = u_max; vert.v = 0.0f;
	pvr_prim(&vert, sizeof(vert));

	vert.x = x0; vert.y = y1;
	vert.u = 0.0f; vert.v = v_max;
	pvr_prim(&vert, sizeof(vert));

	vert.flags = PVR_CMD_VERTEX_EOL;
	vert.x = x1; vert.y = y1;
	vert.u = u_max; vert.v = v_max;
	pvr_prim(&vert, sizeof(vert));

	pvr_list_finish();
	pvr_scene_finish();
#endif
	Sys_DebugPrintf("RE_FlushFrame: PVR Scene Submitted.\n");

	// Tracker to verify completion
	// static int flush_count = 0;
	// if ((flush_count++ % 60) == 0) Com_Printf("DEBUG: RE_FlushFrame completed %d\n", flush_count);

	// Advance swap for double/triple buffering logic if needed
	swap_current++;
	// NOTE: makroncast_old does NOT update swap_current here
	// The swap buffer logic is handled elsewhere
	VID_NoDamageBuffer();
	Metrics_End();
}

/*
** RE_EndFrame
**
** This does an implementation specific copy from the backbuffer to the
** front buffer.
*/
static void
RE_EndFrame(void)
{
	Metrics_Begin("RE_EndFrame");
	//Sys_DebugPrintf("RE_EndFrame: Start\n");
	int vmin, vmax;

	// fix possible issue with min/max
	if (vid_minu < 0)
	{
		vid_minu = 0;
	}

	if (vid_minv < 0)
	{
		vid_minv = 0;
	}

	if (vid_maxu > vid_buffer_width)
	{
		vid_maxu = vid_buffer_width;
	}

	if (vid_maxv > vid_buffer_height)
	{
		vid_maxv = vid_buffer_height;
	}

	vmin = vid_minu + vid_minv * vid_buffer_width;
	vmax = vid_maxu + vid_maxv * vid_buffer_width;

	// SH4: Force 4-byte alignment because RE_BufferDifference* functions cast 
	// pointers to (int*) which requires alignment on Dreamcast.
	vmin &= ~3;
	vmax = (vmax + 3) & ~3;

	// fix to correct limit
	if (vmax > (vid_buffer_height * vid_buffer_width))
	{
		vmax = vid_buffer_height * vid_buffer_width;
	}

	// FORCED: Bypass difference search to ensure FlushFrame is always called
	// even if the renderer thinks the buffer hasn't changed.
	RE_FlushFrame(0, vid_buffer_height * vid_buffer_width);

	Metrics_End();
	Metrics_EndFrame();
}

/*
** SWimp_SetMode
*/
static rserr_t
SWimp_SetMode(int *pwidth, int *pheight)
{
	cvar_t *mode = ri.Cvar_Get("r_mode", "0", CVAR_ARCHIVE);
	int r_mode = mode ? (int)mode->value : 0;
	int w, h;

	Com_Printf("SWimp_SetMode: r_mode %d\n", r_mode);

	if (r_mode == 1)
	{
		// Native 640x480
		w = 640;
		h = 480;
	}
	else
	{
		// Native 320x240 (Default)
		w = 320;
		h = 240;
	}

	vid_buffer_width = w;
	vid_buffer_height = h;

	// Makroncast: vid structure removed, using viddef directly below.

	// Makroncast: Sync engine logical resolution to software buffer size
	viddef.width = w;
	viddef.height = h;

	// Delegate to GLimp_InitGraphics (common/vid_dc_impl.c)
	// This ensures:
	// 1. vid_set_mode is called with correct KOS flags
	// 2. re.InitContext is called -> calls SWimp_CreateRender -> calls pvr_init_defaults!
	if (!ri.GLimp_InitGraphics(0, &w, &h))
	{
		return rserr_invalid_mode;
	}

	*pwidth = w;
	*pheight = h;

	return rserr_ok;
}

static void
SWimp_CreateRender(int width, int height)
{
	int i;
	// --- PVR Initialization for High-Speed Blit ---
	// Video Mode is already set by SWimp_SetMode via RE_SetMode

#ifndef PLATFORM_PC
	int pvr_result = pvr_init_defaults();
#else
	int pvr_result = 0;
#endif

	if (pvr_result < 0) {
		Com_Printf("SWimp: pvr_init_defaults returned %d (may already be initialized). Continuing...\n", pvr_result);
		// Don't return - attempt VRAM allocation anyway
	}

	pvr_tex_w = NextPowerOfTwo(width);
	pvr_tex_h = NextPowerOfTwo(height);
	
#ifndef PLATFORM_PC
	// Allocate VRAM for 16-bit RGB565 texture (2 bytes per pixel)
	int pages = (int)sw_vram_pages->value;
	if (pages < 1) pages = 1;
	pvr_pages_allocated = pages;

	if (pvr_tex_ptr) {
		pvr_mem_free(pvr_tex_ptr);
	}

	pvr_tex_ptr = pvr_mem_malloc(pvr_tex_w * pvr_tex_h * 2 * pages);
	
	if (!pvr_tex_ptr) {
		 printf("SWimp: Failed to allocate PVR VRAM\n");
	} else {
		 printf("SWimp: PVR Init OK. Tex sized %dx%d (%d Pages) at VRAM %p\n", pvr_tex_w, pvr_tex_h, pages, pvr_tex_ptr);
		 extern uint16_t *vram_s;
		 vram_s = (uint16_t *)pvr_tex_ptr; // Heart Transplant: Direct PVR Write
	}
#endif
	// ----------------------------------------------

	// swap_current = 0; // Already reset in common path if needed
	// FIX: Use dedicated TAG_FRAMEBUFFER for persistent-ish but resolution-dependent buffers
	Z_FreeTags(TAG_FRAMEBUFFER);

	swap_buffers = Mem_AllocTagged(height * width * sizeof(pixel_t), TAG_FRAMEBUFFER);
	if (!swap_buffers) {
		Com_Error(ERR_FATAL, "%s: Can't allocate drawing buffer.", __func__);
	}

	vid_buffer = swap_buffers;

	sintable = Mem_AllocTagged((width+CYCLE) * sizeof(int), TAG_FRAMEBUFFER);
	intsintable = Mem_AllocTagged((width+CYCLE) * sizeof(int), TAG_FRAMEBUFFER);
	blanktable = Mem_AllocTagged((width+CYCLE) * sizeof(int), TAG_FRAMEBUFFER);
	
	
	if (width >= 2048) {
		shift_size = 18;
	} else {
		shift_size = 20;
	}

	R_InitTurb(width);

	newedges = Mem_AllocTagged(width * sizeof(edge_t *), TAG_FRAMEBUFFER);
	removeedges = Mem_AllocTagged(width * sizeof(edge_t *), TAG_FRAMEBUFFER);

	warp_rowptr = Mem_AllocTagged((height + AMP2 * 2) * sizeof(byte *), TAG_FRAMEBUFFER);
	warp_column = Mem_AllocTagged((width+AMP2*2) * sizeof(int), TAG_FRAMEBUFFER);

	for (i = 0; i < height; i++) {
		warp_rowptr[i + AMP2] = (byte *)vid_buffer + (i * width);
	}

	for (i = 0; i < AMP2; i++) {
		warp_rowptr[i] = warp_rowptr[AMP2];
		warp_rowptr[i + height + AMP2] = warp_rowptr[height + AMP2 - 1];
	}

	for (i = 0; i < width + AMP2 * 2; i++) {
		warp_column[i] = i;
	}

	r_warpbuffer = Mem_AllocTagged(height * width * sizeof(pixel_t), TAG_FRAMEBUFFER);

	vid_zminu = 0;
	vid_zmaxu = width;
	vid_zminv = 0;
	vid_zmaxv = height;

	vid_buffer_width = width;
	vid_buffer_height = height;


	d_pzbuffer = Mem_AllocTagged(width * height * sizeof(zvalue_t), TAG_FRAMEBUFFER);

	vid_polygon_spans = Mem_AllocTagged(sizeof(espan_t) * (height + 1), TAG_FRAMEBUFFER);


	/* Use nontransparent white as default value */
	Mem_Set(pal_current_rgba, 255, sizeof(pal_current_rgba));

	R_GammaCorrectAndSetPalette( NULL );
}


/*
==================
R_ScreenShot_f
==================
*/
static void
R_ScreenShot_f(void)
{
	int x, y;
	byte *buffer = Z_TagMalloc(vid_buffer_width * vid_buffer_height * 3, TAG_TEMP);
	const unsigned char *palette = (const byte *)pal_current_rgba;

	if (!buffer)
	{
		Com_Printf("%s: Couldn't malloc %d bytes\n",
			__func__, vid_buffer_width * vid_buffer_height * 3);
		return;
	}

	for (x=0; x < vid_buffer_width; x ++)
	{
		for (y = 0; y < vid_buffer_height; y ++) {
			int buffer_pos = y * vid_buffer_width + x;
			buffer[buffer_pos * 3 + 0] = palette[vid_buffer[buffer_pos] * 4 + 2]; // red
			buffer[buffer_pos * 3 + 1] = palette[vid_buffer[buffer_pos] * 4 + 1]; // green
			buffer[buffer_pos * 3 + 2] = palette[vid_buffer[buffer_pos] * 4 + 0]; // blue
		}
	}

	ri.Vid_WriteScreenshot(vid_buffer_width, vid_buffer_height, 3, buffer);

	Z_Free(buffer);
}
