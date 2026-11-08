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
 * Texture handling
 *
 * =======================================================================
 */

#include "header/local.h"

/* image_t management moved to r_image.c */
static int image_max = 0;

/* Low-level GL texture ID mapping */
static GLuint tex_map[MAX_GLTEXTURES];
static int tex_map_count = 0;

GLuint qGL_TextureID(int q2id)
{
	if (q2id >= 0 && q2id < MAX_GLTEXTURES)
	{
		if (tex_map[q2id] == 0)
		{
			glGenTextures(1, &tex_map[q2id]);
			tex_map_count++;
		}

		return tex_map[q2id];
	}

	return 0;
}

/*
 * Allocate a fresh texture ID slot from the q2id registry and create the
 * backing GL texture for it. Returns the q2id that the renderer's R_Bind()
 * resolves to the created texture, or 0 on failure.
 *
 * The Dreamcast refresh remaps every glBindTexture() through qGL_TextureID()
 * (see gl/header/local.h), so textures created externally with a raw
 * glGenTextures() id would be rebound to a different, empty texture on draw
 * (rendering white). LoadPVR/LoadDT must go through this registry instead.
 */
int
qGL_NewTextureID(void)
{
	/* Keep PVR/DT textures in the reserved low range so they can never
	 * collide with the lightmap (TEXNUM_LIGHTMAPS+) and image (TEXNUM_IMAGES+)
	 * ids that the renderer allocates from the same registry. */
	for (int i = 1; i < TEXNUM_LIGHTMAPS; i++)
	{
		if (tex_map[i] == 0)
		{
			qGL_TextureID(i);
			return i;
		}
	}

	return 0;
}

/*
 * Delete the texture backing a q2id and free its registry slot.
 */
void
qGL_ReleaseTextureID(int q2id)
{
	if (q2id > 0 && q2id < MAX_GLTEXTURES)
	{
		if (tex_map[q2id] != 0)
		{
			(glDeleteTextures)(1, &tex_map[q2id]);
			tex_map[q2id] = 0;
			tex_map_count--;
		}
	}
}

void qGL_DeleteTextures(GLsizei n, const GLuint *q2_ids)
{
	for (int i = 0; i < (int)n; i++)
	{
		int q2id = (int)q2_ids[i];
		if (q2id >= 0 && q2id < MAX_GLTEXTURES)
		{
			if (tex_map[q2id] != 0)
			{
				(glDeleteTextures)(1, &tex_map[q2id]);
				tex_map[q2id] = 0;
				tex_map_count--;
			}
		}
	}
}

void qGL_ClearTextureMap(void)
{
	Com_Printf("qGL_ClearTextureMap: Cleaning up %d textures\n", tex_map_count);
	for (int i = 0; i < MAX_GLTEXTURES; i++)
	{
		if (tex_map[i] != 0)
		{
			(glDeleteTextures)(1, &tex_map[i]);
			tex_map[i] = 0;
		}
	}
	tex_map_count = 0;
}

extern qboolean scrap_dirty;
extern byte *scrap_texels;

#include "../../../common/header/shared.h"
#include "../display/metrics_vram.h"

/* Shared brightness tables (refresh/r_light.c). The old file-local
 * intensitytable[]/minlight[] moved there as r_intensitytable[] /
 * r_minlighttable[] so PVR reads identical values. */

qboolean R_Upload8(byte *data, int width, int height,
		qboolean mipmap, qboolean is_sky, imagetype_t type, const uint32_t *palette);
static qboolean R_Upload32(unsigned *data, int width, int height, qboolean mipmap, imagetype_t type);

/*
 * Dreamcast: Power of Two Helper
 */
int NextPOT(int v) {
	if (v <= 0) return 1;
	v--;
	v |= v >> 1; v |= v >> 2; v |= v >> 4; v |= v >> 8; v |= v >> 16;
	v++;
	return v;
}

/* The PVR2 cannot sample a texture whose dimension is smaller than 8 texels;
 * GLdc refuses such uploads (they are treated as NPOT/strided and rejected).
 * Clamp every texture and mip level to this floor on the Dreamcast so we never
 * hand GLdc a sub-8x8 image. On PC the floor is 1 (no such restriction). */
#ifdef PLATFORM_DC
#define DC_MIN_TEX_SIZE 8
#else
#define DC_MIN_TEX_SIZE 1
#endif

#define Q2_GL_SOLID_FORMAT GL_RGB
#define Q2_GL_ALPHA_FORMAT GL_RGBA

#define DEFAULT_SOLID_FORMAT GL_RGB

#ifdef DC_GLDC
int gl_tex_solid_format = GL_RGBA;
#else
int gl_tex_solid_format = DEFAULT_SOLID_FORMAT;
#endif
int gl_tex_alpha_format = GL_RGBA;

int gl_filter_min = GL_LINEAR_MIPMAP_NEAREST;
int gl_filter_max = GL_LINEAR;

typedef struct
{
	char *name;
	int minimize, maximize;
} glmode_t;

glmode_t modes[] = {
	{"GL_NEAREST", GL_NEAREST, GL_NEAREST},
	{"GL_LINEAR", GL_LINEAR, GL_LINEAR},
	{"GL_NEAREST_MIPMAP_NEAREST", GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST},
	{"GL_LINEAR_MIPMAP_NEAREST", GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR},
	{"GL_NEAREST_MIPMAP_LINEAR", GL_NEAREST_MIPMAP_LINEAR, GL_NEAREST},
	{"GL_LINEAR_MIPMAP_LINEAR", GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR}
};

#define NUM_GL_MODES ARRLEN(modes)

typedef struct
{
	char *name;
	int mode;
} gltmode_t;

gltmode_t gl_alpha_modes[] = {
	{"default", GL_RGBA},
	{"GL_RGBA", GL_RGBA},
	{"GL_RGBA8", GL_RGBA8},
	{"GL_RGB5_A1", GL_RGB5_A1},
	{"GL_RGBA4", GL_RGBA4},
	{"GL_RGBA2", GL_RGBA2},
};

gltmode_t gl_solid_modes[] = {
	{"default", DEFAULT_SOLID_FORMAT},
	{"GL_RGB", GL_RGB},
	{"GL_RGB8", GL_RGB8},
	{"GL_RGB5", GL_RGB5},
	{"GL_RGB4", GL_RGB4},
	{"GL_R3_G3_B2", GL_R3_G3_B2},
};

#undef DEFAULT_SOLID_FORMAT

