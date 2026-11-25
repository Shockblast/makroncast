/*
 * Makroncast - r_shadows.c
 *
 * Blob Shadows (r_shadows == 2): simple circular shadows projected onto
 * the ground, inspired by Quake 3's cg_shadows == 1.
 *
 * Uses CM_BoxTrace (collision system, available in common.h) to find the
 * ground below each entity - same approach Q3 uses via trap_CM_BoxTrace.
 */

#include "r_shared.h"
#include "../../../common/header/memory.h"

#define SHADOW_DISTANCE 128
#define MAX_BLOB_SHADOWS 64

/* Priority of an entity for shadow reservation: the local player always
   keeps a shadow even when the pool is full (explosions spawn many temp
   entities that used to push it out). Order: me > other players >
   monsters > items > everything else. Lower numbers = higher priority
   in the replacement sort below. */
static int
R_BlobPriority(const entity_t *ent)
{
	const char *n = ent->model->name;

	if (ent->flags & RF_VIEWERMODEL) return 4;
	if (!strncmp(n, "players/", 8)) return 3;
	if (!strncmp(n, "models/monsters/", 16)) return 2;
	if (!strncmp(n, "models/items/", 13)) return 1;
	return 0;
}

/*
 * Blob shadow selection pool. Stored as a named buffer in the zone
 * (managed heap) via the ram backend, persisting across vid_restart.
 * Holds up to MAX_BLOB_SHADOWS shadows plus their priorities.
 */
typedef struct {
	blobshadow_t items[MAX_BLOB_SHADOWS];
	int priority[MAX_BLOB_SHADOWS];
} blobpool_t;

static mem_buffer_t blob_pool_buf;
static blobpool_t *blob_pool;

static blobpool_t *
R_BlobPool(void)
{
	if (!blob_pool_buf)
	{
		blob_pool_buf = Mem_BufferCreateDynamic("r_blob_shadows",
			sizeof(blobpool_t), sizeof(blobpool_t), TAG_RENDERER);
		blob_pool = Mem_BufferData(blob_pool_buf);
	}
	return blob_pool;
}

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

	/* Opacity: r_shadow_alpha at ground level, fading to 0.1 as the
	   entity gets higher (trace.fraction grows with height). */
	if (r_shadow_alpha)
	{
		out->alpha = r_shadow_alpha->value
			- (r_shadow_alpha->value - 0.1f) * trace.fraction;
	}
	else
	{
		out->alpha = 0.75f - 0.25f * trace.fraction;
	}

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
 *
 * When more than r_max_blob_shadows shadows are valid, higher-priority
 * entities (player, other players, monsters, items) displace lower-priority
 * ones so the local player never loses its shadow during heavy scenes.
 */
void
R_DrawBlobShadows(shadow_draw_quad_fn draw_quad)
{
	int i, count, cap, j;
	entity_t *ent;
	blobshadow_t shadow;
	int prio;
	blobpool_t *pool;
	vec3_t delta;
	float maxdist2;

	if (!r_shadows || r_shadows->value != 2.0f)
		return;
	/* Entity-derived pass: hidden together with the entities so
	 * r_drawentities 0 isolates the world cost (both renderers call
	 * this outside their DrawEntitiesOnList early-out). */
	if (!r_drawentities || !r_drawentities->value)
		return;
	if (!r_worldmodel)
		return;
	if (!r_max_blob_shadows)
		return;

	cap = (int)r_max_blob_shadows->value;
	if (cap < 1)
		cap = 1;
	if (cap > MAX_BLOB_SHADOWS)
		cap = MAX_BLOB_SHADOWS;

	/* TA budget guard: blob shadows submit late in the TR list, so a horde
	 * scene can fill the vertex buffer / TR bins before they draw and the
	 * whole pass vanishes at once (it comes back as soon as the load
	 * drops, e.g. aiming at a few monsters). Far shadows are tiny on
	 * screen, so cull them first. 0 = unlimited (old behavior). */
	if (r_shadow_dist && r_shadow_dist->value > 0.0f)
		maxdist2 = r_shadow_dist->value * r_shadow_dist->value;
	else
		maxdist2 = -1.0f;

	pool = R_BlobPool();
	if (!pool)
		return;

	count = 0;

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
		if (ent->model->maxs[0] - ent->model->mins[0] < 16.0f &&
			ent->model->maxs[1] - ent->model->mins[1] < 16.0f)
			continue;

		if (maxdist2 >= 0.0f)
		{
			VectorSubtract(ent->origin, r_origin, delta);
			if (DotProduct(delta, delta) > maxdist2)
				continue;
		}

		R_CalcBlobShadow(ent, &shadow);

		if (!shadow.valid)
			continue;

		prio = R_BlobPriority(ent);

		if (count < cap)
		{
			pool->items[count] = shadow;
			pool->priority[count] = prio;
			count++;
		}
		else
		{
			/* pool full: replace the lowest-priority slot if this one wins */
			int minj = 0;
			for (j = 1; j < cap; j++)
			{
				if (pool->priority[j] < pool->priority[minj])
					minj = j;
			}
			if (prio > pool->priority[minj])
			{
				pool->items[minj] = shadow;
				pool->priority[minj] = prio;
			}
		}
	}

	for (i = 0; i < count; i++)
	{
		draw_quad(&pool->items[i]);
	}
}