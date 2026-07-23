/*
 * Makroncast - music_null.c
 *
 * Null OGG music backend. Compiled when WITH_SOUND=no.
 *
 * The real implementation lives in backends/sound/files/ogg.c and is
 * only built when WITH_SOUND=yes. This file provides the OGG_* symbols
 * that yquake2's client code calls unconditionally so the linker is
 * happy.
 */

#include "../../../common/header/common.h"
#include "../deco/vorbis.h"
#include "../../client/sound/header/local.h"

void OGG_Init(void) {}
void OGG_Shutdown(void) {}
void OGG_InitTrackList(void) {}
void OGG_Stream(void) {}

void OGG_PlayTrack(const char *track, qboolean cdtrack, qboolean immediate) {}

void OGG_Stop(void) {}

void OGG_SaveState(void) {}
void OGG_RecoverState(void) {}

int OGG_Status(void) { return 0; }

void OGG_LoadAsWav(char *filename, wavinfo_t *info, void **buffer)
{
	if (buffer) *buffer = NULL;
}
