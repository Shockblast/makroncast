/*
 * Makroncast - music_null.c
 *
 * Null music backend. Compiled when WITH_SOUND=no.
 *
 * The real implementation lives in music_main.c and files/ogg.c.
 * This file provides the Music_* stubs so the linker is happy.
 */

#include "../../../common/header/common.h"
#include "music_main.h"
#include "../../client/sound/header/local.h"

void Music_Init(void) {}
void Music_Shutdown(void) {}
void Music_InitTrackList(void) {}
void Music_Stream(void) {}

void Music_PlayTrack(const char *track, qboolean cdtrack, qboolean immediate) {}

void Music_Stop(void) {}

void Music_SaveState(void) {}
void Music_RecoverState(void) {}

int Music_Status(void) { return 0; }

void Music_LoadAsWav(char *filename, wavinfo_t *info, void **buffer)
{
	if (buffer) *buffer = NULL;
}
