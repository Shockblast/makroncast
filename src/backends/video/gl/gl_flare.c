#include "../refresh/r_flare.h"
#include "header/local.h"

extern cvar_t *r_flare;
extern cvar_t *r_flare_intens;
extern cvar_t *r_flare_dist;
extern cvar_t *r_lens;
extern cvar_t *r_lens_dist;
extern cvar_t *r_lens_intens;

/* Lens ghost table: (screen factor, scale relative to the glow, alpha).
 * factor = 1.0 sits on the flare, <1 pulls toward screen center, <0 crosses
 * to the opposite side of the center. Screen pos of ghost k = flare_ndc*factor. */
#define LENS_MAX_GHOSTS 6
static const float r_lens_ghost[LENS_MAX_GHOSTS][3] = {
	{  1.35f, 0.30f, 0.32f },
	{  0.90f, 0.20f, 0.35f },
	{  0.65f, 0.15f, 0.30f },
	{  0.42f, 0.12f, 0.28f },
	{  0.20f, 0.09f, 0.28f },
	{ -0.25f, 0.50f, 0.42f },
};

/*
 * R_DrawLensGhosts
 *
 * Lens-flare ghosts (Quake 2 PSX style): for a flare within r_lens_dist of the
 * viewer, draw LENS_MAX_GHOSTS faint copies of the lens sprite spread along the
 * line from the flare's screen position toward the screen center. Each ghost k
 * sits at flare_ndc*factor[k] (factor<0 crosses to the opposite side of the
 * center), unprojected back to the flare's depth plane so it stays a 3D
 * billboard. As the camera moves the ghosts track the flare->center axis.
 * Inherits the flare's occlusion fade, so lenses fade out with their source.
 */
static void R_DrawLensGhosts(const vec3_t origin, float dist, float size,
		float fade, const byte *color, image_t *tex)
{
	vec3_t view, gp, right, up;
	float z, halfx, halfy, nx, ny, intens, distfade;
	int k;
	VectorSubtract(origin, r_origin, view);
	z = DotProduct(view, vpn);
	if (z <= 0.0f)
		return;

	halfx = tanf(r_newrefdef.fov_x * (float)M_PI / 360.0f);
	halfy = tanf(r_newrefdef.fov_y * (float)M_PI / 360.0f);
	nx = DotProduct(view, vright) / (z * halfx);
	ny = DotProduct(view, vup) / (z * halfy);

	intens = r_lens_intens ? r_lens_intens->value : 1.0f;

	/* Smooth fade over the last quarter of the range so lenses don't pop in
	   and out at the r_lens_dist boundary. */
	{
		const float dmax = r_lens_dist ? r_lens_dist->value : 512.0f;
		distfade = (dmax > 0.0f) ? Q_max(0.0f, Q_min(1.0f, (dmax - dist) / (dmax * 0.25f))) : 1.0f;
	}

	for (k = 0; k < LENS_MAX_GHOSTS; k++)
	{
		float factor = r_lens_ghost[k][0];
		float gsize = size * r_lens_ghost[k][1];
		float alpha = fade * r_lens_ghost[k][2] * distfade;
		float gx = nx * factor;
		float gy = ny * factor;
		float sl, tl, sh, th;

		/* Minimum-size floor so the smallest lenses don't vanish when the
		   viewer gets close and the dist-proportional size collapses. */
		if (gsize < 1.0f)
			gsize = 1.0f;

		gp[0] = r_origin[0] + vpn[0] * z + vright[0] * (gx * z * halfx) + vup[0] * (gy * z * halfy);
		gp[1] = r_origin[1] + vpn[1] * z + vright[1] * (gx * z * halfx) + vup[1] * (gy * z * halfy);
		gp[2] = r_origin[2] + vpn[2] * z + vright[2] * (gx * z * halfx) + vup[2] * (gy * z * halfy);

		VectorScale(vright, gsize, right);
		VectorScale(vup, gsize, up);

		glColor4f((color[0] / 255.0f) * intens,
		          (color[1] / 255.0f) * intens,
		          (color[2] / 255.0f) * intens,
		          alpha);

		R_Bind(tex->texnum);
		sl = tex->sl; tl = tex->tl; sh = tex->sh; th = tex->th;

		glBegin(GL_QUADS);
		/* BL */ glTexCoord2f(sl, th); glVertex3f(gp[0] - right[0] - up[0], gp[1] - right[1] - up[1], gp[2] - right[2] - up[2]);
		/* BR */ glTexCoord2f(sh, th); glVertex3f(gp[0] + right[0] - up[0], gp[1] + right[1] - up[1], gp[2] + right[2] - up[2]);
		/* TR */ glTexCoord2f(sh, tl); glVertex3f(gp[0] + right[0] + up[0], gp[1] + right[1] + up[1], gp[2] + right[2] + up[2]);
		/* TL */ glTexCoord2f(sl, tl); glVertex3f(gp[0] - right[0] + up[0], gp[1] - right[1] + up[1], gp[2] - right[2] + up[2]);
		glEnd();
	}

	(void)dist;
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

	for (i = 0; i < r_numflares; i++)
	{
		mk_flare_entry_t *fl = &r_flares[i];
		image_t *tex;
		vec3_t origin, v, right, up;
		float dist, size, intens, fade;
		float sl, tl, sh, th;

		if (!R_IsFlareVisible(r_origin, fl))
			continue;

		tex = R_FlareTextureFor(fl);

		VectorCopy(fl->origin, origin);
		VectorSubtract(origin, r_origin, v);
		dist = VectorLength(v);

		fade = r_flarefade[i];
		fade += (R_FlareOcclusionTarget(fl, dist) - fade) * FLARE_FADE_RATE;
		r_flarefade[i] = fade;

		if (fade < 0.02f)
			continue;

		size = dist * (fl->size * 0.005f);
		VectorScale(vright, size, right);
		VectorScale(vup, size, up);

		intens = r_flare_intens ? r_flare_intens->value : 1.5f;
		glColor4f((fl->color[0] / 255.0f) * intens,
		          (fl->color[1] / 255.0f) * intens,
		          (fl->color[2] / 255.0f) * intens,
		          fade);

		R_Bind(tex->texnum);
		sl = tex->sl; tl = tex->tl; sh = tex->sh; th = tex->th;

		glBegin(GL_QUADS);
		/* BL */ glTexCoord2f(sl, th); glVertex3f(origin[0] - right[0] - up[0], origin[1] - right[1] - up[1], origin[2] - right[2] - up[2]);
		/* BR */ glTexCoord2f(sh, th); glVertex3f(origin[0] + right[0] - up[0], origin[1] + right[1] - up[1], origin[2] + right[2] - up[2]);
		/* TR */ glTexCoord2f(sh, tl); glVertex3f(origin[0] + right[0] + up[0], origin[1] + right[1] + up[1], origin[2] + right[2] + up[2]);
		/* TL */ glTexCoord2f(sl, tl); glVertex3f(origin[0] - right[0] + up[0], origin[1] - right[1] + up[1], origin[2] - right[2] + up[2]);
		glEnd();
	}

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

		size = dist * (fl->size * 0.005f);
		R_DrawLensGhosts(origin, dist, size, fade, fl->color, R_LensTextureFor(fl));
	}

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
