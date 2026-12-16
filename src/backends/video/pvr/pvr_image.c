/*
 * Makroncast - pvr_image.c
 *
 * Texture upload to VRAM for the PVR renderer, plus palette RAM.
 *
 * - VQ textures (world/most): the .pvr blob after the PVRT header IS the VRAM
 *   layout (codebook first, then twiddled indices); pvr_txr_load copies it
 *   verbatim. No GLdc two-step compressed upload.
 * - RGBA sources: packed to RGB565 (opaque) / ARGB4444 (alpha) non-twiddled.
 * - Palette RAM: four 256-entry banks (ARGB1555 for full-speed filtering);
 *   Quake's fixed palette + its variants map onto them.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

image_t *pvr_bound_texture = NULL;

/* r_notexture / r_particletexture are defined once in refresh/r_particle.c
 * (shared with the GL renderer). */

/*
 * Create the renderer-owned generated textures via the shared
 * R_InitParticleTexture (***particle*** + ***r_notexture***). The particle
 * RGBA source uploads through R_LoadPic -> PVR_UploadTexture; it_sprite
 * carries alpha (see R_LoadPic below), so the radial falloff survives as
 * ARGB4444.
 */
void PVR_InitRendererImages(void)
{
	/* Shared brightness tables (r_light.c): cvars are registered by now
	 * (R_RegisterPVR runs first in R_Init). r_intensity is ignored on
	 * PVR except the live vertex boost, so only the minlight table is
	 * built here. */
	R_BuildMinlightTable();
	R_InitParticleTexture();
	R_InitDlightTexture();
}

struct image_s *
R_RegisterSkin(const char *name)
{
	return R_FindImage(name, it_skin);
}

/*
 * Any image not touched on this registration sequence gets its VRAM released
 * (image_t slots themselves are managed by r_image.c R_FreeUnusedImages).
 */
void
R_RendererFreeUnusedImages(void)
{
	int i;
	image_t *image;

	if (r_notexture)
		r_notexture->registration_sequence = registration_sequence;
	if (r_particletexture)
		r_particletexture->registration_sequence = registration_sequence;
	if (r_dlighttexture)
		r_dlighttexture->registration_sequence = registration_sequence;
	PVR_LM_PinImages();

	for (i = 0, image = r_images; i < numr_images; i++, image++) {
		if (image->registration_sequence == registration_sequence)
			continue;                 /* used this sequence */
		if (!image->registration_sequence)
			continue;                 /* free image_t slot */
		if (image->type == it_pic)
			continue;                 /* don't free pics */
		PVR_FreeTexture(image);
	}
}

/*
 * PVR_VramAllocStalePurge
 *
 * Texture-VRAM alloc with one stale-purge retry. During a map change the
 * previous map's textures are still resident (R_EndRegistration frees them
 * only AFTER the new map finishes loading), so peak usage is old+new and a
 * heavy map (power2: ~5.4MB of a ~5.6MB texture heap) OOMs the next load
 * even though the old textures are about to die. On failure, purge the VRAM
 * of images the current registration hasn't touched (exactly what
 * R_EndRegistration would free -- same function, idempotent) and retry once.
 * Mid-game there is nothing stale, so the purge is a no-op and behavior is
 * unchanged (callers keep their graceful NULL-texture fallback).
 */
void *
PVR_VramAllocStalePurge(unsigned bytes)
{
	void *vram = PVR_VramAlloc(bytes);

	if (!vram) {
		Com_DPrintf("PVR: alloc failed, purging stale textures and retrying\n");
		R_RendererFreeUnusedImages();
		vram = PVR_VramAlloc(bytes);
	}
	return vram;
}

void R_FreeAllImages(void)
{
	/* image_t slots are managed by r_image.c; PVR VRAM is freed per-texture. */
}

void R_ClearMapBuffers(void)
{
	/* no software/lightmap-map buffers in the PVR renderer */
}

/* Screen readback is not available on the PVR (no framebuffer read); the
 * screenshot path gets an empty image. */
void R_GetScreenPixels(byte *buffer, int w, int h)
{
	(void)buffer; (void)w; (void)h;
}

/*
 * R_SubdivideSurface moved to refresh/r_warp.c (shared with GL): it builds
 * the warped glpoly_t chain for SURF_DRAWTURB surfaces during map load. The
 * PVR emits that chain warped in pvr_warp.c.
 */

void PVR_PaletteInit(void)
{
	pvr_set_pal_format(PVR_PAL_ARGB1555);
	PVR_PaletteResetCustom();
}

/* Custom-palette bank cache (banks 1..3): source tables pre-gamma in
 * PAL_SHIFT layout, so a gamma change just reprograms from these. */
static uint32_t pvr_custom_src[PVR_PAL_BANK_CUSTOM_MAX][PVR_PAL_ENTRIES];
static int pvr_custom_used = 0;

static void PVR_PaletteProgramCustom(int bank, const uint32_t *src256)
{
	uint32_t base = (uint32_t)bank * PVR_PAL_ENTRIES;
	int i;

	for (i = 0; i < PVR_PAL_ENTRIES; i++) {
		uint32_t e = src256[i];
		uint32_t r = pal_gammatable[(e >> PAL_SHIFT_R) & PAL_COLOR_MASK] >> PVR_PAL_CHAN_SHIFT;
		uint32_t g = pal_gammatable[(e >> PAL_SHIFT_G) & PAL_COLOR_MASK] >> PVR_PAL_CHAN_SHIFT;
		uint32_t b = pal_gammatable[(e >> PAL_SHIFT_B) & PAL_COLOR_MASK] >> PVR_PAL_CHAN_SHIFT;
		uint32_t a = (((e >> PAL_SHIFT_A) & PAL_COLOR_MASK) >= PVR_PAL_ALPHA_THRESH) ? 1u : 0u;
		pvr_set_pal_entry(base + i, (a << PVR_PAL_A_SHIFT) | (r << PVR_PAL_R_SHIFT) | (g << PVR_PAL_G_SHIFT) | b);
	}
}

int PVR_PaletteFindOrAllocCustom(const uint32_t *table256)
{
	int i, bank;

	if (!table256)
		return -1;

	for (i = 0; i < pvr_custom_used; i++) {
		if (!memcmp(pvr_custom_src[i], table256,
			    PVR_PAL_ENTRIES * sizeof(uint32_t)))
			return PVR_PAL_BANK_CUSTOM_BASE + i;
	}

	if (pvr_custom_used >= PVR_PAL_BANK_CUSTOM_MAX)
		return -1;

	memcpy(pvr_custom_src[pvr_custom_used], table256,
	       PVR_PAL_ENTRIES * sizeof(uint32_t));
	bank = PVR_PAL_BANK_CUSTOM_BASE + pvr_custom_used;
	PVR_PaletteProgramCustom(bank, table256);
	pvr_custom_used++;

	return bank;
}

void PVR_PaletteRefreshCustom(void)
{
	int i;

	for (i = 0; i < pvr_custom_used; i++)
		PVR_PaletteProgramCustom(PVR_PAL_BANK_CUSTOM_BASE + i,
					 pvr_custom_src[i]);
}

void PVR_PaletteResetCustom(void)
{
	pvr_custom_used = 0;
}

void PVR_PaletteSetBank(int bank, const uint32_t *rgba256)
{
	const byte *src = (const byte *)rgba256;
	uint32_t base = (uint32_t)bank * PVR_PAL_ENTRIES;
	int i;

	for (i = 0; i < PVR_PAL_ENTRIES; i++, src += 4) {
		uint32_t a = (src[3] >= PVR_PAL_ALPHA_THRESH) ? 1u : 0u;
		uint32_t r = src[0] >> PVR_PAL_CHAN_SHIFT;
		uint32_t g = src[1] >> PVR_PAL_CHAN_SHIFT;
		uint32_t b = src[2] >> PVR_PAL_CHAN_SHIFT;
		pvr_set_pal_entry(base + i, (a << PVR_PAL_A_SHIFT) | (r << PVR_PAL_R_SHIFT) | (g << PVR_PAL_G_SHIFT) | b);
	}
}

/*
 * Upload a VQ blob (codebook + twiddled indices, exactly as it appears in the
 * .pvr file after the header) straight to VRAM. fmt_16bpp selects the color
 * format bits of PVR_TXRFMT_* (ARGB1555 / RGB565 / ARGB4444). vq_size is the
 * exact blob size from the file (codebook entries vary for small-VQ).
 */
void PVR_UploadTextureVQ(image_t *img, const void *vq_data, size_t vq_size,
			 uint32_t fmt_16bpp, int w, int h)
{
	void *vram;

	if (!vq_data || !img || vq_size == 0)
		return;

	if (img->pvr_vram)
	{
		PVR_VramFree(img->pvr_vram);
		img->pvr_vram = NULL;
	}

	vram = PVR_VramAllocStalePurge((unsigned)vq_size);
	if (!vram) {
		Com_Printf("PVR: out of VRAM for %s (%dx%d, %zu bytes)\n",
			   img->name, w, h, vq_size);
#ifdef PLATFORM_DC
		Com_RequestLogFlush();
#endif
		img->pvr_fmt = 0;
		img->vram_bytes = 0;
		return;
	}

	pvr_txr_load(vq_data, (pvr_ptr_t)vram, vq_size);
	img->pvr_vram = vram;
	img->vram_bytes = PVR_VRAM_ROUND(vq_size);   /* match tracker rounding */
	img->pvr_fmt = PVR_TXRFMT_VQ_ENABLE | PVR_TXRFMT_TWIDDLED | fmt_16bpp;
}

/*
 * Upload raw stride (linear) 16bpp data to VRAM, twiddling on upload so the
 * texture supports REPEAT tiling like the VQ path (world water/glass UVs run
 * >1). pvr_txr_load_ex twiddles 16bpp in place; the header gets TWIDDLED.
 * Twiddle needs POT dims (the cook forces POTxPOT); NPOT input falls back to
 * linear NONTWIDDLED (CLAMP-only, no tiling) rather than uploading garbage.
 * No mip chain (LINEAR).
 */
void PVR_UploadTextureRawStride(image_t *img, const void *raw_data,
				size_t raw_size, uint32_t fmt_16bpp,
				int w, int h)
{
	void *vram;

	if (!raw_data || !img || raw_size == 0)
		return;

	if (img->pvr_vram)
	{
		PVR_VramFree(img->pvr_vram);
		img->pvr_vram = NULL;
	}

	vram = PVR_VramAllocStalePurge((unsigned)raw_size);
	if (!vram) {
		Com_Printf("PVR: out of VRAM for %s (%dx%d, %zu bytes raw)\n",
			   img->name, w, h, raw_size);
#ifdef PLATFORM_DC
		Com_RequestLogFlush();
#endif
		img->pvr_fmt = 0;
		img->vram_bytes = 0;
		return;
	}

	if (w > 0 && h > 0 && (w & (w - 1)) == 0 && (h & (h - 1)) == 0) {
		pvr_txr_load_ex(raw_data, (pvr_ptr_t)vram,
				(uint32_t)w, (uint32_t)h, PVR_TXRLOAD_16BPP);
		img->pvr_vram = vram;
		img->vram_bytes = PVR_VRAM_ROUND(raw_size);
		img->pvr_fmt = PVR_TXRFMT_TWIDDLED | fmt_16bpp;
	} else {
		pvr_txr_load(raw_data, (pvr_ptr_t)vram, raw_size);
		img->pvr_vram = vram;
		img->vram_bytes = PVR_VRAM_ROUND(raw_size);
		img->pvr_fmt = PVR_TXRFMT_NONTWIDDLED | fmt_16bpp;
	}
}

static void PVR_PackRGB565(const byte *src, uint16_t *dst, size_t pixels)
{
	size_t i;
	for (i = 0; i < pixels; i++, src += 4) {
		dst[i] = PVR_PackRGB565Pixel(src[0], src[1], src[2]);
	}
}

static void PVR_PackARGB4444(const byte *src, uint16_t *dst, size_t pixels)
{
	size_t i;
	for (i = 0; i < pixels; i++, src += 4) {
		uint16_t r = src[0] >> PVR_NIBBLE_SHIFT;
		uint16_t g = src[1] >> PVR_NIBBLE_SHIFT;
		uint16_t b = src[2] >> PVR_NIBBLE_SHIFT;
		uint16_t a = src[3] >> PVR_NIBBLE_SHIFT;
		dst[i] = (uint16_t)((a << PVR_A4_SHIFT) | (r << PVR_R4_SHIFT) | (g << PVR_G4_SHIFT) | b);
	}
}

/*
 * Upload 32-bit RGBA source packed to 16bpp (non-twiddled). World textures in
 * F0 should take the VQ path; this covers UI/pics and non-VQ assets.
 * Brightness is gamma only: r_intensity is ignored on PVR (it lives only
 * in the vertex-light path, PVR_LightVertex). Indexed uploads skip this:
 * their palette bank already carries gamma via pal_current_rgba.
 */
void PVR_UploadTexture(image_t *img, const void *rgba, int w, int h, int has_alpha)
{
	size_t pixels = (size_t)w * (size_t)h;
	size_t size = pixels * 2;
	const byte *src = (const byte *)rgba;
	byte *tmp = NULL;
	uint16_t *buf;
	void *vram;

	if (!rgba || !img)
		return;

	/* Brightness pass over a temp copy (never mutates the caller's pixels:
	 * R_LoadPic sources are reused). Alpha channel untouched. If the temp
	 * alloc fails, fall back to uploading the source as-is. */
	tmp = (byte *)Z_Malloc(pixels * 4);
	if (tmp)
	{
		size_t k;
		const byte *s = src;
		(void)has_alpha; /* r_intensity ignored on PVR: gamma only */
		for (k = 0; k < pixels; k++)
		{
			int r = s[0], g = s[1], b = s[2];
			tmp[k * 4 + 0] = pal_gammatable[r];
			tmp[k * 4 + 1] = pal_gammatable[g];
			tmp[k * 4 + 2] = pal_gammatable[b];
			tmp[k * 4 + 3] = s[3];
			s += 4;
		}
		src = tmp;
	}

	buf = (uint16_t *)Z_Malloc(size);
	if (!buf)
	{
		if (tmp)
			Z_Free(tmp);
		return;
	}

	if (has_alpha)
		PVR_PackARGB4444(src, buf, pixels);
	else
		PVR_PackRGB565(src, buf, pixels);

	if (tmp)
		Z_Free(tmp);

	if (img->pvr_vram)
	{
		PVR_VramFree(img->pvr_vram);
		img->pvr_vram = NULL;
	}

	vram = PVR_VramAllocStalePurge((unsigned)size);
	if (!vram) {
		Com_Printf("PVR: out of VRAM for %s (%dx%d)\n", img->name, w, h);
#ifdef PLATFORM_DC
		Com_RequestLogFlush();
#endif
		Z_Free(buf);
		img->pvr_fmt = 0;
		img->vram_bytes = 0;
		return;
	}

	pvr_txr_load(buf, (pvr_ptr_t)vram, size);
	Z_Free(buf);

	img->pvr_vram = vram;
	img->vram_bytes = PVR_VRAM_ROUND(size);
	img->pvr_fmt = (has_alpha ? PVR_TXRFMT_ARGB4444 : PVR_TXRFMT_RGB565)
		       | PVR_TXRFMT_NONTWIDDLED;
}

void PVR_FreeTexture(image_t *img)
{
	if (img->pvr_vram) {
		PVR_VramFree(img->pvr_vram);
		img->pvr_vram = NULL;
	}
	img->vram_bytes = 0;
	img->pvr_fmt = 0;
	if (pvr_bound_texture == img)
		pvr_bound_texture = NULL;
}

/*
 * Upload 8bpp palette indices straight to VRAM as a paletted texture -- HALF
 * the VRAM of a 16bpp upload. pvr_txr_load_ex twiddles during the upload
 * (paletted textures are always twiddled on the PVR). palbank selects one of
 * the 4 PVR palette banks (STD/FBRIGHT/CONCHARS/NOBRIGHT); index 255's entry
 * carries the transparency (alpha 0) set by PVR_PaletteSetBank.
 */
void PVR_UploadTextureIndexed(image_t *img, const byte *indices, int w, int h,
			      int palbank)
{
	size_t size = (size_t)w * (size_t)h;
	void *vram;

	if (!indices || !img)
		return;

	if (img->pvr_vram)
	{
		PVR_VramFree(img->pvr_vram);
		img->pvr_vram = NULL;
	}

	vram = PVR_VramAllocStalePurge((unsigned)size);
	if (!vram) {
		Com_Printf("PVR: out of VRAM for %s (%dx%d, paletted)\n",
			   img->name, w, h);
#ifdef PLATFORM_DC
		Com_RequestLogFlush();
#endif
		img->pvr_fmt = 0;
		img->vram_bytes = 0;
		return;
	}

	pvr_txr_load_ex(indices, (pvr_ptr_t)vram, w, h, PVR_TXRLOAD_8BPP);
	img->pvr_vram = vram;
	img->vram_bytes = PVR_VRAM_ROUND(size);
	img->pvr_fmt = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_8BPP_PAL(palbank);
}

void PVR_BindTexture(image_t *img)
{
	pvr_bound_texture = img;
}

/*--------------------------------------------------------------------------
 * R_LoadPicBridge / R_LoadPic -- the renderer-side texture loader that
 * r_image.c's R_FindImage dispatches to (the GL build provides these in
 * gl_image.c). Reused by loader.c for every non-VQ texture (UI pics, sprites,
 * WAL fallback). VQ world textures take the LoadPVR path (textures/pvr.c).
 *------------------------------------------------------------------------*/
image_t *R_LoadPicBridge(const char *name, imagetype_t type)
{
	image_t *image;
	char namewe[MAX_QPATH];
	const char *ext;

	ext = COM_FileExtension(name);
	Q_strlcpy(namewe, name, sizeof(namewe));
	if (ext[0])
		namewe[ext - name - 1] = 0;

	image = R_LoadImage(name, namewe, ext, type, r_retexturing->value,
			    (loadimage_t)R_LoadPic);
	if (!image)
		return NULL;

	image->registration_sequence = registration_sequence;
	return image;
}

image_t *R_LoadPic(const char *name, byte *pic, uint32_t *palette, int width,
		   int realwidth, int height, int realheight, size_t data_size,
		   imagetype_t type, int bits)
{
	image_t *image;
	int i, palbank;
	qboolean want_indexed;
	const char *fallback_reason;
	const unsigned *table;
	unsigned *trans;

	(void)realwidth; (void)realheight; (void)data_size;

	/* find the image slot we were working on in R_LoadPic */
	for (i = 0, image = r_images; i < numr_images; i++, image++) {
		if (!image->name[0])
			continue;
		if (!strcmp(image->name, name))
			break;
	}

	if (i == numr_images) {
		for (i = 0, image = r_images; i < numr_images; i++, image++) {
			if (!image->name[0])
				break;
		}
		if (i == numr_images) {
			if (numr_images == MAX_RIMAGES)
				Com_Error(ERR_DROP, "R_LoadPic: MAX_RIMAGES exceeded");
			numr_images++;
		}
		image = &r_images[i];
		Mem_Zero(image, sizeof(*image));
	}

	Q_strlcpy(image->name, name, sizeof(image->name));
	image->type = type;
	image->width = width;
	image->height = height;
	image->registration_sequence = registration_sequence; /* GL parity */
	image->upload_width = width;
	image->upload_height = height;
	image->asset_width = width;
	image->asset_height = height;
	image->scale_u = 1.0f;
	image->scale_v = 1.0f;
	image->sl = image->tl = 0.0f;
	image->sh = image->th = 1.0f;

	if (bits == 8 && pic) {
		/* r_palettedtextures gate (PVR conditions, GLdc keeps its own in
		 * gl_image.c): 0 forces the software 8->32 expansion below;
		 * -1 (auto) and >0 behave the same here -- indexed subject to
		 * the hardware guards. VQ world textures never reach this
		 * (LoadPVR path); this covers UI/pics and WAL fallback.
		 * Guards: POT dims (paletted is always twiddled, stride is
		 * incompatible per KOS). Standard palette goes to BANK_STD;
		 * a custom local palette takes a BANK_CUSTOM slot (1..3,
		 * exact-match cache, gamma reprogrammed with the rest) and
		 * only expands when the 3 slots are full. fmt/paletted are
		 * tagged so imagelist shows PAL vs expanded (FMT_RAW). */
		want_indexed = (!r_palettedtexture ||
				r_palettedtexture->value != 0);
		fallback_reason = NULL;
		palbank = PVR_PAL_BANK_STD;
		if (want_indexed)
		{
			if (width <= 0 || height <= 0 ||
			    (width & (width - 1)) != 0 ||
			    (height & (height - 1)) != 0)
			{
				want_indexed = false;
				fallback_reason = "NPOT";
			}
			else if (palette && (!pal_base ||
				   memcmp(palette, pal_base,
					  256 * sizeof(uint32_t)) != 0))
			{
				if (!pal_base)
				{
					want_indexed = false;
					fallback_reason = "no base palette";
				}
				else
				{
					palbank = PVR_PaletteFindOrAllocCustom(palette);
					if (palbank < 0)
					{
						want_indexed = false;
						fallback_reason = "custom palette (banks full)";
					}
				}
			}
		}
		if (!want_indexed && !fallback_reason)
		{
			fallback_reason = "r_palettedtextures=0";
		}
		if (want_indexed)
		{
			PVR_UploadTextureIndexed(image, pic, width, height,
						 palbank);
			image->fmt = FMT_PAL;
			image->paletted = true;
		}
		else
		{
			/* Software expansion: 8bpp indices -> 32bpp RGBA
			 * (R_Convert8to32 handles the 255 fringe fill), then
			 * the regular 16bpp pack (gamma baked, needs
			 * vid_restart like the GL fallback). */
			table = palette ?
				(const unsigned *)palette :
				(const unsigned *)pal_base;
			trans = NULL;
			if (table)
			{
				trans = R_Convert8to32(pic, (size_t)width,
						(size_t)height, table);
			}
			if (trans)
			{
				PVR_UploadTexture(image, (byte *)trans,
						width, height,
						(type == it_pic ||
						 type == it_sprite));
				free(trans);
				image->fmt = FMT_RAW;
			}
			image->paletted = false;
			Com_DPrintf("R_LoadPic: %s expanded (%s)\n",
				    name, fallback_reason ? fallback_reason : "?");
		}
	} else if (pic) {
		/* it_pic and it_sprite both carry alpha (UI pics, SP2 skins and
		 * the shared ***particle*** texture); everything else uploads
		 * opaque RGB565. */
		PVR_UploadTexture(image, pic, width, height,
				(type == it_pic || type == it_sprite));
	}

	/* SP2 skins always carry transparency (PCX index 255 / RGBA alpha);
	 * the sprite pass reads this to route opaque entities with alpha
	 * skins through blending instead of the OP list (black quad). A
	 * fully-opaque skin mislabeled here renders identically via TR. */
	if (type == it_sprite)
		image->transparent = true;

	return image;
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */