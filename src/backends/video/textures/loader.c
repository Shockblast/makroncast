/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 * Copyright (C) 2015 Daniel Gibson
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
 * Shared image utilities: scaling, palette conversion, pixel-art upscaling,
 * image search helpers, and the centralized R_LoadImage dispatch.
 *
 * =======================================================================
 */

#define MEMORY_IMPLEMENTATION
#include <stdlib.h>
#include <string.h>
#include <limits.h>

#include "../refresh/r_shared.h"
#include "../../../common/header/memory.h"

/*
 * Add extension to file name
 */
void
FixFileExt(const char *origname, const char *ext, char *filename, size_t size)
{
	Q_strlcpy(filename, origname, size);

	/* Add the extension */
	if (strcmp(COM_FileExtension(filename), ext))
	{
		Q_strlcat(filename, ".", size);
		Q_strlcat(filename, ext, size);
	}
}

/* 8 looks good for smoothed textures with whole width as rstep */
#define COLOR_DISTANCE 8


void
SmoothColorImage(unsigned *dst, size_t size, size_t rstep)
{
	const unsigned *full_size;
	unsigned last_color;
	unsigned *last_diff;

	// maximum step for apply
	if (rstep < 2)
	{
		return;
	}

	// step one pixel back as with check one pixel more
	full_size = dst + size - rstep - 1;
	last_diff = dst;
	last_color = *dst;

	// skip current point
	dst ++;

	while (dst < full_size)
	{
		if (last_color != *dst)
		{
			int step = dst - last_diff;
			if (step > 1)
			{
				int a_beg, b_beg, c_beg, d_beg;
				int a_end, b_end, c_end, d_end;
				int a_step, b_step, c_step, d_step;
				int k;

				// minimize effect size to rstep
				if (step > rstep)
				{
					// change place for start effect
					last_diff += (step - rstep);
					step = rstep;
				}

				// compare next pixels
				for (k = 1; k <= step; k++)
				{
					if (dst[k] != dst[0])
					{
						break;
					}
				}

				// step back as pixel different after previous step
				k --;

				// mirror steps
				if (k < step)
				{
					// Com_Printf("%s %d -> %d\n", __func__, k, step);
					// change place for start effect
					last_diff += (step - k);
					step = k;
				}

				// update step to correct value
				step += k;
				dst += k;

				// get colors
				a_beg = (last_color >> 0 ) & 0xff;
				b_beg = (last_color >> 8 ) & 0xff;
				c_beg = (last_color >> 16) & 0xff;
				d_beg = (last_color >> 24) & 0xff;

				a_end = (*dst >> 0 ) & 0xff;
				b_end = (*dst >> 8 ) & 0xff;
				c_end = (*dst >> 16) & 0xff;
				d_end = (*dst >> 24) & 0xff;

				a_step = a_end - a_beg;
				b_step = b_end - b_beg;
				c_step = c_end - c_beg;
				d_step = d_end - d_beg;

				if (step > 0 &&
					(abs(a_step) < COLOR_DISTANCE) &&
					(abs(b_step) < COLOR_DISTANCE) &&
					(abs(c_step) < COLOR_DISTANCE) &&
					(abs(d_step) < COLOR_DISTANCE) &&
					(
						abs(a_step) > 1 ||
						abs(b_step) > 1 ||
						abs(c_step) > 1 ||
						abs(d_step) > 1
					))
				{
					// generate color change steps
					a_step = (a_step << 16) / step;
					b_step = (b_step << 16) / step;
					c_step = (c_step << 16) / step;
					d_step = (d_step << 16) / step;

					// apply color changes
					for (k = 0; k < step; k++)
					{
						*last_diff = (((a_beg + ((a_step * k) >> 16)) << 0) & 0x000000ff) |
									 (((b_beg + ((b_step * k) >> 16)) << 8) & 0x0000ff00) |
									 (((c_beg + ((c_step * k) >> 16)) << 16) & 0x00ff0000) |
									 (((d_beg + ((d_step * k) >> 16)) << 24) & 0xff000000);
						last_diff++;
					}
				}
			}
			last_color = *dst;
			last_diff = dst;
		}
		dst ++;
	}
}

/* https://en.wikipedia.org/wiki/Pixel-art_scaling_algorithms */

