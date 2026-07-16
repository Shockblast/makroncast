/*
 * Makroncast - r_shadows.c
 *
 * Blob Shadows (r_shadows == 1): simple circular shadows projected onto
 * the ground, inspired by Quake 3's cg_shadows == 1.
 *
 * Uses a recursive BSP ray-cast (R_RecursiveShadowPoint) to find the
 * nearest solid surface below each entity, avoiding the need for
 * CM_BoxTrace which isn't exposed via refimport_t.
 *
 * Alternative approach using Mod_PointInLeaf + binary search (simpler
 * but ~8x more BSP nodes per entity):
 *
 *   for (i = 0; i < 8; i++) {
 *       vec3_t mid;
 *       mid[0] = (start[0] + end[0]) * 0.5f;
 *       mid[1] = (start[1] + end[1]) * 0.5f;
 *       mid[2] = (start[2] + end[2]) * 0.5f;
 *       mleaf_t *leaf = Mod_PointInLeaf(mid, r_worldmodel->nodes);
 *       if (leaf->contents & CONTENTS_SOLID)
 *           VectorCopy(mid, end);
 *       else
 *           VectorCopy(mid, start);
 *   }
 *   VectorCopy(end, out);
 *   return (start[2] - end[2]) / SHADOW_DISTANCE;
 */

#include "r_shared.h"

#define SHADOW_DISTANCE 128
#define BLOB_RADIUS     24

/*
 * R_RecursiveShadowPoint
 *
 * Walks the BSP tree along a ray from start to end, looking for the first
 * solid leaf. Returns the fraction of the ray (0.0 to 1.0) where solid
 * was found, or -1 if no solid was hit.
 */
float
R_RecursiveShadowPoint(mnode_t *node, const vec3_t start, const vec3_t end)
{
	float front, back, frac;
	int side;
	vec3_t mid;
	cplane_t *plane;
	float r;

	if (node->contents != CONTENTS_NODE)
	{
		if (node->contents & (CONTENTS_SOLID | CONTENTS_WINDOW))
			return 0.0f;
		return -1.0f;
	}

	plane = node->plane;
	front = DotProduct(start, plane->normal) - plane->dist;
	back = DotProduct(end, plane->normal) - plane->dist;
	side = front < 0;

	if ((back < 0) == side)
		return R_RecursiveShadowPoint(node->children[side], start, end);

	frac = front / (front - back);
	mid[0] = start[0] + (end[0] - start[0]) * frac;
	mid[1] = start[1] + (end[1] - start[1]) * frac;
	mid[2] = start[2] + (end[2] - start[2]) * frac;

	r = R_RecursiveShadowPoint(node->children[side], start, mid);
	if (r >= 0.0f)
		return frac + r * (1.0f - frac);

	r = R_RecursiveShadowPoint(node->children[side ^ 1], mid, end);
	if (r >= 0.0f)
		return frac + r * (1.0f - frac);

	return -1.0f;
}

/*
 * R_CalcBlobShadow
 *
 * Given an entity, computes the ground position and alpha for a blob
 * shadow. Returns out->valid = false if no ground is found.
 */
void
R_CalcBlobShadow(const entity_t *ent, blobshadow_t *out)
{
	float fraction;
	vec3_t end;
	mleaf_t *leaf;

	out->valid = false;

	if (!r_worldmodel)
		return;

	/* Check if entity is inside solid geometry (CONTENTS_WINDOW also counts) */
	leaf = Mod_PointInLeaf(ent->origin, r_worldmodel->nodes);
	if (!leaf || (leaf->contents & (CONTENTS_SOLID | CONTENTS_WINDOW)))
		return;

	VectorCopy(ent->origin, end);
	end[2] -= SHADOW_DISTANCE;

	fraction = R_RecursiveShadowPoint(r_worldmodel->nodes, ent->origin, end);

	if (fraction < 0.0f)
		return;

	out->valid = true;
	out->origin[0] = ent->origin[0];
	out->origin[1] = ent->origin[1];
	out->origin[2] = ent->origin[2] - fraction * SHADOW_DISTANCE;
	out->alpha = 1.0f - fraction;
	out->angle = ent->angles[1];
}

/*
 * R_GenBlobShadowTexture
 *
 * Generates a 32x32 GL_LUMINANCE_ALPHA circular gradient texture for
 * blob shadows. Luminance = 0 (black), Alpha = gradient from center.
 */
void
R_GenBlobShadowTexture(byte **data, int *w, int *h)
{
	int x, y, i;
	const int size = 32;
	float cx, cy, dx, dy, dist, a;
	byte *pixels;

	*w = size;
	*h = size;

	pixels = (byte *)ri.Cvar_Get("tmp", "", 0); /* FIXME: use Z_Malloc */
	pixels = Z_Malloc(size * size * 2);
	*data = pixels;

	cx = (size - 1) * 0.5f;
	cy = (size - 1) * 0.5f;

	for (y = 0, i = 0; y < size; y++)
	{
		for (x = 0; x < size; x++)
		{
			dx = x - cx;
			dy = y - cy;
			dist = sqrtf(dx * dx + dy * dy);

			if (dist > cx)
				a = 0.0f;
			else
				a = 1.0f - dist / cx;

			pixels[i++] = 0;      /* Luminance = black */
			pixels[i++] = (byte)(a * 255.0f);  /* Alpha */
		}
	}
}

/*
 * R_DrawBlobShadows
 *
 * Shared dispatcher: iterates entities, filters, calculates shadow data,
 * and calls the renderer-specific draw_quad callback for each valid shadow.
 */
void
R_DrawBlobShadows(shadow_draw_quad_fn draw_quad)
{
	int i;
	entity_t *ent;
	blobshadow_t shadow;

	if (!r_shadows || r_shadows->value != 1.0f)
		return;
	if (!r_worldmodel)
		return;

	for (i = 0; i < r_newrefdef.num_entities; i++)
	{
		ent = &r_newrefdef.entities[i];

		if (ent->flags & (RF_NOSHADOW | RF_TRANSLUCENT | RF_WEAPONMODEL))
			continue;
		if (ent->flags & RF_BEAM)
			continue;
		if (!ent->model)
			continue;
		if (ent->model->type != mod_alias)
			continue;

		R_CalcBlobShadow(ent, &shadow);

		if (shadow.valid)
			draw_quad(&shadow);
	}

	/*
	 * Synthetic shadow for the local player. In first person the player entity
	 * is not added to r_newrefdef.entities[] (CL_AddPacketEntities skips it
	 * via continue), so we approximate the player's origin from the vieworg.
	 */
	{
		vec3_t player_origin;
		mleaf_t *leaf;

		player_origin[0] = r_newrefdef.vieworg[0];
		player_origin[1] = r_newrefdef.vieworg[1];
		player_origin[2] = r_newrefdef.vieworg[2] - 22.0f;

		leaf = Mod_PointInLeaf(player_origin, r_worldmodel->nodes);
		if (leaf && !(leaf->contents & (CONTENTS_SOLID | CONTENTS_WINDOW)))
		{
			vec3_t end;
			float fraction;

			VectorCopy(player_origin, end);
			end[2] -= SHADOW_DISTANCE;

			fraction = R_RecursiveShadowPoint(r_worldmodel->nodes, player_origin, end);
			if (fraction >= 0.0f)
			{
				shadow.valid = true;
				shadow.origin[0] = player_origin[0];
				shadow.origin[1] = player_origin[1];
				shadow.origin[2] = player_origin[2] - fraction * SHADOW_DISTANCE;
				shadow.alpha = 1.0f - fraction;
				draw_quad(&shadow);
			}
		}
	}
}
