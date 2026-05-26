/*
 * Makroncast - sw_lut.c
 * 
 * Software Render Color Matching and Lighting Lookup Tables (LUTs).
 * 
 * This module manages:
 * - Dynamic selection between 16-bit RGB565 and 15-bit RGB555 lookups.
 * - Runtime RAM optimization for Dreamcast by freeing temporary 16-bit tables.
 * - Centralized generation of lighting gradients and alpha transparency tables.
 */

#include "header/local.h"

byte *vid_colormap_pre_r = NULL;
byte *vid_colormap_pre_g = NULL;
byte *vid_colormap_pre_b = NULL;
byte *vid_colormap_pre_g6 = NULL;   /* 6-bit green for RGB565 PC/quality=1 path */
uint16_t *vid_colormap_combined = NULL;
byte *vid_intensity_table = NULL;

byte *d_16to8table = NULL;
byte *d_32768to8table = NULL;

static byte *tables_block = NULL;

static void
R_Generate16to8Table (byte *table)
{
	int c;
	Com_Printf("SW: pics/16to8.dat not found. Generating lookup table dynamically...\n");

	for (c = 0; c < 65536; c++)
	{
		int r5 = c & 31;
		int g6 = (c >> 5) & 63;
		int b5 = (c >> 11) & 31;

		int r8 = (r5 << 3) | (r5 >> 2);
		int g8 = (g6 << 2) | (g6 >> 4);
		int b8 = (b5 << 3) | (b5 >> 2);

		int best_index = 0;
		int min_dist = 999999;
		int p;

		for (p = 0; p < 256; p++)
		{
			uint32_t pal_color = pal_base[p];
			int pr = (pal_color >> PAL_SHIFT_R) & PAL_COLOR_MASK;
			int pg = (pal_color >> PAL_SHIFT_G) & PAL_COLOR_MASK;
			int pb = (pal_color >> PAL_SHIFT_B) & PAL_COLOR_MASK;

			int dr = r8 - pr;
			int dg = g8 - pg;
			int db = b8 - pb;
			int dist = dr*dr + dg*dg + db*db;

			if (dist < min_dist)
			{
				min_dist = dist;
				best_index = p;
			}
		}
		table[c] = best_index;
	}
}

/*
==================
R_InitLUTs
==================
 */
void
R_InitLUTs (void)
{
	unsigned char *table16to8 = NULL;
	size_t pre_size = 81920;
	size_t combined_size = 81920 * 2;
	size_t intensity_size = 256;
	/* pre_size * 4: r5, g5, b5 (15-bit) + g6 (16-bit RGB565 PC path) */
	size_t tables_size = (pre_size * 4) + combined_size + intensity_size;

	/* Allocate combined colormap table blocks */
	tables_block = Mem_AllocTagged(tables_size, TAG_RENDERER);
	if (!tables_block)
		Sys_Error("R_InitLUTs: Failed to allocate colormap tables block");
	Mem_Zero(tables_block, tables_size);

	vid_colormap_pre_r = tables_block;
	vid_colormap_pre_g = vid_colormap_pre_r + pre_size;
	vid_colormap_pre_b = vid_colormap_pre_g + pre_size;
	vid_colormap_pre_g6 = vid_colormap_pre_b + pre_size;   /* 6-bit green for RGB565 */
	vid_colormap_combined = (uint16_t *)(vid_colormap_pre_g6 + pre_size);
	vid_intensity_table = (byte *)(vid_colormap_combined) + combined_size;

	/* Reset active LUT pointers */
	d_16to8table = NULL;
	d_32768to8table = NULL;

	if (sw_lighting_quality->value == 1)
	{
		/* ------------------ PC/Yamagi 16-bit Quality Path ------------------ */
		ri.FS_LoadFile("pics/16to8.dat", (void **)&table16to8);
		
		d_16to8table = Mem_AllocTagged(0x10000, TAG_RENDERER);
		if (!d_16to8table)
			Sys_Error("R_InitLUTs: Couldn't allocate d_16to8table");

		if (table16to8)
		{
			Mem_Copy(d_16to8table, table16to8, 0x10000);
			ri.FS_FreeFile(table16to8);
			Com_Printf("SW: Initialized 16-bit RGB565 quality lighting LUT (64KB) from file.\n");
		}
		else
		{
			R_Generate16to8Table(d_16to8table);
			Com_Printf("SW: Initialized 16-bit RGB565 quality lighting LUT (64KB) dynamically.\n");
		}
	}
	else
	{
		/* ------------------ Dreamcast 15-bit Optimized Path ------------------ */
		/* Load 16-bit table into temporary TAG_TEMP memory for math conversion */
		ri.FS_LoadFile("pics/16to8.dat", (void **)&table16to8);
		
		qboolean allocated_temp = false;
		if (!table16to8)
		{
			table16to8 = Mem_AllocTagged(0x10000, TAG_TEMP);
			if (!table16to8)
				Sys_Error("R_InitLUTs: Couldn't allocate temporary 16to8 table");
			R_Generate16to8Table(table16to8);
			allocated_temp = true;
		}

		d_32768to8table = Mem_AllocTagged(32768, TAG_RENDERER);
		if (!d_32768to8table)
			Sys_Error("R_InitLUTs: Couldn't allocate d_32768to8table");

		/* Mathematically build the 15-bit RGB555 table from the 16-bit RGB565 table */
		int i;
		for (i = 0; i < 32768; i++) {
			int r5 = i & 31;
			int g5 = (i >> 5) & 31;
			int b5 = (i >> 10) & 31;
			int g6 = (g5 << 1) | (g5 >> 4);
			int idx16 = r5 | (g6 << 5) | (b5 << 11);
			d_32768to8table[i] = table16to8[idx16];
		}

		/* Free the temporary 64 KB table immediately to reclaim Dreamcast RAM */
		if (allocated_temp)
		{
			Z_Free(table16to8);
			Com_Printf("SW: Initialized 15-bit RGB555 optimized lighting LUT (32KB) dynamically.\n");
		}
		else
		{
			ri.FS_FreeFile(table16to8);
			Com_Printf("SW: Initialized 15-bit RGB555 optimized lighting LUT (32KB) from file. Freed 64KB temporary RAM.\n");
		}
	}

	R_InitLightingLUTs();
	R_InitAlphaMap();
}

/*
==================
R_FreeLUTs
==================
*/
void
R_FreeLUTs (void)
{
	if (tables_block)
	{
		Z_Free(tables_block);
		tables_block = NULL;
		vid_colormap_pre_r = NULL;
		vid_colormap_pre_g = NULL;
		vid_colormap_pre_b = NULL;
		vid_colormap_pre_g6 = NULL;
		vid_colormap_combined = NULL;
		vid_intensity_table = NULL;
	}

	if (d_16to8table)
	{
		Z_Free(d_16to8table);
		d_16to8table = NULL;
	}

	if (d_32768to8table)
	{
		Z_Free(d_32768to8table);
		d_32768to8table = NULL;
	}
}

/*
==================
R_InitLightingLUTs
==================
*/
void
R_InitLightingLUTs(void)
{
	int i;
	int max_i = VID_GRADES * 256; /* 64 * 256 = 16384 */

	for (i = 0; i < max_i; i++)
	{
		int pix_idx = i;
		uint32_t color = pal_base[vid_colormap[pix_idx]];

		vid_colormap_pre_r[i] = (color >> PAL_SHIFT_R) & PAL_COLOR_MASK;
		vid_colormap_pre_g[i] = (color >> PAL_SHIFT_G) & PAL_COLOR_MASK;
		vid_colormap_pre_b[i] = (color >> PAL_SHIFT_B) & PAL_COLOR_MASK;

		/* 6-bit green for RGB565 PC/quality=1 path (before 5-bit reduction) */
		vid_colormap_pre_g6[i] = vid_colormap_pre_g[i] >> 2;

		/* Convert to 5-bit for 15-bit indexing */
		vid_colormap_pre_r[i] >>= 3;
		vid_colormap_pre_g[i] >>= 3;
		vid_colormap_pre_b[i] >>= 3;

		vid_colormap_combined[i] = vid_colormap_pre_r[i] |
		                           (vid_colormap_pre_g[i] << 5) |
		                           (vid_colormap_pre_b[i] << 10);
	}

	for (i = 0; i < 256; i++)
	{
		int intensity = 255 - i;
		if (intensity < 0) intensity = 0;
		vid_intensity_table[i] = (byte)intensity;
	}
}

/*
==================
R_InitAlphaMap
==================
*/
void
R_InitAlphaMap(void)
{
	int i, j;

	/* Dynamic safety check depending on active LUT */
	byte *table = d_16to8table ? d_16to8table : d_32768to8table;

	if (!vid_alphamap || !table)
	{
		Com_Printf("R_InitAlphaMap: vid_alphamap or active LUT not allocated!\n");
		return;
	}

	for (i = 0; i < 256; i++)
	{
		for (j = 0; j < 256; j++)
		{
			uint32_t c1 = pal_base[i];
			uint32_t c2 = pal_base[j];

			int r1 = (c1 >> PAL_SHIFT_R) & PAL_COLOR_MASK;
			int g1 = (c1 >> PAL_SHIFT_G) & PAL_COLOR_MASK;
			int b1 = (c1 >> PAL_SHIFT_B) & PAL_COLOR_MASK;

			int r2 = (c2 >> PAL_SHIFT_R) & PAL_COLOR_MASK;
			int g2 = (c2 >> PAL_SHIFT_G) & PAL_COLOR_MASK;
			int b2 = (c2 >> PAL_SHIFT_B) & PAL_COLOR_MASK;

			/* Blend: 66% c1, 33% c2 */
			int r = (2 * r1 + r2) / 3;
			int g = (2 * g1 + g2) / 3;
			int b = (2 * b1 + b2) / 3;

			if (d_32768to8table)
			{
				/* 15-bit ARGB1555 conversion */
				int c = ((r >> 3) & 31) | 
				        (((g >> 3) & 31) << 5) | 
				        (((b >> 3) & 31) << 10);
				vid_alphamap[i * 256 + j] = d_32768to8table[c];
			}
			else
			{
				/* 16-bit RGB565 conversion */
				int c = ((r >> 3) & 31) | 
				        (((g >> 2) & 63) << 5) | 
				        (((b >> 3) & 31) << 11);
				vid_alphamap[i * 256 + j] = d_16to8table[c];
			}
		}
	}
}
