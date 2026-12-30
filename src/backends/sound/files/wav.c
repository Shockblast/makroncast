/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307,
 * USA.
 *
 * =======================================================================
 *
 * This file implements a subset of the WAVE audio file format.
 *
 * =======================================================================
 */

/*
 * Makroncast - wav.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

/*
 * Microsoft WAVE format loader for Quake II.
 *
 * Implements a subset of the WAVE audio file format.
 */

#include "../../../client/header/client.h"
#include "../../../client/sound/header/local.h"

static int
ReadLE16(const byte *p)
{
	return (int)p[0] | ((int)p[1] << 8);
}

static int
ReadLE32(const byte *p)
{
	return (int)((uint32_t)p[0] |
		((uint32_t)p[1] << 8) |
		((uint32_t)p[2] << 16) |
		((uint32_t)p[3] << 24));
}

wavinfo_t
GetWavinfo(char *name, byte *wav, int wavlength)
{
	wavinfo_t info;
	const byte *end;
	const byte *p;
	const byte *fmt_data;
	int fmt_len;
	int have_fmt;
	int have_data;
	int data_ofs;
	int data_len;
	int format;
	uint32_t list_samples;
	int samples;

	Mem_Zero(&info, sizeof(info));
	info.loopstart = -1;

	if (!wav || wavlength < 12)
	{
		Com_Printf("Missing RIFF/WAVE chunks\n");
		return info;
	}

	if (memcmp(wav, "RIFF", 4) != 0 || memcmp(wav + 8, "WAVE", 4) != 0)
	{
		Com_Printf("Missing RIFF/WAVE chunks\n");
		return info;
	}

	end = wav + wavlength;
	p = wav + 12;
	fmt_data = NULL;
	fmt_len = 0;
	have_fmt = 0;
	have_data = 0;
	data_ofs = 0;
	data_len = 0;
	list_samples = 0;

	while ((size_t)(end - p) >= 8)
	{
		const byte *chunk = p;
		uint32_t len;

		len = (uint32_t)ReadLE32(p + 4);
		p += 8;

		if (len > (uint32_t)(end - p))
		{
			/* Truncated/malformed chunk: stop scanning. */
			break;
		}

		if (!memcmp(chunk, "fmt ", 4))
		{
			if (!have_fmt)
			{
				fmt_data = p;
				fmt_len = (int)len;
				have_fmt = 1;
			}
		}
		else if (!memcmp(chunk, "cue ", 4))
		{
			if (len >= 36)
			{
				/* Payload +24: loop start sample (original offset). */
				uint32_t ls = (uint32_t)ReadLE32(p + 24);
				info.loopstart = (ls <= 0x7FFFFFFFu) ? (int)ls : -1;
			}
		}
		else if (!memcmp(chunk, "LIST", 4))
		{
			/* cooledit-style cue length marker (original quirk). */
			if (info.loopstart != -1 && len >= 24 &&
				!memcmp(p + 20, "mark", 4))
			{
				list_samples = (uint32_t)ReadLE32(p + 16);
			}
		}
		else if (!memcmp(chunk, "data", 4))
		{
			if (!have_data)
			{
				data_ofs = (int)(p - wav);
				data_len = (int)len;
				have_data = 1;
			}
		}

		p += len;
		if (len & 1)
		{
			if (p < end)
			{
				p++;
			}
			else
			{
				break;
			}
		}
	}

	if (!have_fmt || fmt_len < 16)
	{
		Com_Printf("Missing fmt chunk\n");
		return info;
	}

	format = ReadLE16(fmt_data);
	if (format != 1)
	{
		Com_Printf("Microsoft PCM format only\n");
		return info;
	}

	info.channels = ReadLE16(fmt_data + 2);
	info.rate = ReadLE32(fmt_data + 4);
	info.width = ReadLE16(fmt_data + 14) / 8;

	if (info.channels < 1 || info.channels > 2)
	{
		Com_Printf("Invalid number of channels\n");
		info.channels = 0;
		return info;
	}
	if (info.rate <= 0 || info.rate > 1000000)
	{
		Com_Printf("Invalid sample rate\n");
		info.rate = 0;
		return info;
	}
	/* WAV PCM helpers support 8/16-bit only. */
	if (info.width != 1 && info.width != 2)
	{
		Com_Printf("Invalid bits per sample\n");
		info.width = 0;
		return info;
	}

	if (!have_data)
	{
		Com_Printf("Missing data chunk\n");
		return info;
	}

	samples = data_len / info.width;
	if (info.loopstart != -1 && list_samples != 0)
	{
		uint64_t total = (uint64_t)(uint32_t)info.loopstart + list_samples;
		if (total > 0x7FFFFFFFu)
		{
			Com_Printf("Invalid loop length\n");
			info.samples = 0;
			return info;
		}
		info.samples = (int)total;
	}

	if (info.samples)
	{
		if (samples < info.samples)
		{
			Com_Error(ERR_DROP, "%s: Sound %s has a bad loop length",
				__func__, name);
		}
	}
	else
	{
		info.samples = samples;
	}

	info.dataofs = data_ofs;

	return info;
}
