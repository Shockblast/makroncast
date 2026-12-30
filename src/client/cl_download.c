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
 * This file implements the game media download from the server
 *
 * =======================================================================
 */

#include "header/client.h"
#include "../backends/metrics/metrics_load.h"
#ifdef WITH_MCMD2
#include "../common/header/mcmd.h"
#endif

extern cvar_t *allow_download;
extern cvar_t *allow_download_players;
extern cvar_t *allow_download_models;
extern cvar_t *allow_download_sounds;
extern cvar_t *allow_download_maps;

extern int precache_check;
extern int precache_spawncount;
extern int precache_tex;
extern int precache_model_skin;

extern byte *precache_model;

/* Skin table of the model currently loaded for remote precache checks.
 * Kept here so a resumed download does not need to re-read the model;
 * supports both classic MD2 and cooked MCMD containers. */
static int precache_model_num_skins;
static int precache_model_skin_ofs;

static qboolean
CL_ParsePrecacheModelSkins(const byte *buf, int len, int *num_skins,
	int *ofs_skins)
{
	unsigned int magic;

	if (!buf || (len < 4))
	{
		return false;
	}

	magic = LittleLong(*(const unsigned int *)buf);

	if (magic == IDALIASHEADER)
	{
		const dmdl_t *p;
		int n, ofs;

		if (len < (int)sizeof(dmdl_t))
		{
			return false;
		}

		p = (const dmdl_t *)buf;
		if (LittleLong(p->version) != ALIAS_VERSION)
		{
			return false;
		}

		n = LittleLong(p->num_skins);
		ofs = LittleLong(p->ofs_skins);
		if ((n <= 0) || (ofs < 0) || (ofs > len) ||
			(n > (len - ofs) / MAX_SKINNAME))
		{
			return false;
		}
		if (n > MAX_MD2SKINS)
		{
			n = MAX_MD2SKINS; /* engine clamps extra skins */
		}

		*num_skins = n;
		*ofs_skins = ofs;
		return true;
	}

#ifdef WITH_MCMD2
	if (magic == MCMD_MAGIC)
	{
		const unsigned int *w = (const unsigned int *)buf;
		unsigned int ver;
		int n, ofs;

		if (len < MCMD_HEADER_SIZE)
		{
			return false;
		}

		ver = LittleLong(w[1]);
		if ((ver != MCMD_VERSION_1) && (ver != MCMD_VERSION_2) &&
			(ver != MCMD_VERSION_3))
		{
			return false;
		}

		/* LE u32 header fields: num_skins @32 (w[8]), ofs_skins @44 (w[11]). */
		n = (int)LittleLong(w[8]);
		ofs = (int)LittleLong(w[11]);
		if ((n <= 0) || (ofs < (int)(ver == MCMD_VERSION_3 ?
				MCMD_V3_HEADER_SIZE : MCMD_HEADER_SIZE)) ||
			(ofs > len) || (n > (len - ofs) / MAX_SKINNAME))
		{
			return false;
		}
		if (n > MAX_MD2SKINS)
		{
			n = MAX_MD2SKINS; /* Mod_LoadMCMD2 clamps extra skins */
		}

		*num_skins = n;
		*ofs_skins = ofs;
		return true;
	}
#endif /* WITH_MCMD2 */

	return false;
}

/* UI atlas lookup (refresh/r_image.c): pure query, NULL when the atlas
   is disabled or not initialized. Lets the precache downloader skip
   loose pics/ that the atlas already covers (cooked discs ship only
   the atlas, so without this every HUD icon ends in a failed download). */
struct image_s;
extern struct image_s *R_FindImageAtlas(const char *name);

// Forces all downloads to UDP.
static qboolean forceudp;

// Gives HTTP downloads a second chance after
// we've fallen trough to UDP downloads.
static qboolean httpSecondChance = true;

/* This - and some more code down below - is the 'Crazy Fallback
   Magic'. First we're trying to download all files over HTTP with
   r1q2-style URLs. If we encountered errors we reset the complete
   precacher state and retry with HTTP and q2pro-style URLs. If we
   still got errors we're falling back to UDP. So:
     - 0: Virgin state, r1q2-style URLs.
     - 1: Second iteration, q2pro-style URL.
     - 3: Third iteration, UDP downloads. */
static unsigned int precacherIteration;

/* Another quirk: Don't restart texture downloading from the beginning,
   instead continue after the last requested texture. This is used to
   skip over a texture missing on the server. */
static qboolean dont_restart_texture_stage;

#if ENABLE_METRICS
/* Texcheck loop total. The per-iteration mload_t0 reset below means a
 * phase row would only show the last slice; accumulate the whole loop
 * instead (survives download resumes across frames). Reset together
 * with precache_tex at TEXTURE_CNT entry. */
static unsigned mload_tex_total_ms;
#endif

// r1q2 searches the global filelist at /, q2pro at /gamedir...
static qboolean gamedirForFilelist;

static const char *env_suf[6] = {"rt", "bk", "lf", "ft", "up", "dn"};

#define PLAYER_MULT 5

/* ENV_CNT is map load, ENV_CNT+1 is first env map */
#define ENV_CNT (CS_PLAYERSKINS + MAX_CLIENTS * PLAYER_MULT)
#define TEXTURE_CNT (ENV_CNT + 7)

/* Listen/local servers share our filesystem: no client-side miss can be
 * downloaded from the server. Used to skip the whole existence/skin-sniff
 * pass (which otherwise zone-loads every model just to read its skin list). */
static qboolean
CL_IsLocalServer(void)
{
	return (!strcmp(cls.servername, "localhost") ||
		!strcmp(cls.servername, "127.0.0.1")) ? true : false;
}

