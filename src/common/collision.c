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
 * The collision model. Slaps "boxes" through the world and checks if
 * they collide with the world model, entities or other boxes.
 *
 * =======================================================================
 */

#include <stdint.h>

#include "header/common.h"

typedef struct
{
	cplane_t	*plane;
	mapsurface_t	*surface;
} cbrushside_t;

typedef struct
{
	int			contents;
	unsigned int			numsides;
	unsigned int			firstbrushside;
	int			checkcount;	/* to avoid repeated testings */
} cbrush_t;

typedef struct
{
	int		numareaportals;
	int		firstareaportal;
	int		floodnum; /* if two areas have equal floodnums, they are connected */
	int		floodvalid;
} carea_t;

static byte *cmod_base;
static byte *map_visibility;

/* =======================================================================
   MCB1 (.mcbsp) pre-parsed container - collision sections
   -----------------------------------------------------------------------
   Baked offline by stuff/dreamcast/tools/python/cook/mcbsp.py. The
   container stores every pointer as a u32 index and omits runtime
   scratch fields (checkcount, floodnum, floodvalid); Hunk_Alloc()
   zero-fills, so those come back for free. On load we walk the
   sections in exactly the same order the CMod_Load* loaders allocate,
   applying identical Little* conversions, so both paths produce
   byte-identical hunk contents (see CM_MapVerify_f).

   Container-level constants and the header layout live in
   header/mcbsp.h (shared with the renderer's gl_mcbsp.c).
   ======================================================================= */

#include "header/mcbsp.h"

typedef struct
{
	float mins[3], maxs[3], origin[3];
	int32_t headnode;
} mcb_cmodel_t;

typedef struct
{
	char name[16];
	int32_t flags;
	int32_t value;
	char rname[32];
} mcb_mapsurface_t;

typedef struct
{
	uint32_t plane_idx;
	int32_t surface_idx;
} mcb_brushside_t;

typedef struct
{
	int32_t contents;
	uint32_t numsides;
	uint32_t firstbrushside;
} mcb_brush_t;

typedef struct
{
	int32_t contents;
	int32_t cluster;
	int32_t area;
	uint16_t firstleafbrush;
	uint16_t numleafbrushes;
} mcb_leaf_t;

typedef struct
{
	uint32_t plane_idx;
	int32_t children[2];
} mcb_node_t;

typedef struct
{
	int32_t numareaportals;
	int32_t firstareaportal;
} mcb_area_t;

/* Compile-time layout guards: the converters index these structs
   field-by-field, but a silent size drift would corrupt everything.
   (Container header + plane layout are guarded in header/mcbsp.h.) */
typedef char mcbc_sz_check_1[(sizeof(mcb_cmodel_t) == 40) ? 1 : -1];
typedef char mcbc_sz_check_2[(sizeof(mcb_mapsurface_t) == 56) ? 1 : -1];
typedef char mcbc_sz_check_3[(sizeof(mcb_brushside_t) == 8) ? 1 : -1];
typedef char mcbc_sz_check_4[(sizeof(mcb_brush_t) == 12) ? 1 : -1];
typedef char mcbc_sz_check_5[(sizeof(mcb_leaf_t) == 16) ? 1 : -1];
typedef char mcbc_sz_check_6[(sizeof(mcb_node_t) == 12) ? 1 : -1];
typedef char mcbc_sz_check_7[(sizeof(mcb_area_t) == 8) ? 1 : -1];

// DG: is casted to int32_t* in SV_FatPVS() so align accordingly
static YQ2_ALIGNAS_TYPE(int32_t) byte *pvsrow;
static byte *phsrow;
static carea_t *map_areas;
static cbrush_t *map_brushes;
static cbrushside_t *map_brushsides;
static char map_name[MAX_QPATH];
static char *map_entitystring;
static cbrush_t *box_brush;
static mleaf_t *box_leaf;
static mleaf_t	*map_leafs;
static cmodel_t *map_cmodels;
static mnode_t	*map_nodes; /* renderer/collision shared, extra +6 for box hull */
static cplane_t *box_planes;
static cplane_t *map_planes; /* dynamically allocated, extra +12 for box hull */
extern cvar_t *map_noareas;
static dareaportal_t *map_areaportals;
static dvis_t *map_vis;
static int box_headnode;
static int checkcount;
static int emptyleaf, solidleaf;
static int floodvalid;
static int numareaportals;
static int numareas = 1;
static int numbrushes;
static int numbrushsides;
static int numclusters = 1;
static int numcmodels;
static int numentitychars;
static int numleafbrushes;
static int numleafs = 1; /* allow leaf funcs to be called without a map */
static int numnodes;
static int numplanes;
int numtexinfo;
static int numvisibility;
static int trace_contents;
mapsurface_t *map_surfaces;
static char *map_surface_names;
static mapsurface_t nullsurface;
static qboolean *portalopen;
static qboolean trace_ispoint; /* optimized case */
static trace_t trace_trace;
static int trace_leafs[1024];
static unsigned short *map_leafbrushes;
static vec3_t trace_start, trace_end;
static vec3_t trace_mins, trace_maxs;
static vec3_t trace_extents;

/* MCB1 fast-path state */
static qboolean mcb_active;        /* last map came from a .mcbsp */
static qboolean mcb_disabled;      /* forced slow path (mapverify) */
static cvar_t *cm_mcbsp;
static qboolean cm_cmds_registered;
static void CM_MapVerify_f(void);

/*
 * CM_Init
 * Registers the mcbsp cvar and the mapverify debug command.
 * Idempotent; called from Qcommon_Init and lazily from CM_LoadMap.
 */
void
CM_Init(void)
{
	if (cm_cmds_registered)
	{
		return;
	}

	cm_mcbsp = Cvar_Get("cm_mcbsp", "1", CVAR_ARCHIVE);
	Cmd_AddCommand("mapverify", CM_MapVerify_f);
	cm_cmds_registered = true;
}

#ifndef DEDICATED_ONLY
int		c_pointcontents;
int		c_traces, c_brush_traces;
#endif

/* 1/32 epsilon to keep floating point happy */
#define DIST_EPSILON (0.03125f)

static void
FloodArea_r(carea_t *area, int floodnum)
{
	int i;
	const dareaportal_t *p;

	if (area->floodvalid == floodvalid)
	{
		if (area->floodnum == floodnum)
		{
			return;
		}

		Com_Error(ERR_DROP, "%s: reflooded", __func__);
	}

	area->floodnum = floodnum;
	area->floodvalid = floodvalid;
	p = &map_areaportals[area->firstareaportal];

	for (i = 0; i < area->numareaportals; i++, p++)
	{
		if (LittleLong(p->portalnum) >= numareaportals)
		{
			Com_Error(ERR_DROP, "%s: No such portal open %d > %d",
				__func__, LittleLong(p->portalnum), numareaportals);
			return;
		}

		if (LittleLong(p->otherarea) >= numareas)
		{
			Com_Error(ERR_DROP, "%s: No such area %d > %d",
				__func__, LittleLong(p->otherarea), numareas);
			return;
		}

		if (portalopen[LittleLong(p->portalnum)])
		{
			FloodArea_r(&map_areas[LittleLong(p->otherarea)], floodnum);
		}
	}
}

static void
FloodAreaConnections(void)
{
	int i, floodnum;

	/* all current floods are now invalid */
	floodvalid++;
	floodnum = 0;

	/* area 0 is not used */
	for (i = 1; i < numareas; i++)
	{
		carea_t *area;

		area = &map_areas[i];

		if (area->floodvalid == floodvalid)
		{
			continue; /* already flooded into */
		}

		floodnum++;
		FloodArea_r(area, floodnum);
	}
}

void
CM_SetAreaPortalState(int portalnum, qboolean open)
{
	if ((portalnum < 0) || (portalnum >= numareaportals) || !portalopen)
	{
		Com_Printf("%s: areaportal out of range %d (numareaportals %d)\n",
			__func__, portalnum, numareaportals);
		return;
	}

	portalopen[portalnum] = open;
	FloodAreaConnections();
}

qboolean
CM_AreasConnected(int area1, int area2)
{
	if (map_noareas->value)
	{
		return true;
	}

	if ((area1 < 0) || (area2 < 0) ||
		(area1 >= numareas) || (area2 >= numareas) || !map_areas)
	{
		Com_Error(ERR_DROP, "%s: area out of range", __func__);
	}

	if (map_areas[area1].floodnum == map_areas[area2].floodnum)
	{
		return true;
	}

	return false;
}

/*
 * Writes a length byte followed by a bit vector of all the areas
 * that area in the same flood as the area parameter
 *
 * This is used by the client refreshes to cull visibility
 */
int
CM_WriteAreaBits(byte *buffer, int area)
{
	int bytes;

	bytes = (numareas + 7) >> 3;

	if (map_noareas->value)
	{
		/* for debugging, send everything */
		Mem_Set(buffer, 255, bytes);
	}

	else
	{
		int floodnum, i;

		if ((area < 0) || (area >= numareas) || !map_areas)
		{
			Com_Error(ERR_DROP, "%s: area out of range", __func__);
		}

		Mem_Zero(buffer, bytes);

		floodnum = map_areas[area].floodnum;

		for (i = 0; i < numareas; i++)
		{
			if ((map_areas[i].floodnum == floodnum) || !area)
			{
				buffer[i >> 3] |= 1 << (i & 7);
			}
		}
	}

	return bytes;
}

/*
 * Writes the portal state to a savegame file
 */
void
CM_WritePortalState(FILE *f)
{
	fwrite(portalopen, MAX_MAP_AREAPORTALS * sizeof(qboolean), 1, f);
}

/*
 * Reads the portal state from a savegame file
 * and recalculates the area connections
 */
void
CM_ReadPortalState(fileHandle_t f)
{
	FS_Read(portalopen, MAX_MAP_AREAPORTALS * sizeof(qboolean), f);
	FloodAreaConnections();
}

static int
CM_LeafIndex(const mleaf_t *leaf)
{
	return (int)(leaf - map_leafs);
}

static const mnode_t *
CM_HeadnodePtr(int headnode)
{
	if (headnode < 0)
	{
		return (const mnode_t *)(map_leafs + (-1 - headnode));
	}
	return map_nodes + headnode;
}

static qboolean
CM_NodeVisible(const mnode_t *node, const byte *visbits)
{
	const mleaf_t *leaf;
	int cluster;

	if (node->contents != CONTENTS_NODE)
	{
		leaf = (const mleaf_t *)node;
		cluster = leaf->cluster;

		if (cluster == -1)
		{
			return false;
		}

		return (visbits[cluster >> 3] & (1 << (cluster & 7))) != 0;
	}

	if (CM_NodeVisible(node->children[0], visbits))
	{
		return true;
	}

	return CM_NodeVisible(node->children[1], visbits);
}

/*
 * Returns true if any leaf under headnode has a cluster that
 * is potentially visible
 */
qboolean
CM_HeadnodeVisible(int nodenum, const byte *visbits)
{
	if (nodenum < 0)
	{
		int leafnum1;
		int cluster;

		leafnum1 = -1 - nodenum;
		cluster = map_leafs[leafnum1].cluster;

		if (cluster == -1)
		{
			return false;
		}

		if (visbits[cluster >> 3] & (1 << (cluster & 7)))
		{
			return true;
		}

		return false;
	}

	return CM_NodeVisible(&map_nodes[nodenum], visbits);
}

/*
 * Set up the planes and nodes so that the six floats of a bounding box
 * can just be stored out and get a proper clipping hull structure.
 */
static void
CM_InitBoxHull(void)
{
	cplane_t *p;
	int i;

	box_headnode = numnodes;
	box_planes = &map_planes[numplanes];

	if ((numnodes + 6 > MAX_MAP_NODES) ||
		(numbrushes + 1 > MAX_MAP_BRUSHES) ||
		(numleafbrushes + 1 > MAX_MAP_LEAFBRUSHES) ||
		(numbrushsides + 6 > MAX_MAP_BRUSHSIDES) ||
		(numplanes + 12 > MAX_MAP_PLANES))
	{
		Com_Printf("%s: Not enough room for box tree\n", __func__);
		return;
	}

	box_brush = &map_brushes[numbrushes];
	box_brush->numsides = 6;
	box_brush->firstbrushside = numbrushsides;
	box_brush->contents = CONTENTS_MONSTER;

	box_leaf = &map_leafs[numleafs];
	box_leaf->contents = CONTENTS_MONSTER;
	box_leaf->firstleafbrush = numleafbrushes;
	box_leaf->numleafbrushes = 1;

	map_leafbrushes[numleafbrushes] = numbrushes;

	for (i = 0; i < 6; i++)
	{
		cbrushside_t *s;
		mnode_t *c;
		int side;

		side = i & 1;

		/* brush sides */
		s = &map_brushsides[numbrushsides + i];
		s->plane = map_planes + (numplanes + i * 2 + side);
		s->surface = &nullsurface;

		/* nodes */
		c = &map_nodes[box_headnode + i];
		c->contents = CONTENTS_NODE;
		c->plane = map_planes + (numplanes + i * 2);
		c->children[side] = (mnode_t *)(map_leafs + emptyleaf);

		if (i != 5)
		{
			c->children[side ^ 1] = &map_nodes[box_headnode + i + 1];
		}

		else
		{
			c->children[side ^ 1] = (mnode_t *)(map_leafs + numleafs);
		}

		/* planes */
		p = &box_planes[i * 2];
		p->type = i >> 1;
		p->signbits = 0;
		VectorClear(p->normal);
		p->normal[i >> 1] = 1;

		p = &box_planes[i * 2 + 1];
		p->type = 3 + (i >> 1);
		p->signbits = 0;
		VectorClear(p->normal);
		p->normal[i >> 1] = -1;
	}
}