#define NUM_GL_ALPHA_MODES ARRLEN(gl_alpha_modes)
#define NUM_GL_SOLID_MODES ARRLEN(gl_solid_modes)

static int upload_width, upload_height;
static qboolean uploaded_paletted;
static float uploaded_scale_u, uploaded_scale_v;
int gl_raw_texnum;

void
R_SetTexturePalette(const uint32_t *palette)
{
	if (gl_config.palettedtexture && palette)
	{
		glColorTableEXT(GL_SHARED_TEXTURE_PALETTE_EXT, GL_RGBA8,
				256, GL_RGBA, GL_UNSIGNED_BYTE, palette);
	}
}

/**
 * Used for custom (e.g. WAL local) palettes that need gamma application 
 * before being sent to GL.
 */
static void
R_SetTexturePaletteInternal(GLenum target, const void *palette, qboolean is_rgba)
{
	if (!gl_config.palettedtexture || !palette)
		return;

	uint32_t temptable[256];
	int i;

	if (is_rgba)
	{
		const byte *rgba = (const byte *)palette;
		for (i = 0; i < 256; i++)
		{
			byte r = pal_gammatable[rgba[i * 4 + 0]];
			byte g = pal_gammatable[rgba[i * 4 + 1]];
			byte b = pal_gammatable[rgba[i * 4 + 2]];
			byte a = rgba[i * 4 + 3];

			temptable[i] = (uint32_t)((a << 24) | (b << 16) | (g << 8) | r);
		}
	}
	else
	{
		const byte *rgb = (const byte *)palette;
		for (i = 0; i < 256; i++)
		{
			byte r = pal_gammatable[rgb[i * 3 + 0]];
			byte g = pal_gammatable[rgb[i * 3 + 1]];
			byte b = pal_gammatable[rgb[i * 3 + 2]];
			byte a = (i == 255) ? 0 : 255;

			temptable[i] = (uint32_t)((a << 24) | (b << 16) | (g << 8) | r);
		}
	}

#ifdef PLATFORM_PC
	// glColorTableEXT is a no-op on PC; need to silence "set but not used"
	(void)temptable;
#endif

	glColorTableEXT(target, GL_RGBA8, 256, GL_RGBA, GL_UNSIGNED_BYTE, temptable);
}

void
R_Scale8(const byte *in, int width, int height, byte *out, int out_width, int out_height)
{
	for (int y = 0; y < out_height; y++)
	{
		int src_y = y * height / out_height;
		for (int x = 0; x < out_width; x++)
		{
			int src_x = x * width / out_width;
			out[y * out_width + x] = in[src_y * width + src_x];
		}
	}
}

static void
R_MipMap8(byte *in, int width, int height)
{
	int i, j;
	byte *out = in;
	int w_steps = width / 2;
	int h_steps = height / 2;
	
	if (w_steps < 1) w_steps = 1;
	if (h_steps < 1) h_steps = 1;

	for (i = 0; i < h_steps; i++)
	{
		for (j = 0; j < w_steps; j++)
		{
			// Pick one pixel. For 1D textures, indices must be clamped.
			int src_y = (height > 1) ? i * 2 : 0;
			int src_x = (width > 1) ? j * 2 : 0;
			out[i * w_steps + j] = in[src_y * width + src_x];
		}
	}
}

void
R_SelectTexture(GLenum texture)
{
	if (!gl_config.multitexture || gl_state.currenttarget == texture)
	{
		return;
	}

	gl_state.currenttmu = texture - GL_TEXTURE0;
	gl_state.currenttarget = texture;

	glActiveTexture(texture);
	glClientActiveTexture(texture);
}

void
R_TexEnv(GLenum mode)
{
	if (mode != gl_state.texenv_lastmodes[gl_state.currenttmu])
	{
		glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, mode);
		gl_state.texenv_lastmodes[gl_state.currenttmu] = mode;
	}
}

qboolean
R_Bind(int texnum)
{
	extern image_t *draw_chars;

	if (gl_nobind && gl_nobind->value && draw_chars) /* performance evaluation option */
	{
		texnum = draw_chars->texnum;
	}

	if (gl_state.currenttmu < 0 || gl_state.currenttmu >= MAX_TEXTURE_UNITS)
	{
		return false;
	}

	if (gl_state.currenttextures[gl_state.currenttmu] == texnum)
	{
		return false;
	}

	fflush(stdout);
	fflush(stderr);
	gl_state.currenttextures[gl_state.currenttmu] = texnum;

	glBindTexture(GL_TEXTURE_2D, texnum);
	fflush(stdout);
	return true;
}

void
R_MBind(GLenum target, int texnum)
{
	const int tmu = target - GL_TEXTURE0;

	if (target != gl_state.currenttarget)
	{
		R_SelectTexture(target);
	}

	if (gl_state.currenttextures[tmu] == texnum)
	{
		return;
	}

	R_Bind(texnum);
}

void
R_EnableMultitexture(qboolean enable)
{
	if (!gl_config.multitexture || enable == gl_state.multitexture_active)
	{
		return;	// current state is the right one
	}

	gl_state.multitexture_active = enable;
	R_SelectTexture(GL_TEXTURE1);

	if (enable && !r_fullbright->value)
	{
		glEnable(GL_TEXTURE_2D);

		if (r_lightmap->value)
		{
			R_TexEnv(GL_REPLACE);
		}
		else
		{
			R_TexEnv(GL_MODULATE);
		}
	}
	else	// disable multitexturing
	{
		glDisable(GL_TEXTURE_2D);
		R_TexEnv(GL_REPLACE);
	}

	R_SelectTexture(GL_TEXTURE0);
	R_TexEnv(GL_REPLACE);
}


