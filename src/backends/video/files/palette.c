/*
 * Makroncast - palette.c
 * 
 * [Native Makroncast Module]
 * 
 * PVR-optimized palette management. 
 * Handles gamma Correction and conversion into ARGB1555/RGB565 formats.
 */

#include "r_shared.h"
#include "client.h"

/* Actual memory allocation for the palettes */

uint32_t *pal_base;
uint8_t *pal_gammatable;
uint32_t *pal_rgba;
uint16_t *pal_rgb565;
uint16_t *pal_argb1555;
uint32_t *pal_current_rgba;
uint8_t *pal_quant5;
qboolean pal_custom_active = false;

/**
 * Palette_Init
 * Loads the primary engine colormap/palette from disk, seeding pal_base.
 * Will replace `GetPCXPalette` currently in `pcx.c`.
 */
static void *AlignedAlloc32(size_t bytes)
{
	void *raw = Mem_IslandAlloc(globals_island, bytes + 31);
	return raw ? (void *)(((uintptr_t)raw + 31) & ~(uintptr_t)31) : NULL;
}

void Palette_Init(void)
{
	byte	*colormap = NULL;
	byte	*pal = NULL;
	int		i, bitsPerPixel;

	pal_base = AlignedAlloc32(256 * sizeof(uint32_t));
	pal_gammatable = AlignedAlloc32(256);
	pal_rgba = AlignedAlloc32(256 * sizeof(uint32_t));
	pal_rgb565 = AlignedAlloc32(256 * sizeof(uint16_t));
	pal_argb1555 = AlignedAlloc32(256 * sizeof(uint16_t));
	pal_current_rgba = AlignedAlloc32(256 * sizeof(uint32_t));
	pal_quant5 = AlignedAlloc32(256);

	if (!pal_base || !pal_gammatable || !pal_rgba || !pal_rgb565 ||
		!pal_argb1555 || !pal_current_rgba || !pal_quant5)
	{
		ri.Sys_Error(ERR_FATAL, "%s: Out of memory for palette arrays", __func__);
	}

	/* get the palette and colormap. (Using shared LoadPCX which must be in scope from ref_shared / pcx.c) */
	LoadPCX ("pics/colormap.pcx", &colormap, &pal, NULL, NULL, &bitsPerPixel);
	
	if (!colormap || !pal || bitsPerPixel != 8)
	{
		Com_Printf("WARNING: %s: Couldn't load pics/colormap.pcx, using default grayscale palette.\n", __func__);
		
		pal = Z_TagMalloc(768, TAG_RENDER_STATIC);
		if (pal) {
			for (i = 0; i < 256; i++) {
				pal[i*3+0] = i;
				pal[i*3+1] = i;
				pal[i*3+2] = i;
			}
		} else {
			ri.Sys_Error(ERR_FATAL, "%s: Out of memory for default palette", __func__);
		}
	}

	for (i=0 ; i<256 ; i++)
	{
		uint32_t v;
		int	r, g, b;

		r = pal[i*3+0];
		g = pal[i*3+1];
		b = pal[i*3+2];

		/* We construct it already as Native Endian 32-bit integer */
		v = (PAL_COLOR_MASK << PAL_SHIFT_A) | (r << PAL_SHIFT_R) | (g << PAL_SHIFT_G) | (b << PAL_SHIFT_B);
		pal_base[i] = LittleLong(v);
	}

	/* Index 255 is transparent in Quake 2 paletted textures */
	pal_base[255] &= LittleLong(0x00FFFFFF);

	if (colormap) {
		free(colormap);   /* allocated by PCX_Decode (malloc) */
		free(pal);        /* allocated by PCX_Decode (malloc) */
	} else if (pal) {
		Z_Free(pal);      /* allocated by fallback (Z_TagMalloc) */
	}
	
	/* Initialize format caches with a default gamma of 1.0f and 1.0f overbright */
	pal_custom_active = false;
	Palette_UpdateGamma(1.0f, 1.0f);
}


/**
 * Palette_BuildGammaTable
 * Calculates the lookup curve scaling for gamma, including overbright scale.
 * 
 * overbright_intensity should be 1.0f for normal rendering (GL), 
 * or the sw_overbrightbits value (usually 1.0 to 4.0) for Software.
 */
static void Palette_BuildGammaTable(float gamma_intensity, float overbright_intensity)
{
	int i;
	float g = gamma_intensity;
	float ob = overbright_intensity;
	
	/* Setup bounds */
	if (g < 0.5f) g = 0.5f;
	if (g > 3.0f) g = 3.0f;
	
	if (ob < 0.5f) ob = 0.5f;
	if (ob > 4.0f) ob = 4.0f;
	
	g = 1.0f / g;
	
	/* Build the Gamma Lookup Table (pal_gammatable) */
	for (i = 0; i < 256; i++)
	{
		float f = pow((i + 0.5f) / 255.5f, g) * 255.0f + 0.5f;
		f *= ob;
		
		if (f < 0.0f) f = 0.0f;
		if (f > 255.0f) f = 255.0f;
		
		pal_gammatable[i] = (uint8_t)f;
	}
}

