/*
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
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307,
 * USA.
 *
 * =======================================================================
 *
 * This file implements an interface to stb_vorbis.c for decoding
 * OGG/Vorbis files. Strongly spoken this file isn't part of the sound
 * system but part of the main client. It justs converts Vorbis streams
 * into normal, raw Wave stream which are injected into the backends as
 * if they were normal "raw" samples. At this moment only background
 * music playback and in theory .cin movie file playback is supported.
 *
 * =======================================================================
 */

/*
 * Makroncast - music_main.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include <errno.h>
#include <dirent.h>
#include "../../../client/header/client.h"
#include "../../../client/sound/header/local.h"
#include "../codecs/adpcm_music.h"
#ifndef USE_AICA
#include "../AL/al_common.h"
#endif
#ifdef PLATFORM_DC
#include "../kos_stream.h"
#endif

static int ogg_curfile = -1;
static int ogg_mapcdtrack = 0;
static int ogg_map_original = 0;
static qboolean ogg_loop_current = true;
static int ogg_applied_shuffle = 0;
static music_status_t ogg_status = STOP;
static qboolean ogg_started = false;
#ifdef PLATFORM_DC
static int ogg_nextfile = -1;
#endif

/* Temporary suspension for blocking engine work (VMU I/O, vid/snd restart).
 * Logical status stays PLAY so the pause-with-game/toggle state is untouched;
 * the backend stream is stopped and restarted at the stored stream volume. */
static int suspend_depth = 0;
static qboolean backend_loaded = false;
static qboolean suspended_paused = false;

enum { MAX_NUM_OGGTRACKS = 128 };
static char* ogg_tracks[MAX_NUM_OGGTRACKS];
static int ogg_maxfileindex = 0;

enum GameType { other, xatrix, rogue };

void Music_Stop(void);
static void Music_TogglePlayback(void);
static qboolean MUS_TrackEnded(void);

/*
 * s_music_shuffle playback modes:
 *   0 = normal: the map track loops forever (default).
 *   1 = random: a random track starts on map load (and on music reload);
 *       when it ends, another random track starts.
 *   2 = original + random: the map track plays once, then random tracks
 *       start as each one ends.
 */
static int music_shuffle_mode(void)
{
	int mode;

	if (!s_music_shuffle)
		return 0;
	mode = (int)s_music_shuffle->value;
	if (mode < 0)
		mode = 0;
	if (mode > 2)
		mode = 2;
	return mode;
}

/* Pick a random valid track. avoid is skipped when another track exists so
 * consecutive tracks (and a music reload in mode 1) never repeat the same
 * file unless it is the only one available. */
static int music_pick_random(int avoid)
{
	int i;
	int count = 0;
	int pool;
	int pick;
	qboolean skip_avoid;

	for (i = 2; i <= ogg_maxfileindex; i++)
	{
		if (ogg_tracks[i])
			count++;
	}
	if (count == 0)
		return 0;

	skip_avoid = (avoid >= 2 && avoid <= ogg_maxfileindex &&
		ogg_tracks[avoid] != NULL);
	pool = count - (skip_avoid ? 1 : 0);
	if (pool <= 0)
		return avoid;

	pick = randk() % pool;
	for (i = 2; i <= ogg_maxfileindex; i++)
	{
		if (!ogg_tracks[i])
			continue;
		if (skip_avoid && i == avoid)
			continue;
		if (pick-- == 0)
			return i;
	}
	return 0;
}

static int getMappedGOGtrack(int track, enum GameType gameType)
{
	if(track <= 1) return 0;
	if(gameType == other) return track;
	if(gameType == rogue) return track + 10;
	switch(track)
	{
		case  2: return 9;
		case  3: return 13;
		case  4: return 14;
		case  5: return 7;
		case  6: return 16;
		case  7: return 2;
		case  8: return 15;
		case  9: return 3;
		case 10: return 4;
		case 11: return 18;
		default: return track;
	}
}

