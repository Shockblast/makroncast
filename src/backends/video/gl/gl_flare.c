/*
 * Makroncast - gl_flare.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "../refresh/r_flare.h"
#include "header/local.h"

extern cvar_t *r_flare;
extern cvar_t *r_flare_intens;
extern cvar_t *r_flare_dist;
extern cvar_t *r_lens;
extern cvar_t *r_lens_dist;
extern cvar_t *r_lens_intens;

/* State firewall for the billboard passes. Flare/lens quads are computed
 * in world space (vright/vup) and need the world modelview, identity
 * texture matrix, and explicit shade/texenv state. Prior passes are
 * supposed to restore everything (weapon alias NPOT texture-matrix
 * scale, shells, sprites), but on deferred GLdc any leak lands directly
 * in these additive quads (wrong tint / solid ghosts). Re-specifying is
 * a no-op when already correct. Blend/depth/cull stay with each pass. */
static void
R_FlareStateFirewall(void)
{
	glMatrixMode(GL_MODELVIEW);
	glLoadMatrixf(r_world_matrix);
	glMatrixMode(GL_TEXTURE);
	glLoadIdentity();
	glMatrixMode(GL_MODELVIEW);
	glShadeModel(GL_SMOOTH);
	R_TexEnv(GL_MODULATE);
	glColor4f(1, 1, 1, 1);
}

/* Buffered billboard quad with raw per-vertex color. The engine quads
 * (glBegin/glEnd) silently lose the current color on this GLdc version
 * (container 1.1.1 stores it in the wrong slots; fixed upstream), so
 * flares/lens ghosts rendered white. The buffered color array is the
 * proven path (alias shading), hence this. Unlike GLBUFFER_COLOR, no
 * palette/gamma remap: flare colors are already display-space bytes,
 * clamped like the PVR packer. */
#define FLAREBUFFER_COLOR(R, G, B, A) \
	gl_buf.clr[gl_buf.cl] = (R); gl_buf.clr[gl_buf.cl+1] = (G); \
	gl_buf.clr[gl_buf.cl+2] = (B); gl_buf.clr[gl_buf.cl+3] = (A); gl_buf.cl += 4;

static void
R_FlareBufferColor(const byte *color, float intens, float alpha, byte out[4])
{
	float v;

	v = (color[0] / 255.0f) * intens * 255.0f;
	out[0] = (byte)(v > 255.0f ? 255.0f : v);
	v = (color[1] / 255.0f) * intens * 255.0f;
	out[1] = (byte)(v > 255.0f ? 255.0f : v);
	v = (color[2] / 255.0f) * intens * 255.0f;
	out[2] = (byte)(v > 255.0f ? 255.0f : v);
	v = alpha * 255.0f;
	out[3] = (byte)(v > 255.0f ? 255.0f : (v < 0.0f ? 0.0f : v));
}

static void
R_FlareBufferQuad(const vec3_t origin, const vec3_t right, const vec3_t up,
		float sl, float tl, float sh, float th, const byte rgba[4])
{
	R_SetBufferIndices(GL_TRIANGLE_FAN, 4);
	/* BL */
	GLBUFFER_VERTEX(origin[0] - right[0] - up[0], origin[1] - right[1] - up[1], origin[2] - right[2] - up[2]);
	GLBUFFER_SINGLETEX(sl, th);
	FLAREBUFFER_COLOR(rgba[0], rgba[1], rgba[2], rgba[3]);
	/* BR */
	GLBUFFER_VERTEX(origin[0] + right[0] - up[0], origin[1] + right[1] - up[1], origin[2] + right[2] - up[2]);
	GLBUFFER_SINGLETEX(sh, th);
	FLAREBUFFER_COLOR(rgba[0], rgba[1], rgba[2], rgba[3]);
	/* TR */
	GLBUFFER_VERTEX(origin[0] + right[0] + up[0], origin[1] + right[1] + up[1], origin[2] + right[2] + up[2]);
	GLBUFFER_SINGLETEX(sh, tl);
	FLAREBUFFER_COLOR(rgba[0], rgba[1], rgba[2], rgba[3]);
	/* TL */
	GLBUFFER_VERTEX(origin[0] - right[0] + up[0], origin[1] - right[1] + up[1], origin[2] - right[2] + up[2]);
	GLBUFFER_SINGLETEX(sl, tl);
	FLAREBUFFER_COLOR(rgba[0], rgba[1], rgba[2], rgba[3]);
}

