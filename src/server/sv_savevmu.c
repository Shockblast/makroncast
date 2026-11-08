/*
 * Copyright (C) 2026 Makroncast
 *
 * VMU checkpoint saves: transporte server-side (stash + comandos).
 *
 * El formato (MKVL/MKLU) y el build/apply viven en game + codec común;
 * aquí solo: stash de unidad en zone, ficheros (PC: sidecar en
 * save/<slot>/; DC: paquete VMS vía vmufs) y comandos.
 * Sin VMU/bloques/errores: mensaje, nunca crash. Nada es fatal.
 */

#include "header/server.h"

/* Nombres de fichero (PC: save/<slot>/MKQ2U; DC: slot en MAYÚS,
   máx 12, sin prefijo para no comerse el presupuesto). */
#define VMU_UNIT_FILE "MKQ2U"
#define VMU_AUTO_SLOT "AUTO"
#define VMU_SYS_FILE "MKQ2_SYS"
#define VMU_DC_AUTO "AUTO"
#define VMU_DC_SYS "MKQ2_SYS"
#define VMU_DC_NAME_MAX 12

/* Stash de unidad: payloads por mapa en zone (tope 8, evict-oldest). */
typedef struct
{
	int nmaps;
	uint8_t map_ids[MKLU_MAX_MAPS];
	uint8_t *pay[MKLU_MAX_MAPS];
	uint16_t lens[MKLU_MAX_MAPS];
	int skill;
	int serverflags;
} vmu_stash_t;

static vmu_stash_t vmu_stash;
static uint8_t *vmu_pending = NULL;	/* payload curmap pendiente */
static size_t vmu_pending_len = 0;
static int vmu_pending_world = 1;	/* 0 = full, 1 = world-only */

/* ------------------------------------------------------------------ */
/* stash                                                               */
/* ------------------------------------------------------------------ */

void
SV_VMU_StashWipe(void)
{
	int i;

	for (i = 0; i < vmu_stash.nmaps; i++)
	{
		if (vmu_stash.pay[i])
		{
			Z_Free(vmu_stash.pay[i]);
			vmu_stash.pay[i] = NULL;
		}
	}

	Mem_Zero(&vmu_stash, sizeof(vmu_stash));
}

static int
VMU_StashFind(uint8_t map_id)
{
	int i;

	for (i = 0; i < vmu_stash.nmaps; i++)
	{
		if (vmu_stash.map_ids[i] == map_id)
		{
			return i;
		}
	}

	return -1;
}

/* Guarda el mapa en curso en el stash (transiciones y savevmu). */
static qboolean
VMU_StashCurrent(void)
{
	static uint8_t tmp[MKVL_MAX_PAYLOAD * 2];
	size_t len;
	int id, idx;

	if (!VMU_SpawnReady())
	{
		return false;
	}

	id = mkvl_map_id(sv.name);

	if (id < 0)
	{
		return false;
	}

	len = G_BuildVMUSave(tmp, sizeof(tmp));

	if (len == 0)
	{
		return false;
	}

	idx = VMU_StashFind((uint8_t)id);

	if (idx < 0)
	{
		if (vmu_stash.nmaps >= MKLU_MAX_MAPS)
		{
			/* evict-oldest: la unidad real máxima es 7 */
			Z_Free(vmu_stash.pay[0]);
			memmove(&vmu_stash.pay[0], &vmu_stash.pay[1],
				sizeof(vmu_stash.pay[0]) * (MKLU_MAX_MAPS - 1));
			memmove(&vmu_stash.map_ids[0], &vmu_stash.map_ids[1],
				MKLU_MAX_MAPS - 1);
			memmove(&vmu_stash.lens[0], &vmu_stash.lens[1],
				sizeof(vmu_stash.lens[0]) * (MKLU_MAX_MAPS - 1));
			vmu_stash.nmaps = MKLU_MAX_MAPS - 1;
		}

		idx = vmu_stash.nmaps++;
		vmu_stash.pay[idx] = NULL;
	}

	if (vmu_stash.pay[idx])
	{
		Z_Free(vmu_stash.pay[idx]);
	}

	vmu_stash.pay[idx] = Z_TagMalloc(len, TAG_SAVEGAME);

	if (!vmu_stash.pay[idx])
	{
		return false;
	}

	memcpy(vmu_stash.pay[idx], tmp, len);
	vmu_stash.map_ids[idx] = (uint8_t)id;
	vmu_stash.lens[idx] = (uint16_t)len;
	vmu_stash.skill = (int)Cvar_VariableValue("skill");
	vmu_stash.serverflags = G_VMU_ServerFlags() & 0xFF;

	return true;
}

