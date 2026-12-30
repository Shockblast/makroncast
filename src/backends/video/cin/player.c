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
 * This file implements the .cin video codec and the corresponding .pcx
 * bitmap decoder. .cin files are just a bunch of .pcx images.
 *
 * =======================================================================
 */

/*
 * Makroncast - player.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "../../../client/header/client.h"
#include "../../../client/input/header/input.h"
#include "../../../common/header/metrics.h"
#include "../ref.h"
#include "header/local.h"

extern cvar_t *vid_renderer;
#ifdef PLATFORM_PC
extern qboolean DDS_LoadRGBA(const char *name, byte **out_data, int *out_width, int *out_height);
#endif

cvar_t *cin_force43;
int abort_cinematic;
static cin_decoder_t *decoder;
static byte *buffers[2], *buffers_raw[2];
static byte *pic;
static int static_w, static_h, static_bits;
/* Dreamcast static picture: renderer image name (drawn via Draw_StretchPic) */
static char static_pic[MAX_QPATH];

static void alloc_buffers(size_t frame_bytes) {
	for (int i = 0; i < 2; i++) {
		buffers_raw[i] = Z_TagMalloc(frame_bytes + 32, TAG_CINEMATIC);
		if (buffers_raw[i])
			buffers[i] = (byte *)(((uintptr_t)buffers_raw[i] + 31) & ~(uintptr_t)31);
	}
}

static void free_buffers(void) {
	for (int i = 0; i < 2; i++) {
		if (buffers_raw[i]) { Z_Free(buffers_raw[i]); buffers_raw[i] = NULL; buffers[i] = NULL; }
	}
}

void SCR_StopCinematic(void) {
	cl.cinematictime = 0;
	if (pic && pic != buffers[0] && pic != buffers[1])
		Z_Free(pic);
	pic = NULL;
	static_pic[0] = 0;
	static_w = static_h = static_bits = 0;

	if (cl.cinematicpalette_active) {
		R_SetPalette(NULL);
		cl.cinematicpalette_active = false;
	}

	if (decoder) {
		decoder->close();
		decoder = NULL;
	}

	if (cl.cinematic_file) {
		FS_FCloseFile(cl.cinematic_file);
		cl.cinematic_file = 0;
	}

	free_buffers();

	R_DrawFreeCinematicBuffer();
}

void SCR_FinishCinematic(void) {
	const char *s = Cvar_VariableString("nextserver");
	if (s && s[0]) {
		Cbuf_AddText(s); Cbuf_AddText("\n");
		Cvar_Set("nextserver", "");
	}
}

static byte *read_next_frame(byte *target) {
	if (decoder) {
		byte *result = decoder->read_frame(target);
		if (result)
			cl.cinematicframe++;
		return result;
	}
	return NULL;
}

void SCR_RunCinematic(void) {
	const char *ns;
	qboolean chained;
	byte *free_buf;
	byte *next;
	int frame;

	if (cl.cinematictime <= 0 || cl.cinematicframe == -1) return;

	if (cls.key_dest != key_game) {
		cl.cinematictime = cls.realtime - cl.cinematicframe * 1000 / 14;
		return;
	}

	frame = (cls.realtime - cl.cinematictime) * 14.0 / 1000;
	if (frame <= cl.cinematicframe) return;
	if (frame > cl.cinematicframe + 1)
		cl.cinematictime = cls.realtime - cl.cinematicframe * 1000 / 14;

	free_buf = (pic == buffers[0]) ? buffers[1] : buffers[0];
	next = read_next_frame(free_buf);
	if (next) {
		pic = next;
		return;
	}

	ns = Cvar_VariableString("nextserver");
	chained = (ns && ns[0]) ? true : false;
	SCR_FinishCinematic();
	if (!chained)
	{
		/* Terminal: same vanilla parity as the ROQ tail (see
		 * roq_dc.c): an empty nextserver would make the server
		 * kill itself instead of idling the cinematic server. */
		Cbuf_AddText("killserver\n");
	}
	cl.cinematictime = -1;
	pic = NULL;
	free_buffers();
	SCR_BeginLoadingPlaque();
	if (cl.cinematictime == -1) SCR_StopCinematic();
}

static int minimal_color(void) {
	int min_c = 255*3, min_i = 0;
	for (int i = 0; i < 255; i++) {
		int c = cl.cinematicpalette[i*3] + cl.cinematicpalette[i*3+1] + cl.cinematicpalette[i*3+2];
		if (c < min_c) { min_c = c; min_i = i; }
	}
	return min_i;
}

