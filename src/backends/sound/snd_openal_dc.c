/*
 * Makroncast - snd_openal_dc.c
 * 
 * [Native Makroncast Module]
 * 
 * OpenAL Hardware driver for Dreamcast using ALDC library.
 * This backend provides 3D spatialization and hardware mixing.
 */

#include <AL/al.h>
#include <AL/alc.h>
#include "../header/client.h"
#include "../../client/sound/header/local.h"
#include "../../backends/bridge_sound.h"

/* Coordinates translation (Quake to OpenAL) */
#define AL_UnpackVector(v) -v[1], v[2], -v[0]

/* Internal state */
static ALCdevice  *al_device = NULL;
static ALCcontext *al_context = NULL;
static ALuint     al_sources[MAX_CHANNELS];
static ALuint     al_music_source;
static qboolean   al_initialized = false;

/* Music streaming state */
#define MUSIC_BUFFERS 4
#define MUSIC_BUF_SIZE (32 * 1024)
static ALuint     al_music_buffers[MUSIC_BUFFERS];
static qboolean   al_music_playing = false;

/* ----------------------------------------------------------------- */

static ALenum AL_GetFormat(int width, int channels)
{
    if (width == 1) return (channels == 1) ? AL_FORMAT_MONO8 : AL_FORMAT_STEREO8;
    return (channels == 1) ? AL_FORMAT_MONO16 : AL_FORMAT_STEREO16;
}

/* Mandatory Bridge Interface */

qboolean Bridge_Snd_Init(snd_info_t *info)
{
    if (al_initialized) return true;

    Com_Printf("Snd_OpenAL_DC: Initializing ALDC...\n");

    al_device = alcOpenDevice(NULL);
    if (!al_device) {
        Com_Printf("Snd_OpenAL_DC: Failed to open device.\n");
        return false;
    }

    al_context = alcCreateContext(al_device, NULL);
    alcMakeContextCurrent(al_context);

    /* Generate sources for SFX */
    alGenSources(MAX_CHANNELS, al_sources);
    
    /* Generate source for Music */
    alGenSources(1, &al_music_source);
    alGenBuffers(MUSIC_BUFFERS, al_music_buffers);

    /* Setup default listener */
    alListener3f(AL_POSITION, 0, 0, 0);
    alListener3f(AL_VELOCITY, 0, 0, 0);

    info->speed = 44100;
    info->channels = 2;
    info->samples = 1024;
    info->submission_chunk = 512;
    info->hardware_managed = true;

    al_initialized = true;
    return true;
}

void Bridge_Snd_Shutdown(void)
{
    if (!al_initialized) return;

    alSourceStopv(MAX_CHANNELS, al_sources);
    alDeleteSources(MAX_CHANNELS, al_sources);
    alDeleteSources(1, &al_music_source);
    alDeleteBuffers(MUSIC_BUFFERS, al_music_buffers);

    alcMakeContextCurrent(NULL);
    alcDestroyContext(al_context);
    alcCloseDevice(al_device);

    al_initialized = false;
}

void Bridge_Snd_Paint(void *buffer, int samples)
{
    /* Hardware managed: No software mixing needed */
}

void Bridge_Snd_Submit(void)
{
    /* OpenAL handles submission internally */
}

int Bridge_Snd_GetSamples(void)
{
    return 0; /* Not applicable for hardware managed */
}

/* Music / Streaming Interface */

qboolean Bridge_Mus_Play(const char *filename, qboolean loop)
{
    /* Note: In a full implementation, we would open the file here.
     * For now, we set the state. The actual streaming logic depends
     * on the file format (ADPCM/PCM) supported by ALDC.
     */
    Com_Printf("Snd_OpenAL_DC: Play music %s\n", filename);
    al_music_playing = true;
    return true;
}

void Bridge_Mus_Stop(void)
{
    alSourceStop(al_music_source);
    al_music_playing = false;
}

void Bridge_Mus_Pause(qboolean pause)
{
    if (pause) alSourcePause(al_music_source);
    else if (al_music_playing) alSourcePlay(al_music_source);
}

void Bridge_Mus_SetVolume(float volume)
{
    alSourcef(al_music_source, AL_GAIN, volume);
}

void Bridge_Mus_Update(void)
{
    if (!al_music_playing) return;
    
    /* TODO: Implement circular buffer update for music streaming */
}

/* Specific wrappers for sound.c (delegated by dispatcher) */

void Bridge_Snd_Update(void)
{
    /* Update listener position and orientation */
    alListener3f(AL_POSITION, AL_UnpackVector(listener_origin));
    
    ALfloat orientation[] = { 
        -listener_forward[1], listener_forward[2], -listener_forward[0],
        -listener_up[1], listener_up[2], -listener_up[0] 
    };
    alListenerfv(AL_ORIENTATION, orientation);
}

void AL_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume)
{
    /* Used for cinematics or direct streaming */
    ALuint buffer;
    alGenBuffers(1, &buffer);
    alBufferData(buffer, AL_GetFormat(width, channels), data, samples * width * channels, rate);
    alSourceQueueBuffers(al_music_source, 1, &buffer);
    
    ALint state;
    alGetSourcei(al_music_source, AL_SOURCE_STATE, &state);
    if (state != AL_PLAYING) alSourcePlay(al_music_source);
}
