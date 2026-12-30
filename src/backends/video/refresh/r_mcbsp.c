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

/*
 * Makroncast - r_mcbsp.c
 *
 * MCBSP fast path for the shared brush-model loader (renderer-agnostic).
 *
 * Consumes the render sections of an MCB1 container baked offline by
 * cook/mcbsp.py. Every runtime pointer is rebuilt from a baked index,
 * every scratch field comes back zero-filled from Hunk_Alloc(), and all
 * geometry numbers (surface extents, node/leaf minmaxs, submodel radii)
 * were pre-expanded by the baker using float32-exact replicas of the
 * classic arithmetic - so this path performs no per-element math beyond
 * endian conversion and produces the same hunk contents as the classic
 * IBSP loaders.
 *
 * Shared by the GL and native-PVR builds; it contains no GL calls, only
 * shared structures.
 */

#include "r_shared.h"
#include "../../../common/header/files.h"
#include "../../../common/header/memory.h"
#include "../../../common/header/mcbsp.h"
#include "../../metrics/metrics_load.h"

/* Per-section world-load split (GD-ROM vs SH-4).
 * In release MLOAD_Record is a no-op and this is a bare call. */
#if ENABLE_METRICS
#define MCBSP_MEASURED(sec, tag, stmt) \
	do { \
		int mcb_t0 = Sys_Milliseconds(); \
		stmt; \
		MLOAD_Record(MLOAD_MCB, tag, \
			(unsigned)mcbr_sec_len[sec], \
			(unsigned)(Sys_Milliseconds() - mcb_t0)); \
	} while (0)
#else
#define MCBSP_MEASURED(sec, tag, stmt) stmt
#endif

#define MCBR_MAX_SECTIONS 26

/* Fixed 64 KB streaming ring (see MCBR_DataRange). Converters pull
   their section through it in stride-sized pieces; bulk sections
   bypass it via MCBR_ReadDirect. */
#define MCBR_CHUNK_BYTES (64 * 1024)
#define MCBR_CHUNK_COUNT(t) (MCBR_CHUNK_BYTES / (int)sizeof(t))

static int mcbr_sec_ofs[MCBR_MAX_SECTIONS];
static int mcbr_sec_len[MCBR_MAX_SECTIONS];
static uint32_t mcbr_flags;
static fileHandle_t mcbr_f;
static byte *mcbr_scratch;
static int mcbr_scratch_len;

/* Last MCBR_Data failure, surfaced in the DROP message (DPrintf alone
   never reaches a fatal-error report). */
static char mcbr_failreason[128] = "unknown";

static void
MCBR_ResetSections(void)
{
	memset(mcbr_sec_ofs, 0, sizeof(mcbr_sec_ofs));
	memset(mcbr_sec_len, 0, sizeof(mcbr_sec_len));
	mcbr_flags = 0;
}

static qboolean
MCBR_FindSections(const byte *base, int length)
{
	const byte *dir;
	uint32_t nsec, i;

	MCBR_ResetSections();

	if ((length < MCB1_HEADER_SIZE) ||
		(memcmp(base, "MCB1", 4) != 0) ||
		(LittleLong(*(const uint32_t *)(base + 4)) != MCB1_VERSION))
	{
		return false;
	}

	mcbr_flags = LittleLong(*(const uint32_t *)(base + 8));
	nsec = LittleLong(*(const uint32_t *)(base + 4 * 5));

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

		if ((id < MCB_SEC_RVERTEX) || (id >= MCBR_MAX_SECTIONS))
		{
			continue; /* collision sections live below these */
		}

		if (ofs > (uint32_t)length || len > (uint32_t)length - ofs ||
			(len > 0 && ofs < MCB1_HEADER_SIZE + nsec * MCB1_DIR_ENTRY_SIZE))
		{
			return false;
		}

		mcbr_sec_ofs[id] = (int)ofs;
		mcbr_sec_len[id] = (int)len;
	}

	/* structural sections must be present (empty blobs allowed); the
	   lighting blob may legitimately be absent on fullbright maps, and
	   the renderer vis blob (sec 21) is obsolete since the baker v3
	   stopped emitting it - the renderer shares the collision copy
	   via CM_GetVisibility(), so old files with it still load but new
	   files no longer carry the ~150-300 KB duplicate. */
	for (i = MCB_SEC_RVERTEX; i <= MCB_SEC_RSUBMODEL; i++)
	{
		if ((i == MCB_SEC_RVIS) || (i == MCB_SEC_REDGE) ||
			(mcbr_sec_ofs[i] != 0) || (mcbr_sec_len[i] > 0))
		{
			continue;
		}

		return false;
	}

	return true;
}

/*
 * Chunked section reader: streams (ofs, len) from the open .mcbsp into
 * the fixed MCBR_CHUNK_BYTES ring. Converters call it in stride-sized
 * pieces (see MCBR_CHUNK_COUNT); bulk sections bypass it via
 * MCBR_ReadDirect(). len must fit the ring - callers split sections.
 */
