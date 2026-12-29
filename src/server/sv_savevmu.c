/*
 * Copyright (C) 2026 Makroncast
 *
 * VMU checkpoint saves: server-side transport (stash + commands).
 *
 * The format (MKVL/MKLU) plus build/apply live in game + common codec;
 * the storage transport (PC sidecar in save/<slot>/; DC VMS package,
 * CRC, slots) lives in fs_vmu.c. Here only: unit stash in zone,
 * user-facing messages and commands.
 * Without VMU/blocks/errors: message, never crash. Nothing is fatal.
 */

#include "header/server.h"
#include "../backends/sound/music/music_main.h"

/* Slot names follow the shared fs_vmu rules (API in filesystem.h).
   PC: save/<slot>/MKQ2U; DC: Q2_-prefixed UPPERCASE card name
   (Q2_SLOT0..7/Q2_AUTO/Q2_SYS, <=12 chars). Pre-Q2_ names are still
   read and are deleted on overwrite. */
#define VMU_AUTO_SLOT FS_VMU_AUTO_SLOT

/* Unit stash: per-map payloads in fixed BSS slots (cap 8, evict-oldest).
   Not zone: the DC managed heap sits near its cap during map loads
   (power2 peak ~2543/2560 KiB), so allocating stash payloads or the
   builder scratch from it failed and silently reset saved maps/saves. */
typedef struct
{
	int nmaps;
	uint8_t map_ids[MKLU_MAX_MAPS];
	uint8_t slot[MKLU_MAX_MAPS];
	uint8_t *pay[MKLU_MAX_MAPS];
	uint16_t lens[MKLU_MAX_MAPS];
	int skill;
	int serverflags;
} vmu_stash_t;

static uint8_t vmu_pay_pool[MKLU_MAX_MAPS][MKVL_MAX_PAYLOAD];
static uint8_t vmu_pay_used[MKLU_MAX_MAPS];
static uint8_t vmu_pending_buf[MKVL_MAX_PAYLOAD];

static vmu_stash_t vmu_stash;
static uint8_t *vmu_pending = NULL;	/* payload curmap pendiente */
static size_t vmu_pending_len = 0;
static int vmu_pending_world = 1;	/* 0 = full, 1 = world-only */
/* AUTO refresh deferred until the player exists (PostSpawn runs before
   the client reconnects and ClientBegin spawns the player edict). */
static qboolean vmu_auto_pending = false;

/* Payload build scratch. Unit serialization is built into a transient
   hunk-high block sized to the exact unit (see VMU_BuildUnitAlloc), so
   payload scratch, stash and unit buffer avoid the scarce zone. */
static uint8_t vmu_scratch[MKVL_MAX_PAYLOAD];

/* ------------------------------------------------------------------ */
/* stash                                                               */
/* ------------------------------------------------------------------ */

static int
VMU_PaySlotAlloc(void)
{
	int i;

	for (i = 0; i < MKLU_MAX_MAPS; i++)
	{
		if (!vmu_pay_used[i])
		{
			vmu_pay_used[i] = 1;
			return i;
		}
	}

	return -1;
}

static void
VMU_PaySlotFree(int slot)
{
	if ((slot >= 0) && (slot < MKLU_MAX_MAPS))
	{
		vmu_pay_used[slot] = 0;
	}
}

