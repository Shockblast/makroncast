/*
Copyright (C) 1997-2001 Id Software, Inc.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/

#include "header/local.h"
#include "../../../common/header/memory.h"

#define	MAX_RIMAGES	1024
static image_t		*r_images = NULL;
static int		numr_images;
static int		image_max = 0;

byte *vid_colormap_pre_r = NULL, *vid_colormap_pre_g = NULL, *vid_colormap_pre_b = NULL;
uint16_t *vid_colormap_combined = NULL; // [64][256] packed 15-bit RGB
byte *vid_intensity_table = NULL; // Scalar intensity per light grade
static void R_InitTextures (void);
void R_InitImages (void);


/*
===============
R_ImageList_f
===============
*/
void
R_ImageList_f (void)
{
	int		i, used, texels;
	image_t	*image;
	qboolean	freeup;

	Com_Printf("------------------\n");
	texels = 0;
	used = 0;

	for (i=0, image=r_images ; i<numr_images ; i++, image++)
	{
		char *in_use = "";

		if (image->registration_sequence == registration_sequence)
		{
			in_use = "*";
			used++;
		}

		if (image->registration_sequence <= 0)
			continue;
		texels += image->width*image->height;
		switch (image->type)
		{
		case it_skin:
			Com_Printf("M");
			break;
		case it_sprite:
			Com_Printf("S");
			break;
		case it_wall:
			Com_Printf("W");
			break;
		case it_pic:
			Com_Printf("P");
			break;
		default:
			Com_Printf(" ");
			break;
		}

		Com_Printf(" %3i %3i : %s (%dx%d) %s\n",
			image->asset_width, image->asset_height, image->name,
			image->width, image->height, in_use);
	}
	Com_Printf("Total texel count: %i\n", texels);
	freeup = R_ImageHasFreeSpace();
	Com_Printf("Used %d of %d images%s.\n", used, image_max, freeup ? ", has free space" : "");
}

//=======================================================

static image_t *
R_FindFreeImage (void)
{
	image_t		*image;
	int			i;

	// find a free image_t
	for (i=0, image=r_images ; i<numr_images ; i++,image++)
	{
		if (!image->registration_sequence)
		{
			break;
		}
	}

	if (i == numr_images)
	{
		if (numr_images == MAX_RIMAGES)
			Com_Error(ERR_DROP, "%s: Max images", __func__);
		numr_images++;
	}
	image = &r_images[i];

	return image;
}

static void
R_ImageShrink(const unsigned char* src, unsigned char *dst, int width, int realwidth, int height, int realheight)
{
	int x, y;
	float xstep, ystep;

	xstep = (float)width / realwidth;
	ystep = (float)height / realheight;

	for (y=0; y<realheight; y++)
	{
		for (x=0; x<realwidth; x++)
		{
			// inplace update
			dst[x + y * realwidth] = src[(int)(x * xstep)  + (int)(y * ystep) * width];
		}
	}
}

static void
R_RestoreMips(image_t *image, int min_mips)
{
	int i;

	for (i=min_mips; i<(NUM_MIPS-1); i++)
	{
		R_ImageShrink(image->pixels[i], image->pixels[i + 1],
			      image->width >> i, image->width >> (i + 1),
			      image->height >> i, image->height >> (i + 1));
	}
}

static size_t
R_GetImageMipsSize(size_t mip1_size)
{
	size_t full_size = 0;
	int i;

	for (i=0; i<NUM_MIPS; i++)
	{
		full_size += mip1_size >> (i * 2);
	}
	return full_size;
}

static void
R_RestoreImagePointers(image_t *image, int min_mips)
{
	int i;

	for (i=min_mips; i<NUM_MIPS-1; i++)
	{
		image->pixels[i + 1] = image->pixels[i] + (
			image->width * image->height / (1 << (i * 2)));
	}
	image->mip_levels = NUM_MIPS;
}

