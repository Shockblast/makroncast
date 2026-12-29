/*
 * Makroncast - pvr_draw.c
 *
 * 2D drawing (HUD/menu/console) for the native PVR renderer.
 *
 * Screen-space quads submitted into the punch-through list (z = 1.0).
 * Untextured/pic quads use pvr_vertex_t pixels (two explicit triangles);
 * glyphs use 64-byte TA sprites (one packet per glyph, no perspective
 * correction). Mirrors gl_draw.c's R_Draw* functions. Pics are VQ/paletted
 * textures already loaded by the shared loader (image->pvr_vram).
 */

#include "pvr_local.h"
#include "../../../common/header/memory.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

image_t *draw_chars;   /* console font (pics/conchars) */

/* 2D submit volume (diagnostic): quads + TA 32-byte blocks submitted
 * through the 2D emitters below. Polygon quads add 6 blocks (6 vertices),
 * glyph sprites add 2 (64-byte packet). Read + reset once per frame by the
 * metrics publisher; the `pvr_stats` command reads them without resetting. */
static int pvr2d_quads;
static int pvr2d_verts;

int PVR_2DStatQuads(void) { return pvr2d_quads; }
int PVR_2DStatVerts(void) { return pvr2d_verts; }
void PVR_2DStatReset(void) { pvr2d_quads = 0; pvr2d_verts = 0; }

/* GL parity for r_2D_unfiltered: point-sample it_pic 2D quads unless the
 * pic is on r_lerp_list (same rule as R_LoadPic on GL). The TA has no
 * per-texture filter, so this is decided per draw; zero overhead and no
 * behavior change while the cvar is 0. */
static qboolean PVR_Unfiltered2D(const image_t *img)
{
	const char *lerplist;

	if (!r_2D_unfiltered || !r_2D_unfiltered->value)
		return false;
	if (!img || img->type != it_pic)
		return false;
	lerplist = (r_lerp_list && r_lerp_list->string) ? r_lerp_list->string : NULL;
	if (!lerplist)
		return true;
	return strstr(lerplist, img->name) == NULL;
}

/* Per-glyph packed UVs (A=bottom-left u0/v1, B=top-left u0/v0,
 * C=top-right u1/v0) for conchars. The 256 cells depend only on
 * draw_chars->sl/tl/sh/th; rebuild when those change (atlas/restart).
 * Lazy managed-heap buffer: falls back to per-glyph math on OOM. */
typedef struct {
	qboolean valid;
	float sl, tl, sh, th;
	uint32_t auv[256];
	uint32_t buv[256];
	uint32_t cuv[256];
} pvr_glyph_lut_t;

static mem_buffer_t s_glyph_lut_buf;
static pvr_glyph_lut_t *s_glyph_lut;
static qboolean s_glyph_lut_failed;

static pvr_glyph_lut_t *
PVR_GlyphLut(void)
{
	int num, row, col;
	float size, frow, fcol, u0, v0, u1, v1;

	if (!draw_chars || s_glyph_lut_failed)
		return NULL;
	if (!s_glyph_lut)
	{
		if (!s_glyph_lut_buf)
			s_glyph_lut_buf = Mem_BufferCreateDynamic("pvr_glyph_lut",
				sizeof(pvr_glyph_lut_t), sizeof(pvr_glyph_lut_t),
				TAG_RENDERER);
		if (!s_glyph_lut_buf)
		{
			s_glyph_lut_failed = true;
			return NULL;
		}
		s_glyph_lut = (pvr_glyph_lut_t *)Mem_BufferData(s_glyph_lut_buf);
		if (!s_glyph_lut)
		{
			s_glyph_lut_failed = true;
			return NULL;
		}
		s_glyph_lut->valid = false;
	}
	if (s_glyph_lut->valid &&
	    s_glyph_lut->sl == draw_chars->sl &&
	    s_glyph_lut->tl == draw_chars->tl &&
	    s_glyph_lut->sh == draw_chars->sh &&
	    s_glyph_lut->th == draw_chars->th)
		return s_glyph_lut;

	s_glyph_lut->sl = draw_chars->sl;
	s_glyph_lut->tl = draw_chars->tl;
	s_glyph_lut->sh = draw_chars->sh;
	s_glyph_lut->th = draw_chars->th;
	size = PVR_GLYPH_UV;
	for (num = 0; num < 256; num++)
	{
		row = num >> 4;
		col = num & 15;
		frow = row * PVR_GLYPH_UV;
		fcol = col * PVR_GLYPH_UV;
		u0 = draw_chars->sl + fcol * (draw_chars->sh - draw_chars->sl);
		v0 = draw_chars->tl + frow * (draw_chars->th - draw_chars->tl);
		u1 = draw_chars->sl + (fcol + size) * (draw_chars->sh - draw_chars->sl);
		v1 = draw_chars->tl + (frow + size) * (draw_chars->th - draw_chars->tl);
		s_glyph_lut->auv[num] = PVR_PACK_16BIT_UV(u0, v1);
		s_glyph_lut->buv[num] = PVR_PACK_16BIT_UV(u0, v0);
		s_glyph_lut->cuv[num] = PVR_PACK_16BIT_UV(u1, v0);
	}
	s_glyph_lut->valid = true;
	return s_glyph_lut;
}

