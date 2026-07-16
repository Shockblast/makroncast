#include "al_common.h"
#include "../../backends/bridge_sound.h"
#include "../../client/sound/header/local.h"
#include "../deco/adpcm_sfx.h"

int active_buffers;
static qboolean streamPlaying;

static ALenum
AL_GetFormat(int width, int channels)
{
	return AL_Common_GetFormat(width, channels);
}

sfxcache_t *
AL_UploadSfx(sfx_t *s, wavinfo_t *s_info, byte *data, short volume,
			 int begin_length, int end_length,
			 int attack_length, int fade_length)
{
	sfxcache_t *sc;
	ALsizei size;
	ALenum format;
	ALuint name;

	format = AL_GetFormat(s_info->width, s_info->channels);

	if (s_info->format == ADPCM_FORMAT)
	{
		short *decoded = Z_TagMalloc(s_info->samples * sizeof(short), TAG_SOUND);
		ADPCM_Decode(data, decoded, s_info->samples);
		size = s_info->samples * sizeof(short);
		format = AL_FORMAT_MONO16;

		alGetError();
		alGenBuffers(1, &name);
		alBufferData(name, format, decoded, size, s_info->rate);
		Z_Free(decoded);
	}
	else
	{
		size = s_info->samples * s_info->width;

		if (!size)
		{
			return NULL;
		}

		alGetError();
		alGenBuffers(1, &name);
		alBufferData(name, format, data, size, s_info->rate);
	}

	active_buffers++;

	if (alGetError() != AL_NO_ERROR)
	{
		return NULL;
	}

	sc = s->cache = Z_TagMalloc(sizeof(*sc), TAG_SOUND);
	sc->length = ((uint64_t)s_info->samples * 1000) / s_info->rate;
	sc->loopstart = s_info->loopstart;
	sc->width = (s_info->format == ADPCM_FORMAT) ? 2 : s_info->width;
	sc->size = size;
	sc->format = s_info->format;
	sc->bufnum = name;
	sc->stereo = s_info->channels - 1;
	sc->volume = volume;
	sc->begin = begin_length * 1000 / s_info->rate;
	sc->end = end_length * 1000 / s_info->rate;
	sc->fade = fade_length * 1000 / s_info->rate;
	sc->attack = attack_length * 1000 / s_info->rate;

	return sc;
}

void
AL_DeleteSfx(sfx_t *s)
{
	sfxcache_t *sc;
	ALuint name;

	sc = s->cache;

	if (!sc)
	{
		return;
	}

	name = sc->bufnum;
	alDeleteBuffers(1, &name);
	active_buffers--;
}

void
AL_RawSamples(int samples, int rate, int width, int channels,
		const byte *data, float volume)
{
	ALuint buffer;
	ALuint format = 0;

	format = AL_GetFormat(width, channels);

	alGenBuffers(1, &buffer);
	alBufferData(buffer, format, (ALvoid *)data,
			(samples * width * channels), rate);
	active_buffers++;

	if (volume > 1.0f)
	{
		volume = 1.0f;
	}

	alSourcef(al_music_source, AL_GAIN, volume);

	alSourceQueueBuffers(al_music_source, 1, &buffer);

	ALint state;
	alGetSourcei(al_music_source, AL_SOURCE_STATE, &state);
	if (state != AL_PLAYING)
	{
		alSourcePlay(al_music_source);
		streamPlaying = true;
	}

	s_rawend += samples;
}

void Bridge_Snd_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume)
{
	AL_RawSamples(samples, rate, width, channels, data, volume);
}

void Bridge_Snd_Update(void)
{
	alListener3f(AL_POSITION, AL_UnpackVector(listener_origin));

	ALfloat orientation[] = {
		-listener_forward[1], listener_forward[2], -listener_forward[0],
		-listener_up[1], listener_up[2], -listener_up[0]
	};
	alListenerfv(AL_ORIENTATION, orientation);

	AL_Platform_Update();
}

void Bridge_Snd_Paint(void *buffer, int samples)
{
}

void Bridge_Snd_Submit(void)
{
}