/*
 * Match a music file name against the six naming patterns the old
 * Sys_IsFile() probe accepted:
 *   trackNN.ogg, NN.ogg, TrackNN.ogg,
 *   trackNN.adpcm, NN.adpcm, TrackNN.adpcm
 * Returns 1 and fills *num / *prio (lower = preferred) on a match.
 */
static int
Music_TrackNameParse(const char *name, int *num, int *prio)
{
	const char *p = name;
	const char *digits;
	char numbuf[8];
	int prefix;
	int ext;
	int val = 0;
	int ndigits = 0;

	if (!strncmp(p, "track", 5))
	{
		prefix = 0;
		p += 5;
	}
	else if (!strncmp(p, "Track", 5))
	{
		prefix = 2;
		p += 5;
	}
	else if (*p >= '0' && *p <= '9')
	{
		prefix = 1;
	}
	else
	{
		return 0;
	}

	digits = p;
	while (*p >= '0' && *p <= '9')
	{
		val = val * 10 + (*p - '0');
		p++;
		ndigits++;
		if (ndigits > 3)
			return 0;
	}
	if (ndigits == 0)
		return 0;

	/* Must match the "%02i" spelling (2 digits below 100, 3 from 100). */
	snprintf(numbuf, sizeof(numbuf), "%02d", val);
	if ((int)strlen(numbuf) != ndigits ||
	    strncmp(digits, numbuf, (size_t)ndigits) != 0)
		return 0;

	/* ADPCM is the only playback format (PC decodes .adpcm to PCM16 for
	 * OpenAL; DC hands it to the AICA). Prefer it over .ogg when both
	 * twins exist, otherwise a mirror containing both picks the .ogg and
	 * the PC backend rejects it as unsupported (silent music). */
	if (!strcmp(p, ".adpcm"))
		ext = 0;
	else if (!strcmp(p, ".ogg"))
		ext = 1;
	else
		return 0;

	*num = val;
	*prio = ext * 3 + prefix;
	return 1;
}

void Music_InitTrackList(void)
{
	int i;

	for (i = 0; i < MAX_NUM_OGGTRACKS; ++i)
	{
		if (ogg_tracks[i] != NULL) {
			free(ogg_tracks[i]);
			ogg_tracks[i] = NULL;
		}
	}
	ogg_maxfileindex = 0;
	const char* potMusicDirs[3] = {0};
	char gameMusicDir[MAX_QPATH] = {0};
	cvar_t* gameCvar = Cvar_Get("game", "", CVAR_LATCH | CVAR_SERVERINFO);
	if (gameCvar->string[0] == '\0' || strcmp(BASEDIRNAME, gameCvar->string) == 0)
	{
		potMusicDirs[0] = BASEDIRNAME "/music/";
		potMusicDirs[1] = "music/";
	}
	else
	{
		snprintf(gameMusicDir, MAX_QPATH, "%s/music/", gameCvar->string);
		potMusicDirs[0] = gameMusicDir;
		potMusicDirs[1] = "music/";
		potMusicDirs[2] = BASEDIRNAME "/music/";
	}
	enum GameType gameType = other;
	if (strcmp("xatrix", gameCvar->string) == 0) gameType = xatrix;
	else if (strcmp("rogue", gameCvar->string) == 0) gameType = rogue;
	for (int d = 0; d < 3 && potMusicDirs[d]; ++d)
	{
		for (const char* rawPath = FS_GetNextRawPath(NULL); rawPath != NULL; rawPath = FS_GetNextRawPath(rawPath))
		{
			char fullMusicPath[MAX_OSPATH];
			char *cand[MAX_NUM_OGGTRACKS];
			int cand_prio[MAX_NUM_OGGTRACKS];
			DIR *dir;
			struct dirent *e;
			qboolean has_probe = false;

			snprintf(fullMusicPath, MAX_OSPATH, "%s/%s", rawPath, potMusicDirs[d]);

			/* One directory read instead of hundreds of Sys_IsFile()
			 * fopen/close probes on the (slow) Dreamcast SD card.
			 * First dir that contains a track02.* probe wins, same as
			 * the old probe. */
			dir = opendir(fullMusicPath);
			if (!dir)
				continue;

			memset(cand, 0, sizeof(cand));
			for (i = 0; i < MAX_NUM_OGGTRACKS; i++)
				cand_prio[i] = 99;

			while ((e = readdir(dir)) != NULL)
			{
				char pathbuf[MAX_OSPATH];
				int num;
				int prio;
				size_t base_len;
				size_t name_len;

				if (!Music_TrackNameParse(e->d_name, &num, &prio))
					continue;

				if (num == 2)
					has_probe = true;

				/* Skip entries whose full path would not fit instead of
				 * truncating it into a bogus path. */
				base_len = strlen(fullMusicPath);
				name_len = strlen(e->d_name);
				if (base_len + name_len >= sizeof(pathbuf))
					continue;
				memcpy(pathbuf, fullMusicPath, base_len);
				memcpy(pathbuf + base_len, e->d_name, name_len + 1);
				for (i = 2; i < MAX_NUM_OGGTRACKS; i++)
				{
					char *dup;

					if (getMappedGOGtrack(i, gameType) != num)
						continue;
					if (prio >= cand_prio[i])
						continue;

					dup = strdup(pathbuf);
					if (!dup)
						continue;
					if (cand[i])
						free(cand[i]);
					cand[i] = dup;
					cand_prio[i] = prio;
				}
			}
			closedir(dir);

			if (has_probe)
			{
				for (i = 2; i < MAX_NUM_OGGTRACKS; i++)
				{
					if (cand[i])
					{
						ogg_tracks[i] = cand[i];
						if (i > ogg_maxfileindex)
							ogg_maxfileindex = i;
					}
				}
				return;
			}

			for (i = 0; i < MAX_NUM_OGGTRACKS; i++)
			{
				if (cand[i])
					free(cand[i]);
			}
		}
	}
}

