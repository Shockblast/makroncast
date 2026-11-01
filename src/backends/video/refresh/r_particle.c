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
image_t *r_dlighttexture;    /* Q3-style inverse-square blob for r_dynamic 2 */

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
R_ParticleTextureData(qboolean square, byte out[16][16][4])
{
	int x, y;
	const byte (*src)[16] = square ? r_squaretexture : r_dottexture;

	for (x = 0; x < 16; x++)
	{
		for (y = 0; y < 16; y++)
		{
			out[y][x][0] = 255;
			out[y][x][1] = 255;
			out[y][x][2] = 255;
			out[y][x][3] = (byte)(src[x][y] * 85);
		}
	}
}

/* Q3 R_CreateDlightImage: centered inverse-square falloff blob for the
 * r_dynamic 2 projected pass. White RGB, alpha opaque (MODULATE carries
 * the color, DST_COLOR,ONE carries the blend). The outer ring is forced
 * to 0 so CLAMPED sampling past [0,1] (partial tris on coarse polys)
 * fades out instead of smearing the dim (up to ~94) natural border
 * into streaks. Ordered 4x4 Bayer dither (+-4 LSB): invisible on RGBA8,
 * and breaks the RGB565 contour banding on PVR (5-bit channels show
 * rings on big smooth pools otherwise). */
#define DLIGHT_SIZE 16

static const int dlight_bayer[4][4] = {
	{ 0, 8, 2, 10 },
	{ 12, 4, 14, 6 },
	{ 3, 11, 1, 9 },
	{ 15, 7, 13, 5 }
};

void
R_DlightTextureData(byte out[DLIGHT_SIZE][DLIGHT_SIZE][4])
{
	int x, y;
	float d;
	int b;

	for (x = 0; x < DLIGHT_SIZE; x++)
	{
		for (y = 0; y < DLIGHT_SIZE; y++)
		{
			d = (DLIGHT_SIZE / 2 - 0.5f - x) * (DLIGHT_SIZE / 2 - 0.5f - x) +
				(DLIGHT_SIZE / 2 - 0.5f - y) * (DLIGHT_SIZE / 2 - 0.5f - y);
			b = (int)(4000.0f / d) +
				(dlight_bayer[y & 3][x & 3] - 8) / 2;

			if (b > 255)
			{
				b = 255;
			}
			else if (b < 75)
			{
				b = 0;
			}
			if (x == 0 || y == 0 ||
			    x == DLIGHT_SIZE - 1 || y == DLIGHT_SIZE - 1)
			{
				b = 0;
			}
			out[y][x][0] = (byte)b;
			out[y][x][1] = (byte)b;
			out[y][x][2] = (byte)b;
			out[y][x][3] = 255;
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
	byte rgba[4];

	R_GetParticleColorRGBA(p, rgba);
	out[0] = pal_gammatable[rgba[0]];
	out[1] = pal_gammatable[rgba[1]];
	out[2] = pal_gammatable[rgba[2]];
	out[3] = rgba[3];
}

void
R_InitParticleTexture(void)
{
	byte partData[16][16][4];
	byte notexData[8][8][4];
	byte dlightData[DLIGHT_SIZE][DLIGHT_SIZE][4];
	int x, y;
	qboolean square = (r_particle_square) ? (r_particle_square->value != 0) : false;

	R_ParticleTextureData(square, partData);

	r_particletexture = R_LoadPic("***particle***", (byte *)partData, NULL,
			16, 0, 16, 0, 16 * 16, it_sprite, 32);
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

	/* Q3 dlight blob for the r_dynamic 2 projected pass (same lifetime
	 * discipline as the particle texture: rebuilt on init/restart). */
	R_DlightTextureData(dlightData);

	r_dlighttexture = R_LoadPic("***dlight***", (byte *)dlightData, NULL,
			DLIGHT_SIZE, 0, DLIGHT_SIZE, 0, DLIGHT_SIZE * DLIGHT_SIZE, it_wall, 32);
	if (r_dlighttexture)
		r_dlighttexture->registration_sequence = registration_sequence;
}
