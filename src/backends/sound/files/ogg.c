#include <errno.h>
#include "../../../client/header/client.h"
#include "../../../client/sound/header/local.h"
#include "../deco/vorbis.h"
#include "../deco/stb_vorbis.h"

void OGG_SaveState(void) {}
void OGG_RecoverState(void) {}

void OGG_LoadAsWav(char *filename, wavinfo_t *info, void **buffer)
{
	int error;
	stb_vorbis *v = stb_vorbis_open_filename(filename, &error, NULL);
	if (!v) {
		*buffer = NULL;
		return;
	}

	stb_vorbis_info vinfo = stb_vorbis_get_info(v);
	info->rate = vinfo.sample_rate;
	info->width = 2;
	info->channels = vinfo.channels;
	info->format = 0;

	int samples = stb_vorbis_stream_length_in_samples(v) * vinfo.channels;
	*buffer = Z_TagMalloc(samples * 2, TAG_SOUND);
	if (*buffer) {
		stb_vorbis_get_samples_short_interleaved(v, vinfo.channels, (short*)*buffer, samples);
		info->samples = samples / vinfo.channels;
	}

	stb_vorbis_close(v);
}
