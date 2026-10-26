/*
 * Makroncast - flare editor: aim -> face / flare resolution.
 *
 * PC-only (FLARE_EDITOR). Float-only math (SH-4 rule, harmless on PC).
 */

#include "ed_local.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846f
#endif

typedef struct edict_s edict_t;
extern trace_t SV_Trace(const vec3_t start, const vec3_t mins,
		const vec3_t maxs, const vec3_t end,
		const edict_t *passedict, int contentmask);
extern qboolean SV_WorldReady(void);

/* BSP surface flags excluded from flare placement (same as cook_flares.py). */
#define ED_EXCLUDE_FLAGS (SURF_SKY | SURF_WARP | SURF_TRANS33 | \
		SURF_TRANS66 | SURF_FLOWING | SURF_NODRAW)

static void ED_FaceCenter(msurface_t *surf, vec3_t out);
static qboolean ED_PointOnFace(msurface_t *surf, const vec3_t p);
static void ED_WalAverageColor(const char *texname, byte rgb[3]);
static qboolean ED_AimEntityFace(const vec3_t endpos, vec3_t hit,
		vec3_t center, vec3_t normal, msurface_t **surf_out,
		mleaf_t **leaf_out);
void ED_FlarePick_f(void);

static void
ED_FaceCenter(msurface_t *surf, vec3_t out)
{
	glpoly_t *p;
	int i, n;
	vec3_t sum;

	VectorClear(sum);
	n = 0;

	for (p = surf->polys; p; p = p->next)
	{
		for (i = 0; i < p->numverts; i++)
		{
			sum[0] += p->verts[i][0];
			sum[1] += p->verts[i][1];
			sum[2] += p->verts[i][2];
			n++;
		}
	}

	if (n > 0)
	{
		out[0] = sum[0] / n;
		out[1] = sum[1] / n;
		out[2] = sum[2] / n;
	}
	else
	{
		VectorCopy(surf->plane->normal, out);
	}
}

/*
 * Point-in-face test in texture space (same projection as
 * Mod_CalcSurfaceExtents): robust for any polygon shape.
 */
static qboolean
ED_PointOnFace(msurface_t *surf, const vec3_t p)
{
	float s, t;
	float mins0, maxs0, mins1, maxs1;
	mtexinfo_t *tex;

	tex = surf->texinfo;
	s = p[0] * tex->vecs[0][0] + p[1] * tex->vecs[0][1] +
		p[2] * tex->vecs[0][2] + tex->vecs[0][3];
	t = p[0] * tex->vecs[1][0] + p[1] * tex->vecs[1][1] +
		p[2] * tex->vecs[1][2] + tex->vecs[1][3];

	mins0 = (float)surf->texturemins[0] - 0.5f;
	maxs0 = (float)(surf->texturemins[0] + surf->extents[0]) + 0.5f;
	mins1 = (float)surf->texturemins[1] - 0.5f;
	maxs1 = (float)(surf->texturemins[1] + surf->extents[1]) + 0.5f;

	return (s >= mins0 && s <= maxs0 && t >= mins1 && t <= maxs1);
}