void
CL_RequestNextDownload(void)
{
	unsigned int map_checksum; /* for detecting cheater maps */
	char fn[MAX_OSPATH];
	qboolean local_server;
	int mload_size;
#if ENABLE_METRICS
	int mload_t0;
	/* Re-entrancy detector (1 = single pass). */
#endif

	local_server = CL_IsLocalServer();

	if (precacherIteration == 0)
	{
#if USE_CURL
		// r1q2-style URLs.
		Q_strlcpy(dlquirks.gamedir, cl.gamedir, sizeof(dlquirks.gamedir));
#endif
	}
	else if (precacherIteration == 1)
	{
#if USE_CURL
		// q2pro-style URLs.
		if (cl.gamedir[0] == '\0')
		{
			Q_strlcpy(dlquirks.gamedir, BASEDIRNAME, sizeof(dlquirks.gamedir));
		}
		else
		{
			Q_strlcpy(dlquirks.gamedir, cl.gamedir, sizeof(dlquirks.gamedir));
		}

		// Force another try with the filelist.
		dlquirks.filelist = true;
		gamedirForFilelist = true;
#endif
	}
	else if (precacherIteration == 2)
	{
		// UDP Fallback.
		forceudp = true;
	}
	else
	{
		// Cannot get here.
		assert(1 && "Recursed from UDP fallback case");
	}


	if (cls.state != ca_connected)
	{
		return;
	}

	if ((!allow_download->value || local_server) &&
	    (precache_check < ENV_CNT))
	{
		precache_check = ENV_CNT;
	}

	if (precache_check == CS_MODELS)
	{
		precache_check = CS_MODELS + 2;

#if ENABLE_METRICS
		/* Section-entry breadcrumb (t0 only, 0 ms).
		 * Dedup keeps the first pass; later maps reset the table. */
		MLOAD_Record(MLOAD_PHASE, "phase:at-models", 0, 0);
#endif

		if (allow_download_maps->value)
		{
			if (!CL_CheckOrDownloadFile(cl.configstrings[CS_MODELS + 1]))
			{
				return; /* started a download */
			}
		}
	}

	if ((precache_check >= CS_MODELS) &&
		(precache_check < CS_MODELS + MAX_MODELS))
	{
		if (allow_download_models->value)
		{
			while (precache_check < CS_MODELS + MAX_MODELS &&
				   cl.configstrings[precache_check][0])
			{
				if ((cl.configstrings[precache_check][0] == '*') ||
					(cl.configstrings[precache_check][0] == '#'))
				{
					precache_check++;
					continue;
				}

				if (precache_model_skin == 0)
				{
					if (!CL_CheckOrDownloadFile(cl.configstrings[precache_check]))
					{
						precache_model_skin = 1;
						return; /* started a download */
					}

					precache_model_skin = 1;
				}

#ifdef USE_CURL
				/* Wait for the models to download before checking * skins. */
				if (CL_PendingHTTPDownloads())
				{
					return;
				}
#endif

				/* checking for skins in the model */
				if (!precache_model)
				{
#if ENABLE_METRICS
					/* Phantom read: full model load just to enumerate
					 * skin names for the downloader. Timed separately
					 * (":sniff" suffix so dedup keeps the real
					 * registration row too). Only the local,
					 * no-download path records: download resumes
					 * return early below. */
					mload_t0 = Sys_Milliseconds();
#endif
					mload_size = FS_LoadFile(cl.configstrings[precache_check],
							(void **)&precache_model);
#if ENABLE_METRICS
					if ((mload_size > 0) && precache_model)
					{
						MLOAD_Record(MLOAD_MODEL,
							va("%s:sniff",
								cl.configstrings[precache_check]),
							(unsigned)mload_size,
							(unsigned)(Sys_Milliseconds() - mload_t0));
					}
#endif

					precache_model_num_skins = 0;
					precache_model_skin_ofs = 0;

					if (!precache_model || (mload_size <= 0))
					{
						if (precache_model)
						{
							FS_FreeFile(precache_model);
							precache_model = 0;
						}
						precache_model_skin = 0;
						precache_check++;
						continue; /* couldn't load it */
					}

					if (!CL_ParsePrecacheModelSkins(precache_model,
							mload_size, &precache_model_num_skins,
							&precache_model_skin_ofs))
					{
						/* not an alias/MCMD model */
						FS_FreeFile(precache_model);
						precache_model = 0;
						precache_model_skin = 0;
						precache_model_num_skins = 0;
						precache_model_skin_ofs = 0;
						precache_check++;
						continue;
					}
				}

				while (precache_model_skin - 1 < precache_model_num_skins)
				{
					if (!CL_CheckOrDownloadFile((char *)precache_model +
								precache_model_skin_ofs +
								(precache_model_skin - 1) * MAX_SKINNAME))
					{
						precache_model_skin++;
						return; /* started a download */
					}

					precache_model_skin++;
				}

				if (precache_model)
				{
					FS_FreeFile(precache_model);
					precache_model = 0;
				}

				precache_model_skin = 0;
				precache_model_num_skins = 0;
				precache_model_skin_ofs = 0;

				precache_check++;
			}
		}

		precache_check = CS_SOUNDS;
	}

	if ((precache_check >= CS_SOUNDS) &&
		(precache_check < CS_SOUNDS + MAX_SOUNDS))
	{
#if ENABLE_METRICS
		MLOAD_Record(MLOAD_PHASE, "phase:at-sounds", 0, 0);
#endif
		if (allow_download_sounds->value)
		{
			if (precache_check == CS_SOUNDS)
			{
				precache_check++;
			}

			while (precache_check < CS_SOUNDS + MAX_SOUNDS &&
				   cl.configstrings[precache_check][0])
			{
				if (cl.configstrings[precache_check][0] == '*')
				{
					precache_check++;
					continue;
				}

				Com_sprintf(fn, sizeof(fn), "sound/%s",
						cl.configstrings[precache_check++]);

				if (!CL_CheckOrDownloadFile(fn))
				{
					return; /* started a download */
				}
			}
		}

		precache_check = CS_IMAGES;
	}

	if ((precache_check >= CS_IMAGES) &&
		(precache_check < CS_IMAGES + MAX_IMAGES))
	{
#if ENABLE_METRICS
		MLOAD_Record(MLOAD_PHASE, "phase:at-images", 0, 0);
#endif
		if (precache_check == CS_IMAGES)
		{
			precache_check++;
		}

		while (precache_check < CS_IMAGES + MAX_IMAGES &&
			   cl.configstrings[precache_check][0])
		{
			/* Cooked UI lives in ui_atlas, not as loose pics/ files:
			   skip anything the atlas already resolves (bare
			   configstring name, no extension). Falls through to
			   the download when the atlas is off or missing it. */
			if (R_FindImageAtlas(cl.configstrings[precache_check]) != NULL)
			{
				precache_check++;
				continue;
			}

			Com_sprintf(fn, sizeof(fn), "pics/%s.pcx",
					cl.configstrings[precache_check++]);

			if (!CL_CheckOrDownloadFile(fn))
			{
				return; /* started a download */
			}
		}

		precache_check = CS_PLAYERSKINS;
	}

	/* skins are special, since a player has three
	   things to download:  model, weapon model and
	   skin so precache_check is now *3 */
	if ((precache_check >= CS_PLAYERSKINS) &&
		(precache_check < CS_PLAYERSKINS + MAX_CLIENTS * PLAYER_MULT))
	{
#if ENABLE_METRICS
		MLOAD_Record(MLOAD_PHASE, "phase:at-skins", 0, 0);
#endif
		if (allow_download_players->value)
		{
			while (precache_check < CS_PLAYERSKINS + MAX_CLIENTS * PLAYER_MULT)
			{
				int i, n;
				char model[MAX_QPATH], skin[MAX_QPATH], *p;

				i = (precache_check - CS_PLAYERSKINS) / PLAYER_MULT;
				n = (precache_check - CS_PLAYERSKINS) % PLAYER_MULT;

				if (!cl.configstrings[CS_PLAYERSKINS + i][0])
				{
					precache_check = CS_PLAYERSKINS + (i + 1) * PLAYER_MULT;
					continue;
				}

				if ((p = strchr(cl.configstrings[CS_PLAYERSKINS + i], '\\')) != NULL)
				{
					p++;
				}
				else
				{
					p = cl.configstrings[CS_PLAYERSKINS + i];
				}

				Q_strlcpy(model, p, sizeof(model));

				p = strchr(model, '/');

				if (!p)
				{
					p = strchr(model, '\\');
				}

				if (p)
				{
					*p++ = 0;
					Q_strlcpy(skin, p, sizeof(skin));
				}

				else
				{
					*skin = 0;
				}

				switch (n)
				{
					case 0: /* model */
						Com_sprintf(fn, sizeof(fn), "players/%s/tris.md2", model);

						if (!CL_CheckOrDownloadFile(fn))
						{
							precache_check = CS_PLAYERSKINS + i * PLAYER_MULT + 1;
							return;
						}

						n++;
						/* fall through */

					case 1: /* weapon model */
						Com_sprintf(fn, sizeof(fn), "players/%s/weapon.md2", model);

						if (!CL_CheckOrDownloadFile(fn))
						{
							precache_check = CS_PLAYERSKINS + i * PLAYER_MULT + 2;
							return;
						}

						n++;
						/* fall through */

					case 2: /* weapon skin */
						Com_sprintf(fn, sizeof(fn), "players/%s/weapon.pcx", model);

						if (!CL_CheckOrDownloadFile(fn))
						{
							precache_check = CS_PLAYERSKINS + i * PLAYER_MULT + 3;
							return;
						}

						n++;
						/* fall through */

					case 3: /* skin */
						Com_sprintf(fn, sizeof(fn), "players/%s/%s.pcx", model, skin);

						if (!CL_CheckOrDownloadFile(fn))
						{
							precache_check = CS_PLAYERSKINS + i * PLAYER_MULT + 4;
							return;
						}

						n++;
						/* fall through */

					case 4: /* skin_i */
						Com_sprintf(fn, sizeof(fn), "players/%s/%s_i.pcx", model, skin);

						if (!CL_CheckOrDownloadFile(fn))
						{
							precache_check = CS_PLAYERSKINS + i * PLAYER_MULT + 5;
							return; /* started a download */
						}

						/* move on to next model */
						precache_check = CS_PLAYERSKINS + (i + 1) * PLAYER_MULT;
				}
			}
		}
	}


#ifdef USE_CURL
	/* Wait for pending downloads. */
	if (CL_PendingHTTPDownloads())
	{
		return;
	}


	if (dlquirks.error)
	{
		dlquirks.error = false;

		/* Mkay, there were download errors. Let's start over. */
		precacherIteration++;
		CL_ResetPrecacheCheck();
		CL_RequestNextDownload();
		return;
	}
#endif

	/* precache phase completed */
	if (!dont_restart_texture_stage)
	{
		precache_check = ENV_CNT + 1;
	}

	Mem_Zero(cl.model_clip, sizeof(cl.model_clip));
#if ENABLE_METRICS
	/* Split the unattributed MAP window into MLOAD phase rows. */
	mload_t0 = Sys_Milliseconds();
#endif
	CM_LoadMap(cl.configstrings[CS_MODELS + 1], true, &map_checksum);
#if ENABLE_METRICS
	MLOAD_Record(MLOAD_PHASE, "phase:cmclient", 0,
		(unsigned)(Sys_Milliseconds() - mload_t0));
#endif

	if (map_checksum != (int)strtol(cl.configstrings[CS_MAPCHECKSUM], (char **)NULL, 10))
	{
		Com_Error(ERR_DROP, "Local map version differs from server: %i != '%s'\n",
				map_checksum, cl.configstrings[CS_MAPCHECKSUM]);
		return;
	}

	if ((precache_check > ENV_CNT) && (precache_check < TEXTURE_CNT))
	{
#if ENABLE_METRICS
		MLOAD_Record(MLOAD_PHASE, "phase:at-env", 0, 0);
		mload_t0 = Sys_Milliseconds();
#endif
		if (allow_download->value && allow_download_maps->value &&
		    !local_server)
		{
			while (precache_check < TEXTURE_CNT)
			{
				int n = precache_check++ - ENV_CNT - 1;

				Com_sprintf(fn, sizeof(fn), "env/%s%s.pcx",
						cl.configstrings[CS_SKY], env_suf[n]);

				if (!CL_CheckOrDownloadFile(fn))
				{
					return;
				}
			}
		}

		precache_check = TEXTURE_CNT;
#if ENABLE_METRICS
		MLOAD_Record(MLOAD_PHASE, "phase:envcheck", 0,
			(unsigned)(Sys_Milliseconds() - mload_t0));
#endif
	}

	if (precache_check == TEXTURE_CNT)
	{
		precache_check = TEXTURE_CNT + 1;
		precache_tex = 0;
#if ENABLE_METRICS
		/* Reset with the loop cursor: download resumes re-enter below
		 * and must keep accumulating, not restart the total. */
		mload_tex_total_ms = 0;
#endif
	}

	/* confirm existance of textures, download any that don't exist.
	 * The localhost skip lives in CL_CheckOrDownloadFile (single
	 * point for all precache loops); here just the download gates. */
	if (precache_check == TEXTURE_CNT + 1)
	{
		extern int numtexinfo;
		extern mapsurface_t *map_surfaces;

		if (allow_download->value && allow_download_maps->value &&
		    !local_server)
		{
			while (precache_tex < numtexinfo)
			{
				char fn[MAX_OSPATH];

				Com_sprintf(fn, sizeof(fn), "textures/%s.wal",
						map_surfaces[precache_tex++].rname);

#if ENABLE_METRICS
				/* Per-check cost (N + avg). */
				mload_t0 = Sys_Milliseconds();
#endif
				if (!CL_CheckOrDownloadFile(fn))
				{
					return; /* started a download */
				}
#if ENABLE_METRICS
				mload_tex_total_ms += (unsigned)(Sys_Milliseconds() - mload_t0);
#endif
			}
		}
#if ENABLE_METRICS
		MLOAD_Record(MLOAD_PHASE, "phase:texcheck", 0, mload_tex_total_ms);
#endif

		precache_check = TEXTURE_CNT + 999;
	}

#ifdef USE_CURL
	/* Wait for pending downloads. */
	if (CL_PendingHTTPDownloads())
	{
		return;
	}
#endif

	/* This map is done, start over for next map. */
	forceudp = false;
	precacherIteration = 0;
	gamedirForFilelist = false;
	httpSecondChance = true;
	dont_restart_texture_stage = false;

#ifdef USE_CURL
	dlquirks.filelist = true;
#endif

#if ENABLE_METRICS
	/* Baseline set here (not reused): re-entrant across download frames. */
	mload_t0 = Sys_Milliseconds();
#endif
	CL_RegisterSounds();
#if ENABLE_METRICS
	MLOAD_Record(MLOAD_PHASE, "phase:sounds", 0,
		(unsigned)(Sys_Milliseconds() - mload_t0));
	mload_t0 = Sys_Milliseconds();
#endif
	CL_PrepRefresh();
#if ENABLE_METRICS
	MLOAD_Record(MLOAD_PHASE, "phase:refresh", 0,
		(unsigned)(Sys_Milliseconds() - mload_t0));
#endif

	/* ensure ClientUserinfoChanged is called on reconnect
	   and player skin config string gets broadcasted */
	userinfo_modified = true;

	MSG_WriteByte(&cls.netchan.message, clc_stringcmd);
	MSG_WriteString(&cls.netchan.message, va("begin %i\n", precache_spawncount));
	cls.forcePacket = true;
}

