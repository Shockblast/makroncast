/*
 * Makroncast - kos_stream.h
 *
 * Dreamcast streaming audio via KallistiOS snd_stream (circular SPU loop,
 * gapless playback). Handles music (ADPCM decoded to PCM) and cinematic
 * raw samples through a single stream, switching source on demand.
 */

#ifndef MAKRONCAST_KOS_STREAM_H
#define MAKRONCAST_KOS_STREAM_H

#include "../../common/header/common.h"

int      KOS_Stream_Init(void);
void     KOS_Stream_Shutdown(void);

qboolean KOS_Stream_PlayAdpcm(const char *filename, qboolean loop);
void     KOS_Stream_Stop(void);
void     KOS_Stream_Pause(qboolean pause);
void     KOS_Stream_SetVolume(float volume);
void     KOS_Stream_Poll(void);

void     KOS_Stream_RawSamples(int samples, int rate, int width,
                               int channels, const byte *data, float volume);

#endif /* MAKRONCAST_KOS_STREAM_H */