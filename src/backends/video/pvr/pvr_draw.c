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

	if (!gl)
		return;

	PVR_Draw2DQuad(x, y, w, h, gl, gl->sl, gl->tl, gl->sh, gl->th);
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

void R_DrawStretchRaw(int x, int y, int w, int h, int cols, int rows,
		      const byte *data, int bits)
{
	/* cinematic/RoQ frames: not wired to PVR textures yet (F2+). No-op. */
	(void)x; (void)y; (void)w; (void)h; (void)cols; (void)rows;
	(void)data; (void)bits;
}

void R_DrawFreeCinematicBuffer(void)
{
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */