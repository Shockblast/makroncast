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
 * The upper layer of the Quake II sound system. This is merely more
 * than an interface between the client and a backend. Currently only
 * two backends are supported:
 * - OpenAL, renders sound with OpenAL.
 * - SDL, has the same features than the original sound system.
 *
 * =======================================================================
 */

/*
 * Makroncast - snd_cvar.c
 *
 * Central registration for all sound cvars (s_* and s_music_*).
 */

#include "../../client/header/client.h"
#include "../../client/sound/header/local.h"

cvar_t *s_volume;
cvar_t *s_khz;
cvar_t *s_updaterate;
cvar_t *s_mixahead;
cvar_t *s_show;
cvar_t *s_ambient;
cvar_t *s_ps_sorting;
cvar_t *s_feedback_kind;
cvar_t *s_bsp_soundpos;
cvar_t *s_adpcm;
cvar_t *s_music;
cvar_t *s_music_shuffle;
cvar_t *s_music_volume;
cvar_t *s_music_ignoretrack0;
cvar_t *s_music_pausewithgame;
cvar_t *s_music_buffersize;
#ifdef PLATFORM_DC
/* 1 = stream the raw 4-bit ADPCM to the AICA and let its hardware decoder
 * play it (no SH-4 decode, 4x less data to the SPU ring); 0 = software
 * decode to PCM16 (the pre-hardware-path behaviour). */
cvar_t *s_music_hwadpcm;
/* 1 = run music open/prefill/poll in a dedicated KOS thread (better frame
 * pacing, but unsafe with the current SCIF SPI SD driver: another thread
 * can preempt a bit-banged block transfer and the SD fails with EIO).
 * 0 = main-thread music I/O (safe default on hardware). */
cvar_t *s_music_iothread;
#endif

#ifdef PLATFORM_PC
cvar_t *s_underwater;
cvar_t *s_underwater_gain_hf;
cvar_t *s_doppler;
cvar_t *s_reverb_preset;
cvar_t *s_occlusion_strength;
#endif

void S_Cvar_Init(void)
{
	s_volume              = Cvar_Get("s_volume", "0.7", CVAR_ARCHIVE);
	s_khz                 = Cvar_Get("s_khz", "11", CVAR_ARCHIVE);

#ifdef PLATFORM_DC
	/* DC assets are cooked at 11025 Hz and both DC backends mix in
	 * hardware at the file's own rate (SFX) or 44100 (music/cinema);
	 * s_khz only feeds the "Sound sampling rate" label. Pin it so a
	 * PC-carried config (s_khz 44) can't mislabel it. */
	if (strcmp(s_khz->string, "11") != 0)
		Cvar_Set("s_khz", "11");
#endif

	s_updaterate          = Cvar_Get("s_updaterate", "60", CVAR_ARCHIVE);
	s_mixahead            = Cvar_Get("s_mixahead", "0.14", CVAR_ARCHIVE);
	s_show                = Cvar_Get("s_show", "0", 0);
	s_ambient             = Cvar_Get("s_ambient", "1", CVAR_ARCHIVE);
	s_ps_sorting          = Cvar_Get("s_ps_sorting", "1", CVAR_ARCHIVE);
	s_feedback_kind       = Cvar_Get("s_feedback_kind", "0", CVAR_ARCHIVE); //rumble controll, stub for now
	s_bsp_soundpos        = Cvar_Get("s_bsp_soundpos", "1", CVAR_ARCHIVE);
	s_adpcm               = Cvar_Get("s_adpcm", "1", CVAR_ARCHIVE);
	s_music               = Cvar_Get("s_music", "1", CVAR_ARCHIVE);
	/* 0 = loop map track, 1 = random from map start, 2 = map track then random */
	s_music_shuffle       = Cvar_Get("s_music_shuffle", "0", CVAR_ARCHIVE);
	s_music_volume        = Cvar_Get("s_music_volume", "0.7", CVAR_ARCHIVE);
	s_music_ignoretrack0  = Cvar_Get("s_music_ignoretrack0", "1", CVAR_ARCHIVE);
	s_music_pausewithgame = Cvar_Get("s_music_pausewithgame", "0", CVAR_ARCHIVE);
	s_music_buffersize    = Cvar_Get("s_music_buffersize", "16", CVAR_ARCHIVE);

	#ifdef PLATFORM_DC
	s_music_hwadpcm       = Cvar_Get("s_music_hwadpcm", "1", CVAR_ARCHIVE);
	s_music_iothread      = Cvar_Get("s_music_iothread", "0", CVAR_ARCHIVE);
	#endif

	#ifdef PLATFORM_PC
	s_doppler             = Cvar_Get("s_doppler", "0", CVAR_ARCHIVE);
	s_reverb_preset       = Cvar_Get("s_reverb_preset", "-1", CVAR_ARCHIVE);
	s_occlusion_strength  = Cvar_Get("s_occlusion_strength", "0", CVAR_ARCHIVE);
	s_underwater          = Cvar_Get("s_underwater", "1", CVAR_ARCHIVE);
	s_underwater_gain_hf  = Cvar_Get("s_underwater_gain_hf", "0.25", CVAR_ARCHIVE);
	#endif

}
