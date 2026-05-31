#include <errno.h>
#include "client.h"
#include "local.h"
#include "vorbis.h"

#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.h"

static cvar_t *ogg_enabled;
static cvar_t *ogg_shuffle;
static cvar_t *ogg_ignoretrack0;
static cvar_t *ogg_volume;
static int ogg_curfile = -1;
static int ogg_mapcdtrack = 0;
static ogg_status_t ogg_status = STOP;
static qboolean ogg_started = false;

enum { MAX_NUM_OGGTRACKS = 128 };
static char* ogg_tracks[MAX_NUM_OGGTRACKS];
static int ogg_maxfileindex = 0;

enum GameType { other, xatrix, rogue };

/* ----------------------------------------------------------------- */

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

void OGG_InitTrackList(void)
{
	for (int i=0; i<MAX_NUM_OGGTRACKS; ++i)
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
			snprintf(fullMusicPath, MAX_OSPATH, "%s/%s", rawPath, potMusicDirs[d]);

			if(!Sys_IsDir(fullMusicPath)) continue;

			char testFile[MAX_OSPATH + 64];
			snprintf(testFile, sizeof(testFile), "%strack02.ogg", fullMusicPath);
			if(!Sys_IsFile(testFile)) snprintf(testFile, sizeof(testFile), "%s02.ogg", fullMusicPath);
			if(!Sys_IsFile(testFile)) snprintf(testFile, sizeof(testFile), "%sTrack02.ogg", fullMusicPath);

			if(Sys_IsFile(testFile))
			{
				for(int i = 2; i < MAX_NUM_OGGTRACKS; ++i)
				{
					int gog = getMappedGOGtrack(i, gameType);
				snprintf(testFile, sizeof(testFile), "%strack%02i.ogg", fullMusicPath, gog);
				if(!Sys_IsFile(testFile)) snprintf(testFile, sizeof(testFile), "%s%02i.ogg", fullMusicPath, gog);
				if(!Sys_IsFile(testFile)) snprintf(testFile, sizeof(testFile), "%sTrack%02i.ogg", fullMusicPath, gog);

					if(Sys_IsFile(testFile))
					{
						ogg_tracks[i] = strdup(testFile);
						ogg_maxfileindex = i;
					}
				}
				return;
			}
		}
	}
}

void OGG_Stream(void)
{
	if (!ogg_started || ogg_enabled->value != 1) return;

	if (ogg_status == PLAY)
	{
		Backend_Mus_Update();
	}

	if (ogg_volume->modified)
	{
		Backend_Mus_SetVolume(ogg_volume->value);
		ogg_volume->modified = false;
	}
}

void OGG_PlayTrack(const char *track, qboolean cdtrack, qboolean immediate)
{
	if (sound_started == SS_NOT || !ogg_started) return;

	int trackNo = (int)strtol(track, NULL, 10);
	if (trackNo == 0 && ogg_ignoretrack0->value == 0)
	{
		OGG_Stop();
		return;
	}

	if (cdtrack) ogg_mapcdtrack = trackNo;

	/* In this refactored version, we always play the requested track or the map cdtrack */
	if (trackNo < 2 || trackNo > ogg_maxfileindex || !ogg_tracks[trackNo])
	{
		Com_Printf("OGG: Track %d not found.\n", trackNo);
		return;
	}

	if (ogg_status == PLAY && ogg_curfile == trackNo) return;

	OGG_Stop();

	Com_Printf("OGG: Playing track %d (%s)\n", trackNo, ogg_tracks[trackNo]);
	ogg_curfile = trackNo;
	ogg_status = PLAY;

	Backend_Mus_Play(ogg_tracks[trackNo], true);
	Backend_Mus_SetVolume(ogg_volume->value);
}

void OGG_Stop(void)
{
	if (ogg_status == STOP) return;
	Backend_Mus_Stop();
	ogg_status = STOP;
}

static void OGG_TogglePlayback(void)
{
	if (ogg_status == PLAY) {
		ogg_status = PAUSE;
		Backend_Mus_Pause(true);
	} else if (ogg_status == PAUSE) {
		ogg_status = PLAY;
		Backend_Mus_Pause(false);
	}
}