/*
 * To keep everything totally uniform, bounding boxes are turned into
 * small BSP trees instead of being compared directly.
 */
int
CM_HeadnodeForBox(vec3_t mins, vec3_t maxs)
{
	/* Guard: avoid writing to box_planes if the box hull has not been
	   initialized yet (box_headnode == -1 during map transitions).
	   In that case, return 0 (world node) as safe fallback. */
	if (box_headnode < 0 || !box_planes || !map_planes)
	{
		return 0;
	}

	box_planes[0].dist = maxs[0];
	box_planes[1].dist = -maxs[0];
	box_planes[2].dist = mins[0];
	box_planes[3].dist = -mins[0];
	box_planes[4].dist = maxs[1];
	box_planes[5].dist = -maxs[1];
	box_planes[6].dist = mins[1];
	box_planes[7].dist = -mins[1];
	box_planes[8].dist = maxs[2];
	box_planes[9].dist = -maxs[2];
	box_planes[10].dist = mins[2];
	box_planes[11].dist = -mins[2];

	return box_headnode;
}

static int
CM_PointLeafnum_r(const vec3_t p, int num)
{
	float d;
	const mnode_t *node;
	cplane_t *plane;

	if ((num >= numnodes + 6) || (num < -1 - numleafs) ||
		!map_nodes || !map_leafs)
	{
		Com_Printf("WARNING: CM_PointLeafnum_r: num=%d out of range (numnodes=%d, numleafs=%d). Stale collision ptr?\n",
			num, numnodes, numleafs);
		return 0;
	}

	node = CM_HeadnodePtr(num);

	while (node->contents == CONTENTS_NODE)
	{
		plane = node->plane;

		if (plane->type < 3)
		{
			d = p[plane->type] - plane->dist;
		}

		else
		{
			d = DotProduct(plane->normal, p) - plane->dist;
		}

		if (d < 0)
		{
			node = node->children[1];
		}

		else
		{
			node = node->children[0];
		}
	}

#ifndef DEDICATED_ONLY
	c_pointcontents++; /* optimize counter */
#endif

	return CM_LeafIndex((const mleaf_t *)node);
}

int
CM_PointLeafnum(const vec3_t p)
{
	if (!numplanes || !numnodes || !map_nodes)
	{
		return 0; /* sound may call this without map loaded */
	}

	return CM_PointLeafnum_r(p, 0);
}

typedef struct
{
	float *mins;
	float *maxs;
	int *list;
	int count;
	int maxcount;
	int topnode;
} cm_boxleaf_ctx_t;

/*
 * Fills in a list of all the leafs touched
 */
static void
CM_BoxLeafnums_r(const mnode_t *node, cm_boxleaf_ctx_t *ctx)
{
	while (1)
	{
		cplane_t *plane;
		int s;

		if (node->contents != CONTENTS_NODE)
		{
			if (ctx->count >= ctx->maxcount)
			{
				return;
			}

			ctx->list[ctx->count++] =
				CM_LeafIndex((const mleaf_t *)node);
			return;
		}

		plane = node->plane;
		s = BOX_ON_PLANE_SIDE(ctx->mins, ctx->maxs, plane);

		if (s == 1)
		{
			node = node->children[0];
		}

		else if (s == 2)
		{
			node = node->children[1];
		}

		else
		{
			/* go down both */
			if (ctx->topnode == -1)
			{
				ctx->topnode = (int)(node - map_nodes);
			}

			CM_BoxLeafnums_r(node->children[0], ctx);
			node = node->children[1];
		}
	}
}

static int
CM_BoxLeafnums_headnode(vec3_t mins, vec3_t maxs, int *list,
		int listsize, int headnode, int *topnode)
{
	cm_boxleaf_ctx_t ctx;

	ctx.list = list;
	ctx.count = 0;
	ctx.maxcount = listsize;
	ctx.mins = mins;
	ctx.maxs = maxs;
	ctx.topnode = -1;

	if ((headnode >= numnodes + 6) || (headnode < -1 - numleafs) ||
		!map_nodes || !map_leafs)
	{
		if (topnode)
		{
			*topnode = -1;
		}
		return 0;
	}

	CM_BoxLeafnums_r(CM_HeadnodePtr(headnode), &ctx);

	if (topnode)
	{
		*topnode = ctx.topnode;
	}

	return ctx.count;
}

int
CM_BoxLeafnums(vec3_t mins, vec3_t maxs, int *list, int listsize, int *topnode)
{
	return CM_BoxLeafnums_headnode(mins, maxs, list,
			listsize, map_cmodels[0].headnode, topnode);
}

int
CM_PointContents(const vec3_t p, int headnode)
{
	int l;

	if (!numnodes) /* map not loaded */
	{
		return 0;
	}

	l = CM_PointLeafnum_r(p, headnode);

	return map_leafs[l].contents;
}

/*
 * Handles offseting and rotation of the end points for moving and
 * rotating entities
 */
int
CM_TransformedPointContents(const vec3_t p, int headnode,
		vec3_t origin, vec3_t angles)
{
	vec3_t p_l;
	vec3_t temp;
	vec3_t forward, right, up;
	int l;

	if (!numnodes) /* map not loaded */
	{
		return 0;
	}

	/* subtract origin offset */
	VectorSubtract(p, origin, p_l);

	/* rotate start and end into the models frame of reference */
	if ((headnode != box_headnode) &&
		(angles[0] || angles[1] || angles[2]))
	{
		AngleVectors(angles, forward, right, up);

		VectorCopy(p_l, temp);
		p_l[0] = DotProduct(temp, forward);
		p_l[1] = -DotProduct(temp, right);
		p_l[2] = DotProduct(temp, up);
	}

	l = CM_PointLeafnum_r(p_l, headnode);

	return map_leafs[l].contents;
}

static void
CM_ClipBoxToBrush(vec3_t mins, vec3_t maxs, vec3_t p1,
		vec3_t p2, trace_t *trace, cbrush_t *brush)
{
	int i, j;
	int ax;
	cplane_t *plane, *clipplane;
	float dist;
	float n, ofs_ax;
	float enterfrac, leavefrac;
	vec3_t ofs;
	float d1, d2;
	qboolean getout, startout;
	float f;
	cbrushside_t *side, *leadside;

	enterfrac = -1;
	leavefrac = 1;
	clipplane = NULL;

	if (!brush->numsides || !map_brushsides)
	{
		return;
	}

#ifndef DEDICATED_ONLY
	c_brush_traces++;
#endif

	getout = false;
	startout = false;
	leadside = NULL;

	for (i = 0; i < brush->numsides; i++)
	{
		if ((brush->firstbrushside + i) >= (numbrushsides + 6))
		{
			Com_DPrintf("%s: Incorrect brushside %d\n",
				__func__, brush->firstbrushside + i);
			break;
		}

		side = &map_brushsides[brush->firstbrushside + i];
		plane = side->plane;

		if (plane->type < 3)
		{
			ax = plane->type;
			n = plane->normal[ax];

			if (!trace_ispoint)
			{
				ofs_ax = (n < 0) ? maxs[ax] : mins[ax];
				dist = plane->dist - n * ofs_ax;
			}
			else
			{
				dist = plane->dist;
			}

			d1 = p1[ax] * n - dist;
			d2 = p2[ax] * n - dist;
		}
		else
		{
			if (!trace_ispoint)
			{
				/* general box case
				   push the plane out
				   apropriately for mins/maxs */
				for (j = 0; j < 3; j++)
				{
					if (plane->normal[j] < 0)
					{
						ofs[j] = maxs[j];
					}

					else
					{
						ofs[j] = mins[j];
					}
				}

				dist = DotProduct(ofs, plane->normal);
				dist = plane->dist - dist;
			}

			else
			{
				/* special point case */
				dist = plane->dist;
			}

			d1 = DotProduct(p1, plane->normal) - dist;
			d2 = DotProduct(p2, plane->normal) - dist;
		}

		if (d2 > 0)
		{
			getout = true; /* endpoint is not in solid */
		}

		if (d1 > 0)
		{
			startout = true;
		}

		/* if completely in front of face, no intersection */
		if ((d1 > 0) && (d2 >= d1))
		{
			return;
		}

		if ((d1 <= 0) && (d2 <= 0))
		{
			continue;
		}

		/* crosses face */
		if (d1 > d2)
		{
			/* enter */
			f = (d1 - DIST_EPSILON) / (d1 - d2);

			if (f > enterfrac)
			{
				enterfrac = f;
				clipplane = plane;
				leadside = side;
			}
		}

		else
		{
			/* leave */
			f = (d1 + DIST_EPSILON) / (d1 - d2);

			if (f < leavefrac)
			{
				leavefrac = f;
			}
		}
	}

	if (!startout)
	{
		/* original point was inside brush */
		trace->startsolid = true;

		if (!getout)
		{
			trace->allsolid = true;
		}

		return;
	}

	if (enterfrac < leavefrac)
	{
		if ((enterfrac > -1) && (enterfrac < trace->fraction))
		{
			if (enterfrac < 0)
			{
				enterfrac = 0;
			}

			if (clipplane == NULL)
			{
				Com_Error(ERR_FATAL, "%s: clipplane was NULL!\n", __func__);
			}

			trace->fraction = enterfrac;
			trace->plane = *clipplane;
			trace->surface = &(leadside->surface->c);
			trace->contents = brush->contents;
		}
	}
}

static void
CM_TestBoxInBrush(vec3_t mins, vec3_t maxs, vec3_t p1,
		trace_t *trace, const cbrush_t *brush)
{
	int i, j;
	int ax;
	cplane_t *plane;
	vec3_t ofs;
	cbrushside_t *side;
	float d1, dist;
	float n, ofs_ax;

	if (!brush->numsides)
	{
		return;
	}

	for (i = 0; i < brush->numsides; i++)
	{
		side = &map_brushsides[brush->firstbrushside + i];
		plane = side->plane;

		if (plane->type < 3)
		{
			ax = plane->type;
			n = plane->normal[ax];
			ofs_ax = (n < 0) ? maxs[ax] : mins[ax];
			dist = plane->dist - n * ofs_ax;
			d1 = p1[ax] * n - dist;
		}
		else
		{
			/* general box case
			   push the plane out
			   apropriately for mins/maxs */
			for (j = 0; j < 3; j++)
			{
				if (plane->normal[j] < 0)
				{
					ofs[j] = maxs[j];
				}

				else
				{
					ofs[j] = mins[j];
				}
			}

			dist = DotProduct(ofs, plane->normal);
			dist = plane->dist - dist;

			d1 = DotProduct(p1, plane->normal) - dist;
		}

		/* if completely in front of face, no intersection */
		if (d1 > 0)
		{
			return;
		}
	}

	/* inside this brush */
	trace->startsolid = trace->allsolid = true;
	trace->fraction = 0;
	trace->contents = brush->contents;
}

static void
CM_TraceToLeaf(int leafnum)
{
	const mleaf_t *leaf;
	int k, maxleaf;

	if (leafnum < 0 || leafnum > numleafs)
	{
		Com_DPrintf("%s: Incorrect leaf number!\n", __func__);
	}

	leaf = &map_leafs[leafnum];

	if (!(leaf->contents & trace_contents) || !numleafbrushes)
	{
		return;
	}

	maxleaf = leaf->firstleafbrush + leaf->numleafbrushes;

	if (maxleaf > numleafbrushes + 1)
	{
		Com_Error(ERR_FATAL, "%s: broken leaf! %d > %d\n",
			__func__, maxleaf, numleafbrushes + 1);
		return;
	}

	/* trace line against all brushes in the leaf */
	for (k = 0; k < leaf->numleafbrushes; k++)
	{
		int brushnum;
		cbrush_t *b;

		brushnum = map_leafbrushes[leaf->firstleafbrush + k];

		if (brushnum < 0 || brushnum > numbrushes)
		{
			Com_Error(ERR_FATAL, "%s: incorrect brushnum in leaf!\n", __func__);
			return;
		}

		b = &map_brushes[brushnum];

		if (b->checkcount == checkcount)
		{
			continue; /* already checked this brush in another leaf */
		}

		b->checkcount = checkcount;

		if (!(b->contents & trace_contents))
		{
			continue;
		}

		CM_ClipBoxToBrush(trace_mins, trace_maxs, trace_start,
				trace_end, &trace_trace, b);

		if (!trace_trace.fraction)
		{
			return;
		}
	}
}

