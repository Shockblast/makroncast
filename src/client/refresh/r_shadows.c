/*
 * Makroncast - r_shadows.c
 *
 * Blob Shadows (r_shadows == 1): simple circular shadows projected onto
 * the ground, inspired by Quake 3's cg_shadows == 1.
 *
 * Uses CM_BoxTrace (collision system, available in common.h) to find the
 * ground below each entity — same approach Q3 uses via trap_CM_BoxTrace.
 */

#include "r_shared.h"

#define SHADOW_DISTANCE 128
#define MAX_BLOB_SHADOWS 24

/*
 * R_CalcBlobShadow
 *
 * Given an entity, traces down SHADOW_DISTANCE units using CM_BoxTrace
 * (the real collision system, same one Q3 uses). Returns out->valid = false
 * if no ground is found or the entity starts inside solid.
 *
 * Shadow radius is scaled by entity height: default 24 for a normal player
 * (56 units tall), scaled up for larger entities.
 */
void
R_CalcBlobShadow(const entity_t *ent, blobshadow_t *out)
{
	trace_t trace;
	vec3_t start, end;
	float height;
	const float base_radius = 24.0f;
	static const vec3_t mins = {-15, -15, 0}, maxs = {15, 15, 2};

	out->valid = false;

	if (!r_worldmodel)
		return;

	VectorCopy(ent->origin, start);
	start[2] += 2.0f;

	VectorCopy(start, end);
	end[2] -= SHADOW_DISTANCE;

	trace = CM_BoxTrace(start, end, mins, maxs,
		r_worldmodel->firstnode, MASK_SOLID);

	if (trace.fraction == 1.0f || trace.startsolid || trace.allsolid)
		return;

	out->valid = true;
	VectorCopy(trace.endpos, out->origin);
	VectorCopy(trace.plane.normal, out->normal);
	out->alpha = 1.0f - trace.fraction;
	out->angle = ent->angles[1];

	/* Scale shadow radius by model width + padding */
	if (ent->model)
	{
		float w;
		w = ent->model->maxs[0] - ent->model->mins[0];
		height = ent->model->maxs[1] - ent->model->mins[1];
		if (height > w) w = height;
		out->radius = w * 0.5f + 8.0f;
	}
	else
	{
		out->radius = base_radius;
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
	int i, count = 0;
	entity_t *ent;
	blobshadow_t shadow;

	if (!r_shadows || r_shadows->value != 1.0f)
		return;
	if (!r_worldmodel)
		return;

	for (i = 0; i < r_newrefdef.num_entities && count < MAX_BLOB_SHADOWS; i++)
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
		if (ent->model->maxs[0] - ent->model->mins[0] < 16.0f &&
			ent->model->maxs[1] - ent->model->mins[1] < 16.0f)
			continue;

		R_CalcBlobShadow(ent, &shadow);

		if (shadow.valid)
		{
			draw_quad(&shadow);
			count++;
		}
	}

	/*
	 * Synthetic shadow for the local player (TEST: fixed position, no trace).
	 * If shadow disappears at certain angles, problem is in the renderer.
	 * If it stays visible, problem is in CM_BoxTrace.
	 */
	if (count < MAX_BLOB_SHADOWS)
	{
		shadow.valid = true;
		shadow.origin[0] = r_newrefdef.vieworg[0];
		shadow.origin[1] = r_newrefdef.vieworg[1];
		shadow.origin[2] = r_newrefdef.vieworg[2] - 50.0f;
		VectorSet(shadow.normal, 0, 0, 1);
		shadow.alpha = 1.0f;
		shadow.radius = 24.0f;
		draw_quad(&shadow);
	}
}