#ifdef PLATFORM_DC
/* Shuffle modes: pick the next track and hand it to the stream backend so
 * it can pre-open/prefetch while the current track plays. At EOF the
 * backend switches without stopping the AICA or blocking a frame. */
static void music_prepare_next(void)
{
	int next = 0;

	ogg_nextfile = -1;
	if ((ogg_status != PLAY) || !ogg_started || ogg_loop_current ||
	    (music_shuffle_mode() == 0) || (ogg_curfile < 2) ||
	    (ogg_curfile > ogg_maxfileindex))
	{
		KOS_Stream_PrepareNext(NULL, false);
		return;
	}

	next = music_pick_random(ogg_curfile);
	if ((next >= 2) && (next <= ogg_maxfileindex) && ogg_tracks[next])
	{
		ogg_nextfile = next;
		KOS_Stream_PrepareNext(ogg_tracks[next], false);
	}
	else
	{
		KOS_Stream_PrepareNext(NULL, false);
	}
}
#endif

/* Start the backend stream for ogg_curfile (never call while suspended). */
static qboolean music_backend_start(void)
{
	if (!ogg_started || sound_started == SS_NOT)
		return false;
	if (ogg_curfile < 2 || ogg_curfile > ogg_maxfileindex ||
	    !ogg_tracks[ogg_curfile])
		return false;
	Backend_Mus_Play(ogg_tracks[ogg_curfile], ogg_loop_current);
	Backend_Mus_SetVolume(s_music_volume->value);
#ifdef PLATFORM_DC
	music_prepare_next();
#endif
	backend_loaded = true;
	return true;
}

/* Pause/resume around blocking engine work (VMU I/O, vid/snd restart).
 * Nested calls are refcounted; the logical status stays PLAY so
 * pause-with-game and manual toggle keep their meaning. */
void Music_Suspend(void)
{
	if (suspend_depth++ > 0)
		return;

	suspended_paused = false;
	if (ogg_status == PLAY && backend_loaded && sound_started != SS_NOT)
	{
		/* Stop the AICA/OpenAL stream so a stalled frame (SD/VMU I/O)
		 * cannot leave the hardware looping stale audio. */
		Backend_Mus_Pause(true);
		suspended_paused = true;
	}
}