static void
CM_TestInLeaf(int leafnum)
{
	const mleaf_t *leaf;
	int k, maxleaf;

	if (leafnum < 0 || leafnum > numleafs)
	{
		Com_DPrintf("%s: Incorrect leaf number!\n", __func__);
	}

	leaf = &map_leafs[leafnum];

	if (!(leaf->contents & trace_contents) || !numleafbrushes)
	{
		return;
	}

	maxleaf = leaf->firstleafbrush + leaf->numleafbrushes;

	if (maxleaf > numleafbrushes + 1)
	{
		Com_Error(ERR_FATAL, "%s: broken leaf! %d > %d\n",
			__func__, maxleaf, numleafbrushes + 1);
		return;
	}

	/* trace line against all brushes in the leaf */
	for (k = 0; k < leaf->numleafbrushes; k++)
	{
		int brushnum;
		cbrush_t *b;

		brushnum = map_leafbrushes[leaf->firstleafbrush + k];

		if (brushnum < 0 || brushnum > numbrushes)
		{
			Com_Error(ERR_FATAL, "%s: incorrect brushnum in leaf!\n", __func__);
			return;
		}

		b = &map_brushes[brushnum];

		if (b->checkcount == checkcount)
		{
			continue; /* already checked this brush in another leaf */
		}

		b->checkcount = checkcount;

		if (!(b->contents & trace_contents))
		{
			continue;
		}

		CM_TestBoxInBrush(trace_mins, trace_maxs, trace_start, &trace_trace, b);

		if (!trace_trace.fraction)
		{
			return;
		}
	}
}

static void
CM_RecursiveHullCheck(const mnode_t *node, float p1f, float p2f,
		const vec3_t p1, const vec3_t p2)
{
	cplane_t *plane;
	float t1, t2, offset;
	float frac, frac2;
	float idist;
	int i;
	vec3_t mid;
	int side;
	float midf;

	if (trace_trace.fraction <= p1f)
	{
		return; /* already hit something nearer */
	}

	/* if not an internal node, we are in a leaf */
	if (node->contents != CONTENTS_NODE)
	{
		CM_TraceToLeaf(CM_LeafIndex((const mleaf_t *)node));
		return;
	}

	/* find the point distances to the seperating plane
	   and the offset for the size of the box */
	plane = node->plane;

	if (plane->type < 3)
	{
		t1 = p1[plane->type] - plane->dist;
		t2 = p2[plane->type] - plane->dist;
		offset = trace_extents[plane->type];
	}

	else
	{
		t1 = DotProduct(plane->normal, p1) - plane->dist;
		t2 = DotProduct(plane->normal, p2) - plane->dist;

		if (trace_ispoint)
		{
			offset = 0;
		}

		else
		{
			offset = fabsf(trace_extents[0] * plane->normal[0]) +
					 fabsf(trace_extents[1] * plane->normal[1]) +
					 fabsf(trace_extents[2] * plane->normal[2]);
		}
	}

	/* see which sides we need to consider */
	if ((t1 >= offset) && (t2 >= offset))
	{
		CM_RecursiveHullCheck(node->children[0], p1f, p2f, p1, p2);
		return;
	}

	if ((t1 < -offset) && (t2 < -offset))
	{
		CM_RecursiveHullCheck(node->children[1], p1f, p2f, p1, p2);
		return;
	}

	/* put the crosspoint DIST_EPSILON pixels on the near side */
	if (t1 < t2)
	{
		idist = 1.0f / (t1 - t2);
		side = 1;
		frac2 = (t1 + offset + DIST_EPSILON) * idist;
		frac = (t1 - offset + DIST_EPSILON) * idist;
	}

	else if (t1 > t2)
	{
		idist = 1.0f / (t1 - t2);
		side = 0;
		frac2 = (t1 - offset - DIST_EPSILON) * idist;
		frac = (t1 + offset + DIST_EPSILON) * idist;
	}

	else
	{
		side = 0;
		frac = 1;
		frac2 = 0;
	}

	/* move up to the node */
	frac = Q_clamp(frac, 0, 1);

	midf = p1f + (p2f - p1f) * frac;

	for (i = 0; i < 3; i++)
	{
		mid[i] = p1[i] + frac * (p2[i] - p1[i]);
	}

	CM_RecursiveHullCheck(node->children[side], p1f, midf, p1, mid);

	/* go past the node */
	frac2 = Q_clamp(frac2, 0, 1);

	midf = p1f + (p2f - p1f) * frac2;

	for (i = 0; i < 3; i++)
	{
		mid[i] = p1[i] + frac2 * (p2[i] - p1[i]);
	}

	CM_RecursiveHullCheck(node->children[side ^ 1], midf, p2f, mid, p2);
}

trace_t
CM_BoxTrace(const vec3_t start, const vec3_t end, const vec3_t mins, const vec3_t maxs,
		int headnode, int brushmask)
{
	checkcount++; /* for multi-check avoidance */

#ifndef DEDICATED_ONLY
	c_traces++; /* for statistics, may be zeroed */
#endif

	/* fill in a default trace */
	Mem_Zero(&trace_trace, sizeof(trace_trace));
	trace_trace.fraction = 1;
	trace_trace.surface = &(nullsurface.c);

	if (!numnodes || !map_nodes)  /* map not loaded */
	{
		return trace_trace;
	}

	if (headnode >= numnodes + 6 ||
		(headnode < 0 && -1 - headnode >= numleafs))
	{
		/* Reset only truly out-of-range headnodes (stale box_headnode
		   or corrupt submodel data). Negative values down to
		   -1-numleafs are legitimate single-leaf submodels, walked
		   directly by CM_RecursiveHullCheck: resetting them to the
		   world node makes traces test the wrong BSP (phantom hits
		   with real-but-displaced faces attributed to the submodel
		   entity, identical on every platform since this is shared
		   code). */
		headnode = 0;
	}

	trace_contents = brushmask;
	VectorCopy(start, trace_start);
	VectorCopy(end, trace_end);
	VectorCopy(mins, trace_mins);
	VectorCopy(maxs, trace_maxs);

	/* check for position test special case */
	if ((start[0] == end[0]) && (start[1] == end[1]) && (start[2] == end[2]))
	{
		int i, numleafs;
		vec3_t c1, c2;
		int topnode;

		VectorAdd(start, mins, c1);
		VectorAdd(start, maxs, c2);

		for (i = 0; i < 3; i++)
		{
			c1[i] -= 1;
			c2[i] += 1;
		}

		numleafs = CM_BoxLeafnums_headnode(c1, c2, trace_leafs, 1024,
				headnode, &topnode);

		for (i = 0; i < numleafs; i++)
		{
			CM_TestInLeaf(trace_leafs[i]);

			if (trace_trace.allsolid)
			{
				break;
			}
		}

		VectorCopy(start, trace_trace.endpos);
		return trace_trace;
	}

	/* check for point special case */
	if ((mins[0] == 0) && (mins[1] == 0) && (mins[2] == 0) &&
		(maxs[0] == 0) && (maxs[1] == 0) && (maxs[2] == 0))
	{
		trace_ispoint = true;
		VectorClear(trace_extents);
	}

	else
	{
		trace_ispoint = false;
		trace_extents[0] = -mins[0] > maxs[0] ? -mins[0] : maxs[0];
		trace_extents[1] = -mins[1] > maxs[1] ? -mins[1] : maxs[1];
		trace_extents[2] = -mins[2] > maxs[2] ? -mins[2] : maxs[2];
	}

	/* general sweeping through world */
	CM_RecursiveHullCheck(CM_HeadnodePtr(headnode), 0, 1, start, end);

	if (trace_trace.fraction == 1)
	{
		VectorCopy(end, trace_trace.endpos);
	}

	else
	{
		int i;

		for (i = 0; i < 3; i++)
		{
			trace_trace.endpos[i] = start[i] + trace_trace.fraction *
									(end[i] - start[i]);
		}
	}

	return trace_trace;
}

/*
 * Handles offseting and rotation of the end points for moving and
 * rotating entities
 */
trace_t
CM_TransformedBoxTrace(const vec3_t start, const vec3_t end,
		const vec3_t mins, const vec3_t maxs, int headnode, int brushmask,
		const vec3_t origin, const vec3_t angles)
{
	vec3_t forward, right, up;
	vec3_t start_l, end_l;
	qboolean rotated;
	trace_t trace;
	vec3_t temp;

	/* subtract origin offset */
	VectorSubtract(start, origin, start_l);
	VectorSubtract(end, origin, end_l);

	/* rotate start and end into the models frame of reference */
	if ((headnode != box_headnode) &&
		(angles[0] || angles[1] || angles[2]))
	{
		rotated = true;
	}

	else
	{
		rotated = false;
	}

	if (rotated)
	{
		AngleVectors(angles, forward, right, up);

		VectorCopy(start_l, temp);
		start_l[0] = DotProduct(temp, forward);
		start_l[1] = -DotProduct(temp, right);
		start_l[2] = DotProduct(temp, up);

		VectorCopy(end_l, temp);
		end_l[0] = DotProduct(temp, forward);
		end_l[1] = -DotProduct(temp, right);
		end_l[2] = DotProduct(temp, up);
	}

	/* sweep the box through the model */
	trace = CM_BoxTrace(start_l, end_l, mins, maxs, headnode, brushmask);

	if (rotated && (trace.fraction != 1.0f))
	{
		vec3_t a;

		VectorNegate(angles, a);
		AngleVectors(a, forward, right, up);

		VectorCopy(trace.plane.normal, temp);
		trace.plane.normal[0] = DotProduct(temp, forward);
		trace.plane.normal[1] = -DotProduct(temp, right);
		trace.plane.normal[2] = DotProduct(temp, up);
	}

	trace.endpos[0] = start[0] + trace.fraction * (end[0] - start[0]);
	trace.endpos[1] = start[1] + trace.fraction * (end[1] - start[1]);
	trace.endpos[2] = start[2] + trace.fraction * (end[2] - start[2]);

	return trace;
}

static void
CMod_LoadSubmodels(const char *name, lump_t *l)
{
	dmodel_t *in;
	cmodel_t *out;
	int i, j, count;

	in = (void *)(cmod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "%s: Map %s has funny lump size", __func__, name);
	}

	count = l->filelen / sizeof(*in);

	if (count < 1)
	{
		Com_Error(ERR_DROP, "%s: Map %s with no models", __func__, name);
	}

	if (count > MAX_MAP_MODELS)
	{
		Com_Error(ERR_DROP, "%s: Map %s has too many models", __func__, name);
	}

	numcmodels = count;
	out = map_cmodels = Hunk_Alloc((count ? count : 1) * sizeof(cmodel_t));

	for (i = 0; i < count; i++, in++)
	{
		out = &map_cmodels[i];

		for (j = 0; j < 3; j++)
		{
			/* spread the mins / maxs by a pixel */
			out->mins[j] = LittleFloat(in->mins[j]) - 1;
			out->maxs[j] = LittleFloat(in->maxs[j]) + 1;
			out->origin[j] = LittleFloat(in->origin[j]);
		}

		out->headnode = LittleLong(in->headnode);

		if (out->headnode >= numnodes)
		{
			Com_Printf("NOTE: model %d headnode %d >= numnodes %d, clamping to %d\n",
				i, out->headnode, numnodes, numnodes - 1);
			out->headnode = numnodes - 1;
		}
	}
}

static void
CMod_LoadSurfaces(lump_t *l)
{
	texinfo_t *in;
	mapsurface_t *out;
	int i, count;

	in = (void *)(cmod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "%s: funny lump size", __func__);
	}

	count = l->filelen / sizeof(*in);

	if (count < 1)
	{
		Com_Error(ERR_DROP, "%s: Map with no surfaces", __func__);
	}

	if (count > MAX_MAP_TEXINFO)
	{
		Com_Error(ERR_DROP, "Map has too many surfaces");
	}

	numtexinfo = count;
	map_surfaces = Hunk_Alloc(count * sizeof(mapsurface_t));
	map_surface_names = Hunk_Alloc(count * MCB_TEXNAME_SIZE);
	out = map_surfaces;

	for (i = 0; i < count; i++, in++, out++)
	{
		Q_strlcpy(out->c.name, in->texture, sizeof(out->c.name));
		Q_strlcpy(map_surface_names + i * MCB_TEXNAME_SIZE,
			in->texture, MCB_TEXNAME_SIZE);
		out->rname = map_surface_names + i * MCB_TEXNAME_SIZE;
		out->c.flags = LittleLong(in->flags);
		out->c.value = LittleLong(in->value);
	}
}

