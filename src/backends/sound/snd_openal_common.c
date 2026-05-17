#include "header/snd_openal_common.h"
#include "../../backends/bridge_sound.h"
#include "../../client/sound/header/local.h"

/* 
 * Common OpenAL Bridge Implementation
 */

void Bridge_Snd_Update(void)
{
	/* Update listener position and orientation */
	alListener3f(AL_POSITION, AL_UnpackVector(listener_origin));
	
	ALfloat orientation[] = { 
		-listener_forward[1], listener_forward[2], -listener_forward[0],
		-listener_up[1], listener_up[2], -listener_up[0] 
	};
	alListenerfv(AL_ORIENTATION, orientation);

	/* Call platform specific update (if any) */
	AL_Platform_Update();
}

void Bridge_Snd_Paint(void *buffer, int samples)
{
	/* Hardware managed backends do not need software mixing */
}

void Bridge_Snd_Submit(void)
{
	/* OpenAL handles submission internally */
}

/* 
 * Common Music Implementation (STB Vorbis)
 */
ALuint al_music_source = 0;
static stb_vorbis *al_mus_file = NULL;
static qboolean   al_mus_playing = false;
static float      al_mus_volume = 1.0f;

qboolean Bridge_Mus_Play(const char *filename, qboolean loop)
{
	int error;
	
	if (al_mus_file) {
		stb_vorbis_close(al_mus_file);
		al_mus_file = NULL;
	}

	al_mus_file = stb_vorbis_open_filename(filename, &error, NULL);
	if (!al_mus_file) {
		Com_Printf("Snd_OpenAL_Common: Failed to open music file %s\n", filename);
		return false;
	}

	al_mus_playing = true;
	alSourcef(al_music_source, AL_GAIN, al_mus_volume);
	
	return true;
}

void Bridge_Mus_Stop(void)
{
	if (al_music_source) {
		int processed;
		alSourceStop(al_music_source);
		alGetSourcei(al_music_source, AL_BUFFERS_QUEUED, &processed);
		while (processed--) {
			ALuint buffer;
			alSourceUnqueueBuffers(al_music_source, 1, &buffer);
			alDeleteBuffers(1, &buffer);
		}
	}

	if (al_mus_file) {
		stb_vorbis_close(al_mus_file);
		al_mus_file = NULL;
	}
	al_mus_playing = false;
}

void Bridge_Mus_Pause(qboolean pause)
{
	if (pause) alSourcePause(al_music_source);
	else if (al_mus_playing) alSourcePlay(al_music_source);
}

void Bridge_Mus_SetVolume(float volume)
{
	al_mus_volume = volume;
	alSourcef(al_music_source, AL_GAIN, al_mus_volume);
}

void Bridge_Mus_Update(void)
{
	if (!al_mus_playing || !al_mus_file || !al_music_source) return;

	int processed;
	alGetSourcei(al_music_source, AL_BUFFERS_PROCESSED, &processed);

	while (processed--) {
		ALuint buffer;
		alSourceUnqueueBuffers(al_music_source, 1, &buffer);
		alDeleteBuffers(1, &buffer);
	}

	int queued;
	alGetSourcei(al_music_source, AL_BUFFERS_QUEUED, &queued);
	
	/* Keep 4 buffers queued (approx 1 second of audio) */
	while (queued < 4) {
		short pcm[16384];
		stb_vorbis_info info = stb_vorbis_get_info(al_mus_file);
		int n = stb_vorbis_get_samples_short_interleaved(al_mus_file, info.channels, pcm, 16384);
		if (n <= 0) {
			/* Loop logic */
			stb_vorbis_seek_start(al_mus_file);
			break;
		}

		ALuint buffer;
		alGenBuffers(1, &buffer);
		alBufferData(buffer, AL_Common_GetFormat(2, info.channels), pcm, n * 2 * info.channels, info.sample_rate);
		alSourceQueueBuffers(al_music_source, 1, &buffer);
		queued++;
	}

	ALint state;
	alGetSourcei(al_music_source, AL_SOURCE_STATE, &state);
	if (state != AL_PLAYING) alSourcePlay(al_music_source);
}