void
R_TextureMode(const char *string)
{
	int i;
	image_t *glt;

	for (i = 0; i < NUM_GL_MODES; i++)
	{
		if (!Q_stricmp(modes[i].name, string))
		{
			break;
		}
	}

	if (i == NUM_GL_MODES)
	{
		Com_Printf("bad filter name\n");
		return;
	}

	gl_filter_min = modes[i].minimize;
	gl_filter_max = modes[i].maximize;

	/* Clamp anisotropy to the driver's maximum, but never force the cvar
	   to 0. Anisotropic support is checked where textures are uploaded
	   (R_Upload8/32), so zeroing r_anisotropic here just because the
	   extension check or the cvar is momentarily unavailable would
	   silently reset the user's archived setting on vid_restart. */
	if (gl_config.anisotropic && gl_anisotropic
		&& gl_config.max_anisotropy > 0
		&& gl_anisotropic->value > gl_config.max_anisotropy)
	{
		Cvar_SetValue("r_anisotropic", gl_config.max_anisotropy);
	}

	const char* nolerplist = (gl_nolerp_list) ? gl_nolerp_list->string : "";
	const char* lerplist = (r_lerp_list) ? r_lerp_list->string : "";
	qboolean unfiltered2D = (r_2D_unfiltered) ? (r_2D_unfiltered->value != 0) : false;

	if (numgltextures > MAX_GLTEXTURES) {
		Sys_DebugPrintf("WARNING: R_TextureMode: numgltextures (%d) exceeds MAX_GLTEXTURES!\n", numgltextures);
		numgltextures = MAX_GLTEXTURES;
	}

	/* Also update DDS textures loaded through LoadDDS (r_images[]) */
	{
		int ri;
		for (ri = 0; ri < numr_images; ri++)
		{
			image_t *img = &r_images[ri];
			if (img->registration_sequence <= 0) continue;
			if (img->fmt != FMT_DDS) continue;
			if (!R_Bind(img->texnum)) continue;

			if (img->mip_levels > 1 && img->type != it_pic && img->type != it_sky)
			{
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_min);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter_max);

				if (gl_config.anisotropic && gl_anisotropic && gl_anisotropic->value)
				{
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT,
							Q_max(gl_anisotropic->value, 1.f));
				}
				else
				{
					/* Explicitly reset to 1 so lowering r_anisotropic to 0
					   takes effect immediately (the GL state is not undone
					   on its own). */
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 1);
				}
			}
			else
			{
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_max);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter_max);

				/* No mipmaps: anisotropy is meaningless here (it only
				   affects mipmap sampling) and some drivers misrender
				   mip-less DXT (e.g. the 32x32 blob skin) once it is set.
				   Force 1 like the non-DDS path below, which only applies
				   anisotropy inside its mipmapped branch. */
				if (gl_config.anisotropic)
				{
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 1);
				}
			}
		}
	}

	/* change all the existing mipmap texture objects */
	for (i = 0, glt = gltextures; i < numgltextures; i++, glt++)
	{
		qboolean nolerp = false;

		if (unfiltered2D && glt->type == it_pic)
		{
			nolerp = (lerplist == NULL) || (strstr(lerplist, glt->name) == NULL);
		}
		else if(nolerplist != NULL && glt->name[0] != 0 && strstr(nolerplist, glt->name) != NULL)
		{
			nolerp = true;
		}

		if ( !R_Bind(glt->texnum) )
		{
			continue;
		}

		/* VQ (PVR) textures are uploaded as level-0-only: GLdc would force
		 * mipmap sampling on a mipmap-filtered compressed texture, but the
		 * file's mip data does not match the hardware mip offsets, so treat
		 * them like non-mip textures (GL_LINEAR). Same for FMT_RAW
		 * (stride uploads without mip chain) and mip-less DDS (a DXT
		 * without mipmaps is complete only with non-mip filters; a
		 * mipmap MIN_FILTER plus anisotropy misrenders it on strict
		 * drivers -- e.g. the 32x32 blob skin. The DDS loop above
		 * already forces aniso 1 for those). */
		if ((glt->type != it_pic) && (glt->type != it_sky) && (glt->fmt != FMT_VQ) && (glt->fmt != FMT_RAW) &&
			(glt->fmt != FMT_DDS || glt->mip_levels > 1)) /* mipmapped texture */
		{
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_min);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter_max);

			if (gl_config.anisotropic && gl_anisotropic && gl_anisotropic->value)
			{
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT,
						Q_max(gl_anisotropic->value, 1.f));
			}
			else
			{
				/* Explicitly reset to 1 so lowering r_anisotropic to 0
				   takes effect immediately (the GL state is not undone
				   on its own). */
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 1);
			}
		}
		else /* texture has no mipmaps */
		{
			if (nolerp)
			{
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			}
			else
			{
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_max);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter_max);
			}
		}
	}
}

void
R_TextureAlphaMode(const char *string)
{
	int i;

	for (i = 0; i < NUM_GL_ALPHA_MODES; i++)
	{
		if (!Q_stricmp(gl_alpha_modes[i].name, string))
		{
			break;
		}
	}

	if (i == NUM_GL_ALPHA_MODES)
	{
		Com_Printf("bad alpha texture mode name\n");
		return;
	}

	gl_tex_alpha_format = gl_alpha_modes[i].mode;
}

void
R_TextureSolidMode(const char *string)
{
	int i;

	for (i = 0; i < NUM_GL_SOLID_MODES; i++)
	{
		if (!Q_stricmp(gl_solid_modes[i].name, string))
		{
			break;
		}
	}

	if (i == NUM_GL_SOLID_MODES)
	{
		Com_Printf("bad solid texture mode name\n");
		return;
	}

	gl_tex_solid_format = gl_solid_modes[i].mode;
}

/* R_ImageList_f is now provided by r_image.c */

/*
 * Scale up the pixel values in a
 * texture to increase the
 * lighting range
 */
static void
R_LightScaleTexture(unsigned *in, int inwidth,
		int inheight, qboolean only_gamma)
{
	static int log_count = 0;
	if (log_count < 10) {
		Com_DPrintf("R_LightScaleTexture: size %dx%d, only_gamma=%d\n", inwidth, inheight, only_gamma);
		log_count++;
	}

	if (only_gamma)
	{
		int i, c;
		byte *p;

		p = (byte *)in;

		c = inwidth * inheight;

		for (i = 0; i < c; i++, p += 4)
		{
			p[0] = pal_gammatable[p[0]];
			p[1] = pal_gammatable[p[1]];
			p[2] = pal_gammatable[p[2]];
		}
	}
	else
	{
		int i, c;
		byte *p;

		p = (byte *)in;

		c = inwidth * inheight;

		for (i = 0; i < c; i++, p += 4)
		{
			p[0] = pal_gammatable[r_intensitytable[p[0]]];
			p[1] = pal_gammatable[r_intensitytable[p[1]]];
			p[2] = pal_gammatable[r_intensitytable[p[2]]];
		}
	}
}

/*
 * Operates in place, quartering the size of the texture
 */
