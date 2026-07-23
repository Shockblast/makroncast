#ifndef BACKENDS_BRIDGE_SOUND_H
#define BACKENDS_BRIDGE_SOUND_H

#include "../../common/header/common.h"

/**
 * Bridge_Sound: Hardware Abstraction Layer for Makroncast Audio Backend.
 */

typedef struct {
	int speed;
	int channels;
	int samples;
	int submission_chunk;
	qboolean hardware_managed;
} snd_info_t;

/* Mandatory Bridge Interface */
qboolean Bridge_Snd_Init(snd_info_t *info);
void     Bridge_Snd_Shutdown(void);

/* Audio Lifecycle */
void     Bridge_Snd_Paint(void *buffer, int samples);
void     Bridge_Snd_Update(void);
void     Bridge_Snd_Submit(void);

/* Stats and Capabilities */
int      Bridge_Snd_GetSamples(void);
void     Bridge_Snd_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume);

/* Music / Streaming Interface */
qboolean Bridge_Music_Play(const char *filename, qboolean loop);
void     Bridge_Music_Stop(void);
void     Bridge_Music_Pause(qboolean pause);
void     Bridge_Music_SetVolume(float volume);
void     Bridge_Music_Update(void);

#endif /* BACKENDS_BRIDGE_SOUND_H */
