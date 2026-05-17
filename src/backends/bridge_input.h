#ifndef BRIDGE_INPUT_H
#define BRIDGE_INPUT_H

#include "../common/header/common.h"

/*
 * Mandatory Interface for Input Backends
 */

typedef struct {
	float mouse_dx;
	float mouse_dy;
	int   joy_x;
	int   joy_y;
	int   joy_buttons;
} input_state_t;

qboolean Bridge_In_Init(void);
void     Bridge_In_Shutdown(void);
void     Bridge_In_Update(void);
void     Bridge_In_Read(input_state_t *state);

#endif /* BRIDGE_INPUT_H */