byte *
Get_BestImageSize(const image_t *image, int *req_width, int *req_height)
{
	int width, height, i;
	width = image->width;
	height = image->height;

	// return last mip before smaller image size
	for (i = 0; i < (image->mip_levels - 1); i++)
	{
		if (image->pixels[i] &&
		    ((width / 2) < *req_width ||
		    (height / 2) < *req_height))
		{
			*req_width = width;
			*req_height = height;
			return image->pixels[i];
		}

		width = width / 2;
		height = height / 2;
	}

	if (image->pixels[image->mip_levels - 1])
	{
		*req_width = image->width >> (image->mip_levels - 1);
		*req_height = image->height >> (image->mip_levels - 1);
		return image->pixels[image->mip_levels - 1];
	}
	else
	{
		*req_width = image->width;
		*req_height = image->height;
		return image->pixels[0];
	}
}

byte *d_16to8table = NULL; // 16 to 8 bit conversion table
byte *d_32768to8table = NULL; // 15 bit (RGB 555) to 8 bit conversion table (32KB)

void
R_Convert32To8bit(const unsigned char* pic_in, pixel_t* pic_out, size_t size,
	qboolean transparent)
{
	size_t i;

	if (!d_16to8table)
		return;

	for(i=0; i < size; i++)
	{
		if (pic_in[3] > 128 || !transparent)
		{
			unsigned int r, g, b, c;

			r = ( pic_in[0] >> 3 ) & 31;
			g = ( pic_in[1] >> 2 ) & 63;
			b = ( pic_in[2] >> 3 ) & 31;

			c = r | ( g << 5 ) | ( b << 11 );

			pic_out[i] = d_16to8table[c & 0xFFFF];
		}
		else
		{
			pic_out[i] = TRANSPARENT_COLOR;
		}

		pic_in += 4;
	}
}

/*
================
R_LoadPic

================
*/
static image_t *
R_LoadPic8(const char *name, const byte *pic, int width, int realwidth, int height, int realheight,
	size_t data_size, imagetype_t type)
{
	image_t	*image;
	size_t	size, full_size;

	size = width * height;

	/* data_size/size are unsigned */
	if (!pic || data_size == 0 || width <= 0 || height <= 0 || size == 0)
	{
		return NULL;
	}

	image = R_FindFreeImage();
	if (strlen(name) >= sizeof(image->name))
		Com_Error(ERR_DROP, "%s: '%s' is too long", __func__, name);
	Q_strlcpy(image->name, name, sizeof(image->name));
	image->registration_sequence = registration_sequence;

	image->width = width;
	image->height = height;
	image->asset_width = realwidth;
	image->asset_height = realheight;
	image->type = type;

	full_size = R_GetImageMipsSize(size);
	
	// Fix: Distinguish between UI (TAG_UI) and Level (TAG_TEXTURE)
	// This was present in makroncast_old and lost in refactor.
	/* type == it_pic ? TAG_UI : TAG_TEXTURE */
	
	if (type == it_pic)
		image->pixels[0] = Mem_AllocTagged(full_size, TAG_UI); // Persistent UI
	else
		image->pixels[0] = Hunk_Alloc(full_size); // Map Texture (Transient)

	if (!image->pixels[0])
	{
		Com_Error(ERR_FATAL, "%s: Can't allocate image.", __func__);
		// code never returns after ERR_FATAL
		return NULL;
	}

	// some file types can have more data in file than code needs
	if (data_size > full_size)
	{
		data_size = full_size;
	}

	image->transparent = false;
	Mem_Copy(image->pixels[0], pic, data_size);

	if (type != it_wall)
	{
		size_t i;

		for (i=0 ; i<size ; i++)
		{
			if (image->pixels[0][i] == TRANSPARENT_COLOR)
			{
				image->transparent = true;
				break;
			}
		}
	}

	// restore mips
	R_RestoreImagePointers(image, 0);

	if (full_size > data_size)
	{
		// looks short, restore everything from first image
		R_RestoreMips(image, 0);
	}

	return image;
}