qboolean SCR_DrawCinematic(void) {
	if (cl.cinematictime <= 0) return false;
	if (cls.key_dest == key_menu) {
		R_SetPalette(NULL); cl.cinematicpalette_active = false;
		return true;
	}

	if (!cl.cinematicpalette_active) {
		int palette_bits = decoder ? decoder->color_bits : static_bits;

		if (palette_bits == 8) {
			R_SetPalette(cl.cinematicpalette);
			cl.cinematicpalette_active = true;
		}
	}

	if (!pic && !static_pic[0]) return true;

	int cw = decoder ? decoder->width : static_w;
	int ch = decoder ? decoder->height : static_h;
	int cb = decoder ? decoder->color_bits : static_bits;
	int x=0,y=0,w=viddef.width,h=viddef.height;

	if (cin_force43 && cin_force43->value && cw > 0 && ch > 0) {
		w = viddef.height * cw / ch;
		if (w > viddef.width) w = viddef.width;
		w &= ~3;
		h = w * ch / cw;
		x = (viddef.width - w) / 2;
		y = (viddef.height - h) / 2;
	}

	int color = 0;
	if (vid_renderer && Q_stricmp(vid_renderer->string, "soft") == 0) {
		color = minimal_color();
		if (cb == 32) R_SetPalette(NULL);
	}

	if (x > 0) Draw_Fill(0,0,x,viddef.height,color);
	if (x+w < viddef.width) Draw_Fill(x+w,0,viddef.width-(x+w),viddef.height,color);
	if (y > 0) Draw_Fill(x,0,w,y,color);
	if (y+h < viddef.height) Draw_Fill(x,y+h,w,viddef.height-(y+h),color);

	if (static_pic[0])
		Draw_StretchPic(x, y, w, h, static_pic);
	else
		Draw_StretchRaw(x,y,w,h,cw,ch,pic,cb);
	return true;
}

static byte *load_hicolor(const char *namewe, const char *ext, int *w, int *h, byte **pal, int *bpp) {
	byte *data = NULL, *pal_in = NULL;
	char fn[256];
	Q_strlcpy(fn, namewe, sizeof(fn)); Q_strlcat(fn, ".", sizeof(fn)); Q_strlcat(fn, ext, sizeof(fn));
	SCR_LoadImageWithPalette(fn, &data, &pal_in, w, h, bpp);
	if (!data) return NULL;
	if (pal_in) {
		*pal = Z_Malloc(768);
		if (*pal)
			Mem_Copy(*pal, pal_in, 768);
		Z_Free(pal_in);
	}
	if (*w <= 0 || *h <= 0 || (*bpp != 8 && *bpp != 16 &&
		*bpp != 24 && *bpp != 32) || *w > 4096 || *h > 4096)
	{
		Z_Free(data);
		return NULL;
	}
	size_t bytes = (size_t)(*h) * (size_t)(*w) * (size_t)(*bpp) / 8;
	byte *pixels = Mem_AllocTagged(bytes, TAG_CINEMATIC);
	if (!pixels)
	{
		Z_Free(data);
		return NULL;
	}
	Mem_Copy(pixels, data, bytes);
	Z_Free(data);
	return pixels;
}

