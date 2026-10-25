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
 * Local header for the refresher.
 *
 * =======================================================================
 */

#ifndef REF_LOCAL_H
#define REF_LOCAL_H

#include <stdio.h>
#include <ctype.h>
#include <math.h>

#include "../../refresh/r_local.h"
#include "../../display/header/qgl.h"

#define REF_VERSION "Makroncast OpenGL Refresher"

#define MAX_LIGHTMAPS 128
#define MAX_LIGHTMAP_COPIES 3	// Meant for tile / deferred rendering platforms
#define MAX_SCRAPS 1
#define TEXNUM_LIGHTMAPS 1024
#define TEXNUM_SCRAPS (TEXNUM_LIGHTMAPS + MAX_LIGHTMAPS * MAX_LIGHTMAP_COPIES)
#define TEXNUM_IMAGES (TEXNUM_SCRAPS + MAX_SCRAPS)
#define MAX_GLTEXTURES 4096

#if defined(DC_GLDC) || defined(PLATFORM_PC)
GLuint qGL_TextureID(int q2_id);
int qGL_NewTextureID(void);
void qGL_ReleaseTextureID(int q2_id);
void qGL_DeleteTextures(GLsizei n, const GLuint *q2_ids);
void qGL_ClearTextureMap(void);
#ifdef DC_GLDC
#define glBindTexture(target, name) (glBindTexture)(target, qGL_TextureID(name))
#endif
#define glDeleteTextures(n, names) qGL_DeleteTextures(n, names)
#endif

#ifdef DC_GLDC
#ifndef GL_TEXTURE_TWIDDLE_KOS
#define GL_TEXTURE_TWIDDLE_KOS 0xEF51
#endif

/* NOTE (GLdc >= stride rework): the old Safe_glTexImage2D wrapper that forced
 * twiddle OFF for non-square textures was removed. Current GLdc twiddles
 * rectangular POT textures correctly (per-axis Morton masks in its twiddle
 * path) and handles NPOT via strided uploads, so all uploads go straight to
 * glTexImage2D with the global twiddle state untouched. If non-square
 * textures ever show corruption again, reintroduce a targeted workaround
 * here -- do NOT re-add global glEnable/glDisable flapping. */
#endif


extern cvar_t *r_item_lightpulse;
extern cvar_t *r_weaponlight;

void R_EndFrame(void);
void R_ShutdownContext(void);
void R_GetDrawableSize(int* width, int* height);
qboolean R_IsVSyncActive(void);
int R_GetFrameworkVersion(void);
void R_RegisterGL(void);


#define BLOCK_WIDTH 128
#define BLOCK_HEIGHT 128
#define SCRAP_WIDTH (BLOCK_WIDTH * 2)
#define SCRAP_HEIGHT (BLOCK_HEIGHT * 2)
#define LIGHTMAP_BYTES_MAX 4
#define MAX_TEXTURE_UNITS 2

/* Lightmap internal format for GPU storage (16-bit mode) */
#ifdef DC_GLDC
#define GL_LIGHTMAP_INTERNAL_16 GL_RGBA
#define GL_LIGHTMAP_PACK_RGB1555(r, g, b, a) \
	((((a) > 0 ? 1 : 0) << 15) | \
	 (pal_quant5[pal_gammatable[r]] << 10) | \
	 (pal_quant5[pal_gammatable[g]] << 5)  | \
	 (pal_quant5[pal_gammatable[b]]))
#else
#define GL_LIGHTMAP_INTERNAL_16 GL_RGB5_A1
#define GL_LIGHTMAP_PACK_RGB1555(r, g, b, a) \
	((((a) > 0 ? 1 : 0) << 15) | \
	 (pal_quant5[pal_gammatable[r]] << 10) | \
	 (pal_quant5[pal_gammatable[g]] << 5)  | \
	 (pal_quant5[pal_gammatable[b]]))
#endif

#define GL_LIGHTMAP_FORMAT GL_RGBA
#define GL_LIGHTMAP_FORMAT_16 GL_BGRA
#define GL_LIGHTMAP_DATA_TYPE_16 GL_UNSIGNED_SHORT_1_5_5_5_REV

extern int gl_lightmap_bytes;

// GL buffer definitions
#define MAX_VERTICES	16384
#define MAX_INDICES 	(MAX_VERTICES * 4)


// Use internal lookup table instead of SDL2 hw gamma funcs for GL1/GLES1
#define GL_GAMMATABLE

enum stereo_modes {
	STEREO_MODE_NONE,
	STEREO_MODE_OPENGL,
	STEREO_MODE_ANAGLYPH,
	STEREO_MODE_ROW_INTERLEAVED,
	STEREO_MODE_COLUMN_INTERLEAVED,
	STEREO_MODE_PIXEL_INTERLEAVED,
	STEREO_SPLIT_HORIZONTAL,
	STEREO_SPLIT_VERTICAL,
};

enum opengl_special_buffer_modes {
	OPENGL_SPECIAL_BUFFER_MODE_NONE,
	OPENGL_SPECIAL_BUFFER_MODE_STEREO,
	OPENGL_SPECIAL_BUFFER_MODE_STENCIL,
};

