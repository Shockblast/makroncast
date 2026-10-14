/*
 * Makroncast - pvr_draw.c
 *
 * 2D drawing (HUD/menu/console) for the native PVR renderer (Fase 2).
 *
 * Screen-space quads emitted directly as pvr_vertex_t pixels (x/y are screen
 * coordinates, z = 1.0 puts the 2D in front) into the punch-through list.
 * Mirrors gl_draw.c's R_Draw* functions. Pics are VQ/paletted textures already
 * loaded by the shared loader (image->pvr_vram).
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

image_t *draw_chars;   /* console font (pics/conchars) */

#define PVR_2D_Z 1.0f

/* Emit one textured 2D quad (2 triangles) into the PT list. */
static void PVR_Draw2DQuad(int x, int y, int w, int h, image_t *img,
			   float sl, float tl, float sh, float th)
{
	pvr_vertex_t *vp;
	float xs[4], ys[4], us[4], vs[4];
	int tri, k;

	if (w <= 0 || h <= 0 || !img || !img->pvr_vram)
		return;

	PVR_ListBegin(PVR_LIST_PT_POLY);
	PVR_SetBlend(0x0302, 0x0303);      /* GL_SRC_ALPHA, INV */
	PVR_SetTexEnv(0x1E01);             /* GL_REPLACE */
	PVR_BindTexture(img);
	PVR_FlushState();

	xs[0] = x;     ys[0] = y;
	xs[1] = x + w; ys[1] = y;
	xs[2] = x + w; ys[2] = y + h;
	xs[3] = x;     ys[3] = y + h;

	us[0] = sl; vs[0] = tl;
	us[1] = sh; vs[1] = tl;
	us[2] = sh; vs[2] = th;
	us[3] = sl; vs[3] = th;

	for (tri = 0; tri < 2; tri++) {
		for (k = 0; k < 3; k++) {
			int vi = (tri == 0) ? ((k == 0) ? 0 : (k == 1) ? 1 : 2)
					     : ((k == 0) ? 0 : (k == 1) ? 2 : 3);
			vp = pvr_dr_target(NULL);
			vp->flags = (k == 2) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
			vp->x = xs[vi];
			vp->y = ys[vi];
			vp->z = PVR_2D_Z;
			vp->u = us[vi];
			vp->v = vs[vi];
			vp->argb = 0xffffffff;
			vp->oargb = 0;
			pvr_dr_commit(vp);
		}
	}
}

/* Solid-color 2D fill (untextured, PT list). c = 8-bit palette index. */
static void PVR_Draw2DFill(int x, int y, int w, int h, int c)
{
	pvr_vertex_t *vp;
	uint32_t col;
	int tri, k;
	float xs[4], ys[4];

	if (w <= 0 || h <= 0)
		return;

	col = pal_base[c & 0xff] | 0xff000000u;

	PVR_ListBegin(PVR_LIST_PT_POLY);
	PVR_SetBlend(0x0302, 0x0303);
	PVR_BindTexture(NULL);            /* untextured: pvr_poly_cxt_col */
	PVR_FlushState();

	xs[0] = x;     ys[0] = y;
	xs[1] = x + w; ys[1] = y;
	xs[2] = x + w; ys[2] = y + h;
	xs[3] = x;     ys[3] = y + h;

	for (tri = 0; tri < 2; tri++) {
		for (k = 0; k < 3; k++) {
			int vi = (tri == 0) ? ((k == 0) ? 0 : (k == 1) ? 1 : 2)
					     : ((k == 0) ? 0 : (k == 1) ? 2 : 3);
			vp = pvr_dr_target(NULL);
			vp->flags = (k == 2) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
			vp->x = xs[vi];
			vp->y = ys[vi];
			vp->z = PVR_2D_Z;
			vp->u = 0;
			vp->v = 0;
			vp->argb = col;
			vp->oargb = 0;
			pvr_dr_commit(vp);
		}
	}
}

/*--------------------------------------------------------------------------
 * Public R_* interface (replaces the F0 stubs in pvr_main.c)
 *------------------------------------------------------------------------*/