static const byte *
MCBR_DataRange(int id, int ofs, int len)
{
	if ((len < 0) || (len > mcbr_scratch_len))
	{
		Com_DPrintf("%s: section %d len %d outside scratch (len %d)\n",
				__func__, id, len, mcbr_scratch_len);
		Q_strlcpy(mcbr_failreason, "len outside scratch", sizeof(mcbr_failreason));
		return NULL;
	}

	if (FS_FSeek(mcbr_f, ofs, FS_SEEK_SET) != 0)
	{
		Com_DPrintf("%s: section %d seek to ofs %d FAILED\n",
				__func__, id, ofs);
		Q_strlcpy(mcbr_failreason, "seek failed", sizeof(mcbr_failreason));
		return NULL;
	}

	if (FS_Read(mcbr_scratch, len, mcbr_f) != len)
	{
		Com_DPrintf("%s: section %d SHORT READ (wanted %d at ofs %d)\n",
				__func__, id, len, ofs);
		Q_strlcpy(mcbr_failreason, "short read", sizeof(mcbr_failreason));
		return NULL;
	}

	return mcbr_scratch;
}

/*
 * Section payload pointer; stride/count validated by the caller.
 *
 * Streams the section from the open .mcbsp into the reusable scratch
 * buffer. Converters call MCBR_DataRange in stride-sized pieces (see
 * MCBR_CHUNK_COUNT); bulk sections read straight into their destination
 * via MCBR_ReadDirect(), so the big lightdata blob never occupies the
 * scratch.
 */
/* Validated record count for a section (same gate the old whole-section
   accessor enforced): non-empty, stride-aligned. */
static int
MCBR_Count(int id, int stride)
{
	int len = mcbr_sec_len[id];

	if ((len <= 0) || (len % stride))
	{
		Com_Error(ERR_DROP, "MCBSP: bad render section %d (len %d)",
				id, len);
	}

	return len / stride;
}

/*
 * Reads a section straight into a caller-supplied destination (bulk
 * copy where the baked layout is already the runtime layout: vertexes,
 * edges, surfedges, lightdata, vis, texnames). No scratch involved.
 * A failed seek/short read is fatal: silently continuing would leave the
 * destination zero-filled (collapsed map / missing lightdata).
 */
static void
MCBR_ReadDirect(int id, void *dst, int len)
{
	int ofs = mcbr_sec_ofs[id];

	if ((len > mcbr_sec_len[id]) ||
		(FS_FSeek(mcbr_f, ofs, FS_SEEK_SET) != 0) ||
		(FS_Read(dst, len, mcbr_f) != len))
	{
		Com_Error(ERR_DROP, "MCBSP: failed reading section %d", id);
	}
}

static int
count_sections(void)
{
	int n = 0;

	for (int i = 0; i < MCBR_MAX_SECTIONS; i++)
	{
		if (mcbr_sec_len[i] > 0)
		{
			n++;
		}
	}

	return n;
}

/* ---------------------------------------------------------------------- */

static void
MCBSP_LoadVertexes(model_t *loadmodel)
{
	mvertex_t *out;
	int count;

	count = MCBR_Count(MCB_SEC_RVERTEX, (int)sizeof(mvertex_t));
	out = Hunk_HighAlloc(count * sizeof(*out));
	if (!out)
	{
		Com_Error(ERR_DROP, "MCBSP: high vertex alloc failed (%d bytes)",
				(int)(count * sizeof(*out)));
	}

	loadmodel->vertexes = out;
	loadmodel->numvertexes = count;

	/* Dreamcast and PC are little-endian: dvertex and mvertex share the
	   exact 12-byte layout, so the baked blob is read straight in. */
	MCBR_ReadDirect(MCB_SEC_RVERTEX, out, count * sizeof(dvertex_t));
}

static void
MCBSP_LoadRingverts(model_t *loadmodel)
{
	uint16_t *out;
	int i, count;

	count = MCBR_Count(MCB_SEC_RSURFEDGE, (int)sizeof(uint16_t));
	out = Hunk_HighAlloc(count * sizeof(*out));
	if (!out)
	{
		Com_Error(ERR_DROP, "MCBSP: high ringvert alloc failed (%d bytes)",
				(int)(count * sizeof(*out)));
	}

	loadmodel->ringverts = out;
	loadmodel->numringverts = count;

	MCBR_ReadDirect(MCB_SEC_RSURFEDGE, out, count * sizeof(uint16_t));

	for (i = 0; i < count; i++)
	{
		if (out[i] >= loadmodel->numvertexes)
		{
			Com_Error(ERR_DROP, "MCBSP: bad ring vertex index %u",
					(unsigned)out[i]);
		}
	}
}

static void
MCBSP_LoadLightdata(model_t *loadmodel)
{
	int len = mcbr_sec_len[MCB_SEC_LIGHTDATA];
	qboolean packed = (mcbr_flags & MCB_FLAG_LIGHT565) != 0;

	r_lightdata565 = packed;

	loadmodel->lightdata = NULL;
	loadmodel->lightdata_filelen = 0;

	if (len <= 0)
	{
		return; /* fullbright map */
	}

	if (packed && (len & 1))
	{
		Com_Error(ERR_DROP, "MCBSP: odd packed lightdata length %d", len);
	}

	loadmodel->lightdata = Hunk_Alloc(len);
	MCBR_ReadDirect(MCB_SEC_LIGHTDATA, loadmodel->lightdata, len);
	loadmodel->lightdata_filelen = len;
}