void
scale2x(const byte *src, byte *dst, int width, int height)
{
	/*
		EPX/Scale2×/AdvMAME2×

		x A x
		C P B -> 1 2
		x D x    3 4

		1=P; 2=P; 3=P; 4=P;
		IF C==A AND C!=D AND A!=B => 1=A
		IF A==B AND A!=C AND B!=D => 2=B
		IF D==C AND D!=B AND C!=A => 3=C
		IF B==D AND B!=A AND D!=C => 4=D
	*/
	{
		const byte *in_buff = src;
		byte *out_buff = dst;
		const byte *out_buff_full = dst + ((width * height) << 2);

		while (out_buff < out_buff_full)
		{
			int x;
			for (x = 0; x < width; x ++)
			{
				// copy one source byte to two destinatuion bytes
				*out_buff = *in_buff;
				out_buff ++;
				*out_buff = *in_buff;
				out_buff ++;

				// next source pixel
				in_buff ++;
			}
			// copy last line one more time
			CPU_Memcpy32(out_buff, out_buff - (width << 1), width << 1);
			out_buff += width << 1;
		}
	}

	{
		int y, h, w;
		h = height - 1;
		w = width - 1;
		for (y = 0; y < height; y ++)
		{
			int x;
			for (x = 0; x < width; x ++)
			{
				byte a, b, c, d, p;

				p = src[(width * (y    )) + (x    )];
				a = (y > 0) ? src[(width * (y - 1)) + (x    )] : p;
				b = (x < w) ? src[(width * (y    )) + (x + 1)] : p;
				c = (x > 0) ? src[(width * (y    )) + (x - 1)] : p;
				d = (y < h) ? src[(width * (y + 1)) + (x    )] : p;

				if ((c == a) && (c != d) && (a != b))
				{
					dst[(2 * width * ((y * 2)    )) + ((x * 2)    )] = a;
				}

				if ((a == b) && (a != c) && (b != d))
				{
					dst[(2 * width * ((y * 2)    )) + ((x * 2) + 1)] = b;
				}

				if ((d == c) && (d != b) && (c != a))
				{
					dst[(2 * width * ((y * 2) + 1)) + ((x * 2)    )] = c;
				}

				if ((b == d) && (b != a) && (d != c))
				{
					dst[(2 * width * ((y * 2) + 1)) + ((x * 2) + 1)] = d;
				}
			}
		}
	}
}