/* image_t is now defined in r_shared.h */
#define gltextures r_images
#define numgltextures numr_images

typedef enum
{
	rserr_ok,

	rserr_invalid_mode,

	rserr_unknown
} rserr_t;

typedef enum
{
	buf_2d,
	buf_singletex,
	buf_mtex,
	buf_alpha,
	buf_alias,
	buf_flash,
	buf_shadow
} buffered_draw_t;

typedef struct
{
	buffered_draw_t	type;

	GLfloat *vtx;		// vertexes [capacity * 3]
	GLfloat *tex[2];	// texture coords [capacity * 2] each
	GLubyte *clr;		// color components [capacity * 4]
	GLushort *idx;		// indices

	GLuint vt, tx, cl;	// indices for GLfloat arrays above
	size_t vtx_capacity;	// capacity in vertices
	size_t idx_capacity;	// capacity in indices

	int	texture[MAX_TEXTURE_UNITS];
	int	flags;
	float	alpha;
} glbuffer_t;

extern glbuffer_t gl_buf;
extern float gldepthmin, gldepthmax;

extern int gl_filter_min, gl_filter_max;

extern qboolean IsHighDPIaware;

/* Renderer-shared cvars (registered in r_cvar.c as r_*). The GL code keeps
 * the historical gl_* identifiers; these aliases resolve them to the shared
 * r_* pointers so GL and PVR read the same cvar values. */
#define gl_overbrightbits    r_overbrightbits
#define gl_particle_min_size r_particle_min_size
#define gl_particle_max_size r_particle_max_size
#define gl_particle_size     r_particle_size
#define gl_particle_att_a    r_particle_att_a
#define gl_particle_att_b    r_particle_att_b
#define gl_particle_att_c    r_particle_att_c
#define gl_particle_square   r_particle_square
#define gl_particle_method   r_particle_method
#define gl_dynamic           r_dynamic
#define gl_polyblend         r_polyblend
#define gl_flashblend        r_flashblend
#define gl_glow              r_glow
#define gl_minlight          r_minlight

/* Renamed shared cvars (defined as r_* in r_cvar.c) */
#define gl_lefthand           r_lefthand
#define gl_lightmap           r_lightmap
#define gl_palettedtexture   r_palettedtexture

extern cvar_t *gl_multitexture;
extern cvar_t *gl_tilerendering;

extern cvar_t *gl_nolerp_list;
extern cvar_t *r_lerp_list;
extern cvar_t *r_2D_unfiltered;
extern cvar_t *r_videos_unfiltered;
extern cvar_t *r_ui_atlas;

extern cvar_t *gl_shadows;
extern cvar_t *gl_stencilshadow;
extern cvar_t *gl_nobind;
extern cvar_t *gl_round_down;
extern cvar_t *gl_picmip;
extern cvar_t *gl_showtris;
extern cvar_t *gl_showbbox;
extern cvar_t *gl_ztrick;
extern cvar_t *gl_zfix;
extern cvar_t *gl_finish;
extern cvar_t *gl_drawbuffer;
extern cvar_t *gl_anisotropic;
extern cvar_t *gl_texturemode;
extern cvar_t *gl_texturealphamode;
extern cvar_t *gl_texturesolidmode;
extern cvar_t *gl_saturatelighting;
extern cvar_t *gl_msaa_samples;
extern cvar_t *gl_stereo;
extern cvar_t *gl_stereo_separation;
extern cvar_t *gl_stereo_anaglyph_colors;
extern cvar_t *gl_stereo_convergence;
extern cvar_t *gl_znear;
extern cvar_t *gl_waterwarp;
extern cvar_t *gl_waterwarp_method;

extern int gl_tex_solid_format;
extern int gl_tex_alpha_format;

extern int c_visible_lightmaps;
extern int c_visible_textures;

extern float r_world_matrix[16];
extern vec3_t vpn;



qboolean R_Bind(int texnum);

void R_TexEnv(GLenum value);
void R_SelectTexture(GLenum);
void R_MBind(GLenum target, int texnum);
void R_EnableMultitexture(qboolean enable);

void R_PushDlights(const model_t *model);

extern model_t *r_worldmodel;

extern int registration_sequence;

void R_RenderDlights(void);
void R_DrawAlphaSurfaces(void);
void R_SubdivideSurface(model_t *loadmodel, msurface_t *fa);
void R_RotateForEntity(entity_t *e);
void R_SetPerspective(GLdouble fovy);

extern int r_dlightframecount;
void R_EmitWaterPolys(msurface_t *fa);
void R_AddSkySurface(msurface_t *fa);
void R_ClearSkyBox(void);
void R_DrawSkyBox(void);

void R_TextureMode(const char *string);

void R_SetTexturePalette(const uint32_t *palette);


void R_TextureAlphaMode(const char *string);
void R_TextureSolidMode(const char *string);
int Scrap_AllocBlock(int w, int h, int *x, int *y);

// GL buffer operations

#define GLBUFFER_VERTEX(X, Y, Z) \
	gl_buf.vtx[gl_buf.vt] = X; gl_buf.vtx[gl_buf.vt+1] = Y; \
	gl_buf.vtx[gl_buf.vt+2] = Z; gl_buf.vt += 3;

