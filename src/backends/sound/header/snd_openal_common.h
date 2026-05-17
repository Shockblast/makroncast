#ifndef SND_OPENAL_COMMON_H
#define SND_OPENAL_COMMON_H

#include "../../../common/header/common.h"
#include <AL/al.h>
#include <AL/alc.h>

#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.h"

/* 
 * Macro Abstraction: AL vs QAL
 * This allows common code to use al* functions while PC uses qal* pointers.
 */
#if !defined(__dreamcast__) && !defined(__sh__)
	#include "qal.h"
	#define alGenSources qalGenSources
	#define alDeleteSources qalDeleteSources
	#define alSourcef qalSourcef
	#define alSource3f qalSource3f
	#define alSourcefv qalSourcefv
	#define alSourcei qalSourcei
	#define alSourcePlay qalSourcePlay
	#define alSourceStop qalSourceStop
	#define alSourcePause qalSourcePause
	#define alSourceQueueBuffers qalSourceQueueBuffers
	#define alSourceUnqueueBuffers qalSourceUnqueueBuffers
	#define alGenBuffers qalGenBuffers
	#define alDeleteBuffers qalDeleteBuffers
	#define alBufferData qalBufferData
	#define alListener3f qalListener3f
	#define alListenerfv qalListenerfv
	#define alGetSourcei qalGetSourcei
	#define alGetError qalGetError
	#define alcOpenDevice qalcOpenDevice
	#define alcCloseDevice qalcCloseDevice
	#define alcCreateContext qalcCreateContext
	#define alcDestroyContext qalcDestroyContext
	#define alcMakeContextCurrent qalcMakeContextCurrent
	#define alDistanceModel qalDistanceModel
#endif

/* Shared OpenAL State */
extern ALuint al_music_source;

/* Platform-specific update hook */
void AL_Platform_Update(void);

/* Coordinates translation (Quake to OpenAL) */
#define AL_UnpackVector(v) -v[1], v[2], -v[0]

/* Format mapping helper */
static inline ALenum AL_Common_GetFormat(int width, int channels)
{
	if (width == 1) return (channels == 1) ? AL_FORMAT_MONO8 : AL_FORMAT_STEREO8;
	return (channels == 1) ? AL_FORMAT_MONO16 : AL_FORMAT_STEREO16;
}

#endif /* SND_OPENAL_COMMON_H */