void
SV_VMU_StashWipe(void)
{
	int i;

	for (i = 0; i < vmu_stash.nmaps; i++)
	{
		VMU_PaySlotFree(vmu_stash.slot[i]);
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

/* Copies vmu_scratch[0..len) into the stash slot for map_id, updating
   the entry in place or evicting the oldest one when full. */
static int
VMU_StashPut(uint8_t map_id, size_t len)
{
	int idx, slot;

	if ((len == 0) || (len > MKVL_MAX_PAYLOAD))
	{
		return -1;
	}

	idx = VMU_StashFind(map_id);

	if (idx < 0)
	{
		if (vmu_stash.nmaps >= MKLU_MAX_MAPS)
		{
			/* evict-oldest: the real max unit is 7 */
			VMU_PaySlotFree(vmu_stash.slot[0]);
			memmove(&vmu_stash.pay[0], &vmu_stash.pay[1],
				sizeof(vmu_stash.pay[0]) * (MKLU_MAX_MAPS - 1));
			memmove(&vmu_stash.slot[0], &vmu_stash.slot[1],
				sizeof(vmu_stash.slot[0]) * (MKLU_MAX_MAPS - 1));
			memmove(&vmu_stash.map_ids[0], &vmu_stash.map_ids[1],
				MKLU_MAX_MAPS - 1);
			memmove(&vmu_stash.lens[0], &vmu_stash.lens[1],
				sizeof(vmu_stash.lens[0]) * (MKLU_MAX_MAPS - 1));
			vmu_stash.nmaps = MKLU_MAX_MAPS - 1;
		}

		slot = VMU_PaySlotAlloc();

		if (slot < 0)
		{
			return -1;
		}

		idx = vmu_stash.nmaps++;
		vmu_stash.slot[idx] = (uint8_t)slot;
	}
	else
	{
		slot = vmu_stash.slot[idx];
	}

	memcpy(vmu_pay_pool[slot], vmu_scratch, len);
	vmu_stash.pay[idx] = vmu_pay_pool[slot];
	vmu_stash.map_ids[idx] = map_id;
	vmu_stash.lens[idx] = (uint16_t)len;
	vmu_stash.skill = (int)Cvar_VariableValue("skill");
	vmu_stash.serverflags = G_VMU_ServerFlags() & 0xFF;

	return idx;
}

/* Stashes the current map (transitions and savevmu). */
static qboolean
VMU_StashCurrent(void)
{
	size_t len;
	int id;

	if (!VMU_SpawnReady())
	{
		return false;
	}

	id = mkvl_map_id(sv.name);

	if (id < 0)
	{
		return false;
	}

	len = G_BuildVMUSave(vmu_scratch, sizeof(vmu_scratch));

	if (len == 0)
	{
		return false;
	}

	return (VMU_StashPut((uint8_t)id, len) >= 0) ? true : false;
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
/* save transport adapter (fs_vmu)                                   */
/* ------------------------------------------------------------------ */

/* One-line summary of a unit payload for the refresh listing
   (never fatal: prints what it can, tags the rest). */
static void
VMU_Describe(const char *tag, const uint8_t *data, size_t len, int blocks)
{
	mkvl_unit_t u;

	if ((len == 9) && !memcmp(data, "MKQ2_SYS", 8))
	{
		Com_Printf("  %s (%d blocks): campaign finished flag\n",
			tag, blocks);
		return;
	}

	Mem_Zero(&u, sizeof(u));

	if ((mkvl_unit_parse(data, len, &u) != 0) || (u.curmap >= u.nmaps))
	{
		Com_Printf("  %s (%d blocks): not a Quake II save\n",
			tag, blocks);
		return;
	}

	if (u.map_ids[u.curmap] >= (uint8_t)mkvl_map_count)
	{
		Com_Printf("  %s (%d blocks): unknown map id\n", tag, blocks);
		return;
	}

	Com_Printf("  %s (%d blocks): skill %d maps %d cur %s\n", tag,
		blocks, u.skill, u.nmaps,
		mkvl_map_names[u.map_ids[u.curmap]]);
}

/* Save transport uses fs_vmu (fs_vmu.c; API in filesystem.h). This
   file only keeps the user-facing messages and the VMU save format
   logic above the transport. */
static int
VMU_ReadFile(const char *slot, uint8_t **out, size_t *outlen)
{
	int rc;

	/* VMU/SD reads block the frame: pause the music stream so the ring
	 * is not left looping stale audio, and resume it at the stored vol. */
	Music_Suspend();
	FS_VMU_WaitWrites();
	rc = FS_VMU_ReadFile(slot, out, outlen);
	Music_Resume();

	return rc;
}

#define VMU_TAG_AUTO 1
#define VMU_TAG_MANUAL 2
#define VMU_TAG_SYS 3
#define VMU_TAG_DELETE 4

static void
VMU_WriteReport(int rc, const fs_vmu_result_t *res)
{
	if (rc != FS_VMU_OK)
	{
		if (rc == FS_VMU_ERR_NO_CARD)
		{
			Com_Printf("VMU: no memory card.\n");
		}
		else if (rc == FS_VMU_ERR_NO_SPACE)
		{
			Com_Printf("VMU: need %d blocks, not enough free.\n",
				(int)res->blocks);
		}
		else if (rc == FS_VMU_ERR_NO_MEM)
		{
			Com_Printf("VMU: out of memory.\n");
		}
		else if (rc == FS_VMU_ERR_NOT_FOUND)
		{
			Com_Printf("VMU: no save in that slot.\n");
		}
		else if (rc == FS_VMU_ERR_OPEN)
		{
#ifdef PLATFORM_DC
			Com_Printf("VMU: write failed.\n");
#else
			Com_Printf("Couldn't write %s\n", res->path);
#endif
		}
		else if (rc == FS_VMU_ERR_WRITE)
		{
#ifdef PLATFORM_DC
			Com_Printf("VMU: write failed.\n");
#else
			Com_Printf("Couldn't write %s\n", res->path);
#endif
		}
		else
		{
			Com_Printf("VMU: write failed (%s).\n",
				FS_VMU_StatusName(rc));
		}
		return;
	}

#ifdef PLATFORM_DC
	Com_Printf("VMU: wrote %s (%d blocks).\n",
		res->path, (int)res->blocks);
#else
	Com_Printf("Wrote %s (%d blocks).\n",
		res->path, (int)res->blocks);
#endif
}

static void
VMU_ClientResult(const char *action, int ok)
{
	char cmd[64];

	Com_sprintf(cmd, sizeof(cmd), "ui_vmu_result %s %d\n", action, ok);
	Cbuf_AddText(cmd);
}

static qboolean
VMU_WriteFileSync(const char *slot, const uint8_t *data, size_t len)
{
	fs_vmu_result_t res;
	int rc;

	Music_Suspend();
	rc = FS_VMU_WriteFile(slot, sv.name, data, len, &res);
	Music_Resume();

	VMU_WriteReport(rc, &res);
	return rc == FS_VMU_OK;
}

static qboolean
VMU_WriteFileAsync(const char *slot, const uint8_t *data, size_t len, int tag)
{
	fs_vmu_result_t res;
	int rc;

	rc = FS_VMU_WriteFileAsync(slot, sv.name, data, len, tag);
	if (rc != FS_VMU_OK)
	{
		memset(&res, 0, sizeof(res));
		VMU_WriteReport(rc, &res);
		if (tag == VMU_TAG_MANUAL)
		{
			VMU_ClientResult("save", 0);
		}
		return false;
	}
	return true;
}

void
SV_VMU_PollWrites(void)
{
	fs_vmu_write_done_t done;

	while (FS_VMU_WritePoll(&done))
	{
		qboolean ok = (done.res.status == FS_VMU_OK);

		if (done.tag == VMU_TAG_DELETE)
		{
			if (ok)
			{
				Com_Printf("VMU: deleted slot %s.\n", done.slot);
			}
			else
			{
				VMU_WriteReport(done.res.status, &done.res);
			}
			continue;
		}

		VMU_WriteReport(done.res.status, &done.res);
		if (done.tag == VMU_TAG_MANUAL)
		{
			if (ok)
			{
				if (sv.state == ss_game)
				{
					G_VMU_SetAutosaved(true);
				}
				Com_Printf("Done.\n");
			}
			Cbuf_AddText(ok ? "ui_vmu_result save 1\n" :
				"ui_vmu_result save 0\n");
		}
	}
}

typedef struct
{
	fs_vmu_list_info_t *info;
	int header_printed;
} vmu_dir_ctx_t;

static void
VMU_DirHeader(vmu_dir_ctx_t *ctx)
{
	if (ctx->header_printed)
	{
		return;
	}
	ctx->header_printed = 1;
#ifdef PLATFORM_DC
	Com_Printf("VMU card %s: %d file(s), %d blocks free.\n",
		Cvar_VariableString("vmu_port"),
		ctx->info->files, ctx->info->free_blocks);
#endif
}

static void
VMU_DirEntry(void *user, const fs_vmu_entry_t *e)
{
	vmu_dir_ctx_t *ctx = (vmu_dir_ctx_t *)user;

	VMU_DirHeader(ctx);
	if (e->status != FS_VMU_OK)
	{
#ifdef PLATFORM_DC
		Com_Printf("  %s (%d blocks): can't read\n",
			e->name, e->blocks);
#endif
		return;
	}

	VMU_Describe(e->name, e->data, e->len, e->blocks);
}

/* Lists the save slots ("refresh list" menu button): per-file unit
   summary + free blocks on DC, save/ sidecars on PC. Per-slot details
   stay in vmu_check. */
static void
VMU_DirFiles(void)
{
	fs_vmu_list_info_t info;
	vmu_dir_ctx_t ctx;
	int rc;

	memset(&info, 0, sizeof(info));
	memset(&ctx, 0, sizeof(ctx));
	ctx.info = &info;

	Music_Suspend();
	FS_VMU_WaitWrites();
	rc = FS_VMU_List(VMU_DirEntry, &ctx, &info);
	Music_Resume();
#ifdef PLATFORM_DC
	if (rc == FS_VMU_ERR_NO_CARD)
	{
		Com_Printf("VMU: no memory card.\n");
		return;
	}
	if (rc != FS_VMU_OK)
	{
		Com_Printf("VMU: can't read directory.\n");
		return;
	}
	if (!ctx.header_printed)
	{
		VMU_DirHeader(&ctx);
	}
#else
	if (rc != FS_VMU_OK)
	{
		Com_Printf("VMU: no saves yet.\n");
		return;
	}
#endif
	Com_Printf("Use: vmu_check <slot> for details.\n");
}

/* ------------------------------------------------------------------ */
/* unit: stash + current map                                         */
/* ------------------------------------------------------------------ */

/* Builds the unit in a transient hunk-high block (32-byte aligned, exact
   unit length). The caller must Hunk_HighRelease(*mark_out) after the
   write call returns: fs_vmu copies the data synchronously (async job
   keeps its own packed VMS copy). */
static uint8_t *
VMU_BuildUnitAlloc(size_t *ulen_out, size_t *mark_out, int *curmap_out)
{
	mkvl_unit_t u;
	uint8_t *out;
	size_t curlen, need, ulen, mark;
	int id, idx, i;

	if (!ulen_out || !mark_out)
	{
		return NULL;
	}

	Mem_Zero(&u, sizeof(u));

	if (!VMU_SpawnReady() || (maxclients->value != 1) ||
		Cvar_VariableValue("deathmatch"))
	{
		return NULL;
	}

	id = mkvl_map_id(sv.name);

	if (id < 0)
	{
		Com_Printf("VMU: unknown map %s.\n", sv.name);
		return NULL;
	}

	curlen = G_BuildVMUSave(vmu_scratch, sizeof(vmu_scratch));

	if (curlen == 0)
	{
		Com_DPrintf("VMU: can't build save (dead? new map?).\n");
		return NULL;
	}

	/* the stash already holds the current map if a transition happened;
	   here the live state rules */
	idx = VMU_StashPut((uint8_t)id, curlen);

	if (idx < 0)
	{
		Com_Printf("VMU: unit full.\n");
		return NULL;
	}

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

	need = mkvl_unit_len(&u);

	if (need == 0)
	{
		return NULL;
	}

	mark = Hunk_HighMark();
	out = Hunk_HighAlloc(need);

	if (!out)
	{
		Com_Printf("VMU: out of memory building unit.\n");
		Hunk_HighRelease(mark);
		return NULL;
	}

	ulen = mkvl_unit_build(out, need, &u);

	if (ulen == 0)
	{
		Hunk_HighRelease(mark);
		return NULL;
	}

	*ulen_out = ulen;
	*mark_out = mark;

	if (curmap_out)
	{
		*curmap_out = idx;
	}

	return out;
}

/* ------------------------------------------------------------------ */
/* commands                                                            */
/* ------------------------------------------------------------------ */

void
SV_SaveVMU_f(void)
{
	char *slot;
	size_t ulen, mark;
	uint8_t *unit;

	if ((sv.state != ss_game) || sv.attractloop)
	{
		Com_Printf("You must be in a game to save.\n");
		VMU_ClientResult("save", 0);
		return;
	}

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: savevmu <slot>\n");
		VMU_ClientResult("save", 0);
		return;
	}

	if (Cvar_VariableValue("deathmatch") || (maxclients->value != 1))
	{
		Com_Printf("VMU saves are single player only.\n");
		VMU_ClientResult("save", 0);
		return;
	}

	if (!svs.clients ||
		!CL_EDICT(&svs.clients[0])->client ||
		(CL_EDICT(&svs.clients[0])->client->ps.stats[STAT_HEALTH] <= 0))
	{
		Com_Printf("\nCan't savegame while dead!\n");
		VMU_ClientResult("save", 0);
		return;
	}

	slot = Cmd_Argv(1);

	if (!FS_VMU_SlotSafe(slot) || FS_VMU_SlotReserved(slot))
	{
		Com_Printf("Bad slot (AUTO/SYS are reserved).\n");
		VMU_ClientResult("save", 0);
		return;
	}

	Com_Printf("Saving VMU game...\n");

	if (!G_VMU_CanBuild())
	{
		Com_Printf("\nCan't savegame while dead!\n");
		VMU_ClientResult("save", 0);
		return;
	}

	unit = VMU_BuildUnitAlloc(&ulen, &mark, NULL);

	if (!unit)
	{
		Com_Printf("VMU: build failed.\n");
		VMU_ClientResult("save", 0);
		return;
	}

	if (!VMU_WriteFileAsync(slot, unit, ulen, VMU_TAG_MANUAL))
	{
		Hunk_HighRelease(mark);
		return;
	}

	Hunk_HighRelease(mark);
}

/* Load: post-spawn (from CheckForSavegame) applies the pending. */
static void
VMU_DoLoad(const char *slot, int isauto)
{
	uint8_t *file = NULL;
	size_t flen = 0;
	mkvl_unit_t u;
	mkvl_save_t cur;
	int i, pslot, urc;
	char mapcmd[MAX_QPATH];
	char spot[MKVL_SPAWNPOINT_LEN];

	(void)isauto;

	if (VMU_ReadFile(slot, &file, &flen) != 0)
	{
		Com_Printf("VMU: no such save.\n");
		Cbuf_AddText("ui_vmu_result load 0\n");
		return;
	}

	Mem_Zero(&u, sizeof(u));

	urc = mkvl_unit_parse(file, flen, &u);

	if (urc != 0)
	{
		if (urc == -3)
		{
			Com_Printf("VMU: unsupported unit version.\n");
		}
		else
		{
			Com_Printf("VMU: corrupt save.\n");
		}
		Cbuf_AddText("ui_vmu_result load 0\n");

		goto freeret;
	}

	if ((u.nmaps == 0) || (u.nmaps > MKLU_MAX_MAPS) ||
		(u.curmap >= u.nmaps))
	{
		Com_Printf("VMU: corrupt save.\n");
		Cbuf_AddText("ui_vmu_result load 0\n");
		goto freeret;
	}

	/* gates before touching anything live */
	for (i = 0; i < u.nmaps; i++)
	{
		if ((u.map_ids[i] >= (uint8_t)mkvl_map_count) ||
			(mkvl_map_id(mkvl_map_names[u.map_ids[i]]) < 0) ||
			(u.lens[i] == 0) || (u.lens[i] > MKVL_MAX_PAYLOAD))
		{
			Com_Printf("VMU: unknown map id %d.\n", u.map_ids[i]);
			Cbuf_AddText("ui_vmu_result load 0\n");
			goto freeret;
		}
	}

	if (u.skill != (int)Cvar_VariableValue("skill"))
	{
		Cvar_ForceSet("skill", va("%d", u.skill));
	}

	/* stash = rest of the unit; pending = current map */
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

		pslot = VMU_PaySlotAlloc();

		if (pslot < 0)
		{
			break;
		}

		memcpy(vmu_pay_pool[pslot], u.payloads[i], u.lens[i]);
		vmu_stash.pay[vmu_stash.nmaps] = vmu_pay_pool[pslot];
		vmu_stash.slot[vmu_stash.nmaps] = (uint8_t)pslot;
		vmu_stash.map_ids[vmu_stash.nmaps] = u.map_ids[i];
		vmu_stash.lens[vmu_stash.nmaps] = u.lens[i];
		vmu_stash.nmaps++;
	}

	vmu_stash.skill = u.skill;
	vmu_stash.serverflags = u.serverflags;

	vmu_pending = vmu_pending_buf;
	memcpy(vmu_pending, u.payloads[u.curmap], u.lens[u.curmap]);
	vmu_pending_len = u.lens[u.curmap];
	vmu_pending_world = 0;	/* explicit load: full */

	/* spawnpoint from the parsed payload (never a raw +15: that
	   bypasses CRC/length checks) */
	Mem_Zero(&cur, sizeof(cur));
	Mem_Zero(spot, sizeof(spot));

	if (mkvl_parse(u.payloads[u.curmap], u.lens[u.curmap],
		&cur) == 0)
	{
		Q_strlcpy(spot, cur.spawnpoint, sizeof(spot));
	}
	else
	{
		Com_Printf("VMU: current payload corrupt, entry spawn.\n");
	}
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

	/* like the classic load: restart server and enter the map.
	   PreSpawn AFTER SV_InitGame: the restart runs ShutdownGame/
	   InitGame, which zeroes the game struct (serverflags with it).
	   Before it, the flags never reached the spawn. */
	SV_InitGame();
	G_VMU_PreSpawn(u.serverflags);
	sv.state = ss_dead; /* no guardes el nivel actual al cambiar */
	SV_Map(false, mapcmd, true, false);
	Q_strlcpy(svs.mapcmd, mapcmd, sizeof(svs.mapcmd));

freeret:
	FS_VMU_Free(file);
}

void
SV_LoadVMU_f(void)
{
	char *slot;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: loadvmu <slot>\n");
		VMU_ClientResult("load", 0);
		return;
	}

	if (Cvar_VariableValue("deathmatch") || (maxclients->value != 1))
	{
		Com_Printf("VMU saves are single player only.\n");
		VMU_ClientResult("load", 0);
		return;
	}

	slot = Cmd_Argv(1);

	if (!FS_VMU_SlotSafe(slot))
	{
		Com_Printf("Bad slot.\n");
		VMU_ClientResult("load", 0);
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
	mkvl_save_t s;
	const char *mapname;
	char *slot;
	int i, urc, prc, b, nbits, same;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: vmu_check <slot>\n");
		return;
	}

	slot = Cmd_Argv(1);

	if (!FS_VMU_SlotSafe(slot))
	{
		Com_Printf("Bad slot.\n");
		return;
	}

	if (VMU_ReadFile(slot, &file, &flen) != 0)
	{
		Com_Printf("VMU: can't read %s.\n", slot);
		return;
	}

	Mem_Zero(&u, sizeof(u));
	urc = mkvl_unit_parse(file, flen, &u);

	if (urc == -3)
	{
		Com_Printf("VMU: %s unsupported unit version.\n", slot);
		goto done;
	}

	if (urc != 0)
	{
		Com_Printf("VMU: %s corrupt.\n", slot);
		goto done;
	}

	Com_Printf("VMU %s (impl v%d): skill %d serverflags %02x maps %d cur %d\n",
		slot, VMU_IMPL_VERSION, u.skill, u.serverflags, u.nmaps, u.curmap);

	for (i = 0; i < u.nmaps; i++)
	{
		mapname = (u.map_ids[i] < (uint8_t)mkvl_map_count) ?
			mkvl_map_names[u.map_ids[i]] : "?";

		Com_Printf("  %s: payload %d B%s\n",
			mapname, u.lens[i],
			(i == u.curmap) ? " (cur)" : "");

		Mem_Zero(&s, sizeof(s));
		prc = mkvl_parse(u.payloads[i], u.lens[i], &s);

		if (prc == -3)
		{
			Com_Printf("    (payload version mismatch)\n");
			continue;
		}

		if (prc != 0)
		{
			Com_Printf("    (payload corrupt)\n");
			continue;
		}

		Com_Printf("    hp %d/%d weapon %d items %d mons %d ents %d k2 %d k5 %d k6 %d%s\n",
			s.health, s.max_health, s.weapon, s.itemcount,
			s.moncount, s.entcount, s.k2count, s.k5count,
			s.k6count, s.has_caps ? "" : " (no caps)");
		Com_Printf("    caps %d/%d/%d/%d/%d/%d%s\n",
			s.caps[0], s.caps[1], s.caps[2],
			s.caps[3], s.caps[4], s.caps[5],
			s.has_caps ? "" : " (defaults)");
		Com_Printf("    secrets %d goals %d%s\n",
			s.secrets, s.goals,
			s.has_stats ? "" : " (old save)");
		Com_Printf("    pflags %02x%s%s%s%s%s%s org %.0f %.0f %.0f yaw %.0f\n",
			s.pflags,
			(s.pflags & 1) ? " onground" : " air",
			(s.pflags & 2) ? " exact" : "",
			(s.pflags & 4) ? " duck" : "",
			(s.pflags & 8) ? " GOD" : "",
			(s.pflags & 16) ? " NOTARGET" : "",
			(s.pflags & 64) ? " NOCLIP" : "",
			s.porigin[0], s.porigin[1], s.porigin[2], s.yaw);

		if (s.moncount > 0)
		{
			int m;

			Com_Printf("    monsters:\n");

			for (m = 0; m < s.moncount && m < 40; m++)
			{
				const uint8_t *base = (const uint8_t *)s.mons +
					(size_t)m * MKVL_MONREC_SIZE;
				mkvl_mon_t mon;

				mkvl_decode_mon(base, &mon);
				Com_Printf("      #%d idx %d cls %d hp %d flags %d(%s%s%s) frame %d skin %d org %.0f %.0f %.0f yaw %.0f\n",
					m, mon.spawn_idx, mon.cls, mon.health,
					mon.mflags,
					(mon.mflags & 1) ? " aggro" : "",
					(mon.mflags & 2) ? " DEAD" : "",
					(mon.mflags & 8) ? " middeath" : "",
					mon.frame, mon.skin,
					mon.origin[0], mon.origin[1],
					mon.origin[2], mon.yaw);
			}

			if (s.moncount >= 40)
			{
				Com_Printf("      ... (%d more)\n",
					s.moncount - 40);
			}
		}

		if (s.k2count > 0)
		{
			int k;

			Com_Printf("    damaged walls:\n");

			for (k = 0; k < s.k2count && k < 16; k++)
			{
				const uint8_t *base = (const uint8_t *)s.k2 +
					(size_t)k * MKVL_K2REC_SIZE;
				size_t q = 1;
				int isok = 1;
				uint16_t idx, hp;

				mkvl_get_u8(base, &q, MKVL_K2REC_SIZE, &isok);
				idx = mkvl_get_u16(base, &q, MKVL_K2REC_SIZE, &isok);
				hp = mkvl_get_u16(base, &q, MKVL_K2REC_SIZE, &isok);

				if (isok)
				{
					Com_Printf("      #%d lump %d hp %d\n",
						k, idx, hp);
				}
			}
		}

		nbits = 0;
		same = VMU_SpawnReady() &&
			(mkvl_map_id(sv.name) == u.map_ids[i]);

		for (b = 0; b < s.entcount; b++)
		{
			if (!(s.mask[b >> 3] & (uint8_t)(1 << (b & 7))))
			{
				continue;
			}

			if (nbits < 40)
			{
				if (same)
				{
					const char *cn = G_VMU_LumpClass(b);

					Com_Printf("      bit %d: %s\n", b,
						cn ? cn : "?");
				}
				else
				{
					Com_Printf("      bit %d\n", b);
				}
			}

			nbits++;
		}

		Com_Printf("    changed bits: %d\n", nbits);
	}

done:
	FS_VMU_Free(file);
}