static void
CMod_LoadNodes(const char *name, lump_t *l)
{
	dnode_t *in;
	int child, leaf;
	mnode_t *out;
	int i, j, count;

	in = (void *)(cmod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "%s: Map %s funny lump size " YQ2_COM_PRIdS,
			__func__, name, sizeof(*in));
	}

	count = l->filelen / sizeof(*in);

	if (count < 1)
	{
		Com_Error(ERR_DROP, "%s: Map %s with no nodes", __func__, name);
	}

	if (count > MAX_MAP_NODES)
	{
		Com_Error(ERR_DROP, "Map has too many nodes");
	}

	map_nodes = Hunk_Alloc((count + 6) * sizeof(mnode_t));
	out = map_nodes;

	numnodes = count;

	for (i = 0; i < count; i++, out++, in++)
	{
		out->contents = CONTENTS_NODE;
		out->plane = map_planes + LittleLong(in->planenum);

		for (j = 0; j < 2; j++)
		{
			child = LittleLong(in->children[j]);
			if (child >= 0)
			{
				if (child >= count)
				{
					Com_Error(ERR_DROP, "%s: Map %s has invalid node child",
						__func__, name);
				}
				out->children[j] = map_nodes + child;
			}
			else
			{
				leaf = -1 - child;
				if ((leaf < 0) || (leaf >= numleafs))
				{
					Com_Error(ERR_DROP, "%s: Map %s has invalid node leaf",
						__func__, name);
				}
				out->children[j] = (mnode_t *)(map_leafs + leaf);
			}
		}
	}
}

static void
CMod_LoadBrushes(const char *name, lump_t *l)
{
	dbrush_t *in;
	cbrush_t *out;
	int i, count;

	in = (void *)(cmod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "%s: Map %s funny lump size", __func__, name);
	}

	count = l->filelen / sizeof(*in);

	if (count > MAX_MAP_BRUSHES)
	{
		Com_Error(ERR_DROP, "Map has too many brushes");
	}

	out = map_brushes = Hunk_Alloc((count + 1) * sizeof(cbrush_t));

	numbrushes = count;

	for (i = 0; i < count; i++, out++, in++)
	{
		out->firstbrushside = LittleLong(in->firstside);
		out->numsides = LittleLong(in->numsides);
		out->contents = LittleLong(in->contents);
	}
}

static void
CMod_LoadLeafs(lump_t *l)
{
	int i;
	mleaf_t *out;
	dleaf_t *in;
	int count;

	in = (void *)(cmod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "%s: funny lump size", __func__);
	}

	count = l->filelen / sizeof(*in);

	if (count < 1)
	{
		Com_Error(ERR_DROP, "%s: Map with no leafs", __func__);
	}

	/* Reserve one leaf for the box hull. */
	if (count >= MAX_MAP_LEAFS)
	{
		Com_Error(ERR_DROP, "Map has too many leafs");
	}

	map_leafs = Hunk_Alloc((count + 1) * sizeof(mleaf_t)); /* +1 for box hull leaf (CM_InitBoxHull) */
	out = map_leafs;
	numleafs = count;
	numclusters = 0;

	for (i = 0; i < count; i++, in++, out++)
	{
		out->contents = LittleLong(in->contents);
		out->cluster = LittleShort(in->cluster);
		out->area = LittleShort(in->area);
		out->firstleafbrush = LittleShort(in->firstleafbrush);
		out->numleafbrushes = LittleShort(in->numleafbrushes);

		if (out->cluster >= numclusters)
		{
			numclusters = out->cluster + 1;
		}
	}

	if (map_leafs[0].contents != CONTENTS_SOLID)
	{
		Com_Error(ERR_DROP, "Map leaf 0 is not CONTENTS_SOLID");
	}

	solidleaf = 0;
	emptyleaf = -1;

	for (i = 1; i < numleafs; i++)
	{
		if (!map_leafs[i].contents)
		{
			emptyleaf = i;
			break;
		}
	}

	if (emptyleaf == -1)
	{
		Com_Error(ERR_DROP, "Map does not have an empty leaf");
	}
}

static void
CMod_LoadPlanes(lump_t *l)
{
	int i, j;
	cplane_t *out;
	dplane_t *in;
	int count;

	in = (void *)(cmod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "Mod_LoadPlanes: funny lump size");
	}

	count = l->filelen / sizeof(*in);

	if (count < 1)
	{
		Com_Error(ERR_DROP, "Map with no planes");
	}

	/* need to save space for box planes */
	if (count > MAX_MAP_PLANES)
	{
		Com_Error(ERR_DROP, "Map has too many planes");
	}

	map_planes = Hunk_Alloc((count + 12) * sizeof(cplane_t));
	out = map_planes;
	numplanes = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		int bits;

		bits = 0;

		for (j = 0; j < 3; j++)
		{
			out->normal[j] = LittleFloat(in->normal[j]);

			if (out->normal[j] < 0)
			{
				bits |= 1 << j;
			}
		}

		out->dist = LittleFloat(in->dist);
		out->type = LittleLong(in->type);
		out->signbits = bits;
	}
}

static void
CMod_LoadLeafBrushes(const char *name, lump_t *l)
{
	int i;
	unsigned short *out;
	unsigned short *in;
	int count;

	in = (void *)(cmod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "%s: Map %s funny lump size", __func__, name);
	}

	count = l->filelen / sizeof(*in);

	if (count < 1)
	{
		Com_Error(ERR_DROP, "Map with no planes");
	}

	/* need to save space for box planes */
	if (count > MAX_MAP_LEAFBRUSHES)
	{
		Com_Error(ERR_DROP, "Map has too many leafbrushes");
	}

	out = map_leafbrushes = Hunk_Alloc((count + 1) * sizeof(unsigned short));
	numleafbrushes = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		*out = LittleShort(*in);
	}
}

void
CMod_LoadBrushSides(lump_t *l)
{
	int i, j;
	cbrushside_t *out;
	dbrushside_t *in;
	int count;
	int num;

	in = (void *)(cmod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "Mod_LoadBrushSides: funny lump size");
	}

	count = l->filelen / sizeof(*in);

	/* need to save space for box planes */
	if (count > MAX_MAP_BRUSHSIDES)
	{
		Com_Error(ERR_DROP, "Map has too many planes");
	}

	out = map_brushsides = Hunk_Alloc((count + 6) * sizeof(cbrushside_t));
	numbrushsides = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		num = LittleShort(in->planenum);
		out->plane = &map_planes[num];
		j = LittleShort(in->texinfo);

		if (j >= numtexinfo)
		{
			Com_Error(ERR_DROP, "Bad brushside texinfo");
		}

		out->surface = (j >= 0) ? &map_surfaces[j] : &nullsurface;
	}
}

static void
CMod_LoadAreas(lump_t *l)
{
	int i;
	carea_t *out;
	darea_t *in;
	int count;

	in = (void *)(cmod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "Mod_LoadAreas: funny lump size");
	}

	count = l->filelen / sizeof(*in);

	if (count > MAX_MAP_AREAS)
	{
		Com_Error(ERR_DROP, "Map has too many areas");
	}

	out = map_areas = Hunk_Alloc((count ? count : 1) * sizeof(carea_t));
	numareas = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		out->numareaportals = LittleLong(in->numareaportals);
		out->firstareaportal = LittleLong(in->firstareaportal);
		out->floodvalid = 0;
		out->floodnum = 0;
	}
}

static void
CMod_LoadAreaPortals(lump_t *l)
{
	dareaportal_t *in;
	int count;

	in = (void *)(cmod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "Mod_LoadAreaPortals: funny lump size");
	}

	count = l->filelen / sizeof(*in);

	if (count > MAX_MAP_AREAPORTALS)
	{
		Com_Error(ERR_DROP, "Map has too many area portals");
	}

	map_areaportals = Hunk_Alloc((count ? count : 1) * sizeof(dareaportal_t));
	numareaportals = count;

	CPU_Memcpy32(map_areaportals, in, sizeof(dareaportal_t) * count);
}

static void
CMod_LoadVisibility(lump_t *l)
{
	int alloc;

	numvisibility = l->filelen;

	if (l->filelen > MAX_MAP_VISIBILITY)
	{
		Com_Error(ERR_DROP, "Map has too large visibility lump");
	}

	alloc = (l->filelen < (int)sizeof(map_vis->numclusters)) ?
		(int)sizeof(map_vis->numclusters) : l->filelen;
	map_visibility = Hunk_Alloc(alloc);
	if (l->filelen > 0)
	{
		CPU_Memcpy32(map_visibility, cmod_base + l->fileofs, l->filelen);
	}

	map_vis = (dvis_t *)map_visibility;
	map_vis->numclusters = LittleLong(map_vis->numclusters);
}

/*
 * Tries <map>@<crc>.ent and then <map>.ent, installing the file
 * contents into the hunk when found and sane. Returns true when the
 * entity string came from an external file. Shared by the IBSP38 and
 * MCB1 load paths.
 */
static qboolean
CMod_TryExternalEnts(const char *name, unsigned short crc)
{
	char *buffer = NULL, entname[256];
	char namewe[MAX_QPATH];
	size_t nameLen;
	int bufLen;

	nameLen = strlen(name);

	if ((nameLen <= 4) || strcmp(name + nameLen - 4, ".bsp") ||
		(nameLen > (MAX_QPATH - 1)))
	{
		return false;
	}

	Mem_Zero(namewe, sizeof(namewe));
	memcpy(namewe, name, nameLen - 4);

	snprintf(entname, sizeof(entname) - 1, "%s@%04x.ent", namewe, crc);

	/* Existence probe first: FS_LoadFile with a buffer reports a loud
	 * load failure for every optional .ent miss. */
	if (FS_FileExists(entname))
	{
		bufLen = FS_LoadFile(entname, (void **)&buffer);
	}
	else
	{
		bufLen = -1;
	}

	if (buffer == NULL)
	{
		Com_DPrintf("No fixes found as '%s'\n", entname);

		snprintf(entname, sizeof(entname) - 1, "%s.ent", namewe);
		if (FS_FileExists(entname))
		{
			bufLen = FS_LoadFile(entname, (void **)&buffer);
		}
		else
		{
			bufLen = -1;
		}

		if (buffer != NULL && bufLen > 1)
		{
			Com_Printf("Have used '%s' file without content hash.\n", entname);
		}
	}

	if ((buffer != NULL) && (bufLen > 1) && (bufLen < MAX_MAP_ENTSTRING - 1))
	{
		numentitychars = bufLen;
		map_entitystring = Hunk_Alloc(bufLen + 1);
		CPU_Memcpy32(map_entitystring, buffer, bufLen);
		/* jit entity bug - null terminate the entity string! */
		map_entitystring[bufLen] = 0;
		FS_FreeFile(buffer);

		Com_Printf(".ent file %s loaded.\n", entname);
		return true;
	}
	else if (bufLen != -1)
	{
		/* If the .ent file is too small or large, don't load. */
		Com_Printf("%s: .ent file %s too small.\n", __func__, entname);
		FS_FreeFile(buffer);
	}

	return false;
}

static void
CMod_LoadEntityString(const lump_t *l, const char *name)
{
	if (sv_entfile->value)
	{
		unsigned short crc = 0;

		if (l->filelen > 0)
		{
			crc = CRC_Block(cmod_base + l->fileofs, l->filelen - 1);
		}

		if (CMod_TryExternalEnts(name, crc))
		{
			return;
		}
	}

	numentitychars = l->filelen;

	if (l->filelen < 0)
	{
		Com_Error(ERR_DROP, "%s: Map %s has too small entity lump", __func__, name);
	}

	if (l->filelen >= MAX_MAP_ENTSTRING)
	{
		Com_Error(ERR_DROP, "%s: Map %s has too large entity lump", __func__, name);
	}

	map_entitystring = Hunk_Alloc(numentitychars + 1);
	CPU_Memcpy32(map_entitystring, (const char *)cmod_base + l->fileofs, numentitychars);
	/* jit entity bug - null terminate the entity string! */
	map_entitystring[numentitychars] = 0;
}

/* -----------------------------------------------------------------------
   Section conversion. Each function mirrors its CMod_Load* counterpart:
   same allocation size (including box-hull slack), same Little*
   conversions, same derived values. Any semantic problem returns false
   so the caller falls back to the classic loader, which then produces
   the proper error message if the map really is broken.
   ----------------------------------------------------------------------- */

static fileHandle_t mcb_f;
static byte *mcb_scratch;
static int mcb_scratch_len;
static int mcb_sec_ofs[13];
static int mcb_sec_len[13];
static qboolean mcb_sec_seen[13];
static unsigned mcb_checksum;

static void
MCB_ResetSections(void)
{
	memset(mcb_sec_ofs, 0, sizeof(mcb_sec_ofs));
	memset(mcb_sec_len, 0, sizeof(mcb_sec_len));
	memset(mcb_sec_seen, 0, sizeof(mcb_sec_seen));
}

