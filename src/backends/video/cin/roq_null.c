/*
 * Makroncast - roq_null.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "../../../common/header/common.h"
#include "header/local.h"

static qboolean null_open(const char *name) { return false; }
static void null_close(void) {}
static byte *null_read_frame(byte *target) { return NULL; }

qboolean SCR_PlayRoq(const char *arg, const char *dot) { return false; }

cin_decoder_t cin_decoder_roq = {
	"roq", "null",
	null_open, null_close,
	null_read_frame, NULL, NULL,
	0, 0, 0, 0, 0, 0, 0, 0
};
