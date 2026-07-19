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
#define Mod_LoadMD2 Yamagi_Mod_LoadMD2

#include "../../../../yquake2/src/client/refresh/files/models.c"

#undef Mod_LoadNodes
#undef Mod_NumberLeafs
#undef Mod_SetParent
#undef Mod_LoadPlanes
#undef Mod_CalcLumpHunkSize
#undef Mod_PointInLeaf
#undef Mod_LoadVertexes
#undef Mod_LoadTexinfo
#undef Mod_LoadMD2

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

// 3. Wrapper: Mod_LoadMD2 with OOB fix for num_glcmds == 0

void *
Mod_LoadMD2(const char *mod_name, const void *buffer, int modfilelen,
	vec3_t mins, vec3_t maxs, struct image_s **skins, findimage_t find_image,
	modtype_t *type)
{
	dmdl_t		*pinmodel, *pheader;
	dtriangle_t	*pintri, *pouttri;
	dstvert_t	*pinst, *poutst;
	int		*pincmd, *poutcmd;
	void	*extradata;
	int		version;
	int		ofs_end;
	int		i, j;

	pinmodel = (dmdl_t *)buffer;

	version = LittleLong(pinmodel->version);
	if (version != ALIAS_VERSION)
	{
		Com_Printf("%s: %s has wrong version number (%i should be %i)",
			__func__, mod_name, version, ALIAS_VERSION);
		return NULL;
	}

	ofs_end = LittleLong(pinmodel->ofs_end);
	if (ofs_end < 0 || ofs_end > modfilelen)
	{
		Com_Printf("%s: model %s file size(%d) too small, should be %d",
			__func__, mod_name, modfilelen, ofs_end);
		return NULL;
	}

	extradata = Hunk_Begin(modfilelen);
	pheader = Hunk_Alloc(ofs_end);

	for (i = 0; i < (int)(sizeof(dmdl_t) / sizeof(int)); i++)
		((int *)pheader)[i] = LittleLong(((int *)buffer)[i]);

	if (pheader->skinheight > MAX_LBM_HEIGHT)
	{
		Com_Printf("%s: model %s has a skin taller than %d",
			__func__, mod_name, MAX_LBM_HEIGHT);
		return NULL;
	}

	if (pheader->num_xyz <= 0)
	{
		Com_Printf("%s: model %s has no vertices", __func__, mod_name);
		return NULL;
	}

	if (pheader->num_xyz > MAX_VERTS)
	{
		Com_Printf("%s: model %s has too many vertices", __func__, mod_name);
		return NULL;
	}

	if (pheader->num_st <= 0)
	{
		Com_Printf("%s: model %s has no st vertices", __func__, mod_name);
		return NULL;
	}

	if (pheader->num_tris <= 0)
	{
		Com_Printf("%s: model %s has no triangles", __func__, mod_name);
		return NULL;
	}

	if (pheader->num_frames <= 0)
	{
		Com_Printf("%s: model %s has no frames", __func__, mod_name);
		return NULL;
	}

	if (pheader->num_skins > MAX_MD2SKINS)
	{
		Com_Printf("%s has too many skins (%i > %i), extra sprites will be ignored\n",
			mod_name, pheader->num_skins, MAX_MD2SKINS);
		pheader->num_skins = MAX_MD2SKINS;
	}

	pinst = (dstvert_t *)((byte *)pinmodel + pheader->ofs_st);
	poutst = (dstvert_t *)((byte *)pheader + pheader->ofs_st);

	for (i = 0; i < pheader->num_st; i++)
	{
		poutst[i].s = LittleShort(pinst[i].s);
		poutst[i].t = LittleShort(pinst[i].t);
	}

	pintri = (dtriangle_t *)((byte *)pinmodel + pheader->ofs_tris);
	pouttri = (dtriangle_t *)((byte *)pheader + pheader->ofs_tris);

	for (i = 0; i < pheader->num_tris; i++)
	{
		for (j = 0; j < 3; j++)
		{
			pouttri[i].index_xyz[j] = LittleShort(pintri[i].index_xyz[j]);
			pouttri[i].index_st[j] = LittleShort(pintri[i].index_st[j]);
		}
	}

	for (i = 0; i < pheader->num_frames; i++)
	{
		daliasframe_t *pinframe, *poutframe;

		pinframe = (daliasframe_t *)((byte *)pinmodel
			+ pheader->ofs_frames + i * pheader->framesize);
		poutframe = (daliasframe_t *)((byte *)pheader
			+ pheader->ofs_frames + i * pheader->framesize);

		memcpy(poutframe->name, pinframe->name, sizeof(poutframe->name));
		for (j = 0; j < 3; j++)
		{
			poutframe->scale[j] = LittleFloat(pinframe->scale[j]);
			poutframe->translate[j] = LittleFloat(pinframe->translate[j]);
		}
		memcpy(poutframe->verts, pinframe->verts,
			pheader->num_xyz * sizeof(dtrivertx_t));
	}

	pincmd = (int *)((byte *)pinmodel + pheader->ofs_glcmds);
	poutcmd = (int *)((byte *)pheader + pheader->ofs_glcmds);
	for (i = 0; i < pheader->num_glcmds; i++)
	{
		poutcmd[i] = LittleLong(pincmd[i]);
	}

	if (pheader->num_glcmds > 0 && poutcmd[pheader->num_glcmds - 1] != 0)
	{
		Com_Printf("%s: Entity %s has possible last element issues with %d verts.\n",
			__func__, mod_name, poutcmd[pheader->num_glcmds - 1]);
	}

	memcpy((char *)pheader + pheader->ofs_skins, (char *)pinmodel + pheader->ofs_skins,
		pheader->num_skins * MAX_SKINNAME);
	for (i = 0; i < pheader->num_skins; i++)
	{
		skins[i] = find_image((char *)pheader + pheader->ofs_skins + i * MAX_SKINNAME,
			it_skin);
	}

	*type = mod_alias;

	mins[0] = -32;
	mins[1] = -32;
	mins[2] = -32;
	maxs[0] = 32;
	maxs[1] = 32;
	maxs[2] = 32;

	return extradata;
}