void
scale3x(const byte *src, byte *dst, int width, int height)
{
	/*
		Scale3×/AdvMAME3× and ScaleFX

		A B C    1 2 3
		D E F -> 4 5 6
		G H I    7 8 9


		1=E; 2=E; 3=E; 4=E; 5=E; 6=E; 7=E; 8=E; 9=E;
		IF D==B AND D!=H AND B!=F => 1=D
		IF (D==B AND D!=H AND B!=F AND E!=C) OR (B==F AND B!=D AND F!=H AND E!=A) => 2=B
		IF B==F AND B!=D AND F!=H => 3=F
		IF (H==D AND H!=F AND D!=B AND E!=A) OR (D==B AND D!=H AND B!=F AND E!=G) => 4=D
		5=E
		IF (B==F AND B!=D AND F!=H AND E!=I) OR (F==H AND F!=B AND H!=D AND E!=C) => 6=F
		IF H==D AND H!=F AND D!=B => 7=D
		IF (F==H AND F!=B AND H!=D AND E!=G) OR (H==D AND H!=F AND D!=B AND E!=I) => 8=H
		IF F==H AND F!=B AND H!=D => 9=F
	*/
	{
		const byte *in_buff = src;
		byte *out_buff = dst;
		const byte *out_buff_full = dst + ((width * height) * 9);

		while (out_buff < out_buff_full)
		{
			int x;
			for (x = 0; x < width; x ++)
			{
				// copy one source byte to two destinatuion bytes
				*out_buff = *in_buff;
				out_buff ++;
				*out_buff = *in_buff;
				out_buff ++;
				*out_buff = *in_buff;
				out_buff ++;

				// next source pixel
				in_buff ++;
			}
			// copy last line one more time
			CPU_Memcpy32(out_buff, out_buff - (width * 3), width * 3);
			out_buff += width * 3;
			// copy last line one more time
			CPU_Memcpy32(out_buff, out_buff - (width * 3), width * 3);
			out_buff += width * 3;
		}
	}

	{
		int y, z, w;
		z = height - 1;
		w = width - 1;
		for (y = 0; y < height; y ++)
		{
			int x;
			for (x = 0; x < width; x ++)
			{
				byte a, b, c, d, e, f, g, h, i;

				e = src[(width * y) + x];

				a = ((y > 0) && (x > 0)) ? src[(width * (y - 1)) + (x - 1)] : e;
				b = ((y > 0) && (x    )) ? src[(width * (y - 1)) + (x    )] : e;
				c = ((y > 0) && (x < w)) ? src[(width * (y - 1)) + (x + 1)] : e;

				d = (           (x > 0)) ? src[(width * (y    )) + (x - 1)] : e;
				f = (           (x < w)) ? src[(width * (y    )) + (x + 1)] : e;

				g = ((y < z) && (x > 0)) ? src[(width * (y + 1)) + (x - 1)] : e;
				h = ((y < z) && (x    )) ? src[(width * (y + 1)) + (x    )] : e;
				i = ((y < z) && (x < w)) ? src[(width * (y + 1)) + (x + 1)] : e;

				if ((d == b) && (d != h) && (b != f))
				{
					dst[(3 * width * ((y * 3)    )) + ((x * 3)    )] = d;
				}

				if (((d == b) && (d != h) && (b != f) && (e != c)) ||
					((b == f) && (b != d) && (f != h) && (e != a)))
				{
					dst[(3 * width * ((y * 3)    )) + ((x * 3) + 1)] = b;
				}

				if ((b == f) && (b != d) && (f != h))
				{
					dst[(3 * width * ((y * 3)    )) + ((x * 3) + 2)] = f;
				}

				if (((h == d) && (h != f) && (d != b) && (e != a)) ||
					((d == b) && (d != h) && (b != f) && (e != g)))
				{
					dst[(3 * width * ((y * 3) + 1)) + ((x * 3)    )] = d;
				}

				if (((b == f) && (b != d) && (f != h) && (e != i)) ||
					((f == h) && (f != b) && (h != d) && (e != c)))
				{
					dst[(3 * width * ((y * 3) + 1)) + ((x * 3) + 2)] = f;
				}

				if ((h == d) && (h != f) && (d != b))
				{
					dst[(3 * width * ((y * 3) + 2)) + ((x * 3)    )] = d;
				}

				if (((f == h) && (f != b) && (h != d) && (e != g)) ||
					((h == d) && (h != f) && (d != b) && (e != i)))
				{
					dst[(3 * width * ((y * 3) + 2)) + ((x * 3) + 1)] = h;
				}

				if ((f == h) && (f != b) && (h != d))
				{
					dst[(3 * width * ((y * 3) + 2)) + ((x * 3) + 2)] = f;
				}
			}
		}
	}
}