void Music_Resume(void)
{
	if (suspend_depth <= 0)
		return;
	if (--suspend_depth > 0)
		return;

	if (ogg_status == PLAY && ogg_started && sound_started != SS_NOT &&
	    s_music && s_music->value == 1)
	{
		if (!backend_loaded)
			music_backend_start();
		else if (suspended_paused)
			Backend_Mus_Pause(false);
	}
	suspended_paused = false;
}

void Music_Stream(void)
{
	/* Live s_music toggle (no snd_restart): enabling resumes the
	 * current map track right away; disabling stops playback but keeps
	 * the track list cached so re-enabling doesn't rescan the disc.
	 * The restart used to be needed because Music_Init (track list)
	 * only ran from S_Init. */
	if (s_music && s_music->modified)
	{
		s_music->modified = false;

		if (s_music->value == 1)
		{
			char trackbuf[8];
			int mapTrack = ogg_mapcdtrack;

			if (!ogg_started)
			{
				Com_Printf("MUSIC: enabled, scanning tracks...\n");
				Music_InitTrackList();
				ogg_started = true;
			}

			/* In shuffle modes keep using the real map track for the
			 * cdtrack path even if the map sent track 0 mid-level (goal). */
			if (music_shuffle_mode() != 0 && ogg_map_original >= 2)
				mapTrack = ogg_map_original;

			if (mapTrack >= 2 &&
			    !(ogg_status == PLAY && ogg_curfile == mapTrack))
			{
				Com_sprintf(trackbuf, sizeof(trackbuf),
					"%d", mapTrack);
				Music_PlayTrack(trackbuf, true, true);
			}
		}
		else
		{
			Music_Stop();
		}
	}

	/* Live s_music_shuffle change: apply the new mode to the current map
	 * immediately instead of waiting for the next map load. */
	if (s_music_shuffle && s_music_shuffle->modified)
	{
		int mode = music_shuffle_mode();

		s_music_shuffle->modified = false;
		if (mode != ogg_applied_shuffle)
		{
			ogg_applied_shuffle = mode;
			if (ogg_started && s_music->value == 1 &&
			    sound_started != SS_NOT && ogg_status != STOP &&
			    ogg_map_original >= 2)
			{
				char mapbuf[16];
				qboolean was_paused = (ogg_status == PAUSE);

				Com_sprintf(mapbuf, sizeof(mapbuf), "%d",
					ogg_map_original);
				Music_PlayTrack(mapbuf, true, true);
				if (was_paused && ogg_status == PLAY)
					Music_TogglePlayback();
			}
		}
	}

	if (!ogg_started || s_music->value != 1) return;
	if (ogg_status == PLAY && suspend_depth == 0)
	{
#ifdef PLATFORM_DC
		if (KOS_Stream_TrackSwitched())
		{
			if (ogg_nextfile >= 2 && ogg_nextfile <= ogg_maxfileindex &&
			    ogg_tracks[ogg_nextfile])
			{
				ogg_curfile = ogg_nextfile;
				ogg_nextfile = -1;
				Com_Printf("MUSIC: Playing track %d (%s)\n",
					ogg_curfile, ogg_tracks[ogg_curfile]);
				music_prepare_next();
			}
		}
#endif
		Backend_Mus_Update();
		if (MUS_TrackEnded())
		{
			int next = 0;

			if (music_shuffle_mode() != 0)
				next = music_pick_random(ogg_curfile);
			else if (ogg_curfile >= 2 && ogg_curfile <= ogg_maxfileindex &&
			         ogg_tracks[ogg_curfile])
				next = ogg_curfile;

			if (next >= 2 && next <= ogg_maxfileindex &&
			    ogg_tracks[next])
			{
				char nextbuf[16];

				Com_sprintf(nextbuf, sizeof(nextbuf), "%d", next);
				Music_Stop();
				Music_PlayTrack(nextbuf, false, true);
			}
			else
			{
				Music_Stop();
			}
		}
	}
	if (s_music_volume->modified)
	{
		Backend_Mus_SetVolume(s_music_volume->value);
		s_music_volume->modified = false;
	}
}

