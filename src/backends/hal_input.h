/*
 * Makroncast - hal_input.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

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
	int   joy2_x;
	int   joy2_y;
} input_state_t;

qboolean HID_Init(void);
void     HID_Shutdown(void);
void     HID_Update(void);
void     HID_Read(input_state_t *state);

/* Shared SDL event loop (used by in_pc.c and in_sdl_dc.c) */
void     HID_UpdateCommon(void);

#endif /* BRIDGE_INPUT_H */