/* Emit one screen-space glyph as a single 64-byte TA sprite packet in the
 * PT list. Corners follow KOS's bumpmap sprite example: A=bottom-left,
 * B=top-left, C=top-right, D=bottom-right (D's UV/attributes come from the
 * plane through A/B/C). Screen y grows downward, so v0 is the top row.
 * conchars cells are 1/16 UV steps: the 16-bit packed-UV truncation (upper
 * 16 bits of each IEEE float) is exact for every glyph cell. */
static void
PVR_EmitGlyphSpritePacked(float x0, float y0, float x1, float y1,
			  uint32_t auv, uint32_t buv, uint32_t cuv)
{
	pvr_sprite_txr_t sp;

	sp.flags = PVR_CMD_VERTEX_EOL;
	sp.ax = x0; sp.ay = y1; sp.az = PVR_2D_Z;
	sp.bx = x0; sp.by = y0; sp.bz = PVR_2D_Z;
	sp.cx = x1; sp.cy = y0; sp.cz = PVR_2D_Z;
	sp.dx = x1; sp.dy = y1;
	sp.dummy = 0;
	sp.auv = auv;
	sp.buv = buv;
	sp.cuv = cuv;
	pvr_prim(&sp, sizeof(sp));
}

static void
PVR_EmitGlyphSprite(float x0, float y0, float x1, float y1,
		    float u0, float v0, float u1, float v1)
{
	PVR_EmitGlyphSpritePacked(x0, y0, x1, y1,
		PVR_PACK_16BIT_UV(u0, v1),
		PVR_PACK_16BIT_UV(u0, v0),
		PVR_PACK_16BIT_UV(u1, v0));
}

/* Emit one textured 2D quad (2 triangles) into the PT list. */
static void PVR_Draw2DQuad(int x, int y, int w, int h, image_t *img,
			   float sl, float tl, float sh, float th)
{
	pvr_vertex_t *vp;
	float xs[4], ys[4], us[4], vs[4];
	int tri, k;
	uint32_t dr;
	qboolean unfiltered;

	if (w <= 0 || h <= 0 || !img || !img->pvr_vram)
		return;

	unfiltered = PVR_Unfiltered2D(img);
	if (unfiltered)
		PVR_SetFilter(PVR_FILTER_NEAREST);

	PVR_ListBegin(PVR_LIST_PT_POLY);
	PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE_MINUS_SRC_ALPHA);
	PVR_SetTexEnv(PVR_GL_REPLACE);             /* pic texel replaces vertex */
	PVR_SetWrap(PVR_WRAP_CLAMP);               /* 0..1 pic UVs must not wrap-sample texel 0 */
	PVR_BindTexture(img);
	/* GL parity (gl_draw.c disables depth for 2D): painter's order via
	 * submission, not GEQUAL on a shared 1.0 depth. With GEQUAL every 2D
	 * quad ties at PVR_2D_Z and the order is left to depth precision /
	 * autosort tie-breaks, which differ between Flycast and real HW
	 * (conchars text over menu). ALWAYS + write keeps the submit order. */
	PVR_SetDepthTest(PVR_DEPTH_OFF);
	PVR_FlushState();

#if ENABLE_METRICS
	pvr2d_quads++;
	pvr2d_verts += 6;
#endif

	dr = pvr_dr_addr;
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
			dr ^= 32;
			vp = (pvr_vertex_t *)(uintptr_t)dr;
			vp->flags = (k == 2) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
			vp->x = xs[vi];
			vp->y = ys[vi];
			vp->z = PVR_2D_Z;
			vp->u = us[vi];
			vp->v = vs[vi];
			vp->argb = PVR_WHITE_ARGB;
			vp->oargb = 0;
			pvr_dr_commit(vp);
		}
	}
	pvr_dr_addr = dr;

	PVR_SetDepthTest(PVR_DEPTH_ON);               /* restore GEQUAL */
	if (unfiltered)
		PVR_ApplyTextureMode();            /* restore user pref */
}