static void
MCBSP_LoadPlanes(model_t *loadmodel)
{
	const mcb_plane_t *in;
	cplane_t *out;
	int i, count, k, n;

	/* Borrow collision's converted planes (byte-identical sections, box
	   hull in collision's own appended slots, renderer never writes).
	   Falls back to a private copy when collision didn't load. */
	out = (cplane_t *)CM_GetPlanes(&count);
	if (out && (count > 0))
	{
		loadmodel->planes = out;
		loadmodel->numplanes = count;
		return;
	}

	count = MCBR_Count(MCB_SEC_RPLANE, (int)sizeof(mcb_plane_t));
	out = Hunk_Alloc(count * sizeof(*out));

	loadmodel->planes = out;
	loadmodel->numplanes = count;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCBR_CHUNK_COUNT(mcb_plane_t))
			n = MCBR_CHUNK_COUNT(mcb_plane_t);
		in = (const mcb_plane_t *)MCBR_DataRange(MCB_SEC_RPLANE,
				mcbr_sec_ofs[MCB_SEC_RPLANE] +
				i * (int)sizeof(mcb_plane_t),
				n * (int)sizeof(mcb_plane_t));
		if (!in)
		{
			Com_Error(ERR_DROP, "MCBSP: failed reading section %d (%s)",
					MCB_SEC_RPLANE, mcbr_failreason);
		}
		for (k = 0; k < n; k++, in++, out++, i++)
		{
			out->normal[0] = LittleFloat(in->normal[0]);
			out->normal[1] = LittleFloat(in->normal[1]);
			out->normal[2] = LittleFloat(in->normal[2]);
			out->dist = LittleFloat(in->dist);
			out->type = in->type;
			out->signbits = in->signbits;
		}
	}
}

static void
MCBSP_LoadTexinfo(model_t *loadmodel)
{
	const mcb_rtexinfo_t *in;
	mtexinfo_t *out;
	char *names;
	const char *shared_names;
	int shared_count, i, count, k, n;

	count = MCBR_Count(MCB_SEC_RTEXINFO, (int)sizeof(mcb_rtexinfo_t));

	if (mcbr_sec_len[MCB_SEC_RTEXNAME] != count * MCB_TEXNAME_SIZE)
	{
		Com_Error(ERR_DROP, "MCBSP: texname table mismatch (%d names "
				"for %d texinfos)",
				mcbr_sec_len[MCB_SEC_RTEXNAME] / MCB_TEXNAME_SIZE,
				count);
	}

	out = Hunk_Alloc(count * sizeof(*out));
	loadmodel->texinfo = out;
	loadmodel->numtexinfo = count;

	/* persistent name slots for vid_restart re-resolution. Share the
	   collision loader's contiguous table when it matches this map; only
	   fall back to a private copy when the collision world didn't load
	   the same map (renderer-only / classic-BSP fallback). */
	shared_count = 0;
	shared_names = CM_GetSurfaceNames(&shared_count);
	if (shared_names && (shared_count == count))
	{
		names = (char *)shared_names;
	}
	else
	{
		names = Hunk_Alloc(count * MCB_TEXNAME_SIZE);
		MCBR_ReadDirect(MCB_SEC_RTEXNAME, names,
			count * MCB_TEXNAME_SIZE);
	}
	loadmodel->texnames = names;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCBR_CHUNK_COUNT(mcb_rtexinfo_t))
			n = MCBR_CHUNK_COUNT(mcb_rtexinfo_t);
		in = (const mcb_rtexinfo_t *)MCBR_DataRange(MCB_SEC_RTEXINFO,
				mcbr_sec_ofs[MCB_SEC_RTEXINFO] +
				i * (int)sizeof(mcb_rtexinfo_t),
				n * (int)sizeof(mcb_rtexinfo_t));
		if (!in)
		{
			Com_Error(ERR_DROP, "MCBSP: failed reading section %d (%s)",
					MCB_SEC_RTEXINFO, mcbr_failreason);
		}
		for (k = 0; k < n; k++, in++, out++, i++)
		{
		struct image_s *image;
		const char *ti_name = names + i * MCB_TEXNAME_SIZE;
		int next = LittleLong(in->next_idx);

		for (int j = 0; j < 4; j++)
		{
			out->vecs[0][j] = LittleFloat(in->vecs[0][j]);
			out->vecs[1][j] = LittleFloat(in->vecs[1][j]);
		}

		out->flags = LittleLong(in->flags);
		out->numframes = LittleLong(in->numframes);
		out->next = (next >= 0) ? loadmodel->texinfo + next : NULL;

		/* NOTE: images MUST resolve here, not in a later pass.
		 * LM_BuildPolygonFromSurface (faces, below) bakes texture UVs
		 * as s/width t/height via LM_FillPolyVert: with image still
		 * NULL the polygons get infinite UVs and sample the clamped
		 * edge texel (flat world, warp water unaffected). Deferring
		 * R_FindImage past the faces pass is not an option without
		 * splitting vert-build from UV-normalize. */
		image = NULL;
		if (ti_name[0])
		{
			image = GetTexImage(ti_name, (findimage_t)R_FindImage);
		}

		if (!image)
		{
			Com_Printf("%s: Couldn't load %s\n", __func__, ti_name);
			image = r_notexture;
		}

		out->image = image;

		if (ti_name[0])
		{
			char glowname[MAX_QPATH];
			Com_sprintf(glowname, sizeof(glowname),
					"textures/%s.wal", ti_name);
			out->glow_image = GetGlowImage(glowname, it_wall,
					(findimage_t)R_FindImage);
		}
		else
		{
			out->glow_image = NULL;
		}
		}
	}
}

/*
 * Fill pass: rebuild msurface_t from the pre-expanded face records.
 * Extents math was done by the baker (float32-exact); warp faces still
 * go through R_SubdivideSurface because they build new polygons.
 */