void
SV_StatVMU_f(void)
{
	G_VMU_Stat();
}

void
SV_AuditVMU_f(void)
{
	int dirty = G_VMU_Audit();

	(void)dirty;
}

/* Live CS_LIGHTS+style string for the VMU k11 records. */
const char *
SV_VMU_GetLightstyle(int style)
{
	if ((style < 0) || (CS_LIGHTS + style >= MAX_CONFIGSTRINGS))
	{
		return "";
	}

	return sv.configstrings[CS_LIGHTS + style];
}

#define VMU_TEST_SLOT "selftest"

/* Selftest roundtrip (vmu_selftest): game drops a quad + parks a
   timer/speaker, server saves to the selftest slot and reloads it,
   PostSpawn verifies. Catches build/apply regressions without
   playing (the mine4 rock/quad class of bugs). Async: the verify
   runs on the next spawn. */
static struct {
	int active;
	float qx, qy, qz;
	int timer_lump;
	int speaker_lump;
	int style_idx;
	char style_text[64];
} vmu_test;

void
SV_SelfTestVMU_f(void)
{
	size_t ulen, mark;
	uint8_t *unit;
	float q[3];
	int tl, sl, si, k5n, k10n, k11n;
	char stext[64];

	if (vmu_test.active)
	{
		Com_Printf("VMU selftest already running.\n");
		return;
	}

	if (sv.state != ss_game)
	{
		Com_Printf("You must be in a game to selftest.\n");
		return;
	}

	if (Cvar_VariableValue("deathmatch") || (maxclients->value != 1))
	{
		Com_Printf("VMU saves are single player only.\n");
		return;
	}

	if (!G_VMU_CanBuild())
	{
		Com_Printf("\nCan't selftest while dead!\n");
		return;
	}

	stext[0] = 0;

	if (!G_VMU_TestSetup(q, &tl, &sl, &si, stext, &k5n, &k10n, &k11n))
	{
		Com_Printf("VMU selftest: setup failed.\n");
		return;
	}

	unit = VMU_BuildUnitAlloc(&ulen, &mark, NULL);

	if (!unit)
	{
		Com_Printf("VMU selftest: save failed.\n");
		return;
	}

	if (!VMU_WriteFileSync(VMU_TEST_SLOT, unit, ulen))
	{
		Hunk_HighRelease(mark);
		Com_Printf("VMU selftest: save failed.\n");
		return;
	}

	Hunk_HighRelease(mark);

	vmu_test.active = 1;
	vmu_test.qx = q[0];
	vmu_test.qy = q[1];
	vmu_test.qz = q[2];
	vmu_test.timer_lump = tl;
	vmu_test.speaker_lump = sl;
	vmu_test.style_idx = si;
	Q_strlcpy(vmu_test.style_text, stext, sizeof(vmu_test.style_text));

	Com_Printf("VMU selftest: setup k5=%d k10=%d k11=%d (timer %d speaker %d style %d), reloading...\n",
		k5n, k10n, k11n, tl, sl, si);

	VMU_DoLoad(VMU_TEST_SLOT, 0);
}