static void
R_MipMap(byte *in, int width, int height)
{
	int i, j;
	byte *out;

	width <<= 2;
	height >>= 1;
	out = in;

	for (i = 0; i < height; i++, in += width)
	{
		for (j = 0; j < width; j += 8, out += 4, in += 8)
		{
			out[0] = (in[0] + in[4] + in[width + 0] + in[width + 4]) >> 2;
			out[1] = (in[1] + in[5] + in[width + 1] + in[width + 5]) >> 2;
			out[2] = (in[2] + in[6] + in[width + 2] + in[width + 6]) >> 2;
			out[3] = (in[3] + in[7] + in[width + 3] + in[width + 7]) >> 2;
		}
	}
}

/*
 * Returns has_alpha
 */
static void
R_BuildPalettedTexture(byte *paletted_texture, byte *scaled,
		int scaled_width, int scaled_height)
{
	int i;
	static int log_count = 0;

	if (log_count < 10) {
		Com_Printf("R_BuildPalettedTexture: scaled_width=%d, scaled_height=%d\n", scaled_width, scaled_height);
		log_count++;
	}

	for (i = 0; i < scaled_width * scaled_height; i++)
	{
		unsigned int r, g, b, c;

		r = (scaled[0] >> 3) & 31;
		g = (scaled[1] >> 2) & 63;
		b = (scaled[2] >> 3) & 31;

		c = r | (g << 5) | (b << 11);

		paletted_texture[i] = gl_state.d_16to8table[c];

		scaled += 4;
	}
}

static qboolean
R_Upload32Native(unsigned *data, int width, int height, qboolean mipmap, imagetype_t type)
{
	// This is for GL 2.x so no palettes, no scaling, no messing around with the data here. :)
	int samples;
	int i, c;
	byte *scan;
	int comp;

	c = width * height;
	scan = ((byte *)data) + 3;
	samples = Q2_GL_SOLID_FORMAT;
	comp = gl_tex_solid_format;
	upload_width = width;
	upload_height = height;

	qboolean only_gamma = !mipmap || (type == it_sprite);
	R_LightScaleTexture(data, upload_width, upload_height, only_gamma);

	for (i = 0; i < c; i++, scan += 4)
	{
		if (*scan != 255)
		{
			samples = Q2_GL_ALPHA_FORMAT;
			comp = gl_tex_alpha_format;
			break;
		}
	}
	glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, mipmap);
	glTexImage2D(GL_TEXTURE_2D, 0, comp, width,
			height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
			data);
	glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, false);
	return samples == Q2_GL_ALPHA_FORMAT;
}


static qboolean
R_Upload32Soft(unsigned *data, int width, int height, qboolean mipmap, imagetype_t type)
{
	int samples;
	unsigned *scaled;
	byte *paletted_texture;
	int scaled_width, scaled_height;
	int i, c;
	byte *scan;
	int comp;
	samples = 0;

	Com_Printf(" - Allocating scaled and paletted buffers (512K/128K)\n");
	scaled = Z_TagMalloc(MEM_KB(512), TAG_RENDER_TEMP);
	if (!scaled) { Com_Printf("ERROR: Failed to alloc scaled buffer\n"); return false; }
	paletted_texture = Z_TagMalloc(MEM_KB(128), TAG_RENDER_TEMP);
	if (!paletted_texture) { Com_Printf("ERROR: Failed to alloc paletted_texture buffer\n"); Z_Free(scaled); return false; }

	uploaded_paletted = false;

	Com_Printf(" - Checking CVars (down=%p, pic=%p, pal=%p)\n", gl_round_down, gl_picmip, r_palettedtexture);
	if (!gl_round_down || !gl_picmip || !r_palettedtexture)
	{
		Com_Printf("ERROR: R_Upload32Soft: CVars not initialized!\n");
		goto done;
	}

	Com_Printf(" - Calculating dimensions\n");
	scaled_width = NextPow2(width);

	if (gl_round_down->value && (scaled_width > width) && mipmap)
	{
		scaled_width >>= 1;
	}

	scaled_height = NextPow2(height);

	if (gl_round_down->value && (scaled_height > height) && mipmap)
	{
		scaled_height >>= 1;
	}

	/* let people sample down the world textures for speed */
	if (mipmap)
	{
		scaled_width >>= (int)gl_picmip->value;
		scaled_height >>= (int)gl_picmip->value;
	}

	/* don't ever bother with >256 textures */
	if (scaled_width > 256)
	{
		scaled_width = 256;
	}

	if (scaled_height > 256)
	{
		scaled_height = 256;
	}

	if (scaled_width < DC_MIN_TEX_SIZE)
	{
		scaled_width = DC_MIN_TEX_SIZE;
	}

	if (scaled_height < DC_MIN_TEX_SIZE)
	{
		scaled_height = DC_MIN_TEX_SIZE;
	}

	upload_width = scaled_width;
	upload_height = scaled_height;

	Com_Printf("R_Upload32Soft: Original %dx%d, Internal %dx%d (mipmap: %d)\n", width, height, scaled_width, scaled_height, mipmap);

	if (scaled_width * scaled_height > MEM_KB(64))
	{
		// this can't really happen (because they're clamped to 256 above), but whatever
		Com_Error(ERR_DROP, "%s: too big", __func__);
	}

	/* scan the texture for any non-255 alpha */
	c = width * height;
	scan = ((byte *)data) + 3;
	samples = Q2_GL_SOLID_FORMAT;
	comp = gl_tex_solid_format;

	Com_Printf(" - Scanning for alpha (c=%d, p=%p)\n", c, data);
	for (i = 0; i < c; i++, scan += 4)
	{
		if (*scan != 255)
		{
			samples = Q2_GL_ALPHA_FORMAT;
			comp = gl_tex_alpha_format;
			break;
		}
	}
	Com_Printf(" - Alpha scan result: %d (comp=0x%x)\n", samples, comp);

	if ((scaled_width == width) && (scaled_height == height))
	{
		if (!mipmap)
		{
			if (gl_config.palettedtexture && (samples == Q2_GL_SOLID_FORMAT))
			{
				uploaded_paletted = true;
				R_BuildPalettedTexture(paletted_texture, (unsigned char *)data,
						scaled_width, scaled_height);
				Com_Printf(" - glTexImage2D (8-bit, non-mipmap)\n");
				glTexImage2D(GL_TEXTURE_2D, 0, GL_COLOR_INDEX8_EXT,
						scaled_width, scaled_height, 0, GL_COLOR_INDEX,
						GL_UNSIGNED_BYTE, paletted_texture);
			}
			else
			{
				Com_Printf(" - glTexImage2D (32-bit, non-mipmap)\n");
				glTexImage2D(GL_TEXTURE_2D, 0, comp, scaled_width,
						scaled_height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
						data);
			}

			goto done;
		}

		Com_Printf(" - Copying to scaled buffer\n");
		Mem_Copy(scaled, data, width * height * 4);
	}
	else
	{
		Com_Printf(" - Calling R_GenericResize\n");
		R_GenericResize((byte *)data, width, height,
				  (byte *)scaled, scaled_width, scaled_height, 4);
	}

	Com_Printf(" - Applying LightScale\n");
	qboolean only_gamma = !mipmap || (type == it_sprite);
	R_LightScaleTexture(scaled, scaled_width, scaled_height, only_gamma);

	if (gl_config.palettedtexture && (samples == Q2_GL_SOLID_FORMAT))
	{
		uploaded_paletted = true;
		Com_Printf(" - Building Paletted Texture\n");
		R_BuildPalettedTexture(paletted_texture, (unsigned char *)scaled,
				scaled_width, scaled_height);
		Com_Printf(" - glTexImage2D (8-bit)\n");
		glTexImage2D(GL_TEXTURE_2D, 0, GL_COLOR_INDEX8_EXT,
				scaled_width, scaled_height, 0, GL_COLOR_INDEX,
				GL_UNSIGNED_BYTE, paletted_texture);
	}
	else
	{
		Com_Printf(" - START glTexImage2D (miplevel 0, %dx%d)\n", scaled_width, scaled_height);
		if (samples == Q2_GL_SOLID_FORMAT) {
			byte *p = (byte *)scaled;
			Com_Printf("   Sample pixels [0]: %02x %02x %02x %02x\n", p[0], p[1], p[2], p[3]);
		}
		glTexImage2D(GL_TEXTURE_2D, 0, comp, scaled_width,
				scaled_height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
				scaled);
		Com_Printf(" - END glTexImage2D (miplevel 0)\n");
	}

	if (mipmap)
	{
		int miplevel = 0;
		while (scaled_width > DC_MIN_TEX_SIZE || scaled_height > DC_MIN_TEX_SIZE)
		{
			R_MipMap((byte *)scaled, scaled_width, scaled_height);
			scaled_width >>= 1;
			scaled_height >>= 1;

			if (scaled_width < DC_MIN_TEX_SIZE) scaled_width = DC_MIN_TEX_SIZE;
			if (scaled_height < DC_MIN_TEX_SIZE) scaled_height = DC_MIN_TEX_SIZE;
			miplevel++;

			if (gl_config.palettedtexture && (samples == Q2_GL_SOLID_FORMAT))
			{
				R_BuildPalettedTexture(paletted_texture, (unsigned char *)scaled,
						scaled_width, scaled_height);
				glTexImage2D(GL_TEXTURE_2D, miplevel, GL_COLOR_INDEX8_EXT,
						scaled_width, scaled_height, 0, GL_COLOR_INDEX,
						GL_UNSIGNED_BYTE, paletted_texture);
			}
			else
			{
				glTexImage2D(GL_TEXTURE_2D, miplevel, comp, scaled_width,
						scaled_height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
						scaled);
			}
		}
	}

done:

	Z_Free(scaled);
	Z_Free(paletted_texture);

	return samples == Q2_GL_ALPHA_FORMAT;
}

