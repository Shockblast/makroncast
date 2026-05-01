/*
 * Makroncast - adpcm.c
 * 
 * [Tier 4 Override: Full Module Replacement]
 * 
 * Native ADPCM loader for Dreamcast.
 */

#include "../header/client.h"
#include "header/local.h"

// Standard Quake 2 playback rate for natively compressed effects
#define ADPCM_RATE 22050
#define ADPCM_CHANNELS 1

void S_LoadADPCM(char *name, wavinfo_t *info, void **data)
{
	int size;

	memset(info, 0, sizeof(*info));
	*data = NULL;

	size = FS_LoadFile(name, data);

	if (!*data)
	{
		return;
	}

	info->format = 20; // Internal format identifier for Yamaha/AICA ADPCM
	info->rate = ADPCM_RATE;
	info->width = 1; // Passed down as 1 byte (since we have 2 4-bit samples packed per byte)
	info->channels = ADPCM_CHANNELS;
	info->samples = size * 2; // 2 samples encode per byte
	info->dataofs = 0; // Pure RAW data chunk, no header
	info->loopstart = -1; 
}
