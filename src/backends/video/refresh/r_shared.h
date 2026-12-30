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
 * Header shared between different refreshers (but not with client)
 *
 * =======================================================================
 */

/*
 * Makroncast - r_shared.h
 * 
 * [Unified Rendering Structures & Definitions]
 * 
 * Shared renderer definitions optimized for Dreamcast (PVR).
 * Includes the Makroncast Palette Interface and SH-4 memory alignment.
 */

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
 * Header shared between different refreshers (but not with client)
 *
 * =======================================================================
 */

#ifndef SRC_CLIENT_REFRESH_REF_SHARED_H_
#define SRC_CLIENT_REFRESH_REF_SHARED_H_

#include "../ref.h"
#include "../../../common/header/files.h"

#define YQ2_VLA(TYPE, VARNAME, NUMELEMS) TYPE VARNAME[NUMELEMS]
#define YQ2_VLAFREE(VARNAME)

/*
 * skins will be outline flood filled and mip mapped
 * pics and sprites with alpha will be outline flood filled
 * pic won't be mip mapped
 *
 * model skin
 * sprite frame
 * wall texture
 * pic
 */
typedef enum
{
	it_skin,
	it_sprite,
	it_wall,
	it_pic,
	it_sky
} imagetype_t;

typedef enum {
	FMT_NONE = 0,	/* Standard uncompressed */
	FMT_VQ,		/* Dreamcast VQ (pvr.c) */
	FMT_DDS,	/* PC DXT (dds.c) */
	FMT_PAL,	/* Paletted */
	FMT_RAW		/* Dreamcast raw stride 16bpp (pvr.c) */
} fmt_type_t;

#ifdef RENDERER_PVR
/* Slim PVR layout (ILP32/SH-4): ~120 B instead of ~172 B. Drops GL texnum,
 * software pixels/mip_levels and the unused NPOT scale factors, and narrows
 * dimensions to uint16_t. The UI atlas still needs sl/tl/sh/th; scrap is kept
 * as a dormant byte for shared list/metrics code, and fmt + booleans fit in
 * four bytes at the tail. */
typedef struct image_s
{
	char name[MAX_QPATH];               /* game path, including extension */
	struct msurface_s *texturechain;    /* for sort-by-texture world drawing */
	void *pvr_vram;                     /* VRAM texture pointer (pvr_ptr_t); NULL = none */
	uint32_t pvr_fmt;                   /* PVR_TXRFMT_* texture format (0 = untextured) */
	size_t vram_bytes;                  /* exact VRAM bytes held (32B-rounded); 0 = none/unknown */
	int registration_sequence;          /* 0 = free */
	imagetype_t type;
	float sl, tl, sh, th;               /* 0,0 - 1,1 unless part of the UI atlas */
	uint16_t width, height;             /* source image */
	uint16_t upload_width, upload_height; /* after power of two and picmip */
	uint16_t asset_width, asset_height; /* original asset size before scaling */
	byte fmt;                           /* fmt_type_t compression tag */
	byte paletted;
	byte transparent;                   /* true if any 255 pixels in image */
	byte scrap;                         /* GL parity (unused on PVR) */
} image_t;
#else
typedef struct image_s
{
	char name[MAX_QPATH];               /* game path, including extension */
	imagetype_t type;
	int width, height;                  /* source image */
	int upload_width, upload_height;    /* after power of two and picmip */
	int registration_sequence;          /* 0 = free */
	struct msurface_s *texturechain;    /* for sort-by-texture world drawing */

	/* --- OpenGL specific --- */
	int texnum;                         /* gl texture binding or handle */
	float sl, tl, sh, th;               /* 0,0 - 1,1 unless part of the scrap */
	qboolean scrap;
	float scale_u, scale_v;             /* Dreamcast: NPOT Padding Scale Factors */
	qboolean paletted;
	fmt_type_t fmt;                     /* compression format tag */

#ifdef PLATFORM_DC
	/* --- PVR native renderer (RENDERER_PVR) --- */
	void *pvr_vram;                     /* VRAM texture pointer (pvr_ptr_t); NULL = none */
	uint32_t pvr_fmt;                   /* PVR_TXRFMT_* texture format (0 = untextured) */
	size_t vram_bytes;                  /* exact VRAM bytes held (32B-rounded); 0 = none/unknown */
#endif

	/* --- Software specific --- */
	byte *pixels[4];                    /* mip levels (NUM_MIPS = 4) */
	int mip_levels;
	qboolean transparent;               /* true if any 255 pixels in image */
	int asset_width, asset_height;      /* original asset size before scaling */
} image_t;
#endif /* RENDERER_PVR */

typedef enum
{
	mod_bad,
	mod_brush,
	mod_sprite,
	mod_alias
} modtype_t;

#define MAX_LBM_HEIGHT 480

extern void R_Printf(int level, const char* msg, ...) PRINTF_ATTR(2, 3);

/* Shared images load */
typedef struct image_s* (*loadimage_t)(const char *name, byte *pic, unsigned *palette, int width, int realwidth,
	int height, int realheight, size_t data_size, imagetype_t type, int bits);
extern struct image_s* LoadWal(const char *origname, imagetype_t type, loadimage_t load_image);

#ifdef PLATFORM_DC
extern struct image_s* LoadPVR(const char *name, const char* namewe, imagetype_t type);
#endif

#ifdef PLATFORM_PC
extern struct image_s* LoadDDS(const char *name, const char* namewe, imagetype_t type);
#endif

extern void FixFileExt(const char *origname, const char *ext, char *filename, size_t size);
extern void GetPCXPalette(byte **colormap, unsigned *d_8to24table);
extern void LoadPCX(const char *origname, byte **pic, byte **palette, int *width, int *height,
	int *bitsPerPixel);
extern void GetPCXInfo(const char *origname, int *width, int *height);
extern void GetWalInfo(const char *name, int *width, int *height);

/* 
 * Unified Image Management (r_image.c)
 */
/* 512 was too tight for the largest maps; 768 leaves headroom without the
   zone waste of the old 1024-slot array. */
#define MAX_RIMAGES 768
extern image_t *r_images;
extern int numr_images;
extern int registration_sequence;

void R_InitImages(void);
void R_ShutdownImages(void);
int R_GetImageGeneration(void);
void R_InitAtlas(const char *def_path);
image_t *R_FindImageAtlas(const char *name);
void R_ShutdownAtlas(void);
qboolean R_UploadNolerp(const char *name, const char *namewe, imagetype_t type);

