#include "r_shared.h"
#include "../display/metrics_vram.h"

#define MAX_MOD_KNOWN 512

model_t *mod_known = NULL;
static mem_buffer_t mod_known_buf = NULL;
int mod_numknown = 0;
model_t *r_worldmodel = NULL;
static int mod_max = 0;

static byte *mod_novis;
static mem_buffer_t mod_novis_buf = NULL;

/* Internal loaders implemented in renderers */
extern void Mod_LoadBrushModelImplementation(model_t *mod, void *buffer, int modfilelen);
extern void Mod_BeginRegistrationImplementation(const char *model);

qboolean Mod_HasFreeSpace(void)
{
	return mod_numknown < MAX_MOD_KNOWN;
}

void Mod_Init(void)
{
	if (!mod_known_buf)
	{
		mod_known_buf = Mem_BufferCreate(globals_island, "model_registry", MAX_MOD_KNOWN * sizeof(model_t), TAG_MODEL);
		if (!mod_known_buf)
			Sys_Error("Mod_Init: Failed to allocate mod_known");
		mod_known = Mem_BufferData(mod_known_buf);
	}

	Mem_Zero(mod_known, sizeof(model_t) * MAX_MOD_KNOWN);

	if (!mod_novis_buf) {
		mod_novis_buf = Mem_BufferCreate(globals_island, "mod_novis", MAX_MAP_LEAFS / 8, TAG_MODEL);
		mod_novis = Mem_BufferData(mod_novis_buf);
	}

	Mem_Set(mod_novis, 0xff, MAX_MAP_LEAFS / 8);
	
	mod_numknown = 0;
	mod_max = 0;
}

void Mod_Free(model_t *mod)
{
	if (mod->extradata)
		Hunk_Free(mod->extradata);
	/* lightdata is in hunk — freed on map change via Mem_ClearIsland */
	Mem_Zero(mod, sizeof(*mod));
}

void Mod_FreeAll(void)
{
	int i;
	if (!mod_known) return;

	for (i = 0; i < mod_numknown; i++)
	{
		if (mod_known[i].name[0])
		{
			Mod_Free(&mod_known[i]);
		}
	}
	mod_numknown = 0;
}

/* BSP maps are loaded whole into a transient HUNK island buffer instead
   of FS_LoadFile's Z_Malloc. On a fragmented managed heap (6 MB PC / 4 MB
   DC) Z_Malloc(map size) can fail when the same map is reloaded
   (`+map x +map x`); the hunk is a bump allocator, so it can't fragment.
   The buffer is allocated BEFORE the loader's Hunk_Begin, so Hunk_End's
   delta (= extradatasize) excludes it, and it lives until the island is
   cleared on the next map load. */
static qboolean
Mod_IsBspName(const char *name)
{
	size_t len = strlen(name);
	return len > 4 && !strcmp(name + len - 4, ".bsp");
}

static int
Mod_LoadBspToHunk(const char *name, void **buffer)
{
	fileHandle_t f;
	int length = CM_OpenMapFile(name, &f);

	*buffer = NULL;
	if (length <= 0)
		return length;

	*buffer = Hunk_Alloc(length);
	if (!*buffer)
	{
		FS_FCloseFile(f);
		return -1;
	}

	FS_Read(*buffer, length, f);
	FS_FCloseFile(f);
	return length;
}

model_t *Mod_ForName(const char *name, model_t *parent_model, qboolean crash)
{
	model_t *mod;
	void *buf;
	int i;
	int modfilelen;

	if (!name || !name[0])
		Com_Error(ERR_DROP, "Mod_ForName: NULL name");

	/* inline models are grabbed only from worldmodel */
	if (name[0] == '*' && parent_model)
	{
		i = atoi(name + 1);
		if (i < 1 || i >= parent_model->numsubmodels)
			Com_Error(ERR_DROP, "Mod_ForName: bad inline model number %i", i);
		return &parent_model->submodels[i];
	}

	/* search the currently loaded models */
	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (!mod->name[0]) continue;
		if (!strcmp(mod->name, name))
			return mod;
	}

	/* find a free model slot spot */
	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (!mod->name[0]) break;
	}

	if (i == mod_numknown)
	{
		if (mod_numknown == MAX_MOD_KNOWN)
			Com_Error(ERR_DROP, "Mod_ForName: MAX_MOD_KNOWN exceeded");
		mod_numknown++;
	}

	Q_strlcpy(mod->name, name, sizeof(mod->name));

	{
		qboolean bsp = Mod_IsBspName(mod->name);

		buf = NULL;
		if (bsp)
		{
			modfilelen = Mod_LoadBspToHunk(mod->name, &buf);
		}
		else
		{
			modfilelen = FS_LoadFile(mod->name, (void **)&buf);
		}

		if (!buf)
		{
			if (crash)
				Com_Error(ERR_DROP, "Mod_ForName: %s not found", mod->name);
			Mem_Zero(mod->name, sizeof(mod->name));
			return NULL;
		}

		/* call the appropriate loader */
		mod->type = mod_brush;
		if (bsp)
		{
			Mod_LoadBrushModelImplementation(mod, buf, modfilelen);
		}
		else
		{
			switch (LittleLong(*(unsigned *)buf))
			{
			case IDALIASHEADER:
				mod->extradata = Mod_LoadMD2(mod->name, buf, modfilelen,
					mod->mins, mod->maxs, (struct image_s **)mod->skins,
					(findimage_t)R_FindImage, &(mod->type));
				break;
			case IDSPRITEHEADER:
				mod->extradata = Mod_LoadSP2(mod->name, buf, modfilelen,
					(struct image_s **)mod->skins, (findimage_t)R_FindImage,
					&(mod->type));
				break;
			case IDBSPHEADER:
				Mod_LoadBrushModelImplementation(mod, buf, modfilelen);
				break;
			default:
				Com_Error(ERR_DROP, "Mod_ForName: unknown fileid for %s", mod->name);
				break;
			}
		}

		mod->extradatasize = Hunk_End();
		if (!bsp)
			FS_FreeFile(buf);
	}

	return mod;
}

const byte *Mod_ClusterPVS(int cluster, const model_t *model)
{
	if ((cluster == -1) || !model->vis ||
		cluster >= model->vis->numclusters)
		return mod_novis;

	return Mod_DecompressVis((byte *)model->vis +
			model->vis->bitofs[cluster][DVIS_PVS],
			(model->vis->numclusters + 7) >> 3);
}

void Mod_Modellist_f(void)
{
	int i, total, used;
	int brush_total = 0, alias_total = 0, sprite_total = 0;
	int brush_count = 0, alias_count = 0, sprite_count = 0;
	model_t *mod;

	total = 0;
	used = 0;
	Com_Printf("Loaded models:\n");

	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		char *in_use = "";
		int size = mod->extradatasize;
		const char *tag = "";

		if (mod->registration_sequence == registration_sequence)
		{
			in_use = "*";
			used++;
		}

		if (!mod->name[0]) continue;

		switch (mod->type) {
		case mod_brush:
		{
			int lm = mod->lightdata_filelen;
			brush_total += size + lm;
			brush_count++;
			if (lm > 0 && (lm > 1024 || size > 0))
			{
				int total_size = size + lm;
				Com_Printf("  B %4dK : %s %s\n",
					total_size / 1024,
					mod->name,
					in_use);
			}
			continue;
		}
		case mod_alias:  tag = "M"; alias_total += size; alias_count++; break;
		case mod_sprite: tag = "S"; sprite_total += size; sprite_count++; break;
		default:         tag = "?"; break;
		}

		if (size < 1024)
			Com_Printf("  %s %4dB : %s %s\n", tag, size,                 mod->name, in_use);
		else if (size < 1024 * 1024)
			Com_Printf("  %s %4dK : %s %s\n", tag, size / 1024,          mod->name, in_use);
		else
			Com_Printf("  %s %4dM : %s %s\n", tag, size / (1024 * 1024), mod->name, in_use);

		total += size;
	}

	if (brush_count)
	{
		Com_Printf("  BSP: %d model(s), %d bytes (%.2f KB, %.2f MB)\n",
			brush_count, brush_total,
			(float)brush_total / 1024,
			(float)brush_total / (1024 * 1024));


	}
	if (alias_count)
		Com_Printf("  MD2: %d model(s), %d bytes (%.2f KB, %.2f MB)\n",
			alias_count, alias_total,
			(float)alias_total / 1024,
			(float)alias_total / (1024 * 1024));
	if (sprite_count)
		Com_Printf("  SPR: %d model(s), %d bytes (%.2f KB, %.2f MB)\n",
			sprite_count, sprite_total,
			(float)sprite_total / 1024,
			(float)sprite_total / (1024 * 1024));

	Com_Printf("Total resident: %d bytes (%.2f KB, %.2f MB)\n",
		total,
		(float)total / 1024,
		(float)total / (1024 * 1024));
	Com_Printf("Used %d models.\n", used);
}