#define GLBUFFER_SINGLETEX(S, T) \
	gl_buf.tex[0][gl_buf.tx] = S; gl_buf.tex[0][gl_buf.tx+1] = T; gl_buf.tx += 2;

#define GLBUFFER_MULTITEX(CS, CT, LS, LT) \
	gl_buf.tex[0][gl_buf.tx] = CS; gl_buf.tex[0][gl_buf.tx+1] = CT; \
	gl_buf.tex[1][gl_buf.tx] = LS; gl_buf.tex[1][gl_buf.tx+1] = LT; gl_buf.tx += 2;

#define GLBUFFER_COLOR(R, G, B, A) \
	gl_buf.clr[gl_buf.cl] = pal_gammatable[R]; gl_buf.clr[gl_buf.cl+1] = pal_gammatable[G]; \
	gl_buf.clr[gl_buf.cl+2] = pal_gammatable[B]; gl_buf.clr[gl_buf.cl+3] = A; gl_buf.cl += 4;


void R_ApplyGLBuffer(void);
//void R_ReportGLBufferUsage(void);
void R_UpdateGLBuffer(buffered_draw_t type, int colortex, int lighttex, int flags, float alpha);
void R_Buffer2DQuad(
	GLfloat ul_vx, GLfloat ul_vy, GLfloat dr_vx, GLfloat dr_vy,
	GLfloat ul_tx, GLfloat ul_ty, GLfloat dr_tx, GLfloat dr_ty
);

void R_SetBufferIndices(GLenum primitive, GLuint vertices_num);

void R_DrawParticles2(int n,
		const particle_t particles[],
		const uint32_t *colortable);

/*
 * GL config stuff
 */

typedef struct
{
	const char *renderer_string;
	const char *vendor_string;
	const char *version_string;
	const char *extensions_string;

	int major_version;
	int minor_version;

	// ----

	qboolean anisotropic;
	qboolean npottextures;
	qboolean palettedtexture;
	qboolean pointparameters;
	qboolean multitexture;
	qboolean tilerendering;	// TBR optimizations: lightmap copies + clear per frame
	qboolean env_combine;	// GL_ARB_texture_env_combine (for overbright) — absent on GLdc

	// ----

	float max_anisotropy;
} glconfig_t;

typedef struct
{
	float inverse_intensity;
	float sw_gamma;	// Software gamma value
	qboolean minlight_set;	// is gl_minlight > 0 ?
	qboolean fullscreen;

	int prev_mode;

	byte *d_16to8table;

	int lightmap_textures;

	int currenttextures[MAX_TEXTURE_UNITS];
	int currenttmu;
	GLenum currenttarget;

	float camera_separation;
	enum stereo_modes stereo_mode;

	qboolean stencil;
	qboolean multitexture_active;
	int texenv_lastmodes[MAX_TEXTURE_UNITS];
} glstate_t;

typedef struct
{
	int current_lightmap_texture;

	msurface_t *lightmap_surfaces[MAX_LIGHTMAPS];

	int allocated[BLOCK_WIDTH];

	/* the lightmap texture data needs to be kept in
	   main memory so texsubimage can update properly */
	byte *lightmap_buffer[MAX_LIGHTMAPS];

	/* Dynamic-atlas (buffer 0) dirty row range for LM_UploadBlock(true):
	 * expanded by LM_MarkDynamicDirty at every dynamic placement, reset
	 * in LM_InitBlock. Row range (x = 0, w = BLOCK_WIDTH) keeps the
	 * upload contiguous without UNPACK_ROW_LENGTH. */
	int dyn_dirty_top;
	int dyn_dirty_bottom;
} gllightmapstate_t;

/* Expands the dynamic-atlas dirty row range (gl_lightmap.c), called at
 * every dynamic placement into buffer 0. */
void LM_MarkDynamicDirty(int t, int tmax);

extern glconfig_t gl_config;
extern glstate_t gl_state;

/*
 * Updates the gamma ramp.
 */


void R_Scale8(const byte *in, int width, int height, byte *out, int out_width, int out_height);

/*
 * Fills the actual size of the drawable into width and height.
 */
extern int gl_raw_texnum;

int NextPOT(int v);

/* g11_draw */
extern image_t * R_DrawFindPic(const char *name);
extern void R_DrawGetPicSize(int *w, int *h, const char *pic);
extern void R_CheckAtlasCvar(void);
extern void R_DrawPicScaled(int x, int y, const char *pic, float factor);
extern void R_DrawStretchPic(int x, int y, int w, int h, const char *pic);
extern void R_DrawCharScaled(int x, int y, int num, float scale);
extern void R_DrawTileClear(int x, int y, int w, int h, const char *pic);
extern void R_DrawFill(int x, int y, int w, int h, int c);
extern void R_DrawFadeScreen(void);
extern void R_DrawDitherScreen(void);
extern void R_DrawStretchRaw(int x, int y, int w, int h, int cols, int rows, const byte *data, int bits);
extern void R_DrawResetCinematicTrackers(void);

#endif