static void OGG_Info(void)
{
	Com_Printf("Tracks:\n");
	for (int i = 2; i <= ogg_maxfileindex; i++)
	{
		if (ogg_tracks[i])
			Com_Printf(" - %02d %s\n", i, ogg_tracks[i]);
		else
			Com_Printf(" - %02d <none>\n", i);
	}

	Com_Printf("Total: %d Ogg/Vorbis files.\n", ogg_maxfileindex + 1);

	switch (ogg_status)
	{
		case PLAY:
			Com_Printf("State: Playing file %d (%s)\n", ogg_curfile, ogg_tracks[ogg_curfile]);
			break;

		case PAUSE:
			Com_Printf("State: Paused file %d (%s)\n", ogg_curfile, ogg_tracks[ogg_curfile]);
			break;

		case STOP:
			if (ogg_curfile == -1)
				Com_Printf("State: Stopped.\n");
			else
				Com_Printf("State: Stopped file %d (%s).\n", ogg_curfile, ogg_tracks[ogg_curfile]);
			break;
	}
}

static void OGG_HelpMsg(void)
{
	Com_Printf("Unknown sub command %s\n\n", Cmd_Argv(1));
	Com_Printf("Commands:\n");
	Com_Printf(" - info: Print information about playback state and tracks\n");
	Com_Printf(" - play <track>: Play track number <track>\n");
	Com_Printf(" - skip: Skip to the next track\n");
	Com_Printf(" - stop: Stop playback\n");
	Com_Printf(" - toggle: Toggle pause\n");
}

static void OGG_Cmd(void)
{
	if (Cmd_Argc() < 2)
	{
		OGG_HelpMsg();
		return;
	}

	const char *cmd = Cmd_Argv(1);

	if (!Q_stricmp(cmd, "info"))
	{
		OGG_Info();
	}
	else if (!Q_stricmp(cmd, "play"))
	{
		if (Cmd_Argc() != 3)
		{
			Com_Printf("ogg play <track> : Play <track>\n");
			return;
		}

		OGG_PlayTrack(Cmd_Argv(2), false, true);
	}
	else if (!Q_stricmp(cmd, "skip"))
	{
		char curtrack[4];
		snprintf(curtrack, sizeof(curtrack), "%i", ogg_curfile);
		OGG_Stop();
		OGG_PlayTrack(curtrack, false, false);
	}
	else if (!Q_stricmp(cmd, "stop"))
	{
		OGG_Stop();
	}
	else if (!Q_stricmp(cmd, "toggle"))
	{
		OGG_TogglePlayback();
	}
	else
	{
		OGG_HelpMsg();
	}
}

void OGG_Init(void)
{
	ogg_shuffle = Cvar_Get("ogg_shuffle", "0", CVAR_ARCHIVE);
	ogg_ignoretrack0 = Cvar_Get("ogg_ignoretrack0", "0", CVAR_ARCHIVE);
	ogg_volume = Cvar_Get("ogg_volume", "0.7", CVAR_ARCHIVE);
	ogg_enabled = Cvar_Get("ogg_enable", "1", CVAR_ARCHIVE);

	if (ogg_enabled->value != 1) return;

	Cmd_AddCommand("ogg", OGG_Cmd);
	OGG_InitTrackList();
	ogg_started = true;
}

void OGG_Shutdown(void)
{
	if (!ogg_started) return;
	OGG_Stop();
	for (int i=0; i<MAX_NUM_OGGTRACKS; ++i) {
		if (ogg_tracks[i]) { free(ogg_tracks[i]); ogg_tracks[i] = NULL; }
	}
	ogg_started = false;
}

/* Stubs for removed functionality */
void OGG_SaveState(void) {}
void OGG_RecoverState(void) {}
int OGG_Status(void) { return ogg_status; }

void OGG_LoadAsWav(char *filename, wavinfo_t *info, void **buffer)
{
	int error;
	stb_vorbis *v = stb_vorbis_open_filename(filename, &error, NULL);
	if (!v) {
		*buffer = NULL;
		return;
	}

	stb_vorbis_info vinfo = stb_vorbis_get_info(v);
	info->rate = vinfo.sample_rate;
	info->width = 2; // stb_vorbis returns 16-bit
	info->channels = vinfo.channels;
	info->format = 0; // Standard PCM

	int samples = stb_vorbis_stream_length_in_samples(v) * vinfo.channels;
	*buffer = Z_Malloc(samples * 2);
	if (*buffer) {
		stb_vorbis_get_samples_short_interleaved(v, vinfo.channels, (short*)*buffer, samples);
		info->samples = samples / vinfo.channels;
	}

	stb_vorbis_close(v);
}
