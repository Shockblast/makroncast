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
 * Surface generation and drawing
 *
 * =======================================================================
 */

/*
 * Makroncast - r_world.c
 *
 * Shared world traversal (renderer-agnostic half of the world pass).
 *
 * The PVS walk builds per-image texture chains (image->texturechain) and
 * the translucent chain (r_alpha_surfaces) that BOTH renderers consume --
 * the GL1 renderer draws them in R_DrawTextureChains/R_DrawAlphaSurfaces,
 * the PVR renderer in pvr_surf.c. One copy of the walk.
 *
 * The GL-only lightmap chain rebuild (gl_lms.lightmap_surfaces) stays in
 * gl_surf.c (it is GL state); the walk here only touches shared structures.
 */

#include "r_shared.h"
#include "../../../common/header/files.h"
#include "../../../common/header/memory.h"

/* Shared globals the walk needs (defined here on every build; gl_surf.c and
 * pvr_surf.c use them through the externs in r_shared.h). */
vec3_t modelorg;                    /* relative to viewpoint */
msurface_t *r_alpha_surfaces;       /* translucent chain */

/*
 * Mark the leaves and nodes that are in the PVS for the current cluster.
 */
void
R_MarkLeaves(void)
{
	if ((r_oldviewcluster == r_viewcluster) &&
		(r_oldviewcluster2 == r_viewcluster2) &&
		!r_novis->value &&
		(r_viewcluster != -1))
	{
		return;
	}

	/* development aid to let you run around
	   and see exactly where the pvs ends */
	if (r_lockpvs->value)
	{
		return;
	}

	const byte *vis;
	byte fatvis[MAX_MAP_LEAFS / 8];
	mnode_t *node;
	int i, c;
	mleaf_t *leaf;
	int cluster;

	r_visframecount++;
	r_oldviewcluster = r_viewcluster;
	r_oldviewcluster2 = r_viewcluster2;

	if (r_novis->value || (r_viewcluster == -1) || !r_worldmodel->vis)
	{
		/* mark everything */
		for (i = 0; i < r_worldmodel->numleafs; i++)
		{
			r_worldmodel->leafs[i].visframe = r_visframecount;
		}

		for (i = 0; i < r_worldmodel->numnodes; i++)
		{
			r_worldmodel->nodes[i].visframe = r_visframecount;
		}

		return;
	}

	vis = Mod_ClusterPVS(r_viewcluster, r_worldmodel);

	/* may have to combine two clusters because of solid water boundaries */
	if (r_viewcluster2 != r_viewcluster)
	{
		int nclusters = r_worldmodel->vis->numclusters;
		if (nclusters < 0 || nclusters > MAX_MAP_LEAFS)
			nclusters = MAX_MAP_LEAFS;
		Mem_Zero(fatvis, sizeof(fatvis));
		if (vis)
			Mem_Copy(fatvis, vis, (nclusters + 7) / 8);
		vis = Mod_ClusterPVS(r_viewcluster2, r_worldmodel);
		if (vis)
		{
			c = (nclusters + 31) / 32;
			for (i = 0; i < c; i++)
			{
				uint32_t a, b;
				Mem_Copy(&a, fatvis + i * 4, sizeof(a));
				Mem_Copy(&b, vis + i * 4, sizeof(b));
				a |= b;
				Mem_Copy(fatvis + i * 4, &a, sizeof(a));
			}
		}

		vis = fatvis;
	}

	for (i = 0, leaf = r_worldmodel->leafs;
		 i < r_worldmodel->numleafs;
		 i++, leaf++)
	{
		cluster = leaf->cluster;

		if (cluster == -1)
		{
			continue;
		}

		if (vis[cluster >> 3] & (1 << (cluster & 7)))
		{
			node = (mnode_t *)leaf;

			do
			{
				if (node->visframe == r_visframecount)
				{
					break;
				}

				node->visframe = r_visframecount;
				node = node->parent;
			}
			while (node);
		}
	}
}

/*
 * PVS + BSP walk that marks visible surfaces into per-image chains
 * (image->texturechain) and the translucent chain (r_alpha_surfaces).
 */
void
R_RecursiveWorldNode(entity_t *currententity, mnode_t *node)
{
	int c, side, sidebit;
	cplane_t *plane;
	msurface_t *surf, **mark;
	mleaf_t *pleaf;
	float dot;
	image_t *image;

	if (node->contents == CONTENTS_SOLID)
	{
		return; /* solid */
	}

	if (node->visframe != r_visframecount)
	{
		return;
	}

	if (r_cull->value && R_CullBox(node->minmaxs, node->minmaxs + 3, frustum))
	{
		return;
	}

	/* if a leaf node, draw stuff */
	if (node->contents != CONTENTS_NODE)
	{
		pleaf = (mleaf_t *)node;

		/* check for door connected areas */
		if (!R_AreaVisible(r_newrefdef.areabits, pleaf))
			return;	/* not visible */

		mark = pleaf->firstmarksurface;
		c = pleaf->nummarksurfaces;

		if (c)
		{
			do
			{
				(*mark)->visframe = r_framecount;
				mark++;
			}
			while (--c);
		}

		return;
	}

	/* node is just a decision point, so go down the apropriate
	   sides find which side of the node we are on */
	plane = node->plane;

	switch (plane->type)
	{
		case PLANE_X:
			dot = modelorg[0] - plane->dist;
			break;
		case PLANE_Y:
			dot = modelorg[1] - plane->dist;
			break;
		case PLANE_Z:
			dot = modelorg[2] - plane->dist;
			break;
		default:
			dot = DotProduct(modelorg, plane->normal) - plane->dist;
			break;
	}

	if (dot >= 0)
	{
		side = 0;
		sidebit = 0;
	}
	else
	{
		side = 1;
		sidebit = SURF_PLANEBACK;
	}

	/* recurse down the children, front side first */
	R_RecursiveWorldNode(currententity, node->children[side]);

	/* draw stuff */
	for (c = node->numsurfaces,
		 surf = r_worldmodel->surfaces + node->firstsurface;
		 c; c--, surf++)
	{
		if (surf->visframe != r_framecount)
		{
			continue;
		}

		if ((surf->flags & SURF_PLANEBACK) != sidebit)
		{
			continue; /* wrong side */
		}

		if (surf->texinfo->flags & SURF_SKY)
		{
			/* just adds to visible sky bounds (GL skybox machinery) */
#ifndef RENDERER_PVR
			R_AddSkySurface(surf);
#endif
		}
		else if (surf->texinfo->flags & (SURF_TRANS33 | SURF_TRANS66))
		{
			/* add to the translucent chain */
			image = R_TextureAnimation(currententity, surf->texinfo);
			if (!image)
				image = surf->texinfo->image;
			surf->texturechain = r_alpha_surfaces;
			r_alpha_surfaces = surf;
			if (image)
				r_alpha_surfaces->texinfo->image = image;
		}
		else
		{
			/* the polygon is visible, so add it to the texture sorted chain */
			image = R_TextureAnimation(currententity, surf->texinfo);
			if (!image)
				image = surf->texinfo->image;
			if (!image)
				continue;
			surf->texturechain = image->texturechain;
			image->texturechain = surf;
		}
	}

	/* recurse down the back side */
	R_RecursiveWorldNode(currententity, node->children[!side]);
}