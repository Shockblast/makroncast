#ifndef MUSIC_MAIN_H
#define MUSIC_MAIN_H

#include "../../../client/sound/header/local.h"

void Music_Init(void);
void Music_Shutdown(void);
void Music_Stream(void);
void Music_PlayTrack(const char *track, qboolean cdtrack, qboolean immediate);
void Music_Stop(void);
int  Music_Status(void);
void Music_InitTrackList(void);
size_t Music_GetBufferSize(void);

#endif /* MUS_MAIN_H */