static qboolean
R_Upload32(unsigned *data, int width, int height, qboolean mipmap, imagetype_t type)
{
	qboolean res;

	if (gl_config.npottextures)
	{
		res = R_Upload32Native(data, width, height, mipmap, type);
	}
	else
	{
		res = R_Upload32Soft(data, width, height, mipmap, type);
	}

	if (mipmap)
	{
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_min);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter_max);
	}
	else
	{
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_max);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter_max);
	}

	if (mipmap && gl_config.anisotropic && gl_anisotropic->value)
	{
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT,
				Q_max(gl_anisotropic->value, 1.f));
	}
	return res;
}


/*
 * Returns has_alpha
 */
qboolean
R_Upload8(byte *data, int width, int height, qboolean mipmap, qboolean is_sky, imagetype_t type, const uint32_t *palette)
{
	int s = width * height;
	qboolean has_alpha = false;
	int scaled_width = width;
	int scaled_height = height;
	byte *temp_data = NULL;

	uploaded_scale_u = 1.0f;
	uploaded_scale_v = 1.0f;
	if (type == it_pic)
	{
		scaled_width = NextPOT(width);
		scaled_height = NextPOT(height);
		if (scaled_width < DC_MIN_TEX_SIZE) scaled_width = DC_MIN_TEX_SIZE;
		if (scaled_height < DC_MIN_TEX_SIZE) scaled_height = DC_MIN_TEX_SIZE;

#ifdef PLATFORM_PC
		// -----------------------------------------------------------------
		// PC PATH: High-quality RGBA8888
		// -----------------------------------------------------------------
		uint32_t *rgba8888 = (uint32_t *)Z_TagMalloc(scaled_width * scaled_height * 4, TAG_TEMP);
		if (!rgba8888) {
			goto paletted_path;
		}

		for (int y = 0; y < height; y++)
		{
			for (int x = 0; x < width; x++)
			{
				int idx = data[y * width + x];
				uint32_t color;
				if (palette) color = palette[idx];
				else color = pal_base[idx];
				
				byte r = (idx == 255) ? 0 : (color >> 0) & 0xFF;
				byte g = (idx == 255) ? 0 : (color >> 8) & 0xFF;
				byte b = (idx == 255) ? 0 : (color >> 16) & 0xFF;
				byte a = (idx == 255) ? 0 : 255;

				if (a == 0) has_alpha = true;
				rgba8888[y * scaled_width + x] = (a << 24) | (b << 16) | (g << 8) | r;
			}
		}

		uploaded_scale_u = (float)width / (float)scaled_width;
		uploaded_scale_v = (float)height / (float)scaled_height;
		upload_width = scaled_width;
		upload_height = scaled_height;
		uploaded_paletted = false;

		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, scaled_width, scaled_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba8888);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

		Z_Free(rgba8888);
		return has_alpha;
#else
		// -----------------------------------------------------------------
		// DREAMCAST PATH: Safe RGBA8888 (Standard)
		// Highest compatibility, uses more VRAM but ensures correct colors.
		// -----------------------------------------------------------------
		// DREAMCAST PATH: RGBA4444 (As seen in recovery branch)
		// -----------------------------------------------------------------
		unsigned short *rgba4444 = (unsigned short *)Z_TagMalloc(scaled_width * scaled_height * 2, TAG_TEMP);
		if (!rgba4444) {
			return false;
		}

		// UV scaling for padded textures
		if (width == scaled_width && height == scaled_height) {
			uploaded_scale_u = 1.0f;
			uploaded_scale_v = 1.0f;
		} else {
			uploaded_scale_u = (float)width / (float)scaled_width;
			uploaded_scale_v = (float)height / (float)scaled_height;
		}

		upload_width = scaled_width;
		upload_height = scaled_height;
		uploaded_paletted = false;

		for (int y = 0; y < height; y++)
		{
			for (int x = 0; x < width; x++)
			{
				int idx = data[y * width + x];
				uint32_t color;
				if (palette) color = palette[idx];
				else if (pal_current_rgba[1] != 0 || pal_current_rgba[255] != 0) color = pal_current_rgba[idx];
				else color = pal_base[idx];
				
				byte r = (color >> 0) & 0xFF;
				byte g = (color >> 8) & 0xFF;
				byte b = (color >> 16) & 0xFF;
				byte a = (idx == 255) ? 0 : 255;

				if (a == 0) has_alpha = true;

				// RGBA4444 (Standard GL order)
				rgba4444[y * scaled_width + x] = 
					((r >> 4) << 12) | ((g >> 4) << 8) | ((b >> 4) << 4) | (a >> 4);
			}
		}

		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA4, scaled_width, scaled_height, 0, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, rgba4444);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

		Z_Free(rgba4444);
		return has_alpha;
