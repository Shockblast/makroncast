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
 * Misc refresher functions
 *
 * =======================================================================
 */

/*
 * Makroncast - r_particle.c
 *
 * Shared particle helpers for all renderers (GL + PVR).
 *
 * - R_ParticleTextureData: 16x16 RGBA dot/square source (moved from
 *   gl/gl_misc.c so both renderers build the identical look).
 * - R_InitParticleTexture: shared generator; calls the renderer-specific
 *   R_LoadPic (gl/gl_image.c or pvr/pvr_image.c) for ***particle*** and
 *   ***r_notexture***.
 * - R_ParticleScaleFactor / R_ParticleAxes: software quad sizing, the exact
 *   math R_DrawParticles2 uses (r_particle_size * 0.0375 * distance scale).
 * - R_ParticleColorGamma: palette color + gamma table + alpha, as the GL
 *   quad path emits it.
 *
 * The GL_POINT path (r_particle_method == 0 with pointparameters) keeps its
 * HW attenuation via att_a/b/c/min/max; the textured-quad path (forced when
 * method == 1, or always on PVR / GLdc without the extension) ignores those
 * and uses only r_particle_size + the distance hack below.
 */

#include "r_shared.h"

image_t *r_notexture;        /* use for bad textures */
image_t *r_particletexture;  /* little dot for particles */

/* Current particle texture UV range (set by R_InitParticleTexture). */
float r_particle_uv0 = R_PARTICLE_UV0;
float r_particle_uv1 = R_PARTICLE_UV1;

/* Gamma-corrected particle palette (R at PAL_SHIFT_R, G at PAL_SHIFT_G,
 * B at PAL_SHIFT_B, alpha left out; per-particle alpha is added at draw).
 * Rebuilt by R_UpdateParticlePalette() whenever Palette_UpdateGamma runs. */
uint32_t r_particle_palette[256];

#define R_PARTICLE_SOFT_DIM 32
#define R_PARTICLE_SOFT_RADIUS 0.5714286f /* 8/14: same coverage as classic dot */

void
R_UpdateParticlePalette(void)
{
	int i;

	if (!pal_base || !pal_gammatable)
	{
		return;
	}

	for (i = 0; i < 256; i++)
	{
		uint32_t base = pal_base[i];
		uint32_t r = pal_gammatable[(base >> PAL_SHIFT_R) & PAL_COLOR_MASK];
		uint32_t g = pal_gammatable[(base >> PAL_SHIFT_G) & PAL_COLOR_MASK];
		uint32_t b = pal_gammatable[(base >> PAL_SHIFT_B) & PAL_COLOR_MASK];

		r_particle_palette[i] = (r << PAL_SHIFT_R) |
			(g << PAL_SHIFT_G) | (b << PAL_SHIFT_B);
	}
}

static const byte r_dottexture[16][16] = {
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 1, 2, 3, 3, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 1, 3, 3, 3, 3, 3, 3, 1, 0, 0, 0, 0, 0, 0, 0},
	{0, 2, 3, 3, 3, 3, 3, 3, 2, 0, 0, 0, 0, 0, 0, 0},
	{0, 3, 3, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 0, 0, 0},
	{0, 3, 3, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 0, 0, 0},
	{0, 2, 3, 3, 3, 3, 3, 3, 2, 0, 0, 0, 0, 0, 0, 0},
	{0, 1, 3, 3, 3, 3, 3, 3, 1, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 1, 2, 3, 3, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}
};

static const byte r_squaretexture[16][16] = {
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 3, 3, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 0, 0, 0},
	{0, 3, 3, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 0, 0, 0},
	{0, 3, 3, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 0, 0, 0},
	{0, 3, 3, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 0, 0, 0},
	{0, 3, 3, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 0, 0, 0},
	{0, 3, 3, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 0, 0, 0},
	{0, 3, 3, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 0, 0, 0},
	{0, 3, 3, 3, 3, 3, 3, 3, 3, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}
};

static const byte r_notex[4][4] = {
	{0, 0, 0, 0},
	{0, 0, 1, 1},
	{0, 1, 1, 1},
	{0, 1, 1, 1}
};

void
R_ParticleTextureData(qboolean square, qboolean centered, byte out[16][16][4])
{
	int x, y;
	int shift = centered ? 3 : 0;
	const byte (*src)[16] = square ? r_squaretexture : r_dottexture;

	for (x = 0; x < 16; x++)
	{
		for (y = 0; y < 16; y++)
		{
			out[y][x][0] = 255;
			out[y][x][1] = 255;
			out[y][x][2] = 255;
			out[y][x][3] = 0;
		}
	}

	/* Classic table has the 8x8 dot/square at rows/cols 1..8 (quadrant).
	 * Centered shifts it +3 texels so it sits at 4..11, symmetric inside
	 * the 1/16..15/16 UV sampling window while keeping the same coverage. */
	for (x = 0; x < 16; x++)
	{
		for (y = 0; y < 16; y++)
		{
			int ox = x + shift;
			int oy = y + shift;

			if (ox < 16 && oy < 16)
			{
				out[oy][ox][3] = (byte)(src[x][y] * 85);
			}
		}
	}
}