/* Solid-color 2D fill (untextured, PT list). c = 8-bit palette index. */
static void PVR_Draw2DFill(int x, int y, int w, int h, int c)
{
	pvr_vertex_t *vp;
	uint32_t col;
	uint32_t pv;
	int tri, k;
	uint32_t dr;
	float xs[4], ys[4];

	if (w <= 0 || h <= 0)
		return;

	pv = pal_base[c & PVR_PAL_IDX_MASK];
	col = PVR_PackARGB(PVR_CHANNEL_MAX,
		(pv >> PAL_SHIFT_R) & PVR_PAL_IDX_MASK,
		(pv >> PAL_SHIFT_G) & PVR_PAL_IDX_MASK,
		(pv >> PAL_SHIFT_B) & PVR_PAL_IDX_MASK);

	PVR_ListBegin(PVR_LIST_PT_POLY);
	PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE_MINUS_SRC_ALPHA);
	PVR_BindTexture(NULL);            /* untextured: pvr_poly_cxt_col */
	/* Same GL-parity depth-off as the textured quad above. */
	PVR_SetDepthTest(PVR_DEPTH_OFF);
	PVR_FlushState();

#if ENABLE_METRICS
	pvr2d_quads++;
	pvr2d_verts += 6;
#endif

	dr = pvr_dr_addr;
	xs[0] = x;     ys[0] = y;
	xs[1] = x + w; ys[1] = y;
	xs[2] = x + w; ys[2] = y + h;
	xs[3] = x;     ys[3] = y + h;

	for (tri = 0; tri < 2; tri++) {
		for (k = 0; k < 3; k++) {
			int vi = (tri == 0) ? ((k == 0) ? 0 : (k == 1) ? 1 : 2)
					     : ((k == 0) ? 0 : (k == 1) ? 2 : 3);
			dr ^= 32;
			vp = (pvr_vertex_t *)(uintptr_t)dr;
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
	pvr_dr_addr = dr;

	PVR_SetDepthTest(PVR_DEPTH_ON);               /* restore GEQUAL */
}

/*--------------------------------------------------------------------------
 * Public R_* interface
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
				int n = sscanf(line, "%*s %63s %d %d",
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

			n = sscanf(line, "%63s %d %d %d %d", name, &x, &y, &w, &h);
			if (n != 5 || !atlas_img)
				continue;

			if (r_atlas.num_entries >= MAX_ATLAS_ENTRIES)
				break;

			image = R_FindFreeImage();
			if (!image)
				continue;

			/* Full lookup key: the linear scan and the cache verify compare
			 * against "pics/<name>" (R_FindPic prepends pics/+ext, R_StripExt
			 * removes the ext). With the bare def name the scan never matched,
			 * the cache never hit, and every HUD pic paid a full list scan
			 * per frame. entries[] keeps the short def name (R_FindImageAtlas
			 * strips the prefix before comparing). */
			Com_sprintf(image->name, sizeof(image->name), "pics/%s", name);
			image->type = it_pic;
			image->registration_sequence = registration_sequence;
			image->width = w - PVR_ATLAS_BORDER * 2;      /* visible size (for GetPicSize) */
			image->height = h - PVR_ATLAS_BORDER * 2;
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

			image->sl = (float)(x + PVR_ATLAS_BORDER) / (float)atlas_w;
			image->tl = (float)(y + PVR_ATLAS_BORDER) / (float)atlas_h;
			image->sh = (float)(x + w - PVR_ATLAS_BORDER) / (float)atlas_w;
			image->th = (float)(y + h - PVR_ATLAS_BORDER) / (float)atlas_h;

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
	int row, col, gsize;
	float frow, fcol, size, scaledSize;
	float u0, v0, u1, v1;
	pvr_glyph_lut_t *lut;
	qboolean unfiltered;

	num &= PVR_CHANNEL_MAX;

	if ((num & 127) == 32)
		return;                        /* space */

	if (y <= -PVR_GLYPH_PX)
		return;

	if (!draw_chars || !draw_chars->pvr_vram)
		return;

	scaledSize = PVR_GLYPH_PX * scale;
	gsize = (int)scaledSize;
	if (gsize <= 0)
		return;

	lut = PVR_GlyphLut();
	if (!lut)
	{
		row = num >> 4;
		col = num & 15;

		frow = row * PVR_GLYPH_UV;
		fcol = col * PVR_GLYPH_UV;
		size = PVR_GLYPH_UV;
		u0 = draw_chars->sl + fcol * (draw_chars->sh - draw_chars->sl);
		v0 = draw_chars->tl + frow * (draw_chars->th - draw_chars->tl);
		u1 = draw_chars->sl + (fcol + size) * (draw_chars->sh - draw_chars->sl);
		v1 = draw_chars->tl + (frow + size) * (draw_chars->th - draw_chars->tl);
	}

	unfiltered = PVR_Unfiltered2D(draw_chars);
	if (unfiltered)
		PVR_SetFilter(PVR_FILTER_NEAREST);

	PVR_ListBegin(PVR_LIST_PT_POLY);
	PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE_MINUS_SRC_ALPHA);
	PVR_SetTexEnv(PVR_GL_REPLACE);             /* pic texel replaces vertex */
	PVR_SetWrap(PVR_WRAP_CLAMP);               /* 0..1 glyph UVs */
	PVR_BindTexture(draw_chars);
	PVR_SetDepthTest(PVR_DEPTH_OFF);
	PVR_FlushSpriteState();

	if (lut)
		PVR_EmitGlyphSpritePacked((float)x, (float)y,
			(float)(x + gsize), (float)(y + gsize),
			lut->auv[num], lut->buv[num], lut->cuv[num]);
	else
		PVR_EmitGlyphSprite((float)x, (float)y, (float)(x + gsize),
				    (float)(y + gsize), u0, v0, u1, v1);