void Music_PlayTrack(const char *track, qboolean cdtrack, qboolean immediate)
{
	int trackNo = (int)strtol(track, NULL, 10);
	int mode = music_shuffle_mode();

	/* Record the map track even while disabled (early return below):
	 * the live s_music toggle resumes it on re-enable. */
	if (cdtrack)
	{
		ogg_mapcdtrack = trackNo;
		if (trackNo >= 2)
			ogg_map_original = trackNo;
	}

	if (sound_started == SS_NOT || !ogg_started) return;
	if (trackNo == 0 && s_music_ignoretrack0->value == 0)
	{
		Music_Stop();
		return;
	}
	if (trackNo < 2)
	{
		Com_Printf("MUSIC: Track %d not found.\n", trackNo);
		return;
	}

	if (cdtrack)
	{
		if (mode == 1)
		{
			/* Random right from map start (or music reload). */
			trackNo = music_pick_random(ogg_curfile);
		}
		else if (mode == 2)
		{
			/* Play the map track once; if it is missing fall back to
			 * random so the map still has music. */
			if (trackNo > ogg_maxfileindex || !ogg_tracks[trackNo])
				trackNo = music_pick_random(ogg_curfile);
		}
	}
	if (trackNo < 2 || trackNo > ogg_maxfileindex || !ogg_tracks[trackNo])
	{
		Com_Printf("MUSIC: Track %d not found.\n", trackNo);
		return;
	}
	if (ogg_status == PLAY && ogg_curfile == trackNo &&
	    ogg_loop_current == (mode == 0))
	{
		ogg_applied_shuffle = mode;
		return;
	}
	Music_Stop();
	Com_Printf("MUSIC: Playing track %d (%s)\n", trackNo, ogg_tracks[trackNo]);
	ogg_curfile = trackNo;
	ogg_status = PLAY;
	ogg_loop_current = (mode == 0);
	ogg_applied_shuffle = mode;
	if (suspend_depth == 0)
		music_backend_start();
	else
		backend_loaded = false;	/* started by Music_Resume */
}

void Music_Stop(void)
{
#ifdef PLATFORM_DC
	ogg_nextfile = -1;
#endif
	if (ogg_status == STOP)
	{
		backend_loaded = false;
		suspended_paused = false;
		return;
	}
	Backend_Mus_Stop();
	backend_loaded = false;
	suspended_paused = false;
	ogg_status = STOP;
}

static void Music_TogglePlayback(void)
{
	if (ogg_status == PLAY) {
		ogg_status = PAUSE;
		suspended_paused = false;
		if (backend_loaded)
			Backend_Mus_Pause(true);
	} else if (ogg_status == PAUSE) {
		ogg_status = PLAY;
		if (suspend_depth > 0)
		{
			/* Defer the actual resume to Music_Resume. */
			if (backend_loaded)
				suspended_paused = true;
			return;
		}
		if (backend_loaded)
			Backend_Mus_Pause(false);
		else
			music_backend_start();
	}
}

static void Music_Info(void)
{
	Com_Printf("Tracks:\n");
	for (int i = 2; i <= ogg_maxfileindex; i++)
	{
		if (ogg_tracks[i])
			Com_Printf(" - %02d %s\n", i, ogg_tracks[i]);
		else
			Com_Printf(" - %02d <none>\n", i);
	}
	Com_Printf("Total: %d music files.\n", ogg_maxfileindex + 1);
	switch (ogg_status)
	{
		case PLAY:
			Com_Printf("State: Playing file %d (%s)\n", ogg_curfile,
				(ogg_curfile >= 2 && ogg_curfile <= ogg_maxfileindex &&
				 ogg_tracks[ogg_curfile]) ? ogg_tracks[ogg_curfile] : "<none>");
			break;
		case PAUSE:
			Com_Printf("State: Paused file %d (%s)\n", ogg_curfile,
				(ogg_curfile >= 2 && ogg_curfile <= ogg_maxfileindex &&
				 ogg_tracks[ogg_curfile]) ? ogg_tracks[ogg_curfile] : "<none>");
			break;
		case STOP:
			if (ogg_curfile == -1)
				Com_Printf("State: Stopped.\n");
			else
				Com_Printf("State: Stopped file %d (%s).\n", ogg_curfile,
					(ogg_curfile >= 2 && ogg_curfile <= ogg_maxfileindex &&
					 ogg_tracks[ogg_curfile]) ? ogg_tracks[ogg_curfile] : "<none>");
			break;
	}
}