static const uint8_t *
VMU_StashGet(uint8_t map_id, size_t *len)
{
	int idx = VMU_StashFind(map_id);

	if (idx < 0)
	{
		return NULL;
	}

	if (len)
	{
		*len = vmu_stash.lens[idx];
	}

	return vmu_stash.pay[idx];
}

/* ------------------------------------------------------------------ */
/* ficheros (PC sidecar; DC paquete VMS)                               */
/* ------------------------------------------------------------------ */

static void
VMU_SlotPath(char *out, size_t outlen, const char *slot)
{
	Com_sprintf(out, outlen, "%s/save/%s/%s", FS_Gamedir(), slot,
		VMU_UNIT_FILE);
}

static qboolean
VMU_SlotSafe(const char *slot)
{
	size_t i, n;

	if (!slot || !slot[0])
	{
		return false;
	}

	/* Una sola regla para PC y DC: el nombre debe valer también
	   como fichero VMU (12 MAYÚS, sin relleno). */
	n = strlen(slot);

	if ((n == 0) || (n > VMU_DC_NAME_MAX))
	{
		return false;
	}

	for (i = 0; i < n; i++)
	{
		char c = slot[i];
		int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
			(c >= '0' && c <= '9') || (c == '_');

		if (!ok)
		{
			return false;
		}
	}

	if (strstr(slot, ".."))
	{
		return false;
	}

	return true;
}

#ifdef PLATFORM_DREAMCAST
/* Transporte DC: paquete VMS vía vmufs (misma semántica que el
   simulador del lab: cabecera 128 B + iconos + payload, CRC con el
   campo a cero, data_len exacto). */
#include <dc/maple.h>
#include <dc/vmufs.h>

static maple_device_t *
VMU_Device(void)
{
	cvar_t *port;
	int p, u;

	port = Cvar_Get("vmu_port", "a1", CVAR_ARCHIVE);

	if (!port || strlen(port->string) < 2)
	{
		return NULL;
	}

	p = (port->string[0] | 32) - 'a';
	u = port->string[1] - '0';

	if ((p < 0) || (p > 3) || (u < 0) || (u > 5))
	{
		return NULL;
	}

	return maple_enum_dev(p, u);
}

static void
VMU_DCName(char *out, size_t outlen, const char *slot)
{
	size_t i;

	/* El slot ya viene validado (charset + 12 máx): solo mayúsculas. */
	if (!strcmp(slot, VMU_AUTO_SLOT))
	{
		Q_strlcpy(out, VMU_DC_AUTO, outlen);
	}
	else if (!strcmp(slot, "SYS"))
	{
		Q_strlcpy(out, VMU_DC_SYS, outlen);
	}
	else
	{
		Q_strlcpy(out, slot, outlen);
	}

	for (i = 0; out[i]; i++)
	{
		if ((out[i] >= 'a') && (out[i] <= 'z'))
		{
			out[i] -= 32;
		}
	}
}