/* "refresh list" menu button: per-file unit summary + free blocks
   (card on DC, save/ on PC). Per-slot details stay in vmu_check. */
void
SV_VMURefresh_f(void)
{
	VMU_DirFiles();
}

/* "details" menu button: per-file unit summary + free blocks. */
void
SV_VMUDir_f(void)
{
	VMU_DirFiles();
}

/* "continue..." menu entry: loads the AUTO checkpoint. */
void
SV_VMUContinue_f(void)
{
	if (Cvar_VariableValue("deathmatch") || (maxclients->value != 1))
	{
		Com_Printf("VMU saves are single player only.\n");
		VMU_ClientResult("load", 0);
		return;
	}

	Com_Printf("Loading VMU checkpoint...\n");
	VMU_DoLoad(VMU_AUTO_SLOT, 1);
}

/* SYS: global finished flag (written by the game on campaign
   completion; here the command is for testing). */
void
SV_FinishVMU_f(void)
{
	static const uint8_t sys[] = { 'M', 'K', 'Q', '2', '_', 'S', 'Y', 'S', 1 };

	VMU_WriteFileAsync(FS_VMU_SYS_SLOT, sys, sizeof(sys), VMU_TAG_SYS);
}

void
SV_DelVMU_f(void)
{
	char *slot;
	fs_vmu_result_t res;
	int rc;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: vmu_del <slot>\n");
		return;
	}
	slot = Cmd_Argv(1);
	if (!FS_VMU_SlotSafe(slot) || FS_VMU_SlotReserved(slot))
	{
		Com_Printf("Bad slot (AUTO/SYS are reserved).\n");
		return;
	}
	rc = FS_VMU_DeleteFileAsync(slot, VMU_TAG_DELETE);
	if (rc != FS_VMU_OK)
	{
		memset(&res, 0, sizeof(res));
		Q_strlcpy(res.path, slot, sizeof(res.path));
		VMU_WriteReport(rc, &res);
		return;
	}
	Com_Printf("Deleting VMU save %s...\n", slot);
}

