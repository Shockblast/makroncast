/*
 * Makroncast - limits_pc.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#ifndef LIMITS_PC_H
#define LIMITS_PC_H

/* 
 * PC Engine Limits
 * Standard Quake II / Yamagi values.
 */

#define MAX_CLIENTS     32
#define MAX_EDICTS      1024
#define MAX_LIGHTSTYLES 256
#define MAX_MODELS      256
#define MAX_SOUNDS      256
#define MAX_IMAGES      256
#define MAX_ITEMS       256
#define MAX_GENERAL     (MAX_CLIENTS * 2)

/* OS / Path Limits */
#define MAX_OSPATH              256
#define LATCH_CVAR_SAVELENGTH   256

#endif /* LIMITS_PC_H */