static image_t *
R_LoadPic(const char *name, const byte *pic, unsigned *palette, int width, int realwidth, int height, int realheight,
	size_t data_size, imagetype_t type, int bits)
{
	if (!realwidth || !realheight)
	{
		realwidth = width;
		realheight = height;
	}

	if (data_size <= 0 || !width || !height)
	{
		return NULL;
	}

	/* Code used with HIColor calls */
	if (bits == 32)
	{
		image_t	*image = NULL;
		byte	*pic8;

		// Use TAG_TEMP for transient conversion buffers
		pic8 = Mem_AllocTagged(data_size, TAG_TEMP);
		if (!pic8)
		{
			Com_Error(ERR_FATAL, "%s: Can't allocate image from temp_island.", __func__);
			// code never returns after ERR_FATAL
			return NULL;
		}

		if (width != realwidth || height != realheight)
		{
			// temporary place for shrinked image
			byte* pic32 = NULL;
			// temporary image memory size
			int uploadwidth, uploadheight;

			if (type == it_pic)
			{
				uploadwidth = realwidth;
				uploadheight = realheight;

				// search next scale up
				while ((uploadwidth < width) && (uploadheight < height))
				{
					uploadwidth *= 2;
					uploadheight *= 2;
				}

				// one step back
				if ((uploadwidth > width) || (uploadheight > height))
				{
					uploadwidth /= 2;
					uploadheight /= 2;
				}
			}
			else
			{
				uploadwidth = realwidth;
				uploadheight = realheight;
			}

			// resize image
			pic32 = Mem_AllocTagged(uploadwidth * uploadheight * 4, TAG_TEMP);
			if (ResizeSTB(pic, width, height, pic32, uploadwidth, uploadheight))
			{
				R_Convert32To8bit(pic32, pic8, uploadwidth * uploadheight, type != it_wall);
				image = R_LoadPic8(name, pic8,
							uploadwidth, realwidth,
							uploadheight, realheight,
							uploadwidth * uploadheight, type);
			}
			else
			{
				R_Convert32To8bit(pic, pic8, data_size, type != it_wall);
				image = R_LoadPic8 (name, pic8,
						width, realwidth,
						height, realheight,
						data_size, type);
			}
			Z_Free(pic32);
		}
		else
		{
			R_Convert32To8bit(pic, pic8, data_size, type != it_wall);
			image = R_LoadPic8 (name, pic8,
				width, realwidth,
				height, realheight,
				data_size, type);
		}
		Z_Free(pic8);

		return image;
	}
	else
	/* used with WAL and 8bit textures */
	{
		if (r_scale8bittextures->value && type == it_pic)
		{
			byte *scaled = NULL;
			image_t	*image;

			scaled = Mem_AllocTagged(width * height * 4, TAG_TEMP);
			if (!scaled)
				return NULL;

			scale2x(pic, scaled, width, height);
			width *= 2;
			height *= 2;

			image = R_LoadPic8(name, scaled,
							width, realwidth,
							height, realheight,
							width * height, type);
			Z_Free(scaled);

			return image;
		}
		else if (sw_mipcap && sw_mipcap->value > 0 && type != it_pic && type != it_sprite)
		{
			// Implementation of "picmip" for software mode.
			// We reduce the texture before loading it to save RAM.
			int mip = (int)sw_mipcap->value;

			int new_width = width >> mip;
			int new_height = height >> mip;
			byte *scaled;
			image_t *image;
			int x, y;

			// Do not reduce too much
			if (new_width < 1) new_width = 1;
			if (new_height < 1) new_height = 1;

			// If reduction results in the same size (e.g. very small texture), load normally
			if (new_width == width && new_height == height)
			{
				return R_LoadPic8(name, pic, width, realwidth, height, realheight, data_size, type);
			}

			// Com_Printf("Applying mip reduction (level %d) to %s\n", mip, name);
			/* type == it_pic ? TAG_UI : TAG_TEXTURE */

			if (type == it_pic)
				scaled = Mem_AllocTagged(new_width * new_height, TAG_UI);
			else
				scaled = Hunk_Alloc(new_width * new_height);

			if (!scaled) return NULL;

			// Special Debug Mode: Solid Color (Average)
			if (mip >= 3)
			{
				unsigned int sum_r = 0, sum_g = 0, sum_b = 0;
				int total_pixels = width * height;
				int i;
				unsigned int *pal = (unsigned int *)d_8to24table;

				// Force 1x1
				new_width = 1;
				new_height = 1;
				
				// Calculate average color
				// Note: Stride optimization could be used for huge textures, but safety first.
				for (i = 0; i < total_pixels; i++)
				{
					unsigned int color = pal[pic[i]];
					sum_r += (color & 0xFF);
					sum_g += ((color >> 8) & 0xFF);
					sum_b += ((color >> 16) & 0xFF);
				}

				sum_r /= total_pixels;
				sum_g /= total_pixels;
				sum_b /= total_pixels;

				// Convert to RGB565 for lookup
				// R(5) | G(6) | B(5)
				int r5 = (sum_r >> 3) & 31;
				int g6 = (sum_g >> 2) & 63;
				int b5 = (sum_b >> 3) & 31;
				
				int c = r5 | (g6 << 5) | (b5 << 11);

				scaled[0] = d_16to8table[c & 0xFFFF];
			}
			else
			{
				// Downsampling simple (Nearest Neighbor)
				for (y = 0; y < new_height; y++)
				{
					for (x = 0; x < new_width; x++)
					{
						scaled[y * new_width + x] = pic[(y << mip) * width + (x << mip)];
					}
				}
			}

			// The treatment of the reduced image is different for skins and map textures.
			if (type == it_skin)
			{
				// For skins, we load the reduced texture (new_width) but inform the
				// engine of the original asset dimensions (realwidth). The model
				// renderer will use image->width (the reduced size) to scale UVs.
				image = R_LoadPic8(name, scaled, new_width, realwidth, new_height, realheight, new_width * new_height, type);
			}
			else
			{
				// For Maps and UIs, we lie about the size to maintain alignment,
				// or we trust Quake 2 to handle the scaled textcoords (it usually doesn't for World).
				// BUT in Software Renderer, poly drawing uses pixel coordinates directly from image->width.
				// If we reduce image->width, the texture repeats or stretches weirdly if untiled.
				// However, standard Q2 allows picmip. Let's send the reduced dimensions.
				image = R_LoadPic8(name, scaled, new_width, realwidth, new_height, realheight, new_width * new_height, type);
			}

			Z_Free(scaled);
			return image;
		}
		else
		{
			return R_LoadPic8 (name, pic,
				width, realwidth,
				height, realheight,
				data_size, type);
		}
	}
}

