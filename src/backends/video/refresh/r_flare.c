#include "r_flare.h"
#include "../../../common/header/memory.h"
#include <string.h>

mk_flare_entry_t *r_flares = NULL;
int               r_numflares = 0;

/* Shared flare fade state + occlusion logic (renderer-agnostic). */
#define FLARE_FADE_RATE    0.2f
float r_flarefade[MAX_FLARES];

image_t *r_flaretex;
image_t *r_lenstex;
static int r_flaretex_generation = -1;

void R_InitFlares(void) {
	if (!r_flares) {
		// Allocate a static buffer of 1024 entries in GlobalPersist tagged with TAG_RENDERER
		r_flares = (mk_flare_entry_t *)Z_TagMalloc(MAX_FLARES * sizeof(mk_flare_entry_t), TAG_RENDERER);
	}
	R_ClearFlares();
}

void R_ClearFlares(void) {
	r_numflares = 0;
	if (r_flares) {
		Mem_Zero(r_flares, MAX_FLARES * sizeof(mk_flare_entry_t));
	}
	Mem_Zero(r_flarefade, sizeof(r_flarefade));
}

void R_LoadMapFlares(const char *mapname) {
	char name[MAX_QPATH];
	byte *buffer = NULL;
	int len;

	R_InitFlares();

	if (!mapname || !mapname[0])
		return;

	Com_sprintf(name, sizeof(name), "maps/%s.flare", mapname);
	len = FS_LoadFile(name, (void **)&buffer);

	if (len < (int)sizeof(mk_flare_header_t) || !buffer) {
		if (buffer)
			FS_FreeFile(buffer);
		return;
	}

	mk_flare_header_t *hdr = (mk_flare_header_t *)buffer;

	if (memcmp(hdr->magic, MK_FLARE_MAGIC, 4) != 0 || hdr->version != MK_FLARE_VERSION) {
		Com_Printf("[FLARE] Corrupt file or incompatible version: %s\n", name);
		FS_FreeFile(buffer);
		return;
	}

	int count = (int)hdr->num_flares;
	if (count > MAX_FLARES) {
		count = MAX_FLARES;
	}

	if (len >= (int)(sizeof(mk_flare_header_t) + count * sizeof(mk_flare_entry_t))) {
		mk_flare_entry_t *entries = (mk_flare_entry_t *)(buffer + sizeof(mk_flare_header_t));
		memcpy(r_flares, entries, count * sizeof(mk_flare_entry_t));
		r_numflares = count;
		Com_Printf("[FLARE] Loaded %d light flares from %s\n", r_numflares, name);
	} else {
		Com_Printf("[FLARE] Inconsistent file size: %s\n", name);
	}

	FS_FreeFile(buffer);
}

qboolean R_IsFlareVisible(const vec3_t vieworg, const mk_flare_entry_t *flare) {
	return flare ? true : false;
}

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
void R_LoadFlareTextures(void)
{
	if (r_flaretex && r_flaretex_generation == R_GetImageGeneration())
		return;

	r_flaretex_generation = R_GetImageGeneration();
	r_flaretex = R_FindImage("sprites/flare", it_pic);
	if (!r_flaretex)
		r_flaretex = R_FindImage("sprites/flare0", it_pic);
	if (!r_flaretex)
		r_flaretex = r_notexture;
	r_lenstex = R_FindImage("sprites/lens", it_pic);
	if (!r_lenstex)
		r_lenstex = r_flaretex;
	if (!r_lenstex)
		r_lenstex = r_notexture;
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
float R_FlareOcclusionTarget(const mk_flare_entry_t *fl, float dist)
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
		extern qboolean SV_WorldReady(void);

		/* During a map change the server collision tree (sv_areanodes) is
		   zeroed and rebuilt; tracing into the half-cleared world crashes
		   (SV_AreaEdicts_r). Skip the LOS test until the server world is
		   ready again. */
		if (!SV_WorldReady())
			return 1;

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