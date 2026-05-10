#ifndef BRIDGE_VIDEO_H
#define BRIDGE_VIDEO_H

/*
 * Video Backend Interface (Bridge)
 * Implemented by vid_dc.c, vid_pc.c
 */

void Bridge_Vid_Init(void);
void Bridge_Vid_Shutdown(void);
void Bridge_Vid_BeginFrame(void);
void Bridge_Vid_EndFrame(void);
void Bridge_Vid_SetPalette(const unsigned char *palette);

#endif /* BRIDGE_VIDEO_H */