/* ------------------------------------------------------------------ */
/* flow hooks (transitions and post-spawn)                          */
/* ------------------------------------------------------------------ */

/* Does the gamemap target open a new unit? (eouN.cin+*map$spot) */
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

	/* '*' before the $ (or the end) = new unit */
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
		VMU_StashCurrent();
	}

	/* A gamemap transition keeps the session (inventory/pers), even
	   across units: only a fresh `map` starts over (sv.state ss_dead,
	   then SV_InitGame resets the game struct). */
	if ((sv.state != ss_dead) &&
		!Cvar_VariableValue("deathmatch") && (maxclients->value == 1))
	{
		G_VMU_SetAutosaved(true);
	}
}

void
SV_VMU_OnFreshMap(void)
{
	SV_VMU_StashWipe();
	vmu_auto_pending = false;
	G_VMU_OnFreshMap();
}

/* Post-spawn (from SV_CheckForSavegame): applies pending or
   backtrack, and refreshes AUTO. Never fatal. Returns true if the
   VMU claimed this spawn (pending consumed or backtrack with hit):
   the caller must skip the classic .sav path to avoid mixing
   two systems (the classic ClearWorld would wipe the freshly
   restored world). */
qboolean
SV_VMU_PostSpawn(void)
{
	size_t ulen, mark;
	uint8_t *unit;
	int id;
	qboolean handled = false;

	vmu_auto_pending = false;

	if (Cvar_VariableValue("deathmatch") || (maxclients->value != 1))
	{
		return false;
	}

	if (sv.state != ss_game)
	{
		return false;
	}

	if (!VMU_SpawnReady())
	{
		return false;
	}

	id = mkvl_map_id(sv.name);

	if (vmu_pending)
	{
		char err[128] = {0};

		/* explicit load: the pending wins even if the
		   apply fails (fresh world + message, never a
		   classic frankenstein on top) */
		handled = true;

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

			/* backtrack with hit: the VMU claims the spawn */
			handled = true;

			/* backtrack: stash world, live player */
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

	/* AUTO = state on entry (stash + current map) */
	if (vmu_test.active)
	{
		char msg[128] = {0};
		float q[3];
		int ok = 0;

		vmu_test.active = 0;
		q[0] = vmu_test.qx;
		q[1] = vmu_test.qy;
		q[2] = vmu_test.qz;

		if (handled)
		{
			ok = G_VMU_TestVerify(q, vmu_test.timer_lump,
				vmu_test.speaker_lump, vmu_test.style_idx,
				vmu_test.style_text, msg, sizeof(msg));
		}
		else
		{
			Q_strlcpy(msg, "load did not apply", sizeof(msg));
		}

		Com_Printf("VMU selftest: %s (%s)\n",
			ok ? "PASS" : "FAIL", msg[0] ? msg : "?");
	}

	if (!G_VMU_CanBuild())
	{
		/* Fresh map spawn: SpawnEntities cleared the player edict;
		   ClientBegin recreates it after the reconnect. Refresh AUTO
		   on the first frame with a live player. */
		vmu_auto_pending = true;
		return handled;
	}

	unit = VMU_BuildUnitAlloc(&ulen, &mark, NULL);

	if (unit)
	{
		VMU_WriteFileAsync(VMU_AUTO_SLOT, unit, ulen, VMU_TAG_AUTO);
		Hunk_HighRelease(mark);
	}

	return handled;
}

/* Deferred AUTO refresh: runs once the reconnect spawned the player. */
void
SV_VMU_Frame(void)
{
	size_t ulen, mark;
	uint8_t *unit;

	if (!vmu_auto_pending)
	{
		return;
	}

	if ((sv.state != ss_game) || Cvar_VariableValue("deathmatch") ||
		(maxclients->value != 1) || !G_VMU_CanBuild())
	{
		return;
	}

	vmu_auto_pending = false;
	unit = VMU_BuildUnitAlloc(&ulen, &mark, NULL);

	if (unit)
	{
		VMU_WriteFileAsync(VMU_AUTO_SLOT, unit, ulen, VMU_TAG_AUTO);
		Hunk_HighRelease(mark);
	}
}

/* Classic `load`: drops the live VMU session (stash + pending)
   so a stale backtrack never applies over the freshly copied
   classic state in current/. */
void
SV_VMU_ResetLive(void)
{
	SV_VMU_StashWipe();

	vmu_pending = NULL;
	vmu_pending_len = 0;
	vmu_auto_pending = false;
}