/**
 * Palette_BuildRGBA
 * Builds the intermediate 32-bit gamma-corrected palette.
 */
static void Palette_BuildRGBA(void)
{
	int i;
	for (i = 0; i < 256; i++)
	{
		uint32_t base = pal_base[i];
		byte r, g, b, a;

		r = pal_gammatable[(base >> PAL_SHIFT_R) & PAL_COLOR_MASK];
		g = pal_gammatable[(base >> PAL_SHIFT_G) & PAL_COLOR_MASK];
		b = pal_gammatable[(base >> PAL_SHIFT_B) & PAL_COLOR_MASK];
		a = (base >> PAL_SHIFT_A) & PAL_COLOR_MASK;

		uint32_t v = (uint32_t)((a << PAL_SHIFT_A) | (b << PAL_SHIFT_B) | (g << PAL_SHIFT_G) | (r << PAL_SHIFT_R));
		pal_rgba[i] = v; // native endian
	}
}

/**
 * Palette_BuildRGB565
 * Transforms the final 32-bit palette into the PVR optimized 16-bit Opaque Cache.
 */
static void Palette_BuildRGB565(void)
{
	int i;
	
	for (i = 0; i < 256; i++)
	{
		uint32_t final = pal_current_rgba[i];
		byte r, g, b;
		
		r = (final >> PAL_SHIFT_R) & PAL_COLOR_MASK;
		g = (final >> PAL_SHIFT_G) & PAL_COLOR_MASK;
		b = (final >> PAL_SHIFT_B) & PAL_COLOR_MASK;
		
		/* Generate RGB565 (Opaque Textures) */
		int r5 = (r * 31 + 127) / 255;
		int g6 = (g * 63 + 127) / 255;
		int b5 = (b * 31 + 127) / 255;
		
		pal_rgb565[i] = (uint16_t)((r5 << 11) | (g6 << 5) | b5);
	}
}

/**
 * Palette_BuildARGB1555
 * Transforms the base 32-bit palette into the PVR optimized 16-bit Translucent Cache.
 */
static void Palette_BuildARGB1555(void)
{
	int i;
	
	for (i = 0; i < 256; i++)
	{
		uint32_t final = pal_current_rgba[i];
		byte r, g, b, a;
		
		r = (final >> PAL_SHIFT_R) & PAL_COLOR_MASK;
		g = (final >> PAL_SHIFT_G) & PAL_COLOR_MASK;
		b = (final >> PAL_SHIFT_B) & PAL_COLOR_MASK;
		a = (final >> PAL_SHIFT_A) & PAL_COLOR_MASK;
		
		/* Generate ARGB1555 (Translucent Textures) */
		int r5 = (r * 31 + 127) / 255;
		int g5 = (g * 31 + 127) / 255;
		int b5 = (b * 31 + 127) / 255;
		int a1 = (a > 128) ? 1 : 0;
		
		if (i == 255) { a1 = 0; } // Forced transparency on index 255
		
		pal_argb1555[i] = (uint16_t)((a1 << 15) | (r5 << 10) | (g5 << 5) | b5);
	}
}

/**
 * Palette_UpdateGamma
 * Recalculates the gamma lookup table (pal_gammatable) scaling and then 
 * reconstructs the AOT format caches (pal_rgb565, pal_argb1555) using it.
 * Replaces RI_UpdateGamma (ref_gl) and R_GammaCorrectAndSetPalette (ref_soft).
 */
void Palette_UpdateGamma(float gamma_intensity, float overbright_intensity)
{
	int i;

	Palette_BuildGammaTable(gamma_intensity, overbright_intensity);

	/* Precompute 8-bit to 5-bit quantization LUT for lightmap packing */
	for (i = 0; i < 256; i++)
		pal_quant5[i] = (i * 31 + 127) / 255;

	Palette_BuildRGBA();
	if (!pal_custom_active) {
		memcpy(pal_current_rgba, pal_rgba, 256 * sizeof(uint32_t));
	}
	Palette_Sync16();
}

/**
 * Palette_Sync16
 * Synchronizes the 16-bit LUTs with the current pal_current_rgba.
 */
#include "../../bridge_gfx.h"

void Palette_Sync16(void)
{
	Palette_BuildRGB565();
	Palette_BuildARGB1555();
	
	/* Notify hardware of the new 32-bit palette */
	Bridge_GFX_SetPalette(pal_current_rgba);
}

/**
 * Palette_SetCurrent
 * Sets a custom palette as the active one, applying current gamma.
 */