#endif
	}


#ifdef PLATFORM_PC
paletted_path:
#endif

	if (gl_config.palettedtexture)
	{
		if (!data)
		{
			Com_Printf("%s: NULL data\n", __func__);
			return false;
		}

#ifdef PLATFORM_DC
		// Dreamcast: Ensure a palette is ALWAYS set for paletted textures.
		const uint32_t *active_palette = palette ? palette : pal_current_rgba;
		R_SetTexturePaletteInternal(GL_TEXTURE_2D, active_palette, true);
#else
		if (palette)
		{
			R_SetTexturePaletteInternal(GL_TEXTURE_2D, palette, true);
		}
#endif

		// determine if it has alpha (index 255 is transparent in Quake 2)
		for (int i = 0; i < s; i++)
		{
			if (data[i] == 255)
			{
				has_alpha = true;
				break;
			}
		}

		if (!gl_config.npottextures)
		{
			scaled_width = NextPOT(width);
			scaled_height = NextPOT(height);
			if (scaled_width < DC_MIN_TEX_SIZE) scaled_width = DC_MIN_TEX_SIZE;
			if (scaled_height < DC_MIN_TEX_SIZE) scaled_height = DC_MIN_TEX_SIZE;
		}

		if (scaled_width != width || scaled_height != height)
		{
			temp_data = (byte *)Z_TagMalloc(scaled_width * scaled_height, TAG_TEMP);

			if (type == it_skin)
			{
				// -------------------------------------------------------------
				// SKIN PATH: Paletted + Padding + UV Trick
				// Best for Models: save 50% VRAM and maintain nitidez.
				// -------------------------------------------------------------
				Com_Printf(" - Upload8 PADDING: %dx%d -> %dx%d (it_skin)\n", width, height, scaled_width, scaled_height);
				Mem_Zero(temp_data, scaled_width * scaled_height);
				for (int y = 0; y < height; y++)
				{
					Mem_Copy(temp_data + (y * scaled_width), data + (y * width), width);
				}
				uploaded_scale_u = (float)width / (float)scaled_width;
				uploaded_scale_v = (float)height / (float)scaled_height;
			}
			else
			{
				// -------------------------------------------------------------
				// WORLD/SKY PATH: Paletted + Scaling
				// Best for Walls: maintains perfect tiling.
				// -------------------------------------------------------------
				Com_Printf(" - Upload8 SCALING: %dx%d -> %dx%d (type=%d)\n", width, height, scaled_width, scaled_height, type);
				R_Scale8(data, width, height, temp_data, scaled_width, scaled_height);
			}

			data = temp_data;
			s = scaled_width * scaled_height;
		}

		upload_width = scaled_width;
		upload_height = scaled_height;
		uploaded_paletted = true;

		if (mipmap)
		{
			int m_width = scaled_width;
			int m_height = scaled_height;
			int m_level = 0;
			byte *m_data = (byte *)Z_TagMalloc(s, TAG_TEMP);
			Mem_Copy(m_data, data, s);

			glTexImage2D(GL_TEXTURE_2D, 0, GL_COLOR_INDEX8_EXT,
					m_width, m_height, 0, GL_COLOR_INDEX, GL_UNSIGNED_BYTE,
					m_data);

			while (m_width > DC_MIN_TEX_SIZE || m_height > DC_MIN_TEX_SIZE)
			{
				R_MipMap8(m_data, m_width, m_height);
				m_width >>= 1;
				m_height >>= 1;
				if (m_width < DC_MIN_TEX_SIZE) m_width = DC_MIN_TEX_SIZE;
				if (m_height < DC_MIN_TEX_SIZE) m_height = DC_MIN_TEX_SIZE;
				m_level++;

				glTexImage2D(GL_TEXTURE_2D, m_level, GL_COLOR_INDEX8_EXT,
						m_width, m_height, 0, GL_COLOR_INDEX, GL_UNSIGNED_BYTE,
						m_data);
				
				if (m_level >= 10) break; // Safety
			}
			Z_Free(m_data);

			GLint min_filter = gl_filter_min;
			GLint mag_filter = gl_filter_max;

			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min_filter);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag_filter);

			if (is_sky)
			{
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			}
		}
		else
		{
			glTexImage2D(GL_TEXTURE_2D, 0, GL_COLOR_INDEX8_EXT,
					scaled_width, scaled_height, 0, GL_COLOR_INDEX, GL_UNSIGNED_BYTE,
					data);

			GLint mag_filter = gl_filter_max;

			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mag_filter);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag_filter);
		}

		if (temp_data)
			Z_Free(temp_data);


		return has_alpha;
	}
	else
	{
		unsigned *trans = Z_TagMalloc(s * sizeof(unsigned), TAG_TEMP);
		if (!trans) return false;

		for (int i = 0; i < s; i++)
		{
			int p = data[i];

			/* transparent, so scan around for
			   another color to avoid alpha fringes */
			if (p == 255)
			{
				if ((i > width) && (data[i - width] != 255))
				{
					p = data[i - width];
				}
				else if ((i < s - width) && (data[i + width] != 255))
				{
					p = data[i + width];
				}
				else if ((i > 0) && (data[i - 1] != 255))
				{
					p = data[i - 1];
				}
				else if ((i < s - 1) && (data[i + 1] != 255))
				{
					p = data[i + 1];
				}
				else
				{
					p = 0;
				}

				/* copy rgb components */
				if (palette)
				{
					trans[i] = palette[p] & 0x00FFFFFF;
				}
				else
				{
					trans[i] = pal_base[p] & 0x00FFFFFF;
				}
			}
			else
			{
				/* copy rgb components */
				if (palette)
				{
					trans[i] = palette[p] | 0xFF000000;
				}
				else
				{
					trans[i] = pal_base[p] | 0xFF000000;
				}
			}
		}

		qboolean ret = R_Upload32(trans, width, height, mipmap, type);
		Z_Free(trans);
		return ret;
	}
}

