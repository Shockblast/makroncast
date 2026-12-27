/*
 * Makroncast - model_validate.c
 *
 * Load-time validation of alias model files (MD2 and MCMD2 containers).
 * Pure integer/byte logic; no engine dependencies.
 */

#include "model_validate.h"

#include <string.h>

static uint32_t
mv_rd32(const byte *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
		((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int32_t
mv_rdi32(const byte *p)
{
	uint32_t u = mv_rd32(p);
	int32_t v;

	memcpy(&v, &u, sizeof(v));
	return v;
}

static int
mv_span_fits(uint64_t off, uint64_t count, uint64_t elem, uint64_t limit,
	uint64_t min_off)
{
	uint64_t sz;

	if (off < min_off || off > limit)
		return 0;
	sz = count * elem;
	return sz <= limit - off;
}

int
Alias_GlcmdsValidBytes(const byte *cmds, int num_glcmds, int num_xyz)
{
	int p;
	int terminated;

	if (!cmds || num_glcmds <= 0 || num_xyz <= 0)
		return 0;

	p = 0;
	terminated = 0;
	while (p < num_glcmds)
	{
		int32_t count = mv_rdi32(cmds + (size_t)p * 4);
		int64_t n;
		int64_t k;

		p++;
		if (count == 0)
		{
			terminated = 1;
			break;
		}

		n = (count < 0) ? -(int64_t)count : (int64_t)count;
		if (n < 1 || n > 4096)
			return 0;
		if (n > ((int64_t)num_glcmds - p) / 3)
			return 0;

		for (k = 0; k < n; k++)
		{
			int32_t idx = mv_rdi32(cmds +
				(size_t)(p + (int)(3 * k) + 2) * 4);

			if (idx < 0 || idx >= num_xyz)
				return 0;
		}
		p += (int)(3 * n);
	}

	return terminated;
}

int
Alias_MD2ValidateFile(const byte *buffer, int filelen)
{
	int32_t ident, version, framesize;
	int32_t num_skins, num_xyz, num_st, num_tris, num_glcmds, num_frames;
	int32_t ofs_skins, ofs_st, ofs_tris, ofs_frames, ofs_glcmds, ofs_end;
	uint64_t limit;
	int skins_used;
	int need_frame;

	if (!buffer || filelen < (int)sizeof(dmdl_t))
		return 0;

	ident = mv_rdi32(buffer + 0);
	version = mv_rdi32(buffer + 4);
	if (ident != IDALIASHEADER || version != ALIAS_VERSION)
		return 0;

	framesize = mv_rdi32(buffer + 16);
	num_skins = mv_rdi32(buffer + 20);
	num_xyz = mv_rdi32(buffer + 24);
	num_st = mv_rdi32(buffer + 28);
	num_tris = mv_rdi32(buffer + 32);
	num_glcmds = mv_rdi32(buffer + 36);
	num_frames = mv_rdi32(buffer + 40);
	ofs_skins = mv_rdi32(buffer + 44);
	ofs_st = mv_rdi32(buffer + 48);
	ofs_tris = mv_rdi32(buffer + 52);
	ofs_frames = mv_rdi32(buffer + 56);
	ofs_glcmds = mv_rdi32(buffer + 60);
	ofs_end = mv_rdi32(buffer + 64);

	if (ofs_end < (int)sizeof(dmdl_t) || ofs_end > filelen)
		return 0;
	if (num_xyz <= 0 || num_xyz > MAX_VERTS)
		return 0;
	if (num_st <= 0 || num_tris <= 0 || num_frames <= 0)
		return 0;
	if (num_glcmds <= 0 || num_glcmds > (1 << 20))
		return 0;
	if (num_skins < 0)
		return 0;

	need_frame = 40 + num_xyz * 4;
	if (framesize < need_frame)
		return 0;

	limit = (uint64_t)ofs_end;
	skins_used = (num_skins > MAX_MD2SKINS) ? MAX_MD2SKINS : num_skins;

	if (!mv_span_fits((uint64_t)ofs_skins, (uint64_t)skins_used,
			MAX_SKINNAME, limit, sizeof(dmdl_t)))
		return 0;
	if (!mv_span_fits((uint64_t)ofs_st, (uint64_t)num_st,
			sizeof(dstvert_t), limit, sizeof(dmdl_t)))
		return 0;
	if (!mv_span_fits((uint64_t)ofs_tris, (uint64_t)num_tris,
			sizeof(dtriangle_t), limit, sizeof(dmdl_t)))
		return 0;
	if (!mv_span_fits((uint64_t)ofs_frames, (uint64_t)num_frames,
			(uint64_t)framesize, limit, sizeof(dmdl_t)))
		return 0;
	if (!mv_span_fits((uint64_t)ofs_glcmds, (uint64_t)num_glcmds,
			4, limit, sizeof(dmdl_t)))
		return 0;

	return Alias_GlcmdsValidBytes(buffer + ofs_glcmds, num_glcmds,
		num_xyz);
}

#ifdef WITH_MCMD2
int
Alias_MCMDContainerValid(const byte *buffer, long size)
{
	uint32_t magic, version, flags;
	uint32_t num_xyz, num_st, num_tris, num_glcmds;
	uint32_t num_frames, num_groups, num_skins;
	uint32_t ofs_skins, ofs_groups, ofs_framedir;
	uint32_t ofs_st, ofs_tris, ofs_glcmds;
	uint64_t limit, header_size;
	uint64_t grpsz, bitbytes;
	uint32_t i;
	int qgrid;

	if (!buffer || size < (long)MCMD_HEADER_SIZE)
		return 0;
	limit = (uint64_t)size;

	magic = mv_rd32(buffer + 0);
	version = mv_rd32(buffer + 4);
	if (magic != MCMD_MAGIC ||
		(version != MCMD_VERSION_1 && version != MCMD_VERSION_2 &&
		 version != MCMD_VERSION_3))
		return 0;

	flags = 0;
	header_size = MCMD_HEADER_SIZE;
	qgrid = 0;
	if (version == MCMD_VERSION_3)
	{
		if (size < (long)MCMD_V3_HEADER_SIZE)
			return 0;
		flags = mv_rd32(buffer + MCMD_V3_FLAGS_OFFSET);
		if (flags & ~MCMD_V3_FLAG_QGRID)
			return 0;
		header_size = MCMD_V3_HEADER_SIZE;
		qgrid = (flags & MCMD_V3_FLAG_QGRID) ? 1 : 0;
	}
	else if (version == MCMD_VERSION_2)
	{
		qgrid = 1;
	}

	num_xyz = mv_rd32(buffer + 8);
	num_st = mv_rd32(buffer + 12);
	num_tris = mv_rd32(buffer + 16);
	num_glcmds = mv_rd32(buffer + 20);
	num_frames = mv_rd32(buffer + 24);
	num_groups = mv_rd32(buffer + 28);
	num_skins = mv_rd32(buffer + 32);
	ofs_skins = mv_rd32(buffer + 44);
	ofs_groups = mv_rd32(buffer + 48);
	ofs_framedir = mv_rd32(buffer + 52);
	ofs_st = mv_rd32(buffer + 56);
	ofs_tris = mv_rd32(buffer + 60);
	ofs_glcmds = mv_rd32(buffer + 64);

	if (num_xyz == 0 || num_xyz > MCMD_MAX_VERTS)
		return 0;
	if (num_frames == 0 || num_frames > MCMD_MAX_FRAMES)
		return 0;
	if (num_groups == 0 || num_groups > num_frames)
		return 0;
	if (num_st == 0 || num_tris == 0 || num_glcmds == 0 ||
		num_glcmds > (1 << 20))
		return 0;

	grpsz = qgrid ? MCMD_GROUP_SIZE_V2 : MCMD_GROUP_SIZE_V1;

	if (!mv_span_fits((uint64_t)ofs_skins, (uint64_t)num_skins,
			MCMD_MAXSKINNAME, limit, header_size))
		return 0;
	if (!mv_span_fits((uint64_t)ofs_groups, (uint64_t)num_groups,
			grpsz, limit, header_size))
		return 0;
	if (!mv_span_fits((uint64_t)ofs_framedir, (uint64_t)num_frames,
			4, limit, header_size))
		return 0;
	if (!mv_span_fits((uint64_t)ofs_st, (uint64_t)num_st,
			sizeof(dstvert_t), limit, header_size))
		return 0;
	if (!mv_span_fits((uint64_t)ofs_tris, (uint64_t)num_tris,
			sizeof(dtriangle_t), limit, header_size))
		return 0;
	if (!mv_span_fits((uint64_t)ofs_glcmds, (uint64_t)num_glcmds,
			4, limit, header_size))
		return 0;

	if (!Alias_GlcmdsValidBytes(buffer + ofs_glcmds, (int)num_glcmds,
			(int)num_xyz))
		return 0;

	for (i = 0; i < num_groups; i++)
	{
		const byte *gr = buffer + ofs_groups + (size_t)i * grpsz;
		uint32_t first = mv_rd32(gr + 16);
		uint32_t count = mv_rd32(gr + 20);

		if (count == 0 || (uint64_t)first + count > num_frames)
			return 0;
	}

	for (i = 0; i < num_frames; i++)
	{
		uint32_t roff = mv_rd32(buffer + ofs_framedir + (size_t)i * 4);
		uint64_t next, avail, base, need;
		uint32_t nbits;
		uint32_t kind;

		if ((uint64_t)roff < header_size || (uint64_t)roff >= limit)
			return 0;
		if (version == MCMD_VERSION_3 && (roff & 1u))
			return 0;
		if (i + 1 < num_frames)
			next = mv_rd32(buffer + ofs_framedir + (size_t)(i + 1) * 4);
		else
			next = limit;
		if (next <= (uint64_t)roff)
			return 0;
		avail = next - roff;

		kind = buffer[roff];
		if (kind > 1)
			return 0;
		if (version == MCMD_VERSION_3)
			base = qgrid ? 2 : 26;
		else
			base = qgrid ? 1 : 25;
		if (avail < base)
			return 0;

		if (kind == 0)
		{
			need = base + (uint64_t)num_xyz * 4;
			if (avail < need)
				return 0;
		}
		else
		{
			if (avail < base + 4)
				return 0;
			nbits = mv_rd32(buffer + roff + base);
			if (version == MCMD_VERSION_3)
			{
				bitbytes = ((uint64_t)nbits + 7) / 8;
				bitbytes = (bitbytes + 1) & ~(uint64_t)1;
				need = base + 4 + bitbytes;
				if (avail < need)
					return 0;
			}
			else if ((uint64_t)nbits > (avail - base - 4) * 8)
				return 0;
		}
	}

	return 1;
}
#endif /* WITH_MCMD2 */