/* Lens ghosts: ghost count/positions live in the shared r_lens_ghosts
 * table (refresh/r_flare.h); this file only emits the GL quads. */
static void R_DrawLensGhosts(const vec3_t origin, float dist, float size,
		float fade, const byte *color, image_t *tex)
{
	vec3_t gp, right, up;
	float intens;
	int k;
	byte rgba[4];

	intens = R_LensIntensity();

	for (k = 0; k < R_LENS_MAX_GHOSTS; k++)
	{
		float factor = r_lens_ghosts[k].factor;
		float gsize, alpha;
		float sl, tl, sh, th;

		if (!R_ComputeLensGhostPos(origin, factor, gp))
			return;

		R_LensGhostParams(k, size, fade, dist, &gsize, &alpha);

		VectorScale(vright, gsize, right);
		VectorScale(vup, gsize, up);

		R_FlareBufferColor(color, intens, alpha, rgba);
		R_UpdateGLBuffer(buf_flare, tex->texnum, 0, 0, 1.0f);
		R_Bind(tex->texnum);
		sl = tex->sl; tl = tex->tl; sh = tex->sh; th = tex->th;

		R_FlareBufferQuad(gp, right, up, sl, tl, sh, th, rgba);
	}
}

/*
 * R_RenderFlares
 *
 * Renders the precomputed .flare light flares as camera-facing textured
 * billboards (vright/vup). Drawn after the translucent passes (water/blob
 * shadows, see R_RenderView), so the additive glow renders on top of them
 * instead of being dimmed/blended through them. The first-person weapon is
 * drawn right after, so it covers any glow behind it (draw order, no depth
 * test -> no clipped billboards). Static and moving occluders (walls,
 * elevators/doors, entities) are first faded out entirely by the PVS + LOS
 * (SV_Trace) test so no halo leaks out of them. Depth test stays OFF and depth
 * writes stay off so the additive glow never interferes with later depth reads.
 *
 * State discipline matters: everything goes through the engine's tracked
 * wrappers (R_SelectTexture/R_Bind/R_TexEnv) and is restored afterwards so
 * the next frame's world/entity passes see the exact state they expect.
 */