/*
 * Apply color light to texture pixel
 *
 * TODO: -22% fps lost
 */
pixel_t
R_ApplyLight(pixel_t pix, const light3_t light)
{
	light3_t light_masked;
	pixel_t i_r, i_g, i_b;
	byte b_r, b_g, b_b;
	int i_c;

	light_masked[0] = light[0] & LIGHTMASK;
	light_masked[1] = light[1] & LIGHTMASK;
	light_masked[2] = light[2] & LIGHTMASK;

	/* same light or colorlight == 0 */
	if (light_masked[0] == light_masked[1] && light_masked[0] == light_masked[2])
		return vid_colormap[pix + light_masked[0]];

	/* get index of color component of each component */
	i_r = vid_colormap[light_masked[0] + pix];
	i_g = vid_colormap[light_masked[1] + pix];
	i_b = vid_colormap[light_masked[2] + pix];

	/* get color component for each component */
	b_r = d_8to24table[i_r * 4 + 0];
	b_g = d_8to24table[i_g * 4 + 1];
	b_b = d_8to24table[i_b * 4 + 2];

	/* convert back to indexed color */
	b_r = ( b_r >> 3 ) & 31;
	b_g = ( b_g >> 2 ) & 63;
	b_b = ( b_b >> 3 ) & 31;

	i_c = b_r | ( b_g << 5 ) | ( b_b << 11 );

	return d_16to8table[i_c & 0xFFFF];
}

