/*
 * Makroncast - kos_stream.h
 *
 * Dreamcast streaming audio via KallistiOS snd_stream (circular SPU loop,
 * gapless playback). Handles music (4-bit ADPCM: AICA hardware-decoded in
 * the default path — file I/O, start/prefill, poll, pause and volume run in
 * a dedicated KOS thread — or SH-4-decoded to PCM16 with
 * s_music_hwadpcm=0) and cinematic raw samples through a single stream,
 * switching source on demand.
 */

#ifndef MAKRONCAST_KOS_STREAM_H
#define MAKRONCAST_KOS_STREAM_H

#include "../../common/header/common.h"

int      KOS_Stream_Init(void);
void     KOS_Stream_Shutdown(void);

qboolean KOS_Stream_PlayAdpcm(const char *filename, qboolean loop);
/* HW-ADPCM shuffle: pre-open/prefetch the next track's first ring chunk
 * incrementally (spread across polls) so reaching EOF can stream into it
 * without stopping the AICA or blocking a frame on a synchronous prefill.
 * Pass NULL/"" to cancel a prepared track. */
void     KOS_Stream_PrepareNext(const char *filename, qboolean loop);
qboolean KOS_Stream_TrackSwitched(void); /* one-shot: auto-switch happened */
qboolean KOS_Stream_TrackEnded(void);
void     KOS_Stream_Stop(void);
void     KOS_Stream_Pause(qboolean pause);
void     KOS_Stream_SetVolume(float volume);
void     KOS_Stream_Poll(void);
qboolean KOS_Stream_IsActive(void);
int      KOS_Stream_RawLevel(void);

/* Cinema mode: re-allocates the stream with a small buffer, since the
 * 32KB music buffer parks ~0.37s of audio in the SPU (heard as a constant
 * A/V lag on cinematics). Must be balanced with KOS_Stream_EndCinema. */
qboolean KOS_Stream_BeginCinema(void);
void     KOS_Stream_EndCinema(void);

void     KOS_Stream_RawSamples(int samples, int rate, int width,
                               int channels, const byte *data, float volume);

#endif /* MAKRONCAST_KOS_STREAM_H */