static void PVR_DirForPath(const char *in, char *out, size_t outsize)
{
	const char *sep;

	if (!in || !in[0])
	{
		out[0] = '\0';
		return;
	}

	sep = strrchr(in, '/');
	if (sep)
	{
		size_t len = (size_t)(sep - in + 1);
		if (len >= outsize)
			len = outsize - 1;
		CPU_Memcpy32(out, in, len);
		out[len] = '\0';
	}
	else
	{
		out[0] = '\0';
	}
}

/*
 * R_InitAtlas -- load the UI atlas (pics/ui_atlas.def) for the PVR renderer.
 *
 * Mirrors gl_atlas.c's parser but the atlas sub-images share the atlas
 * texture's pvr_vram/pvr_fmt (instead of a GL texnum), so the whole UI set
 * (conchars, numbers, cursors, HUD icons) costs ONE VRAM allocation and the
 * loader never needs the per-pic .pvr files for atlas entries.
 */
void R_InitAtlas(const char *def_path)
{
	char *data;
	int file_size;
	char *data_p;
	char atlas_pvr[MAX_QPATH];
	char dir[MAX_QPATH];
	int atlas_w, atlas_h;
	image_t *atlas_img = NULL;

	if (r_atlas.initialized)
		return;
	if (!def_path || !def_path[0])
		return;

	data = NULL;
	file_size = FS_LoadFile(def_path, (void **)&data);
	if (!data || file_size <= 0)
		return;

	PVR_DirForPath(def_path, dir, sizeof(dir));
	atlas_pvr[0] = '\0';
	atlas_w = atlas_h = 0;
	data_p = data;

	while (data_p < data + file_size)
	{
		char line[1024];
		char *nl;
		size_t len;

		nl = memchr(data_p, '\n', (size_t)(data + file_size - data_p));
		if (nl)
			len = (size_t)(nl - data_p);
		else
			len = (size_t)(data + file_size - data_p);
		if (len > sizeof(line) - 1)
			len = sizeof(line) - 1;

		CPU_Memcpy32(line, data_p, len);
		line[len] = '\0';
		if (len > 0 && line[len - 1] == '\r')
			line[len - 1] = '\0';

		if (nl)
			data_p = nl + 1;
		else
			data_p = data + file_size;

		if (line[0] == '#' || line[0] == '\0')
			continue;

		{
			char first_word[64];
			int n_first = sscanf(line, "%63s", first_word);

			if (n_first == 1 && strcmp(first_word, "atlas") == 0)
			{
				char load_path[MAX_QPATH];
				int n = sscanf(line, "%*s %s %d %d",
					       atlas_pvr, &atlas_w, &atlas_h);
				if (n != 3)
					continue;

				Com_sprintf(load_path, sizeof(load_path), "%s%s.pvr",
					    dir, atlas_pvr);
				atlas_img = LoadPVR(load_path, "ui_atlas", it_pic);
				if (!atlas_img || !atlas_img->pvr_vram)
				{
					atlas_img = NULL;
					continue;
				}
				continue;
			}
		}

		/* Regular sprite entry */
		{
			char name[ATLAS_NAME_MAX];
			int x, y, w, h;
			image_t *image;
			int n;

			n = sscanf(line, "%s %d %d %d %d", name, &x, &y, &w, &h);
			if (n != 5 || !atlas_img)
				continue;

			if (r_atlas.num_entries >= MAX_ATLAS_ENTRIES)
				break;

			image = R_FindFreeImage();
			if (!image)
				continue;

			Q_strlcpy(image->name, name, sizeof(image->name));
			image->type = it_pic;
			image->registration_sequence = registration_sequence;
			image->width = w - 4;      /* visible size (for GetPicSize) */
			image->height = h - 4;
			image->asset_width = image->width;
			image->asset_height = image->height;
			/* upload dims = the ATLAS POT size (pvr_poly_compile asserts on
			 * non-POT widths); the sub-rect is encoded in sl/tl/sh/th. */
			image->upload_width = atlas_img->upload_width;
			image->upload_height = atlas_img->upload_height;

			/* share the atlas texture (2px border trimmed per side) */
			image->pvr_vram = atlas_img->pvr_vram;
			image->pvr_fmt  = atlas_img->pvr_fmt;
			image->fmt      = FMT_VQ;   /* the atlas is VQ-cooked */

			image->sl = (float)(x + 2) / (float)atlas_w;
			image->tl = (float)(y + 2) / (float)atlas_h;
			image->sh = (float)(x + w - 2) / (float)atlas_w;
			image->th = (float)(y + h - 2) / (float)atlas_h;

			Q_strlcpy(r_atlas.entries[r_atlas.num_entries].name, name,
				  sizeof(r_atlas.entries[0].name));
			r_atlas.entries[r_atlas.num_entries].image = image;
			r_atlas.num_entries++;
		}
	}

	FS_FreeFile(data);

	if (r_atlas.num_entries > 0 && atlas_img)
	{
		r_atlas.initialized = true;
		Com_DPrintf("R_InitAtlas: Loaded %d sprites from '%s'\n",
			   r_atlas.num_entries, def_path);
	}
}