void R_RenderFlares(void)
{
	int i;
	GLboolean cull_enabled;

	if (!r_flare || !r_flare->value)
		return;

	if (r_numflares <= 0 || !r_flares)
		return;

	/* The world collision model is gone during a map change; the LOS trace
	   in R_FlareOcclusionTarget would hit a half-cleared world. Skip. */
	if (!r_worldmodel)
		return;

	R_LoadFlareTextures();

	/* Save cull state; R_SetupGL restores it next frame but restoring it
	   here keeps our state changes fully self-contained. */
	cull_enabled = glIsEnabled(GL_CULL_FACE);
	glDisable(GL_CULL_FACE);

	glDepthMask(GL_FALSE);
	glDisable(GL_DEPTH_TEST);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE);

	/* Ensure TMU1 (multitexture) is off: a lit brush/entity pass can leave it
	   enabled with a leftover lightmap, which would multiply into the white
	   flare sprite (MODULATE) and tint it (e.g. bluish) as the camera turns.
	   No-op when already disabled, then resets TMU0 and selects it. */
	R_EnableMultitexture(false);
	R_SelectTexture(GL_TEXTURE0);
	R_TexEnv(GL_MODULATE);
	glEnable(GL_TEXTURE_2D);
	R_FlareStateFirewall();

	for (i = 0; i < r_numflares; i++)
	{
		mk_flare_entry_t *fl = &r_flares[i];
		image_t *tex;
		vec3_t origin, v, right, up;
		float dist, size, intens, fade;
		float sl, tl, sh, th;
		byte rgba[4];

		if (!R_IsFlareVisible(r_origin, fl))
			continue;

		tex = R_FlareTextureFor(fl);

		VectorCopy(fl->origin, origin);
		VectorSubtract(origin, r_origin, v);
		dist = VectorLength(v);

		fade = R_FlareUpdateFade(i, R_FlareOcclusionTarget(fl, dist));

		if (fade < 0.02f)
			continue;

		size = R_FlareBillboardSize(fl, dist);
		VectorScale(vright, size, right);
		VectorScale(vup, size, up);

		intens = r_flare_intens ? r_flare_intens->value : 1.5f;
		R_FlareBufferColor(fl->color, intens, fade, rgba);

		R_UpdateGLBuffer(buf_flare, tex->texnum, 0, 0, 1.0f);
		R_Bind(tex->texnum);
		sl = tex->sl; tl = tex->tl; sh = tex->sh; th = tex->th;

		R_FlareBufferQuad(origin, right, up, sl, tl, sh, th, rgba);
	}

	/* Buffered above; flush before restoring state. */
	R_ApplyGLBuffer();

	/* Restore engine-tracked texture env so the cache matches GL state. */
	R_TexEnv(GL_REPLACE);

	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	/* R_EnableMultitexture() only turns TEXTURE_2D on for TMU1 and relies on
	   TMU0 staying enabled between frames. Disabling it here would leave the
	   next frame's world/entity pass drawing untextured (white) surfaces. */
	glEnable(GL_TEXTURE_2D);
	glDisable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glColor4f(1, 1, 1, 1);

	if (cull_enabled)
		glEnable(GL_CULL_FACE);
}

/*
 * R_RenderLensFlares
 *
 * Lens-flare ghosts, drawn in their own pass AFTER the first-person weapon (see
 * R_RenderScene) so the lenses appear over the gun. The main glow stays in
 * R_RenderFlares (before the weapon); only the ghost lens sprites are deferred
 * here. Reuses the occlusion fade already computed for each flare this frame
 * (r_flarefade), so lenses still fade with their source. Blend/depth state is
 * set up exactly like the main flare pass and restored afterwards.
 */
void R_RenderLensFlares(void)
{
	int i;
	GLboolean cull_enabled;

	if (!r_lens || !r_lens->value)
		return;

	if (r_numflares <= 0 || !r_flares)
		return;

	R_LoadFlareTextures();

	cull_enabled = glIsEnabled(GL_CULL_FACE);
	glDisable(GL_CULL_FACE);

	glDepthMask(GL_FALSE);
	glDisable(GL_DEPTH_TEST);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE);

	/* Same TMU1 isolation as R_RenderFlares: a leftover lit lightmap on TMU1
	   would tint the white lens sprites, so force multitexture off first. */
	R_EnableMultitexture(false);
	R_SelectTexture(GL_TEXTURE0);
	R_TexEnv(GL_MODULATE);
	glEnable(GL_TEXTURE_2D);
	R_FlareStateFirewall();

	for (i = 0; i < r_numflares; i++)
	{
		mk_flare_entry_t *fl = &r_flares[i];
		vec3_t origin, v;
		float dist, size, fade;
		float lensdist = r_lens_dist ? r_lens_dist->value : 512.0f;

		VectorCopy(fl->origin, origin);
		VectorSubtract(origin, r_origin, v);
		dist = VectorLength(v);

		if (lensdist > 0.0f && dist > lensdist)
			continue;

		fade = r_flarefade[i];
		if (fade < 0.02f)
			continue;

		size = R_FlareBillboardSize(fl, dist);
		R_DrawLensGhosts(origin, dist, size, fade, fl->color, R_LensTextureFor(fl));
	}

	/* Buffered above; flush before restoring state. */
	R_ApplyGLBuffer();

	R_TexEnv(GL_REPLACE);

	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	glEnable(GL_TEXTURE_2D);
	glDisable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glColor4f(1, 1, 1, 1);

	if (cull_enabled)
		glEnable(GL_CULL_FACE);
}
