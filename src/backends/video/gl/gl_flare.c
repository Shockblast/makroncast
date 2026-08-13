#include "../refresh/r_flare.h"
#include "header/local.h"

extern cvar_t *r_flare;
extern cvar_t *r_flare_intens;
extern cvar_t *r_flare_dist;

#define FLARE_FADE_RATE    0.2f

static image_t *r_flaretex;
static int r_flaretex_generation = -1;
static float r_flarefade[MAX_FLARES];

/*
 * R_LoadFlareTextures
 *
 * Loads the single flare glow sprite (sprites/flare), falling back to the
 * classic sprites/flare0 if the unified texture is not present. Loaded as
 * it_pic so R_FreeUnusedImages never purges it between map registrations.
 * The cached pointer is re-resolved whenever the image manager is rebuilt
 * (vid_restart bumps R_GetImageGeneration), so the texture never points at
 * a stale image slot.
 */
static void R_LoadFlareTextures(void)
{
	if (r_flaretex && r_flaretex_generation == R_GetImageGeneration())
		return;

	r_flaretex_generation = R_GetImageGeneration();
	r_flaretex = R_FindImage("sprites/flare", it_pic);
	if (!r_flaretex)
		r_flaretex = R_FindImage("sprites/flare0", it_pic);
	if (!r_flaretex)
		r_flaretex = r_notexture;
}

/*
 * R_FlareOcclusionTarget
 *
 * Returns the desired fade level (0..1) for a flare. Two occlusion stages:
 *   1. PVS: if the flare's leaf cluster is not reachable from the viewer's
 *      cluster the flare is considered hidden and fades out.
 *   2. LOS: traces a ray from the viewer to a point 1 unit in front of the
 *      emitting surface using the server collision model (SV_Trace, world +
 *      entity hulls, MASK_VISIBILITY). If anything is between the viewer and
 *      that point - a wall when the viewer is on its back side, or any moving
 *      brush (elevator/door) or entity - the flare is hidden. This removes the
 *      through-wall glow that coarse PVS cannot catch and keeps moving
 *      geometry from leaving a glowing halo around itself.
 * A distance cvar (r_flare_dist, 0 = unlimited) additionally fades out
 * distant flares. The LOS trace only runs for flares that already passed the
 * PVS gate (cheap first filter, keeps the per-frame trace count low).
 */
static float R_FlareOcclusionTarget(const mk_flare_entry_t *fl, float dist)
{
	int target = 1;

	/* PVS gate */
	if (r_worldmodel && r_worldmodel->vis && (r_viewcluster >= 0) &&
		(fl->cluster < r_worldmodel->vis->numclusters))
	{
		const byte *pvs = Mod_ClusterPVS(r_viewcluster, r_worldmodel);

		if (!(pvs[fl->cluster >> 3] & (1 << (fl->cluster & 7))))
			return 0;
	}

		/* LOS raycast against the server collision model (world + entity
	   hulls, like q2p's ri.IsVisible). fl->origin is 2 units in front of
	   the wall, so fl->origin - normal lands 1 unit in front of the
	   surface: a viewer on the emitting side reaches it (fraction == 1),
	   a viewer behind the wall is blocked by the wall itself, and any
	   moving brush (elevator/door) or entity between viewer and flare
	   blocks it too. */
	{
		typedef struct edict_s edict_t;
		extern trace_t SV_Trace(
							const vec3_t start,
							const vec3_t mins,
							const vec3_t maxs,
							const vec3_t end,
							const edict_t *passedict,
							int contentmask
						);

		vec3_t end;
		trace_t tr;

		VectorMA(fl->origin, -1.0f, fl->normal, end);
		tr = SV_Trace(r_origin, vec3_origin, vec3_origin, end, NULL,
				MASK_VISIBILITY);

		if (tr.fraction < 1.0f)
			return 0;
	}

	if (r_flare_dist && (r_flare_dist->value > 0) &&
		(dist > r_flare_dist->value))
	{
		target = 0;
	}

	return target;
}

/*
 * R_RenderFlares
 *
 * Renders the precomputed .flare light coronas as camera-facing textured
 * billboards (vright/vup). Drawn right after the opaque entity pass (see
 * R_RenderScene) and before the first-person weapon, so a flare in front of a
 * door renders over it while the weapon covers any glow behind it (draw order,
 * no depth test -> no clipped billboards). Static and moving occluders (walls,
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

	R_LoadFlareTextures();

	/* Save cull state; R_SetupGL restores it next frame but restoring it
	   here keeps our state changes fully self-contained. */
	cull_enabled = glIsEnabled(GL_CULL_FACE);
	glDisable(GL_CULL_FACE);

	glDepthMask(GL_FALSE);
	glDisable(GL_DEPTH_TEST);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE);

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

		tex = r_flaretex;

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