void Draw_InitLocal(void)
{
	draw_chars = R_FindPic("conchars", (findimage_t)R_FindImage);
	if (!draw_chars)
		Com_Error(ERR_FATAL, "%s: Couldn't load pics/conchars.pcx",
			  __func__);

	/* UI atlas: packs the HUD/menu pics into one VRAM texture */
	R_InitAtlas("pics/ui_atlas.def");
}

image_t *R_DrawFindPic(const char *name)
{
	return R_FindPic(name, (findimage_t)R_FindImage);
}

void R_DrawGetPicSize(int *w, int *h, const char *pic)
{
	const image_t *gl = R_FindPic(pic, (findimage_t)R_FindImage);

	if (!gl) {
		*w = *h = -1;
		return;
	}
	*w = gl->width;
	*h = gl->height;
}

void R_DrawStretchPic(int x, int y, int w, int h, const char *pic)
{
	image_t *gl = R_FindPic(pic, (findimage_t)R_FindImage);

	if (!gl)
		return;

	PVR_Draw2DQuad(x, y, w, h, gl, gl->sl, gl->tl, gl->sh, gl->th);
}

void R_DrawPicScaled(int x, int y, const char *pic, float factor)
{
	image_t *gl = R_FindPic(pic, (findimage_t)R_FindImage);

	if (!gl)
		return;

	PVR_Draw2DQuad(x, y, (int)(gl->width * factor),
		       (int)(gl->height * factor),
		       gl, gl->sl, gl->tl, gl->sh, gl->th);
}

void R_DrawPicScaledCol(int x, int y, const char *pic, float factor,
			const float color[3])
{
	(void)color;
	R_DrawPicScaled(x, y, pic, factor);
}

void R_DrawCharScaled(int x, int y, int num, float scale)
{
	int row, col;
	float frow, fcol, size, scaledSize;

	num &= 255;

	if ((num & 127) == 32)
		return;                        /* space */

	if (y <= -8)
		return;

	if (!draw_chars || !draw_chars->pvr_vram)
		return;

	row = num >> 4;
	col = num & 15;

	frow = row * 0.0625f;
	fcol = col * 0.0625f;
	size = 0.0625f;
	scaledSize = 8 * scale;

	PVR_Draw2DQuad(x, y, (int)scaledSize, (int)scaledSize, draw_chars,
		       draw_chars->sl + fcol * (draw_chars->sh - draw_chars->sl),
		       draw_chars->tl + frow * (draw_chars->th - draw_chars->tl),
		       draw_chars->sl + (fcol + size) * (draw_chars->sh - draw_chars->sl),
		       draw_chars->tl + (frow + size) * (draw_chars->th - draw_chars->tl));
}

void R_DrawTileClear(int x, int y, int w, int h, const char *pic)
{
	image_t *gl = R_FindPic(pic, (findimage_t)R_FindImage);
	int x2;

	if (!gl)
		return;

	/* Tile per-image so atlas sub-regions (sl/tl/sh/th) map correctly.
	 * Mirrors the upstream gl1 R_Draw_TileClear scrap fix. */
	for (x2 = 0; x2 < w; x2 += gl->width)
	{
		int next_x, y2, tile_w;
		float tile_sh;

		next_x = x + x2 + gl->width;
		if (next_x > x + w)
		{
			next_x = x + w;
		}

		tile_w = next_x - (x + x2);

		tile_sh = gl->sl +
			(gl->sh - gl->sl) * ((float)tile_w / gl->width);

		for (y2 = 0; y2 < h; y2 += gl->height)
		{
			int next_y, tile_h;
			float tile_th;

			next_y = y + y2 + gl->height;
			if (next_y > y + h)
			{
				next_y = y + h;
			}

			tile_h = next_y - (y + y2);
			tile_th = gl->tl +
				(gl->th - gl->tl) * ((float)tile_h / gl->height);

			PVR_Draw2DQuad(x + x2, y + y2, tile_w, tile_h, gl,
				gl->sl, gl->tl, tile_sh, tile_th);
		}
	}
}