static void Music_HelpMsg(void)
{
	Com_Printf("Unknown sub command %s\n\n", Cmd_Argv(1));
	Com_Printf("Commands:\n");
	Com_Printf(" - info: Print information about playback state and tracks\n");
	Com_Printf(" - play <track>: Play track number <track>\n");
	Com_Printf(" - skip: Skip to the next track\n");
	Com_Printf(" - stop: Stop playback\n");
	Com_Printf(" - toggle: Toggle pause\n");
}

static void Music_Cmd(void)
{
	if (Cmd_Argc() < 2)
	{
		Music_HelpMsg();
		return;
	}

	if (!ogg_started)
	{
		Com_Printf("Music disabled (s_music is %i). Set s_music 1 to enable.\n",
			(int)s_music->value);
		return;
	}

	const char *cmd = Cmd_Argv(1);

	if (!Q_stricmp(cmd, "info"))
	{
		Music_Info();
	}
	else if (!Q_stricmp(cmd, "play"))
	{
		if (Cmd_Argc() != 3)
		{
			Com_Printf("music play <track> : Play <track>\n");
			return;
		}
		Music_PlayTrack(Cmd_Argv(2), false, true);
	}
	else if (!Q_stricmp(cmd, "skip"))
	{
		char nexttrack[16];
		int next = ogg_curfile;
		int tries;

		if (music_shuffle_mode() != 0)
		{
			next = music_pick_random(ogg_curfile);
		}
		else
		{
			for (tries = 0; tries < MAX_NUM_OGGTRACKS; tries++)
			{
				next++;
				if (next > ogg_maxfileindex)
					next = 2;
				if (next >= 2 && next <= ogg_maxfileindex &&
					ogg_tracks[next])
					break;
			}
		}
		if (next < 2 || next > ogg_maxfileindex || !ogg_tracks[next])
			return;
		snprintf(nexttrack, sizeof(nexttrack), "%i", next);
		Music_Stop();
		Music_PlayTrack(nexttrack, false, false);
	}
	else if (!Q_stricmp(cmd, "stop"))
	{
		Music_Stop();
	}
	else if (!Q_stricmp(cmd, "toggle"))
	{
		Music_TogglePlayback();
	}
	else
	{
		Music_HelpMsg();
	}
}

void Music_Init(void)
{
	/* Always register: gating on s_music here used to leave the
	 * command undefined when s_music was 0 at boot (archived in
	 * config.cfg), with no way back except editing the config. */
	if (!Cmd_Exists("music"))
	{
		Cmd_AddCommand("music", Music_Cmd);
	}

	if (s_music->value != 1) return;
	Music_InitTrackList();
	ogg_started = true;
}

void Music_Shutdown(void)
{
	if (!ogg_started)
	{
		backend_loaded = false;
		suspended_paused = false;
		return;
	}
	Music_Stop();
	for (int i=0; i<MAX_NUM_OGGTRACKS; ++i) {
		if (ogg_tracks[i]) { free(ogg_tracks[i]); ogg_tracks[i] = NULL; }
	}
	ogg_started = false;
	backend_loaded = false;
	suspended_paused = false;
}

int Music_Status(void) { return ogg_status; }

/*
 * Bridge: music streaming state and implementation
 */

#ifdef PLATFORM_PC
ALuint al_music_source = 0;
static qboolean   al_music_playing = false;
static float      al_music_volume = 1.0f;