void Palette_SetCurrent(const byte *pal, int step)
{
	if (!pal) {
		Palette_RestoreStandard();
		return;
	}
	
	Palette_Copy(pal, step, (byte *)pal_current_rgba, 4);
	
	/* Index 255 is transparent by convention in Quake 2 */
	pal_current_rgba[255] &= LittleLong(0x00FFFFFF);
	
	Palette_ApplyGamma((byte *)pal_current_rgba, 4);
	
	/* Synchronize 16-bit LUTs */
	Palette_Sync16();

	pal_custom_active = true;
}

/**
 * Palette_RestoreStandard
 * Resets the active palette to follow the standard game palette.
 */
void Palette_RestoreStandard(void)
{
	memcpy(pal_current_rgba, pal_rgba, 256 * sizeof(uint32_t));
	
	/* Synchronize 16-bit LUTs */
	Palette_Sync16();

	pal_custom_active = false;
}

/**
 * Palette_FindDarkest
 * Scans a palette to find the index with the lowest sum of R+G+B.
 * Useful for software dither / alpha mapping.
 * step: 3 for RGB, 4 for RGBA.
 */
int Palette_FindDarkest(const byte *pal, int step)
{
	int i, min_idx = 0;
	int min_val = 255 * 3;

	if (!pal) return 0;

	for (i = 0; i < 256; i++)
	{
		int v = pal[i * step + 0] + pal[i * step + 1] + pal[i * step + 2];
		if (v < min_val)
		{
			min_val = v;
			min_idx = i;
		}
	}
	return min_idx;
}

/**
 * Palette_GetRGB
 * Extracts RGB components for a given index from the standard pal_base.
 */
void Palette_GetRGB(int index, byte *r, byte *g, byte *b)
{
	uint32_t base = pal_base[index & 255];
	*r = (base >> PAL_SHIFT_R) & PAL_COLOR_MASK;
	*g = (base >> PAL_SHIFT_G) & PAL_COLOR_MASK;
	*b = (base >> PAL_SHIFT_B) & PAL_COLOR_MASK;
}

/**
 * Palette_LoadStandard
 * Populates a buffer with the standard palette RGB(A) values.
 * out_step: 3 for RGB, 4 for RGBA.
 */
void Palette_LoadStandard(byte *out, int out_step)
{
	int i;
	if (!out) return;

	for (i = 0; i < 256; i++)
	{
		uint32_t base = pal_base[i];
		out[i * out_step + 0] = (base >> PAL_SHIFT_R) & PAL_COLOR_MASK;
		out[i * out_step + 1] = (base >> PAL_SHIFT_G) & PAL_COLOR_MASK;
		out[i * out_step + 2] = (base >> PAL_SHIFT_B) & PAL_COLOR_MASK;
		if (out_step == 4) {
			out[i * out_step + 3] = (i == 255) ? 0 : PAL_COLOR_MASK;
		}
	}
}

/**
 * Palette_Copy
 * Copies palette data between buffers with potentially different channel steps.
 */
void Palette_Copy(const byte *in, int in_step, byte *out, int out_step)
{
	int i;
	if (!in || !out) return;

	for (i = 0; i < 256; i++)
	{
		out[i * out_step + 0] = in[i * in_step + 0];
		out[i * out_step + 1] = in[i * in_step + 1];
		out[i * out_step + 2] = in[i * in_step + 2];
		if (out_step == 4) {
			out[i * out_step + 3] = (in_step == 4) ? in[i * 4 + 3] : 255;
		}
	}
}

/**
 * Palette_ApplyGamma
 * Applies current pal_gammatable to an RGB(A) buffer.
 */
void Palette_ApplyGamma(byte *pal, int step)
{
	int i;
	if (!pal) return;

	for (i = 0; i < 256; i++)
	{
		pal[i * step + 0] = pal_gammatable[pal[i * step + 0]];
		pal[i * step + 1] = pal_gammatable[pal[i * step + 1]];
		pal[i * step + 2] = pal_gammatable[pal[i * step + 2]];
	}
}

/**
 * Palette_FindBestMatch
 * Finds the index in pal_base that is closest to the given RGB color.
 */
int Palette_FindBestMatch(int r, int g, int b)
{
	int i;
	int best_idx = 0;
	int best_dist = 0x7FFFFFFF;

	for (i = 0; i < 256; i++)
	{
		uint32_t color = pal_base[i];
		int dr = r - ((color >> PAL_SHIFT_R) & PAL_COLOR_MASK);
		int dg = g - ((color >> PAL_SHIFT_G) & PAL_COLOR_MASK);
		int db = b - ((color >> PAL_SHIFT_B) & PAL_COLOR_MASK);
		int dist = dr*dr + dg*dg + db*db;

		if (dist < best_dist)
		{
			best_dist = dist;
			best_idx = i;
			if (dist == 0) break;
		}
	}
	return best_idx;
}