qboolean
ED_AimFace(vec3_t hit, vec3_t center, vec3_t normal,
		msurface_t **surf_out, mleaf_t **leaf_out)
{
	vec3_t end;
	trace_t tr;
	mleaf_t *leaf;
	unsigned int i;
	msurface_t *surf;
	cplane_t *tp;
	if (!SV_WorldReady() || !r_worldmodel || !r_worldmodel->nodes)
		return false;

	VectorMA(r_origin, 8192.0f, vpn, end);
	tr = SV_Trace(r_origin, vec3_origin, vec3_origin, end,
			NULL, MASK_VISIBILITY);

	if (tr.fraction >= 1.0f)
		return false;

	tp = &tr.plane;
	leaf = Mod_PointInLeaf(tr.endpos, r_worldmodel->nodes);

	for (i = 0; i < leaf->nummarksurfaces; i++)
	{
		float nd, dd;

		surf = leaf->firstmarksurface[i];

		if (surf->texinfo->flags & ED_EXCLUDE_FLAGS)
			continue;

		/* BSP face planes point either way (the cooker resolves it
		 * via the face side); accept both orientations. */
		nd = DotProduct(surf->plane->normal, tp->normal);

		if (nd > 0.99f)
		{
			dd = surf->plane->dist - tp->dist;

			if (dd < -1.0f || dd > 1.0f)
				continue;
		}
		else if (nd < -0.99f)
		{
			dd = surf->plane->dist + tp->dist;

			if (dd < -1.0f || dd > 1.0f)
				continue;
		}
		else
		{
			continue;
		}

		if (!ED_PointOnFace(surf, tr.endpos))
			continue;

		ED_FaceCenter(surf, center);
		VectorCopy(surf->plane->normal, normal);

		/* Viewer-facing normal. */
		if (DotProduct(normal, vpn) > 0.0f)
			VectorNegate(normal, normal);

		VectorCopy(tr.endpos, hit);

		if (surf_out)
			*surf_out = surf;
		if (leaf_out)
			*leaf_out = leaf;

		return true;
	}

	/* World missed: the light may live on a brush entity
	 * (func_wall/door/...); the cooker processes those faces too. */
	return ED_AimEntityFace(tr.endpos, hit, center, normal, surf_out, leaf_out);
}

/*
 * Brush-entity face search (func_wall/door/... lights). The world trace
 * already stopped at the entity face; transform the hit point into model
 * space and resolve the face there, then map the result back to world.
 */
static qboolean
ED_AimEntityFace(const vec3_t endpos, vec3_t hit, vec3_t center,
		vec3_t normal, msurface_t **surf_out, mleaf_t **leaf_out)
{
	int e, i;
	vec3_t fwd, right, up, tmp, local, wcenter, wnormal;
	entity_t *ent;
	model_t *mod;
	mleaf_t *leaf;
	msurface_t *surf;

	if (!r_worldmodel || !r_worldmodel->nodes)
		return false;

	for (e = 0; e < r_newrefdef.num_entities; e++)
	{
		float lx, ly, lz;

		ent = &r_newrefdef.entities[e];
		mod = (model_t *)ent->model;

		if (!mod || mod->type != mod_brush || mod == r_worldmodel)
			continue;
		if (!mod->nodes)
			continue;

		AngleVectors(ent->angles, fwd, right, up);
		VectorSubtract(endpos, ent->origin, tmp);
		lx = DotProduct(tmp, fwd);
		ly = -DotProduct(tmp, right);
		lz = DotProduct(tmp, up);

		if (lx < mod->mins[0] - 2.0f || lx > mod->maxs[0] + 2.0f ||
				ly < mod->mins[1] - 2.0f || ly > mod->maxs[1] + 2.0f ||
				lz < mod->mins[2] - 2.0f || lz > mod->maxs[2] + 2.0f)
			continue;

		local[0] = lx;
		local[1] = ly;
		local[2] = lz;
		leaf = Mod_PointInLeaf(local, mod->nodes);

		for (i = 0; (unsigned)i < leaf->nummarksurfaces; i++)
		{
			float pd;

			surf = leaf->firstmarksurface[i];

			if (surf->texinfo->flags & ED_EXCLUDE_FLAGS)
				continue;
			if (!(surf->texinfo->flags & SURF_LIGHT))
				continue;

			pd = DotProduct(surf->plane->normal, local) -
				surf->plane->dist;

			if (pd < -1.5f || pd > 1.5f)
				continue;

			if (!ED_PointOnFace(surf, local))
				continue;

			/* Model -> world (same basis as above, inverted). */
			ED_FaceCenter(surf, tmp);
			wcenter[0] = ent->origin[0] + fwd[0] * tmp[0] -
				right[0] * tmp[1] + up[0] * tmp[2];
			wcenter[1] = ent->origin[1] + fwd[1] * tmp[0] -
				right[1] * tmp[1] + up[1] * tmp[2];
			wcenter[2] = ent->origin[2] + fwd[2] * tmp[0] -
				right[2] * tmp[1] + up[2] * tmp[2];
			wnormal[0] = fwd[0] * surf->plane->normal[0] -
				right[0] * surf->plane->normal[1] +
				up[0] * surf->plane->normal[2];
			wnormal[1] = fwd[1] * surf->plane->normal[0] -
				right[1] * surf->plane->normal[1] +
				up[1] * surf->plane->normal[2];
			wnormal[2] = fwd[2] * surf->plane->normal[0] -
				right[2] * surf->plane->normal[1] +
				up[2] * surf->plane->normal[2];

			if (DotProduct(wnormal, vpn) > 0.0f)
				VectorNegate(wnormal, wnormal);

			VectorCopy(wcenter, center);
			VectorCopy(wnormal, normal);
			VectorCopy(endpos, hit);

			if (surf_out)
				*surf_out = surf;
			if (leaf_out)
				*leaf_out = Mod_PointInLeaf(endpos,
						r_worldmodel->nodes);

			return true;
		}
	}

	return false;
}

