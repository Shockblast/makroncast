/*
 * Makroncast - r_merge.c
 *
 * EXPERIMENTAL, uncommitted prototype scaffolding.
 *
 * Measures how many world surfaces could be fused if coplanar faces with
 * the same texture were merged at bake time. MEASUREMENT ONLY: never
 * mutates geometry, only prints an estimate. Gated by r_merge_surfaces
 * (0 = off, otherwise report after each map load).
 *
 * Fusion groups: non-warp, non-sky faces sharing (plane, texinfo, styles).
 * Two estimates are reported:
 *   - cota: every group fused into one surface (ignores disjointness).
 *   - conexa: only faces linked by shared interior edges are fused
 *     (union-find over surfedge adjacency). This is the realistic one.
 *
 * Disk saving model (MCB1 sections): 36 B per absorbed face
 * (32 RFACE + 4 RMARKSURF) + 16 B per interior edge
 * (8 REDGE + 2x4 RSURFEDGE). RAM saving model: sizeof(msurface_t)
 * per absorbed face + the glpoly bytes those faces hold today
 * (upper bound: the fused surface keeps 1 poly per island).
 *
 * NOTE: the real fusion needs a baker change (re-baked extents +
 * repacked lightdata + multi-leaf marksurface indexing + triangulation
 * of concave fused polys). This file only answers "how much is there".
 */

#include "r_shared.h"
#include "../../../common/header/files.h"
#include "../../../common/header/memory.h"

static model_t *merge_model;
static int *merge_locals; /* numsurfaces -> mergeable index or -1 */

static int
Merge_Find(int *parent, int a)
{
	while (parent[a] != a)
	{
		parent[a] = parent[parent[a]];
		a = parent[a];
	}

	return a;
}

static void
Merge_Union(int *parent, int a, int b)
{
	int ra = Merge_Find(parent, a);
	int rb = Merge_Find(parent, b);

	if (ra != rb)
	{
		parent[ra] = rb;
	}
}

static int
Merge_KeyCmp(const void *pa, const void *pb)
{
	int a = *(const int *)pa;
	int b = *(const int *)pb;
	msurface_t *sa = merge_model->surfaces + a;
	msurface_t *sb = merge_model->surfaces + b;
	uintptr_t keya[2], keyb[2];
	uint32_t sta, stb;

	keya[0] = (uintptr_t)sa->plane;
	keya[1] = (uintptr_t)sa->texinfo;
	keyb[0] = (uintptr_t)sb->plane;
	keyb[1] = (uintptr_t)sb->texinfo;
	Mem_Copy(&sta, sa->styles, sizeof(sta));
	Mem_Copy(&stb, sb->styles, sizeof(stb));

	if (keya[0] != keyb[0])
	{
		return (keya[0] < keyb[0]) ? -1 : 1;
	}

	if (keya[1] != keyb[1])
	{
		return (keya[1] < keyb[1]) ? -1 : 1;
	}

	if (sta != stb)
	{
		return (sta < stb) ? -1 : 1;
	}

	return 0;
}