#if ENABLE_METRICS
	pvr2d_quads++;
	pvr2d_verts += 2;
#endif

	PVR_SetDepthTest(PVR_DEPTH_ON);               /* restore GEQUAL */
	if (unfiltered)
		PVR_ApplyTextureMode();            /* restore user pref */
}

/* Row-batched text (see Draw_StringRow in vid.c): one TA sprite-header
 * setup for the whole run, then one 64-byte sprite packet per visible
 * glyph. Pixel-identical to N x R_DrawCharScaled calls: same UV math,
 * same space skip, same whole-row y cull, same int x accumulation.
 * Spaces advance without emitting. Wrap/filter handling mirrors
 * PVR_Draw2DQuad (wrap inherited, unfiltered decided once for the shared
 * conchars texture). */
void R_DrawStringRow(int x, int y, const char *s, int n, float scale, int adv, int xor)
{
	float fx, size, scaledSize;
	float su, sv, shu, shv;
	float fcol, frow, x0, x1, y1, u0, v0, u1, v1;
	int i, row, col;
	int num;
	int gsize;
	pvr_glyph_lut_t *lut;
	qboolean unfiltered;
	qboolean started;

	if (!s || n <= 0 || scale <= 0.0f)
		return;
	if (!draw_chars || !draw_chars->pvr_vram)
		return;

	scaledSize = PVR_GLYPH_PX * scale;
	if (y <= -PVR_GLYPH_PX)
		return;

	/* int truncation like R_DrawCharScaled's (int)scaledSize: pixel
	 * positions identical to the per-char path at every scale. */
	gsize = (int)scaledSize;
	unfiltered = PVR_Unfiltered2D(draw_chars);
	lut = PVR_GlyphLut();

	/* TA state discipline: a header followed by zero primitives (e.g. an
	 * all-spaces console row) leaves an unterminated strip/sprite stream
	 * that wedges the TA with no IRQ (no DONE ever arrives, every later
	 * wait_ready times out). Flush lazily on the first visible glyph
	 * instead; empty rows touch no TA state at all. */
	started = false;

	su = draw_chars->sl;
	sv = draw_chars->tl;
	shu = draw_chars->sh;
	shv = draw_chars->th;
	size = PVR_GLYPH_UV;
	fx = (float)x;

	for (i = 0; i < n; i++)
	{
		num = (s[i] ^ xor) & PVR_CHANNEL_MAX;
		if ((num & 127) == 32)
		{
			fx += adv;
			continue;                        /* space */
		}

		if (!started)
		{
			if (unfiltered)
				PVR_SetFilter(PVR_FILTER_NEAREST);

			PVR_ListBegin(PVR_LIST_PT_POLY);
			PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE_MINUS_SRC_ALPHA);
			PVR_SetTexEnv(PVR_GL_REPLACE);             /* pic texel replaces vertex */
			PVR_SetWrap(PVR_WRAP_CLAMP);             /* conchars 0..1 UVs (glyph cells) */
			PVR_BindTexture(draw_chars);
			/* Same GL-parity depth-off as the quad emitters above. */
			PVR_SetDepthTest(PVR_DEPTH_OFF);
			PVR_FlushSpriteState();

			started = true;
		}

		x0 = fx;
		x1 = fx + gsize;
		y1 = y + gsize;

		if (lut)
			PVR_EmitGlyphSpritePacked(x0, (float)y, x1, y1,
				lut->auv[num], lut->buv[num], lut->cuv[num]);
		else
		{
			row = num >> 4;
			col = num & 15;
			fcol = col * size;
			frow = row * size;
			u0 = su + fcol * (shu - su);
			v0 = sv + frow * (shv - sv);
			u1 = su + (fcol + size) * (shu - su);
			v1 = sv + (frow + size) * (shv - sv);
			PVR_EmitGlyphSprite(x0, (float)y, x1, y1, u0, v0, u1, v1);
		}

#if ENABLE_METRICS
		pvr2d_quads++;
		pvr2d_verts += 2;
#endif
		fx += adv;
	}

	if (started)
	{
		PVR_SetDepthTest(PVR_DEPTH_ON);               /* restore GEQUAL */
		if (unfiltered)
			PVR_ApplyTextureMode();            /* restore user pref */
	}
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

/* Fullscreen blend (damage flash, underwater, quad/suit tint). Mirrors GL
 * R_PolyBlend: untextured SRCALPHA quad in TR from r_newrefdef.blend, drawn
 * after the lens ghosts (GL runs R_Flash last in the 3D view) so it covers
 * world + flares; the PT HUD covers it back (GL order preserved). z=2.0
 * sorts it last inside TR (past the depth-biased flares); no depth write
 * (TR default). RGB goes raw like GL (no gamma scaling here: the old linear
 * x vid_gamma blew mid-tone overlays to clipping at high gamma). */
void PVR_PolyBlend(void)
{
	float a = r_newrefdef.blend[3];
	float r, gg, b;
	uint32_t argb;
	pvr_vertex_t *vp;
	float xs[4], ys[4];
	uint32_t dr;
	int tri, k;

	if (a <= 0.0f)
		return;
	if (a > 1.0f)
		a = 1.0f;

	r = r_newrefdef.blend[0]; if (r > 1.0f) r = 1.0f; if (r < 0.0f) r = 0.0f;
	gg = r_newrefdef.blend[1]; if (gg > 1.0f) gg = 1.0f; if (gg < 0.0f) gg = 0.0f;
	b = r_newrefdef.blend[2]; if (b > 1.0f) b = 1.0f; if (b < 0.0f) b = 0.0f;
	argb = PVR_PackARGB((unsigned)(a * PVR_CHANNEL_MAXF),
		(unsigned)(r * PVR_CHANNEL_MAXF),
		(unsigned)(gg * PVR_CHANNEL_MAXF),
		(unsigned)(b * PVR_CHANNEL_MAXF));

	PVR_ListBegin(PVR_LIST_TR_POLY);
	PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE_MINUS_SRC_ALPHA);
	PVR_SetTexEnv(PVR_GL_MODULATE);             /* ignored, untextured */
	PVR_BindTexture(NULL);             /* untextured: pvr_poly_cxt_col */
	PVR_SetDepthTest(PVR_DEPTH_OFF);               /* off: over all 3D, like GL */
	PVR_FlushState();

	xs[0] = 0;                ys[0] = 0;
	xs[1] = viddef.width;     ys[1] = 0;
	xs[2] = viddef.width;     ys[2] = viddef.height;
	xs[3] = 0;                ys[3] = viddef.height;

	dr = pvr_dr_addr;
	for (tri = 0; tri < 2; tri++) {
		for (k = 0; k < 3; k++) {
			int vi = (tri == 0) ? ((k == 0) ? 0 : (k == 1) ? 1 : 2)
					    : ((k == 0) ? 0 : (k == 1) ? 2 : 3);
			dr ^= 32;
			vp = (pvr_vertex_t *)(uintptr_t)dr;
			vp->flags = (k == 2) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
			vp->x = xs[vi];
			vp->y = ys[vi];
			vp->z = PVR_BLEND_Z;
			vp->u = 0;
			vp->v = 0;
			vp->argb = argb;
			vp->oargb = 0;
			pvr_dr_commit(vp);
		}
	}
	pvr_dr_addr = dr;

	PVR_SetDepthTest(PVR_DEPTH_ON);               /* restore GEQUAL */
}

void R_DrawFadeScreen(void)
{
	PVR_Draw2DFill(0, 0, viddef.width, viddef.height, 0);
}

/* Alpha-stipple variant (r_dither 2): same checkerboard backdrop as the
 * multiply version, but composited with a plain SRC_ALPHA blend instead
 * of the exotic DST_COLOR/ZERO multiply: black cells are opaque, the rest
 * is fully transparent. Same on-screen result, blend-safe on every TA. */