static qboolean
MCB_FindSections(const byte *base, int length)
{
	static qboolean version_warned;
	const mcb_header_t *hdr = (const mcb_header_t *)base;
	const byte *dir;
	uint32_t nsec, i;

	MCB_ResetSections();

	if (length < MCB1_HEADER_SIZE)
	{
		return false;
	}

	if (memcmp(base, "MCB1", 4) != 0)
	{
		return false;
	}

	if (LittleLong(hdr->version) != MCB1_VERSION)
	{
		if (!version_warned)
		{
			Com_Printf("MCBSP: unsupported container version %d "
					   "(want %d), using classic loader\n",
					LittleLong(hdr->version), MCB1_VERSION);
			version_warned = true;
		}

		return false;
	}

	nsec = LittleLong(hdr->num_sections);

	if (nsec > 64)
	{
		return false;
	}

	if ((int)(MCB1_HEADER_SIZE + nsec * MCB1_DIR_ENTRY_SIZE) > length)
	{
		return false;
	}

	dir = base + MCB1_HEADER_SIZE;

	for (i = 0; i < nsec; i++, dir += MCB1_DIR_ENTRY_SIZE)
	{
		uint32_t id = LittleLong(*(const uint32_t *)(dir));
		uint32_t ofs = LittleLong(*(const uint32_t *)(dir + 4));
		uint32_t len = LittleLong(*(const uint32_t *)(dir + 8));

		if ((id == 0) || (id >= sizeof(mcb_sec_ofs) / sizeof(mcb_sec_ofs[0])))
		{
			continue; /* not a collision section (render etc.) */
		}

		if ((ofs > (uint32_t)length) || (len > (uint32_t)length - ofs))
		{
			return false;
		}

		mcb_sec_ofs[id] = (int)ofs;
		mcb_sec_len[id] = (int)len;
		mcb_sec_seen[id] = true;
	}

	/* every collision section must be present (empty blobs allowed) */
	for (i = 1; i <= MCB_SEC_ENTSTRING; i++)
	{
		if (!mcb_sec_seen[i])
		{
			return false;
		}
	}

	return true;
}

/*
 * Streams a collision section from the open .mcbsp into the reusable
 * scratch buffer. All MCB_Load*() converters parse out of this scratch
 * in MCB_CHUNK_COUNT-sized pieces; bulk sections bypass it via
 * MCB_ReadDirect.
 *
 * The scratch lives in the zone (TAG_TEMP), NOT the hunk: it is only used
 * during the map load, and the hunk is a bump allocator that cannot free
 * individual blocks - a hunk-resident scratch would stay dead for the whole
 * map session. It is freed right after the load in CM_TryLoadMCBSP.
 */
#define MCB_CHUNK_BYTES (64 * 1024)

/* Records per chunk iteration (chunk bytes always fit the scratch). */
#define MCB_CHUNK_COUNT(t) (MCB_CHUNK_BYTES / (int)sizeof(t))
static const byte *
MCB_Data(int ofs, int len)
{
	if ((len < 0) || (len > mcb_scratch_len))
	{
		Com_Error(ERR_DROP, "CM: MCBSP section length %d exceeds scratch",
				len);
	}

	if (FS_FSeek(mcb_f, ofs, FS_SEEK_SET) != 0)
	{
		Com_Error(ERR_DROP, "CM: failed seeking MCBSP section");
	}

	if (FS_Read(mcb_scratch, len, mcb_f) != len)
	{
		Com_Error(ERR_DROP, "CM: failed reading MCBSP section");
	}

	return mcb_scratch;
}

/*
 * Bulk copy straight into the destination (sections whose baked layout
 * is already the runtime layout). No scratch involved.
 */
static qboolean
MCB_ReadDirect(int ofs, void *dst, int len)
{
	if (FS_FSeek(mcb_f, ofs, FS_SEEK_SET) != 0)
	{
		return false;
	}

	if (FS_Read(dst, len, mcb_f) != len)
	{
		return false;
	}

	return true;
}

static qboolean
MCB_LoadSurfaces(int ofs, int len)
{
	const mcb_mapsurface_t *in;
	mapsurface_t *out;
	int i, count, k, n;

	if ((len <= 0) || (len % (int)sizeof(mcb_mapsurface_t)))
	{
		return false;
	}

	count = len / (int)sizeof(mcb_mapsurface_t);

	if (count > MAX_MAP_TEXINFO)
	{
		return false;
	}

	numtexinfo = count;
	out = map_surfaces = Hunk_Alloc(count * sizeof(mapsurface_t));
	map_surface_names = Hunk_Alloc(count * MCB_TEXNAME_SIZE);

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCB_CHUNK_COUNT(mcb_mapsurface_t))
			n = MCB_CHUNK_COUNT(mcb_mapsurface_t);
		in = (const mcb_mapsurface_t *)MCB_Data(
				ofs + i * (int)sizeof(mcb_mapsurface_t),
				n * (int)sizeof(mcb_mapsurface_t));
		for (k = 0; k < n; k++, in++, out++, i++)
		{
			Q_strlcpy(out->c.name, in->name, sizeof(out->c.name));
			Q_strlcpy(map_surface_names + i * MCB_TEXNAME_SIZE,
				in->rname, MCB_TEXNAME_SIZE);
			out->rname = map_surface_names + i * MCB_TEXNAME_SIZE;
			out->c.flags = LittleLong(in->flags);
			out->c.value = LittleLong(in->value);
		}
	}

	return true;
}

static qboolean
MCB_LoadLeafs(int ofs, int len)
{
	const mcb_leaf_t *in;
	mleaf_t *out;
	int i, count, k, n;

	if ((len <= 0) || (len % (int)sizeof(mcb_leaf_t)))
	{
		return false;
	}

	count = len / (int)sizeof(mcb_leaf_t);

	/* +1 leaf reserved for the box hull (CM_InitBoxHull) */
	if (count >= MAX_MAP_LEAFS)
	{
		return false;
	}

	out = map_leafs = Hunk_Alloc((count + 1) * sizeof(mleaf_t));
	numleafs = count;
	numclusters = 0;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCB_CHUNK_COUNT(mcb_leaf_t))
			n = MCB_CHUNK_COUNT(mcb_leaf_t);
		in = (const mcb_leaf_t *)MCB_Data(
				ofs + i * (int)sizeof(mcb_leaf_t),
				n * (int)sizeof(mcb_leaf_t));
		for (k = 0; k < n; k++, in++, out++, i++)
		{
			out->contents = LittleLong(in->contents);
			out->cluster = LittleShort(in->cluster);
			out->area = LittleShort(in->area);
			out->firstleafbrush = LittleShort(in->firstleafbrush);
			out->numleafbrushes = LittleShort(in->numleafbrushes);

			if (out->cluster >= numclusters)
			{
				numclusters = out->cluster + 1;
			}
		}
	}

	if (map_leafs[0].contents != CONTENTS_SOLID)
	{
		return false;
	}

	solidleaf = 0;
	emptyleaf = -1;

	for (i = 1; i < numleafs; i++)
	{
		if (!map_leafs[i].contents)
		{
			emptyleaf = i;
			break;
		}
	}

	if (emptyleaf == -1)
	{
		return false;
	}

	return true;
}

static qboolean
MCB_LoadLeafBrushes(int ofs, int len)
{
	const uint16_t *in;
	unsigned short *out;
	int i, count, k, n;

	if ((len <= 0) || (len % (int)sizeof(uint16_t)))
	{
		return false;
	}

	count = len / (int)sizeof(uint16_t);

	if (count > MAX_MAP_LEAFBRUSHES)
	{
		return false;
	}

	out = map_leafbrushes = Hunk_Alloc((count + 1) * sizeof(unsigned short));
	numleafbrushes = count;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCB_CHUNK_COUNT(uint16_t))
			n = MCB_CHUNK_COUNT(uint16_t);
		in = (const uint16_t *)MCB_Data(ofs + i * (int)sizeof(uint16_t),
				n * (int)sizeof(uint16_t));
		for (k = 0; k < n; k++, in++, out++, i++)
		{
			*out = LittleShort(*in);
		}
	}

	return true;
}

static qboolean
MCB_LoadPlanes(int ofs, int len)
{
	const mcb_plane_t *in;
	cplane_t *out;
	int i, j, count, k, n;

	if ((len <= 0) || (len % (int)sizeof(mcb_plane_t)))
	{
		return false;
	}

	count = len / (int)sizeof(mcb_plane_t);

	if (count > MAX_MAP_PLANES)
	{
		return false;
	}

	out = map_planes = Hunk_Alloc((count + 12) * sizeof(cplane_t));
	numplanes = count;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCB_CHUNK_COUNT(mcb_plane_t))
			n = MCB_CHUNK_COUNT(mcb_plane_t);
		in = (const mcb_plane_t *)MCB_Data(
				ofs + i * (int)sizeof(mcb_plane_t),
				n * (int)sizeof(mcb_plane_t));
		for (k = 0; k < n; k++, in++, out++, i++)
		{
			int bits = 0;

			for (j = 0; j < 3; j++)
			{
				out->normal[j] = LittleFloat(in->normal[j]);

				if (out->normal[j] < 0)
				{
					bits |= 1 << j;
				}
			}

			out->dist = LittleFloat(in->dist);
			out->type = LittleLong(in->type);
			out->signbits = bits;
		}
	}

	return true;
}

static qboolean
MCB_LoadBrushes(int ofs, int len)
{
	const mcb_brush_t *in;
	cbrush_t *out;
	int i, count, k, n;

	if ((len < 0) || (len % (int)sizeof(mcb_brush_t)))
	{
		return false;
	}

	count = len / (int)sizeof(mcb_brush_t);

	if (count > MAX_MAP_BRUSHES)
	{
		return false;
	}

	out = map_brushes = Hunk_Alloc((count + 1) * sizeof(cbrush_t));
	numbrushes = count;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCB_CHUNK_COUNT(mcb_brush_t))
			n = MCB_CHUNK_COUNT(mcb_brush_t);
		in = (const mcb_brush_t *)MCB_Data(
				ofs + i * (int)sizeof(mcb_brush_t),
				n * (int)sizeof(mcb_brush_t));
		for (k = 0; k < n; k++, in++, out++, i++)
		{
			out->firstbrushside = LittleLong(in->firstbrushside);
			out->numsides = LittleLong(in->numsides);
			out->contents = LittleLong(in->contents);
		}
	}

	return true;
}

static qboolean
MCB_LoadBrushSides(int ofs, int len)
{
	const mcb_brushside_t *in;
	cbrushside_t *out;
	int i, count, k, n;

	if ((len <= 0) || (len % (int)sizeof(mcb_brushside_t)))
	{
		return false;
	}

	count = len / (int)sizeof(mcb_brushside_t);

	if (count > MAX_MAP_BRUSHSIDES)
	{
		return false;
	}

	out = map_brushsides = Hunk_Alloc((count + 6) * sizeof(cbrushside_t));
	numbrushsides = count;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCB_CHUNK_COUNT(mcb_brushside_t))
			n = MCB_CHUNK_COUNT(mcb_brushside_t);
		in = (const mcb_brushside_t *)MCB_Data(
				ofs + i * (int)sizeof(mcb_brushside_t),
				n * (int)sizeof(mcb_brushside_t));
		for (k = 0; k < n; k++, in++, out++, i++)
		{
			int pidx = (int)LittleLong(in->plane_idx);
			int sidx = LittleLong(in->surface_idx);

			if ((pidx < 0) || (pidx >= numplanes))
			{
				return false;
			}

			if (sidx >= numtexinfo)
			{
				return false;
			}

			out->plane = &map_planes[pidx];
			out->surface = (sidx >= 0) ? &map_surfaces[sidx] : &nullsurface;
		}
	}

	return true;
}

static qboolean
MCB_LoadNodes(int ofs, int len)
{
	const mcb_node_t *in;
	mnode_t *out;
	int i, j, count, k, n;
	int leaf;

	if ((len <= 0) || (len % (int)sizeof(mcb_node_t)))
	{
		return false;
	}

	count = len / (int)sizeof(mcb_node_t);

	if (count > MAX_MAP_NODES)
	{
		return false;
	}

	out = map_nodes = Hunk_Alloc((count + 6) * sizeof(mnode_t));
	numnodes = count;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCB_CHUNK_COUNT(mcb_node_t))
			n = MCB_CHUNK_COUNT(mcb_node_t);
		in = (const mcb_node_t *)MCB_Data(
				ofs + i * (int)sizeof(mcb_node_t),
				n * (int)sizeof(mcb_node_t));
		for (k = 0; k < n; k++, in++, out++, i++)
		{
			int pidx = (int)LittleLong(in->plane_idx);

			if ((pidx < 0) || (pidx >= numplanes))
			{
				return false;
			}

			out->contents = CONTENTS_NODE;
			out->plane = &map_planes[pidx];

			for (j = 0; j < 2; j++)
			{
				int v = (int)LittleLong(in->children[j]);

				if (v >= 0)
				{
					if (v >= count)
					{
						return false;
					}
					out->children[j] = map_nodes + v;
				}
				else
				{
					leaf = -1 - v;
					if ((leaf < 0) || (leaf >= numleafs))
					{
						return false;
					}
					out->children[j] = (mnode_t *)(map_leafs + leaf);
				}
			}
		}
	}

	return true;
}