static void
MCBSP_LoadFaces(model_t *loadmodel)
{
	const mcb_rface_t *in;
	msurface_t *out;
	int i, count, n;
	msurface_t **sorted;
	int nsorted, k;
	size_t arena_bytes = 0;
#if ENABLE_METRICS
	int mload_t0;
#endif

	count = MCBR_Count(MCB_SEC_RFACE, (int)sizeof(mcb_rface_t));
	out = Hunk_Alloc(count * sizeof(*out));

	loadmodel->surfaces = out;
	loadmodel->numsurfaces = count;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCBR_CHUNK_COUNT(mcb_rface_t))
			n = MCBR_CHUNK_COUNT(mcb_rface_t);
		in = (const mcb_rface_t *)MCBR_DataRange(MCB_SEC_RFACE,
				mcbr_sec_ofs[MCB_SEC_RFACE] +
				i * (int)sizeof(mcb_rface_t),
				n * (int)sizeof(mcb_rface_t));
		if (!in)
		{
			Com_Error(ERR_DROP, "MCBSP: failed reading section %d (%s)",
					MCB_SEC_RFACE, mcbr_failreason);
		}
		for (k = 0; k < n; k++, in++, out++, i++)
		{
		int ti = LittleLong(in->texinfo_idx);
		int lightofs = LittleLong(in->lightofs);
		int pidx = LittleLong(in->plane_idx);

		if ((ti < 0) || (ti >= loadmodel->numtexinfo))
		{
			Com_Error(ERR_DROP, "%s: bad texinfo number", __func__);
		}
		if (pidx < 0 || pidx >= loadmodel->numplanes)
		{
			Com_Error(ERR_DROP, "%s: bad plane index", __func__);
		}

		out->firstedge = LittleLong(in->firstedge);
		out->numedges = LittleShort(in->numedges);
		out->flags = LittleShort(in->flags);
		out->plane = loadmodel->planes + pidx;
		if (out->numedges < 3 ||
			out->firstedge < 0 ||
			out->firstedge > loadmodel->numringverts ||
			out->numedges > loadmodel->numringverts - out->firstedge)
		{
			Com_Error(ERR_DROP, "%s: bad face edge range", __func__);
		}
		out->texinfo = loadmodel->texinfo + ti;
		out->entity = NULL;
		out->texturemins[0] = LittleShort(in->texturemins[0]);
		out->texturemins[1] = LittleShort(in->texturemins[1]);
		out->extents[0] = LittleShort(in->extents[0]);
		out->extents[1] = LittleShort(in->extents[1]);

		for (int j = 0; j < MAXLIGHTMAPS; j++)
		{
			out->styles[j] = in->styles[j];
		}

		out->samples = (lightofs == -1 || !loadmodel->lightdata ||
			lightofs < 0 || lightofs >= loadmodel->lightdata_filelen) ?
			NULL : loadmodel->lightdata + lightofs;

		if (r_fixsurfsky->value && (out->texinfo->flags & SURF_SKY))
		{
			out->flags |= SURF_DRAWSKY;
		}

		if (out->flags & SURF_DRAWTURB)
		{
			R_SubdivideSurface(loadmodel, out);
		}
		else
		{
			arena_bytes += (size_t)GLPolyArenaSize(out->numedges);
		}
		}
	}

	/* One arena allocation for all non-warp polygons (arena takes the
	 * slack for ear-clipped triangles; warp polys keep Hunk_Alloc). */
	arena_bytes = HUNK_ALIGN_SIZE(arena_bytes + LM_EARCLIP_SLACK);
	LM_PolyArenaBegin(arena_bytes);

	/* Second pass: build the lightmap atlas (identical to classic).
	 * Large surfaces allocate first (fewer atlases, less VRAM);
	 * polygon construction stays in map order. */
	LM_BeginBuildingLightmaps(loadmodel);
#if ENABLE_METRICS
	mload_t0 = Sys_Milliseconds();
#endif
	out = loadmodel->surfaces;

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
		for (i = 0; i < count; i++, out++)
		{
			if (out->texinfo->flags & (SURF_SKY | SURF_TRANS33 | SURF_TRANS66 | SURF_WARP))
				continue;
			LM_CreateSurfaceLightmap(out);
		}
		out = loadmodel->surfaces;
	}

	for (i = 0; i < count; i++, out++)
	{
		if (!(out->texinfo->flags & SURF_WARP))
		{
			LM_BuildPolygonFromSurface(loadmodel, out);
		}
	}

	LM_EndBuildingLightmaps();
#ifdef DEBUG_BUILD
	Com_Printf("MCBSP polyhash %s %08x\n", loadmodel->name,
			(unsigned)R_PolyHash(loadmodel));
#endif
#if ENABLE_METRICS
	/* Bake+seal (pack RGB565 + VRAM upload included): the SH-4 CPU
	 * share of the world load. Bytes unknown here (atlas-owned); the
	 * ms is the signal, rate is skipped for 0-byte rows. */
	MLOAD_Record(MLOAD_LM, "lm:bake", 0,
		(unsigned)(Sys_Milliseconds() - mload_t0));
#endif
}