/* Soft round particle from the PS2 generator: radial falloff
 * (1 - (d/R)^2)^2, R = classic support fraction so apparent size matches. */
static void
R_ParticleSoftTextureData(byte *out, int dim)
{
	int x, y;
	float centre = (float)(dim - 1) * 0.5f;
	float half = (float)dim * 0.5f;
	float inv_r2 = 1.0f / (R_PARTICLE_SOFT_RADIUS * R_PARTICLE_SOFT_RADIUS);

	for (y = 0; y < dim; y++)
	{
		for (x = 0; x < dim; x++)
		{
			float dx = ((float)x - centre) / half;
			float dy = ((float)y - centre) / half;
			float d2 = (dx * dx + dy * dy) * inv_r2;
			float falloff = 1.0f - d2;
			byte *px = out + ((size_t)y * (size_t)dim + (size_t)x) * 4;
			int a = 0;

			if (falloff > 0.0f)
			{
				falloff *= falloff;
				a = (int)(falloff * 255.0f);
				if (a > 255)
				{
					a = 255;
				}
			}

			px[0] = 255;
			px[1] = 255;
			px[2] = 255;
			px[3] = (byte)a;
		}
	}
}

float
R_ParticleScaleFactor(const particle_t *p)
{
	float base = (r_particle_size) ? r_particle_size->value : 40.0f;

	return base * R_PARTICLE_SIZE_K * R_GetParticleScale(p);
}

void
R_ParticleAxes(vec3_t up, vec3_t right, const particle_t *p)
{
	float f = R_ParticleScaleFactor(p);

	VectorScale(vup, f, up);
	VectorScale(vright, f, right);
}

void
R_ParticleColorGamma(const particle_t *p, byte out[4])
{
	uint32_t rgb = r_particle_palette[p->color & 0xFF];

	out[0] = (byte)((rgb >> PAL_SHIFT_R) & PAL_COLOR_MASK);
	out[1] = (byte)((rgb >> PAL_SHIFT_G) & PAL_COLOR_MASK);
	out[2] = (byte)((rgb >> PAL_SHIFT_B) & PAL_COLOR_MASK);
	out[3] = (byte)(p->alpha * 255.0f);
}

void
R_InitParticleTexture(void)
{
	byte notexData[8][8][4];
	int x, y;
	qboolean square = (r_particle_square) ? (r_particle_square->value != 0) : false;
	qboolean centered = (r_particle_centered) ? (r_particle_centered->value != 0) : false;
	qboolean soft = (!square && r_particle_look) ? (r_particle_look->value != 0) : false;

	if (soft)
	{
		int dim = R_PARTICLE_SOFT_DIM;
		size_t bytes = (size_t)dim * (size_t)dim * 4;
		byte *partData = (byte *)Z_TagMalloc(bytes, TAG_RENDER_TEMP);

		if (!partData)
		{
			Com_Printf("R_InitParticleTexture: out of memory for %dx%d particle texture\n",
				dim, dim);
			return;
		}

		R_ParticleSoftTextureData(partData, dim);
		r_particle_uv0 = 0.0f;
		r_particle_uv1 = 1.0f;
		r_particletexture = R_LoadPic("***particle***", partData, NULL,
				dim, 0, dim, 0, (size_t)dim * dim, it_sprite, 32);
		Z_Free(partData);
	}
	else
	{
		byte partData[16][16][4];

		R_ParticleTextureData(square, centered, partData);
		r_particle_uv0 = R_PARTICLE_UV0;
		r_particle_uv1 = R_PARTICLE_UV1;
		r_particletexture = R_LoadPic("***particle***", (byte *)partData, NULL,
				16, 0, 16, 0, 16 * 16, it_sprite, 32);
	}

	/* The PVR R_LoadPic (unlike the GL one) does not stamp the registration
	 * sequence; stamp it here so both renderers pin the slot identically
	 * and R_FreeUnusedImages never recycles it mid-registration. */
	if (r_particletexture)
		r_particletexture->registration_sequence = registration_sequence;

	/* also use this for bad textures, but without alpha */
	for (x = 0; x < 8; x++)
	{
		for (y = 0; y < 8; y++)
		{
			notexData[y][x][0] = (byte)(r_notex[x & 3][y & 3] * 255);
			notexData[y][x][1] = 0;
			notexData[y][x][2] = 0;
			notexData[y][x][3] = 255;
		}
	}

	r_notexture = R_LoadPic("***r_notexture***", (byte *)notexData, NULL,
			8, 0, 8, 0, 8 * 8, it_wall, 32);
	if (r_notexture)
		r_notexture->registration_sequence = registration_sequence;
}
