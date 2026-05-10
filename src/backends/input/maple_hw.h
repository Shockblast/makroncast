#ifndef MAPLE_HW_H
#define MAPLE_HW_H

#include "header/client.h"

typedef struct {
    int buttons;
    int ltrig, rtrig;
    int joyx, joyy;
} dc_controller_state_t;

typedef struct {
    float dx, dy;
    int buttons;
} dc_mouse_state_t;

void DC_HW_Init(void);
void DC_HW_Poll(dc_controller_state_t *cont, dc_mouse_state_t *mouse);
int  DC_HW_TranslateKey(int maple_key);

#endif
