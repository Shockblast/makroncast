/*
 * Makroncast - models.c wrapper
 * 
 * This file wraps the original Yamagi Quake II models.c to apply
 * Dreamcast-specific overrides while maintaining the original logic
 * for MD2/SP2 loading.
 */

#include "../ref_shared.h"
#include "../../../common/header/memory.h"

// 1. Rename original functions during inclusion to avoid collisions
#define Mod_LoadNodes Yamagi_Mod_LoadNodes
#define Mod_NumberLeafs Yamagi_Mod_NumberLeafs
#define Mod_SetParent Yamagi_Mod_SetParent

#include "../../../../yquake2/src/client/refresh/files/models.c"

#undef Mod_LoadNodes
#undef Mod_NumberLeafs
#undef Mod_SetParent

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
		for (int j=0 ; j<3 ; j++)
		{
			out->minmaxs[j] = LittleShort (in->mins[j]);
			out->minmaxs[3+j] = LittleShort (in->maxs[j]);
		}

		out->plane = planes + LittleLong (in->planenum);
		out->firstsurface = LittleShort (in->firstface);
		out->numsurfaces = LittleShort (in->numfaces);
		out->contents = CONTENTS_NODE;

		for (int j=0 ; j<2 ; j++)
		{
			int v;

			v = LittleLong (in->children[j]);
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