void
CL_DownloadFileName(char *dest, int destlen, char *fn)
{
	if (strncmp(fn, "players", 7) == 0)
	{
#ifdef PLATFORM_DC
		/* DC has no reliable cwd (the loader may start us anywhere);
		 * BASEDIRNAME-relative writes landed outside the game tree.
		 * Use the detected workdir + baseq2 explicitly. */
		char work[MAX_OSPATH];
		Sys_GetWorkDir(work, sizeof(work));
		Com_sprintf(dest, destlen, "%s/%s/%s", work, BASEDIRNAME, fn);
#else
		Com_sprintf(dest, destlen, "%s/%s", BASEDIRNAME, fn);
#endif
	}

	else
	{
		Com_sprintf(dest, destlen, "%s/%s", FS_Gamedir(), fn);
	}
}

/*
 * Returns true if a file is filtered and
 * should not be downloaded, false otherwise.
 */
static qboolean
CL_DownloadFilter(const char *filename)
{
	size_t i;
	char norm[MAX_OSPATH] = {0};
	static const char *extensions[] = {
		".dll",
		".dylib",
		".lib",
		".so",
		".a",
		NULL,
	};

	/* Validate the normalized form: interior "/dir/../" collapses,
	 * so stock paths like "tank/../ctank/skin.pcx" stop tripping the
	 * traversal guard, while real escapes keep a leading ".." (or "/",
	 * ":") and are rejected exactly as before. The message still shows
	 * the original name for traceability. */
	COM_NormalizePath(filename, norm, sizeof(norm), false);

	if ((*norm == '.') || (*norm == '/') || (*norm == '\0') || strchr(norm, ':') || strstr(norm, ".."))
	{
		Com_Printf("Refusing to download a path containing '..' or ':' or starting with '.' or '/': %s\n", filename);
		return true;
	}

	for (i = 0; extensions[i]; i++)
	{
		if (strstr(norm, extensions[i]))
		{
			Com_Printf("Refusing to download a path containing '%s': %s\n", extensions[i], filename);
			return true;
		}
	}

	/* Most setups leave cl_nodownload_list empty: skip the per-file
	 * allocation/strtok walk entirely in that common case. */
	if (cl_nodownload_list && cl_nodownload_list->string &&
		cl_nodownload_list->string[0])
	{
		char *nodownload = strdup(cl_nodownload_list->string);
		if (nodownload)
		{
			char *nodownload_token = strtok(nodownload, " ");
			while (nodownload_token != NULL)
			{
				if (Q_strcasestr(filename, nodownload_token))
				{
					Com_Printf("Filename is filtered by cl_nodownload_list: %s\n", filename);
					free(nodownload);
					return true;
				}
				nodownload_token = strtok(NULL, " ");
			}
			free(nodownload);
		}
	}

	if (FS_FileExists(norm))
	{
		/* it exists, no need to download */
		return true;
	}

	return false;
}