void
R_MergeStats_Report(model_t *loadmodel)
{
	int i, k, n, m, ngroups, interior, islands;
	int *order, *parent, *runid, *edge_first, *seen;
	int *stamp;
	int curstamp, polys_bytes, msurf_save, disk_save, ram_poly;
	msurface_t *s;
	glpoly_t *p;

	n = loadmodel->numsurfaces;

	if (n <= 0 || !loadmodel->surfaces || !loadmodel->surfedges)
	{
		return;
	}

	merge_locals = Mem_AllocTagged((size_t)n * sizeof(*merge_locals), TAG_TEMP);

	if (!merge_locals)
	{
		return;
	}

	m = 0;

	for (i = 0; i < n; i++)
	{
		s = loadmodel->surfaces + i;

		if (!s->texinfo || (s->texinfo->flags & (SURF_WARP | SURF_SKY)))
		{
			merge_locals[i] = -1;
		}
		else
		{
			merge_locals[i] = m++;
		}
	}

	if (m < 2 || loadmodel->numsurfedges <= 0)
	{
		Com_Printf("[merge] %s: surfaces=%d mergeable=%d (nothing to fuse)\n",
				loadmodel->name, n, m);
		Mem_Free(merge_locals);
		merge_locals = NULL;
		return;
	}

	order = Mem_AllocTagged((size_t)m * sizeof(*order), TAG_TEMP);
	parent = Mem_AllocTagged((size_t)m * sizeof(*parent), TAG_TEMP);
	runid = Mem_AllocTagged((size_t)m * sizeof(*runid), TAG_TEMP);
	seen = Mem_AllocTagged((size_t)m * sizeof(*seen), TAG_TEMP);
	edge_first = Mem_AllocTagged((size_t)loadmodel->numsurfedges * sizeof(*edge_first), TAG_TEMP);

	if (!order || !parent || !runid || !seen || !edge_first)
	{
		goto free_all;
	}

	for (i = 0; i < m; i++)
	{
		parent[i] = i;
		runid[i] = -1;
		seen[i] = 0;
	}

	Mem_Zero(edge_first, (size_t)loadmodel->numsurfedges * sizeof(*edge_first));

	/* Order mergeable faces so equal keys form contiguous runs. */
	k = 0;

	for (i = 0; i < n; i++)
	{
		if (merge_locals[i] >= 0)
		{
			order[k++] = i;
		}
	}

	merge_model = loadmodel;
	qsort(order, (size_t)m, sizeof(*order), Merge_KeyCmp);

	/* Assign run ids. */
	ngroups = 0;

	for (i = 0; i < m; i++)
	{
		if (i == 0 || Merge_KeyCmp(&order[i - 1], &order[i]) != 0)
		{
			ngroups++;
		}

		runid[merge_locals[order[i]]] = ngroups - 1;
	}

	/* Union-find over interior edges: an edge seen twice inside the
	 * same run is interior (disappears on fusion); seen from two
	 * different runs it is a group border (stays). */
	interior = 0;

	for (i = 0; i < m; i++)
	{
		int surfnum = order[i];
		int local = merge_locals[surfnum];
		int run = runid[local];

		s = loadmodel->surfaces + surfnum;

		for (k = 0; k < s->numedges; k++)
		{
			int ei = loadmodel->surfedges[s->firstedge + k];
			int o;

			if (ei < 0)
			{
				ei = -ei;
			}

			if (ei >= loadmodel->numsurfedges)
			{
				continue;
			}

			o = edge_first[ei];

			if (o == 0)
			{
				edge_first[ei] = local + 1;
			}
			else if (o > 0)
			{
				if (runid[o - 1] == run)
				{
					Merge_Union(parent, local, o - 1);
					interior++;
				}

				edge_first[ei] = -1; /* consumed */
			}
		}
	}

	/* Distinct islands (connected components) across all runs. */
	islands = 0;
	curstamp = 1;

	for (i = 0; i < m; i++)
	{
		int r = Merge_Find(parent, i);

		if (seen[r] != curstamp)
		{
			seen[r] = curstamp;
			islands++;
		}
	}

	/* Exact glpoly bytes held by mergeable faces today (upper bound of
	 * the poly saving: each fused island keeps 1 poly). */
	polys_bytes = 0;

	for (i = 0; i < m; i++)
	{
		s = loadmodel->surfaces + order[i];

		for (p = s->polys; p; p = p->next)
		{
			polys_bytes += (sizeof(glpoly_t) +
				(p->numverts - 4) * VERTEXSIZE * (int)sizeof(float) + 31) & ~31;
		}
	}

	msurf_save = (m - islands) * (int)sizeof(msurface_t);
	disk_save = (m - islands) * 36 + interior * 16;
	ram_poly = polys_bytes; /* cota sup, ver nota arriba */

	Com_Printf("[merge] %s: surf=%d mergeables=%d grupos=%d islas=%d absorbibles=%d (cota %d) aristas_int=%d\n",
			loadmodel->name, n, m, ngroups, islands, m - islands, m - ngroups, interior);
	Com_Printf("[merge] ahorro disco~=%d KB | RAM msurf~=%d KB + glpoly(cota)=%d KB\n",
			disk_save / 1024, msurf_save / 1024, ram_poly / 1024);

free_all:
	merge_model = NULL;

	if (merge_locals)
	{
		Mem_Free(merge_locals);
		merge_locals = NULL;
	}

	if (order)
	{
		Mem_Free(order);
	}

	if (parent)
	{
		Mem_Free(parent);
	}

	if (runid)
	{
		Mem_Free(runid);
	}

	if (seen)
	{
		Mem_Free(seen);
	}

	if (edge_first)
	{
		Mem_Free(edge_first);
	}
}