static adpcm_stream_t *adpcm_stream = NULL;
static int    adpcm_rate = 0;
static int adpcm_channels = 0;
static qboolean adpcm_playing = false;
static qboolean adpcm_loop = true;
static qboolean adpcm_eof = false;
static qboolean adpcm_ended = false;

#define MAX_MUSIC_CHUNK_SAMPLES (64 * 512) /* 64KB stack buffer (max: 64 KB) */
#define MIN_MUSIC_CHUNK_SAMPLES (1 * 512)  /*  1KB minimum */

static int music_chunk_samples(void)
{
	int kb = (int)s_music_buffersize->value;
	if (kb < 1)  kb = 1;
	if (kb > 64) kb = 64;
	return kb * 512; /* KB * 1024 / sizeof(short) */
}

static void flush_buffers(void)
{
	if (!al_music_source) return;

	/* Stop first (marks every queued buffer processed) so the unqueue loop
	   below can drain all of them. al_music_queued replaces AL_BUFFERS_QUEUED,
	   which ALdc does not implement. */
	alSourceStop(al_music_source);
	while (al_music_queued > 0) {
		ALuint buffer = 0;
		alGetError();
		alSourceUnqueueBuffers(al_music_source, 1, &buffer);
		if (alGetError() != AL_NO_ERROR)
			break;
		alDeleteBuffers(1, &buffer);
		AL_RemoveBuffer(buffer);
		active_buffers--;
		al_music_queued--;
	}
	al_music_queued = 0;
	alSource3f(al_music_source, AL_POSITION, 0.0f, 0.0f, 0.0f);
}

static void cleanup_adpcm(void)
{
	ADPCM_Music_Close(adpcm_stream);
	adpcm_stream = NULL;
	adpcm_playing = false;
}
#endif

#ifdef PLATFORM_PC
static qboolean is_adpcm_file(const char *filename)
{
	int len = strlen(filename);
	return (len > 6 && (strcmp(filename + len - 6, ".adpcm") == 0));
}
#endif

qboolean MUS_Play(const char *filename, qboolean loop)
{
#ifdef PLATFORM_DC
	if (!filename) return false;
	return KOS_Stream_PlayAdpcm(filename, loop);
#else
	cleanup_adpcm();
	flush_buffers();

	adpcm_loop = loop;
	adpcm_eof = false;
	adpcm_ended = false;

	if (is_adpcm_file(filename))
	{
		adpcm_stream = ADPCM_Music_Open(filename, 2, 44100);
		if (!adpcm_stream)
		{
			Com_Printf("Bridge_Music: Failed to open ADPCM music %s\n", filename);
			return false;
		}

		adpcm_rate = 44100;
		adpcm_channels = 2;
		adpcm_playing = true;
		al_music_playing = true;
		alSourcei(al_music_source, AL_SOURCE_RELATIVE, AL_TRUE);
		alSourcef(al_music_source, AL_GAIN, al_music_volume);
		return true;
	}

	Com_Printf("Bridge_Music: Unsupported format %s (only ADPCM available)\n", filename);
	return false;
#endif
}

void MUS_Stop(void)
{
#ifdef PLATFORM_DC
	KOS_Stream_Stop();
#else
	flush_buffers();
	cleanup_adpcm();
	al_music_playing = false;
	adpcm_loop = true;
	adpcm_eof = false;
	adpcm_ended = false;
#endif
}

void MUS_Pause(qboolean pause)
{
#ifdef PLATFORM_DC
	KOS_Stream_Pause(pause);
#else
	if (pause) alSourcePause(al_music_source);
	else if (al_music_playing) alSourcePlay(al_music_source);
#endif
}

void MUS_SetVolume(float volume)
{
#ifdef PLATFORM_DC
	KOS_Stream_SetVolume(volume);
#else
	al_music_volume = volume;
	alSourcef(al_music_source, AL_GAIN, al_music_volume);
#endif
}