/*
 * Returns true if the file exists, otherwise it attempts
 * to start a download from the server.
 */
qboolean
CL_CheckOrDownloadFile(const char *filename)
{
	FILE *fp;
	char name[MAX_OSPATH];
	char norm[MAX_OSPATH];

	/* Listen servers share our filesystem (single player and local
	 * coop): a client-side miss is equally a server-side miss, so no
	 * download could succeed. Skip every existence probe, temp-file
	 * check and download attempt; the real load (sniff / R_FindImage
	 * / S_LoadSound) fails gracefully on truly missing files.
	 * Remote servers are unaffected (servername differs). */
	if (CL_IsLocalServer())
	{
		return true;
	}

	if (CL_DownloadFilter(filename))
	{
		return true;
	}

	/* Canonicalize once for HTTP/UDP requests, temp files and the final
	 * rename. Stock MD2 skin names carry a cross-folder ".." segment
	 * (models/monsters/tank/../ctank/skin.pcx); writing that literal
	 * path trips FS_CreatePath and breaks COM_StripExtension (stops at
	 * the first dot). */
	COM_NormalizePath(filename, norm, sizeof(norm), false);
	filename = norm;

#ifdef USE_CURL
	if (!forceudp)
	{
		if (CL_QueueHTTPDownload(filename, gamedirForFilelist))
		{
			/* We return true so that the precache check
			   keeps feeding us more files. Since we have
			   multiple HTTP connections we want to
			   minimize latency and be constantly sending
			   requests, not one at a time. */
			return true;
		}
	}
	else
	{
		/* There're 2 cases:
			- forceudp was set after a 404. In this case we
			  want to retry that single file over UDP and
			  all later files over HTTP.
			- forceudp was set after another error code.
			  In that case the HTTP code aborts all HTTP
			  downloads and CL_QueueHTTPDownload() returns
			  false. */
		forceudp = false;

		/* This is one of the nasty special cases. A r1q2
		   server might miss only one file. This missing
		   file may lead to a fallthrough to q2pro URLs,
		   since it isn't a q2pro server all files would
		   yield error 404 and we're falling back to UDP
		   downloads. To work around this we need to start
		   over with the r1q2 case and see what happens.
		   But we can't do that unconditionally, because
		   we would run in endless loops r1q2 -> q2pro ->
		   UDP -> r1q2. So hack in a variable that allows
		   for one and only one second chance. If the r1q2
		   server is missing more than file we've lost and
		   we're doing unnecessary UDP downloads. */
		if (httpSecondChance)
		{
			precacherIteration = 0;
			httpSecondChance = false;
		}
	}
#endif
	Q_strlcpy(cls.downloadname, filename, sizeof(cls.downloadname));

	/* download to a temp name, and only rename
	   to the real name when done, so if interrupted
	   a runt file wont be left */
	COM_StripExtension(cls.downloadname, cls.downloadtempname);
	Q_strlcat(cls.downloadtempname, ".tmp", sizeof(cls.downloadtempname));

	/* check to see if we already have a tmp for this
	   file, if so, try to resume and open the file if
	   not opened yet */
	CL_DownloadFileName(name, sizeof(name), cls.downloadtempname);

	fp = IO_FOpen(name, "r+b");

	if (fp)
	{
		/* it exists */
		int len;
		IO_FSeek(fp, 0, SEEK_END);
		len = IO_FTell(fp);

		cls.download = fp;

		/* give the server an offset to start the download */
		Com_Printf("Resuming %s\n", cls.downloadname);
		MSG_WriteByte(&cls.netchan.message, clc_stringcmd);
		MSG_WriteString(&cls.netchan.message, va("download %s %i", cls.downloadname, len));
	}
	else
	{
		Com_Printf("Downloading %s\n", cls.downloadname);
		MSG_WriteByte(&cls.netchan.message, clc_stringcmd);
		MSG_WriteString(&cls.netchan.message, va("download %s", cls.downloadname));
	}

	/* Download actually started (resume or fresh): the wait that
	 * follows (server roundtrips / HTTP) is invisible in the per-file
	 * rows, so count starts to tell stats apart from transfers. */
	cls.downloadnumber++;
	cls.forcePacket = true;

	return false;
}