static void
MCBSP_LoadMarksurfaces(model_t *loadmodel)
{
	const uint32_t *in;
	msurface_t **out;
	int i, count, k, n;

	count = MCBR_Count(MCB_SEC_RMARKSURF, (int)sizeof(uint32_t));
	out = Hunk_Alloc(count * sizeof(*out));

	loadmodel->marksurfaces = out;
	loadmodel->nummarksurfaces = count;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCBR_CHUNK_COUNT(uint32_t))
			n = MCBR_CHUNK_COUNT(uint32_t);
		in = (const uint32_t *)MCBR_DataRange(MCB_SEC_RMARKSURF,
				mcbr_sec_ofs[MCB_SEC_RMARKSURF] +
				i * (int)sizeof(uint32_t),
				n * (int)sizeof(uint32_t));
		if (!in)
		{
			Com_Error(ERR_DROP, "MCBSP: failed reading section %d (%s)",
					MCB_SEC_RMARKSURF, mcbr_failreason);
		}
		for (k = 0; k < n; k++, i++)
		{
			unsigned j = LittleLong(in[k]);

			if (j >= (unsigned)loadmodel->numsurfaces)
			{
				Com_Error(ERR_DROP, "%s: bad surface number", __func__);
			}

			out[i] = loadmodel->surfaces + j;
		}
	}
}

static void
MCBSP_LoadVisibility(model_t *loadmodel)
{
	/* Share the collision subsystem's compressed-vis copy instead of keeping
	   a second ~150-300 KB copy in the hunk: the baker writes the same raw
	   visibility blob to both sec 11 (collision) and sec 21 (renderer), and
	   on little-endian the two copies are byte-identical (see
	   CM_GetVisibility). sec 21 is no longer read. A NULL return means no
	   vis -> Mod_ClusterPVS falls back to mod_novis (everything visible). */
	loadmodel->vis = (dvis_t *)CM_GetVisibility();
}

static void
MCBSP_LoadLeafs(model_t *loadmodel, qboolean share_tree)
{
	const mcb_rleaf_t *in;
	mleaf_t *out;
	mnode_t *shared_nodes = NULL;
	mleaf_t *shared_leafs = NULL;
	int shared_nn = 0, shared_nl = 0;
	int i, count, k, n;

	count = MCBR_Count(MCB_SEC_RLEAF, (int)sizeof(mcb_rleaf_t));
	if (share_tree)
	{
		if (!CM_GetBspTree(&shared_nodes, &shared_nn, &shared_leafs,
				&shared_nl) || (shared_nl != count))
		{
			Com_Error(ERR_DROP, "MCBSP: shared leaf tree mismatch");
		}
		out = shared_leafs;
	}
	else
	{
		out = Hunk_Alloc(count * sizeof(*out));
	}

	loadmodel->leafs = out;
	loadmodel->numleafs = count;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCBR_CHUNK_COUNT(mcb_rleaf_t))
			n = MCBR_CHUNK_COUNT(mcb_rleaf_t);
		in = (const mcb_rleaf_t *)MCBR_DataRange(MCB_SEC_RLEAF,
				mcbr_sec_ofs[MCB_SEC_RLEAF] +
				i * (int)sizeof(mcb_rleaf_t),
				n * (int)sizeof(mcb_rleaf_t));
		if (!in)
		{
			Com_Error(ERR_DROP, "MCBSP: failed reading section %d (%s)",
					MCB_SEC_RLEAF, mcbr_failreason);
		}
		for (k = 0; k < n; k++, in++, out++, i++)
		{
			unsigned firstleafface = LittleLong(in->firstmarksurface_idx);

			for (int j = 0; j < 6; j++)
			{
			out->minmaxs[j] = LittleFloat(in->minmaxs[j]);
			}

			out->contents = LittleLong(in->contents);
			out->cluster = LittleLong(in->cluster);
			out->area = LittleLong(in->area);
			out->nummarksurfaces = LittleLong(in->nummarksurfaces);
			if (out->cluster < -1 ||
				(out->cluster >= 0 && loadmodel->vis &&
				 out->cluster >= loadmodel->vis->numclusters))
			{
				Com_Error(ERR_DROP, "%s: bad leaf cluster in %s",
					__func__, loadmodel->name);
			}
			if (out->nummarksurfaces < 0 ||
				firstleafface > (unsigned)loadmodel->nummarksurfaces ||
				(unsigned)out->nummarksurfaces >
				(unsigned)loadmodel->nummarksurfaces - firstleafface)
			{
			Com_Error(ERR_DROP, "%s: wrong marksurfaces position in %s",
					__func__, loadmodel->name);
			}
			out->firstmarksurface = loadmodel->marksurfaces + firstleafface;
		}
	}
}