static qboolean
VMU_WriteFile(const char *slot, const uint8_t *data, size_t len)
{
	char name[16];
	maple_device_t *dev;
	uint8_t *packed;
	size_t need, padded;
	uint16_t crc;

	dev = VMU_Device();

	if (!dev)
	{
		Com_Printf("VMU: no memory card.\n");
		return false;
	}

	VMU_DCName(name, sizeof(name), slot);

	/* icon_cnt = 0 (placeholder; el arte va en fichero aparte) */
	need = 128 + len;
	packed = Z_TagMalloc(need, TAG_SAVEGAME);

	if (!packed)
	{
		return false;
	}

	Mem_Zero(packed, need);
	memcpy(packed, "MAKRONCAST_Q2     ", 16);
	memcpy(packed + 16, "Quake II VMU save               ", 32);
	memcpy(packed + 48, "MAKRONCAST_Q2", 13);
	packed[64] = 0;	/* icon_cnt */
	packed[65] = 0;
	packed[66] = 1;	/* anim speed */
	packed[67] = 0;
	packed[68] = 0;	/* EC_NONE */
	packed[69] = 0;
	/* crc en 70..71 se calcula abajo */
	packed[72] = (uint8_t)(len & 0xFF);
	packed[73] = (uint8_t)((len >> 8) & 0xFF);
	packed[74] = (uint8_t)((len >> 16) & 0xFF);
	packed[75] = (uint8_t)((len >> 24) & 0xFF);
	memcpy(packed + 128, data, len);

	crc = mkvl_crc16(packed, need);
	packed[70] = (uint8_t)(crc & 0xFF);
	packed[71] = (uint8_t)((crc >> 8) & 0xFF);

	padded = (need + 511) / 512;

	if (vmufs_free_blocks(dev) < (int)padded)
	{
		Com_Printf("VMU: need %d blocks, not enough free.\n",
			(int)padded);
		Z_Free(packed);
		return false;
	}

	if (vmufs_write(dev, name, packed, (int)need,
		VMUFS_OVERWRITE) < 0)
	{
		Com_Printf("VMU: write failed.\n");
		Z_Free(packed);
		return false;
	}

	Z_Free(packed);
	Com_Printf("VMU: wrote %s (%d blocks).\n", name, (int)padded);
	return true;
}

static int
VMU_ReadFile(const char *slot, uint8_t **out, size_t *outlen)
{
	char name[16];
	maple_device_t *dev;
	uint8_t *file;
	int fsize;
	uint16_t want, save, got;
	uint32_t dlen;
	size_t hdr, total;

	dev = VMU_Device();

	if (!dev)
	{
		return -1;
	}

	VMU_DCName(name, sizeof(name), slot);

	if (vmufs_read(dev, name, (void **)&file, &fsize) < 0)
	{
		return -1;
	}

	/* valida como vmu_pkg_parse: total = data_len + 128 */
	if (fsize < 128)
	{
		free(file);
		return -1;
	}

	dlen = (uint32_t)file[72] | ((uint32_t)file[73] << 8) |
		((uint32_t)file[74] << 16) | ((uint32_t)file[75] << 24);
	hdr = 128;
	total = hdr + dlen;

	if ((total > (size_t)fsize) || (file[68] != 0))
	{
		free(file);
		return -1;
	}

	want = (uint16_t)file[70] | ((uint16_t)file[71] << 8);
	save = want;
	file[70] = 0;
	file[71] = 0;
	got = mkvl_crc16(file, total);
	file[70] = (uint8_t)(save & 0xFF);
	file[71] = (uint8_t)((save >> 8) & 0xFF);

	if (got != want)
	{
		free(file);
		return -1;
	}

	*out = file;	/* el llamante libera con free() (heap KOS) */
	*outlen = total;
	return 0;
}

#else /* PC: sidecar en el gamedir */

static qboolean
VMU_WriteFile(const char *slot, const uint8_t *data, size_t len)
{
	char path[MAX_OSPATH];
	FILE *f;

	VMU_SlotPath(path, sizeof(path), slot);
	FS_CreatePath(path);
	f = Q_fopen(path, "wb");

	if (!f)
	{
		Com_Printf("Couldn't write %s\n", path);
		return false;
	}

	if (fwrite(data, 1, len, f) != len)
	{
		Com_Printf("Couldn't write %s\n", path);
		fclose(f);
		return false;
	}

	fclose(f);
	Com_Printf("Wrote %s (%d blocks).\n", path,
		(int)((128 + 512 + len + 511) / 512));
	return true;
}

static int
VMU_ReadFile(const char *slot, uint8_t **out, size_t *outlen)
{
	char path[MAX_OSPATH];
	FILE *f;
	long len;
	uint8_t *buf;

	VMU_SlotPath(path, sizeof(path), slot);
	f = Q_fopen(path, "rb");

	if (!f)
	{
		return -1;
	}

	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);

	if ((len <= 0) || (len > 65536))
	{
		fclose(f);
		return -1;
	}

	buf = Z_TagMalloc(len, TAG_SAVEGAME);

	if (!buf)
	{
		fclose(f);
		return -1;
	}

	if (fread(buf, 1, len, f) != (size_t)len)
	{
		Z_Free(buf);
		fclose(f);
		return -1;
	}

	fclose(f);
	*out = buf;
	*outlen = (size_t)len;
	return 0;
}

#endif /* PLATFORM_DREAMCAST */

/* ------------------------------------------------------------------ */
/* unit: stash + mapa en curso                                         */
/* ------------------------------------------------------------------ */

static size_t
VMU_BuildUnit(uint8_t *out, size_t cap, int *curmap_out)
{
	mkvl_unit_t u;
	static uint8_t cur[MKVL_MAX_PAYLOAD * 2];
	size_t curlen;
	int id, idx, i;

	Mem_Zero(&u, sizeof(u));

	if (!VMU_SpawnReady() || (maxclients->value != 1) ||
		Cvar_VariableValue("deathmatch"))
	{
		return 0;
	}

	id = mkvl_map_id(sv.name);

	if (id < 0)
	{
		Com_Printf("VMU: unknown map %s.\n", sv.name);
		return 0;
	}

	curlen = G_BuildVMUSave(cur, sizeof(cur));

	if (curlen == 0)
	{
		Com_DPrintf("VMU: can't build save (dead? new map?).\n");
		return 0;
	}

	/* el stash ya trae el mapa en curso si hubo transición previa;
	   aquí manda el estado vivo */
	idx = VMU_StashFind((uint8_t)id);

	if (idx < 0)
	{
		if (vmu_stash.nmaps >= MKLU_MAX_MAPS)
		{
			Com_Printf("VMU: unit full.\n");
			return 0;
		}

		idx = vmu_stash.nmaps++;
		vmu_stash.pay[idx] = NULL;
	}

	if (vmu_stash.pay[idx])
	{
		Z_Free(vmu_stash.pay[idx]);
	}

	vmu_stash.pay[idx] = Z_TagMalloc(curlen, TAG_SAVEGAME);

	if (!vmu_stash.pay[idx])
	{
		return 0;
	}

	memcpy(vmu_stash.pay[idx], cur, curlen);
	vmu_stash.map_ids[idx] = (uint8_t)id;
	vmu_stash.lens[idx] = (uint16_t)curlen;
	vmu_stash.skill = (int)Cvar_VariableValue("skill");
	vmu_stash.serverflags = G_VMU_ServerFlags() & 0xFF;

	u.skill = (uint8_t)vmu_stash.skill;
	u.serverflags = (uint8_t)vmu_stash.serverflags;
	u.nmaps = (uint8_t)vmu_stash.nmaps;
	u.curmap = (uint8_t)idx;

	for (i = 0; i < vmu_stash.nmaps; i++)
	{
		u.map_ids[i] = vmu_stash.map_ids[i];
		u.lens[i] = vmu_stash.lens[i];
		u.payloads[i] = vmu_stash.pay[i];
	}

	if (curmap_out)
	{
		*curmap_out = idx;
	}

	return mkvl_unit_build(out, cap, &u);
}

/* ------------------------------------------------------------------ */
/* comandos                                                            */
/* ------------------------------------------------------------------ */