/* Atlas state (shared between r_image.c and gl_atlas.c) */
#define MAX_ATLAS_ENTRIES 256
#define ATLAS_NAME_MAX 64
typedef struct {
	qboolean initialized;
	int num_entries;
	struct {
		char name[ATLAS_NAME_MAX];
		image_t *image;
	} entries[MAX_ATLAS_ENTRIES];
} atlasState_t;
extern atlasState_t r_atlas;
void R_InitRendererImages(void);
void R_ShutdownRendererImages(void);
image_t *R_FindImage(const char *name, imagetype_t type);
image_t *R_LoadPicBridge(const char *name, imagetype_t type);
image_t *R_LoadPic(const char *name, byte *pic, uint32_t *palette, int width, int realwidth,
		int height, int realheight, size_t data_size, imagetype_t type, int bits);
void R_FreeUnusedImages(void);
void R_RendererFreeUnusedImages(void);
image_t *R_FindFreeImage(void);
void R_ImageList_f(void);
/* Glow allowlist (cook --glowlist -> textures/glow.list): pre-baked set
 * of "<dir>/<stem>_glow.wal" query strings. Consulted by GetGlowImage
 * before touching FS; missing file = legacy probing (always allowed). */
qboolean R_GlowAllowed(const char *glowname);
void R_ScreenShot(void);
void R_GetScreenPixels(byte *buffer, int w, int h);
qboolean R_ImageHasFreeSpace(void);

/**
 * Makroncast Palette Interface API
 */
#ifndef YQ2_ALIGNAS_SIZE
#define YQ2_ALIGNAS_SIZE(x) __attribute__((aligned(x)))
#endif
#ifndef YQ2_PACKED
#define YQ2_PACKED __attribute__((packed))
#endif

extern uint32_t *pal_base;
extern uint8_t *pal_gammatable;
extern uint32_t *pal_rgba;
extern uint32_t *pal_current_rgba;
extern uint8_t *pal_quant5;
extern qboolean pal_custom_active;

#define PAL_SHIFT_R 0
#define PAL_SHIFT_G 8
#define PAL_SHIFT_B 16
#define PAL_SHIFT_A 24
#define PAL_COLOR_MASK 0xFF

extern void Palette_Init(void);
extern void Palette_UpdateGamma(float gamma_intensity, float overbright_intensity);
extern int Palette_FindDarkest(const byte *pal, int step);
extern void Palette_GetRGB(int index, byte *r, byte *g, byte *b);
extern void Palette_LoadStandard(byte *out, int out_step);
extern void Palette_Copy(const byte *in, int in_step, byte *out, int out_step);
extern void Palette_ApplyGamma(byte *pal, int step);
int Palette_FindBestMatch(int r, int g, int b);
extern void Palette_SetCurrent(const byte *pal, int step);
extern void Palette_RestoreStandard(void);
extern void Palette_Sync16(void);

extern qboolean R_GenericResize(const byte *in, int inw, int inh,
                                byte *out, int outw, int outh, int bpp);
extern void SmoothColorImage(unsigned *dst, size_t size, size_t rstep);
extern void scale2x(const byte *src, byte *dst, int width, int height);
extern void scale3x(const byte *src, byte *dst, int width, int height);

/* camera vectors */
extern vec3_t vup, vpn, vright, r_origin;
extern vec3_t modelorg;                     /* relative to viewpoint (r_world.c) */
extern struct msurface_s *r_alpha_surfaces; /* translucent chain (r_world.c) */
extern cplane_t frustum[4];

extern float Mod_RadiusFromBounds(const vec3_t mins, const vec3_t maxs);
extern const byte* Mod_DecompressVis(const byte *in, int row);

/* Shared particle logic */
extern float R_GetParticleScale(const particle_t *p);
extern void R_GetParticleColorRGBA(const particle_t *p, byte rgba[4]);

/* Shared particle helpers (r_particle.c): identical quad sizing / color /
 * texture source for the GL R_DrawParticles2 path and the PVR billboards.
 * The PVR has no point primitives, so it always uses the textured-quad path
 * (r_particle_method == 1 semantics); GL uses it when r_particle_method == 1
 * or when GL_ARB_point_parameters is missing (GLdc). */
#define R_PARTICLE_TEX_SIZE 16
#define R_PARTICLE_SIZE_K 0.0375f
#define R_PARTICLE_UV0 0.0625f
#define R_PARTICLE_UV1 0.9375f
/* Current particle texture UV bounds (set by R_InitParticleTexture; the soft
 * round look fills [0,1], the classic dot/square samples [UV0,UV1]). */
extern float r_particle_uv0;
extern float r_particle_uv1;
/* Gamma-corrected palette LUT for particle colours (0x00RGB, R at PAL_SHIFT_R).
 * Rebuilt by R_UpdateParticlePalette() from Palette_UpdateGamma(). */
extern uint32_t r_particle_palette[256];
extern void R_UpdateParticlePalette(void);
extern void R_ParticleTextureData(qboolean square, qboolean centered, byte out[16][16][4]);
extern float R_ParticleScaleFactor(const particle_t *p);
extern void R_ParticleAxes(vec3_t up, vec3_t right, const particle_t *p);
extern void R_ParticleColorGamma(const particle_t *p, byte out[4]);
extern void R_InitParticleTexture(void);
extern void R_InitDlightTexture(void);

/* Shared models struct */

enum {
	SIDE_FRONT = 0,
	SIDE_BACK = 1,
	SIDE_ON = 2
};

// FIXME: differentiate from texinfo SURF_ flags
enum {
	SURF_PLANEBACK = 0x02,
	SURF_DRAWSKY = 0x04, // sky brush face
	SURF_DRAWTURB = 0x10,
	SURF_DRAWBACKGROUND = 0x40,
	SURF_UNDERWATER = 0x80
};

/* --- Forward Declarations --- */
struct msurface_s;
struct model_s;
struct mnode_s;
struct mleaf_s;
struct surfcache_s;

#define VERTEXSIZE 7

typedef struct mvertex_s
{
	vec3_t		position;
} mvertex_t;

typedef struct medge_s
{
	unsigned short	v[2];
	unsigned int	cachededgeoffset;
} medge_t;

