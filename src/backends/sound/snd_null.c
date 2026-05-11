/*
 * Makroncast - snd_null.c
 * 
 * [Native Makroncast Module]
 * 
 * Null sound backend implementation for the Bridge.
 * Used when sound is disabled or not available.
 */

#include "../../backends/bridge_sound.h"

qboolean Bridge_Snd_Init(snd_info_t *info)
{
	info->speed = 22050;
	info->channels = 2;
	info->samples = 512;
	info->submission_chunk = 512;
	info->hardware_managed = false;
	return true;
}

void Bridge_Snd_Shutdown(void) {}
void Bridge_Snd_Paint(void *buffer, int samples) {}
void Bridge_Snd_Update(void) {}
void Bridge_Snd_Submit(void) {}
int  Bridge_Snd_GetSamples(void) { return 0; }

qboolean Bridge_Mus_Play(const char *filename, qboolean loop) { return true; }
void     Bridge_Mus_Stop(void) {}
void     Bridge_Mus_Pause(qboolean pause) {}
void     Bridge_Mus_SetVolume(float volume) {}
void     Bridge_Mus_Update(void) {}