struct image_s *
R_LoadImage(const char *name, const char* namewe, const char *ext, imagetype_t type,
	qboolean r_retexturing, loadimage_t load_image)
{
	struct image_s	*image = NULL;

#ifdef PLATFORM_DC
	/* Extensionless requests (e.g. R_FindImage("sprites/f_flare0")) never
	 * match the pcx/wal/m8/m32 branches below, so on a cooked disc they
	 * always missed (PC resolves them via its retexturing branch, which
	 * keys off namewe regardless of ext). Try the cooked formats first;
	 * on failure fall through to the ext dispatch as before. */
	if (r_retexturing && (!ext || !ext[0]))
	{
		char pvr_name[MAX_QPATH];
		Q_strlcpy(pvr_name, namewe, sizeof(pvr_name));
		Q_strlcat(pvr_name, ".pvr", sizeof(pvr_name));
		image = LoadPVR(pvr_name, namewe, type);
		if (!image)
		{
			Q_strlcpy(pvr_name, namewe, sizeof(pvr_name));
			Q_strlcat(pvr_name, ".dt", sizeof(pvr_name));
			image = LoadDT(pvr_name, namewe, type);
		}
		if (image)
			return image;
	}
#endif

#ifdef PLATFORM_PC
	if (r_retexturing)
	{
		char dds_name[MAX_QPATH];
		Q_strlcpy(dds_name, namewe, sizeof(dds_name));
		Q_strlcat(dds_name, ".dds", sizeof(dds_name));
		image = LoadDDS(dds_name, namewe, type);
	}
#endif

	if (!image)
	{
		if (!strcmp(ext, "pcx"))
		{
			#ifdef PLATFORM_DC
			if (r_retexturing)
			{
				/* Disco cocinado: solo existe el .pvr. No caer al .pcx. */
				char pvr_name[MAX_QPATH];
				Q_strlcpy(pvr_name, namewe, sizeof(pvr_name));
				Q_strlcat(pvr_name, ".pvr", sizeof(pvr_name));
				image = LoadPVR(pvr_name, namewe, type);
				return image;
			}
			#endif

			byte *pic = NULL;
			byte *palette_rgb = NULL;
			unsigned *palette_rgba = NULL;
			int width = 0, height = 0, bitsPerPixel = 8;

			LoadPCX (namewe, &pic, &palette_rgb, &width, &height, &bitsPerPixel);
			if (!pic)
				return NULL;

			if (palette_rgb)
			{
				int k;
				palette_rgba = (unsigned *)Z_Malloc(1024);
				for (k = 0; k < 256; k++)
				{
					byte r = palette_rgb[k * 3 + 0];
					byte g = palette_rgb[k * 3 + 1];
					byte b = palette_rgb[k * 3 + 2];
					byte a = (k == 255) ? 0 : 255;
					((byte *)palette_rgba)[k * 4 + 0] = r;
					((byte *)palette_rgba)[k * 4 + 1] = g;
					((byte *)palette_rgba)[k * 4 + 2] = b;
					((byte *)palette_rgba)[k * 4 + 3] = a;
				}
				free(palette_rgb);
			}

			image = load_image(name, pic, palette_rgba,
				width, 0,
				height, 0,
				width * height, type, bitsPerPixel);

			if (palette_rgba) Z_Free(palette_rgba);
			free(pic);
		}
		else if (!strcmp(ext, "wal"))
		{
	#ifdef PLATFORM_DC
		if (r_retexturing)
		{
			/* Disco cocinado: solo existe el .pvr. No caer al .wal. */
			char pvr_name[MAX_QPATH];
			Q_strlcpy(pvr_name, namewe, sizeof(pvr_name));
			Q_strlcat(pvr_name, ".pvr", sizeof(pvr_name));
			image = LoadPVR(pvr_name, namewe, type);
			if (!image)
			{
				Q_strlcpy(pvr_name, namewe, sizeof(pvr_name));
				Q_strlcat(pvr_name, ".dt", sizeof(pvr_name));
				image = LoadDT(pvr_name, namewe, type);
			}
			return image;
		}
	#endif
			if (!image)
			{
				image = LoadWal(namewe, type, load_image);
			}
		}
		else if (!strcmp(ext, "m8"))
		{
			image = LoadM8(namewe, type, load_image);
		}
		else if (!strcmp(ext, "m32"))
		{
			image = LoadM32(namewe, type, load_image);
		}
	}

	return image;
}

struct image_s*
GetSkyImage(const char *skyname, const char* surfname, qboolean palettedtexture,
	findimage_t find_image)
{
	struct image_s	*image = NULL;
	char	pathname[MAX_QPATH];

	/* Quake 2 */
	Com_sprintf(pathname, sizeof(pathname), "env/%s%s.pcx",
			skyname, surfname);
	image = find_image(pathname, it_sky);

	/* Heretic 2 */
	if (!image)
	{
		Com_sprintf(pathname, sizeof(pathname), "pics/Skies/%s%s.m32",
			skyname, surfname);
		image = find_image(pathname, it_sky);
	}

	if (!image)
	{
		Com_sprintf(pathname, sizeof(pathname), "pics/Skies/%s%s.m8",
			skyname, surfname);
		image = find_image(pathname, it_sky);
	}

	return image;
}