void R_DrawFill(int x, int y, int w, int h, int c)
{
	PVR_Draw2DFill(x, y, w, h, c);
}

void R_DrawFadeScreen(void)
{
	PVR_Draw2DFill(0, 0, viddef.width, viddef.height, 0);
}

void R_DrawDitherScreen(void)
{
	/* coarse: darken the whole screen */
	PVR_Draw2DFill(0, 0, viddef.width, viddef.height, 0);
}

/*--------------------------------------------------------------------------
 * Raw cinematic frames (R_DrawStretchRaw) -- 2D textured quads.
 *
 * The PVR needs POT textures (min 8x8), so each frame is padded to the next
 * power of two, packed to RGB565 in a reusable RAM scratch, uploaded to a
 * reusable VRAM scratch with pvr_txr_load, and drawn as a screen-space quad
 * in the PT list with UVs covering only the real cols x rows region (the
 * padding is never sampled). The RAM/VRAM scratch is freed when the
 * cinematic ends (R_DrawFreeCinematicBuffer).
 *------------------------------------------------------------------------*/
static byte *vid_buffer_raw;        /* RAM scratch: sw*sh*2 bytes RGB565 */
static size_t vid_buffer_raw_size;
static pvr_ptr_t vid_raw_vram;      /* VRAM scratch texture */
static int vid_raw_vram_w, vid_raw_vram_h;

static int PVR_NextPOT(int v)
{
	int s = 8;
	while (s < v)
		s <<= 1;
	return s;
}