/*
 * Renderer Bridges
 */
/*
 * Downsample lightmap data in-place after loading, to reduce RAM usage.
 * Called from R_BeginRegistration after Mod_ForName loads the BSP.
 * factor: 1 = no change, 2 = half resolution, 4 = quarter resolution.
 */
void Mod_DownsampleLightmaps(model_t *mod, int factor)
{
	int i, s;
	msurface_t *surf;
	int total_orig = 0, total_new = 0;
	int num_lighted = 0;
	byte *dst, *src;
	int smax, tmax, num_styles, per_style, ds_w, ds_h, ds_per_style;
	int new_offset;
	byte *new_data;
	int *face_offsets;
	int num_faces;

	if (!mod || !mod->lightdata || factor <= 1 || mod->lightdata_downsampled
		|| mod->lightdata_collapsed)
		return;

	num_faces = mod->numsurfaces;
	face_offsets = Z_Malloc(num_faces * sizeof(int));

	/* First pass: count and measure */
	for (i = 0; i < num_faces; i++)
	{
		surf = &mod->surfaces[i];

		/* Skip faces without lightmaps: these use texinfo flags
		   SKY(0x04) WARP(0x08) TRANS33(0x10) TRANS66(0x20) NODRAW(0x80) */
		if (!surf->samples || (surf->texinfo->flags & 0xBC))
		{
			face_offsets[i] = -1;
			continue;
		}

		smax = (surf->extents[0] >> 4) + 1;
		tmax = (surf->extents[1] >> 4) + 1;

		num_styles = 0;
		for (s = 0; s < MAXLIGHTMAPS && surf->styles[s] != 255; s++)
			num_styles++;
		if (num_styles == 0) num_styles = 1;

		per_style = smax * tmax * 3;
		ds_w = (smax + factor - 1) / factor;
		ds_h = (tmax + factor - 1) / factor;
		ds_per_style = ds_w * ds_h * 3;

		total_orig += per_style * num_styles;
		total_new += ds_per_style * num_styles;
		face_offsets[i] = total_new - ds_per_style * num_styles;
		num_lighted++;
	}

	if (num_lighted == 0)
	{
		Z_Free(face_offsets);
		return;
	}

	/* Allocate new buffer in hunk (where lightmap data normally lives) */
	new_data = Hunk_Alloc(total_new);

	/* Second pass: downsample each face */
	new_offset = 0;
	for (i = 0; i < num_faces; i++)
	{
		surf = &mod->surfaces[i];

		if (face_offsets[i] < 0)
			continue;

		smax = (surf->extents[0] >> 4) + 1;
		tmax = (surf->extents[1] >> 4) + 1;

		num_styles = 0;
		for (s = 0; s < MAXLIGHTMAPS && surf->styles[s] != 255; s++)
			num_styles++;
		if (num_styles == 0) num_styles = 1;

		per_style = smax * tmax * 3;
		ds_w = (smax + factor - 1) / factor;
		ds_h = (tmax + factor - 1) / factor;
		ds_per_style = ds_w * ds_h * 3;

		for (s = 0; s < num_styles; s++)
		{
			int tx, ty;
			src = surf->samples + s * per_style;
			dst = new_data + new_offset + s * ds_per_style;

			for (ty = 0; ty < ds_h; ty++)
			{
				for (tx = 0; tx < ds_w; tx++)
				{
					int src_i = (ty * factor * smax + tx * factor) * 3;
					int dst_i = (ty * ds_w + tx) * 3;
					dst[dst_i + 0] = src[src_i + 0];
					dst[dst_i + 1] = src[src_i + 1];
					dst[dst_i + 2] = src[src_i + 2];
				}
			}
		}

		/* Update samples pointer */
		surf->samples = new_data + new_offset;

		/* Don't change extents — the stride in R_BuildLightMap handles
		   nearest-neighbor expansion from ds_w/ds_h to smax/tmax. */

		new_offset += ds_per_style * num_styles;
	}

	/* NULL samples for skipped faces (their pointers will dangle after free) */
	for (i = 0; i < num_faces; i++)
	{
		if (face_offsets[i] < 0)
			mod->surfaces[i].samples = NULL;
	}

	/* Free old data, swap in new */
	mod->lightdata_orig_filelen = mod->lightdata_filelen;
	Z_Free(mod->lightdata);
	mod->lightdata = new_data;
	mod->lightdata_filelen = total_new;
	mod->lightdata_downsampled = true;
	mod->lightdata_downsample_factor = factor;

	Z_Free(face_offsets);

	Com_Printf("[LIGHT] Downsampled %d faces (factor %d): %d -> %d bytes (saves %d%%)\n",
		num_lighted, factor, total_orig, total_new,
		(total_orig - total_new) * 100 / (total_orig > 0 ? total_orig : 1));
}