struct image_s *
GetTexImage(const char *name, findimage_t find_image)
{
	struct image_s	*image = NULL;
	char	pathname[MAX_QPATH];

	if (!name || !name[0])
		return NULL;

	/* Quake 2 */
	Com_sprintf(pathname, sizeof(pathname), "textures/%s.wal", name);
	image = find_image(pathname, it_wall);

	/* Heretic 2 */
	if (!image)
	{
		Com_sprintf(pathname, sizeof(pathname), "textures/%s.m32", name);
		image = find_image(pathname, it_wall);
	}

	if (!image)
	{
		Com_sprintf(pathname, sizeof(pathname), "textures/%s.m8", name);
		image = find_image(pathname, it_wall);
	}

	/* Dedup fallback: textures relocated to textures/common/ by
	   `mkdc dedup --apply` (with the mcbsp texinfo rewrite covering
	   re-baked maps). Stale maps (raw .bsp bench/dev, pre-apply .mcbsp)
	   still reference the per-folder name: retry the shared copy so
	   they resolve without a re-bake. Already-common names skip this. */
	if (!image && strncmp(name, "common/", 7) != 0)
	{
		const char *slash = strrchr(name, '/');

		if (slash && slash[1])
		{
			char common[MAX_QPATH];

			Com_sprintf(common, sizeof(common), "common/%s", slash + 1);

			Com_sprintf(pathname, sizeof(pathname), "textures/%s.wal", common);
			image = find_image(pathname, it_wall);

			if (!image)
			{
				Com_sprintf(pathname, sizeof(pathname), "textures/%s.m32", common);
				image = find_image(pathname, it_wall);
			}

			if (!image)
			{
				Com_sprintf(pathname, sizeof(pathname), "textures/%s.m8", common);
				image = find_image(pathname, it_wall);
			}
		}
	}

	return image;
}

/*
 * Resolves an optional additive glow overlay for a texture. Given a base
 * name (e.g. "textures/wall01.wal" or a skin name), it appends "_glow" and
 * loads it through the same find_image path, so the format is decided by the
 * platform retexturing (DDS on PC, PVR/DT on Dreamcast). Returns NULL when
 * no glow texture exists. The soft renderer doesn't need glow, so this is a
 * no-op there.
 */
struct image_s *
GetGlowImage(const char *name, imagetype_t type, findimage_t find_image)
{
	char	glowname[MAX_QPATH];
	struct image_s *image = NULL;
	const char *dot;
	size_t	len;

	if (!name || !name[0])
	{
		return NULL;
	}

	/* Strip any extension so the "_glow" suffix lands on the stem. If we
	   appended to "textures/wall01.wal" we'd get "textures/wall01.wal_glow",
	   which R_FindImage's R_StripExt would collapse back to "textures/wall01"
	   and silently match the base wall texture instead of the glow one.
	   A ".wal" pseudo-extension is re-added so the loader dispatch
	   (R_LoadImage) recognizes the request: without it ext=="" matches no
	   format branch and the glow silently never loads. The platform then
	   resolves the real format (DDS on PC, PVR/DT on Dreamcast). */
	dot = strrchr(name, '.');
	len = dot ? (size_t)(dot - name) : strlen(name);
	if (len + sizeof("_glow.wal") > sizeof(glowname))
	{
		return NULL;
	}

	Q_strlcpy(glowname, name, sizeof(glowname));
	glowname[len] = '\0';
	Q_strlcat(glowname, "_glow.wal", sizeof(glowname));

	/* Glow allowlist (cook --glowlist): if the set is loaded and this
	 * query is absent, the twin is not on disc — skip both FS probes.
	 * Without the set (old discs) probe as always. */
	if (!R_GlowAllowed(glowname))
	{
		return NULL;
	}

	image = find_image(glowname, type);

	/* Dedup fallback, mirroring GetTexImage: a stale per-folder glow name
	   retries the textures/common/ shared copy. */
	if (!image)
	{
		const char *t = strstr(glowname, "textures/");
		const char *slash = strrchr(glowname, '/');

		if (t && slash && slash > t + 9 &&
		    strncmp(t + 9, "common/", 7) != 0)
		{
			char common[MAX_QPATH];

			Com_sprintf(common, sizeof(common), "textures/common/%s",
				    slash + 1);
			image = find_image(common, type);
		}
	}

	return image;
}

struct image_s *
R_FindPic(const char *name, findimage_t find_image)
{
	struct image_s	*image = NULL;

	if (!name || !name[0] || (unsigned char)name[0] < 32)
	{
		return NULL;
	}

#ifdef PLATFORM_DC
	// DC: Safety check for potentially corrupted string pointers from HUD
	// Check if name is within valid RAM range (0x8c000000 - 0x8dffffff)
	// or at least doesn't cause a crash on strlen
	if ((unsigned long)name < 0x8c000000 || (unsigned long)name > 0x8e000000)
	{
		return NULL;
	}
#endif

	if (strlen(name) >= MAX_QPATH)
	{
		return NULL;
	}

	if ((name[0] != '/') && (name[0] != '\\'))
	{
		char	pathname[MAX_QPATH];

		/* Quake 2 */
		Com_sprintf(pathname, sizeof(pathname), "pics/%s.pcx", name);
		image = find_image(pathname, it_pic);

		/* Heretic 2 */
		if (!image)
		{
			Com_sprintf(pathname, sizeof(pathname), "pics/misc/%s.m32", name);
			image = find_image(pathname, it_pic);
		}

		if (!image)
		{
			Com_sprintf(pathname, sizeof(pathname), "pics/misc/%s.m8", name);
			image = find_image(pathname, it_pic);
		}
	}
	else
	{
		image = find_image(name + 1, it_pic);
	}

	return image;
}