/*
 * Style-0 lightmap average (as cook_flares.py sample_lightmap_color),
 * scaled by 0.8 like the cooker so engine intensity stays the source
 * of brightness. Falls back to the WAL texture average, then default.
 */
void
ED_SampleFaceColor(msurface_t *surf, byte rgb[3])
{
	int surfsize, smax, tmax;
	int r_sum, g_sum, b_sum, n, i;
	byte *samples;

	rgb[0] = 255;
	rgb[1] = 240;
	rgb[2] = 200;

	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	surfsize = smax * tmax;
	samples = surf->samples;

	if (samples && surfsize > 0)
	{
		r_sum = 0;
		g_sum = 0;
		b_sum = 0;
		n = 0;

		for (i = 0; i < surfsize; i++)
		{
			r_sum += samples[i * 3];
			g_sum += samples[i * 3 + 1];
			b_sum += samples[i * 3 + 2];
			n++;
		}

		if (n > 0)
		{
			int r_avg, g_avg, b_avg;

			r_avg = (int)(r_sum / n * 0.8f);
			g_avg = (int)(g_sum / n * 0.8f);
			b_avg = (int)(b_sum / n * 0.8f);

			if (r_avg + g_avg + b_avg >= 30)
			{
				rgb[0] = (byte)(r_avg > 255 ? 255 : r_avg);
				rgb[1] = (byte)(g_avg > 255 ? 255 : g_avg);
				rgb[2] = (byte)(b_avg > 255 ? 255 : b_avg);
				return;
			}
		}
	}

	if (surf->texinfo && surf->texinfo->image)
		ED_WalAverageColor(surf->texinfo->image->name, rgb);
}

/*
 * WAL texture average from disk (mirrors the cooker fallback):
 * textures/<basename>.wal, stride-4 sampling, palette lookup.
 */
static void
ED_WalAverageColor(const char *texname, byte rgb[3])
{
	char path[MAX_QPATH];
	const char *base;
	byte *buffer;
	miptex_t *mt;
	int size, width, height, ofs;
	byte *pix;
	int r_sum, g_sum, b_sum, count, i;
	byte pr, pg, pb;

	base = strrchr(texname, '/');
	base = base ? base + 1 : texname;
	Com_sprintf(path, sizeof(path), "textures/%s", base);

	size = FS_LoadFile(path, (void **)&buffer);
	if (size < (int)sizeof(miptex_t) || !buffer)
	{
		if (buffer)
			FS_FreeFile(buffer);
		return;
	}

	mt = (miptex_t *)buffer;
	width = LittleLong((int)mt->width);
	height = LittleLong((int)mt->height);
	ofs = LittleLong((int)mt->offsets[0]);

	if (ofs <= 0 || width <= 0 || height <= 0 ||
			((size - ofs) / height) < width)
	{
		FS_FreeFile(buffer);
		return;
	}

	pix = buffer + ofs;
	r_sum = 0;
	g_sum = 0;
	b_sum = 0;
	count = 0;

	for (i = 0; i < width * height; i += 4)
	{
		Palette_GetRGB(pix[i], &pr, &pg, &pb);

		if (pr > 10 || pg > 10 || pb > 10)
		{
			r_sum += pr;
			g_sum += pg;
			b_sum += pb;
			count++;
		}
	}

	FS_FreeFile(buffer);

	if (count == 0)
		return;

	r_sum = (int)(r_sum / count * 1.2f);
	g_sum = (int)(g_sum / count * 1.2f);
	b_sum = (int)(b_sum / count * 1.2f);

	rgb[0] = (byte)(r_sum > 255 ? 255 : r_sum);
	rgb[1] = (byte)(g_sum > 255 ? 255 : g_sum);
	rgb[2] = (byte)(b_sum > 255 ? 255 : b_sum);
}

/*
 * Screen-space flare picking. Offset from the crosshair in NDC,
 * compared against the flare's own angular size (no margin: what you
 * cover is what you pick), 12 px minimum target, distance cap.
 * Nearest candidate wins; repeating the command cycles through them.
 */
int
ED_PickFlare(float maxdist)
{
	int cand[MAX_FLARES];
	float cdist[MAX_FLARES];
	int n, i, j, k, found, tmpi;
	float tmpf;
	vec3_t view;
	float z, halfx, halfy, nx, ny, off, thr;
	float minthr;

	if (!r_flares || r_numflares <= 0)
		return -1;

	halfx = tanf(r_newrefdef.fov_x * (float)M_PI / 360.0f);
	halfy = tanf(r_newrefdef.fov_y * (float)M_PI / 360.0f);
	minthr = 12.0f / (float)r_newrefdef.width;
	n = 0;

	for (i = 0; i < r_numflares; i++)
	{
		VectorSubtract(r_flares[i].origin, r_origin, view);
		z = DotProduct(view, vpn);

		if (z <= 0.1f || z > maxdist)
			continue;

		nx = DotProduct(view, vright) / (z * halfx);
		ny = DotProduct(view, vup) / (z * halfy);
		off = sqrtf(nx * nx + ny * ny);

		thr = (float)r_flares[i].size * 0.005f;

		if (thr < minthr)
			thr = minthr;

		if (off > thr)
			continue;

		cand[n] = i;
		cdist[n] = z;
		n++;
	}

	if (n == 0)
		return -1;

	/* Insertion sort by depth (nearest first). */
	for (i = 1; i < n; i++)
	{
		tmpi = cand[i];
		tmpf = cdist[i];
		j = i - 1;

		while (j >= 0 && cdist[j] > tmpf)
		{
			cand[j + 1] = cand[j];
			cdist[j + 1] = cdist[j];
			j--;
		}

		cand[j + 1] = tmpi;
		cdist[j + 1] = tmpf;
	}

	/* Cycle when the current selection heads the list. */
	found = -1;

	for (k = 0; k < n; k++)
	{
		if (cand[k] == ed_selected)
		{
			found = k;
			break;
		}
	}

	if (found >= 0)
		return cand[(found + 1) % n];

	return cand[0];
}

void
ED_FlarePick_f(void)
{
	int idx;
	float maxdist;

	maxdist = 1024.0f;

	if (Cmd_Argc() > 1)
		maxdist = (float)atof(Cmd_Argv(1));

	idx = ED_PickFlare(maxdist);

	if (idx < 0)
	{
		Com_Printf("[FLARE-ED] No flare under the crosshair.\n");
		return;
	}

	ed_selected = idx;

	/* Full-bright feedback: the pick is visible immediately. */
	if (idx >= 0 && idx < MAX_FLARES)
		r_flarefade[idx] = 1.0f;

	ED_PrintFlare(idx);
}