typedef struct mtexinfo_s
{
	float	vecs[2][4];
	int	flags;
	int	numframes;
	struct mtexinfo_s	*next; /* animation chain */
	struct image_s	*image;
	struct image_s	*glow_image; /* additive glow overlay (may be NULL) */
} mtexinfo_t;

/* mnode_t / mleaf_t live in common/header/shared.h (shared with collision). */

#ifdef RENDERER_PVR
/* Native PVR packed vertex (14 B, naturally 2-byte aligned on SH-4):
 *   pos:  int16 x3, fixed 1/8 world units (range +/-4095.875)
 *   uv:   uint16 x2, delta from glpoly_t.uv_base (normalized 1/256,
 *         warp raw texels 1/32; see GLPolyGetCoord)
 *   luv:  uint16 x2, lightmap UV 1/256 (atlas 128 luxel centres exact)
 */
typedef struct glpoly_vert_s
{
	int16_t pos[3];
	uint16_t uv[2];
	uint16_t luv[2];
} glpoly_vert_t;

typedef struct glpoly_s
{
	struct glpoly_s *next;
	struct glpoly_s *chain;
	int numverts;
	int flags;
	int16_t uv_base[2];  /* floor(min UV) of this poly in its UV units */
	uint8_t uv_shift[2]; /* per-axis fixed-point scale: 1 << shift */
	uint8_t uv_pad[2];
	glpoly_vert_t verts[4];
} glpoly_t;
typedef char glpoly_vert_size_check[(sizeof(glpoly_vert_t) == 14) ? 1 : -1];
#define GLPOLY_VERTEX_BYTES ((int)sizeof(glpoly_vert_t))
#else
typedef struct glpoly_s
{
	struct glpoly_s *next;
	struct glpoly_s *chain;
	int numverts;
	int flags;
	float verts[4][VERTEXSIZE]; /* xyz s1t1 s2t2 */
} glpoly_t;
#define GLPOLY_VERTEX_BYTES ((int)(VERTEXSIZE * sizeof(float)))
#endif

/* Canonical polygon allocation size (header + numverts vertices). Kept in
 * one place so the arena, the hunk estimates and both brush loaders agree
 * as the vertex layout evolves. */
#define GLPOLY_ARENA_ALIGN ((int)sizeof(void *)) /* 4 DC / 8 PC pointers */
static inline int GLPolySize(int numverts)
{
	return (int)sizeof(glpoly_t) +
		(numverts - 4) * GLPOLY_VERTEX_BYTES;
}
static inline int GLPolyArenaSize(int numverts)
{
	return (GLPolySize(numverts) + GLPOLY_ARENA_ALIGN - 1) &
		~(GLPOLY_ARENA_ALIGN - 1);
}

#ifdef RENDERER_PVR
#define GLPOLY_POS_SCALE 8.0f
#define GLPOLY_POS_INV_SCALE (1.0f / 8.0f)
#define GLPOLY_UV_NORMAL_SHIFT 8 /* 1/256 normalized UV */
#define GLPOLY_UV_WARP_SHIFT   5 /* 1/32 raw texel */
#define GLPOLY_LM_SCALE 256.0f

static const float glpoly_uv_inv_tab[9] = {
	1.0f, 0.5f, 0.25f, 0.125f, 0.0625f,
	0.03125f, 0.015625f, 0.0078125f, 0.00390625f
};

static inline int16_t GLPolyPackPos(float f)
{
	float q = f * GLPOLY_POS_SCALE;

	if (q > 32767.0f)
	{
		q = 32767.0f;
	}
	else if (q < -32768.0f)
	{
		q = -32768.0f;
	}
	return (int16_t)(q >= 0.0f ? q + 0.5f : q - 0.5f);
}

static inline uint16_t GLPolyPackUV(float uv, int base, uint8_t shift)
{
	float d = (uv - (float)base) * (float)(1u << shift);

	if (d < 0.0f)
	{
		d = 0.0f;
	}
	else if (d > 65535.0f)
	{
		d = 65535.0f;
	}
	return (uint16_t)(d + 0.5f);
}

static inline uint16_t GLPolyPackLM(float uv)
{
	float q = uv * GLPOLY_LM_SCALE;

	if (q < 0.0f)
	{
		q = 0.0f;
	}
	else if (q > 65535.0f)
	{
		q = 65535.0f;
	}
	return (uint16_t)(q + 0.5f);
}

static inline void GLPolySetUVBase(glpoly_t *p, float min_u, float max_u,
	float min_v, float max_v)
{
	int bu = (int)min_u;
	int bv = (int)min_v;
	uint8_t sh = (p->flags & SURF_DRAWTURB) ?
		GLPOLY_UV_WARP_SHIFT : GLPOLY_UV_NORMAL_SHIFT;
	uint8_t su = sh;
	uint8_t sv = sh;
	float ru, rv;

	if ((float)bu > min_u)
		bu--;
	if ((float)bv > min_v)
		bv--;
	/* raw/normalized UV extrema in shipped maps are far inside int16 */
	if (bu < -32768)
		bu = -32768;
	if (bu > 32767)
		bu = 32767;
	if (bv < -32768)
		bv = -32768;
	if (bv > 32767)
		bv = 32767;
	p->uv_base[0] = (int16_t)bu;
	p->uv_base[1] = (int16_t)bv;

	/* Pick the finest 16-bit fixed-point step that fits this poly's
	   span (missing textures fall back to r_notexture 8x8, making UV
	   spans much larger than the normal 1/256 case). */
	ru = max_u - (float)bu;
	rv = max_v - (float)bv;
	while (su > 0 && ru * (float)(1u << su) >= 65535.0f)
		su--;
	while (sv > 0 && rv * (float)(1u << sv) >= 65535.0f)
		sv--;
	p->uv_shift[0] = su;
	p->uv_shift[1] = sv;
	p->uv_pad[0] = 0;
	p->uv_pad[1] = 0;
}

static inline void GLPolyStoreVert(glpoly_t *p, int idx, const float v[VERTEXSIZE])
{
	glpoly_vert_t *d = &p->verts[idx];

	d->pos[0] = GLPolyPackPos(v[0]);
	d->pos[1] = GLPolyPackPos(v[1]);
	d->pos[2] = GLPolyPackPos(v[2]);
	d->uv[0] = GLPolyPackUV(v[3], p->uv_base[0], p->uv_shift[0]);
	d->uv[1] = GLPolyPackUV(v[4], p->uv_base[1], p->uv_shift[1]);
	d->luv[0] = GLPolyPackLM(v[5]);
	d->luv[1] = GLPolyPackLM(v[6]);
}