/*
 * Request a download from the server
 */
void
CL_Download_f(void)
{
	char filename[MAX_OSPATH];
	char norm[MAX_OSPATH];

	if (Cmd_Argc() != 2)
	{
		Com_Printf("Usage: download <filename>\n");
		return;
	}

	Com_sprintf(filename, sizeof(filename), "%s", Cmd_Argv(1));

	if (CL_DownloadFilter(filename))
	{
		return;
	}

	COM_NormalizePath(filename, norm, sizeof(norm), false);
	Q_strlcpy(cls.downloadname, norm, sizeof(cls.downloadname));
	Com_Printf("Downloading %s\n", cls.downloadname);

	/* download to a temp name, and only rename
	   to the real name when done, so if interrupted
	   a runt file wont be left */
	COM_StripExtension(cls.downloadname, cls.downloadtempname);
	Q_strlcat(cls.downloadtempname, ".tmp", sizeof(cls.downloadtempname));

	MSG_WriteByte(&cls.netchan.message, clc_stringcmd);
	MSG_WriteString(&cls.netchan.message, va("download %s", cls.downloadname));

	cls.downloadnumber++;
}

/*
 * A download message has been received from the server
 */
void
CL_ParseDownload(void)
{
	char name[MAX_OSPATH];
	int r, percent, size;
	static qboolean second_try;

	/* read the data */
	size = MSG_ReadShort(&net_message);
	percent = MSG_ReadByte(&net_message);

	if (size == -1)
	{
		Com_Printf("Server does not have this file.\n");

		if (cls.download)
		{
			/* if here, we tried to resume a
			 * file but the server said no */
			IO_FClose(cls.download);
			cls.download = NULL;
		}

		if (second_try)
		{
			precache_check++;
			dont_restart_texture_stage = true;
			second_try = false;
		}
		else
		{
			second_try = true;
		}

		CL_RequestNextDownload();
		return;
	}

	second_try = false;

	if ((size < 0) || (size > net_message.cursize - net_message.readcount))
	{
		if (cls.download)
		{
			IO_FClose(cls.download);
			cls.download = NULL;
		}
		Com_Error(ERR_DROP, "%s: bad download size %d", __func__, size);
		return;
	}
	if ((percent < 0) || (percent > 100))
	{
		if (cls.download)
		{
			IO_FClose(cls.download);
			cls.download = NULL;
		}
		Com_Error(ERR_DROP, "%s: bad download percent %d", __func__, percent);
		return;
	}

	/* open the file if not opened yet */
	if (!cls.download)
	{
		CL_DownloadFileName(name, sizeof(name), cls.downloadtempname);

		FS_CreatePath(name);

		cls.download = IO_FOpen(name, "wb");

		if (!cls.download)
		{
			net_message.readcount += size;
			Com_Printf("Failed to open %s\n", cls.downloadtempname);
			CL_RequestNextDownload();
			return;
		}
	}

	IO_FWrite(net_message.data + net_message.readcount, 1, size, cls.download);
	net_message.readcount += size;

	if (percent != 100)
	{
		/* request next block */
		cls.downloadpercent = percent;

		MSG_WriteByte(&cls.netchan.message, clc_stringcmd);
		SZ_Print(&cls.netchan.message, "nextdl");
		cls.forcePacket = true;
	}
	else
	{
		char oldn[MAX_OSPATH];
		char newn[MAX_OSPATH];

		IO_FClose(cls.download);

		/* rename the temp file to it's final name */
		CL_DownloadFileName(oldn, sizeof(oldn), cls.downloadtempname);
		CL_DownloadFileName(newn, sizeof(newn), cls.downloadname);
		r = Sys_Rename(oldn, newn);

		if (r)
		{
			Com_Printf("failed to rename.\n");
		}

		cls.download = NULL;
		cls.downloadpercent = 0;

		/* get another file if needed */
		CL_RequestNextDownload();
	}
}