extern cvar_t *flushmap;

void R_BeginRegistration(const char *model)
{
	char fullname[MAX_QPATH];

	registration_sequence++;
	r_oldviewcluster = -1; /* force markleafs */

	/* Call renderer specific prep (e.g. defrag VRAM) */
	Mod_BeginRegistrationImplementation(model);

	Com_sprintf(fullname, sizeof(fullname), "maps/%s.bsp", model);

	/* Only free the world model if the name changed or flushmap is requested */
	if (mod_numknown > 0)
	{
		if (strcmp(mod_known[0].name, fullname) || flushmap->value)
		{
			Mod_Free(&mod_known[0]);
		}
	}

	r_worldmodel = Mod_ForName(fullname, NULL, true);
	r_viewcluster = -1;
}

struct model_s *R_RegisterModel(const char *name)
{
	model_t *mod;

	mod = Mod_ForName(name, r_worldmodel, false);
	if (mod)
	{
		mod->registration_sequence = registration_sequence;

		if (mod->type == mod_brush)
		{
			int i;
			for (i = 0; i < mod->numtexinfo; i++)
			{
				image_t *img = mod->texinfo[i].image;
				if (img && (img == r_notexture || (r_images && img >= r_images && img < r_images + MAX_RIMAGES)))
				{
					img->registration_sequence = registration_sequence;
				}
			}
		}
		else
		{
			/* numframes is unused for SP2 but lets set it also  */
			mod->numframes = Mod_ReLoadSkins((struct image_s **)mod->skins,
				(findimage_t)R_FindImage, mod->extradata, mod->type);
		}
	}
	return mod;
}

void R_EndRegistration(void)
{
	int i;
	model_t *mod;

	/* Free any models that weren't touched this registration sequence */
	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (!mod->name[0])
			continue;
		
		if (mod->registration_sequence != registration_sequence)
		{
			Mod_Free(mod);
		}
	}

	R_FreeUnusedImages();

#if ENABLE_METRICS
	VRAM_Recompute();   /* Safety hook: detects counter drift */
#endif
}

void Mod_GetModelMemory(size_t *brush, size_t *alias, size_t *sprite)
{
	*brush = *alias = *sprite = 0;
	for (int i = 0; i < mod_numknown; i++)
	{
		if (!mod_known[i].name[0]) continue;
		switch (mod_known[i].type)
		{
		case mod_brush:  *brush  += mod_known[i].extradatasize + mod_known[i].lightdata_filelen; break;
		case mod_alias:  *alias  += mod_known[i].extradatasize; break;
		case mod_sprite: *sprite += mod_known[i].extradatasize; break;
		default: break;
		}
	}
}