static inline float GLPolyGetCoord(const glpoly_t *p, int idx, int k)
{
	if (k < 3)
	{
		return (float)p->verts[idx].pos[k] * GLPOLY_POS_INV_SCALE;
	}
	if (k < 5)
	{
		int axis = k - 3;
		return (float)p->uv_base[axis] +
			(float)p->verts[idx].uv[axis] *
			glpoly_uv_inv_tab[p->uv_shift[axis] & 15];
	}
	return (float)p->verts[idx].luv[k - 5] * (1.0f / GLPOLY_LM_SCALE);
}

static inline void GLPolyDecodePos(const glpoly_t *p, int idx, float out[3])
{
	out[0] = (float)p->verts[idx].pos[0] * GLPOLY_POS_INV_SCALE;
	out[1] = (float)p->verts[idx].pos[1] * GLPOLY_POS_INV_SCALE;
	out[2] = (float)p->verts[idx].pos[2] * GLPOLY_POS_INV_SCALE;
}

static inline void GLPolyDecodeVert(const glpoly_t *p, int idx,
	float out[VERTEXSIZE])
{
	int k;

	for (k = 0; k < VERTEXSIZE; k++)
	{
		out[k] = GLPolyGetCoord(p, idx, k);
	}
}

static inline void GLPolyCopyVert(glpoly_t *p, int dst, int src)
{
	glpoly_vert_t *d = &p->verts[dst];
	const glpoly_vert_t *s = &p->verts[src];

	/* Explicit 16-bit field copies: no 32-bit load/store at an odd
	   (2 mod 4) vertex address on SH-4. */
	d->pos[0] = s->pos[0];
	d->pos[1] = s->pos[1];
	d->pos[2] = s->pos[2];
	d->uv[0] = s->uv[0];
	d->uv[1] = s->uv[1];
	d->luv[0] = s->luv[0];
	d->luv[1] = s->luv[1];
}
#else
static inline void GLPolySetUVBase(glpoly_t *p, float min_u, float max_u,
	float min_v, float max_v)
{
	(void)p;
	(void)min_u;
	(void)max_u;
	(void)min_v;
	(void)max_v;
}
static inline void GLPolyStoreVert(glpoly_t *p, int idx, const float v[VERTEXSIZE])
{
	int k;

	for (k = 0; k < VERTEXSIZE; k++)
	{
		p->verts[idx][k] = v[k];
	}
}
static inline float GLPolyGetCoord(const glpoly_t *p, int idx, int k)
{
	return p->verts[idx][k];
}
static inline void GLPolyDecodePos(const glpoly_t *p, int idx, float out[3])
{
	out[0] = p->verts[idx][0];
	out[1] = p->verts[idx][1];
	out[2] = p->verts[idx][2];
}
static inline void GLPolyDecodeVert(const glpoly_t *p, int idx,
	float out[VERTEXSIZE])
{
	int k;

	for (k = 0; k < VERTEXSIZE; k++)
	{
		out[k] = p->verts[idx][k];
	}
}
static inline void GLPolyCopyVert(glpoly_t *p, int dst, int src)
{
	int k;

	for (k = 0; k < VERTEXSIZE; k++)
	{
		p->verts[dst][k] = p->verts[src][k];
	}
}
#endif

typedef struct msurface_s
{
	int visframe; /* should be drawn when node is crossed */

	cplane_t *plane;
	uint16_t flags;

	int firstedge;          /* look up in model->surfedges[], negative numbers */
	uint16_t numedges;      /* are backwards edges */

	short texturemins[2];
	short extents[2];

	mtexinfo_t *texinfo;

	/* --- lightmap placement (shared GL/PVR) --- */
	int light_s, light_t;           /* lightmap atlas coordinates */
	int dlight_s, dlight_t;         /* dynamic lightmap atlas coordinates */

	struct glpoly_s *polys;                /* multiple if warped */
	struct msurface_s *texturechain;
#ifdef RENDERER_GL
	struct msurface_s *lightmapchain;
	int lmchain_frame;
#endif

	/* lighting info */
	int dlightframe;
	uint32_t dlightbits;
#ifdef RENDERER_GL
	qboolean dirty_lightmap;
#endif
	/* Brush-model owner for the dlight-space transform (Q2DOS
	 * surf->entity): NULL = world (identity). Set per frame wherever
	 * surfaces are chained or walked for a potential dynamic rebuild;
	 * read by R_BuildLightMap / PVR_LightVertex. */
	const struct entity_s *entity;

	int16_t lightmaptexturenum;
	byte styles[MAXLIGHTMAPS];
	float cached_light[MAXLIGHTMAPS];
	byte *samples;                          /* [numstyles*surfsize] */
} msurface_t;

/* Baked glow-triangle masks (.glowmask sidecar, hunk-resident with the
   model). One soup per skin slot: flat (u,v float + xyz) triples in glcmd
   winding order. NULL mask = unbaked model: glow falls back to the
   full-glcmd redraw. A present-but-empty section means "nothing glows":
   the record is skipped entirely. */
typedef struct
{
	int nskins;
	int *ntris;		/* [nskins] tri counts per skin slot */
	byte **soup;		/* [nskins] flat tri soups, 36B/tri */
} glowmask_t;
#define GLOWMASK_TRI_SIZE	36
extern void Mod_LoadGlowMask(struct model_s *mod);
/* Tri count for this skin's mask section: -1 = no mask (legacy full
   redraw), 0 = masked-empty (skip the record), >0 = masked walk with
   *soupOut set (NULL soupOut allowed). */
extern int Mod_GlowMaskTris(const struct model_s *mod, int skinnum,
	const byte **soupOut);