static qboolean
MCB_LoadSubmodels(int ofs, int len)
{
	const mcb_cmodel_t *in;
	cmodel_t *out;
	int i, j, count, k, n;

	if ((len <= 0) || (len % (int)sizeof(mcb_cmodel_t)))
	{
		return false;
	}

	count = len / (int)sizeof(mcb_cmodel_t);

	if (count > MAX_MAP_MODELS)
	{
		return false;
	}

	numcmodels = count;
	map_cmodels = Hunk_Alloc((count ? count : 1) * sizeof(cmodel_t));

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCB_CHUNK_COUNT(mcb_cmodel_t))
			n = MCB_CHUNK_COUNT(mcb_cmodel_t);
		in = (const mcb_cmodel_t *)MCB_Data(
				ofs + i * (int)sizeof(mcb_cmodel_t),
				n * (int)sizeof(mcb_cmodel_t));
		for (k = 0; k < n; k++, in++, i++)
		{
			out = &map_cmodels[i];

			for (j = 0; j < 3; j++)
			{
				/* mins/maxs arrive pre-spread (+/-1) from the baker;
				   origin is verbatim */
				out->mins[j] = LittleFloat(in->mins[j]);
				out->maxs[j] = LittleFloat(in->maxs[j]);
				out->origin[j] = LittleFloat(in->origin[j]);
			}

			out->headnode = (int)LittleLong(in->headnode);

			if (out->headnode >= numnodes)
			{
				out->headnode = numnodes - 1;
			}
		}
	}

	return true;
}

static qboolean
MCB_LoadAreas(int ofs, int len)
{
	const mcb_area_t *in;
	carea_t *out;
	int i, count, k, n;

	if ((len < 0) || (len % (int)sizeof(mcb_area_t)))
	{
		return false;
	}

	count = len / (int)sizeof(mcb_area_t);

	if (count > MAX_MAP_AREAS)
	{
		return false;
	}

	out = map_areas = Hunk_Alloc((count ? count : 1) * sizeof(carea_t));
	numareas = count;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCB_CHUNK_COUNT(mcb_area_t))
			n = MCB_CHUNK_COUNT(mcb_area_t);
		in = (const mcb_area_t *)MCB_Data(
				ofs + i * (int)sizeof(mcb_area_t),
				n * (int)sizeof(mcb_area_t));
		for (k = 0; k < n; k++, in++, out++, i++)
		{
			out->numareaportals = LittleLong(in->numareaportals);
			out->firstareaportal = LittleLong(in->firstareaportal);
			out->floodvalid = 0;
			out->floodnum = 0;
		}
	}

	return true;
}

static qboolean
MCB_LoadAreaPortals(int ofs, int len)
{
	int count;

	if ((len < 0) || (len % (int)sizeof(dareaportal_t)))
	{
		return false;
	}

	count = len / (int)sizeof(dareaportal_t);

	if (count > MAX_MAP_AREAPORTALS)
	{
		return false;
	}

	map_areaportals = Hunk_Alloc((count ? count : 1) * sizeof(dareaportal_t));
	numareaportals = count;

	if (!MCB_ReadDirect(ofs, map_areaportals, sizeof(dareaportal_t) * count))
	{
		return false;
	}

	return true;
}

static void
MCB_LoadVisibility(int ofs, int len)
{
	int alloc;

	numvisibility = len;
	alloc = (len < (int)sizeof(map_vis->numclusters)) ?
		(int)sizeof(map_vis->numclusters) : len;
	map_visibility = Hunk_Alloc(alloc);

	if (!MCB_ReadDirect(ofs, map_visibility, len))
	{
		Com_Error(ERR_DROP, "CM: failed reading MCBSP visibility");
	}

	map_vis = (dvis_t *)map_visibility;
	map_vis->numclusters = LittleLong(map_vis->numclusters);
}

static void
MCB_LoadEntityString(int ofs, int len)
{
	numentitychars = len;
	map_entitystring = Hunk_Alloc(len + 1);

	if (!MCB_ReadDirect(ofs, map_entitystring, len))
	{
		Com_Error(ERR_DROP, "CM: failed reading MCBSP entity string");
	}

	/* jit entity bug - null terminate the entity string! */
	map_entitystring[len] = 0;

	/* No external .ent override for MCBSP: map fixes are baked into
	 * SEC_ENTSTRING at cook time (cook/mcbsp.py resolve_entity_fix), and
	 * probing maps/<name>@<crc>.ent / <name>.ent here only produced
	 * guaranteed-failing FS lookups on the console. */
}

static qboolean
CM_TryLoadMCBSP(const char *name)
{
	byte hdrbuf[MCB1_HEADER_SIZE + 64 * MCB1_DIR_ENTRY_SIZE];
	fileHandle_t f;
	char dcname[MAX_QPATH];
	int length, nsec;
	size_t nl;

	nl = strlen(name);

	if ((nl < 5) || (nl + 3 > MAX_QPATH) ||
		(strcmp(name + nl - 4, ".bsp") != 0))
	{
		return false;
	}

	memcpy(dcname, name, nl - 4);
	strcpy(dcname + nl - 4, ".mcbsp");

	length = FS_FOpenFile(dcname, &f, false);

	if (length <= 0)
	{
		return false;
	}

	/* Stream the header + section directory (not the whole container). */
	if (FS_Read(hdrbuf, MCB1_HEADER_SIZE, f) != MCB1_HEADER_SIZE)
	{
		FS_FCloseFile(f);
		return false;
	}

	if ((LittleLong(((const mcb_header_t *)hdrbuf)->num_sections) <= 0) ||
		(LittleLong(((const mcb_header_t *)hdrbuf)->num_sections) > 64))
	{
		FS_FCloseFile(f);
		return false;
	}

	nsec = LittleLong(((const mcb_header_t *)hdrbuf)->num_sections);

	if (FS_Read(hdrbuf + MCB1_HEADER_SIZE,
			nsec * MCB1_DIR_ENTRY_SIZE, f) !=
		nsec * MCB1_DIR_ENTRY_SIZE)
	{
		FS_FCloseFile(f);
		return false;
	}

	if (!MCB_FindSections(hdrbuf, length))
	{
		Com_DPrintf("%s: not a usable MCB1 container\n", dcname);
		FS_FCloseFile(f);
		return false;
	}

	mcb_f = f;

	/* Fixed 64 KB ring: converters stream their section through it in
	   stride-sized pieces (see MCB_CHUNK_COUNT), bulk sections bypass
	   it via MCB_ReadDirect. A section-sized scratch (up to ~320 KB)
	   no longer fits the zone on second map loads. */
	mcb_scratch = Mem_GetMCBScratch(MCB_CHUNK_BYTES);
	mcb_scratch_len = MCB_CHUNK_BYTES;

	if (!mcb_scratch)
	{
		FS_FCloseFile(f);
		Com_DPrintf("%s: no zone for %d KB scratch\n",
				__func__, (int)(MCB_CHUNK_BYTES / 1024));
		return false;
	}

	/* Allocation order must match the CMod_Load* call order below. */
	if (!MCB_LoadSurfaces(mcb_sec_ofs[MCB_SEC_CMAPSURFACE],
				mcb_sec_len[MCB_SEC_CMAPSURFACE]) ||
		!MCB_LoadLeafs(mcb_sec_ofs[MCB_SEC_CLEAF],
				mcb_sec_len[MCB_SEC_CLEAF]) ||
		!MCB_LoadLeafBrushes(mcb_sec_ofs[MCB_SEC_CLEAFBRUSH],
				mcb_sec_len[MCB_SEC_CLEAFBRUSH]) ||
		!MCB_LoadPlanes(mcb_sec_ofs[MCB_SEC_CPLANE],
				mcb_sec_len[MCB_SEC_CPLANE]) ||
		!MCB_LoadBrushes(mcb_sec_ofs[MCB_SEC_CBRUSH],
				mcb_sec_len[MCB_SEC_CBRUSH]) ||
		!MCB_LoadBrushSides(mcb_sec_ofs[MCB_SEC_CBRUSHSIDE],
				mcb_sec_len[MCB_SEC_CBRUSHSIDE]) ||
		!MCB_LoadNodes(mcb_sec_ofs[MCB_SEC_CNODE],
				mcb_sec_len[MCB_SEC_CNODE]) ||
		!MCB_LoadSubmodels(mcb_sec_ofs[MCB_SEC_CMODEL],
				mcb_sec_len[MCB_SEC_CMODEL]) ||
		!MCB_LoadAreas(mcb_sec_ofs[MCB_SEC_CAREA],
				mcb_sec_len[MCB_SEC_CAREA]) ||
		!MCB_LoadAreaPortals(mcb_sec_ofs[MCB_SEC_CAREAPORTAL],
				mcb_sec_len[MCB_SEC_CAREAPORTAL]))
	{
		goto fail;
	}

	MCB_LoadVisibility(mcb_sec_ofs[MCB_SEC_VIS],
			mcb_sec_len[MCB_SEC_VIS]);
	MCB_LoadEntityString(mcb_sec_ofs[MCB_SEC_ENTSTRING],
			mcb_sec_len[MCB_SEC_ENTSTRING]);

	FS_FCloseFile(f);

	/* The checksum is an endian-neutral integer computed over the
	   source .bsp by the baker (Com_BlockChecksum). The classic path
	   stores LittleLong(that value); reading the LE disk field raw
	   yields exactly that per-platform result without swapping. */
	mcb_checksum = ((const mcb_header_t *)hdrbuf)->block_checksum;

	/* Load-time scratch stays cached (Mem_GetMCBScratch): the renderer
	   loader reuses the same block right after this load, and freeing
	   here made its re-allocation fail on DC once the client precache
	   had consumed/fragmented the zone. */
	mcb_scratch = NULL;
	mcb_scratch_len = 0;

	mcb_active = true;
	return true;

fail:
	FS_FCloseFile(f);
	mcb_scratch = NULL;
	mcb_scratch_len = 0;
	Com_DPrintf("%s: unusable collision data, falling back to BSP\n",
			dcname);
	return false;
}

/* -----------------------------------------------------------------------
   mapverify - debug command comparing the MCB1 fast path against the
   classic IBSP38 parser. Loads the map twice (current mode, then forced
   classic), hashes every parsed structure field-by-field (pointers
   normalized to array indices), and reports differences.
   ----------------------------------------------------------------------- */

#define MCB_HASH_INIT 2166136261u

static uint32_t
MCB_HashBytes(uint32_t h, const void *p, size_t n)
{
	const byte *b = p;

	while (n--)
	{
		h ^= *b++;
		h *= 16777619u;
	}

	return h;
}

static uint32_t
MCB_HashPtrAsIndex(uint32_t h, const void *ptr, const void *base)
{
	uint32_t v = (ptr == NULL) ? 0xFFFFFFFFu :
		(uint32_t)((const byte *)ptr - (const byte *)base);

	return MCB_HashBytes(h, &v, sizeof(v));
}

static uint32_t
MCB_HashSurfaces(uint32_t h)
{
	int i;

	h = MCB_HashBytes(h, &numtexinfo, sizeof(numtexinfo));

	for (i = 0; i < numtexinfo; i++)
	{
		const mapsurface_t *s = &map_surfaces[i];

		h = MCB_HashBytes(h, s->c.name, sizeof(s->c.name));
		h = MCB_HashBytes(h, &s->c.flags, sizeof(s->c.flags));
		h = MCB_HashBytes(h, &s->c.value, sizeof(s->c.value));
		if (s->rname)
		{
			h = MCB_HashBytes(h, s->rname, MCB_TEXNAME_SIZE);
		}
	}

	return h;
}

static uint32_t
MCB_HashPlanes(uint32_t h)
{
	int i, total = numplanes + 12;

	h = MCB_HashBytes(h, &total, sizeof(total));

	for (i = 0; i < total; i++)
	{
		const cplane_t *p = &map_planes[i];

		h = MCB_HashBytes(h, p->normal, sizeof(p->normal));
		h = MCB_HashBytes(h, &p->dist, sizeof(p->dist));
		h = MCB_HashBytes(h, &p->type, sizeof(p->type));
		h = MCB_HashBytes(h, &p->signbits, sizeof(p->signbits));
		h = MCB_HashBytes(h, p->pad, sizeof(p->pad));
	}

	return h;
}

static uint32_t
MCB_HashNodes(uint32_t h)
{
	int i, j, total = numnodes + 6;

	h = MCB_HashBytes(h, &total, sizeof(total));

	for (i = 0; i < total; i++)
	{
		const mnode_t *n = &map_nodes[i];
		int child[2];

		h = MCB_HashPtrAsIndex(h, n->plane, map_planes);
		for (j = 0; j < 2; j++)
		{
			if (n->children[j]->contents == CONTENTS_NODE)
			{
				child[j] = (int)(n->children[j] - map_nodes);
			}
			else
			{
				child[j] = -1 - CM_LeafIndex(
					(const mleaf_t *)n->children[j]);
			}
		}
		h = MCB_HashBytes(h, child, sizeof(child));
	}

	return h;
}