void
SV_SaveVMU_f(void)
{
	static uint8_t unit[MKLU_MAX_MAPS * MKVL_MAX_PAYLOAD + 512];
	char *slot;
	size_t ulen;

	if (sv.state != ss_game)
	{
		Com_Printf("You must be in a game to save.\n");
		return;
	}

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: savevmu <slot>\n");
		return;
	}

	if (Cvar_VariableValue("deathmatch") || (maxclients->value != 1))
	{
		Com_Printf("VMU saves are single player only.\n");
		return;
	}

	if ((CL_EDICT(&svs.clients[0])->client->ps.stats[STAT_HEALTH] <= 0))
	{
		Com_Printf("\nCan't savegame while dead!\n");
		return;
	}

	slot = Cmd_Argv(1);

	if (!VMU_SlotSafe(slot) || !strcmp(slot, VMU_AUTO_SLOT))
	{
		Com_Printf("Bad slot.\n");
		return;
	}

	Com_Printf("Saving VMU game...\n");

	if (!G_VMU_CanBuild())
	{
		Com_Printf("\nCan't savegame while dead!\n");
		return;
	}

	ulen = VMU_BuildUnit(unit, sizeof(unit), NULL);

	if (ulen == 0)
	{
		Com_Printf("VMU: build failed.\n");
		return;
	}

	if (!VMU_WriteFile(slot, unit, ulen))
	{
		return;
	}

	G_VMU_SetAutosaved(true);
	Com_Printf("Done.\n");
}

/* Carga: el post-spawn (CheckForSavegame) aplica el pendiente. */
static void
VMU_DoLoad(const char *slot, int isauto)
{
	uint8_t *file = NULL;
	size_t flen = 0;
	mkvl_unit_t u;
	int i;
	char mapcmd[MAX_QPATH];
	char spot[MKVL_SPAWNPOINT_LEN];

	(void)isauto;

	if (VMU_ReadFile(slot, &file, &flen) != 0)
	{
		Com_Printf("VMU: no such save.\n");
		return;
	}

	Mem_Zero(&u, sizeof(u));

	if (mkvl_unit_parse(file, flen, &u) != 0)
	{
		Com_Printf("VMU: corrupt save.\n");
		goto freeret;
	}

	/* gates antes de tocar nada vivo */
	for (i = 0; i < u.nmaps; i++)
	{
		if (mkvl_map_id(mkvl_map_names[u.map_ids[i]]) < 0)
		{
			Com_Printf("VMU: unknown map id %d.\n", u.map_ids[i]);
			goto freeret;
		}
	}

	if (u.skill != (int)Cvar_VariableValue("skill"))
	{
		Cvar_ForceSet("skill", va("%d", u.skill));
	}

	/* stash = resto de la unidad; pendiente = mapa en curso */
	SV_VMU_StashWipe();

	for (i = 0; i < u.nmaps; i++)
	{
		if (i == u.curmap)
		{
			continue;
		}

		if (vmu_stash.nmaps >= MKLU_MAX_MAPS)
		{
			break;
		}

		vmu_stash.pay[vmu_stash.nmaps] = Z_TagMalloc(u.lens[i],
			TAG_SAVEGAME);

		if (!vmu_stash.pay[vmu_stash.nmaps])
		{
			break;
		}

		memcpy(vmu_stash.pay[vmu_stash.nmaps], u.payloads[i],
			u.lens[i]);
		vmu_stash.map_ids[vmu_stash.nmaps] = u.map_ids[i];
		vmu_stash.lens[vmu_stash.nmaps] = u.lens[i];
		vmu_stash.nmaps++;
	}

	vmu_stash.skill = u.skill;
	vmu_stash.serverflags = u.serverflags;

	if (vmu_pending)
	{
		Z_Free(vmu_pending);
		vmu_pending = NULL;
	}

	vmu_pending = Z_TagMalloc(u.lens[u.curmap], TAG_SAVEGAME);

	if (!vmu_pending)
	{
		Com_Printf("VMU: out of memory.\n");
		goto freeret;
	}

	memcpy(vmu_pending, u.payloads[u.curmap], u.lens[u.curmap]);
	vmu_pending_len = u.lens[u.curmap];
	vmu_pending_world = 0;	/* carga explícita: full */

	/* serverflags antes del spawn; spawnpoint vía map$spot */
	G_VMU_PreSpawn(u.serverflags);
	Com_sprintf(spot, sizeof(spot), "%s",
		(const char *)u.payloads[u.curmap] + 15);
	spot[MKVL_SPAWNPOINT_LEN - 1] = '\0';

	if (spot[0])
	{
		Com_sprintf(mapcmd, sizeof(mapcmd), "%s$%s",
			mkvl_map_names[u.map_ids[u.curmap]], spot);
	}
	else
	{
		Q_strlcpy(mapcmd, mkvl_map_names[u.map_ids[u.curmap]],
			sizeof(mapcmd));
	}

	/* como el load clásico: reinicia server y entra al mapa */
	SV_InitGame();
	sv.state = ss_dead; /* no guardes el nivel actual al cambiar */
	SV_Map(false, mapcmd, true, false);
	Q_strlcpy(svs.mapcmd, mapcmd, sizeof(svs.mapcmd));

freeret:
#ifdef PLATFORM_DREAMCAST
	free(file);	/* heap KOS */
#else
	if (file)
	{
		Z_Free(file);
	}
#endif
}