typedef struct model_s
{
	char name[MAX_QPATH];
	int registration_sequence;
	qboolean persistent;	/* model-pool resident: survives map resets */

	modtype_t type;
	int numframes;

	int flags;

	/* volume occupied by the model graphics */
	vec3_t mins, maxs;
	float radius;

	/* solid volume for clipping */
	qboolean clipbox;
	vec3_t clipmins, clipmaxs;

	/* brush model */
	int firstmodelsurface, nummodelsurfaces;
	int lightmap; /* only for submodels */

	int numsubmodels;
	struct model_s *submodels;

	int numplanes;
	cplane_t *planes;

	int numleafs; /* number of visible leafs, not counting 0 */
	struct mleaf_s *leafs;

	int numvertexes;
	struct mvertex_s *vertexes;

	int numedges;
	struct medge_s *edges;

	int numnodes;
	int firstnode;
	struct mnode_s *nodes;

	int numtexinfo;
	struct mtexinfo_s *texinfo;

	int numsurfaces;
	struct msurface_s *surfaces;

	int numsurfedges;
	int *surfedges;

	/* MCBSP v3+ direct ring vertex indexes: one uint16_t per face ring
	   entry, indexed like surfedges. Classic BSP keeps this NULL and
	   uses surfedges/edges. */
	int numringverts;
	uint16_t *ringverts;

	int nummarksurfaces;
	struct msurface_s **marksurfaces;

	dvis_t *vis;

	byte *lightdata;

	int lightdata_filelen;      /* current size of lightdata */

	/* Skins/glow overlays for alias/sprite models. Allocated on demand
	   as one hunk block (skins followed by glowskins) with numskins
	   entries each; brush models keep these NULL. Avoids carrying
	   2*MAX_MD2SKINS pointers in every registry slot and inline submodel. */
	struct image_s **skins;
	struct image_s **glowskins;
	int numskins;

	/* Baked glow-triangle masks (offline .glowmask sidecar, generated by
	   glow_coverage.py --bake). NULL = unbaked model: glow falls back to
	   the full-glcmd redraw. A present-but-empty section means "nothing
	   glows for this skin": the record is skipped entirely. Hunk-resident
	   with the model (freed per map like the geometry). */
	glowmask_t *glowmask;
	int glowmask_size;	/* hunk bytes of the mask block (0 = none) */

	int extradatasize;
	void *extradata;

	/* Texture name slots for this brush model's texinfos (one 32-byte
	   name per entry, numtexinfo entries). Kept in the hunk so texinfo
	   images can be re-resolved after a vid_restart (the parsed
	   mtexinfo_t only keeps an image ptr, not a name). Cleared when the
	   model is unloaded. */
	char *texnames;

	/* Monotonic r_image generation at which this model's texinfo images were
	   last (re)resolved. Bumped on vid_restart image teardown. */
	int texgen_resolved;

	// submodules
	vec3_t origin;  // for sounds or lights
} model_t;

/* Resolve the vertex index of entry `idx` in a surface ring (0..numedges-1).
 * MCBSP v3 carries direct uint16 indexes; classic BSP uses signed
 * surfedges + edges. Both paths yield the exact same vertex table entry. */
static inline int R_SurfaceVertexIndex(const model_t *model,
	const msurface_t *fa, int idx)
{
	int e;

	if (model->ringverts)
	{
		return (int)model->ringverts[fa->firstedge + idx];
	}

	e = model->surfedges[fa->firstedge + idx];
	if (e >= 0)
	{
		return model->edges[e].v[0];
	}
	return model->edges[-e].v[1];
}

/* 
 * Unified Model Management (r_model.c)
 */
extern model_t *mod_known;
extern int mod_numknown;
extern model_t *r_worldmodel;

void Mod_Init(void);
void Mod_InitPools(void);
void Mod_ModelPool_f(void);
void Mod_FreeAll(void);
void Mod_Free(model_t *mod);
model_t *Mod_ForName(const char *name, model_t *parent_model, qboolean crash);
void Mod_Modellist_f(void);
const byte *Mod_ClusterPVS(int cluster, const model_t *model);

/* Implementation bridges */
void Mod_LoadBrushModelImplementation(struct model_s *mod, void *buffer, int modfilelen);
void Mod_BeginRegistrationImplementation(const char *model);
qboolean Mod_HasFreeSpace(void);

/* Brush-model loaders (shared: r_bsp.c classic IBSP, r_mcbsp.c MCB1) */
qboolean Mod_LoadBrushModelMCBSP(struct model_s *mod, const char *name);
void Mod_SetParent(mnode_t *node, mnode_t *parent);

/* Lightmap geometry + registration (LM_* implemented per renderer) */
void LM_BuildPolygonFromSurface(struct model_s *currentmodel, msurface_t *fa);
void LM_BeginBuildingLightmaps(struct model_s *m);
void LM_CreateSurfaceLightmap(msurface_t *surf);
void LM_EndBuildingLightmaps(void);
void LM_PolyArenaBegin(size_t bytes);
uint32_t R_PolyHash(const struct model_s *mod);

/* Warped-surface subdivision (shared r_warp.c; PVR pvr_warp.c emits) */
void R_SubdivideSurface(struct model_s *loadmodel, msurface_t *fa);
void R_SubdividePolygon(int numverts, float *verts);
extern struct msurface_s *warpface;

/* Warp tessellation step (live-tunable subdivision size, default 64). */
extern cvar_t *r_subdivide_size;
/* Fan-origin rotation + ear-clip fallback for non-fan-valid rings
 * (r_lightmap.c builder): 1 = fix invalid fans (default), 0 = legacy. */
extern cvar_t *r_fanrotate;
/* Load-time fan -> strip rewrite of alias glcmds (fanstrip.c): 1 = convert
 * (default, identical triangles, ~1/3 fewer TA verts per fan), 0 = keep
 * legacy fans. Takes effect on map (re)load (models parse once). */
extern cvar_t *r_fanstrip;
#ifdef WITH_MCMD2
/* 1 = prefer cooked .mcmd2 over .md2 when present (default); 0 = MD2-only
 * runtime: skip the MCMD probe/load, so no MCMD slots/scratch get allocated.
 * Takes effect on map (re)load (models parse once). */
extern cvar_t *r_mcmd2;
#endif
/* Persistent model pools in low hunk (top-5 monsters + first-person
 * weapons). Enabled by default on PC for measurement; opt-in on DC until
 * its VRAM/hunk budget is validated. */
extern cvar_t *r_model_pool;
/* Hunk headroom for ear-clipped triangle polys (reserved per map load;
 * both brush loaders add this to their hunk estimate). */
#define LM_EARCLIP_SLACK (128 * 1024)
void LM_EarClipReset(void);

