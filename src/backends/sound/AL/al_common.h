#ifndef SND_OPENAL_COMMON_H
#define SND_OPENAL_COMMON_H

#include "../../../common/header/common.h"
#include <AL/al.h>
#include <AL/alc.h>

#define STB_VORBIS_HEADER_ONLY
#include "../codecs/stb_vorbis.h"

/* No QAL abstraction needed — OpenAL linked directly on both platforms */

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
