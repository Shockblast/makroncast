/*
 * Makroncast - snd_null.c
 *
 * Null sound backend. Compiled when WITH_SOUND=no.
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

void S_Init(void) {}
void S_Shutdown(void) {}

void S_StartSound(vec3_t origin, int entnum, int entchannel,
                  struct sfx_s *sfx, float fvol, float attenuation,
                  float timeofs) {}

void S_StartLocalSound(const char *sound) {}

void S_RawSamples(int samples, int rate, int width, int channels,
                  const byte *data, float volume) {}

void S_StopAllSounds(void) {}
void S_FreeAllSounds(void) {}

void S_Update(vec3_t origin, vec3_t forward, vec3_t right, vec3_t up) {}

void S_BeginRegistration(void) {}
void S_EndRegistration(void) {}

struct sfx_s *S_RegisterSound(const char *name) { return NULL; }

size_t S_GetSoundRamStats(void) { return 0; }

size_t AL_GetTotalBytes(void) { return 0; }
