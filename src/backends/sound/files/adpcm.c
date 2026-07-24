/*
 * Makroncast - adpcm.c
 * 
 * Native ADPCM loader for Dreamcast.
 */

#include "../../../client/header/client.h"
#include "../../../client/sound/header/local.h"

//#define ADPCM_RATE 22050
#define ADPCM_RATE 11025
#define ADPCM_CHANNELS 1

void S_LoadADPCM(char *name, wavinfo_t *info, void **data)
{
	int size;

	CPU_Memset(info, 0, sizeof(*info));
	*data = NULL;

	size = FS_LoadFile(name, data);

	if (!*data)
	{
		return;
	}

	info->format = ADPCM_FORMAT;
	info->rate = ADPCM_RATE;
	info->width = 1; /* 2 4-bit samples packed per byte */
	info->channels = ADPCM_CHANNELS;
	info->samples = size * 2; /* 2 samples per byte */
	info->dataofs = 0; /* raw data, no header */
	info->loopstart = -1; 
}
