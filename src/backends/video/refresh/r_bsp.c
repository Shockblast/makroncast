/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * Model loading and caching. Includes the .bsp file format
 *
 * =======================================================================
 */

#include "r_shared.h"
#include "../../../common/header/files.h"
#include "../../../common/header/memory.h"
#include "../../../common/header/mcbsp.h"

/* MCBSP fast path (r_mcbsp.c) */

/* model_t management moved to r_model.c */

//===============================================================================

/* Mod management moved to r_model.c */

/* Mod_Init moved to r_model.c */

/*
 * Loads in a model for the given name
 */
/* Mod_ForName moved to r_model.c */

static void
Mod_LoadSubmodels (model_t *loadmodel, byte *mod_base, lump_t *l)
{
	dmodel_t *in;
	model_t	*out;
	int i, j, count;

	in = (void *)(mod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "%s: funny lump size in %s",
				__func__, loadmodel->name);
	}

	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc(count * sizeof(*out));

	loadmodel->submodels = out;
	loadmodel->numsubmodels = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		if (i == 0)
		{
			/* copy parent as template for first model */
			Mem_Copy(out, loadmodel, sizeof(*out));
		}
		else
		{
			/* copy first as template for model */
			Mem_Move(out, loadmodel->submodels, sizeof(*out));
		}

		Com_sprintf (out->name, sizeof(out->name), "*%d", i);

		for (j = 0; j < 3; j++)
		{
			/* spread the mins / maxs by a pixel */
			out->mins[j] = LittleFloat(in->mins[j]) - 1;
			out->maxs[j] = LittleFloat(in->maxs[j]) + 1;
			out->origin[j] = LittleFloat(in->origin[j]);
		}

		out->radius = Mod_RadiusFromBounds(out->mins, out->maxs);
		out->firstnode = LittleLong (in->headnode);
		out->firstmodelsurface = LittleLong (in->firstface);
		out->nummodelsurfaces = LittleLong (in->numfaces);
		// visleafs
		out->numleafs = 0;
		//  check limits
		if (out->firstnode >= loadmodel->numnodes ||
			(out->firstnode < 0 &&
			 (((long)-1 - (long)out->firstnode) >= (long)loadmodel->numleafs ||
			  out->nummodelsurfaces > 0)) ||
			out->firstmodelsurface < 0 ||
			out->nummodelsurfaces < 0 ||
			out->firstmodelsurface > loadmodel->numsurfaces ||
			out->nummodelsurfaces > loadmodel->numsurfaces - out->firstmodelsurface)
		{
			Com_Error(ERR_DROP, "%s: Inline model %i has bad ranges",
					__func__, i);
		}
	}
}

/*
 * Fills in s->texturemins[] and s->extents[]
 */
static void
Mod_CalcSurfaceExtents(model_t *loadmodel, msurface_t *s)
{
	float mins[2], maxs[2], val;
	int i, j, e;
	mvertex_t *v;
	mtexinfo_t *tex;
	int bmins[2], bmaxs[2];

	mins[0] = mins[1] = 999999;
	maxs[0] = maxs[1] = -99999;

	tex = s->texinfo;

	for (i = 0; i < s->numedges; i++)
	{
		e = loadmodel->surfedges[s->firstedge + i];

		if (e >= 0)
		{
			v = &loadmodel->vertexes[loadmodel->edges[e].v[0]];
		}
		else
		{
			v = &loadmodel->vertexes[loadmodel->edges[-e].v[1]];
		}

		for (j = 0; j < 2; j++)
		{
			val = v->position[0] * tex->vecs[j][0] +
				  v->position[1] * tex->vecs[j][1] +
				  v->position[2] * tex->vecs[j][2] +
				  tex->vecs[j][3];

			if (val < mins[j])
			{
				mins[j] = val;
			}

			if (val > maxs[j])
			{
				maxs[j] = val;
			}
		}
	}

	for (i = 0; i < 2; i++)
	{
		bmins[i] = floor(mins[i] / 16);
		bmaxs[i] = ceil(maxs[i] / 16);

		s->texturemins[i] = bmins[i] * 16;
		s->extents[i] = (bmaxs[i] - bmins[i]) * 16;
	}
}

