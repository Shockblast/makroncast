/*
 * Makroncast - roq_pc.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

/*
 * PC RoQ cinematic decoder.
 *
 * Thin cin_decoder_t adapter over the libdreamroq pull API: the
 * decoder itself (chunk parsing, VQ unpack, DPCM audio) lives in
 * libdreamroq and is shared with the Dreamcast build, which drives
 * it blocking through roq_play (see roq_dc.c). This file only
 * adapts the frame-step model the cin player wants here on PC:
 * SCR_RunCinematic pulls one frame per 1/14s tick inside the main
 * loop, and audio chunks encountered along the way are forwarded
 * to S_RawSamples in file order by the open-time callback.
 *
 * Path note: roq_player_open() takes an OS path, but the FS layer
 * only hands out member names (FS_GetFilenameForHandle returns
 * "video/idlog.roq", not a filesystem path). roq_open therefore
 * tries the name as-is (cwd-relative) and then under every
 * non-pack FS search path (FS_NextPath), which is the layout the
 * PC mirror ships. A ROQ that exists only inside a PAK/PK3 has no
 * OS path to try, fails to open here, and the .cin fallback
 * applies -- the same limitation the Dreamcast player documents.
 */

#include "../../../common/header/common.h"
#include "../../../client/header/client.h"
#include "../../../client/sound/header/sound.h"
#include "../ref.h"
#include "header/local.h"
#include "dreamroqlib.h" /* from the sibling libdreamroq checkout (-I in Makefile) */

static roq_player_t *roq_player;

static int roq_pc_audio_cb(unsigned char *buf, int size, int channels)
{
	/* libdreamroq delivers a byte count; S_RawSamples wants a
	 * per-channel sample count (same conversion as roq_dc.c). */
	int count;

	if (channels <= 0)
		return ROQ_SUCCESS;
	count = size / (2 * channels);
	if (count > 0)
		S_RawSamples(count, 22050, 2, channels, buf,
		             Cvar_VariableValue("s_volume"));
	return ROQ_SUCCESS;
}

static qboolean roq_open(const char *filename)
{
	fileHandle_t fh;
	const char *member;
	const char *path = NULL;
	char memberbuf[MAX_OSPATH];
	char pathbuf[MAX_OSPATH];
	int sz;

	if (roq_player)
	{
		roq_player_close(roq_player);
		roq_player = NULL;
	}

	sz = FS_FOpenFile(filename, &fh, false);
	if (sz <= 0)
		return false;
	/* Member name with the search path's correct case, not an OS
	 * path: resolve it against the search paths below. */
	member = FS_GetFilenameForHandle(fh);
	Q_strlcpy(memberbuf, member ? member : filename, sizeof(memberbuf));
	FS_FCloseFile(fh);

	/* Try cwd-relative first, then each non-pack search path
	 * (FS_NextPath skips packs and starts at the gamedir). */
	roq_player = roq_player_open(memberbuf, 0, roq_pc_audio_cb);
	while (!roq_player && (path = FS_NextPath(path)) != NULL)
	{
		Com_sprintf(pathbuf, sizeof(pathbuf), "%s/%s", path, memberbuf);
		roq_player = roq_player_open(pathbuf, 0, roq_pc_audio_cb);
	}
	if (!roq_player)
		return false;

	/* roq_player_open probes to the INFO chunk, so the dimensions
	 * are known before the cin player sizes its frame buffers. */
	cin_decoder_roq.width = roq_player_width(roq_player);
	cin_decoder_roq.height = roq_player_height(roq_player);
	return true;
}

static void roq_close(void)
{
	if (roq_player)
	{
		roq_player_close(roq_player);
		roq_player = NULL;
	}
}

static byte *roq_read_frame(byte *target)
{
	unsigned short *src;
	unsigned short *dst;
	int width, stride, y;

	if (!roq_player || !target)
		return NULL;
	if (roq_player_read_frame(roq_player) != ROQ_SUCCESS)
		return NULL;

	width = roq_player_width(roq_player);
	stride = roq_player_stride(roq_player);
	src = (unsigned short *)roq_player_frame(roq_player);
	dst = (unsigned short *)target;
	/* The core decodes into POT-padded frames (stride x texture
	 * height); the cin player wants tight width x height rows. */
	for (y = 0; y < roq_player_height(roq_player); y++)
		Mem_Copy(dst + y * width, src + y * stride, width * 2);
	return target;
}

qboolean SCR_PlayRoq(const char *arg, const char *dot) { return false; }

/* PC cinematics run through cin_decoder, where cl.cinematictime > 0
 * already covers the menu cases SCR_RoqPlaying exists for on DC
 * (the blocking player never sets cinematictime); keep the old
 * false stub from the standalone decoder this file replaced. */
qboolean SCR_RoqPlaying(void) { return false; }

cin_decoder_t cin_decoder_roq = {
	"roq", "libdreamroq",
	roq_open, roq_close,
	roq_read_frame, NULL, NULL,
	0, 0, 16,
	22050, 2, 2,
	25, 0
};
