/*
 * Makroncast - models.c wrapper
 * 
 * This file wraps the original Yamagi Quake II models.c to apply
 * Dreamcast-specific overrides while maintaining the original logic
 * for MD2/SP2 loading.
 */

#include "r_shared.h"
#include "../../../common/header/memory.h"

// 1. Rename original functions during inclusion to avoid collisions
#define Mod_LoadNodes Yamagi_Mod_LoadNodes
#define Mod_NumberLeafs Yamagi_Mod_NumberLeafs
#define Mod_SetParent Yamagi_Mod_SetParent
#define Mod_LoadPlanes Yamagi_Mod_LoadPlanes
#define Mod_CalcLumpHunkSize Yamagi_Mod_CalcLumpHunkSize
#define Mod_PointInLeaf Yamagi_Mod_PointInLeaf
#define Mod_LoadVertexes Yamagi_Mod_LoadVertexes
#define Mod_LoadTexinfo Yamagi_Mod_LoadTexinfo

#include "../../../../yquake2/src/client/refresh/files/models.c"

#undef Mod_LoadNodes
#undef Mod_NumberLeafs
#undef Mod_SetParent
#undef Mod_LoadPlanes
#undef Mod_CalcLumpHunkSize
#undef Mod_PointInLeaf
#undef Mod_LoadVertexes
#undef Mod_LoadTexinfo

// 2. Optimized Makroncast Implementation

/*
=================
Mod_NumberLeafs
=================
*/
static void
Mod_NumberLeafs(mleaf_t *leafs, mnode_t *node, int *r_leaftovis, int *r_vistoleaf,
	int *numvisleafs)
{
	if (node->contents != CONTENTS_NODE)
	{
		mleaf_t *leaf;
		int leafnum;

		leaf = (mleaf_t *)node;
		leafnum = leaf - leafs;
		if (leaf->contents & CONTENTS_SOLID)
		{
			return;
		}

		r_leaftovis[leafnum] = *numvisleafs;
		r_vistoleaf[*numvisleafs] = leafnum;
		(*numvisleafs) ++;
		return;
	}

	Mod_NumberLeafs(leafs, node->children[0], r_leaftovis, r_vistoleaf,
		numvisleafs);
	Mod_NumberLeafs(leafs, node->children[1], r_leaftovis, r_vistoleaf,
		numvisleafs);
}

/*
=================
Mod_SetParent
=================
*/
static void
Mod_SetParent(mnode_t *node, mnode_t *parent)
{
	node->parent = parent;
	if (node->contents != CONTENTS_NODE)
		return;
	Mod_SetParent (node->children[0], node);
	Mod_SetParent (node->children[1], node);
}

/*
=================
Mod_LoadNodes
=================
*/
void
Mod_LoadNodes(const char *name, cplane_t *planes, int numplanes, mleaf_t *leafs,
	int numleafs, mnode_t **nodes, int *numnodes, const byte *mod_base,
	const lump_t *l)
{
	int	*r_leaftovis, *r_vistoleaf;
	int	i, count, numvisleafs;
	dnode_t	*in;
	mnode_t	*out;

	// DC: Use dynamic memory to avoid stack overflow (MAX_MAP_LEAFS * 4 * 2 = 64KB)
	r_leaftovis = Mem_AllocTagged(MAX_MAP_LEAFS * sizeof(int), TAG_RENDER_TEMP);
	r_vistoleaf = Mem_AllocTagged(MAX_MAP_LEAFS * sizeof(int), TAG_RENDER_TEMP);

	if (!r_leaftovis || !r_vistoleaf) {
		Com_Error(ERR_DROP, "Mod_LoadNodes: Failed to allocate temp vis buffers");
	}

	in = (void *)(mod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
		Com_Error (ERR_DROP, "MOD_LoadNodes: funny lump size in %s",name);
	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc (count*sizeof(mnode_t));

	*nodes = out;
	*numnodes = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		out->minmaxs[0] = in->mins[0];
		out->minmaxs[1] = in->mins[1];
		out->minmaxs[2] = in->mins[2];
		out->minmaxs[3] = in->maxs[0];
		out->minmaxs[4] = in->maxs[1];
		out->minmaxs[5] = in->maxs[2];

		out->plane = planes + in->planenum;
		out->firstsurface = in->firstface;
		out->numsurfaces = in->numfaces;
		out->contents = CONTENTS_NODE;

		for (int j=0 ; j<2 ; j++)
		{
			int v = in->children[j];
			if (v >= 0)
				out->children[j] = *nodes + v;
			else
				out->children[j] = (mnode_t *)(leafs + (-1 - v));
		}
	}

	Mod_SetParent (*nodes, NULL);	// [Makroncast Fix: Set parent pointers for R_MarkLeaves]

	numvisleafs = 0;
	Mod_NumberLeafs (leafs, *nodes, r_leaftovis, r_vistoleaf, &numvisleafs);

	Z_Free(r_leaftovis);
	Z_Free(r_vistoleaf);
}

/*
=================
Mod_LoadPlanes

Makroncast Optimization: Removed the redundant count*2 allocation.
Each plane is loaded once. extra is used for skybox (6 planes).
=================
*/
void
Mod_LoadPlanes(const char *name, cplane_t **planes, int *numplanes,
	const byte *mod_base, const lump_t *l, int extra)
{
	int i;
	cplane_t	*out;
	dplane_t 	*in;
	int			count;

	in = (void *)(mod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "Mod_LoadPlanes: funny lump size in %s", name);
	}

	count = l->filelen / sizeof(*in);
	
	/* DC: Removed the *2 waste. Only allocate what is strictly needed. */
	out = Hunk_Alloc((count + extra) * sizeof(*out));

	*planes = out;
	*numplanes = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		out->normal[0] = in->normal[0];
		out->normal[1] = in->normal[1];
		out->normal[2] = in->normal[2];
		out->dist = in->dist;
		out->type = in->type;
		out->signbits = (in->normal[0] < 0) | ((in->normal[1] < 0) << 1) | ((in->normal[2] < 0) << 2);
	}
}

/*
=================
Mod_CalcLumpHunkSize

Makroncast Standard: Uses HUNK_ALIGN_SIZE macro instead of manual bitwise operations.
=================
*/
int
Mod_CalcLumpHunkSize(const lump_t *l, int inSize, int outSize, int extra)
{
	if (l->filelen % inSize)
	{
		return 0;
	}

	int count = l->filelen / inSize + extra;
	int size = count * outSize;

	/* Use the project-wide alignment macro for the Dreamcast Hunk */
	return HUNK_ALIGN_SIZE(size);
}

/*
===============
Mod_PointInLeaf
===============
*/
mleaf_t *
Mod_PointInLeaf(const vec3_t p, mnode_t *node)
{
	if (!node)
	{
		Com_Error(ERR_DROP, "Mod_PointInLeaf: bad node.");
		return NULL;
	}

	while (1)
	{
		float d;
		cplane_t *plane;

		if (node->contents != CONTENTS_NODE)
		{
			return (mleaf_t *)node;
		}

		// [Makroncast Optimization]
		// Prefetch children nodes while the FPU is busy calculating the DotProduct.
		// This hides memory latency for the next hop in the BSP tree.
		Sys_Prefetch(node->children[0]);
		Sys_Prefetch(node->children[1]);

		plane = node->plane;
		d = DotProduct(p, plane->normal) - plane->dist;

		if (d > 0)
		{
			node = node->children[0];
		}
		else
		{
			node = node->children[1];
		}
	}

	return NULL; /* never reached */
}

/*
=================
Mod_LoadVertexes
=================
*/
void
Mod_LoadVertexes(const char *name, mvertex_t **vertexes, int *numvertexes,
	const byte *mod_base, const lump_t *l, int extra)
{
	dvertex_t	*in;
	mvertex_t	*out;
	int	count;

	in = (void *)(mod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "Mod_LoadVertexes: funny lump size in %s", name);
	}

	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc((count + extra) * sizeof(*out));

	// DC: Use memset/memcpy to bypass endian loops
	memset(out, 0, (count + extra) * sizeof(*out));

	*vertexes = out;
	*numvertexes = count;

	// Since Dreamcast is Little Endian, we can bulk copy the vertex positions
	// dvertex_t and mvertex_t both have float position[3] as their first members.
	// [Makroncast Optimization] Use Store Queues for fast bulk transfer.
	Sys_SQCopy(out, in, count * sizeof(dvertex_t));
}

/*
=================
Mod_LoadTexinfo

Makroncast Wrapper: Calls the original Yamagi loader, then validates
all animation chain next-pointers to prevent out-of-bounds access.
=================
*/
void
Mod_LoadTexinfo(const char *name, mtexinfo_t **texinfo, int *numtexinfo,
    const byte *mod_base, const lump_t *l, findimage_t find_image,
    struct image_s *notexture, int extra)
{
	Yamagi_Mod_LoadTexinfo(name, texinfo, numtexinfo, mod_base, l,
		find_image, notexture, extra);

	int count = *numtexinfo;
	mtexinfo_t *base = *texinfo;

	/* Validate next pointers and recompute numframes */
	for (int i = 0; i < count; i++)
	{
		ptrdiff_t off = base[i].next ? (mtexinfo_t *)base[i].next - base : 0;
		if (off < 0 || off >= count)
		{
			base[i].next = NULL;
		}

		/* Recompute numframes for this entry */
		base[i].numframes = 1;
		mtexinfo_t *step;
		for (step = base[i].next; step && step != &base[i]; step = step->next)
		{
			base[i].numframes++;
		}
	}
}