static uint16_t PVR_RGB565FromRGBA(uint32_t rgba)
{
	uint16_t r = (rgba >> 16) & 0xff;
	uint16_t g = (rgba >> 8) & 0xff;
	uint16_t b = rgba & 0xff;
	return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static byte *PVR_EnsureRawScratch(size_t bytes)
{
	if (vid_buffer_raw_size >= bytes)
		return vid_buffer_raw;
	if (vid_buffer_raw)
		Z_Free(vid_buffer_raw);
	vid_buffer_raw = (byte *)Z_Malloc(bytes);
	vid_buffer_raw_size = vid_buffer_raw ? bytes : 0;
	return vid_buffer_raw;
}

static pvr_ptr_t PVR_EnsureRawVram(int sw, int sh)
{
	size_t need = (size_t)sw * sh * 2;

	if (vid_raw_vram && vid_raw_vram_w == sw && vid_raw_vram_h == sh)
		return vid_raw_vram;
	if (vid_raw_vram) {
		PVR_VramFree(vid_raw_vram);
		vid_raw_vram = 0;
		vid_raw_vram_w = vid_raw_vram_h = 0;
	}
	vid_raw_vram = (pvr_ptr_t)PVR_VramAllocStalePurge((unsigned)need);
	if (vid_raw_vram) {
		vid_raw_vram_w = sw;
		vid_raw_vram_h = sh;
	}
	return vid_raw_vram;
}

/* One screen-space quad in the PT list carrying a raw RGB565 POT texture. */
static void PVR_DrawRawFrame(int x, int y, int w, int h, int cols, int rows,
			     int sw, int sh, pvr_ptr_t vram)
{
	pvr_poly_cxt_t cxt;
	pvr_poly_hdr_t hdr;
	pvr_vertex_t vp[4];
	float su, sv;
	int i;

	PVR_ListBegin(PVR_LIST_PT_POLY);

	pvr_poly_cxt_txr(&cxt, PVR_LIST_PT_POLY,
			 PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
			 sw, sh, vram, PVR_FILTER_BILINEAR);
	cxt.txr.env = PVR_TXRENV_REPLACE;      /* raw colors, no modulate */
	cxt.txr.alpha = 0;
	cxt.blend.src = PVR_BLEND_ONE;         /* opaque video */
	cxt.blend.dst = PVR_BLEND_ZERO;
	cxt.depth.comparison = PVR_DEPTHCMP_GEQUAL;
	cxt.depth.write = PVR_DEPTHWRITE_ENABLE;
	cxt.gen.culling = PVR_CULLING_NONE;
	cxt.gen.fog_type = PVR_FOG_DISABLE;
	pvr_poly_compile(&hdr, &cxt);
	pvr_prim(&hdr, sizeof(hdr));

	su = (float)cols / (float)sw;
	sv = (float)rows / (float)sh;

	vp[0].flags = PVR_CMD_VERTEX;
	vp[0].x = x;     vp[0].y = y;     vp[0].z = PVR_2D_Z;
	vp[0].u = 0.0f;  vp[0].v = 0.0f;
	vp[0].argb = 0xffffffff; vp[0].oargb = 0;

	vp[1].flags = PVR_CMD_VERTEX;
	vp[1].x = x + w; vp[1].y = y;     vp[1].z = PVR_2D_Z;
	vp[1].u = su;     vp[1].v = 0.0f;
	vp[1].argb = 0xffffffff; vp[1].oargb = 0;

	vp[2].flags = PVR_CMD_VERTEX;
	vp[2].x = x;     vp[2].y = y + h; vp[2].z = PVR_2D_Z;
	vp[2].u = 0.0f;  vp[2].v = sv;
	vp[2].argb = 0xffffffff; vp[2].oargb = 0;

	vp[3].flags = PVR_CMD_VERTEX_EOL;
	vp[3].x = x + w; vp[3].y = y + h; vp[3].z = PVR_2D_Z;
	vp[3].u = su;     vp[3].v = sv;
	vp[3].argb = 0xffffffff; vp[3].oargb = 0;

	for (i = 0; i < 4; i++)
		pvr_prim(&vp[i], sizeof(pvr_vertex_t));
}

void R_DrawStretchRaw(int x, int y, int w, int h, int cols, int rows,
		      const byte *data, int bits)
{
	int sw, sh, i;
	uint16_t *dst;

	if (!data || cols <= 0 || rows <= 0)
		return;

	sw = PVR_NextPOT(cols);
	sh = PVR_NextPOT(rows);

	dst = (uint16_t *)PVR_EnsureRawScratch((size_t)sw * sh * 2);
	if (!dst)
		return;

	/* Zero the padding so bilinear filtering never bleeds stale texels in
	 * at the UV seams (cols..sw / rows..sh). */
	Mem_Zero(dst, (size_t)sw * sh * 2);

	if (bits == 8) {
		for (i = 0; i < rows; i++) {
			const byte *src = data + i * cols;
			uint16_t *d = dst + (size_t)i * sw;
			int j;
			for (j = 0; j < cols; j++)
				d[j] = PVR_RGB565FromRGBA(pal_current_rgba[src[j]]);
		}
	} else if (bits == 16) {
		for (i = 0; i < rows; i++)
			Mem_Copy(dst + (size_t)i * sw, data + i * cols * 2, cols * 2);
	} else { /* 32-bit RGBA */
		for (i = 0; i < rows; i++) {
			const byte *src = data + i * cols * 4;
			uint16_t *d = dst + (size_t)i * sw;
			int j;
			for (j = 0; j < cols; j++, src += 4)
				d[j] = PVR_RGB565FromRGBA((uint32_t)src[0] << 16 |
							   (uint32_t)src[1] << 8 |
							   src[2]);
		}
	}

	if (!PVR_EnsureRawVram(sw, sh))
		return;

	pvr_txr_load(dst, vid_raw_vram, (size_t)sw * sh * 2);

	PVR_DrawRawFrame(x, y, w, h, cols, rows, sw, sh, vid_raw_vram);

	/* PVR_DrawRawFrame submits its own compiled header directly: the
	 * header cache no longer reflects TA state, invalidate it so the
	 * next 2D quad flushes a fresh header. */
	PVR_ResetState();
}

void R_DrawFreeCinematicBuffer(void)
{
	if (vid_raw_vram) {
		PVR_VramFree(vid_raw_vram);
		vid_raw_vram = 0;
		vid_raw_vram_w = vid_raw_vram_h = 0;
	}
	if (vid_buffer_raw) {
		Z_Free(vid_buffer_raw);
		vid_buffer_raw = NULL;
		vid_buffer_raw_size = 0;
	}
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */