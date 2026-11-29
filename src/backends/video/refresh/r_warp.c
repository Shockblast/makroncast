/*
 * Makroncast - r_warp.c
 * 
 * [Unified Warp & Turbulence Tables]
 */

#include "r_shared.h"
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define MAX_SUBDIVIDE_VERTS 60

/* Warp-subdivision load stats (experimental scaffolding, see r_merge.c).
 * Reset per map load, reported once faces are built. */
static int r_warp_faces;
static int r_warp_subpolys;
static int r_warp_bytes;

void
R_WarpStats_Reset(void)
{
	r_warp_faces = 0;
	r_warp_subpolys = 0;
	r_warp_bytes = 0;
}

void
R_WarpStats_Report(const char *mapname)
{
	float subd = 64.0f;

	if (r_subdivide_size)
	{
		subd = r_subdivide_size->value;
	}

	Com_Printf("[warp] %s: warp faces=%d subpolys=%d polys-RAM=%d KB (r_subdivide_size=%.0f)\n",
			mapname, r_warp_faces, r_warp_subpolys, r_warp_bytes / 1024, subd);
}

/* Tessellation step for the warp cut-up. Q2 vanilla uses 64; exposed as a
 * cvar so the VRAM/RAM cost of water subdivision can be tested live.
 * Clamped: values outside [16..512] fall back to 64. */
static float
R_SubdivSize(void)
{
	float v = 64.0f;

	if (r_subdivide_size)
	{
		v = r_subdivide_size->value;
	}

	if (v < 16.0f || v > 512.0f)
	{
		v = 64.0f;
	}

	return v;
}

float r_turbsin[WARP_CYCLE];

/* Brightness-slider span the unlit water gray is normalized against.
 * Mirrors the video menu (vid_gamma 0.1-2.0). Shared by both renderers
 * so GL and PVR liquids track the slider identically. */
#define WATER_GAMMA_MIN 0.1f
#define WATER_GAMMA_MAX 2.0f

float
R_WaterBrightness(void)
{
	float g = (vid_gamma) ? vid_gamma->value : 1.0f;
	float b;

	if (g < WATER_GAMMA_MIN)
		g = WATER_GAMMA_MIN;
	if (g > WATER_GAMMA_MAX)
		g = WATER_GAMMA_MAX;
	b = (g - WATER_GAMMA_MIN) / (WATER_GAMMA_MAX - WATER_GAMMA_MIN);
	if (b * 255.0f < 1.0f)
		return 1.0f / 255.0f;
	if (b > 1.0f)
		b = 1.0f;
	return b;
}

/* Face being subdivided (glpoly_t chain target). Shared by the GL and PVR
 * builds: R_SubdivideSurface builds the warped poly chain during map load. */
msurface_t *warpface;

/**
 * R_InitWarpTables: Initializes shared normalized sinusoidal tables 
 * for both OpenGL and Software renderers.
 * 
 * The table contains values from -1.0 to 1.0.
 */
void R_InitWarpTables(void)
{
	int i;
	for (i = 0; i < WARP_CYCLE; i++)
	{
		r_turbsin[i] = (float)sin((float)i * 2.0f * M_PI / (float)WARP_CYCLE);
	}
}

/**
 * R_GetTurbSin: Returns a scaled sine value from the shared table.
 */
float R_GetTurbSin(int index, float amplitude)
{
	return r_turbsin[index & (WARP_CYCLE - 1)] * amplitude;
}

/*============================================================================
 * Turbulent-surface subdivision (shared: GL + PVR)
 *
 * Breaks a SURF_WARP polygon up along axial 64-unit boundaries so the
 * animated sine warp of the texture coordinates (the Quake turb effect) can
 * be done per-sub-poly. The subdivided pieces chain off msurface_t::polys;
 * renderer-agnostic -- only builds glpoly_t.
 *==========================================================================*/

static void
R_BoundPoly(int numverts, float *verts, vec3_t mins, vec3_t maxs)
{
	int i, j;
	float *v;

	mins[0] = mins[1] = mins[2] = 9999;
	maxs[0] = maxs[1] = maxs[2] = -9999;
	v = verts;

	for (i = 0; i < numverts; i++)
	{
		for (j = 0; j < 3; j++, v++)
		{
			if (*v < mins[j])
				mins[j] = *v;
			if (*v > maxs[j])
				maxs[j] = *v;
		}
	}
}