void MUS_Update(void)
{
#ifdef PLATFORM_DC
	/* snd_stream is refilled by KOS_Stream_Poll() in AL_Platform_Update. */
	return;
#else
	if (!al_music_playing || !al_music_source) return;
	if (adpcm_ended) return;

	int processed;
	alGetSourcei(al_music_source, AL_BUFFERS_PROCESSED, &processed);
	while (processed--) {
		ALuint buffer;
		alSourceUnqueueBuffers(al_music_source, 1, &buffer);
		alDeleteBuffers(1, &buffer);
		AL_RemoveBuffer(buffer);
		al_music_queued--;
	}

	if (adpcm_playing)
	{
		/* al_music_queued replaces AL_BUFFERS_QUEUED (not implemented by
		   ALdc): without it the streaming loop below runs against garbage
		   and can decode+queue several chunks every frame (slowness +
		   queue overflow). */
		while (al_music_queued < 4 && adpcm_stream && !adpcm_eof)
		{
			short pcm[MAX_MUSIC_CHUNK_SAMPLES];
			int samples = ADPCM_Music_Read(adpcm_stream, pcm, music_chunk_samples());

			if (samples <= 0)
			{
				if (adpcm_loop)
				{
					ADPCM_Music_SeekStart(adpcm_stream);
					samples = ADPCM_Music_Read(adpcm_stream, pcm, 16384);
					if (samples <= 0) break;
				}
				else
				{
					/* Shuffle mode: stop reading once the last chunk
					 * has been queued; the queued buffers play out. */
					adpcm_eof = true;
					break;
				}
			}

			ALuint buffer;
			alGenBuffers(1, &buffer);
			alBufferData(buffer, AL_Common_GetFormat(2, adpcm_channels),
				     pcm, samples * sizeof(short), adpcm_rate);
			AL_TrackBuffer(buffer, samples * sizeof(short));
			alSourceQueueBuffers(al_music_source, 1, &buffer);
			active_buffers++;
			al_music_queued++;
		}
	}

	if (adpcm_eof && al_music_queued == 0)
	{
		adpcm_ended = true;
		return;
	}

	ALint state;
	alGetSourcei(al_music_source, AL_SOURCE_STATE, &state);
	if (state != AL_PLAYING) {
		alSourcei(al_music_source, AL_SOURCE_RELATIVE, AL_TRUE);
		alSourcePlay(al_music_source);
	}
#endif
}

static qboolean MUS_TrackEnded(void)
{
#ifdef PLATFORM_DC
	return KOS_Stream_TrackEnded();
#else
	return adpcm_ended;
#endif
}

/* snd_restart tears down the backend and rescans the track list; preserve
 * the current track/status so an enabled soundtrack resumes (or stays
 * paused) instead of silently stopping for the rest of the session. */
static int music_saved_track = -1;
static music_status_t music_saved_status = STOP;

void Music_SaveState(void)
{
	music_saved_track = ogg_curfile;
	music_saved_status = ogg_status;
}

void Music_RecoverState(void)
{
	music_status_t saved_status = music_saved_status;
	int saved_track = music_saved_track;

	/* Consume the snapshot: one save/restore per restart. */
	music_saved_status = STOP;
	music_saved_track = -1;

	if (saved_status != PLAY && saved_status != PAUSE)
		return;
	if (sound_started == SS_NOT || !ogg_started ||
	    !s_music || s_music->value != 1)
		return;
	if (saved_track < 2 || saved_track > ogg_maxfileindex ||
	    !ogg_tracks[saved_track])
		return;

	char trackbuf[16];
	snprintf(trackbuf, sizeof(trackbuf), "%d", saved_track);
	Music_PlayTrack(trackbuf, false, true);
	if (saved_status == PAUSE && ogg_status == PLAY)
	{
		ogg_status = PAUSE;
		suspended_paused = false;
		if (backend_loaded)
			Backend_Mus_Pause(true);
	}
}

size_t Music_GetBufferSize(void)
{
#ifdef PLATFORM_DC
	return 0;
#else
	if (!adpcm_playing && !al_music_playing)
		return 0;
	/* Streaming chunk buffer (s_music_buffersize KB in stack per tick) */
	return (size_t)s_music_buffersize->value * 1024;
#endif
}