/*
 * This is also used as an entry point for the generated r_notexture
 */
/*
 * R_LoadPic
 * 
 * Bridge for the unified r_image manager.
 */
image_t *R_LoadPicBridge(const char *name, imagetype_t type)
{
	image_t *image;
	char namewe[MAX_QPATH];
	const char *ext;

	ext = COM_FileExtension(name);
	Q_strlcpy(namewe, name, sizeof(namewe));
	if (ext[0])
	{
		namewe[ext - name - 1] = 0;
	}

	/* Use the shared loader from stb.c */
	image = R_LoadImage(name, namewe, ext, type, r_retexturing->value, (loadimage_t)R_LoadPic);
	if (!image)
	{
		return NULL;
	}

	image->registration_sequence = registration_sequence;
	return image;
}

image_t *R_LoadPic(const char *name, byte *pic, uint32_t *palette, int width, int realwidth,
		int height, int realheight, size_t data_size, imagetype_t type, int bits)
{
	image_t *image;
	int i;
	//Com_Printf("R_LoadPic: %s (%dx%d, %d bits)\n", name, width, height, bits);

	qboolean nolerp = false;
	if (r_2D_unfiltered->value && type == it_pic)
	{
		// if r_2D_unfiltered is true(ish), nolerp should usually be true,
		// *unless* the texture is on the r_lerp_list
		nolerp = (r_lerp_list->string == NULL) || (strstr(r_lerp_list->string, name) == NULL);
	}
	else if (gl_nolerp_list != NULL && gl_nolerp_list->string != NULL)
	{
		nolerp = strstr(gl_nolerp_list->string, name) != NULL;
	}

	// Find the image slot we were working on in R_LoadPic
	for (i = 0, image = r_images; i < numr_images; i++, image++)
	{
		if (!image->name[0])
			continue;
		if (!strcmp(image->name, name))
			break;
	}

	if (i == numr_images)
	{
		/* Allocate a new slot for generated textures (***particle***, etc) */
		for (i = 0, image = r_images; i < numr_images; i++, image++)
		{
			if (!image->name[0])
				break;
		}

		if (i == numr_images)
		{
			if (numr_images == MAX_RIMAGES)
				Com_Error(ERR_DROP, "R_LoadPic: MAX_RIMAGES exceeded");
			numr_images++;
		}
		image = &r_images[i];
		Mem_Zero(image, sizeof(*image));
	}
	else
	{
		image = &r_images[i];
	}

	if (strlen(name) >= sizeof(image->name))
	{
		Com_Error(ERR_DROP, "%s: \"%s\" is too long", __func__, name);
	}

	Q_strlcpy(image->name, name, sizeof(image->name));
	image->registration_sequence = registration_sequence;

	image->width = width;
	image->height = height;
	image->asset_width = width;
	image->asset_height = height;
	image->type = type;

	if ((type == it_skin) && (bits == 8))
	{
		R_FloodFillSkin(pic, width, height, pal_base);
	}

	/* load little pics into the scrap */
	if (!nolerp && (image->type == it_pic) && (bits == 8) &&
		(image->width < 64) && (image->height < 64))
	{
		int x, y;
		int i, k;
		int texnum;

		texnum = Scrap_AllocBlock(image->width, image->height, &x, &y);

		if (texnum == -1)
		{
			goto nonscrap;
		}

		scrap_dirty = true;

		/* copy the texels into the scrap block */
		k = 0;

		for (i = 0; i < image->height; i++)
		{
			int j;

			for (j = 0; j < image->width; j++, k++)
			{
				scrap_texels[(texnum * SCRAP_WIDTH * SCRAP_HEIGHT) + (y + i) * SCRAP_WIDTH + x + j] = pic[k];
			}
		}

		image->texnum = TEXNUM_SCRAPS + texnum;
		image->scrap = true;
		image->transparent = true;
		image->sl = (float)x / SCRAP_WIDTH;
		image->sh = (float)(x + image->width) / SCRAP_WIDTH;
		image->tl = (float)y / SCRAP_HEIGHT;
		image->th = (float)(y + image->height) / SCRAP_HEIGHT;
	}
	else
	{
	nonscrap:
		image->scrap = false;
		image->texnum = TEXNUM_IMAGES + (image - gltextures);
		R_Bind(image->texnum);

		if (bits == 8)
		{
			// World textures (no local palette) use Hardware Shared Palette (or explicit r_rawpalette attach via R_Upload8 logic)
			// But we must NOT attach it here if we defer to R_Upload8 which now handles it.
			// Actually R_Upload8 handles attaching if we pass through.
			// But wait, R_Upload8 falls back to R_Upload32 software expansion if we pass a palette!
			// We want WALs to use Hardware Path.
			// My R_Upload8 logic change above forces Hardware path for ALL 8-bit if palettedtexture is on.
			// So we can just call R_Upload8.
			
			// resize 8bit images only when we forced such logic
			if (r_scale8bittextures->value)
			{
				byte *image_converted;
				int scale = 2;

				// scale 3 times if lerp image
				if (!nolerp && (viddef.height >= 240 * 3))
					scale = 3;

				image_converted = Z_TagMalloc(width * height * scale * scale, TAG_TEMP);
				if (!image_converted)
					return NULL;

				if (scale == 3) {
					scale3x(pic, image_converted, width, height);
				} else {
					scale2x(pic, image_converted, width, height);
				}

				qboolean is_sky = (image->type == it_sky);
				qboolean mipmap = (image->type != it_pic && image->type != it_sky);
				image->transparent = R_Upload8(image_converted, width * scale, height * scale,
						mipmap, is_sky, type, palette);
				Z_Free(image_converted);
			}
			else
			{
				qboolean is_sky = (image->type == it_sky);
				qboolean mipmap = (image->type != it_pic && image->type != it_sky);
				image->transparent = R_Upload8(pic, width, height,
						mipmap, is_sky, type, palette);
			}
		}
		else
		{
			image->transparent = R_Upload32((unsigned *)pic, width, height,
						(image->type != it_pic && image->type != it_sky), image->type);
		}

		image->upload_width = upload_width; /* after power of 2 and scales */
		image->upload_height = upload_height;
		image->paletted = uploaded_paletted;
		
		// Dreamcast: Store NPOT Padding Scale Factors
		image->scale_u = uploaded_scale_u;
		image->scale_v = uploaded_scale_v;

		if (realwidth && realheight)
		{
			if ((realwidth <= image->width) && (realheight <= image->height))
			{
				image->width = realwidth;
				image->height = realheight;
			}
			else
			{
				Com_DPrintf(
						"Warning, image '%s' has hi-res replacement smaller than the original! (%d x %d) < (%d x %d)\n",
						name, image->width, image->height, realwidth, realheight);
			}
		}

		image->sl = 0;
		image->sh = uploaded_scale_u;
		image->tl = 0;
		image->th = uploaded_scale_v;

		if (nolerp)
		{
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		}
	}

#if ENABLE_METRICS
	VRAM_Account(image);
#endif
	return image;
}

/*
 * Finds or loads the given image or null
 */
/* R_FindImage moved to r_image.c */

struct image_s *
R_RegisterSkin(const char *name)
{
	return R_FindImage(name, it_skin);
}

/*
 * Any image that was not touched on
 * this registration sequence
 * will be freed.
 */
void
R_RendererFreeUnusedImages(void)
{
	int i;
	image_t *image;

	/* never free r_notexture or particle texture */
	/* R_InitImages moved to r_image.c */
	if (r_notexture)
		r_notexture->registration_sequence = registration_sequence;
	if (r_particletexture)
		r_particletexture->registration_sequence = registration_sequence;
	if (r_dlighttexture)
		r_dlighttexture->registration_sequence = registration_sequence;

	if (numgltextures > MAX_GLTEXTURES) {
		Sys_DebugPrintf("WARNING: numgltextures (%d) exceeds MAX_GLTEXTURES!\n", numgltextures);
		numgltextures = MAX_GLTEXTURES;
	}

	for (i = 0, image = gltextures; i < numgltextures; i++, image++)
	{
		if (image->registration_sequence == registration_sequence)
		{
			continue; /* used this sequence */
		}

		if (!image->registration_sequence)
		{
			continue; /* free image_t slot */
		}

		if (image->type == it_pic)
		{
			continue; /* don't free pics */
		}

		/* free it */
	#if ENABLE_METRICS
		VRAM_Disaccount(image);
	#endif

		glDeleteTextures(1, (GLuint *)&image->texnum);
		Mem_Zero(image, sizeof(*image));
	}
}



void
R_InitRendererImages(void)
{
	float m;

#ifdef GL_GAMMATABLE
	float	g = vid_gamma->value;
#else
	float	g = 1;
#endif
	g = Q_max(g, 0.1f);

	registration_sequence = 1;
	image_max = 0;

	/* init intensity conversions (shared tables in r_light.c) */
	R_BuildIntensityTable();

	gl_state.sw_gamma = g;
	gl_state.inverse_intensity = g / r_intensity->value;

	if (gl_config.palettedtexture)
	{
		FS_LoadFile("pics/16to8.dat", (void **)&gl_state.d_16to8table);

		if (!gl_state.d_16to8table)
		{
			/* pics/16to8.dat is a build-time generated asset (8->16 bit
			 * color conversion table for paletted textures). It is not
			 * fatal if missing -- the engine will run with the default
			 * gamma ramp. We warn instead of ERR_FATAL so a CD missing
			 * this file does not prevent the game from starting. */
			gl_config.palettedtexture = 0;
		}
	}

	Palette_UpdateGamma(g, 1.0f);

	/* shared brightness tables (r_light.c); minlight_set keeps its
	 * GL-only meaning for the lightmap/entity paths below. */
	R_BuildMinlightTable();
	m = Q_clamp(r_minlight->value, 0, 255);
	gl_state.minlight_set = (m != 0);

	/* Only enable the shared palette extension if paletted textures are
	 * actually in use. Enabling it unconditionally confuses the PVR when
	 * the 16to8.dat lookup table is missing. */
	if (gl_config.palettedtexture)
	{
		glEnable(GL_SHARED_TEXTURE_PALETTE_EXT);
	}

	glGenTextures(1, (GLuint *)&gl_raw_texnum);
	glEnable(GL_TEXTURE_2D);
	/* Force texture unit 0 before the first bind; multitexture state from
	 * R_SetDefaultState may have left currenttarget on a different unit. */
	R_SelectTexture(GL_TEXTURE0);
	R_Bind(gl_raw_texnum);

	if (gl_config.palettedtexture)
	{
		// Set the shared palette for raw texture (used by cinematics)
		// We use glColorTableEXT directly because it's already gamma corrected
		glColorTableEXT(GL_TEXTURE_2D, GL_RGBA8, 256, GL_RGBA, GL_UNSIGNED_BYTE, pal_rgba);
		Com_DPrintf("R_InitImages: Set palette for gl_raw_texnum\n");
	}

	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

	Com_DPrintf("R_InitImages: gl_raw_texnum = %d\n", gl_raw_texnum);
}

void
R_ShutdownRendererImages(void)
{
	int i;
	image_t *image;

	if (gl_raw_texnum)
	{
		glDeleteTextures(1, (GLuint *)&gl_raw_texnum);
		gl_raw_texnum = 0;
	}

	for (i = 0, image = gltextures; i < numgltextures; i++, image++)
	{
		if (!image->registration_sequence)
		{
			continue; /* free image_t slot */
		}

		/* free it */
		glDeleteTextures(1, (GLuint *)&image->texnum);
		Mem_Zero(image, sizeof(*image));
	}
}