/* Renderer bridges for registration */
void R_BeginRegistration(const char *model);
struct model_s *R_RegisterModel(const char *name);
void R_EndRegistration(void);
void Mod_GetModelMemory(size_t *brush, size_t *alias, size_t *sprite);
void R_RebuildWorldLightmaps(struct model_s *mod);

/* Unified Dynamic Lighting */
extern int r_dlightframecount;
extern vec3_t lightspot;
extern struct cplane_s *lightplane;
void R_PushDlights(const struct model_s *model);
void R_MarkSurfaceLights(dlight_t *light, int bit, mnode_t *node, int lightframecount);
void R_LightPoint(const struct entity_s *currententity, vec3_t p, vec3_t color);
void R_SetCacheState(struct msurface_s *surf);
/* Animated-style rebuild gate (r_light.c, shared by the GL and PVR
 * dynamic-lightmap paths): true when a style moved past the
 * r_lightstyle_epsilon band since R_SetCacheState. */
qboolean LM_StyleMoved(const struct msurface_s *surf);
/* World lightdata storage format: true when loaded from an MCBSP whose
 * MCB_FLAG_LIGHT565 is set (2 B/luxel packed RGB565 LE); raw bench BSPs and
 * old containers keep RGB888 (3 B/luxel). Set by the model loaders. */
extern qboolean r_lightdata565;

/* Decode one lightdata luxel into 8-bit RGB. */
static inline void LM_DecodeLuxel(const byte *p, qboolean packed,
		int *r, int *g, int *b)
{
	if (packed)
	{
		unsigned int v = (unsigned int)p[0] |
			((unsigned int)p[1] << 8);
		unsigned int r5 = (v >> 11) & 31u;
		unsigned int g6 = (v >> 5) & 63u;
		unsigned int b5 = v & 31u;

		*r = (int)((r5 << 3) | (r5 >> 2));
		*g = (int)((g6 << 2) | (g6 >> 4));
		*b = (int)((b5 << 3) | (b5 >> 2));
	}
	else
	{
		*r = p[0];
		*g = p[1];
		*b = p[2];
	}
}

/* Shared lightmap baker (r_light.c, moved from gl_light.c). bytes selects the
 * output packing: 2 = RGB1555 (GL 16-bit atlas mode), 4 = RGBA (GL 32-bit
 * atlas mode and the PVR atlas build, which packs to RGB565 at upload). */
void R_BuildLightMap(struct msurface_s *surf, byte *dest, int stride, int bytes);

/* Shared skyline lightmap-atlas allocator (r_lmatlas.c, renderer-agnostic).
 * Packs w*h luxel rectangles into one bw*bh block; `allocated` is the
 * per-column high-water array (size bw). Historically duplicated per
 * renderer (GL LM_AllocBlock, PVR equivalents); both delegate here now. */
void R_LMAtlasReset(int *allocated, int bw);
qboolean R_LMAtlasAlloc(int *allocated, int bw, int bh, int w, int h, int *x, int *y);

/* Collects the lightmapped surfaces of a model sorted by luxel area,
 * largest first (better skyline packing: fewer atlases, less VRAM).
 * Fills out[] (capacity maxout) and returns the count. Callsites: the
 * bake loops in r_bsp/r_mcbsp and both R_RebuildWorldLightmaps. */
int R_LMSortLitSurfaces(struct model_s *mod, struct msurface_s **out, int maxout);

/* Shared single-write dynamic-lightmap block policy (r_lmdyn.c,
 * renderer-agnostic). Deferred renderers (GLdc) must write each dynamic
 * texture exactly once per frame; overflow surfaces fall back to their
 * static lightmap instead of flushing and reusing the block. */
void R_LMDynBegin(int *dyn_alloc, int bw);
qboolean R_LMDynPlace(struct msurface_s *surf, int *dyn_alloc, int bw, int bh);

/* World-dlight budget (shared). First-N lights feed the expensive world
 * path (atlas rebuild / per-vertex); entities + flashblend keep all lights.
 * Clamped 0..MAX_DLIGHTS. */
int R_DlightWorldLimit(void);

/* Dynamic-light distance cutoff (shared). Runtime version of DLIGHT_CUTOFF
 * (Q2DOS r_lightcutoff): surfaces/luxels past intensity - cutoff are
 * skipped. Guarded default keeps DLIGHT_CUTOFF when the cvar is NULL. */
float R_DlightCutoff(void);

/* Flashblend disc geometry shared by both renderers (r_flashblend):
 * fan of 16 segments, 17 rim vertices (last duplicates angle 0) + center.
 * All vertices lie on a sphere of radius intensity * R_DLIGHT_RADIUS_SCALE
 * around the light origin; center color = color * R_DLIGHT_CENTER_SCALE. */
#define R_DLIGHT_FAN_SEGS 16
#define R_DLIGHT_RADIUS_SCALE 0.35f
#define R_DLIGHT_CENTER_SCALE 51.0f
/* Interleaved cos/sin pairs for rim angles 0..SEGS, built once in managed
 * RAM (TAG_RENDERER). Returns NULL on allocation failure (caller falls
 * back to on-the-fly trig). */
const float *R_DlightFanTrig(void);

/* Per-frame dlight stats (reset in R_PushDlights, read with r_speeds 1). */
extern int r_dlight_marked;
extern int r_dlight_dynbuilds;

/* Shared brightness tables (r_light.c): texture intensity boost and minimum
 * light floor, historically GL-only (gl_image.c). Both renderers read the
 * same tables; GL keeps its exact behavior, PVR folds them into vertex
 * colors (it has no lightmap upload pass to bake them into). */
extern byte r_intensitytable[256];
extern byte r_minlighttable[256];
/* Combined LUT: pal_gammatable[r_minlighttable[v]]. Rebuilt only when
 * vid_gamma or r_minlight changes, so the hot light-packing paths pay a
 * single lookup per channel even when r_minlight != 0. */
extern byte r_lightpacktable[256];
extern void R_BuildIntensityTable(void);
extern void R_BuildMinlightTable(void);
extern void R_BuildLightPackTable(void);
/* Fold one 0..255 channel through the combined minlight + gamma LUT. */
extern byte R_LightPackGamma(int v);


/* screen size info */
extern refdef_t r_newrefdef;
extern image_t *r_notexture;
extern image_t *r_particletexture;
extern image_t *r_dlighttexture; /* 16x16 Q3-style inverse-square blob */
extern int r_viewcluster, r_viewcluster2, r_oldviewcluster, r_oldviewcluster2;
extern int r_framecount;
extern int r_visframecount;
extern cvar_t *r_modulate;