static void R_DrawDitherScreenAlpha(void)
{
	static image_t *dither_img_a = NULL;
	static int dither_a_gen = -1;
	float tcw, tch;
	float xs[4], ys[4], us[4], vs[4];
	uint32_t dr;
	pvr_vertex_t *vp;
	int tri, k;

	/* Generation-guarded: the slot dies with the image array on
	 * vid_restart (R_ShutdownImages frees it wholesale). A name/strcmp
	 * check alone would read freed heap -- the old bytes usually still
	 * match -- and bind dead VRAM. The generation bump short-circuits
	 * before any dereference. */
	if (!dither_img_a || dither_a_gen != R_GetImageGeneration() ||
	    strcmp(dither_img_a->name, "***dither_a***") != 0)
	{
		dither_img_a = R_FindFreeImage();
		if (!dither_img_a)
			goto coarse;

		Q_strlcpy(dither_img_a->name, "***dither_a***", sizeof(dither_img_a->name));
		dither_img_a->type = it_pic;
		dither_img_a->width = dither_img_a->height = PVR_DITHER_SIZE;
		dither_img_a->upload_width = dither_img_a->upload_height = PVR_DITHER_SIZE;
		dither_img_a->asset_width = dither_img_a->asset_height = PVR_DITHER_SIZE;
		dither_img_a->sl = dither_img_a->tl = 0.0f;
		dither_img_a->sh = dither_img_a->th = 1.0f;
		dither_img_a->registration_sequence = registration_sequence;
		dither_a_gen = R_GetImageGeneration();
	}
	if (!dither_img_a->pvr_vram)
	{
		uint16_t raw[PVR_DITHER_SIZE * PVR_DITHER_SIZE];
		int i;

		for (i = 0; i < PVR_DITHER_SIZE * PVR_DITHER_SIZE; i++)
		{
			qboolean keep = (((i + i / PVR_DITHER_SIZE) % 2) == 0);
			raw[i] = keep ? 0x0000 : 0xF000;   /* transparent : opaque black */
		}

		PVR_UploadTextureRawStride(dither_img_a, raw, sizeof(raw),
			PVR_TXRFMT_ARGB4444, PVR_DITHER_SIZE, PVR_DITHER_SIZE);

		if (!dither_img_a->pvr_vram)
			goto coarse;   /* keep the slot: retry the upload next frame */
	}

	tcw = viddef.width / (float)PVR_DITHER_SIZE;
	tch = viddef.height / (float)PVR_DITHER_SIZE;

	PVR_ListBegin(PVR_LIST_PT_POLY);
	PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE_MINUS_SRC_ALPHA);
	PVR_SetTexEnv(PVR_GL_REPLACE);
	PVR_SetWrap(PVR_WRAP_REPEAT);                    /* tile the 8x8 */
	PVR_SetFilter(PVR_FILTER_NEAREST);                  /* crisp cells, no smear */
	PVR_SetDepthTest(PVR_DEPTH_OFF);
	PVR_BindTexture(dither_img_a);
	PVR_FlushState();
	dr = pvr_dr_addr;
	/* Fullscreen quad, tiled UVs (same layout as the multiply path). */
	xs[0] = 0;                ys[0] = 0;
	xs[1] = viddef.width;     ys[1] = 0;
	xs[2] = viddef.width;     ys[2] = viddef.height;
	xs[3] = 0;                ys[3] = viddef.height;

	us[0] = 0;   vs[0] = 0;
	us[1] = tcw; vs[1] = 0;
	us[2] = tcw; vs[2] = tch;
	us[3] = 0;   vs[3] = tch;

	for (tri = 0; tri < 2; tri++) {
		for (k = 0; k < 3; k++) {
			int vi = (tri == 0) ? ((k == 0) ? 0 : (k == 1) ? 1 : 2)
					    : ((k == 0) ? 0 : (k == 1) ? 2 : 3);
			dr ^= 32;
			vp = (pvr_vertex_t *)(uintptr_t)dr;
			vp->flags = (k == 2) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
			vp->x = xs[vi];
			vp->y = ys[vi];
			vp->z = PVR_2D_Z;
			vp->u = us[vi];
			vp->v = vs[vi];
			vp->argb = PVR_WHITE_ARGB;
			vp->oargb = 0;
			pvr_dr_commit(vp);
		}
	}
	pvr_dr_addr = dr;
	PVR_ApplyTextureMode();                  /* restore user pref */
	PVR_SetDepthTest(PVR_DEPTH_ON);               /* restore GEQUAL */
	PVR_SetWrap(PVR_WRAP_CLAMP);                    /* restore CLAMP for 0..1 pics */
	PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE_MINUS_SRC_ALPHA); /* restore */
	PVR_SetTexEnv(PVR_GL_MODULATE);                 /* restore */
	return;

coarse:
	/* VRAM/slot failure: darken the whole screen (old coarse fallback). */
	PVR_Draw2DFill(0, 0, viddef.width, viddef.height, 0);
}

