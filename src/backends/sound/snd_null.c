/*
 * Makroncast - snd_null.c
 *
 * Null sound backend. Compiled when SND_BACKEND=off.
 *
 * Provides two layers of stubs:
 *   - Bridge_*: the hardware abstraction layer the dispatcher (snd_main.c)
 *     talks to. Always present so the engine can call S_Init even when the
 *     real platform backend is not built.
 *   - S_* + snd_is_underwater: the engine-level sound symbols that yquake2's
 *     client code calls unconditionally. We must satisfy the linker.
 *
 * For the OGG music counterpart see ogg_null.c.
 */

#include "../../backends/hal_sound.h"
#include "../../client/sound/header/sound.h"
#include "../../client/sound/header/local.h"
#include "kos_stream.h"

/* Listener pose and KOS stream state live in the real backends; the null
 * build still needs them: cinematics (roq_dc) and temp entities read the
 * listener, and roq_dc drives KOS_Stream_* directly. */

/* --- Listener pose (cf. sound.c) --- */

vec3_t listener_origin;
vec3_t listener_forward;
vec3_t listener_right;
vec3_t listener_up;

/* --- Bridge interface (hardware abstraction layer) --- */

qboolean SND_Init(snd_info_t *info)
{
	info->speed = 22050;
	info->channels = 2;
	info->samples = 512;
	info->submission_chunk = 512;
	info->hardware_managed = false;
	return true;
}

void SND_Shutdown(void) {}
void SND_Paint(void *buffer, int samples) {}
void SND_Update(void) {}
void SND_Submit(void) {}
int  SND_GetSamples(void) { return 0; }

qboolean MUS_Play(const char *filename, qboolean loop) { return true; }
void     MUS_Stop(void) {}
void     MUS_Pause(qboolean pause) {}
void     MUS_SetVolume(float volume) {}
void     MUS_Update(void) {}

/* --- Engine-level sound API (referenced by yquake2 client code) --- */

qboolean snd_is_underwater = false;

void S_Init(void)
{
	S_Cvar_Init();
}
void S_Shutdown(void) {}

void S_StartSound(vec3_t origin, int entnum, int entchannel,
                  struct sfx_s *sfx, float fvol, float attenuation,
                  float timeofs) {}

void S_StartLocalSound(const char *sound) {}

void S_RawSamples(int samples, int rate, int width, int channels,
                  const byte *data, float volume) {}

void S_StopAllSounds(void) {}
void S_FreeAllSounds(void) {}
void S_Activate(qboolean active) { (void)active; }

void S_Update(vec3_t origin, vec3_t forward, vec3_t right, vec3_t up) {}

void S_BeginRegistration(void) {}
void S_EndRegistration(void) {}

struct sfx_s *S_RegisterSound(const char *name) { return NULL; }

size_t S_GetSoundRamStats(void) { return 0; }

size_t AL_GetTotalBytes(void) { return 0; }

/* --- KOS stream stubs (roq_dc drives these directly; silent when off) --- */

int KOS_Stream_Init(void) { return -1; }
void KOS_Stream_Shutdown(void) {}

qboolean KOS_Stream_PlayAdpcm(const char *filename, qboolean loop) { return false; }
void KOS_Stream_Stop(void) {}
void KOS_Stream_Pause(qboolean pause) {}
void KOS_Stream_SetVolume(float volume) {}
void KOS_Stream_Poll(void) {}
qboolean KOS_Stream_IsActive(void) { return false; }
int KOS_Stream_RawLevel(void) { return 0; }

qboolean KOS_Stream_BeginCinema(void) { return true; }
void KOS_Stream_EndCinema(void) {}

void KOS_Stream_RawSamples(int samples, int rate, int width,
			   int channels, const byte *data, float volume) {}