static void
MCBSP_LoadNodes(model_t *loadmodel, qboolean share_tree)
{
	const mcb_rnode_t *in;
	mnode_t *out;
	mnode_t *shared_nodes = NULL;
	mleaf_t *shared_leafs = NULL;
	int shared_nn = 0, shared_nl = 0;
	int i, count, k, n;

	count = MCBR_Count(MCB_SEC_RNODE, (int)sizeof(mcb_rnode_t));
	if (share_tree)
	{
		if (!CM_GetBspTree(&shared_nodes, &shared_nn, &shared_leafs,
				&shared_nl) || (shared_nn != count) ||
			(shared_leafs != loadmodel->leafs))
		{
			Com_Error(ERR_DROP, "MCBSP: shared node tree mismatch");
		}
		out = shared_nodes;
	}
	else
	{
		out = Hunk_Alloc(count * sizeof(*out));
	}

	loadmodel->nodes = out;
	loadmodel->numnodes = count;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCBR_CHUNK_COUNT(mcb_rnode_t))
			n = MCBR_CHUNK_COUNT(mcb_rnode_t);
		in = (const mcb_rnode_t *)MCBR_DataRange(MCB_SEC_RNODE,
				mcbr_sec_ofs[MCB_SEC_RNODE] +
				i * (int)sizeof(mcb_rnode_t),
				n * (int)sizeof(mcb_rnode_t));
		if (!in)
		{
			Com_Error(ERR_DROP, "MCBSP: failed reading section %d (%s)",
					MCB_SEC_RNODE, mcbr_failreason);
		}
		for (k = 0; k < n; k++, in++, out++, i++)
		{
			int pidx = LittleLong(in->plane_idx);

			for (int j = 0; j < 6; j++)
			{
				out->minmaxs[j] = LittleFloat(in->minmaxs[j]);
			}

			if (!share_tree)
			{
				if (pidx < 0 || pidx >= loadmodel->numplanes)
					Com_Error(ERR_DROP, "%s: bad node plane",
						__func__);
				out->plane = loadmodel->planes + pidx;
			}
			out->firstsurface = LittleShort(in->firstsurface);
			out->numsurfaces = LittleShort(in->numsurfaces);
			out->contents = CONTENTS_NODE;

			for (int j = 0; j < 2; j++)
			{
				int v = LittleLong(in->children[j]);

				if (v >= 0)
				{
					if (v >= count)
						Com_Error(ERR_DROP, "%s: bad node child", __func__);
					out->children[j] = loadmodel->nodes + v;
				}
				else
				{
					long leaf = (long)-1 - (long)v;

					if (leaf < 0 || leaf >= loadmodel->numleafs)
						Com_Error(ERR_DROP, "%s: bad node leaf child", __func__);
					out->children[j] =
						(mnode_t *)(loadmodel->leafs + leaf);
				}
			}
		}
	}

	Mod_SetParent(loadmodel->nodes, NULL);
}

static void
MCBSP_LoadSubmodels(model_t *loadmodel)
{
	const mcb_rsubmodel_t *in;
	model_t *out;
	int i, count, k, n;

	count = MCBR_Count(MCB_SEC_RSUBMODEL, (int)sizeof(mcb_rsubmodel_t));
	out = Hunk_Alloc(count * sizeof(*out));

	loadmodel->submodels = out;
	loadmodel->numsubmodels = count;

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCBR_CHUNK_COUNT(mcb_rsubmodel_t))
			n = MCBR_CHUNK_COUNT(mcb_rsubmodel_t);
		in = (const mcb_rsubmodel_t *)MCBR_DataRange(MCB_SEC_RSUBMODEL,
				mcbr_sec_ofs[MCB_SEC_RSUBMODEL] +
				i * (int)sizeof(mcb_rsubmodel_t),
				n * (int)sizeof(mcb_rsubmodel_t));
		if (!in)
		{
			Com_Error(ERR_DROP, "MCBSP: failed reading section %d (%s)",
					MCB_SEC_RSUBMODEL, mcbr_failreason);
		}
		for (k = 0; k < n; k++, in++, i++)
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

			Com_sprintf(out->name, sizeof(out->name), "*%d", i);

			for (int j = 0; j < 3; j++)
			{
				/* spread already applied by the baker, float32-exact */
				out->mins[j] = LittleFloat(in->mins[j]);
				out->maxs[j] = LittleFloat(in->maxs[j]);
				out->origin[j] = LittleFloat(in->origin[j]);
			}

			out->radius = LittleFloat(in->radius);
			out->firstnode = LittleLong(in->firstnode);
			out->firstmodelsurface = LittleLong(in->firstmodelsurface);
			out->nummodelsurfaces = LittleLong(in->nummodelsurfaces);
			out->numleafs = 0;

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

			out++;
		}
	}
}

/* ---------------------------------------------------------------------- */

/*
 * Replicates calcTexinfoAndFacesSize()'s glpoly estimate from the baked
 * face records (same formula, same slack).
 */
static int
MCBSP_CalcFacesSize(int nti, qboolean share_names)
{
	const mcb_rface_t *in;
	int count = MCBR_Count(MCB_SEC_RFACE, (int)sizeof(mcb_rface_t));
	int i, k, n, ret, numWarpFaces = 0;

	ret = HUNK_ALIGN_SIZE(count * sizeof(msurface_t));
	ret += HUNK_ALIGN_SIZE(nti * sizeof(mtexinfo_t));
	if (!share_names)
	{
		ret += HUNK_ALIGN_SIZE(nti * MCB_TEXNAME_SIZE);
	}

	i = 0;
	while (i < count)
	{
		n = count - i;
		if (n > MCBR_CHUNK_COUNT(mcb_rface_t))
			n = MCBR_CHUNK_COUNT(mcb_rface_t);
		in = (const mcb_rface_t *)MCBR_DataRange(MCB_SEC_RFACE,
				mcbr_sec_ofs[MCB_SEC_RFACE] +
				i * (int)sizeof(mcb_rface_t),
				n * (int)sizeof(mcb_rface_t));
		if (!in)
		{
			Com_Error(ERR_DROP, "MCBSP: failed reading section %d (%s)",
					MCB_SEC_RFACE, mcbr_failreason);
		}
		for (k = 0; k < n; k++, in++, i++)
		{
			if (LittleShort(in->flags) & SURF_DRAWTURB)
			{
				numWarpFaces++;
			}
			else
			{
				int numverts = LittleShort(in->numedges);

				ret += GLPolyArenaSize(numverts);
			}
		}
	}

	ret += numWarpFaces * MEM_KB(48);
	ret += MEM_KB(256);
	ret += LM_EARCLIP_SLACK; /* ear-clipped tris (r_fanrotate path) */

	return ret;
}