static int calcTexinfoAndFacesSize(byte *mod_base, const lump_t *fl, const lump_t *tl)
{
	dface_t* face_in = (void *)(mod_base + fl->fileofs);
	texinfo_t* texinfo_in = (void *)(mod_base + tl->fileofs);

	if (fl->filelen % sizeof(*face_in) || tl->filelen % sizeof(*texinfo_in))
	{
		// will error out when actually loading it
		return 0;
	}

	int ret = 0;

	int face_count = fl->filelen / sizeof(*face_in);
	int texinfo_count = tl->filelen / sizeof(*texinfo_in);

	{
		// out = Hunk_Alloc(count * sizeof(*out));
		int baseSize = face_count * sizeof(msurface_t);
		baseSize = HUNK_ALIGN_SIZE(baseSize);
		ret += baseSize;

		int ti_size = texinfo_count * sizeof(mtexinfo_t);
		ti_size = HUNK_ALIGN_SIZE(ti_size);
		ret += ti_size;
	}

	int numWarpFaces = 0;

	for (int surfnum = 0; surfnum < face_count; surfnum++, face_in++)
	{
		int numverts = LittleShort(face_in->numedges);
		int ti = LittleShort(face_in->texinfo);
		if ((ti < 0) || (ti >= texinfo_count))
		{
			return 0; // will error out
		}
		int texFlags = LittleLong(texinfo_in[ti].flags);

		/* set the drawing flags */
		if (texFlags & SURF_WARP)
		{
			if (numverts > 60)
				return 0; // will error out in R_SubdividePolygon()

			// GL3_SubdivideSurface(out, loadmodel); /* cut up polygon for warps */
			// for each (pot. recursive) call to R_SubdividePolygon():
			//   sizeof(glpoly_t) + ((numverts - 4) + 2) * sizeof(gl3_3D_vtx_t)

			// this is tricky, how much is allocated depends on the size of the surface
			// which we don't know (we'd need the vertices etc to know, but we can't load
			// those without allocating...)
			// so we just count warped faces and use a generous estimate below

			++numWarpFaces;
		}
		else
		{
			// LM_BuildPolygonFromSurface(out);
			// => poly = Hunk_Alloc(sizeof(glpoly_t) + (numverts - 4) * VERTEXSIZE * sizeof(float));
			int polySize = GLPolySize(numverts);
			polySize = HUNK_ALIGN_SIZE(polySize);
			ret += polySize;
		}
	}

	// yeah, this is a bit hacky, but it looks like for each warped face
	// 256-55000 bytes are allocated (usually on the lower end),
	// so just assume 48k per face to be safe
	ret += numWarpFaces * MEM_KB(48);
	ret += MEM_KB(256); // and 256KB extra just in case (REDUCED from 5MB)
	ret += LM_EARCLIP_SLACK; /* ear-clipped tris (r_fanrotate path) */

	return ret;
}

