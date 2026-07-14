#include <errno.h>
#include "client.h"
#include "../../client/sound/header/local.h"
#include "../deco/adpcm_music.h"
#include "../AL/al_common.h"
#include "../deco/stb_vorbis.h"

#define STB_VORBIS_HEADER_ONLY
#include "../deco/stb_vorbis.h"

static int ogg_curfile = -1;
static int ogg_mapcdtrack = 0;
static ogg_status_t ogg_status = STOP;
static qboolean ogg_started = false;

enum { MAX_NUM_OGGTRACKS = 128 };
static char* ogg_tracks[MAX_NUM_OGGTRACKS];
static int ogg_maxfileindex = 0;

enum GameType { other, xatrix, rogue };

static void Music_Stop(void);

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

void Music_InitTrackList(void)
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
			if(!Sys_IsFile(testFile)) snprintf(testFile, sizeof(testFile), "%strack02.adpcm", fullMusicPath);
			if(!Sys_IsFile(testFile)) snprintf(testFile, sizeof(testFile), "%s02.adpcm", fullMusicPath);
			if(!Sys_IsFile(testFile)) snprintf(testFile, sizeof(testFile), "%sTrack02.adpcm", fullMusicPath);
			if(Sys_IsFile(testFile))
			{
				for(int i = 2; i < MAX_NUM_OGGTRACKS; ++i)
				{
					int gog = getMappedGOGtrack(i, gameType);
					snprintf(testFile, sizeof(testFile), "%strack%02i.ogg", fullMusicPath, gog);
					if(!Sys_IsFile(testFile)) snprintf(testFile, sizeof(testFile), "%s%02i.ogg", fullMusicPath, gog);
					if(!Sys_IsFile(testFile)) snprintf(testFile, sizeof(testFile), "%sTrack%02i.ogg", fullMusicPath, gog);
					if(!Sys_IsFile(testFile)) snprintf(testFile, sizeof(testFile), "%strack%02i.adpcm", fullMusicPath, gog);
					if(!Sys_IsFile(testFile)) snprintf(testFile, sizeof(testFile), "%s%02i.adpcm", fullMusicPath, gog);
					if(!Sys_IsFile(testFile)) snprintf(testFile, sizeof(testFile), "%sTrack%02i.adpcm", fullMusicPath, gog);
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

void Music_Stream(void)
{
	if (!ogg_started || s_music->value != 1) return;
	if (ogg_status == PLAY)
	{
		Backend_Mus_Update();
	}
	if (s_music_volume->modified)
	{
		Backend_Mus_SetVolume(s_music_volume->value);
		s_music_volume->modified = false;
	}
}

void Music_PlayTrack(const char *track, qboolean cdtrack, qboolean immediate)
{
	if (sound_started == SS_NOT || !ogg_started) return;
	int trackNo = (int)strtol(track, NULL, 10);
	if (trackNo == 0 && s_music_ignoretrack0->value == 0)
	{
		Music_Stop();
		return;
	}
	if (cdtrack) ogg_mapcdtrack = trackNo;
	if (trackNo < 2 || trackNo > ogg_maxfileindex || !ogg_tracks[trackNo])
	{
		Com_Printf("MUSIC: Track %d not found.\n", trackNo);
		return;
	}
	if (ogg_status == PLAY && ogg_curfile == trackNo) return;
	Music_Stop();
	Com_Printf("MUSIC: Playing track %d (%s)\n", trackNo, ogg_tracks[trackNo]);
	ogg_curfile = trackNo;
	ogg_status = PLAY;
	Backend_Mus_Play(ogg_tracks[trackNo], true);
	Backend_Mus_SetVolume(s_music_volume->value);
}

void Music_Stop(void)
{
	if (ogg_status == STOP) return;
	Backend_Mus_Stop();
	ogg_status = STOP;
}

static void Music_TogglePlayback(void)
{
	if (ogg_status == PLAY) {
		ogg_status = PAUSE;
		Backend_Mus_Pause(true);
	} else if (ogg_status == PAUSE) {
		ogg_status = PLAY;
		Backend_Mus_Pause(false);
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
	const char *cmd = Cmd_Argv(1);
	if (!Q_stricmp(cmd, "info"))
	{
		Music_Info();
	}
	else if (!Q_stricmp(cmd, "play"))
	{
		if (Cmd_Argc() != 3)
		{
			Com_Printf("mus play <track> : Play <track>\n");
			return;
		}
		Music_PlayTrack(Cmd_Argv(2), false, true);
	}
	else if (!Q_stricmp(cmd, "skip"))
	{
		char curtrack[4];
		snprintf(curtrack, sizeof(curtrack), "%i", ogg_curfile);
		Music_Stop();
		Music_PlayTrack(curtrack, false, false);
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
	if (s_music->value != 1) return;
	Cmd_AddCommand("music", Music_Cmd);
	Music_InitTrackList();
	ogg_started = true;
}

void Music_Shutdown(void)
{
	if (!ogg_started) return;
	Music_Stop();
	for (int i=0; i<MAX_NUM_OGGTRACKS; ++i) {
		if (ogg_tracks[i]) { free(ogg_tracks[i]); ogg_tracks[i] = NULL; }
	}
	ogg_started = false;
}

int Music_Status(void) { return ogg_status; }

/*
 * Bridge: music streaming state and implementation
 */

ALuint al_music_source = 0;
static stb_vorbis *al_music_file = NULL;
static qboolean   al_music_playing = false;
static float      al_music_volume = 1.0f;

static short *adpcm_pcm_buf = NULL;
static int    adpcm_pcm_total = 0;
static int    adpcm_pcm_pos = 0;
static int    adpcm_rate = 0;
static int    adpcm_channels = 0;
static qboolean adpcm_playing = false;

static void flush_buffers(void)
{
	if (!al_music_source) return;
	int queued;
	alGetSourcei(al_music_source, AL_BUFFERS_QUEUED, &queued);
	while (queued--) {
		ALuint buffer;
		alSourceUnqueueBuffers(al_music_source, 1, &buffer);
		alDeleteBuffers(1, &buffer);
	}
	alSourceStop(al_music_source);
	alSource3f(al_music_source, AL_POSITION, 0.0f, 0.0f, 0.0f);
}

static void cleanup_adpcm(void)
{
	free(adpcm_pcm_buf);
	adpcm_pcm_buf = NULL;
	adpcm_pcm_total = 0;
	adpcm_pcm_pos = 0;
	adpcm_playing = false;
}

static qboolean is_adpcm_file(const char *filename)
{
	int len = strlen(filename);
	return (len > 6 && (strcmp(filename + len - 6, ".adpcm") == 0));
}

qboolean Bridge_Music_Play(const char *filename, qboolean loop)
{
	if (al_music_file) {
		stb_vorbis_close(al_music_file);
		al_music_file = NULL;
	}
	cleanup_adpcm();
	flush_buffers();

	if (is_adpcm_file(filename))
	{
		short *pcm = NULL;
		int num_samples = 0;

		if (ADPCM_Music_Load(filename, 2, 44100, &pcm, &num_samples) != 0)
		{
			Com_Printf("Bridge_Music: Failed to load ADPCM music %s\n", filename);
			return false;
		}

		adpcm_pcm_buf = pcm;
		adpcm_pcm_total = num_samples;
		adpcm_pcm_pos = 0;
		adpcm_rate = 44100;
		adpcm_channels = 2;
		adpcm_playing = true;
		al_music_playing = true;
		alSourcei(al_music_source, AL_SOURCE_RELATIVE, AL_TRUE);
		alSourcef(al_music_source, AL_GAIN, al_music_volume);
		return true;
	}

	int error;
	al_music_file = stb_vorbis_open_filename(filename, &error, NULL);
	if (!al_music_file) {
		Com_Printf("Bridge_Music: Failed to open music file %s\n", filename);
		return false;
	}

	al_music_playing = true;
	alSourcei(al_music_source, AL_SOURCE_RELATIVE, AL_TRUE);
	alSourcef(al_music_source, AL_GAIN, al_music_volume);
	return true;
}

void Bridge_Music_Stop(void)
{
	flush_buffers();
	if (al_music_file) {
		stb_vorbis_close(al_music_file);
		al_music_file = NULL;
	}
	cleanup_adpcm();
	al_music_playing = false;
}

void Bridge_Music_Pause(qboolean pause)
{
	if (pause) alSourcePause(al_music_source);
	else if (al_music_playing) alSourcePlay(al_music_source);
}

void Bridge_Music_SetVolume(float volume)
{
	al_music_volume = volume;
	alSourcef(al_music_source, AL_GAIN, al_music_volume);
}

void Bridge_Music_Update(void)
{
	if (!al_music_playing || !al_music_source) return;

	int processed;
	alGetSourcei(al_music_source, AL_BUFFERS_PROCESSED, &processed);
	while (processed--) {
		ALuint buffer;
		alSourceUnqueueBuffers(al_music_source, 1, &buffer);
		alDeleteBuffers(1, &buffer);
	}

	int queued;
	alGetSourcei(al_music_source, AL_BUFFERS_QUEUED, &queued);

	if (adpcm_playing)
	{
		while (queued < 4 && adpcm_pcm_buf)
		{
			short pcm[16384];
			int frame_size = adpcm_channels;
			int max_frames = 16384 / frame_size;
			int frames_avail = (adpcm_pcm_total - adpcm_pcm_pos) / frame_size;

			if (frames_avail <= 0)
			{
				adpcm_pcm_pos = 0;
				frames_avail = adpcm_pcm_total / frame_size;
				if (frames_avail <= 0) break;
			}

			int frames = (frames_avail < max_frames) ? frames_avail : max_frames;
			int samples = frames * frame_size;
			memcpy(pcm, adpcm_pcm_buf + adpcm_pcm_pos, samples * sizeof(short));
			adpcm_pcm_pos += samples;

			ALuint buffer;
			alGenBuffers(1, &buffer);
			alBufferData(buffer, AL_Common_GetFormat(2, adpcm_channels),
				     pcm, samples * sizeof(short), adpcm_rate);
			alSourceQueueBuffers(al_music_source, 1, &buffer);
			queued++;
		}
	}
	else if (al_music_file)
	{
		while (queued < 4) {
			short pcm[16384];
			stb_vorbis_info info = stb_vorbis_get_info(al_music_file);
			int n = stb_vorbis_get_samples_short_interleaved(al_music_file, info.channels, pcm, 16384);
			if (n <= 0) {
				stb_vorbis_seek_start(al_music_file);
				break;
			}

			ALuint buffer;
			alGenBuffers(1, &buffer);
			alBufferData(buffer, AL_Common_GetFormat(2, info.channels),
				     pcm, n * 2 * info.channels, info.sample_rate);
			alSourceQueueBuffers(al_music_source, 1, &buffer);
			queued++;
		}
	}

	ALint state;
	alGetSourcei(al_music_source, AL_SOURCE_STATE, &state);
	if (state != AL_PLAYING) {
		alSourcei(al_music_source, AL_SOURCE_RELATIVE, AL_TRUE);
		alSourcePlay(al_music_source);
	}
}

/* OGG_* compatibility wrappers — callers use these names */
void OGG_InitTrackList(void) { Music_InitTrackList(); }
void OGG_PlayTrack(const char *track, qboolean cdtrack, qboolean immediate) { Music_PlayTrack(track, cdtrack, immediate); }
void OGG_Stop(void) { Music_Stop(); }
int OGG_Status(void) { return Music_Status(); }
void OGG_Stream(void) { Music_Stream(); }