void
SV_LoadVMU_f(void)
{
	char *slot;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: loadvmu <slot>\n");
		return;
	}

	if (Cvar_VariableValue("deathmatch") || (maxclients->value != 1))
	{
		Com_Printf("VMU saves are single player only.\n");
		return;
	}

	slot = Cmd_Argv(1);

	if (!VMU_SlotSafe(slot))
	{
		Com_Printf("Bad slot.\n");
		return;
	}

	Com_Printf("Loading VMU game...\n");
	VMU_DoLoad(slot, !strcmp(slot, VMU_AUTO_SLOT));
}

void
SV_CheckVMU_f(void)
{
	uint8_t *file = NULL;
	size_t flen = 0;
	mkvl_unit_t u;
	char *slot;
	int i;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: vmu_check <slot>\n");
		return;
	}

	slot = Cmd_Argv(1);

	if (!VMU_SlotSafe(slot))
	{
		Com_Printf("Bad slot.\n");
		return;
	}

	if (VMU_ReadFile(slot, &file, &flen) != 0)
	{
		Com_Printf("VMU: can't read %s.\n", slot);
		return;
	}

	if (mkvl_unit_parse(file, flen, &u) != 0)
	{
		Com_Printf("VMU: %s corrupt.\n", slot);
		goto done;
	}

	Com_Printf("VMU %s: skill %d serverflags %02x maps %d cur %d\n",
		slot, u.skill, u.serverflags, u.nmaps, u.curmap);

	for (i = 0; i < u.nmaps; i++)
	{
		mkvl_save_t s;

		Com_Printf("  %s: payload %d B%s\n",
			mkvl_map_names[u.map_ids[i]], u.lens[i],
			(i == u.curmap) ? " (cur)" : "");

		if (mkvl_parse(u.payloads[i], u.lens[i], &s) != 0)
		{
			Com_Printf("    (payload corrupt)\n");
			continue;
		}

		Com_Printf("    hp %d/%d weapon %d items %d mons %d ents %d k2 %d k5 %d\n",
			s.health, s.max_health, s.weapon, s.itemcount,
			s.moncount, s.entcount, s.k2count, s.k5count);
		Com_Printf("    caps %d/%d/%d/%d/%d/%d%s\n",
			s.caps[0], s.caps[1], s.caps[2],
			s.caps[3], s.caps[4], s.caps[5],
			s.has_caps ? "" : " (defaults)");

		{
			int b, nbits = 0;
			int same = VMU_SpawnReady() &&
				(mkvl_map_id(sv.name) == u.map_ids[i]);

			for (b = 0; b < s.entcount; b++)
			{
				if (!(s.mask[b >> 3] & (uint8_t)(1 << (b & 7))))
				{
					continue;
				}

				if ((nbits < 40) && same)
				{
					const char *cn = G_VMU_LumpClass(b);

					Com_Printf("      bit %d: %s\n", b,
						cn ? cn : "?");
				}

				nbits++;
			}

			Com_Printf("    changed bits: %d\n", nbits);
		}
	}