void SCR_PlayCinematic(char *arg) {
	byte *palette = NULL;
	char name[MAX_OSPATH], *dot;
#ifdef PLATFORM_DC
	char pvr_name[MAX_OSPATH];
	const char *stem;
	size_t stem_len;
	int pvr_w, pvr_h;
#endif

	In_FlushQueue(); abort_cinematic = INT_MAX;
	SCR_StopCinematic();
	Music_Stop();
	cl.cinematicframe = 0;
	dot = strstr(arg, ".");

	if (dot && (!strcmp(dot, ".pcx") ||
		!strcmp(dot, ".jpg") || !strcmp(dot, ".png"))) {
		cvar_t *r_retexturing = Cvar_Get("r_retexturing", "1", CVAR_ARCHIVE);
		char namewe[256];
		Com_sprintf(name, sizeof(name), "pics/%s", arg);
		Mem_Zero(namewe, 256);
		Mem_Copy(namewe, name, strlen(name) - strlen(dot));

#ifdef PLATFORM_DC
		/* Dreamcast ships cooked .pvr assets only. Resolve the picture
		 * through the renderer (same path as UI pics, which already loads
		 * pics/<name>.pvr via r_retexturing) and draw it as a 2D quad;
		 * the raw-pixel PCX/PNG/JPG path has no source files on disc. */
		stem = namewe;
		if (!strncmp(stem, "pics/", 5))
			stem += 5;
		stem_len = strlen(stem);
		Com_sprintf(pvr_name, sizeof(pvr_name), "%s.pvr", namewe);
		if (stem_len > 0 && stem_len < sizeof(static_pic) &&
			FS_FileExists(pvr_name))
		{
			Mem_Copy(static_pic, stem, stem_len);
			static_pic[stem_len] = 0;
			pvr_w = pvr_h = 0;
			Draw_GetPicSize(&pvr_w, &pvr_h, static_pic);
			if (pvr_w > 0 && pvr_h > 0)
			{
				/* UI PVRs are square-stretched from the source 4:3
				 * image; draw it back into a 4:3 box. */
				static_w = 320;
				static_h = 240;
				static_bits = 0;
			}
			else
			{
				static_pic[0] = 0;
			}
		}
#endif

		if (r_retexturing->value && !static_pic[0]) {
			int w=0,h=0,bpp=32;
			pic = load_hicolor(namewe, "jpg", &w, &h, &palette, &bpp);
			if (!pic) pic = load_hicolor(namewe, "png", &w, &h, &palette, &bpp);
#ifdef PLATFORM_PC
			if (!pic) {
				byte *d = NULL; int dw=0,dh=0;
				char dn[256]; Q_strlcpy(dn, namewe, sizeof(dn)); Q_strlcat(dn, ".dds", sizeof(dn));
				if (DDS_LoadRGBA(dn, &d, &dw, &dh)) {
					bpp=32; w=dw; h=dh;
					if (dw > 0 && dh > 0 && dw <= 4096 && dh <= 4096)
					{
						size_t dbytes = (size_t)dw * (size_t)dh * 4;
						pic = Mem_AllocTagged(dbytes, TAG_CINEMATIC);
						if (pic) Mem_Copy(pic, d, dbytes);
					}
					Z_Free(d);
				}
			}
#endif
			if (pic) { static_w=w; static_h=h; static_bits=bpp; }
		}

		if (!pic && !static_pic[0]) {
			pic = load_hicolor(namewe, dot+1, &static_w, &static_h, &palette, &static_bits);
		}

		if (palette) {
			R_SetPalette(palette);
			cl.cinematicpalette_active = true;
		}
		cl.cinematicframe = -1; cl.cinematictime = Sys_Milliseconds();
		SCR_EndLoadingPlaque(); cls.state = ca_active;
		if (!pic && !static_pic[0]) { cl.cinematictime = 0; }
		else {
			cls.key_dest = key_game;
			if (palette) { Mem_Copy(cl.cinematicpalette, palette, 768); Z_Free(palette); }
		}
		return;
	}

	if (SCR_PlayRoq(arg, dot)) return;

#ifdef PLATFORM_PC
	/* Try software ROQ decoder (PC path) */
	char roq_name[MAX_OSPATH];
	int base_len = dot ? (int)(dot - arg) : (int)strlen(arg);

	Com_sprintf(roq_name, sizeof(roq_name), "video/%.*s.roq", base_len, arg);
	decoder = &cin_decoder_roq;

	if (decoder->open(roq_name)) {
		SCR_EndLoadingPlaque();
		cls.state = ca_active;
		goto start_video;
	}

	decoder = NULL;
#endif

	Com_sprintf(name, sizeof(name), "video/%s", arg);

	decoder = &cin_decoder_cin;
	if (!decoder->open(name)) {
		decoder = NULL;
		Com_Printf("CIN: %s not found on disc, skipping\n", name);
		/* Clear CL_Init's disable_screen / loading plaque: skipping a
		 * boot cinematic must not leave SCR_UpdateScreen wedged for
		 * the 120 s plaque timeout. */
		SCR_EndLoadingPlaque();
		SCR_FinishCinematic(); cl.cinematictime = 0;
		return;
	}

	SCR_EndLoadingPlaque();
	cls.state = ca_active;

#ifdef PLATFORM_PC
start_video:
#endif
	if (decoder->width <= 0 || decoder->height <= 0 ||
		decoder->width > 4096 || decoder->height > 4096 ||
		decoder->color_bits <= 0 || decoder->color_bits > 32)
	{
		SCR_StopCinematic(); SCR_FinishCinematic(); return;
	}
	alloc_buffers((size_t)decoder->width * (size_t)decoder->height *
		(size_t)(decoder->color_bits / 8));
	if (!buffers[0] || !buffers[1]) {
		SCR_StopCinematic(); SCR_FinishCinematic(); return;
	}

	cl.cinematicframe = 0;
	pic = read_next_frame(buffers[0]);
	if (!pic) { SCR_StopCinematic(); SCR_FinishCinematic(); return; }

	cl.cinematictime = Sys_Milliseconds();
	cls.key_dest = key_game;
}