/*
===============
R_FindImage

Finds or loads the given image or NULL
===============
*/
image_t	*
R_FindImage(const char *originname, imagetype_t type)
{
	char namewe[256], name[256] = {0};
	const char* ext;
	image_t *image;
	size_t len;
	int i;

	if (!originname)
	{
		return NULL;
	}

	Q_strlcpy(name, originname, sizeof(name));

	/* just return white image if show lightmap only */
	if ((type == it_wall || type == it_skin) && r_lightmap->value)
	{
		return r_whitetexture_mip;
	}

	/* fix backslashes */
	Q_replacebackslash(name);

	ext = COM_FileExtension(name);
	if (!ext[0])
	{
		/* file has no extension */
		return NULL;
	}

	/* Remove the extension */
	len = (ext - name) - 1;
	if ((len < 1) || (len > sizeof(namewe) - 1))
	{
		Com_DPrintf("%s: Bad filename %s\n", __func__, name);
		return NULL;
	}

	Mem_Copy(namewe, name, len);
	namewe[len] = 0;

	// look for it
	for (i=0, image=r_images ; i<numr_images ; i++,image++)
	{
		if (!strcmp(name, image->name))
		{
			image->registration_sequence = registration_sequence;
			return image;
		}
	}

	//
	// load the pic from disk
	//
	image = (image_t *)R_LoadImage(name, namewe, ext, type,
		r_retexturing->value, (loadimage_t)R_LoadPic);

	if (!image && r_validation->value)
	{
		Com_Printf("%s: can't load %s\n", __func__, name);
	}

	return image;
}

/*
================
R_FreeUnusedImages

Any image that was not touched on this registration sequence
will be freed.
================
*/
void
R_FreeUnusedImages (void)
{
	int		i;
	image_t	*image;

	for (i=0, image=r_images ; i<numr_images ; i++, image++)
	{
		if (image->registration_sequence == registration_sequence)
		{
			continue; // used this sequence
		}
		if (!image->registration_sequence)
			continue; // free texture
		if (image->type == it_pic)
			continue; // don't free pics
		
		// Z_Free (image->pixels[0]); // No longer needed, island is cleared per map
		Mem_Zero(image, sizeof(*image));
	}
}

void
R_InitImages (void)
{
	unsigned char * table16to8;

	if (r_images)
		return;

	DC_Debug("%s: Allocating image and colormap tables from globals_island\n", __func__);
	
	/* All global tables go to ZONE because they persist across levels or are freed manually */
	r_images = Mem_AllocTagged(sizeof(image_t) * MAX_RIMAGES, TAG_RENDERER);
	vid_colormap_pre_r = Mem_AllocTagged(16384, TAG_RENDERER);
	vid_colormap_pre_g = Mem_AllocTagged(16384, TAG_RENDERER);
	vid_colormap_pre_b = Mem_AllocTagged(16384, TAG_RENDERER);
	vid_colormap_combined = Mem_AllocTagged(16384 * 2, TAG_RENDERER);
	vid_intensity_table = Mem_AllocTagged(64, TAG_RENDERER);
	
	if (!r_images || !vid_colormap_pre_r || !vid_colormap_combined || !vid_intensity_table)
		Sys_Error("R_InitImages: Failed to allocate global tables");

	Mem_Zero(r_images, sizeof(image_t) * MAX_RIMAGES);
	Mem_Zero(vid_colormap_pre_r, 16384);
	Mem_Zero(vid_colormap_pre_g, 16384);
	Mem_Zero(vid_colormap_pre_b, 16384);
	Mem_Zero(vid_colormap_combined, 16384 * 2);
	Mem_Zero(vid_intensity_table, 64);
	
	image_max = MAX_RIMAGES;
	registration_sequence = 1;

	if ( d_16to8table )
		d_16to8table = NULL;

	ri.FS_LoadFile("pics/16to8.dat", (void **)&table16to8);
	if ( !table16to8 )
	{
		DC_Debug("WARN: pics/16to8.dat not found!\n");
	}
	else
	{
		d_16to8table = Mem_AllocTagged(0x10000, TAG_RENDERER);
		if (!d_16to8table)
			Sys_Error("Couldn't allocate d_16to8table from renderer_island");
		Mem_Copy(d_16to8table, table16to8, 0x10000);
		ri.FS_FreeFile(table16to8);
	}

	if ( d_32768to8table )
		d_32768to8table = NULL;

	d_32768to8table = Mem_AllocTagged(32768, TAG_RENDERER);
	if (!d_32768to8table)
		Sys_Error("Couldn't allocate d_32768to8table from renderer_island");

	if (d_16to8table)
	{
		int i;
		for (i = 0; i < 32768; i++) {
			int r5 = i & 31;
			int g5 = (i >> 5) & 31;
			int b5 = (i >> 10) & 31;
			int g6 = (g5 << 1) | (g5 >> 4);
			int idx16 = r5 | (g6 << 5) | (b5 << 11);
			d_32768to8table[i] = d_16to8table[idx16];
		}
	}

	R_InitTextures ();
}

void
R_ClearImagesLocal (void)
{
	int i, j = 0;
	
	if (!r_images)
		R_InitImages();

	DC_Debug("%s: Filtering %d images to keep only PICS.\n", __func__, numr_images);
	
	for (i = 0; i < numr_images; i++)
	{
		if (r_images[i].type == it_pic)
		{
			if (i != j)
				Mem_Copy(&r_images[j], &r_images[i], sizeof(image_t));
			j++;
		}
	}
	
	numr_images = j;
	if (numr_images < MAX_RIMAGES)
		Mem_Zero(&r_images[numr_images], sizeof(image_t) * (MAX_RIMAGES - numr_images));
		
	DC_Debug("%s: Done. %d PICS preserved.\n", __func__, numr_images);
}

void
R_FreeAllImages (void)
{
	int		i;
	image_t	*image;

	for (i=0, image=r_images ; i<numr_images ; i++, image++)
	{
		if (!image->registration_sequence)
			continue; // free texture
		if (image->type == it_pic)
			continue; // don't free pics
		
		// Z_Free (image->pixels[0]); // Island cleared
		Mem_Zero(image, sizeof(*image));
	}
}

qboolean
R_ImageHasFreeSpace(void)
{
	int		i, used;
	image_t	*image;

	used = 0;

	for (i = 0, image = r_images; i < numr_images; i++, image++)
	{
		if (!image->name[0])
			continue;
		if (image->registration_sequence == registration_sequence)
		{
			used ++;
		}
	}

	if (image_max < used)
	{
		image_max = used;
	}

	// should same size of free slots as currently used
	return (numr_images + used) < MAX_RIMAGES;
}

static struct texture_buffer {
	image_t	image;
	byte	buffer[4096];
} r_notexture_buffer, r_whitetexture_buffer;

static void
R_InitNoTexture(void)
{
	int	m;

	// create a simple checkerboard texture for the default
	r_notexture_mip = &r_notexture_buffer.image;

	r_notexture_mip->width = r_notexture_mip->height = 16;
	r_notexture_mip->asset_width = r_notexture_mip->asset_height = 16;

	r_notexture_mip->pixels[0] = r_notexture_buffer.buffer;
	R_RestoreImagePointers(r_notexture_mip, 0);

	for (m=0 ; m<NUM_MIPS ; m++)
	{
		int		x, y;
		byte	*dest;

		dest = r_notexture_mip->pixels[m];
		for (y=0 ; y< (16>>m) ; y++)
			for (x=0 ; x< (16>>m) ; x++)
			{
				if (  (y< (8>>m) ) ^ (x< (8>>m) ) )

					*dest++ = d_16to8table[0x0000];
				else
					*dest++ = d_16to8table[0xFFFF];
			}
	}
}

static void
R_InitWhiteTexture(void)
{
	// create a simple white texture for the default
	r_whitetexture_mip = &r_whitetexture_buffer.image;

	r_whitetexture_mip->width = r_whitetexture_mip->height = 16;
	r_whitetexture_mip->asset_width = r_whitetexture_mip->asset_height = 16;

	r_whitetexture_mip->pixels[0] = r_whitetexture_buffer.buffer;
	R_RestoreImagePointers(r_whitetexture_mip, 0);

	Mem_Set(r_whitetexture_buffer.buffer, d_16to8table[0xFFFF],
		sizeof(r_whitetexture_buffer.buffer));
}

/*
==================
R_InitTextures
==================
*/
static void
R_InitTextures (void)
{
	R_InitNoTexture();
	/* empty white texture for r_lightmap = 1*/
	R_InitWhiteTexture();
}

/*
===============
R_ShutdownImages
===============
*/
void
R_ShutdownImages (void)
{
	int	i;
	image_t	*image;

	for (i=0, image=r_images ; i<numr_images ; i++, image++)
	{
		if (!image->registration_sequence)
			continue; // free texture

		// free it
		if (image->pixels[0])
			Z_Free(image->pixels[0]); // the other mip levels just follow

		Mem_Zero(image, sizeof(*image));
	}

	if (d_16to8table)
		Z_Free(d_16to8table);
	if (d_32768to8table)
		Z_Free(d_32768to8table);
}


void
R_InitLightingLUTs(void)
{
	int i;
	// vid_colormap tiene un tamaño de 64 grades * 256 indices = 16384
	for (i = 0; i < 16384; i++)
	{
		int pix_idx = vid_colormap[i];
		unsigned int color = ((unsigned int *)d_8to24table)[pix_idx];

		// Extraer componentes R,G,B del color de 32 bits (formato 0xAABBGGRR en Little Endian)
		int r = color & 0xFF;
		int g = (color >> 8) & 0xFF;
		int b = (color >> 16) & 0xFF;

		// Convert to 5-5-5 format offsets for our 32KB table (15-bit)
		// Table indexed as: R(5) | G(5)<<5 | B(5)<<10
		vid_colormap_pre_r[i] = (r >> 3) & 31;
		vid_colormap_pre_g[i] = (g >> 3) & 31;
		vid_colormap_pre_b[i] = (b >> 3) & 31;

		vid_colormap_combined[i] = vid_colormap_pre_r[i] |
		                           (vid_colormap_pre_g[i] << 5) |
		                           (vid_colormap_pre_b[i] << 10);
	}

	// Initialize the intensity table for the new ALU-based lighting
	// Grade 0 = Full Bright (255), Grade 63 = Dark (approx 0)
	for (i = 0; i < 64; i++)
	{
		int intensity = 255 - (i * 4);
		if (intensity < 0) intensity = 0;
		vid_intensity_table[i] = (byte)intensity;
	}
}

void
R_InitAlphaMap(void)
{
	// Keep alpha map logic or update it? 
	// For now, alpha map is used for transparency, it uses d_16to8table usually.
	// But let's leave it alone unless it's a performance issue. It's called once at startup.
	int i, j;
	unsigned int *pal = (unsigned int *)d_8to24table;

	if (!vid_alphamap || !d_16to8table)
	{
		Com_Printf("R_InitAlphaMap: vid_alphamap or d_16to8table not allocated!\n");
		return;
	}

	for (i = 0; i < 256; i++)
	{
		for (j = 0; j < 256; j++)
		{
			unsigned int c1 = pal[i]; // Row (2 parts) - Dominant color
			unsigned int c2 = pal[j]; // Col (1 part) - Minor color

			// Extract RGB (assuming 0xAABBGGRR as in R_InitLightingLUTs)
			int r1 = c1 & 0xFF;
			int g1 = (c1 >> 8) & 0xFF;
			int b1 = (c1 >> 16) & 0xFF;

			int r2 = c2 & 0xFF;
			int g2 = (c2 >> 8) & 0xFF;
			int b2 = (c2 >> 16) & 0xFF;

			// Blend: 66% c1, 33% c2
			int r = (2 * r1 + r2) / 3;
			int g = (2 * g1 + g2) / 3;
			int b = (2 * b1 + b2) / 3;

			// Convert to RGB565 for lookup
			int c = ((r >> 3) & 31) | 
					(((g >> 2) & 63) << 5) | 
					(((b >> 3) & 31) << 11);

			vid_alphamap[i * 256 + j] = d_16to8table[c];
		}
	}
	// DC_Debug("R_InitAlphaMap: Alpha map initialized.\n");
}