/*
=================
Mod_FloodFillSkin

Fill background pixels so mipmapping doesn't have haloes
=================
*/

typedef struct
{
	short x, y;
} floodfill_t;

/* must be a power of 2 */
#define FLOODFILL_FIFO_SIZE 0x1000
#define FLOODFILL_FIFO_MASK (FLOODFILL_FIFO_SIZE - 1)

#define FLOODFILL_STEP(off, dx, dy)	\
	{ \
		if (pos[off] == fillcolor) \
		{ \
			pos[off] = 255;	\
			fifo[inpt].x = x + (dx), fifo[inpt].y = y + (dy); \
			inpt = (inpt + 1) & FLOODFILL_FIFO_MASK; \
		} \
		else if (pos[off] != 255) \
		{ \
			fdc = pos[off];	\
		} \
	}

void
R_FloodFillSkin(byte *skin, int skinwidth, int skinheight, const uint32_t *table_8to24)
{
	byte fillcolor = *skin;
	static floodfill_t fifo[FLOODFILL_FIFO_SIZE];
	int inpt = 0, outpt = 0;
	int filledcolor = 0;
	int i;

	for (i = 0; i < 256; ++i)
	{
		if (((LittleLong(table_8to24[i]) >> 24) & 0xFF) == 255)
		{
			filledcolor = i;
			break;
		}
	}

	if ((fillcolor == filledcolor) || (fillcolor == 255))
	{
		return;
	}

	fifo[inpt].x = 0, fifo[inpt].y = 0;
	inpt = (inpt + 1) & FLOODFILL_FIFO_MASK;

	while (outpt != inpt)
	{
		int x = fifo[outpt].x, y = fifo[outpt].y;
		int fdc = filledcolor;
		byte *pos = &skin[x + skinwidth * y];

		outpt = (outpt + 1) & FLOODFILL_FIFO_MASK;

		if (x > 0)
		{
			FLOODFILL_STEP(-1, -1, 0);
		}

		if (x < skinwidth - 1)
		{
			FLOODFILL_STEP(1, 1, 0);
		}

		if (y > 0)
		{
			FLOODFILL_STEP(-skinwidth, 0, -1);
		}

		if (y < skinheight - 1)
		{
			FLOODFILL_STEP(skinwidth, 0, 1);
		}

		skin[x + skinwidth * y] = fdc;
	}
}

unsigned *
R_Convert8to32(const byte *data, size_t width, size_t height, const unsigned *table_8to24)
{
	unsigned *trans;
	size_t i, s;

	if (height == 0 || width > INT_MAX / sizeof(*trans) / height)
	{
		Com_Error(ERR_DROP, "%s: invalid dimensions", __func__);
		return NULL;
	}

	s = width * height;

	trans = malloc(s * sizeof(unsigned));
	if (!trans)
	{
		return NULL;
	}

	for (i = 0; i < s; i++)
	{
		byte p = data[i];
		trans[i] = table_8to24[p];

		if (p == 255)
		{
			if ((i > width) && (data[i - width] != 255))
			{
				p = data[i - width];
			}
			else if ((i < s - width) && (data[i + width] != 255))
			{
				p = data[i + width];
			}
			else if ((i > 0) && (data[i - 1] != 255))
			{
				p = data[i - 1];
			}
			else if ((i < s - 1) && (data[i + 1] != 255))
			{
				p = data[i + 1];
			}
			else
			{
				p = 0;
			}

			((byte *)&trans[i])[0] = ((byte *)&table_8to24[p])[0];
			((byte *)&trans[i])[1] = ((byte *)&table_8to24[p])[1];
			((byte *)&trans[i])[2] = ((byte *)&table_8to24[p])[2];
		}
	}

	return trans;
}