/* =========== Shared cvar declarations (r_cvar.c) =========== */

extern cvar_t *r_lefthand;
extern cvar_t *r_gunfov;
extern cvar_t *r_farsee;
extern cvar_t *r_fullbright;
extern cvar_t *r_fulldark;
extern cvar_t *r_drawentities;
extern cvar_t *r_drawworld;
extern cvar_t *r_novis;
extern cvar_t *r_lerpmodels;
extern cvar_t *r_speeds;
extern cvar_t *r_lightlevel;
extern cvar_t *r_mode;
extern cvar_t *r_lightmap;
extern cvar_t *r_cull;
extern cvar_t *r_fixsurfsky;
extern cvar_t *r_retexturing;
extern cvar_t *r_validation;
extern cvar_t *r_scale8bittextures;
extern cvar_t *r_vsync;
extern cvar_t *r_customwidth;
extern cvar_t *r_customheight;
extern cvar_t *r_palettedtexture;
extern cvar_t *r_texturemode;
extern cvar_t *vid_fullscreen;
extern cvar_t *vid_gamma;
extern cvar_t *vid_smooth;
extern cvar_t *r_lockpvs;
extern cvar_t *r_lightmap_format;

/* Renderer-shared cvars (GL + PVR): registered in r_cvar.c as r_* and
 * read directly by both builds. */
extern cvar_t *r_norefresh;
extern cvar_t *r_overbrightbits;
extern cvar_t *r_particle_min_size;
extern cvar_t *r_particle_max_size;
extern cvar_t *r_particle_size;
extern cvar_t *r_particle_att_a;
extern cvar_t *r_particle_att_b;
extern cvar_t *r_particle_att_c;
extern cvar_t *r_particle_square;
extern cvar_t *r_particle_method;
extern cvar_t *r_particle_quads;    /* GL: 1 = 6-vert quad (default), 0 = 3-vert triangle when compatible */
extern cvar_t *r_particle_centered; /* 1 = centre dot/square in quad and quad on particle origin */
extern cvar_t *r_particle_look;     /* 0 = classic 16x16 dot/square, 1 = soft round 32x32 */
extern cvar_t *r_intensity;
extern cvar_t *r_dynamic;
extern cvar_t *r_dlights_atlasmax; /* world-dlight budget for the atlas/vertex path */
extern cvar_t *r_dlights_surfsmax; /* dynamic-atlas rebuild budget per frame */
extern cvar_t *r_dlight_cutoff; /* runtime DLIGHT_CUTOFF (Q2DOS r_lightcutoff) */
extern cvar_t *r_dlight_fastcull; /* Q2P squared-distance cull instead of AABB */
extern cvar_t *r_dlight_q3_blend; /* Q3 blob blend: 0 = DST_COLOR,ONE, 1 = SRC_ALPHA,ONE global, 2 = por luz (additive: ONE,ONE) */
extern cvar_t *r_dlight_gain; /* master de intensidad del modo 1 (multiplica el alpha, 1 = igual que ONE,ONE) */
extern cvar_t *r_lightmap_saturation; /* jitlight desaturation (1 = off) */
extern cvar_t *r_lightstyle_epsilon; /* animated-style rebuild band over the baked value (0 = exact) */
extern cvar_t *r_polyblend;
extern cvar_t *r_flashblend;
extern cvar_t *r_glow;
extern cvar_t *r_glow_dist; /* 0 = off: record glow at any distance (default) */
extern cvar_t *r_glow_maxents; /* 0 = off: skip entity glow past this many glowing entities (default 16) */
extern cvar_t *r_alias_maxdist; /* 0 = off: skip far alias models while TA-hot (default 1200) */
extern cvar_t *r_item_lightpulse;
extern cvar_t *r_weaponlight;
extern cvar_t *r_minlight;
extern cvar_t *r_clear;
extern cvar_t *r_lerp_list;
extern cvar_t *r_2D_unfiltered;
extern cvar_t *r_videos_unfiltered;
extern cvar_t *r_ui_atlas;

/* Flare / lens cvars (r_cvar.c; used by both renderers) */
extern cvar_t *r_flare;
extern cvar_t *r_flare_intens;
extern cvar_t *r_flare_dist;
extern cvar_t *r_flare_variant;
extern cvar_t *r_lens;
extern cvar_t *r_lens_dist;
extern cvar_t *r_lens_intens;
extern cvar_t *r_lens_variant;

void R_RegisterShared(void);

/* Shared sky logic */
extern float skyrotate;
extern vec3_t skyaxis;
extern image_t *sky_images[6];
extern struct mtexinfo_s r_skytexinfo[6];
extern char *suf[6];
extern float sky_min, sky_max;
extern int sky_solid;
extern vec3_t sky_solid_color;

void R_SetSky(const char *name, float rotate, vec3_t axis);

/* Shared models func */
typedef struct image_s* (*findimage_t)(const char *name, imagetype_t type);
extern void *Mod_LoadMD2 (const char *mod_name, void *buffer, int modfilelen,
	vec3_t mins, vec3_t maxs, struct image_s **skins,
	findimage_t find_image, modtype_t *type);
#ifdef WITH_MCMD2
extern void *Mod_LoadMCMD2 (const char *mod_name, void *buffer, int modfilelen,
	vec3_t mins, vec3_t maxs, struct image_s **skins,
	findimage_t find_image, modtype_t *type, int *resident_out);
/* Phase-2 draw cache: leave decoded oldframe/frame in the model's slots. */
extern void MCMD_EnsureFrames (void *hdr, int oldframe, int frame);
#endif
extern void *Mod_LoadSP2 (const char *mod_name, void *buffer, int modfilelen,
	struct image_s **skins, findimage_t find_image, modtype_t *type);
/* Fan -> strip rewrite of an alias glcmd stream (fanstrip.c, r_fanstrip).
 * buf_end is one past the file image. Returns extra hunk bytes allocated
 * (0 = kept original / disabled). */
extern int Mod_ConvertFanStrips(dmdl_t *hdr, const byte *file_start, const byte *file_end, const char *mod_name);
extern int Mod_ReLoadSkins(struct image_s **skins, findimage_t find_image,
	void *extradata, modtype_t type);
extern void Mod_ResolveGlowSkins(struct image_s **glowskins, void *extradata,
	findimage_t find_image, modtype_t type);
/* Retry skins/glows that resolved NULL at registration (after old map
 * textures are freed by R_EndRegistration). */
extern void Mod_RetryMissingSkins(struct model_s *mod,
	findimage_t find_image);
extern struct image_s *GetSkyImage(const char *skyname, const char* surfname,
	qboolean palettedtexture, findimage_t find_image);
extern struct image_s *GetTexImage(const char *name, findimage_t find_image);
extern struct image_s *GetGlowImage(const char *name, imagetype_t type,
	findimage_t find_image);
extern struct image_s *R_FindPic(const char *name, findimage_t find_image);
extern void R_FloodFillSkin(byte *skin, int skinwidth, int skinheight, const uint32_t *table_8to24);
extern unsigned *R_Convert8to32(const byte *data, size_t width, size_t height, const unsigned *table_8to24);
extern struct image_s* R_LoadImage(const char *name, const char* namewe, const char *ext,
	imagetype_t type, qboolean r_retexturing, loadimage_t load_image);
extern void Mod_LoadNodes(const char *name, cplane_t *planes, int numplanes,
	mleaf_t *leafs, int numleafs, mnode_t **nodes, int *numnodes,
	const byte *mod_base, const lump_t *l, qboolean share_tree);
qboolean Mod_SharedBspTreeMatches(const char *name, int numnodes, int numleafs);
extern void Mod_LoadVertexes(const char *name, mvertex_t **vertexes, int *numvertexes,
	const byte *mod_base, const lump_t *l, int extra);
extern void Mod_LoadVisibility(dvis_t **vis, const byte *mod_base, const lump_t *l);
extern void Mod_LoadLighting(byte **lightdata, const byte *mod_base, const lump_t *l);
extern void Mod_LoadTexinfo(const char *name, mtexinfo_t **texinfo, int *numtexinfo,
	const byte *mod_base, const lump_t *l, findimage_t find_image,
	struct image_s *notexture, int extra, char **texnames_out);
extern void Mod_LoadEdges(const char *name, medge_t **edges, int *numedges,
	const byte *mod_base, const lump_t *l, int extra);
extern void Mod_LoadPlanes (const char *name, cplane_t **planes, int *numplanes,
	const byte *mod_base, const lump_t *l, int extra);
extern void Mod_LoadSurfedges (const char *name, int **surfedges, int *numsurfedges,
	const byte *mod_base, const lump_t *l, int extra);
extern int Mod_CalcLumpHunkSize(const lump_t *l, int inSize, int outSize, int extra);
extern mleaf_t *Mod_PointInLeaf(const vec3_t p, mnode_t *node);

/* Surface logic */
#define DLIGHT_CUTOFF 64

typedef void (*marksurfacelights_t)(dlight_t *light, int bit, mnode_t *node,
	int lightframecount);
extern void R_MarkLights(dlight_t *light, int bit, mnode_t *node, int lightframecount,
	marksurfacelights_t mark_surface_lights);
extern void R_MarkLightsEntity(const entity_t *ent, dlight_t *light, int bit,
	mnode_t *node, int lightframecount,
	marksurfacelights_t mark_surface_lights);
extern struct image_s *R_TextureAnimation(const entity_t *currententity,
	const mtexinfo_t *tex);
extern mtexinfo_t *R_TextureAnimationFrame(const mtexinfo_t *tex, int frame);
extern qboolean R_AreaVisible(const byte *areabits, mleaf_t *pleaf);

extern cvar_t *r_shadows;
extern cvar_t *r_shadow_alpha;
extern cvar_t *r_laser_2d;

/* Blob Shadows (r_shadows == 2) */
extern cvar_t *r_max_blob_shadows;
extern cvar_t *r_shadow_dist;
typedef struct {
	qboolean valid;
	vec3_t   origin;
	vec3_t   normal;
	float    alpha;
	float    angle;
	float    radius;
} blobshadow_t;

typedef void (*shadow_draw_quad_fn)(const blobshadow_t *shadow);

void R_DrawBlobShadows(shadow_draw_quad_fn draw_quad);
void R_CalcBlobShadow(const struct entity_s *ent, blobshadow_t *out);
extern qboolean R_CullBox(vec3_t mins, vec3_t maxs, cplane_t *frustum);
extern void R_SetFrustum(vec3_t vup, vec3_t vpn, vec3_t vright, vec3_t r_origin,
	float fov_x, float fov_y, cplane_t *frustum);

/* Shared world traversal (r_world.c). */
void R_MarkLeaves(void);
void R_RecursiveWorldNode(entity_t *currententity, mnode_t *node);
void R_AddSkySurface(msurface_t *fa);

/* Shared alias-model helpers (r_alias.c). */
#define NUMVERTEXNORMALS 162
#define SHADEDOT_QUANT 16
extern float r_avertexnormals[NUMVERTEXNORMALS][3];
extern float r_avertexnormal_dots[SHADEDOT_QUANT][256];
extern float shadelight[3];
extern float *shadedots;
extern vec3_t shadevector;
qboolean Mod_AliasHeaderValid(const dmdl_t *paliashdr);
void Mod_LogCorruptAlias(const char *name, const dmdl_t *paliashdr);
void R_LerpVerts(entity_t *currententity, int nverts, dtrivertx_t *v,
		 dtrivertx_t *ov, dtrivertx_t *verts, float *lerp,
		 float move[3], float frontv[3], float backv[3]);
/* bbox may be NULL when the caller does not need the world corners
 * (PVR passes NULL; GL passes the array only for gl_showbbox). */
qboolean R_CullAliasModel(const model_t *currentmodel, vec3_t bbox[8],
			  entity_t *e);

/* Common Warp/Turbulence logic (r_warp.c) */
#define WARP_CYCLE 256
extern float r_turbsin[WARP_CYCLE];
void R_InitWarpTables(void);
float R_GetTurbSin(int index, float amplitude);
/* Unlit liquid brightness (0..1) shared by both renderers: warp polys carry
 * no lightmap, so they render as texture * this flat gray. Normalized against
 * the video-menu brightness span (vid_gamma 0.1-2.0) so the whole slider
 * travel maps to 1/255..1 instead of saturating at 1.0. */
float R_WaterBrightness(void);

#endif /* SRC_CLIENT_REFRESH_REF_SHARED_H_ */