static uint32_t
MCB_HashBrushSides(uint32_t h)
{
	int i, total = numbrushsides + 6;

	h = MCB_HashBytes(h, &total, sizeof(total));

	for (i = 0; i < total; i++)
	{
		const cbrushside_t *s = &map_brushsides[i];

		h = MCB_HashPtrAsIndex(h, s->plane, map_planes);

		if (s->surface == &nullsurface)
		{
			h = MCB_HashBytes(h, "\xFF\xFF\xFF\xFF", 4);
		}
		else
		{
			h = MCB_HashPtrAsIndex(h, s->surface, map_surfaces);
		}
	}

	return h;
}

static uint32_t
MCB_HashBrushes(uint32_t h)
{
	int i, total = numbrushes + 1;

	h = MCB_HashBytes(h, &total, sizeof(total));

	for (i = 0; i < total; i++)
	{
		const cbrush_t *b = &map_brushes[i];

		h = MCB_HashBytes(h, &b->contents, sizeof(b->contents));
		h = MCB_HashBytes(h, &b->numsides, sizeof(b->numsides));
		h = MCB_HashBytes(h, &b->firstbrushside,
				sizeof(b->firstbrushside));
		h = MCB_HashBytes(h, &b->checkcount, sizeof(b->checkcount));
	}

	return h;
}

static uint32_t
MCB_HashLeafs(uint32_t h)
{
	int i, total = numleafs + 1;

	h = MCB_HashBytes(h, &total, sizeof(total));

	for (i = 0; i < total; i++)
	{
		const mleaf_t *l = &map_leafs[i];

		h = MCB_HashBytes(h, &l->contents, sizeof(l->contents));
		h = MCB_HashBytes(h, &l->cluster, sizeof(l->cluster));
		h = MCB_HashBytes(h, &l->area, sizeof(l->area));
		h = MCB_HashBytes(h, &l->firstleafbrush,
				sizeof(l->firstleafbrush));
		h = MCB_HashBytes(h, &l->numleafbrushes,
				sizeof(l->numleafbrushes));
	}

	return h;
}

static uint32_t
MCB_HashLeafBrushes(uint32_t h)
{
	int i, total = numleafbrushes + 1;

	h = MCB_HashBytes(h, &total, sizeof(total));

	for (i = 0; i < total; i++)
	{
		h = MCB_HashBytes(h, &map_leafbrushes[i],
				sizeof(map_leafbrushes[i]));
	}

	return h;
}

static uint32_t
MCB_HashCModels(uint32_t h)
{
	int i, total = (numcmodels ? numcmodels : 1);

	h = MCB_HashBytes(h, &total, sizeof(total));

	for (i = 0; i < total; i++)
	{
		const cmodel_t *c = &map_cmodels[i];

		h = MCB_HashBytes(h, c->mins, sizeof(c->mins));
		h = MCB_HashBytes(h, c->maxs, sizeof(c->maxs));
		h = MCB_HashBytes(h, c->origin, sizeof(c->origin));
		h = MCB_HashBytes(h, &c->headnode, sizeof(c->headnode));
	}

	return h;
}

static uint32_t
MCB_HashAreas(uint32_t h)
{
	int i, total = (numareas ? numareas : 1);

	h = MCB_HashBytes(h, &total, sizeof(total));

	for (i = 0; i < total; i++)
	{
		const carea_t *a = &map_areas[i];

		h = MCB_HashBytes(h, &a->numareaportals,
				sizeof(a->numareaportals));
		h = MCB_HashBytes(h, &a->firstareaportal,
				sizeof(a->firstareaportal));
		/* floodnum/floodvalid are recomputed per load by
		   FloodAreaConnections - runtime state, not map data */
	}

	return h;
}

static uint32_t
MCB_HashAreaPortals(uint32_t h)
{
	int total = (numareaportals ? numareaportals : 1);

	h = MCB_HashBytes(h, &total, sizeof(total));

	/* raw LE words in memory on both paths - hash verbatim */
	return MCB_HashBytes(h, map_areaportals,
			total * sizeof(dareaportal_t));
}

static uint32_t
MCB_HashVisibility(uint32_t h)
{
	h = MCB_HashBytes(h, &numvisibility, sizeof(numvisibility));

	return MCB_HashBytes(h, map_visibility, numvisibility);
}

static uint32_t
MCB_HashEntityString(uint32_t h)
{
	int total = numentitychars + 1;

	h = MCB_HashBytes(h, &total, sizeof(total));

	return MCB_HashBytes(h, map_entitystring, total);
}

typedef struct
{
	const char *label;
	uint32_t (*hash)(uint32_t h);
} mcb_vfield_t;

static const mcb_vfield_t mcb_verify_fields[] =
{
	{"surfaces",     MCB_HashSurfaces},
	{"leafs",        MCB_HashLeafs},
	{"leafbrushes",  MCB_HashLeafBrushes},
	{"planes",       MCB_HashPlanes},
	{"brushes",      MCB_HashBrushes},
	{"brushsides",   MCB_HashBrushSides},
	{"nodes",        MCB_HashNodes},
	{"cmodels",      MCB_HashCModels},
	{"areas",        MCB_HashAreas},
	{"areaportals",  MCB_HashAreaPortals},
	{"visibility",   MCB_HashVisibility},
	{"entstring",    MCB_HashEntityString},
};

#define MCB_VERIFY_FIELDS \
	(sizeof(mcb_verify_fields) / sizeof(mcb_verify_fields[0]))

/* cmodel snapshots for field-level diffing when the hash mismatches */
static cmodel_t *mcb_snap_cm[2];
static int mcb_snap_n[2];

static void
MCB_SnapCModels(int slot)
{
	int n = (numcmodels ? numcmodels : 1);

	free(mcb_snap_cm[slot]);
	mcb_snap_cm[slot] = malloc(sizeof(cmodel_t) * n);
	memcpy(mcb_snap_cm[slot], map_cmodels, sizeof(cmodel_t) * n);
	mcb_snap_n[slot] = numcmodels;
}

static void
MCB_DiffCModels(void)
{
	int i, j, n = mcb_snap_n[0];

	if (mcb_snap_n[0] != mcb_snap_n[1])
	{
		Com_Printf("  [diff] cmodel count %d vs %d\n",
				mcb_snap_n[0], mcb_snap_n[1]);
	}

	if (mcb_snap_cm[0] && mcb_snap_cm[1])
	{
		for (i = 0; i < n; i++)
		{
			cmodel_t *a = &mcb_snap_cm[0][i];
			cmodel_t *b = &mcb_snap_cm[1][i];

			for (j = 0; j < 3; j++)
			{
				if (memcmp(&a->mins[j], &b->mins[j], 4))
					Com_Printf("  [diff] cm[%d].mins[%d] %.9g vs %.9g (%08x/%08x)\n",
							i, j, a->mins[j], b->mins[j],
							*(unsigned *)&a->mins[j],
							*(unsigned *)&b->mins[j]);
				if (memcmp(&a->maxs[j], &b->maxs[j], 4))
					Com_Printf("  [diff] cm[%d].maxs[%d] %.9g vs %.9g (%08x/%08x)\n",
							i, j, a->maxs[j], b->maxs[j],
							*(unsigned *)&a->maxs[j],
							*(unsigned *)&b->maxs[j]);
				if (memcmp(&a->origin[j], &b->origin[j], 4))
					Com_Printf("  [diff] cm[%d].origin[%d] %.9g vs %.9g\n",
							i, j, a->origin[j], b->origin[j]);
			}

			if (a->headnode != b->headnode)
				Com_Printf("  [diff] cm[%d].headnode %d vs %d\n",
						i, a->headnode, b->headnode);
		}
	}
}

static void
CM_MapVerify_f(void)
{
	char raw[MAX_QPATH], name[MAX_QPATH];
	uint32_t hash_a[MCB_VERIFY_FIELDS], hash_b[MCB_VERIFY_FIELDS];
	unsigned cksum_a, cksum_b, cksum_r;
	int i, fails = 0;
	size_t rl;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("Usage: mapverify <map>\n");
		return;
	}

	Q_strlcpy(raw, Cmd_Argv(1), sizeof(raw));
	rl = strlen(raw);
	name[0] = 0;

	/* accept bare names: "base1" -> "maps/base1.bsp" */
	if (strncmp(raw, "maps/", 5) != 0)
	{
		Q_strlcat(name, "maps/", sizeof(name));
	}

	Q_strlcat(name, raw, sizeof(name));

	if ((rl < 4) || (raw[rl - 4] != '.'))
	{
		Q_strlcat(name, ".bsp", sizeof(name));
	}

	Com_Printf("[mapverify] %s: pass A = current mode (%s)\n", name,
			mcb_active ? "mcbsp" : "ibsp");

	map_name[0] = 0; /* defeat the CM_LoadMap cache */
	CM_LoadMap(name, false, &cksum_a);
	Com_Printf("[mapverify]   pass A loaded via %s\n",
			mcb_active ? "mcbsp" : "ibsp38");

	for (i = 0; i < (int)MCB_VERIFY_FIELDS; i++)
	{
		hash_a[i] = mcb_verify_fields[i].hash(MCB_HASH_INIT);
	}

	MCB_SnapCModels(0);

	Com_Printf("[mapverify] pass B = forced classic IBSP38 parse\n");

	mcb_disabled = true;
	map_name[0] = 0;
	CM_LoadMap(name, false, &cksum_b);
	mcb_disabled = false;

	Com_Printf("[mapverify]   pass B loaded via %s\n",
			mcb_active ? "mcbsp" : "ibsp38");

	for (i = 0; i < (int)MCB_VERIFY_FIELDS; i++)
	{
		hash_b[i] = mcb_verify_fields[i].hash(MCB_HASH_INIT);
	}

	MCB_SnapCModels(1);
	MCB_DiffCModels();

	for (i = 0; i < (int)MCB_VERIFY_FIELDS; i++)
	{
		qboolean ok = (hash_a[i] == hash_b[i]);

		if (!ok)
		{
			fails++;
		}

		Com_Printf("  %-11s %08x vs %08x  %s\n",
				mcb_verify_fields[i].label,
				(unsigned)hash_a[i], (unsigned)hash_b[i],
				ok ? "OK" : "FAIL");
	}

	Com_Printf("  checksum    %08x vs %08x  %s\n",
			cksum_a, cksum_b,
			(cksum_a == cksum_b) ? "OK" : "FAIL");

	if (cksum_a != cksum_b)
	{
		fails++;
	}

	/* leave the engine in its normal configuration */
	Com_Printf("[mapverify] restoring previous mode\n");
	map_name[0] = 0;
	CM_LoadMap(name, false, &cksum_r);

	Com_Printf("[mapverify] %s: %s (%d mismatch(es))\n", name,
			fails ? "FAILED" : "PASSED", fails);
}

/*
 * Loads in the map and all submodels
 */
cmodel_t *
CM_LoadMap(const char *name, qboolean clientload, unsigned *checksum)
{
	unsigned *buf;
	int i;
	dheader_t header;
	int length;
	static unsigned last_checksum;

	/* Only the client may reuse the parsed map. A server (re)load must
	 * fall through so Hunk_ResetMap reclaims map-scoped server buffers
	 * (baselines, client_entities, game/map arenas). Original Quake2
	 * returned here for !clientload too and only reset portalopen; the
	 * reload below clears portalopen via the normal map-load path. */
	if (strcmp(map_name, name) == 0 && (clientload || !Cvar_VariableValue("flushmap")))
	{
		*checksum = last_checksum;

		if (clientload)
		{
			return &map_cmodels[0]; /* still have the right version */
		}
	}

	CM_Init();

	/* free old stuff */
	numplanes = 0;
	numnodes = 0;
	numleafs = 0;
	numcmodels = 0;
	numvisibility = 0;
	numtexinfo = 0;
	map_surface_names = NULL;
	box_headnode = -1;  /* -1 = invalid, guards redirect to world node (0) */
	numentitychars = 0;
	map_name[0] = 0;

	/*
	 * CRITICAL: Clear the Hunk Island for the new level.
	 * This must be done ONCE per map, before loading any server or client data.
	 * It lives ahead of the cinematic early-return below: otherwise the
	 * previous (possibly heavy) map stays resident through the cinematic
	 * and starves everything a movie needs (stream ring, decode frames).
	 */
	Mem_InvalidateHunkBuffers();
	Hunk_ResetMap();

#ifdef PLATFORM_PC
	/* Drop stale named regions from the previous map (they pointed into the
	   old hunk). Debug-only; no-op otherwise. */
	Mem_RegionClear(hunk_island);
#endif

	if (!name[0])
	{
		numleafs = 1;
		numclusters = 1;
		numareas = 1;
		*checksum = 0;
		map_cmodels = Hunk_Alloc(sizeof(cmodel_t));
		Mem_Zero(map_cmodels, sizeof(cmodel_t));
		map_entitystring = Hunk_Alloc(1);
		map_entitystring[0] = 0;
		pvsrow = Hunk_Alloc(1);
		phsrow = Hunk_Alloc(1);
		portalopen = Hunk_Alloc(1);
		*portalopen = 0;
		return &map_cmodels[0]; /* cinematic servers won't have anything at all */
	}

	mcb_active = false;

	if (!mcb_disabled && cm_mcbsp->value)
	{
		mcb_active = CM_TryLoadMCBSP(name);

		if (!mcb_active)
		{
			/* reclaim whatever the failed fast-path attempt allocated
			   before the classic loader starts from a clean island */
			Mem_InvalidateHunkBuffers();
			Hunk_ResetMap();

#ifdef PLATFORM_PC
			Mem_RegionClear(hunk_island);
#endif
		}
	}

	if (mcb_active)
	{
		last_checksum = mcb_checksum;
	}
	else
	{
		length = FS_LoadFileHunk(name, (void **)&buf);

		if (!buf)
		{
			Com_Error(ERR_DROP, "Couldn't load %s", name);
		}

		if (memcmp(buf, "MCB1", 4) == 0)
		{
			Com_Error(ERR_DROP,
					"CMod_LoadBrushModel: %s resolved to a MCBSP "
					"container that failed validation; re-bake with "
					"`./mkdc cook --mcbsp --force`",
					name);
		}

		last_checksum = LittleLong(Com_BlockChecksum(buf, length));

		header = *(dheader_t *)buf;

		for (i = 0; i < sizeof(dheader_t) / 4; i++)
		{
			((int *)&header)[i] = LittleLong(((int *)&header)[i]);
		}

		if (header.version != BSPVERSION)
		{
			Com_Error(ERR_DROP,
					"CMod_LoadBrushModel: %s has wrong version number (%i should be %i)",
					name, header.version, BSPVERSION);
		}

		cmod_base = (byte *)buf;

		/* load into heap */
		CMod_LoadSurfaces(&header.lumps[LUMP_TEXINFO]);
		CMod_LoadLeafs(&header.lumps[LUMP_LEAFS]);
		CMod_LoadLeafBrushes(name, &header.lumps[LUMP_LEAFBRUSHES]);
		CMod_LoadPlanes(&header.lumps[LUMP_PLANES]);
		CMod_LoadBrushes(name, &header.lumps[LUMP_BRUSHES]);
		CMod_LoadBrushSides(&header.lumps[LUMP_BRUSHSIDES]);
		CMod_LoadNodes(name, &header.lumps[LUMP_NODES]);
		CMod_LoadSubmodels(name, &header.lumps[LUMP_MODELS]);
		CMod_LoadAreas(&header.lumps[LUMP_AREAS]);
		CMod_LoadAreaPortals(&header.lumps[LUMP_AREAPORTALS]);
		CMod_LoadVisibility(&header.lumps[LUMP_VISIBILITY]);
		/* From kmquake2: adding an extra parameter for .ent support. */
		CMod_LoadEntityString(&header.lumps[LUMP_ENTITIES], name);

		/* buf was allocated from the hunk (FS_LoadFileHunk) and is reclaimed
		   by the next map load's Mem_ClearIsland - do not FS_FreeFile it. */
	}

	*checksum = last_checksum;

	CM_InitBoxHull();

	{
		int vis_row_size = (numclusters + 7) >> 3;
		if (vis_row_size < 1) vis_row_size = 1;
		pvsrow = Hunk_Alloc(vis_row_size);
		phsrow = Hunk_Alloc(vis_row_size);
	}
	portalopen = Hunk_Alloc(MAX_MAP_AREAPORTALS * sizeof(qboolean));
	Mem_Zero(portalopen, MAX_MAP_AREAPORTALS * sizeof(qboolean));
	FloodAreaConnections();

	strcpy(map_name, name);

#ifdef PLATFORM_PC
	/* Named region covering the parsed collision arrays on the hunk island
	   (used = CM_GetHunkBytes). Visible via mem_regions on PC. */
	if (map_cmodels)
	{
		mem_region_t cr = Mem_RegionCreate(hunk_island, "collision",
			(void *)map_cmodels, CM_GetHunkBytes(), TAG_MAP);
		if (cr)
			Mem_RegionCommit((void *)map_cmodels, CM_GetHunkBytes());
	}
#endif

	return &map_cmodels[0];
}

cmodel_t *
CM_InlineModel(const char *name)
{
	int num;

	if (!name || (name[0] != '*'))
	{
		Com_Error(ERR_DROP, "%s: bad name", __func__);
	}

	num = (int)strtol(name + 1, (char **)NULL, 10);

	if ((num < 1) || (num >= numcmodels))
	{
		Com_Error(ERR_DROP, "%s: bad number", __func__);
	}

	return &map_cmodels[num];
}

int
CM_NumClusters(void)
{
	return numclusters;
}

int
CM_NumInlineModels(void)
{
	return numcmodels;
}

char *
CM_EntityString(void)
{
	return map_entitystring;
}

/*
 * Name passed to the last CM_LoadMap ("maps/x.bsp" form, "" when the
 * collision world is empty: cinematic/demo/pic servers and map
 * transitions). Lets world-less callers (e.g. the renderer's flare LOS
 * fallback) verify the collision map is the one being rendered before
 * tracing against it.
 */
const char *
CM_GetMapName(void)
{
	return map_name;
}

size_t
CM_GetHunkBytes(void)
{
	size_t total = 0;
	int vis_row_size = (numclusters + 7) >> 3;

	if (vis_row_size < 1)
	{
		vis_row_size = 1;
	}

	/* Parsed collision arrays on the hunk island. Intentionally excludes
	   the raw BSP file (cmod_base) and the software surface cache, which
	   the renderer tracks separately (models + TAG_SURFACE_CACHE). */
	total += (numcmodels       ?  numcmodels           : 1) * sizeof(cmodel_t);
	total += (numtexinfo)          * sizeof(mapsurface_t);
	total += (size_t)numtexinfo    * MCB_TEXNAME_SIZE;
	total += (numleafbrushes + 1)  * sizeof(unsigned short);
	total += (numbrushsides + 6)   * sizeof(cbrushside_t);
	total += (numbrushes + 1)      * sizeof(cbrush_t);
	total += (numleafs + 1)        * sizeof(mleaf_t);
	total += (numplanes + 12)      * sizeof(cplane_t);
	total += (numnodes + 6)        * sizeof(mnode_t);
	total += (numareas       ?  numareas           : 1) * sizeof(carea_t);
	total += (numareaportals ?  numareaportals     : 1) * sizeof(dareaportal_t);
	total += (size_t)numvisibility;          /* raw chunk bytes */
	total += (size_t)numentitychars + 1;     /* map_entitystring */
	total += (size_t)vis_row_size * 2;       /* pvsrow + phsrow */
	total += MAX_MAP_AREAPORTALS * sizeof(qboolean);  /* portalopen */

	return total;
}

int
CM_LeafContents(int leafnum)
{
	if ((leafnum < 0) || (leafnum >= numleafs))
	{
		Com_Error(ERR_DROP, "CM_LeafContents: bad number");
	}

	return map_leafs[leafnum].contents;
}

int
CM_LeafCluster(int leafnum)
{
	if ((leafnum < 0) || (leafnum >= numleafs))
	{
		Com_Error(ERR_DROP, "CM_LeafCluster: bad number");
	}

	return map_leafs[leafnum].cluster;
}

int
CM_LeafArea(int leafnum)
{
	if ((leafnum < 0) || (leafnum >= numleafs))
	{
		Com_Error(ERR_DROP, "CM_LeafArea: bad number");
	}

	return map_leafs[leafnum].area;
}

void
CM_DecompressVis(byte *in, byte *out)
{
	int c;
	byte *out_p;
	int row;
	const byte *end;

	row = (numclusters + 7) >> 3;
	out_p = out;
	end = map_visibility + numvisibility;

	if (!in || !numvisibility)
	{
		/* no vis info, so make all visible */
		while (row)
		{
			*out_p++ = 0xff;
			row--;
		}

		return;
	}

	do
	{
		if (in >= end)
		{
			/* not enough data, make the rest visible */
			while (out_p - out < row)
			{
				*out_p++ = 0xff;
			}

			Com_DPrintf("%s: warning: Vis has not enough data to decompress\n", __func__);
			return;
		}

		if (*in)
		{
			*out_p++ = *in++;
			continue;
		}

		if (in + 1 >= end)
		{
			while (out_p - out < row)
			{
				*out_p++ = 0xff;
			}

			Com_DPrintf("%s: warning: Vis has not enough data to decompress\n", __func__);
			return;
		}

		c = in[1];
		in += 2;

		if ((out_p - out) + c > row)
		{
			c = row - (out_p - out);
			Com_DPrintf("warning: Vis decompression overrun\n");
		}

		while (c)
		{
			*out_p++ = 0;
			c--;
		}
	}
	while (out_p - out < row);
}

/*
 * CM_GetVisibility
 *
 * Exposes the collision subsystem's single compressed-vis copy (the same raw
 * blob the baker writes to both sec 11 and sec 21 of the MCB1 container). The
 * renderer's world model points its ->vis at this to avoid keeping a second
 * ~150-300 KB copy of the vis in the hunk.
 *
 * Layout note: map_visibility has numclusters byte-swapped in place (see
 * MCB_LoadVisibility) and bitofs kept raw (CM_ClusterPVS LittleLong's them at
 * access). On little-endian (PC / SH-4 Dreamcast) this is byte-identical to
 * the pre-swapped copy the renderer used to allocate, so sharing it changes
 * nothing at runtime.
 *
 * Returns NULL when there is no vis (numvisibility == 0), so the renderer can
 * fall back to its "everything visible" mod_novis.
 */
const void *
CM_GetVisibility(void)
{
	return numvisibility > 0 ? map_visibility : NULL;
}

/*
 * CM_GetPlanes
 *
 * Exposes the collision subsystem's converted plane array (cplane_t, from
 * MCB sec 7). The baker writes the same raw planes to MCB sec 16, and on
 * little-endian (PC / SH-4 Dreamcast) the two sections are byte-identical
 * (verified: same count, same bytes on base1/power2), so the renderer's
 * world model points its ->planes here instead of converting a second
 * ~133-167 KB copy into the hunk - same pattern as CM_GetVisibility.
 * The box hull lives in collision's own appended +12 slots past
 * [0, *count), and the renderer never writes planes, so the shared prefix
 * is never disturbed. NULL (count 0) when no map is loaded; the renderer
 * then falls back to its private copy.
 */
const char *
CM_GetSurfaceNames(int *count)
{
	if (!map_surface_names || (numtexinfo <= 0) || (numnodes <= 0))
	{
		if (count)
		{
			*count = 0;
		}
		return NULL;
	}

	if (count)
	{
		*count = numtexinfo;
	}

	return map_surface_names;
}

qboolean
CM_GetBspTree(mnode_t **nodes, int *nodes_count, mleaf_t **leafs,
		int *leafs_count)
{
	if (!map_nodes || (numnodes <= 0) || !map_leafs || (numleafs <= 0))
	{
		if (nodes_count)
		{
			*nodes_count = 0;
		}
		if (leafs_count)
		{
			*leafs_count = 0;
		}
		return false;
	}

	if (nodes)
	{
		*nodes = map_nodes;
	}
	if (leafs)
	{
		*leafs = map_leafs;
	}
	if (nodes_count)
	{
		*nodes_count = numnodes;
	}
	if (leafs_count)
	{
		*leafs_count = numleafs;
	}
	return true;
}

const cplane_t *
CM_GetPlanes(int *count)
{
	if (!map_planes || numplanes <= 0)
	{
		if (count)
		{
			*count = 0;
		}
		return NULL;
	}

	if (count)
	{
		*count = numplanes;
	}

	return map_planes;
}

byte *
CM_ClusterPVS(int cluster)
{
	if ((cluster == -1) || !map_vis || (numvisibility <= 0) ||
		(cluster < 0) || (cluster >= map_vis->numclusters))
	{
		if (pvsrow)
		{
			Mem_Zero(pvsrow, (numclusters + 7) >> 3);
		}
	}
	else
	{
		CM_DecompressVis(map_visibility +
				LittleLong(map_vis->bitofs[cluster][DVIS_PVS]), pvsrow);
	}

	return pvsrow;
}

byte *
CM_ClusterPHS(int cluster)
{
	if ((cluster == -1) || !map_vis || (numvisibility <= 0) ||
		(cluster < 0) || (cluster >= map_vis->numclusters))
	{
		if (phsrow)
		{
			Mem_Zero(phsrow, (numclusters + 7) >> 3);
		}
	}
	else
	{
		CM_DecompressVis(map_visibility +
				LittleLong(map_vis->bitofs[cluster][DVIS_PHS]), phsrow);
	}

	return phsrow;
}

