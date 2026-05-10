#ifndef BRIDGE_INPUT_H
#define BRIDGE_INPUT_H

/*
 * Input Backend Interface (Bridge)
 * Implemented by in_dc.c, in_pc.c
 */

void Bridge_In_Init(void);
void Bridge_In_Shutdown(void);
void Bridge_In_Update(void);

#endif /* BRIDGE_INPUT_H */