void R_DrawDitherScreen(void)
{
	/* r_dither: 0 = off (transparent, diagnostic), 1 = classic
	 * DST_COLOR/ZERO multiply stipple, 2 = alpha stipple. */
	int mode = 1;

	if (r_dither)
		mode = (int)r_dither->value;

	if (mode == 2)
	{
		R_DrawDitherScreenAlpha();
		return;
	}

	if (mode == 0)
		return;
	/* Real stipple (GL parity): 8x8 checker, NEAREST + REPEAT tiled over
	 * the screen under a dst*src multiply blend. White texels keep the
	 * framebuffer (the paused game behind; flares/lens stay out while
	 * the menu is up) -- the classic menu backdrop. Uploaded once into
	 * an it_pic slot (never freed by registration purges); rebuilt if
	 * VRAM died (vid_restart). */
	static image_t *dither_img = NULL;
	static int dither_gen = -1;
	float tcw, tch;
	uint32_t dr;

	/* Generation-guarded (same vid_restart UAF as the alpha variant
	 * above): never strcmp a slot from a freed image array. */
	if (!dither_img || dither_gen != R_GetImageGeneration() ||
	    strcmp(dither_img->name, "***dither***") != 0)
	{
		dither_img = R_FindFreeImage();
		if (!dither_img)
			goto coarse;

		Q_strlcpy(dither_img->name, "***dither***", sizeof(dither_img->name));
		dither_img->type = it_pic;
		dither_img->width = dither_img->height = PVR_DITHER_SIZE;
		dither_img->upload_width = dither_img->upload_height = PVR_DITHER_SIZE;
		dither_img->asset_width = dither_img->asset_height = PVR_DITHER_SIZE;
		dither_img->sl = dither_img->tl = 0.0f;
		dither_img->sh = dither_img->th = 1.0f;
		dither_img->registration_sequence = registration_sequence;
		dither_gen = R_GetImageGeneration();
	}
	if (!dither_img->pvr_vram)
	{
		uint16_t raw[PVR_DITHER_SIZE * PVR_DITHER_SIZE];
		int i;

		for (i = 0; i < PVR_DITHER_SIZE * PVR_DITHER_SIZE; i++)
		{
			byte v = (((i + i / PVR_DITHER_SIZE) % 2) == 0) ? PVR_CHANNEL_MAX : 0;
			raw[i] = PVR_PackRGB565Pixel(v, v, v);
		}

		/* Twiddled upload so the tiled UVs REPEAT (raw linear would
		 * clamp). 0/255 are fixed points of the intensity/gamma tables,
		 * but bypass them anyway: the stipple must stay pure. */
		PVR_UploadTextureRawStride(dither_img, raw, sizeof(raw),
			PVR_TXRFMT_RGB565, PVR_DITHER_SIZE, PVR_DITHER_SIZE);

		if (!dither_img->pvr_vram)
			goto coarse;   /* keep the slot: retry the upload next frame */
	}

	tcw = viddef.width / (float)PVR_DITHER_SIZE;
	tch = viddef.height / (float)PVR_DITHER_SIZE;

	PVR_ListBegin(PVR_LIST_PT_POLY);
	PVR_SetBlend(PVR_GL_DST_COLOR, PVR_GL_ZERO);      /* dst *= cell */
	PVR_SetTexEnv(PVR_GL_REPLACE);
	PVR_SetWrap(PVR_WRAP_REPEAT);                    /* tile the 8x8 */
	PVR_SetFilter(PVR_FILTER_NEAREST);                  /* crisp cells, no smear */
	PVR_SetDepthTest(PVR_DEPTH_OFF);               /* off, like GL */
	PVR_BindTexture(dither_img);
	PVR_FlushState();
	dr = pvr_dr_addr;
	/* Fullscreen quad, tiled UVs (Draw2DQuad can't be reused: it forces
	 * its own SRCALPHA blend). PT executes after TR, so game + flares
	 * behind get stippled exactly like the GL backdrop. */
	{
		pvr_vertex_t *vp;
		float xs[4], ys[4], us[4], vs[4];
		int tri, k;

		xs[0] = 0;                ys[0] = 0;
		xs[1] = viddef.width;     ys[1] = 0;
		xs[2] = viddef.width;     ys[2] = viddef.height;
		xs[3] = 0;                ys[3] = viddef.height;

		us[0] = 0;   vs[0] = 0;
		us[1] = tcw; vs[1] = 0;
		us[2] = tcw; vs[2] = tch;
		us[3] = 0;   vs[3] = tch;

		for (tri = 0; tri < 2; tri++) {
			for (k = 0; k < 3; k++) {
				int vi = (tri == 0) ? ((k == 0) ? 0 : (k == 1) ? 1 : 2)
						    : ((k == 0) ? 0 : (k == 1) ? 2 : 3);
				dr ^= 32;
				vp = (pvr_vertex_t *)(uintptr_t)dr;
				vp->flags = (k == 2) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
				vp->x = xs[vi];
				vp->y = ys[vi];
				vp->z = PVR_2D_Z;
				vp->u = us[vi];
				vp->v = vs[vi];
				vp->argb = PVR_WHITE_ARGB;
				vp->oargb = 0;
				pvr_dr_commit(vp);
			}
		}
		pvr_dr_addr = dr;
	}
	PVR_ApplyTextureMode();                  /* restore user pref */
	PVR_SetDepthTest(PVR_DEPTH_ON);               /* restore GEQUAL */
	PVR_SetWrap(PVR_WRAP_CLAMP);                    /* restore CLAMP for 0..1 pics */
	PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE_MINUS_SRC_ALPHA); /* restore */
	PVR_SetTexEnv(PVR_GL_MODULATE);                 /* restore */
	return;