qboolean
Mod_LoadBrushModelMCBSP(model_t *mod, const char *name)
{
	byte hdrbuf[MCB1_HEADER_SIZE + 64 * MCB1_DIR_ENTRY_SIZE];
	char dcname[MAX_QPATH];
	fileHandle_t f;
	int length, hunkSize = 0, nsec;
	int np, nti, nm, nl, nn, ns;
	int name_count;
	const char *shared_names;
	size_t nl2;
	size_t temp_mark;
	qboolean share_planes;
	qboolean share_names = false;
	qboolean share_tree;

	/* Maps are referenced by their .bsp name; the pre-cooked sibling is
	   the actual data on disk. */
	Q_strlcpy(dcname, name, sizeof(dcname));
	nl2 = strlen(dcname);

	if ((nl2 >= 5) && (nl2 - 4 + sizeof(".mcbsp") <= sizeof(dcname)) &&
		(strcmp(dcname + nl2 - 4, ".bsp") == 0))
	{
		memcpy(dcname + nl2 - 4, ".mcbsp", sizeof(".mcbsp"));
	}

	length = FS_FOpenFile(dcname, &f, false);

	if (length <= 0)
	{
		Q_strlcpy(mcbr_failreason, "open failed", sizeof(mcbr_failreason));
		Com_DPrintf("%s: %s open failed (len %d)\n", __func__, dcname, length);
		return false;
	}

	/* Stream the header + section directory (not the whole container). */
	if (FS_Read(hdrbuf, MCB1_HEADER_SIZE, f) != MCB1_HEADER_SIZE)
	{
		Q_strlcpy(mcbr_failreason, "short header read", sizeof(mcbr_failreason));
		Com_DPrintf("%s: %s short header read\n", __func__, dcname);
		FS_FCloseFile(f);
		return false;
	}

	nsec = LittleLong(((const mcb_header_t *)hdrbuf)->num_sections);

	if ((nsec <= 0) || (nsec > 64))
	{
		Q_strlcpy(mcbr_failreason, "bad section count", sizeof(mcbr_failreason));
		Com_DPrintf("%s: %s bad section count %d\n", __func__, dcname, nsec);
		FS_FCloseFile(f);
		return false;
	}

	if (FS_Read(hdrbuf + MCB1_HEADER_SIZE,
			nsec * MCB1_DIR_ENTRY_SIZE, f) !=
		nsec * MCB1_DIR_ENTRY_SIZE)
	{
		Q_strlcpy(mcbr_failreason, "short directory read", sizeof(mcbr_failreason));
		Com_DPrintf("%s: %s short directory read\n", __func__, dcname);
		FS_FCloseFile(f);
		return false;
	}

	if (!MCBR_FindSections(hdrbuf, length))
	{
		Q_strlcpy(mcbr_failreason, "section directory invalid", sizeof(mcbr_failreason));
		Com_DPrintf("%s: %s section directory invalid (len %d, nsec %d)\n",
			__func__, dcname, length, nsec);
		FS_FCloseFile(f);
		return false;
	}

	mcbr_f = f;
	Q_strlcpy(mcbr_failreason, "unknown", sizeof(mcbr_failreason));

	/* Fixed 64 KB streaming ring (see MCBR_DataRange): converters pull
	   their section through it in stride-sized pieces. Bulk sections
	   read straight into their destination via MCBR_ReadDirect(), so
	   the big lightdata blob never occupies the scratch. Lives in the
	   zone (TAG_TEMP), not the hunk: the hunk is a bump allocator (no
	   individual free) and this scratch is only used during the load,
	   so a hunk copy would stay dead for the whole map session.
	   Freed at the end of Mod_LoadBrushModelMCBSP. A section-sized
	   scratch (up to ~320 KB) no longer fits the zone on second map
	   loads, hence the fixed ring. */
	/* Share collision's converted planes when available (MCB sec 7 and
	   sec 16 are byte-identical by bake): skips the RPLANE scratch read
	   and the private hunk copy (~133-167 KB). Falls back to a private
	   copy if collision didn't load (same pattern as the sec-21 VIS
	   share). Decided once here; MCBSP_LoadPlanes re-checks the same
	   getter (no reload happens in between). */
	share_planes = (CM_GetPlanes(NULL) != NULL);

	mcbr_scratch = Mem_GetMCBScratch(MCBR_CHUNK_BYTES);
	mcbr_scratch_len = MCBR_CHUNK_BYTES;

	if (!mcbr_scratch)
	{
		Q_strlcpy(mcbr_failreason, "no zone for scratch", sizeof(mcbr_failreason));
		FS_FCloseFile(f);
		Com_DPrintf("%s: %s no zone for %d KB scratch\n",
				__func__, dcname, (int)(MCBR_CHUNK_BYTES / 1024));
		return false;
	}

	np = mcbr_sec_len[MCB_SEC_RPLANE] / (int)sizeof(mcb_plane_t);
	nti = mcbr_sec_len[MCB_SEC_RTEXINFO] / (int)sizeof(mcb_rtexinfo_t);
	nm = mcbr_sec_len[MCB_SEC_RMARKSURF] / (int)sizeof(uint32_t);
	nl = mcbr_sec_len[MCB_SEC_RLEAF] / (int)sizeof(mcb_rleaf_t);
	nn = mcbr_sec_len[MCB_SEC_RNODE] / (int)sizeof(mcb_rnode_t);
	ns = mcbr_sec_len[MCB_SEC_RSUBMODEL] / (int)sizeof(mcb_rsubmodel_t);

	/* Share collision's contiguous 32-byte texname table when present
	   and matching this map's texinfo count (same pattern as planes/vis). */
	name_count = 0;
	shared_names = CM_GetSurfaceNames(&name_count);
	share_names = (shared_names && name_count == nti);

	/* The collision loader owns the parsed BSP tree (mnode_t/mleaf_t) for
	   this map; overlay renderer fields instead of allocating a second copy. */
	share_tree = Mod_SharedBspTreeMatches(mod->name, nn, nl);

	/* vertexes/ringverts are high-end temporaries: they are released
	   right after MCBSP_LoadFaces(), so they are not part of the
	   resident hunk estimate below. */
	hunkSize += HUNK_ALIGN_SIZE(mcbr_sec_len[MCB_SEC_LIGHTDATA]);
	if (!share_planes)
	{
		hunkSize += HUNK_ALIGN_SIZE(np * sizeof(cplane_t));
	}
	/* NOTE: no HUNK for SEC_RPLANE when shared - MCBSP_LoadPlanes borrows
	   the collision copy via CM_GetPlanes() instead of allocating (same
	   pattern as SEC_RVIS above). */
	hunkSize += MCBSP_CalcFacesSize(nti, share_names);
	hunkSize += HUNK_ALIGN_SIZE(nm * sizeof(msurface_t *));
	/* NOTE: no HUNK for SEC_RVIS - MCBSP_LoadVisibility shares the
	   collision copy via CM_GetVisibility() instead of allocating. */
	if (!share_tree)
	{
		hunkSize += HUNK_ALIGN_SIZE(nl * sizeof(mleaf_t));
		hunkSize += HUNK_ALIGN_SIZE(nn * sizeof(mnode_t));
	}
	hunkSize += HUNK_ALIGN_SIZE(ns * sizeof(model_t));

	mod->extradata = Hunk_Begin(hunkSize);
	mod->type = mod_brush;

	/* Reset any stale high reservation (failed previous load / vid_restart)
	   before taking our own marker. */
	Hunk_HighReset();
	temp_mark = Hunk_HighMark();

	/* reset the ear-clip hunk guard (fresh map load) */
	LM_EarClipReset();

	/* load into heap - order matters: later stages take pointers into
	   arrays allocated by earlier ones */
	MCBSP_MEASURED(MCB_SEC_RVERTEX, "mcbsp:vertex", MCBSP_LoadVertexes(mod));
	MCBSP_MEASURED(MCB_SEC_RSURFEDGE, "mcbsp:ringvert", MCBSP_LoadRingverts(mod));
	MCBSP_MEASURED(MCB_SEC_LIGHTDATA, "mcbsp:lightdata", MCBSP_LoadLightdata(mod));
	MCBSP_MEASURED(MCB_SEC_RPLANE, "mcbsp:plane", MCBSP_LoadPlanes(mod));
	MCBSP_MEASURED(MCB_SEC_RTEXINFO, "mcbsp:texinfo", MCBSP_LoadTexinfo(mod));
	MCBSP_MEASURED(MCB_SEC_RFACE, "mcbsp:face", MCBSP_LoadFaces(mod));
	/* polygon construction was the last consumer of vertexes/ringverts:
	   release the high-end temporaries before the models are precached */
	Hunk_HighRelease(temp_mark);
	mod->vertexes = NULL;
	mod->numvertexes = 0;
	mod->ringverts = NULL;
	mod->numringverts = 0;
	MCBSP_MEASURED(MCB_SEC_RMARKSURF, "mcbsp:marksurf", MCBSP_LoadMarksurfaces(mod));
	MCBSP_MEASURED(MCB_SEC_RVIS, "mcbsp:vis", MCBSP_LoadVisibility(mod));
	MCBSP_MEASURED(MCB_SEC_RLEAF, "mcbsp:leaf", MCBSP_LoadLeafs(mod, share_tree));
	MCBSP_MEASURED(MCB_SEC_RNODE, "mcbsp:node", MCBSP_LoadNodes(mod, share_tree));
	MCBSP_MEASURED(MCB_SEC_RSUBMODEL, "mcbsp:submodel", MCBSP_LoadSubmodels(mod));

	FS_FCloseFile(f);

	/* Load-time scratch stays cached (Mem_GetMCBScratch, see the alloc
	 * note): collision already allocated it this load cycle, and a
	 * free+realloc here is what failed on DC after the precache. */
	mcbr_scratch = NULL;
	mcbr_scratch_len = 0;

	mod->numframes = 2; /* regular and alternate animation */

	Com_DPrintf("%s: loaded via MCB1 container (%d sections, hunk ~%d KB)\n",
			mod->name, count_sections(), hunkSize / 1024);

	/* Same late-registration rule as the classic path: the loading plaque
	   may render while we load, so r_worldmodel must not point at a
	   partially filled world. */
	r_worldmodel = mod;

	return true;
}
