#include "r_shared.h"
#include "metrics_vram.h"

#define MAX_MOD_KNOWN 512

model_t *mod_known = NULL;
int mod_numknown = 0;
model_t *r_worldmodel = NULL;
static int mod_max = 0;

YQ2_ALIGNAS_TYPE(int) byte mod_novis[MAX_MAP_LEAFS / 8];

/* Internal loaders implemented in renderers */
extern void Mod_LoadBrushModelImplementation(model_t *mod, void *buffer, int modfilelen);
extern void Mod_BeginRegistrationImplementation(const char *model);

qboolean Mod_HasFreeSpace(void)
{
	return mod_numknown < MAX_MOD_KNOWN;
}

void Mod_Init(void)
{
	if (!mod_known)
	{
		mod_known = Mem_IslandAlloc(globals_island, MAX_MOD_KNOWN * sizeof(model_t));
		if (!mod_known)
			Sys_Error("Mod_Init: Failed to allocate mod_known");
	}

	Mem_Set(mod_known, 0, sizeof(model_t) * MAX_MOD_KNOWN);
	Mem_Set(mod_novis, 0xff, sizeof(mod_novis));
	
	mod_numknown = 0;
	mod_max = 0;
}

void Mod_Free(model_t *mod)
{
	if (mod->extradata)
		Hunk_Free(mod->extradata);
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

	/* load the file */
	modfilelen = ri.FS_LoadFile(mod->name, (void **)&buf);
	if (!buf)
	{
		if (crash)
			Com_Error(ERR_DROP, "Mod_ForName: %s not found", mod->name);
		Mem_Zero(mod->name, sizeof(mod->name));
		return NULL;
	}

	/* call the appropriate loader */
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

	mod->extradatasize = Hunk_End();
	ri.FS_FreeFile(buf);

	return mod;
}

const byte *Mod_ClusterPVS(int cluster, const model_t *model)
{
	if ((cluster == -1) || !model->vis)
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
		case mod_brush:  tag = "B"; brush_total += size; brush_count++; break;
		case mod_alias:  tag = "M"; alias_total += size; alias_count++; break;
		case mod_sprite: tag = "S"; sprite_total += size; sprite_count++; break;
		default:         tag = "?"; break;
		}

		if (size < 1024)
			Com_Printf("  %s %4dB : %s %s\n", tag, size, mod->name, in_use);
		else if (size < 1024 * 1024)
			Com_Printf("  %s %4dK : %s %s\n", tag, size / 1024, mod->name, in_use);
		else
			Com_Printf("  %s %4dM : %s %s\n", tag, size / (1024 * 1024), mod->name, in_use);

		total += size;
	}

	if (brush_count)
		Com_Printf("  BSP: %d model(s), %d bytes (%.2f KB, %.2f MB)\n",
			brush_count, brush_total,
			(float)brush_total / 1024,
			(float)brush_total / (1024 * 1024));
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
void RE_BeginRegistration(const char *model)
{
	char fullname[MAX_QPATH];
	cvar_t *flushmap;

	registration_sequence++;
	r_oldviewcluster = -1; /* force markleafs */

	/* Call renderer specific prep (e.g. defrag VRAM) */
	Mod_BeginRegistrationImplementation(model);

	Com_sprintf(fullname, sizeof(fullname), "maps/%s.bsp", model);

	flushmap = ri.Cvar_Get("flushmap", "0", 0);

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

struct model_s *RE_RegisterModel(const char *name)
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

void RE_EndRegistration(void)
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
	Bridge_VRAM_Recompute();   /* Safety hook: detects counter drift */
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
		case mod_brush:  *brush  += mod_known[i].extradatasize; break;
		case mod_alias:  *alias  += mod_known[i].extradatasize; break;
		case mod_sprite: *sprite += mod_known[i].extradatasize; break;
		default: break;
		}
	}
}