void
R_SubdividePolygon(int numverts, float *verts)
{
	int i, j, k;
	vec3_t mins, maxs;
	float m, subd;
	float *v;
	vec3_t front[64], back[64];
	int f, b;
	float dist[64];
	float frac;
	glpoly_t *poly;
	float s, t;
	vec3_t total;
	float total_s, total_t;

	if (numverts > MAX_SUBDIVIDE_VERTS)
	{
		Com_Error(ERR_DROP, "%s: numverts = %i", __func__, numverts);
	}

	R_BoundPoly(numverts, verts, mins, maxs);

	subd = R_SubdivSize();

	for (i = 0; i < 3; i++)
	{
		m = (mins[i] + maxs[i]) * 0.5f;
		m = subd * floorf(m / subd + 0.5f);

		if (maxs[i] - m < 8)
			continue;
		if (m - mins[i] < 8)
			continue;

		/* cut it */
		v = verts + i;

		for (j = 0; j < numverts; j++, v += 3)
			dist[j] = *v - m;

		/* wrap cases */
		dist[j] = dist[0];
		v -= i;
		VectorCopy(verts, v);

		f = b = 0;
		v = verts;

		for (j = 0; j < numverts; j++, v += 3)
		{
			if (dist[j] >= 0)
			{
				VectorCopy(v, front[f]);
				f++;
			}
			if (dist[j] <= 0)
			{
				VectorCopy(v, back[b]);
				b++;
			}
			if ((dist[j] == 0) || (dist[j + 1] == 0))
				continue;
			if ((dist[j] > 0) != (dist[j + 1] > 0))
			{
				/* clip point */
				frac = dist[j] / (dist[j] - dist[j + 1]);

				for (k = 0; k < 3; k++)
				{
					front[f][k] = back[b][k] = v[k] + frac * (v[3 + k] - v[k]);
				}
				f++;
				b++;
			}
		}

		R_SubdividePolygon(f, front[0]);
		R_SubdividePolygon(b, back[0]);
		return;
	}

	/* add a point in the center to help keep warp valid */
	poly = Hunk_Alloc(sizeof(glpoly_t) + ((numverts - 4) + 2) * VERTEXSIZE * sizeof(float));
	r_warp_subpolys++;
	r_warp_bytes += (sizeof(glpoly_t) + ((numverts - 4) + 2) * VERTEXSIZE * (int)sizeof(float) + 31) & ~31;
	poly->next = warpface->polys;
	warpface->polys = poly;
	poly->numverts = numverts + 2;
	VectorClear(total);
	total_s = 0;
	total_t = 0;

	for (i = 0; i < numverts; i++, verts += 3)
	{
		VectorCopy(verts, poly->verts[i + 1]);
		s = DotProduct(verts, warpface->texinfo->vecs[0]);
		t = DotProduct(verts, warpface->texinfo->vecs[1]);

		total_s += s;
		total_t += t;
		VectorAdd(total, verts, total);

		poly->verts[i + 1][3] = s;
		poly->verts[i + 1][4] = t;
	}

	VectorScale(total, (1.0 / numverts), poly->verts[0]);
	poly->verts[0][3] = total_s / numverts;
	poly->verts[0][4] = total_t / numverts;

	/* copy first vertex to last */
	Mem_Copy(poly->verts[i + 1], poly->verts[1], sizeof(poly->verts[0]));
}

void
R_SubdivideSurface(model_t *loadmodel, msurface_t *fa)
{
	vec3_t verts[64];
	int numverts;
	int i;
	int lindex;
	float *vec;

	warpface = fa;
	r_warp_faces++;

	/* convert edges back to a normal polygon */
	numverts = 0;

	for (i = 0; i < fa->numedges; i++)
	{
		lindex = loadmodel->surfedges[fa->firstedge + i];

		if (lindex > 0)
			vec = loadmodel->vertexes[loadmodel->edges[lindex].v[0]].position;
		else
			vec = loadmodel->vertexes[loadmodel->edges[-lindex].v[1]].position;

		VectorCopy(vec, verts[numverts]);
		numverts++;
	}

	R_SubdividePolygon(numverts, verts[0]);
}