static void
Mod_LoadFaces(model_t *loadmodel, byte *mod_base, lump_t *l)
{
	dface_t *in;
	msurface_t *out;
	int i, count, surfnum;
	int planenum, side;
	int ti;
	msurface_t **sorted;
	int nsorted, k;

	in = (void *)(mod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "%s: funny lump size in %s",
				__func__, loadmodel->name);
	}

	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc(count * sizeof(*out));

	loadmodel->surfaces = out;
	loadmodel->numsurfaces = count;

	/* First pass: set all face properties and sample pointers BEFORE
	   building the atlas. */
	for (surfnum = 0; surfnum < count; surfnum++, in++, out++)
	{
		out->firstedge = LittleLong(in->firstedge);
		out->numedges = LittleShort(in->numedges);
		out->flags = 0;
		out->polys = NULL;
		out->entity = NULL;

		planenum = LittleShort(in->planenum);
		side = LittleShort(in->side);

		if (side)
			out->flags |= SURF_PLANEBACK;

		if (planenum < 0 || planenum >= loadmodel->numplanes)
			Com_Error(ERR_DROP, "%s: Incorrect %d planenum.", __func__, planenum);
		out->plane = loadmodel->planes + planenum;

		ti = LittleShort(in->texinfo);
		if ((ti < 0) || (ti >= loadmodel->numtexinfo))
			Com_Error(ERR_DROP, "%s: bad texinfo number", __func__);
		out->texinfo = loadmodel->texinfo + ti;

		Mod_CalcSurfaceExtents(loadmodel, out);

		for (i = 0; i < MAXLIGHTMAPS; i++)
			out->styles[i] = in->styles[i];

		i = LittleLong(in->lightofs);
		out->samples = (i == -1 || !loadmodel->lightdata || i < 0 ||
			i >= loadmodel->lightdata_filelen) ?
			NULL : loadmodel->lightdata + i;

		if (out->texinfo->flags & SURF_WARP)
		{
			out->flags |= SURF_DRAWTURB;
			out->extents[0] = 16384; out->extents[1] = 16384;
			out->texturemins[0] = -8192; out->texturemins[1] = -8192;
			R_SubdivideSurface(loadmodel, out);
		}

		if (r_fixsurfsky->value && (out->texinfo->flags & SURF_SKY))
			out->flags |= SURF_DRAWSKY;
	}

	/* Second pass: build the lightmap atlas */
	in = (void *)(mod_base + l->fileofs);
	out = loadmodel->surfaces;

	LM_BeginBuildingLightmaps(loadmodel);

	/* Allocate large surfaces first (fewer atlases, less VRAM).
	 * Polygon construction stays in map order below. */
	sorted = NULL;
	nsorted = 0;
	if (count > 0)
	{
		sorted = (msurface_t **)Mem_AllocTagged(
			(size_t)count * sizeof(*sorted), TAG_TEMP);
		if (sorted)
			nsorted = R_LMSortLitSurfaces(loadmodel, sorted, count);
	}

	if (sorted)
	{
		for (k = 0; k < nsorted; k++)
			LM_CreateSurfaceLightmap(sorted[k]);

		Mem_Free(sorted);
	}
	else
	{
		/* Sorted-array alloc failed: bake unsorted (more atlases,
		 * still correct) instead of silently dropping the bake. */
		Com_Printf("LM bake: sorted array alloc failed, baking unsorted\n");
		out = loadmodel->surfaces;
		for (i = 0; i < count; i++, out++)
		{
			if (out->texinfo->flags & (SURF_SKY | SURF_TRANS33 | SURF_TRANS66 | SURF_WARP))
				continue;
			LM_CreateSurfaceLightmap(out);
		}
		out = loadmodel->surfaces;
	}

	for (surfnum = 0; surfnum < count; surfnum++, in++, out++)
	{
		if (!(out->texinfo->flags & SURF_WARP))
			LM_BuildPolygonFromSurface(loadmodel, out);
	}

	LM_EndBuildingLightmaps();
}

static void
Mod_LoadLeafs(model_t *loadmodel, byte *mod_base, lump_t *l, qboolean share_tree)
{
	dleaf_t *in;
	mleaf_t *out;
	mnode_t *shared_nodes = NULL;
	mleaf_t *shared_leafs = NULL;
	int shared_nn = 0, shared_nl = 0;
	int i, j, count, p;

	in = (void *)(mod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "%s: funny lump size in %s",
				__func__, loadmodel->name);
	}

	count = l->filelen / sizeof(*in);

	if (share_tree)
	{
		if (!CM_GetBspTree(&shared_nodes, &shared_nn, &shared_leafs,
				&shared_nl) || (shared_nl != count))
		{
			Com_Error(ERR_DROP, "Mod_LoadLeafs: shared BSP tree mismatch");
		}
		out = shared_leafs;
	}
	else
	{
		out = Hunk_Alloc(count * sizeof(*out));
	}

	loadmodel->leafs = out;
	loadmodel->numleafs = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		unsigned firstleafface;

		for (j = 0; j < 3; j++)
		{
			out->minmaxs[j] = LittleShort(in->mins[j]);
			out->minmaxs[3 + j] = LittleShort(in->maxs[j]);
		}

		p = LittleLong(in->contents);
		out->contents = p;

		out->cluster = LittleShort(in->cluster);
		out->area = LittleShort(in->area);
		if (out->cluster < -1 ||
			(out->cluster >= 0 && loadmodel->vis &&
			 out->cluster >= loadmodel->vis->numclusters))
		{
			Com_Error(ERR_DROP, "%s: bad leaf cluster %d in %s",
				__func__, out->cluster, loadmodel->name);
		}

		// make unsigned long from signed short
		firstleafface = LittleShort(in->firstleafface) & 0xFFFF;
		out->nummarksurfaces = LittleShort(in->numleaffaces) & 0xFFFF;

		out->firstmarksurface = loadmodel->marksurfaces + firstleafface;
		if ((firstleafface + out->nummarksurfaces) > loadmodel->nummarksurfaces)
		{
			Com_Error(ERR_DROP, "%s: wrong marksurfaces position in %s",
				__func__, loadmodel->name);
		}
	}
}