coarse:
	/* VRAM/slot failure: darken the whole screen (old coarse fallback). */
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
static uint16_t *vid_raw_zero_dst;  /* last buffer layout whose padding was zeroed */
static size_t vid_raw_zero_bytes;
static int vid_raw_zero_sw, vid_raw_zero_sh;
static int vid_raw_zero_cols, vid_raw_zero_rows;
static pvr_ptr_t vid_raw_vram;      /* VRAM scratch texture */
static int vid_raw_vram_w, vid_raw_vram_h;

static int PVR_NextPOT(int v)
{
	int s = PVR_DITHER_SIZE;
	while (s < v)
		s <<= 1;
	return s;
}

static uint16_t PVR_RGB565FromRGBA(uint32_t rgba)
{
	uint16_t r = (rgba >> PVR_RED_SHIFT) & PVR_PAL_IDX_MASK;
	uint16_t g = (rgba >> PVR_GREEN_SHIFT) & PVR_PAL_IDX_MASK;
	uint16_t b = rgba & PVR_PAL_IDX_MASK;
	return PVR_PackRGB565Pixel(r, g, b);
}

/* pal_current_rgba/pal_base use the shared ABGR numeric layout
 * (R at PAL_SHIFT_R=0, B at PAL_SHIFT_B=16), not PVR's AARRGGBB. */
static uint16_t PVR_RGB565FromPal(uint32_t rgba)
{
	uint16_t r = (rgba >> PAL_SHIFT_R) & PVR_PAL_IDX_MASK;
	uint16_t g = (rgba >> PAL_SHIFT_G) & PVR_PAL_IDX_MASK;
	uint16_t b = (rgba >> PAL_SHIFT_B) & PVR_PAL_IDX_MASK;
	return PVR_PackRGB565Pixel(r, g, b);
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
	vp[0].argb = PVR_WHITE_ARGB; vp[0].oargb = 0;

	vp[1].flags = PVR_CMD_VERTEX;
	vp[1].x = x + w; vp[1].y = y;     vp[1].z = PVR_2D_Z;
	vp[1].u = su;     vp[1].v = 0.0f;
	vp[1].argb = PVR_WHITE_ARGB; vp[1].oargb = 0;

	vp[2].flags = PVR_CMD_VERTEX;
	vp[2].x = x;     vp[2].y = y + h; vp[2].z = PVR_2D_Z;
	vp[2].u = 0.0f;  vp[2].v = sv;
	vp[2].argb = PVR_WHITE_ARGB; vp[2].oargb = 0;

	vp[3].flags = PVR_CMD_VERTEX_EOL;
	vp[3].x = x + w; vp[3].y = y + h; vp[3].z = PVR_2D_Z;
	vp[3].u = su;     vp[3].v = sv;
	vp[3].argb = PVR_WHITE_ARGB; vp[3].oargb = 0;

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
	 * at the UV seams (cols..sw / rows..sh). The padding only depends on
	 * the buffer/layout: zero it once per shape, not every frame. */
	if (vid_raw_zero_dst != dst ||
	    vid_raw_zero_bytes != (size_t)sw * sh * 2 ||
	    vid_raw_zero_sw != sw || vid_raw_zero_sh != sh ||
	    vid_raw_zero_cols != cols || vid_raw_zero_rows != rows)
	{
		Mem_Zero(dst, (size_t)sw * sh * 2);
		vid_raw_zero_dst = dst;
		vid_raw_zero_bytes = (size_t)sw * sh * 2;
		vid_raw_zero_sw = sw;
		vid_raw_zero_sh = sh;
		vid_raw_zero_cols = cols;
		vid_raw_zero_rows = rows;
	}

	if (bits == 8) {
		for (i = 0; i < rows; i++) {
			const byte *src = data + i * cols;
			uint16_t *d = dst + (size_t)i * sw;
			int j;
			for (j = 0; j < cols; j++)
				d[j] = PVR_RGB565FromPal(pal_current_rgba[src[j]]);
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
				d[j] = PVR_RGB565FromRGBA((uint32_t)src[0] << PVR_RED_SHIFT |
							   (uint32_t)src[1] << PVR_GREEN_SHIFT |
							   src[2]);
		}
	}

	if (!PVR_EnsureRawVram(sw, sh))
		return;

	CPU_FlushCache(dst, (size_t)sw * sh * 2);
	pvr_txr_load(dst, vid_raw_vram, (size_t)sw * sh * 2);
	sq_wait();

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
	vid_raw_zero_dst = NULL;
	vid_raw_zero_bytes = 0;
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */