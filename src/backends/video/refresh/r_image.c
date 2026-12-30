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
 * Texture handling
 *
 * =======================================================================
 */

/*
 * Makroncast - r_image.c
 * 
 * [Unified Image & Texture Resource Manager]
 * 
 * This module centralizes the management of all image_t resources,
 * ensuring visual consistency and memory efficiency across both 
 * OpenGL and Software renderers.
 */

#include "r_shared.h"
#include "../../metrics/metrics_load.h"

image_t *r_images = NULL;
int numr_images = 0;

/* Named zone region for the image array (mem-tree). Tracked here
   because the array lives in the managed heap, which has no other naming. */
static mem_region_t r_images_region = NULL;

/* Monotonic counter bumped whenever the image array is torn down and
   re-created (vid_restart). Models use it to detect stale texinfo image
   pointers and re-resolve them from the raw BSP. */
static int r_image_generation = 0;

int R_GetImageGeneration(void)
{
	return r_image_generation;
}
int registration_sequence = 1;

/*
 * R_InitImages
 * 
 * Allocates the global image array. 
 * Shared between GL and Soft renderers.
 */
void R_InitImages(void)
{
	if (r_images)
		return;

	Com_DPrintf("R_InitImages: Initializing unified resource manager (%d slots)\n", MAX_RIMAGES);
	
	size_t alloc_size = sizeof(image_t) * MAX_RIMAGES;
	
	r_images = (image_t *)Mem_AllocTagged(alloc_size, TAG_RENDERER);
	
	if (!r_images) {
		Com_Error(ERR_FATAL, "R_InitImages: Out of memory allocating %zu bytes", alloc_size);
		return;
	}

	Mem_Zero(r_images, alloc_size);

	r_images_region = MEM_ZoneRegionTrack("images", r_images, alloc_size,
		TAG_RENDERER);

	numr_images = 0;
	registration_sequence = 1;
}

/* Forward: defined with the MRU cache below; R_ShutdownImages must
 * invalidate it before freeing the array it points into. */
static void FindImage_CacheInvalidate(void);

/*
 * R_ShutdownImages
 * 
 * Cleans up the global image array.
 */
void R_ShutdownImages(void)
{
	/* The MRU cache holds raw image_t* into the array being freed. A
	 * menu-only vid_restart never bumps registration_sequence (no map
	 * load: R_BeginRegistration never runs), so without invalidation
	 * the next R_FindImage scores a stale hit -- same hash, same
	 * sequence, name check reading freed heap -- and returns the
	 * dangling slot (dead pvr_vram / stale texnum). The menu then draws
	 * black. Gameplay survived only because R_BeginRegistration bumped
	 * the sequence and masked the stale hits. Clear unconditionally
	 * (before the NULL guard) so no path can rebuild the array with a
	 * stale cache. */
	FindImage_CacheInvalidate();

	if (!r_images)
		return;

	Com_Printf("R_ShutdownImages: Releasing unified resource manager\n");

	MEM_ZoneRegionUntrack(r_images_region);
	r_images_region = NULL;

	/* Makroncast: Actually free the array to avoid leaks on vid_restart */
	Z_Free(r_images);
	
	r_images = NULL;
	numr_images = 0;
	r_image_generation++;
}

/*
 * Glow allowlist (cook --glowlist -> textures/glow.list).
 *
 * Pre-baked set of "<dir>/<stem>_glow.wal" query strings (one per line,
 * sorted, "glowlist v1" magic first). GetGlowImage consults it before
 * touching FS: a name absent from the set has no twin on disc, so the
 * per-texinfo/per-skin GD-ROM probes are skipped. Missing/unreadable file
 * (old discs) = legacy probing (always allowed); a valid but empty file
 * means "no glows on disc" (always denied). Loaded once per session into
 * the zone (session lifetime, ~15 KB); never freed.
 */
#define GLOWLIST_PATH "textures/glow.list"
#define GLOWLIST_MAGIC "glowlist v1"

static char *r_glow_buf;
static char **r_glow_idx;
static int r_glow_n;
static qboolean r_glow_tried;

static int
R_GlowCompare(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static void
R_GlowLoad(void)
{
	byte *raw;
	int raw_size;
	int i, n;
	char *dst;
	char *line;
	char *end;

	r_glow_tried = true;
	raw = NULL;
	raw_size = FS_LoadFile(GLOWLIST_PATH, (void **)&raw);

	if (!raw || (raw_size <= 0))
	{
		return; /* old disc: legacy probing */
	}

	if (((size_t)raw_size < sizeof(GLOWLIST_MAGIC)) ||
		memcmp(raw, GLOWLIST_MAGIC, sizeof(GLOWLIST_MAGIC) - 1) != 0)
	{
		FS_FreeFile(raw);
		return;
	}

	/* Own zone copy: the FS buffer is freed below. */
	dst = (char *)Mem_AllocTagged((size_t)raw_size + 1, TAG_RENDERER);
	if (!dst)
	{
		FS_FreeFile(raw);
		return;
	}

	memcpy(dst, raw, (size_t)raw_size);
	dst[raw_size] = '\0';
	FS_FreeFile(raw);

	/* Count lines to size the index (magic line included). */
	n = 0;
	for (i = 0; i < raw_size; i++)
	{
		if (dst[i] == '\n')
		{
			n++;
		}
	}

	/* At least the slot array address: 0 entries + non-NULL idx =
	 * valid empty set (deny all), NULL idx = legacy probing. */
	r_glow_idx = (char **)Mem_AllocTagged(
		(size_t)(n + 1) * sizeof(char *), TAG_RENDERER);
	if (!r_glow_idx)
	{
		Z_Free(dst);
		return;
	}

	/* Skip the magic line, NUL-split the rest (\r-tolerant). */
	line = strchr(dst, '\n');
	line = line ? line + 1 : dst + raw_size;
	r_glow_n = 0;
	while (*line)
	{
		end = strchr(line, '\n');
		if (end)
		{
			*end = '\0';
		}

		i = (int)strlen(line);
		if ((i > 0) && (line[i - 1] == '\r'))
		{
			line[i - 1] = '\0';
			i--;
		}

		if (i > 0)
		{
			r_glow_idx[r_glow_n++] = line;
		}

		if (!end)
		{
			break;
		}
		line = end + 1;
	}

	qsort(r_glow_idx, (size_t)r_glow_n, sizeof(char *), R_GlowCompare);
	r_glow_buf = dst;
}

qboolean
R_GlowAllowed(const char *glowname)
{
	char key[MAX_QPATH];
	const char *nk;
	char *hit;

	if (!r_glow_tried)
	{
		R_GlowLoad();
	}

	if (!r_glow_idx)
	{
		return true; /* legacy probing */
	}

	/* Canonicalize like a cooked file path: collapse "\" / "/" / ".." and
	 * lowercase. MD2 skins may encode cross-folder paths such as
	 * "models/monsters/tank/../ctank/skin.pcx"; glow.list stores the
	 * canonical "models/monsters/ctank/..." key. */
	COM_NormalizePath(glowname, key, sizeof(key), true);

	nk = key;
	hit = (char *)bsearch(&nk, r_glow_idx, (size_t)r_glow_n,
		sizeof(char *), R_GlowCompare);
	return hit != NULL;
}

/*
 * R_FindFreeImage
 * 
 * Returns a pointer to an unused image_t slot.
 */
image_t *R_FindFreeImage(void)
{
	image_t *image;
	int i;

	for (i = 0, image = r_images; i < numr_images; i++, image++)
	{
		if (!image->registration_sequence)
			break;
	}

	if (i == numr_images)
	{
		if (numr_images == MAX_RIMAGES)
			Com_Error(ERR_DROP, "R_FindFreeImage: MAX_RIMAGES exceeded");
		numr_images++;
	}

	image = &r_images[i];
	Mem_Zero(image, sizeof(*image));

	return image;
}

/*
 * R_FindImage
 * 
 * Unified entry point to find or load an image.
 */
static void
R_StripExt(const char *in, char *out, size_t outsize)
{
	const char *dot = strrchr(in, '.');
	size_t len = dot ? (size_t)(dot - in) : strlen(in);
	if (len >= outsize)
		len = outsize - 1;
	CPU_Memcpy32(out, in, len);
	out[len] = '\0';
}

/* MRU cache for R_FindImage (HUD/status pics resolve by name every
 * frame; the scan is linear over all slots with strip+strcmp per slot).
 * Direct-mapped by djb2(lookup_name). Hits verify by name so slot
 * reuse/wipe can never return a stale image; misses fall through. */
#define FINDIMAGE_CACHE_BITS 6
#define FINDIMAGE_CACHE_SIZE (1u << FINDIMAGE_CACHE_BITS)

typedef struct {
	uint32_t hash;
	imagetype_t type;
	image_t *image;   /* never NULL: misses are not cached */
	int sequence;
} findimage_cache_t;

static findimage_cache_t r_findimage_cache[FINDIMAGE_CACHE_SIZE];

static uint32_t
FindImage_Hash(const char *s)
{
	uint32_t h = 5381u;
	int c;

	while ((c = *s++) != 0)
		h = h * 33u + (uint32_t)c;
	return h;
}

static void
FindImage_CacheFill(const char *lookup_name, imagetype_t type, image_t *image)
{
	uint32_t h = FindImage_Hash(lookup_name);
	findimage_cache_t *slot =
		&r_findimage_cache[h & (FINDIMAGE_CACHE_SIZE - 1)];

	slot->hash = h;
	slot->type = type;
	slot->image = image;
	slot->sequence = registration_sequence;
}

static void
FindImage_CacheInvalidate(void)
{
	Mem_Zero(r_findimage_cache, sizeof(r_findimage_cache));
}

image_t *R_FindImage(const char *name, imagetype_t type)
{
	char clean_name[MAX_QPATH];
	char lookup_name[MAX_QPATH];
	char extant_name[MAX_QPATH];
	image_t *image;
	findimage_cache_t *slot;
	uint32_t h;
	int i;
#if ENABLE_METRICS
	int mload_t0;
#endif

	if (!name || !name[0])
		return NULL;

	/* Canonicalize relative/dot segments before hashing/lookup so stock
	 * MD2 cross-folder skins ("models/monsters/tank/../ctank/skin.pcx")
	 * share one identity and match cooked/PAK names, not a literal "../"
	 * alias that only happens to open on POSIX/KOS loose files. */
	COM_NormalizePath(name, clean_name, sizeof(clean_name), false);
	R_StripExt(clean_name, lookup_name, sizeof(lookup_name));

	/* Cache hit? Registration-gated (sequence 0 = pre-registration,
	 * cache stays off) and name-verified against slot reuse/wipe. */
	h = FindImage_Hash(lookup_name);
	slot = &r_findimage_cache[h & (FINDIMAGE_CACHE_SIZE - 1)];

	if (registration_sequence != 0 && slot->hash == h &&
	    slot->sequence == registration_sequence && slot->type == type)
	{
		/* NOTE: only positive results are cached. A NULL (miss) is
		 * never stored: callers like R_SetSky probe several
		 * extensions that strip to the same key, and a cached miss
		 * from the first attempt would block the later one that
		 * succeeds. */
		image = slot->image;
		if (image)
		{
			R_StripExt(image->name, extant_name, sizeof(extant_name));
			if (image->name[0] && !strcmp(lookup_name, extant_name))
			{
				image->registration_sequence = registration_sequence;
				return image;
			}
		}
	}

	/* 1. Search in the existing list (extension-agnostic) */
	Metrics_AccumulateCount("R_ImgScan", 1);
	for (i = 0, image = r_images; i < numr_images; i++, image++)
	{
		if (!image->name[0])
			continue;
		R_StripExt(image->name, extant_name, sizeof(extant_name));
		if (!strcmp(lookup_name, extant_name))
		{
#ifdef RENDERER_PVR
			/* PVR textures live only in pvr_vram (the slim image_t has no
			 * GL texnum/software pixels). Treat a non-null pvr_vram as
			 * valid, otherwise the slot is wiped on every lookup and its
			 * VRAM leaks (VRAM exhaustion). */
			if (!image->asset_width || !image->asset_height ||
			    !image->pvr_vram)
#elif defined(PLATFORM_DC)
			if (!image->asset_width || !image->asset_height ||
			    (!image->texnum && !image->pixels[0] && !image->pvr_vram))
#else
			if (!image->asset_width || !image->asset_height ||
			    (!image->texnum && !image->pixels[0]))
#endif
			{
				Mem_Zero(image, sizeof(*image));
				break;
			}
			image->registration_sequence = registration_sequence;
			FindImage_CacheFill(lookup_name, type, image);
			return image;
		}
	}

/* 2. Check UI atlas for it_pic textures */
	if (type == it_pic)
	{
		image = R_FindImageAtlas(lookup_name);
		if (image) {
			FindImage_CacheFill(lookup_name, type, image);
			return image;
		}
	}

	/* 
	 * Note: Each renderer must implement its own R_LoadPicBridge which 
	 * will eventually call R_LoadImage from stb.c and perform 
	 * the final hardware/buffer upload.
	 */
	/* Per-asset load timing (real loads only -- the cache-hit paths
	 * above return before this point). Bytes are the texel upload
	 * equivalent (asset dims x 16 bpp); VQ file bytes are smaller,
	 * GD-ROM vs SH-4 attribution comes from the rate. */
#if ENABLE_METRICS
	mload_t0 = Sys_Milliseconds();
#endif
	image = R_LoadPicBridge(clean_name, type);
#if ENABLE_METRICS
	if (image)
		MLOAD_Record(MLOAD_TEX, lookup_name,
			(unsigned)(image->asset_width * image->asset_height * 2),
			(unsigned)(Sys_Milliseconds() - mload_t0));
#endif
	Metrics_AccumulateCount("R_ImgLoad", 1);
	if (image)
		FindImage_CacheFill(lookup_name, type, image);

	return image;
}

/*
 * R_FreeUnusedImages
 * 
 * Purges images not touched in the current registration sequence.
 */
void R_FreeUnusedImages(void)
{
	int i;
	image_t *image;

	Com_DPrintf("R_FreeUnusedImages: Purging unused image resources\n");

	/* 1. Call renderer-specific cleanup (e.g. glDeleteTextures) FIRST 
	   while the image metadata is still intact. */
	R_RendererFreeUnusedImages();

	/* 2. Now clear the management slots for images not used in this sequence */
	for (i = 0, image = r_images; i < numr_images; i++, image++)
	{
		if (image->registration_sequence == registration_sequence)
			continue;

		if (!image->registration_sequence)
			continue;

		/* Don't free UI elements */
		if (image->type == it_pic)
			continue;

		/* Clear the slot */
		Mem_Zero(image, sizeof(*image));
	}
}

/*
 * R_ImageList_f
 * 
 * Console command to list all loaded images.
 */
void R_ImageList_f(void)
{
	int i, used = 0, texels = 0, total_bytes = 0;
	image_t *image;
	const char *palstrings[2] = { "RGB", "PAL" };
	const char *fmtstrings[5] = { "   ", " VQ", "DDS", "PAL", "RAW" };

	Com_Printf("------------------\n");
	Com_Printf(" Unified Image List\n");
	Com_Printf("------------------\n");

	for (i = 0, image = r_images; i < numr_images; i++, image++)
	{
		char *in_use = "";
		int bpp, size;
		int is_atlas = 0;

		if (image->registration_sequence <= 0)
			continue;

		if (image->registration_sequence == registration_sequence)
		{
			in_use = "*";
			used++;
		}

		/* Check if this image is an atlas sub-entry */
		if (r_atlas.initialized)
		{
			int a;
			for (a = 0; a < r_atlas.num_entries; a++)
			{
				if (r_atlas.entries[a].image == image)
				{
					is_atlas = 1;
					break;
				}
			}
		}

		if (is_atlas)
		{
			size = 0;
		}
#if defined(PLATFORM_DC) && defined(RENDERER_PVR)
		else if (!image->pvr_vram)
		{
			/* Failed upload or already freed: holds no VRAM. */
			size = 0;
		}
		else if (image->vram_bytes)
		{
			/* Exact allocator bytes recorded at upload time. */
			texels += image->upload_width * image->upload_height;
			size = (int)image->vram_bytes;
			total_bytes += size;
		}
#endif
		else
		{
			texels += image->upload_width * image->upload_height;

			switch (image->fmt)
			{
			case FMT_DDS:   bpp = 1;      break;
			case FMT_VQ:    bpp = 1;      break;
			case FMT_PAL:   bpp = 1;      break;
			case FMT_RAW:   bpp = 2;      break;
			default:        bpp = 4;      break;
			}
			if (image->fmt == FMT_DDS)
			{
				if (image->transparent)
					bpp = 1;
				else
					bpp = 1;
			}
			size = image->upload_width * image->upload_height * bpp;
			total_bytes += size;
		}

		/* Print Type Marker */
		switch (image->type)
		{
			case it_skin:   Com_Printf("M"); break;
			case it_sprite: Com_Printf("S"); break;
			case it_wall:   Com_Printf("W"); break;
			case it_pic:    Com_Printf("P"); break;
			case it_sky:    Com_Printf("K"); break;
			default:        Com_Printf(" "); break;
		}

		/* Scrap indicator (image lives inside the scrap atlas) */
		Com_Printf("%c", image->scrap ? 'S' : ' ');

		/* Exact byte size (0B for atlas entries / unresident textures) */
		if (size == 0)
			Com_Printf(" %4s", "0B");
		else
			Com_Printf(" %8dB", size);

		/* Format string: "ATL" for atlas entries, normal fmt otherwise */
		{
			const char *atlas_fmt = "ATL";
			const char *fmt = fmtstrings[image->fmt > 4 ? 0 : image->fmt];
			fmt = is_atlas ? atlas_fmt : fmt;
			Com_Printf(" %s %s: %s (%dx%d) %s\n",
				fmt,
				palstrings[image->paletted & 1], image->name,
				image->width, image->height, in_use);
		}
	}

	Com_Printf("------------------\n");
	Com_Printf("Total texel count (upload): %i\n", texels);
	Com_Printf("Total VRAM: %d bytes (%.2f KB, %.2f MB)\n",
		total_bytes,
		(float)total_bytes / 1024,
		(float)total_bytes / (1024 * 1024));
	Com_Printf("Used %d of %d active slots (%d total managed).\n", 
		used, numr_images, MAX_RIMAGES);

	/* Lightmap memory from BSP models */
	{
		int lm_total = 0;

		for (i = 0; i < mod_numknown; i++)
		{
			if (mod_known[i].type == mod_brush)
			{
				lm_total += mod_known[i].lightdata_filelen;
			}
		}

		if (lm_total > 0)
		{
			Com_Printf("Lightmap BSP data: %.1fK\n", lm_total / 1024.0);
		}
	}
}

qboolean R_ImageHasFreeSpace(void)
{
	return numr_images < MAX_RIMAGES;
}

mtexinfo_t *R_TextureAnimationFrame(const mtexinfo_t *tex, int frame)
{
	int c;

	if (!tex)
		return NULL;

	if (!tex->next)
		return (mtexinfo_t *)tex;

	if (tex->numframes <= 1)
		return (mtexinfo_t *)tex;

	c = frame % tex->numframes;
	if (c < 0)
		c = 0;
	while (c-- > 0 && tex->next)
	{
		tex = tex->next;
	}

	return (mtexinfo_t *)tex;
}

/*
===============
R_TextureAnimation

Returns the proper texture for a given time and base texture.
Unified version used for animated surfaces.
===============
*/
image_t *R_TextureAnimation(const entity_t *currententity, const mtexinfo_t *tex)
{
	const mtexinfo_t *anim;

	if (!tex)
		return NULL;

	if (!currententity)
		return tex->image;

	anim = R_TextureAnimationFrame(tex, currententity->frame);
	if (!anim)
	{
		Com_DPrintf("%s: broken anim chain, falling back to base\n",
				__func__);
		return tex->image;
	}
	return anim->image;
}

/* ── UI Atlas Support ── */

atlasState_t r_atlas;

/*
==================
R_FindImageAtlas

Looks up a texture name in the atlas and returns an image_t*
with correct UV coords.
==================
*/
image_t *R_FindImageAtlas(const char *name)
{
	int i;

	if (!r_atlas.initialized || !name || !name[0])
		return NULL;

	/* Strip "pics/" prefix if present (R_FindPic always prepends it) */
	const char *lookup = name;
	if (strncmp(name, "pics/", 5) == 0)
		lookup = name + 5;

	for (i = 0; i < r_atlas.num_entries; i++)
	{
		if (!strcmp(r_atlas.entries[i].name, lookup))
		{
			r_atlas.entries[i].image->registration_sequence =
				registration_sequence;
			return r_atlas.entries[i].image;
		}
	}

	return NULL;
}

/*
 * R_UploadNolerp
 *
 * Shared nolerp rule for cooked loaders (DDS/PVR/DT), which bypass the
 * PCX/WAL upload in R_LoadPic. Mirrors R_LoadPic's decision
 * (gl_image.c), but also matches the extensionless namewe: cooked files
 * carry a different extension than the entries in r_nolerp_list /
 * r_lerp_list (e.g. pics/conchars.dds vs pics/conchars.pcx), so matching
 * the full name alone would silently miss.
 *
 * r_nolerp_list is GL-registered; looked up by string so builds that
 * never register it (native PVR) simply see "" instead of a link error.
 */
qboolean
R_UploadNolerp(const char *name, const char *namewe, imagetype_t type)
{
	const char *lerp_list;
	const char *nolerp_list;

	if (r_2D_unfiltered && r_2D_unfiltered->value && (type == it_pic))
	{
		lerp_list = (r_lerp_list && r_lerp_list->string) ? r_lerp_list->string : NULL;

		if (!lerp_list || !lerp_list[0])
			return true;

		if (name && strstr(lerp_list, name))
			return false;

		if (namewe && strstr(lerp_list, namewe))
			return false;

		return true;
	}

	nolerp_list = Cvar_VariableString("r_nolerp_list");

	if (nolerp_list && nolerp_list[0])
	{
		if (name && strstr(nolerp_list, name))
			return true;

		if (namewe && strstr(nolerp_list, namewe))
			return true;
	}

	return false;
}
