#ifndef BRIDGE_SOUND_H
#define BRIDGE_SOUND_H

/*
 * Sound Backend Interface (Bridge)
 * Implemented by snd_dc.c, snd_openal.c
 */

void Bridge_Snd_Init(void);
void Bridge_Snd_Shutdown(void);
void Bridge_Snd_Submit(void);

#endif /* BRIDGE_SOUND_H */