done:
#ifdef PLATFORM_DREAMCAST
	free(file);
#else
	if (file)
	{
		Z_Free(file);
	}
#endif
}

void
SV_StatVMU_f(void)
{
	G_VMU_Stat();
}

/* SYS: finished global (lo escribe el game al completar la campaña;
   aquí el comando para test). */
void
SV_FinishVMU_f(void)
{
	static const uint8_t sys[] = { 'M', 'K', 'Q', '2', '_', 'S', 'Y', 'S', 1 };

	VMU_WriteFile("SYS", sys, sizeof(sys));
}

/* ------------------------------------------------------------------ */
/* hooks del flujo (transiciones y post-spawn)                          */
/* ------------------------------------------------------------------ */

/* ¿El target del gamemap abre unidad nueva? (eouN.cin+*map$spot) */
static qboolean
VMU_IsNewUnit(const char *map)
{
	const char *m = map;
	const char *plus, *dollar;

	if (!m)
	{
		return true;
	}

	plus = strrchr(m, '+');

	if (plus)
	{
		m = plus + 1;
	}

	dollar = strchr(m, '$');

	/* '*' antes del $ (o del fin) = unidad nueva */
	if (dollar)
	{
		while (m < dollar)
		{
			if (*m++ == '*')
			{
				return true;
			}
		}
	}
	else if (strchr(m, '*'))
	{
		return true;
	}

	return false;
}

void
SV_VMU_OnGameMap(const char *map)
{
	if (VMU_IsNewUnit(map))
	{
		SV_VMU_StashWipe();
	}
	else if (sv.state == ss_game)
	{
		if (VMU_StashCurrent())
		{
			G_VMU_SetAutosaved(true);
		}
	}

	(void)map;
}

void
SV_VMU_OnFreshMap(void)
{
	SV_VMU_StashWipe();
	G_VMU_OnFreshMap();
}

/* Post-spawn (desde SV_CheckForSavegame): aplica pendiente o
   backtrack, y refresca el AUTO. Nunca fatal. */
void
SV_VMU_PostSpawn(void)
{
	static uint8_t unit[MKLU_MAX_MAPS * MKVL_MAX_PAYLOAD + 512];
	size_t ulen;
	int id;

	if (Cvar_VariableValue("deathmatch") || (maxclients->value != 1))
	{
		return;
	}

	if (sv.state != ss_game)
	{
		return;
	}

	if (!VMU_SpawnReady())
	{
		return;
	}

	id = mkvl_map_id(sv.name);

	if (vmu_pending)
	{
		char err[128] = {0};

		if ((id >= 0) && G_ApplyVMUSave(vmu_pending, vmu_pending_len,
			vmu_pending_world, err, sizeof(err)))
		{
			G_VMU_SetAutosaved(true);
			Com_Printf("VMU: save applied (%s).\n", sv.name);
		}
		else
		{
			Com_Printf("VMU: apply failed: %s.\n",
				err[0] ? err : "bad payload");
		}

		Z_Free(vmu_pending);
		vmu_pending = NULL;
		vmu_pending_len = 0;
	}
	else if (id >= 0)
	{
		size_t slen;
		const uint8_t *sp = VMU_StashGet((uint8_t)id, &slen);

		if (sp)
		{
			char err[128] = {0};

			/* backtrack: mundo del stash, jugador vivo */
			if (G_ApplyVMUSave(sp, slen, 1, err, sizeof(err)))
			{
				Com_Printf("VMU: backtrack %s restored.\n",
					sv.name);
			}
			else
			{
				Com_Printf("VMU: backtrack failed: %s.\n",
					err[0] ? err : "bad payload");
			}
		}
	}

	/* AUTO = estado al entrar (stash + mapa en curso) */
	if (!G_VMU_CanBuild())
	{
		return;
	}

	ulen = VMU_BuildUnit(unit, sizeof(unit), NULL);

	if (ulen > 0)
	{
		VMU_WriteFile(VMU_AUTO_SLOT, unit, ulen);
	}
}