static void
Mod_LoadMarksurfaces(model_t *loadmodel, byte *mod_base, lump_t *l)
{
	int i, j, count;
	short *in;
	msurface_t **out;

	in = (void *)(mod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "%s: funny lump size in %s",
				__func__, loadmodel->name);
	}

	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc(count * sizeof(*out));

	loadmodel->marksurfaces = out;
	loadmodel->nummarksurfaces = count;

	for (i = 0; i < count; i++)
	{
		j = LittleShort(in[i]);

		if ((j < 0) || (j >= loadmodel->numsurfaces))
		{
			Com_Error(ERR_DROP, "%s: bad surface number",
					__func__);
		}

		out[i] = loadmodel->surfaces + j;
	}
}

void
Mod_LoadBrushModelImplementation(model_t *mod, void *buffer, int modfilelen)
{
	int i;
	dheader_t *header;
	byte *mod_base;

	if (mod != mod_known)
	{
		Com_Error(ERR_DROP, "%s: Loaded a brush model after the world", __func__);
	}

	if (modfilelen < (int)sizeof(dheader_t))
	{
		Com_Error(ERR_DROP, "%s: %s has a truncated BSP header",
			__func__, mod->name);
	}

	header = (dheader_t *)buffer;

	i = LittleLong(header->version);

	if (i != BSPVERSION)
	{
		Com_Error(ERR_DROP, "%s: %s has wrong version number (%i should be %i)",
				__func__, mod->name, i, BSPVERSION);
	}

	for (i = 0; i < HEADER_LUMPS; i++)
	{
		int ofs = LittleLong(header->lumps[i].fileofs);
		int len = LittleLong(header->lumps[i].filelen);
		if (ofs < 0 || len < 0 || ofs > modfilelen ||
			len > modfilelen - ofs)
		{
			Com_Error(ERR_DROP, "%s: %s has an out-of-range lump %d",
				__func__, mod->name, i);
		}
	}

	/* swap all the lumps */
	mod_base = (byte *)header;

	for (i = 0; i < sizeof(dheader_t) / 4; i++)
	{
		((int *)header)[i] = LittleLong(((int *)header)[i]);
	}

	// calculate the needed hunksize from the lumps
	int leaf_count = header->lumps[LUMP_LEAFS].filelen / (int)sizeof(dleaf_t);
	int node_count = header->lumps[LUMP_NODES].filelen / (int)sizeof(dnode_t);
	qboolean share_tree = (header->lumps[LUMP_LEAFS].filelen % (int)sizeof(dleaf_t) == 0) &&
		(header->lumps[LUMP_NODES].filelen % (int)sizeof(dnode_t) == 0) &&
		Mod_SharedBspTreeMatches(mod->name, node_count, leaf_count);
	int hunkSize = 0;
	hunkSize += Mod_CalcLumpHunkSize(&header->lumps[LUMP_VERTEXES], sizeof(dvertex_t), sizeof(mvertex_t), 0);
	hunkSize += Mod_CalcLumpHunkSize(&header->lumps[LUMP_EDGES], sizeof(dedge_t), sizeof(medge_t), 0);
	hunkSize += sizeof(medge_t) + 31; // for count+1 in Mod_LoadEdges()
	int surfEdgeCount = (header->lumps[LUMP_SURFEDGES].filelen+sizeof(int)-1)/sizeof(int);
	if(surfEdgeCount < MAX_MAP_SURFEDGES) // else it errors out later anyway
		hunkSize += Mod_CalcLumpHunkSize(&header->lumps[LUMP_SURFEDGES], sizeof(int), sizeof(int), 0);
	hunkSize += Mod_CalcLumpHunkSize(&header->lumps[LUMP_LIGHTING], 1, 1, 0);
	hunkSize += Mod_CalcLumpHunkSize(&header->lumps[LUMP_PLANES], sizeof(dplane_t), sizeof(cplane_t), 0);
	hunkSize += calcTexinfoAndFacesSize(mod_base, &header->lumps[LUMP_FACES], &header->lumps[LUMP_TEXINFO]);
	hunkSize += Mod_CalcLumpHunkSize(&header->lumps[LUMP_LEAFFACES], sizeof(short), sizeof(msurface_t *), 0); // yes, out is indeed a pointer!
	hunkSize += Mod_CalcLumpHunkSize(&header->lumps[LUMP_VISIBILITY], 1, 1, 0);
	if (!share_tree)
	{
		hunkSize += Mod_CalcLumpHunkSize(&header->lumps[LUMP_LEAFS], sizeof(dleaf_t), sizeof(mleaf_t), 0);
		hunkSize += Mod_CalcLumpHunkSize(&header->lumps[LUMP_NODES], sizeof(dnode_t), sizeof(mnode_t), 0);
	}
	hunkSize += Mod_CalcLumpHunkSize(&header->lumps[LUMP_MODELS], sizeof(dmodel_t), sizeof(model_t), 0);

	mod->extradata = Hunk_Begin(hunkSize);
	mod->type = mod_brush;
	mod->ringverts = NULL;
	mod->numringverts = 0;

	/* reset the ear-clip hunk guard (fresh map load) */
	LM_EarClipReset();

	/* load into heap */
	Mod_LoadVertexes(mod->name, &mod->vertexes, &mod->numvertexes, mod_base,
		&header->lumps[LUMP_VERTEXES], 0);
	Mod_LoadEdges(mod->name, &mod->edges, &mod->numedges,
		mod_base, &header->lumps[LUMP_EDGES], 1);
	Mod_LoadSurfedges(mod->name, &mod->surfedges, &mod->numsurfedges,
		mod_base, &header->lumps[LUMP_SURFEDGES], 0);
	mod->lightdata_filelen = header->lumps[LUMP_LIGHTING].filelen;
	r_lightdata565 = false;
	Mod_LoadLighting(&mod->lightdata, mod_base, &header->lumps[LUMP_LIGHTING]);

	Mod_LoadPlanes (mod->name, &mod->planes, &mod->numplanes,
		mod_base, &header->lumps[LUMP_PLANES], 0);
	Mod_LoadTexinfo(mod->name, &mod->texinfo, &mod->numtexinfo,
		mod_base, &header->lumps[LUMP_TEXINFO], (findimage_t)R_FindImage,
		r_notexture, 0, &mod->texnames);

	Mod_LoadFaces(mod, mod_base, &header->lumps[LUMP_FACES]);
	Mod_LoadMarksurfaces(mod, mod_base, &header->lumps[LUMP_LEAFFACES]);
	Mod_LoadVisibility (&mod->vis, mod_base, &header->lumps[LUMP_VISIBILITY]);
	Mod_LoadLeafs(mod, mod_base, &header->lumps[LUMP_LEAFS], share_tree);
	Mod_LoadNodes(mod->name, mod->planes, mod->numplanes, mod->leafs,
		mod->numleafs, &mod->nodes, &mod->numnodes, mod_base,
		&header->lumps[LUMP_NODES], share_tree);
	Mod_LoadSubmodels (mod, mod_base, &header->lumps[LUMP_MODELS]);
	mod->numframes = 2; /* regular and alternate animation */

	/* Register the world model only once the surfaces/nodes are fully
	   loaded. If set earlier, the loading plaque (SCR_UpdateScreen) can
	   render while r_worldmodel->nodes/surfaces are still being filled,
	   and R_RecursiveWorldNode walks partially-loaded (garbage) data. */
	r_worldmodel = mod;
}



/* Mod_FreeAll moved to r_model.c */

/* R_RegisterModel moved to r_model.c */
