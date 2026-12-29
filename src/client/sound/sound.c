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

#include "header/local.h"

#ifdef DEBUG_BUILD
#include <ramcast/ramcast_debug.h>
#endif
#include "../header/client.h"
#include "../../backends/metrics/metrics_load.h"
#include "../../backends/sound/music/music_main.h"
#include "../../backends/sound/music/music_main.h"

/* During registration it is possible to have more sounds
   than could actually be referenced during gameplay,
   because we don't want to free anything until we are
   sure we won't need it. */
#define MAX_SFX (MAX_SOUNDS * 2)
#define MAX_PLAYSOUNDS 128

/* Maximum length (seconds) of audio data to test for silence. */
#define S_MAX_LEN_TO_TEST_FOR_SILENCE_S (2)

/* Minimum length (milliseconds) of audio data to treat as silence. */
#define S_MIN_LEN_TO_TREAT_AS_SILENCE_MS (3)

/* Minimum amplitude absolute value of unsigned 8-bit audio data to treat as silence. */
#define S_MIN_ABS_AMP_8_TO_TREAT_AS_SILENCE (1)

/* Minimum amplitude absolute value of signed 16-bit audio data to treat as silence. */
#define S_MIN_ABS_AMP_16_TO_TREAT_AS_SILENCE (2)


vec3_t listener_origin;
vec3_t listener_forward;
vec3_t listener_right;
vec3_t listener_up;

static playsound_t s_playsounds[MAX_PLAYSOUNDS];
static playsound_t s_freeplays;
playsound_t s_pendingplays;

cvar_t *s_testsound;

channel_t channels[MAX_CHANNELS];
static int num_sfx;
static int sound_max;
int paintedtime;
int s_numchannels;
int s_rawend;
static int s_registration_sequence = 0;
portable_samplepair_t *s_rawsamples;
static sfx_t *known_sfx;
static mem_buffer_t known_sfx_buf = NULL;
sndstarted_t sound_started = SS_NOT;
sound_t sound;
static qboolean s_registering;
static qboolean s_preloading_persistent;
qboolean s_active;

/* Permanent sound pool: loaded once and never freed on map transitions.
 * Fixed list covers UI/menu, fixed hazards, all first-person weapon sounds
 * and baseq2 item sounds (excluding unused/multiplayer-only ones). The
 * active player model's sexed set is registered at map precache time. */
static const char *const s_persistent_fixed[] = {
	"misc/menu1.wav",
	"misc/menu2.wav",
	"misc/menu3.wav",
	"player/lava_in.wav",
	"player/burn1.wav",
	"player/burn2.wav",
	"weapons/bfg__f1y.wav", "weapons/bfg__l1a.wav", "weapons/bfg__x1b.wav",
	"weapons/bfg_hum.wav", "weapons/blastf1a.wav", "weapons/chngnd1a.wav",
	"weapons/chngnl1a.wav", "weapons/chngnu1a.wav", "weapons/grenlb1b.wav",
	"weapons/grenlf1a.wav", "weapons/grenlr1b.wav", "weapons/grenlx1a.wav",
	"weapons/hgrena1b.wav", "weapons/hgrenb1a.wav", "weapons/hgrenb2a.wav",
	"weapons/hgrenc1b.wav", "weapons/hgrent1a.wav", "weapons/hyprbd1a.wav",
	"weapons/hyprbf1a.wav", "weapons/hyprbl1a.wav", "weapons/hyprbu1a.wav",
	"weapons/laser2.wav", "weapons/lashit.wav", "weapons/machgf1b.wav",
	"weapons/machgf2b.wav", "weapons/machgf3b.wav", "weapons/machgf4b.wav",
	"weapons/machgf5b.wav", "weapons/noammo.wav", "weapons/railgf1a.wav",
	"weapons/railgr1a.wav", "weapons/rg_hum.wav", "weapons/rockfly.wav",
	"weapons/rocklf1a.wav", "weapons/rocklr1b.wav", "weapons/rocklx1a.wav",
	"weapons/shotgf1b.wav", "weapons/shotgr1b.wav", "weapons/sshotf1b.wav",
	"weapons/xpld_wat.wav",
	"items/airout.wav", "items/damage.wav", "items/damage2.wav",
	"items/damage3.wav", "items/l_health.wav", "items/m_health.wav",
	"items/n_health.wav", "items/pkup.wav", "items/protect.wav",
	"items/protect2.wav", "items/protect4.wav", "items/s_health.wav",
};

/* Player sexed sounds preloaded for the active model only. bump1 is used
 * by g_land_sound, drown1 by the drowning death path. */
static const char *const s_persistent_sexed[] = {
	"*death1.wav", "*death2.wav", "*death3.wav", "*death4.wav",
	"*fall1.wav", "*fall2.wav",
	"*gurp1.wav", "*gurp2.wav",
	"*jump1.wav",
	"*pain25_1.wav", "*pain25_2.wav",
	"*pain50_1.wav", "*pain50_2.wav",
	"*pain75_1.wav", "*pain75_2.wav",
	"*pain100_1.wav", "*pain100_2.wav",
	"*bump1.wav", "*drown1.wav",
};
static qboolean s_persistent_player_registered;
static char s_persistent_player_model[MAX_QPATH];

qboolean snd_is_underwater;
/* ----------------------------------------------------------------- */

static qboolean
S_IsShortSilence(const wavinfo_t* info, const void* raw_data)
{
	/* Test only mono-audio data. */
	if (info->channels != 1)
	{
		return false;
	}

	if (info->rate <= 0)
	{
		return false;
	}

	if (info->samples <= 0)
	{
		return true;
	}

	/* Treat it as silence if sample count too small. */
	if (info->samples <= ((S_MIN_LEN_TO_TREAT_AS_SILENCE_MS * info->rate) / 1000))
	{
		return true;
	}

	/* Test only several second's of audio data. */
	if (info->samples > (info->rate * S_MAX_LEN_TO_TEST_FOR_SILENCE_S))
	{
		return false;
	}

	if (info->width == 1)
	{
		/* Unsigned 8-bit audio data. */

		const unsigned char* samples = (const unsigned char*)raw_data;
		const int sample_count = info->samples * info->width;

		int i;

		for (i = 0; i < sample_count; ++i)
		{
			const int sample = samples[i] - 0x80;

			if (abs(sample) > S_MIN_ABS_AMP_8_TO_TREAT_AS_SILENCE)
			{
				return false;
			}
		}
	}
	else if (info->width == 2)
	{
		/* Signed 16-bit audio data. */

		const short* samples = (const short*)raw_data;
		const int sample_count = info->samples * info->width;

		int i;

		for (i = 0; i < sample_count; ++i)
		{
			const int sample = LittleShort(samples[i]);

			if (abs(sample) > S_MIN_ABS_AMP_16_TO_TREAT_AS_SILENCE)
			{
				return false;
			}
		}
	}
	else
	{
		/* Unsupported bit depth. */
		return false;
	}

	return true;
}

static qboolean
S_IsSilencedMuzzleFlash(const wavinfo_t* info, const void* raw_data, const char* name)
{
	/* Skip the prefix. */
	static const size_t base_sound_string_length = 6; //strlen("sound/");
	const char* base_name = name + base_sound_string_length;

	/* Match to well-known muzzle flash sound names. */
	const qboolean is_name_matched =
		strcmp(base_name, "weapons/bfg__f1y.wav") == 0 ||
		strcmp(base_name, "weapons/blastf1a.wav") == 0 ||
		strcmp(base_name, "weapons/disint2.wav") == 0 ||
		strcmp(base_name, "weapons/grenlf1a.wav") == 0 ||
		strcmp(base_name, "weapons/grenlr1b.wav") == 0 ||
		strcmp(base_name, "weapons/hyprbf1a.wav") == 0 ||
		strcmp(base_name, "weapons/machgf1b.wav") == 0 ||
		strcmp(base_name, "weapons/machgf2b.wav") == 0 ||
		strcmp(base_name, "weapons/machgf3b.wav") == 0 ||
		strcmp(base_name, "weapons/machgf4b.wav") == 0 ||
		strcmp(base_name, "weapons/machgf5b.wav") == 0 ||
		strcmp(base_name, "weapons/nail1.wav") == 0 ||
		strcmp(base_name, "weapons/plasshot.wav") == 0 ||
		strcmp(base_name, "weapons/railgf1a.wav") == 0 ||
		strcmp(base_name, "weapons/rippfire.wav") == 0 ||
		strcmp(base_name, "weapons/rocklf1a.wav") == 0 ||
		strcmp(base_name, "weapons/rocklr1b.wav") == 0 ||
		strcmp(base_name, "weapons/shotg2.wav") == 0 ||
		strcmp(base_name, "weapons/shotgf1b.wav") == 0 ||
		strcmp(base_name, "weapons/shotgr1b.wav") == 0 ||
		strcmp(base_name, "weapons/sshotf1b.wav") == 0 ||
		false
	;

	if (!is_name_matched)
	{
		return false;
	}

	/* Now check for silence. */
	if (!S_IsShortSilence(info, raw_data))
	{
		return false;
	}

	return true;
}

/* Float-only: shz_sqrtf() executes inline SH-4 FPI asm and asserts FPSCR.PR=0.
 * A double here makes the compiler leave PR=1 around the inlined call, which
 * trips the assertion (and would use the wrong precision mode on SH-4). */
static void
S_GetVolume(const byte *data, int sound_length, int width, float *sound_volume)
{
	/* update sound volume */
	*sound_volume = 0;
	if (width == 2)
	{
		short *sound_data = (short *)data;
		short *sound_end = sound_data + sound_length;
		while (sound_data < sound_end)
		{
			short sound_sample = LittleShort(*sound_data);
			*sound_volume += (sound_sample * sound_sample);
			sound_data ++;
		}
	}
	else if (width == 1)
	{
		byte *sound_data = (byte *)data;
		byte *sound_end = sound_data + sound_length;
		while (sound_data < sound_end)
		{
			// normilize to 16bit sound;
			short sound_sample = *sound_data << 8;
			*sound_volume += (sound_sample * sound_sample);
			sound_data ++;
		}
	}
	if (sound_length != 0)
	{
		*sound_volume /= sound_length;
		*sound_volume = sqrtf(*sound_volume);
	}
}

static void
S_GetStatistics(const byte *data, int sound_length, int width, int channels,
	float sound_volume, int *begin_length, int *end_length,
	int *attack_length, int *fade_length)
{
	int sound_max = 0;
	int sound_threshold;
	int i;
	int sample;

	*begin_length = 0;
	*end_length = 0;
	*attack_length = 0;
	*fade_length = 0;

	if (!data || sound_length <= 0 || channels <= 0 ||
		(width != 1 && width != 2))
	{
		return;
	}

	/* calculate max value */
	if (width == 2)
	{
		const short *sound_data = (const short *)data;

		for (i = 0; i < sound_length; i++)
		{
			sample = LittleShort(sound_data[i]);
			if (sound_max < abs(sample))
			{
				sound_max = abs(sample);
			}
		}
	}
	else
	{
		const byte *sound_data = data;

		for (i = 0; i < sound_length; i++)
		{
			/* normalize to 16-bit sound, preserving the wrap */
			sample = (int)((short)(sound_data[i] << 8));
			if (sound_max < abs(sample))
			{
				sound_max = abs(sample);
			}
		}
	}

	/* use something in middle */
	sound_max = (sound_max + (int)sound_volume) / 2;
	sound_threshold = sound_max / 2;

	/* calculate attack/fade length */
	if (width == 2)
	{
		const short *sound_data = (const short *)data;
		const short *delay_data = sound_data;
		const short *fade_data;
		const short *sound_end = sound_data + sound_length;
		const short *scan;

		/* delay calculate */
		while (sound_data < sound_end)
		{
			sample = LittleShort(*sound_data++);
			if (abs(sample) >= sound_threshold)
			{
				break;
			}
		}
		*begin_length = (int)(sound_data - delay_data) / channels;
		delay_data = sound_data;

		/* attack calculate */
		while (sound_data < sound_end)
		{
			sample = LittleShort(*sound_data++);
			if (abs(sample) >= sound_max)
			{
				break;
			}
		}
		*attack_length = (int)(sound_data - delay_data) / channels;
		fade_data = sound_data;

		/* end calculate */
		scan = sound_end;
		while (scan > fade_data)
		{
			scan--;
			sample = LittleShort(*scan);
			if (abs(sample) >= sound_threshold)
			{
				break;
			}
		}
		*end_length = (int)(sound_end - scan) / channels;
		sound_end = scan;

		/* fade calculate */
		scan = sound_end;
		while (scan > fade_data)
		{
			scan--;
			sample = LittleShort(*scan);
			if (abs(sample) >= sound_max)
			{
				break;
			}
		}
		*fade_length = (int)(sound_end - scan) / channels;
	}
	else
	{
		const byte *sound_data = data;
		const byte *delay_data = sound_data;
		const byte *fade_data;
		const byte *sound_end = sound_data + sound_length;
		const byte *scan;

		/* delay calculate */
		while (sound_data < sound_end)
		{
			sample = (int)((short)((*sound_data++) << 8));
			if (abs(sample) >= sound_threshold)
			{
				break;
			}
		}
		*begin_length = (int)(sound_data - delay_data) / channels;
		delay_data = sound_data;

		/* attack calculate */
		while (sound_data < sound_end)
		{
			sample = (int)((short)((*sound_data++) << 8));
			if (abs(sample) >= sound_max)
			{
				break;
			}
		}
		*attack_length = (int)(sound_data - delay_data) / channels;
		fade_data = sound_data;

		/* end calculate */
		scan = sound_end;
		while (scan > fade_data)
		{
			scan--;
			sample = (int)((short)((*scan) << 8));
			if (abs(sample) >= sound_threshold)
			{
				break;
			}
		}
		*end_length = (int)(sound_end - scan) / channels;
		sound_end = scan;

		/* fade calculate */
		scan = sound_end;
		while (scan > fade_data)
		{
			scan--;
			sample = (int)((short)((*scan) << 8));
			if (abs(sample) >= sound_max)
			{
				break;
			}
		}
		*fade_length = (int)(sound_end - scan) / channels;
	}
}

/*
 * Loads one sample into memory
 */
sfxcache_t *
S_LoadSound(sfx_t *s)
{
	char namebuffer[MAX_QPATH];
	char adpcm_name[MAX_QPATH];
	byte *data = NULL;
	wavinfo_t info;
	sfxcache_t *sc;
	float sound_volume = 0.0f;
	int begin_length = 0;
	int attack_length = 0;
	int fade_length = 0;
	int end_length = 0;
	int data_size = 0;
	char *name;
#if ENABLE_METRICS
	int mload_t0;
#endif
#ifdef USE_AICA
	/* Re-promotion throttle ring (see cache-hit branch below). */
	static struct { sfx_t *sfx; int last; } repromote_log[32];
	static int repromote_next;
	int ri;
	qboolean repromote_tried;
#endif

	if (s->name[0] == '*')
	{
		return NULL;
	}

	/* see if still in memory */
	sc = s->cache;

#ifdef USE_AICA
	/* Stream-diverted caches are a last resort (3 stream voices,
	 * loops steal them from each other audibly). Periodically try
	 * to promote back to a static buffer: SRAM room changes as
	 * sounds come and go, and the upload path evicts cold buffers
	 * when full. Throttled globally; on failure the reload below
	 * re-diverts to stream, so worst case is one file read per
	 * interval per diverted sound. */
	/* Only short diverted sounds can ever promote: genuine longs
	 * (>65534 samples = >32767 ADPCM bytes) can never fit a static
	 * voice, and re-reading their files here would be pure seek
	 * waste on every playsound. */
	if (sc && sc->is_stream && sc->size <= 32767)
	{
		/* Per-sfx throttle (ring of recent attempts): a global
		 * throttle let one frequently-played sound (spark2) win
		 * every attempt slot and starve the actual loops. */
		repromote_tried = false;

		for (ri = 0; ri < 32; ri++)
		{
			if (repromote_log[ri].sfx == s)
			{
				repromote_tried = (paintedtime - repromote_log[ri].last <= 3000);
				break;
			}
		}

		if (!repromote_tried &&
		    AL_GetTotalBytes() < (size_t)(1536 * 1024))
		{
			repromote_log[repromote_next].sfx = s;
			repromote_log[repromote_next].last = paintedtime;
			repromote_next = (repromote_next + 1) & 31;
			AL_DeleteSfx(s);
			Z_Free(sc);
			s->cache = NULL;
			sc = NULL;
		}
	}
#endif

	if (sc)
	{
		return sc;
	}

	/* fail-fast: a previous upload failed for this map, don't re-read
	 * the disk and re-issue the same error every trigger. */
	if (s->load_failed)
	{
		return NULL;
	}

#if ENABLE_METRICS
	mload_t0 = Sys_Milliseconds();
#endif

	/* load it */
	if (s->truename)
	{
		name = s->truename;
	}

	else
	{
		name = s->name;
	}

	if (name[0] == '#')
	{
		Q_strlcpy(namebuffer, &name[1], sizeof(namebuffer));
	}
	else
	{
		Com_sprintf(namebuffer, sizeof(namebuffer), "sound/%s", name);
	}

	/* Native .adpcm load for pre-compressed AICA format. On DC the
	 * cooked assets are ADPCM-only, so honor it regardless of a stale
	 * s_adpcm=0 saved in config.cfg (otherwise every SFX fails). */
	if (!data
#ifdef PLATFORM_PC
		&& s_adpcm->value
#endif
		)
	{
		COM_StripExtension(namebuffer, adpcm_name);
		Q_strlcat(adpcm_name, ".adpcm", sizeof(adpcm_name));
		data_size = S_LoadADPCM(adpcm_name, &info, (void **)&data);
	}
	
	// can't load ogg or adpcm file
	if (!data)
	{
		int size = FS_LoadFile(namebuffer, (void **)&data);

		if (data)
		{
			data_size = size;
			info = GetWavinfo(s->name, data, size);
		}
	}

#ifdef PLATFORM_PC
	/* Fallback to the cooked .adpcm twin when the raw .wav is absent
	 * (mirrors ship only .adpcm and s_adpcm=0 may be saved). */
	if (!data && !s_adpcm->value)
	{
		COM_StripExtension(namebuffer, adpcm_name);
		Q_strlcat(adpcm_name, ".adpcm", sizeof(adpcm_name));
		data_size = S_LoadADPCM(adpcm_name, &info, (void **)&data);
	}
#endif

	if (!data)
	{
		s->cache = NULL;
		/* latch like upload failures: a missing file stays missing this
		   session, and loop sounds retry S_LoadSound every frame while
		   audible (measured ~70 ms/frame of disc probes in base3). */
		s->load_failed = true;
		Com_Printf("Couldn't load %s\n", namebuffer);
		return NULL;
	}

	/*
	Com_Printf("%s: rate:%d\n\twidth:%d\n\tchannels:%d\n\tloopstart:%d\n\tsamples:%d\n\tdataofs:%d\n",
		s->name, info.rate, info.width, info.channels, info.loopstart, info.samples, info.dataofs);
	*/

	if (info.channels < 1 || info.channels > 2 ||
		info.rate <= 0 || info.width <= 0 || info.dataofs < 0 ||
		info.dataofs > data_size || info.samples < 0 ||
		info.loopstart < -1 ||
		(info.loopstart >= 0 && info.loopstart > info.samples) ||
		((info.format == ADPCM_FORMAT) ?
			(info.samples > data_size * 2) :
			(info.width > 2 ||
			 info.samples > (data_size - info.dataofs) / info.width)))
	{
		Com_Printf("%s has invalid sound metadata\n", s->name);
		s->load_failed = true;
		FS_FreeFile(data);
		return NULL;
	}

	/* The PCM helpers interpret data as 8/16-bit samples. ADPCM stores
	 * two 4-bit samples per byte and sets info.samples = size*2, so
	 * calling them here would read past the buffer and compute garbage
	 * attack/fade values. ADPCM playback only needs the metadata above.
	 *
	 * Accepted tradeoff: ADPCM deliberately does not participate in the
	 * PCM-derived metadata (volume/RMS, begin/end/attack/fade, silenced
	 * muzzle-flash detection). sound_volume stays 0, so sc->volume is 0:
	 * Controller_Rumble() ignores volume 0 (no Puru-Puru/rumble from ADPCM)
	 * and the soundinfo dB column is not meaningful for ADPCM entries.
	 * Revisit in the future by precomputing these fields in cook --adpcm
	 * or with a cheap safe ADPCM analysis pass; never feed compressed data
	 * to the PCM helpers again. */
	if (info.format != ADPCM_FORMAT)
	{
		if (S_IsSilencedMuzzleFlash(&info, data, namebuffer))
		{
			s->is_silenced_muzzle_flash = true;
		}

		S_GetVolume(data + info.dataofs, info.samples,
			info.width, &sound_volume);

		S_GetStatistics(data + info.dataofs, info.samples,
			info.width, info.channels, sound_volume, &begin_length,
			&end_length, &attack_length, &fade_length);
	}

#if USE_OPENAL
	if (sound.hardware_managed)
	{
#ifdef PLATFORM_DC
		/* Long ADPCM (>65534 samples) cannot be a static AICA buffer:
		 * divert to the KOS stream pool instead of failing the upload. */
		if (info.format == ADPCM_FORMAT && info.samples > 65534)
		{
			sc = SFXStream_Load(s, &info, data + info.dataofs, sound_volume);

			if (!sc)
			{
				s->load_failed = true;
				Com_Printf("S_LoadSound: SFXStream upload failed for %s\n",
					namebuffer);
				FS_FreeFile(data);
				return NULL;
			}

			FS_FreeFile(data);
#if ENABLE_METRICS
			if (!s_registering && !s_preloading_persistent && sc)
			{
				unsigned mload_bytes = 0;
#if USE_OPENAL
				mload_bytes = (unsigned)sc->size;
#endif
				MLOAD_Record(MLOAD_SND_LAZY,
					s->truename ? s->truename : s->name,
					mload_bytes,
					(unsigned)(Sys_Milliseconds() - mload_t0));
			}
#endif
			return sc;
		}

#endif
		sc = AL_UploadSfx(s, &info, data + info.dataofs, sound_volume,
						  begin_length, end_length,
						  attack_length, fade_length);

		if (!sc)
		{
			s->load_failed = true;
			Com_Printf("S_LoadSound: upload failed for %s\n",
				namebuffer);
			FS_FreeFile(data);
			return NULL;
		}
	}
	else
#endif
	{
		if (!sound.hardware_managed)
		{
			if (!SDL_Cache(s, &info, data + info.dataofs, sound_volume,
						  begin_length, end_length,
						  attack_length, fade_length))
			{
				Com_Printf("Pansen!\n");
				FS_FreeFile(data);
				return NULL;
			}
		}
	}

	FS_FreeFile(data);
#if ENABLE_METRICS
	if (!s_registering && !s_preloading_persistent && sc)
	{
		unsigned mload_bytes = 0;
#if USE_OPENAL
		mload_bytes = (unsigned)sc->size;
#endif
		MLOAD_Record(MLOAD_SND_LAZY, s->truename ? s->truename : s->name,
			mload_bytes,
			(unsigned)(Sys_Milliseconds() - mload_t0));
	}
#endif
	return sc;
}

/*
 * Returns the sfx with the specified name, NULL if none exists
 */
static sfx_t *
S_GetSfxByName(const char *name)
{
	int i;

	for (i = 0; i < num_sfx; i++)
	{
		if (!strcmp(known_sfx[i].name, name))
		{
			return &known_sfx[i];
		}
	}

	return NULL;
}

static sfx_t *
S_NextFreeSfx(void)
{
	int i;

	for (i = 0; i < num_sfx; i++)
	{
		if (!known_sfx[i].name[0])
		{
			return &known_sfx[i];
		}
	}

	if (num_sfx >= MAX_SFX)
	{
		return NULL;
	}

	return &known_sfx[num_sfx++];
}

static sfx_t *
S_FindOrCreateSfx(const char *name)
{
	sfx_t *sfx;

	if (!name || !name[0])
	{
		Com_Printf("%s: blank name\n", __func__);
		return NULL;
	}

	/* see if already loaded */
	sfx = S_GetSfxByName(name);

	if (sfx)
	{
		return sfx;
	}

	if (strlen(name) >= MAX_QPATH)
	{
		Com_Printf("%s: name is too long: %s\n", __func__, name);
		return NULL;
	}

	sfx = S_NextFreeSfx();

	if (!sfx)
	{
		Com_Printf("%s: out of sfx for: %s\n", __func__, name);
		return NULL;
	}

	sfx->truename = NULL;
	Q_strlcpy(sfx->name, name, sizeof(sfx->name));
	sfx->registration_sequence = s_registration_sequence;
	sfx->persistent = false;
	sfx->is_silenced_muzzle_flash = false;
	sfx->load_failed = false;

	return sfx;
}

/*
 * Registers an alias name
 * for a sound
 */
static sfx_t *
S_AliasName(const char *aliasname, const char *truename)
{
	sfx_t *sfx;

	if (strlen(aliasname) >= MAX_QPATH)
	{
		Com_Printf("%s: name is too long: %s\n", __func__, aliasname);
		return NULL;
	}

	sfx = S_NextFreeSfx();

	if (!sfx)
	{
		Com_Printf("%s: out of sfx for: %s\n", __func__, aliasname);
		return NULL;
	}

	sfx->cache = NULL;
	sfx->persistent = false;
	sfx->load_failed = false;
	Q_strlcpy(sfx->name, aliasname, sizeof(sfx->name));
	sfx->registration_sequence = s_registration_sequence;
	sfx->truename = Z_Malloc(strlen(truename) + 1);
	if (sfx->truename)
		strcpy(sfx->truename, truename);

	return sfx;
}

/*
 * Called before registering
 * of sound starts
 */
void
S_BeginRegistration(void)
{
	sfx_t *sfx;
	int i;

	s_registration_sequence++;
	for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++)
	{
		if (sfx->name[0] && sfx->persistent)
		{
			sfx->registration_sequence = s_registration_sequence;
		}
	}
	s_registering = true;
}

/*
 * Registers a sound
 */
struct sfx_s *
S_RegisterSound(const char *name)
{
	sfx_t *sfx;

	if (sound_started == SS_NOT)
	{
		return NULL;
	}

	sfx = S_FindOrCreateSfx(name);

	if (!sfx)
	{
		return NULL;
	}

	sfx->registration_sequence = s_registration_sequence;
	sfx->load_failed = false; /* fresh map: retry uploads that failed before */

	if (!s_registering)
	{
		S_LoadSound(sfx);
	}

	return sfx;
}

static void
GetModelName(const char *cs, char *model, size_t n)
{
	const char *p;
	char *end;

	*model = '\0';

	if (!cs)
	{
		return;
	}

	p = strchr(cs, '\\');

	if (!p)
	{
		return;
	}

	p++;

	if (strlen(p) >= n)
	{
		return;
	}

	Q_strlcpy(model, p, n);

	end = strchr(model, '/');

	if (end)
	{
		*end = '\0';
	}
}

static sfx_t *
S_RegisterSexedSound(int entnum, const char *base)
{
	sfx_t *sfx;
	char model[MAX_QPATH];
	char sexedFilename[MAX_QPATH];
	char maleSexedFilename[MAX_QPATH];
	char legacyFilename[MAX_QPATH];
	char genericFilename[MAX_QPATH];
	char checkPath[MAX_QPATH];
	char *cs;

	/* determine what model the client is using */
	if (entnum > 0 && entnum <= CL_MaxClients())
	{
		cs = cl.configstrings[CS_PLAYERSKINS + entnum - 1];
	}
	else
	{
		cs = NULL;
	}

	GetModelName(cs, model, sizeof(model));

	/* if we can't figure it out, they're male */
	if (!model[0])
	{
		strcpy(model, "male");
	}

	/* see if we already know of the model specific sound */
	Com_sprintf(sexedFilename, sizeof(sexedFilename),
			"#players/%s/%s", model, base + 1);

	sfx = S_GetSfxByName(sexedFilename);

	if (sfx)
	{
		return sfx;
	}

	/* see if it exists */
	if (FS_FileExists(&sexedFilename[1]))
	{
		/* yes, register it */
		return S_RegisterSound(sexedFilename);
	}

	/* Per-sound male fallback: prefer the full male model set over the
	 * legacy player/male subset (which lacks jump/fall/drown/bump). */
	if (strcmp(model, "male") != 0)
	{
		Com_sprintf(maleSexedFilename, sizeof(maleSexedFilename),
				"#players/male/%s", base + 1);

		if (FS_FileExists(&maleSexedFilename[1]))
		{
			sfx = S_GetSfxByName(maleSexedFilename);
			if (!sfx)
			{
				sfx = S_RegisterSound(maleSexedFilename);
			}
			if (sfx)
			{
				return sfx;
			}
		}
	}

	/* Legacy sound/player/male copies (same audio as the male model). */
	Com_sprintf(legacyFilename, sizeof(legacyFilename),
			"player/male/%s", base + 1);
	Com_sprintf(checkPath, sizeof(checkPath), "sound/%s", legacyFilename);
	if (FS_FileExists(checkPath))
	{
		return S_AliasName(sexedFilename, legacyFilename);
	}

	/* Generic sound/player fallback for models with no sexed variant. */
	Com_sprintf(genericFilename, sizeof(genericFilename),
			"player/%s", base + 1);
	Com_sprintf(checkPath, sizeof(checkPath), "sound/%s", genericFilename);
	if (FS_FileExists(checkPath))
	{
		return S_AliasName(sexedFilename, genericFilename);
	}

	/* Preserve old fallback behavior for missing assets. */
	return S_AliasName(sexedFilename, legacyFilename);
}

static void
S_LoadPersistentFixedSounds(void)
{
	sfx_t *sfx;
	int i;
	int loaded = 0;

	s_preloading_persistent = true;
	for (i = 0; i < (int)(sizeof(s_persistent_fixed) /
			sizeof(s_persistent_fixed[0])); i++)
	{
		sfx = S_RegisterSound(s_persistent_fixed[i]);

		if (!sfx)
		{
			continue;
		}
		sfx->persistent = true;
		if (!sfx->cache)
		{
			S_LoadSound(sfx);
		}
		loaded++;
	}
	s_preloading_persistent = false;

	Com_DPrintf("Sound pool: %d fixed persistent sounds loaded\n", loaded);
}

void
S_PreloadPersistentPlayerSounds(int entnum)
{
	sfx_t *sfx;
	char model[MAX_QPATH];
	char *cs = NULL;
	int i;
	int loaded = 0;

	if (sound_started == SS_NOT)
	{
		return;
	}

	if (entnum > 0 && entnum <= CL_MaxClients())
	{
		cs = cl.configstrings[CS_PLAYERSKINS + entnum - 1];
	}

	GetModelName(cs, model, sizeof(model));
	if (!model[0])
	{
		strcpy(model, "male");
	}

	if (s_persistent_player_registered &&
		!strcmp(model, s_persistent_player_model))
	{
		return;
	}

	s_preloading_persistent = true;
	for (i = 0; i < (int)(sizeof(s_persistent_sexed) /
			sizeof(s_persistent_sexed[0])); i++)
	{
		sfx = S_RegisterSexedSound(entnum, s_persistent_sexed[i]);

		if (!sfx)
		{
			continue;
		}
		sfx->persistent = true;
		if (!sfx->cache)
		{
			S_LoadSound(sfx);
		}
		loaded++;
	}
	s_preloading_persistent = false;

	s_persistent_player_registered = true;
	Q_strlcpy(s_persistent_player_model, model,
		sizeof(s_persistent_player_model));
	Com_DPrintf("Sound pool: %d persistent player sounds for model '%s'\n",
		loaded, model);
}

static qboolean
S_HasFreeSpace(void)
{
	sfx_t *sfx;
	int i, used;

	used = 0;

	/* check used slots */
	for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++)
	{
		if (!sfx->name[0])
		{
			continue;
		}

		if (sfx->registration_sequence == s_registration_sequence)
		{
			used ++;
		}
	}

	if (sound_max < used)
	{
		sound_max = used;
	}

	// should same size of free slots as currently used
	return (num_sfx + used) < MAX_SFX;
}

/*
 * Called after registering of
 * sound has ended
 */
void
S_EndRegistration(void)
{
	int i;
	sfx_t *sfx;
#ifdef USE_AICA
	int resident;
#endif
#if ENABLE_METRICS
	int mload_t0;
	sfxcache_t *mload_sc;
	qboolean mload_fresh;
	unsigned mload_bytes;
#endif

	/* free any sounds not from this registration sequence */
	for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++)
	{
		if (!sfx->name[0] || sfx->persistent)
			continue;

		if (sfx->registration_sequence != s_registration_sequence)
		{
		#if USE_OPENAL
			if (sound.hardware_managed)
				AL_DeleteSfx(sfx);
		#endif
			if (sfx->cache)
				Z_Free(sfx->cache);
			if (sfx->truename)
				Z_Free(sfx->truename);
			sfx->cache = NULL;
			sfx->name[0] = 0;
		}
	}

	/* Load everything in. On native AICA the uploads now go direct
	 * (no RAM staging tmp) with SRAM eviction as backstop, so the
	 * full set fits or degrades by eviction instead of failing --
	 * measured at the end of this function. (The interim lazy-load
	 * experiment is reverted pending that measurement.) */
	for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++)
	{
		if (!sfx->name[0])
		{
			continue;
		}

#if ENABLE_METRICS
		/* Fresh loads only: already-cached (snd_restart, same-session
		 * re-prep) and failed loads would only add noise rows. */
		mload_fresh = (sfx->cache == NULL);
		mload_t0 = Sys_Milliseconds();
#endif
#if ENABLE_METRICS
		mload_sc = S_LoadSound(sfx);
#else
		S_LoadSound(sfx);
#endif
#if ENABLE_METRICS
		if (mload_fresh && mload_sc)
		{
			mload_bytes = 0;
#if USE_OPENAL
			mload_bytes = (unsigned)mload_sc->size;
#endif
			MLOAD_Record(MLOAD_SND_LOAD, sfx->name, mload_bytes,
				(unsigned)(Sys_Milliseconds() - mload_t0));
		}
#endif
	}

#ifdef USE_AICA
	resident = 0;
	for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++)
	{
		if (sfx->cache && !sfx->cache->is_stream)
			resident++;
	}
	Com_DPrintf("S_EndRegistration: %i/%i sfx static resident, %u KB tracked in SRAM\n",
		resident, num_sfx, (unsigned)(AL_GetTotalBytes() / 1024));
#endif

	s_registering = false;
}

/* ----------------------------------------------------------------- */

/*
 * Picks a free channel
 */
channel_t *
S_PickChannel(int entnum, int entchannel)
{
	int ch_idx;
	int first_to_die;
	int life_left;
	channel_t *ch;
	const int plnum = cl.playernum + 1;
#ifdef PLATFORM_DC
	int override_candidate = -1;
#endif

	if (entchannel < 0)
	{
		Com_Error(ERR_DROP, "%s: entchannel<0", __func__);
	}

	// 1. Check if the same entity/channel is already playing, if so, override it
	if (entchannel != 0) {
		for (ch_idx = 0; ch_idx < s_numchannels; ch_idx++) {
			if (channels[ch_idx].entnum == entnum && channels[ch_idx].entchannel == entchannel) {
#ifdef PLATFORM_DC
				/* AICA voices glitch when the same source is
				   stop/rebind/play-cycled faster than the hardware
				   settles: every rapid-fire shot after the first cuts
				   the previous one on the same voice (audible desync
				   from the 2nd shot on). If the occupant is a one-shot
				   still playing and a free voice exists, overlap on
				   the free voice instead; fall back to the override
				   when nothing is free. Unbounded overlap turns into
				   mush on long sounds (e.g. 474 ms blaster shots at
				   10/s), so cap same-channel polyphony and cut the
				   oldest (settled) voice beyond the cap. Loops keep
				   the stock cut. */
				if (entchannel != CHAN_EARTHQUAKE &&
				    !channels[ch_idx].autosound &&
				    channels[ch_idx].end > paintedtime)
				{
					int same = 0;
					int oldest = ch_idx;
					int c;

					for (c = 0; c < s_numchannels; c++) {
						if (channels[c].sfx &&
						    channels[c].entnum == entnum &&
						    channels[c].entchannel == entchannel &&
						    !channels[c].autosound &&
						    channels[c].end > paintedtime)
						{
							same++;

							if (channels[c].start_time <
							    channels[oldest].start_time)
							{
								oldest = c;
							}
						}
					}

					/* Overlap while under the cap, or while even
					   the oldest instance is younger than the cut
					   floor (cutting it would re-enter the rapid
					   stop/play cycle). At/over cap with a settled
					   oldest, cut it like stock. */
					if (same < DC_MAX_SAMECHAN ||
					    paintedtime - channels[oldest].start_time <=
					    DC_CUT_FLOOR_MS)
					{
						override_candidate = oldest;
						break;
					}

					first_to_die = oldest;
					goto got_channel;
				}
#endif
				first_to_die = ch_idx;
				goto got_channel;
			}
		}
	}

	// 2. Find a free channel (one that has finished playing)
	for (ch_idx = 0; ch_idx < s_numchannels; ch_idx++) {
		if (channels[ch_idx].end <= paintedtime) {
			first_to_die = ch_idx;
			goto got_channel;
		}
	}

#ifdef PLATFORM_DC
	/* No free voice: fall back to cutting our own previous sound. */
	if (override_candidate != -1)
	{
		first_to_die = override_candidate;
		goto got_channel;
	}
#endif

	// 3. No free channels, kick based on priority
	// Tiers: 
	// 0: CHAN_WEAPON(1), CHAN_VOICE(3) (Highest)
	// 1: CHAN_ITEM(2), CHAN_BODY(4)
	// 2: CHAN_AUTO(0), CHAN_STATIC(5) (Lowest)
	
	int best_tier = -1;
	first_to_die = -1;
	life_left = 0x7fffffff;

	for (ch_idx = 0; ch_idx < s_numchannels; ch_idx++) {
		int tier;
		
		/* Determine tier of currently playing sound */
		if (channels[ch_idx].entchannel == 1 || channels[ch_idx].entchannel == 3 ||
		    channels[ch_idx].entchannel == CHAN_EARTHQUAKE) tier = 0; // Weapon/Voice/Earthquake
		else if (channels[ch_idx].entchannel == 2 || channels[ch_idx].entchannel == 4) tier = 1; // Item/Body
		else tier = 2; // Auto/Static

		/* Logic: 
		   - Only steal from equal or lower tiers.
		   - Never steal from local player (unless it's the same channel).
		   - Respect start_time (anti-stealing grace period).
		*/
		if (channels[ch_idx].entnum == plnum && entnum != plnum) continue;
		
		if (paintedtime - channels[ch_idx].start_time < 200) continue; // 200ms grace period

		if (tier > best_tier) {
			best_tier = tier;
			life_left = channels[ch_idx].end - paintedtime;
			first_to_die = ch_idx;
		} else if (tier == best_tier) {
			if (channels[ch_idx].end - paintedtime < life_left) {
				life_left = channels[ch_idx].end - paintedtime;
				first_to_die = ch_idx;
			}
		}
	}

	if (first_to_die == -1)
	{
		return NULL;
	}

got_channel:
	ch = &channels[first_to_die];

#if USE_OPENAL
	if (sound.hardware_managed && ch->sfx)
	{
		/* Make sure the channel is dead */
		AL_StopChannel(ch);
	}
#endif

	Mem_Zero(ch, sizeof(*ch));
	return ch;
}

/*
 * Picks a free playsound
 */
static playsound_t *
S_AllocPlaysound(void)
{
	playsound_t *ps;

	ps = s_freeplays.next;

	if (ps == &s_freeplays)
	{
		/* no free playsounds, this results
		   in stuttering an cracking */
		return NULL;
	}

	/* unlink from freelist */
	ps->prev->next = ps->next;
	ps->next->prev = ps->prev;

	return ps;
}

/*
 * Frees a playsound
 */
static void
S_FreePlaysound(playsound_t *ps)
{
	/* unlink from channel */
	ps->prev->next = ps->next;
	ps->next->prev = ps->prev;

	/* add to free list */
	ps->next = s_freeplays.next;
	s_freeplays.next->prev = ps;
	ps->prev = &s_freeplays;
	s_freeplays.next = ps;
}

/*
 * Take the next playsound and begin it on the channel
 * This is never called directly by S_Play*, but only
 * by the update loop.
 */
void
S_IssuePlaysound(playsound_t *ps)
{
	channel_t *ch;
	sfxcache_t *sc;

	if (!ps)
	{
		return;
	}

	if (s_show->value)
	{
		Com_Printf("Issue %i\n", ps->begin);
	}

	if (s_ps_sorting->value == 3 && ps->sfx->is_silenced_muzzle_flash)
	{
		S_FreePlaysound(ps);
		return;
	}

	/* pick a channel to play on */
	ch = S_PickChannel(ps->entnum, ps->entchannel);

	if (!ch)
	{
		S_FreePlaysound(ps);
		return;
	}

	sc = S_LoadSound(ps->sfx);

	if (!sc)
	{
		Com_Printf("S_IssuePlaysound: couldn't load %s\n", ps->sfx->name);
		S_FreePlaysound(ps);
		return;
	}

	/* spatialize */
	if (ps->attenuation == ATTN_STATIC)
	{
		ch->dist_mult = ps->attenuation * 0.001f;
	}

	else
	{
		ch->dist_mult = ps->attenuation * 0.0005f;
	}

	ch->entnum = ps->entnum;
	ch->entchannel = ps->entchannel;
	ch->sfx = ps->sfx;
	VectorCopy(ps->origin, ch->origin);
	ch->fixed_origin = ps->fixed_origin;
	ch->start_time = paintedtime;

#if USE_OPENAL
	if (sound.hardware_managed)
	{
		/* This is clamped to 1.0 in AL_PlayChannel() */
		ch->oal_vol = ps->volume * (s_volume->value);
		AL_PlayChannel(ch);
	}
	else
#endif
	{
		if (!sound.hardware_managed)
		{
			ch->master_vol = (int)ps->volume;
			SDL_Spatialize(ch);
		}
	}

	ch->pos = 0;
	ch->end = paintedtime + sc->length;

	/* free the playsound */
	S_FreePlaysound(ps);
}

/*
 * Validates the parms and queues the sound up.
 * If pos is NULL, the sound will be dynamically
 * sourced from the entity. Entchannel 0 will never
 * override a playing sound.
 */
void
S_StartSound(vec3_t origin, int entnum, int entchannel, sfx_t *sfx,
		float fvol, float attenuation, float timeofs)
{
	sfxcache_t *sc;
	playsound_t *ps, *sort;

	if (sound_started == SS_NOT)
	{
		return;
	}

	/* A hack to prevent temporary entities generating sounds when the sound
	   backend is not active and the game is not paused */
	if (s_active == false)
	{
		return;
	}

	if (!sfx)
	{
		return;
	}

	/* -1 means localized (menu sounds, etc.) */
	if ((entnum < -1) || (entnum >= cl_numentities))
	{
		return;
	}

	if (sfx->name[0] == '*')
	{
		sfx = S_RegisterSexedSound(entnum, sfx->name);

		if (!sfx)
		{
			return;
		}
	}

	/* make sure the sound is loaded */
	sc = S_LoadSound(sfx);

	if (!sc)
	{
		/* couldn't load the sound's data */
		return;
	}

	/* make the playsound_t */
	ps = S_AllocPlaysound();

	if (!ps)
	{
		return;
	}

	if (origin)
	{
		if (!GetBSPEntitySoundOrigin(entnum, listener_origin, ps->origin))
		{
			VectorCopy(origin, ps->origin);
		}

		ps->fixed_origin = true;
	}
	else
	{
		ps->fixed_origin = false;
	}

	if (sfx->name[0] && s_feedback_kind->value == 1)
	{
		vec3_t orientation, direction;
		vec_t distance_direction;
		int dir_x, dir_y, dir_z;
		int effect_volume = -1;

		VectorSubtract(listener_forward, listener_up, orientation);

		// with !fixed we have all sounds related directly to player,
		// e.g. players fire, pain, menu
		if (!ps->fixed_origin)
		{
			VectorCopy(orientation, direction);
			distance_direction = 0;
		}
		else
		{
			VectorSubtract(listener_origin, ps->origin, direction);
			distance_direction = VectorLength(direction);
		}

		VectorNormalize(direction);
		VectorNormalize(orientation);

		dir_x = 16 * orientation[0] * direction[0];
		dir_y = 16 * orientation[1] * direction[1];
		dir_z = 16 * orientation[2] * direction[2];

		if (sfx->cache)
		{
			int effect_duration;

			effect_duration = sfx->cache->length;

			if (sfx->cache->stereo)
			{
				effect_duration /= 2;
			}

			/* sound near player has 16 points */
			effect_volume = sfx->cache->volume;

			/* remove silence duration in the end of sound effect */
			effect_duration -= sfx->cache->end;

			Haptic_Feedback(
				sfx->name, effect_volume,
				effect_duration,
				sfx->cache->begin, sfx->cache->attack, sfx->cache->fade,
				dir_x, dir_y, dir_z, distance_direction);
		}
	}
	else if (sfx->name[0] && s_feedback_kind->value == 0)
	{
		vec3_t direction = {0};
		unsigned int effect_duration = 0;
		unsigned short int effect_volume = 0;

		// with !ps->fixed we have all sounds related directly to player,
		// e.g. players fire, pain, menu
		// else, they come from the environment
		if (ps->fixed_origin)
		{
			VectorSubtract(listener_origin, ps->origin, direction);
		}

		if (sfx->cache)
		{
			effect_duration = sfx->cache->length;

			if (sfx->cache->stereo)
			{
				effect_duration /= 2;
			}

			// The following may be ugly: cache length in SDL is much, much bigger
			// than the one in OpenAL, so much that it's definitely not in ms.
			// If that changes in the future, this must be removed.
			if (!sound.hardware_managed)
			{
				effect_duration /= 45;
			}

			effect_volume = sfx->cache->volume;
		}

		Controller_Rumble(sfx->name, direction, !ps->fixed_origin,
			effect_duration, effect_volume);
	}

	ps->entnum = entnum;
	ps->entchannel = entchannel;
	ps->attenuation = attenuation;
	ps->sfx = sfx;

#if USE_OPENAL
	if (sound.hardware_managed)
	{
		ps->begin = paintedtime + timeofs * 1000;
		ps->volume = fvol;
	}
	else
#endif
	{
		if (!sound.hardware_managed)
		{
			ps->begin = SDL_DriftBeginofs(timeofs);
			ps->volume = fvol * 255;
		}
	}

	static const cvar_t *game = NULL;

	if (game == NULL)
	{
		game = Cvar_Get("game",  "", CVAR_LATCH | CVAR_SERVERINFO);
	}

	const qboolean is_mission_pack =
		(strcmp(game->string, "") == 0) ||
		(strcmp(game->string, "rogue") == 0) ||
		(strcmp(game->string, "xatrix") == 0);

	if ((s_ps_sorting->value == 1 && is_mission_pack) ||
			s_ps_sorting->value == 2 ||
			s_ps_sorting->value == 3)
	{
		for (sort = s_pendingplays.next;
				sort != &s_pendingplays && sort->begin <= ps->begin;
				sort = sort->next)
		{
		}
	}
	else if (!is_mission_pack && s_ps_sorting->value == 1)
	{
		for (sort = s_pendingplays.next;
				sort != &s_pendingplays && sort->begin < ps->begin;
				sort = sort->next)
		{
		}
	}
	else
	{
		/* No sorting. Just append at the end. */
		sort = s_pendingplays.prev;
	}

	ps->next = sort;
	ps->prev = sort->prev;

	ps->next->prev = ps;
	ps->prev->next = ps;
}

/*
 * Plays a sound when we're not
 * in a level. Used by the menu
 * system.
 */
void
S_StartLocalSound(const char *sound)
{
	sfx_t *sfx;

	if (sound_started == SS_NOT)
	{
		return;
	}

	sfx = S_RegisterSound(sound);

	if (!sfx)
	{
		Com_Printf("%s: can't cache %s\n", __func__, sound);
		return;
	}

	S_StartSound(NULL, -1, 0, sfx, 1, 1, 0);
}

/*
 * Stops all sounds
 */
void
S_StopAllSounds(void)
{
	int i;

	if (sound_started == SS_NOT)
	{
		return;
	}

	/* clear all the playsounds */
	Mem_Zero(s_playsounds, sizeof(s_playsounds));
	s_freeplays.next = s_freeplays.prev = &s_freeplays;
	s_pendingplays.next = s_pendingplays.prev = &s_pendingplays;

	for (i = 0; i < MAX_PLAYSOUNDS; i++)
	{
		s_playsounds[i].prev = &s_freeplays;
		s_playsounds[i].next = s_freeplays.next;
		s_playsounds[i].prev->next = &s_playsounds[i];
		s_playsounds[i].next->prev = &s_playsounds[i];
	}

#if USE_OPENAL
	if (sound.hardware_managed)
	{
		AL_StopAllChannels();
	}
	else
#endif
	{
		if (!sound.hardware_managed)
		{
			SDL_ClearBuffer();
		}
	}

	/* clear all the channels */
	Mem_Zero(channels, sizeof(channels));
}

/*
 * Builds a list of all sounds
 */
void
S_BuildSoundList(int *sounds)
{
	int i;
	const float ambient = s_ambient->value;
	const int plnum = cl.playernum + 1;

	for (i = 0; i < cl.frame.num_entities && i <= MAX_CL_ENTNUM; i++)
	{
		int num;
		entity_state_t *ent;

		num = (cl.frame.parse_entities + i) & (MAX_PARSE_ENTITIES - 1);
		ent = &cl_parse_entities[num];

		if ((ambient == 2) && !ent->modelindex)
		{
			sounds[i] = 0;
		}
		else if ((ambient == 3) && (ent->number != plnum))
		{
			sounds[i] = 0;
		}
		else
		{
			sounds[i] = ent->sound;
		}
	}
}

/*
 * Cinematic streaming and voice over network.
 * This could be used for chat over network, but
 * that would be terrible slow.
 */
void
S_RawSamples(int samples, int rate, int width,
		int channels, const byte *data, float volume)
{
	if (sound_started == SS_NOT)
	{
		return;
	}

	if (s_rawend < paintedtime)
	{
		s_rawend = paintedtime;
	}

	Backend_Snd_RawSamples(samples, rate, width, channels, data, volume);
}

/*
 * Calls the update functions of the
 * backend. Those perform their
 * calculations and fill their buffers.
 */
void
S_Update(vec3_t origin, vec3_t forward, vec3_t right, vec3_t up)
{

	if (sound_started == SS_NOT)
	{
		return;
	}

	if (s_active == false)
	{
		return;
	}

	paintedtime = cls.realtime;

	VectorCopy(origin, listener_origin);
	VectorCopy(forward, listener_forward);
	VectorCopy(right, listener_right);
	VectorCopy(up, listener_up);

	Backend_Snd_Update();
}

/*
 * Plays one sample. Called
 * by the "play" cmd.
 */
static void
S_Play(void)
{
	int i;

	i = 1;

	while (i < Cmd_Argc())
	{
		char name[256];
		sfx_t *sfx;

		if (!strrchr(Cmd_Argv(i), '.'))
		{
			Q_strlcpy(name, Cmd_Argv(i), sizeof(name) - 4);
			Q_strlcat(name, ".wav", sizeof(name));
		}
		else
		{
			Q_strlcpy(name, Cmd_Argv(i), sizeof(name));
		}

		if (strstr(name, "..") || (name[0] == '/') || (name[0] == '\\'))
		{
			Com_Printf("Bad filename %s\n", name);
			return;
		}

		sfx = S_RegisterSound(name);
		S_StartSound(NULL, (cls.state == ca_active) ? cl.playernum + 1 : -1,
			0, sfx, 1.0, 1.0, 0);
		i++;
	}
}

/*
 * List all loaded sounds
 */
static void
S_SoundList(void)
{
	int i;
	sfx_t *sfx;
	sfxcache_t *sc;
	int size, total, used;
	int numsounds;
	int adpcm_total;
	qboolean freeup;

	total = 0;
	used = 0;
	numsounds = 0;
	adpcm_total = 0;

	for (sfx = known_sfx, i = 0; i < num_sfx; i++, sfx++)
	{
		if (!sfx->name[0])
		{
			continue;
		}

		if (sfx->registration_sequence == s_registration_sequence)
		{
			used++;
		}

		sc = sfx->cache;

		if (sc)
		{
			char stripname[MAX_QPATH];
			char codecbuf[16];
			const char *srcfmt;

			COM_StripExtension(sfx->name, stripname);
			size = sc->size;
			total += size;
			if (sc->format == ADPCM_FORMAT)
#ifdef PLATFORM_DC
				adpcm_total += size; /* native 4-bit upload: resident size */
#else
				adpcm_total += size / 4;
#endif

			if (sc->format == ADPCM_FORMAT)
			{
#ifdef PLATFORM_DC
				if (sc->is_stream)
					Q_strlcpy(codecbuf, "4b-stream", sizeof(codecbuf));
				else
					Q_strlcpy(codecbuf, "ADPCM (4b)", sizeof(codecbuf));
#else
				Q_strlcpy(codecbuf, "4b->16b", sizeof(codecbuf));
#endif
				srcfmt = "ADPCM";
			}
			else
			{
				Com_sprintf(codecbuf, sizeof(codecbuf), "PCM (%2db)", sc->width * 8);
				srcfmt = "WAV";
			}

			/* ADPCM sc->volume is intentionally 0 (see S_LoadSound): its
			 * dB column is not meaningful until cook precomputes metadata. */
			Com_Printf("%c %s %8i(%d ch) %-40s %-5s %2.1f dB %.1fs:%.1f..%.1f..%.1f..%.1f\n",
					sc->loopstart != -1 ? 'L' : ' ',
					codecbuf, size,
					(sc->stereo + 1), stripname, srcfmt,
					10 * log10((float)sc->volume / (2 << 15)),
					(float)sc->length / 1000 / (sc->stereo + 1),
					(float)sc->begin / 1000,
					(float)sc->attack / 1000,
					(float)sc->fade / 1000,
					(float)sc->end / 1000);
		}
		else
		{
			if (sfx->load_failed)
			{
				Com_Printf("  upload failed : %s\n", sfx->name);
			}
			else if (sfx->name[0] == '*')
			{
				Com_Printf("    placeholder : %s\n", sfx->name);
			}
			else
			{
				Com_Printf("    not loaded  : %s\n", sfx->name);
			}
		}

		numsounds++;
	}

	Com_Printf("  SFX resident:      %8i bytes (%.2f MB) in %d sounds\n", total,
			(float)total / 1024 / 1024, numsounds);
	if (adpcm_total > 0)
#ifdef PLATFORM_DC
		Com_Printf("  ADPCM native 4b:   %8i bytes (%.2f MB)  (subset of SFX)\n",
#else
		Com_Printf("  ADPCM compressed:  %8i bytes (%.2f MB)  (subset of SFX)\n",
#endif
			adpcm_total, (float)adpcm_total / 1024 / 1024);
	size_t music_size = Music_GetBufferSize();
	if (music_size > 0)
		Com_Printf("  Music stream:      %8zu bytes (%.2f MB)  (chunk buffer)\n",
			music_size, (float)music_size / 1024 / 1024);
	size_t al_total = AL_GetTotalBytes();
	if (al_total > 0)
		Com_Printf("  OpenAL tracked:    %8zu bytes (%.2f MB)  (same buffers)\n",
			al_total, (float)al_total / 1024 / 1024);
#ifdef PLATFORM_DC
	SFXStream_Info();
#endif
	Com_Printf("  ------------------------------\n");
	/* NOTE: SFX resident and OpenAL tracked describe the same buffers, and
	   ADPCM is a subset of SFX. Only music owns separate memory. */
	Com_Printf("  Total sound memory: %8zu bytes (%.2f MB)\n",
		(size_t)total + music_size, (float)((size_t)total + music_size) / 1024 / 1024);
	freeup = S_HasFreeSpace();
	Com_Printf("Used %d of %d sounds%s.\n", used, sound_max, freeup ? ", has free space" : "");
}

/* ----------------------------------------------------------------- */

/*
 * Prints information about the
 * active sound backend
 */
static void
S_SoundInfo_f(void)
{
	if (sound_started == SS_NOT)
	{
		Com_Printf("Sound system not started\n");
		return;
	}

#if USE_OPENAL
	if (sound.hardware_managed)
	{
		AL_SoundInfo();
	}
	else
#endif
	{
		SDL_SoundInfo();
	}
}

/*
 * Activate or deactivate sound backend
 */
void S_Activate(qboolean active)
{
	s_active = active;

	if (active == false)
	{
		S_StopAllSounds();
	}
}

/*
 * Initializes the sound system
 * and it's requested backend
 */
void
S_Init(void)
{
	cvar_t *cv;

	Com_Printf("\n------- sound initialization -------\n");

	cv = Cvar_Get("s_initsound", "1", 0);

	if (!cv->value)
	{
		Com_Printf("Not initializing.\n");
		Com_Printf("------------------------------------\n\n");
		return;
	}

	S_Cvar_Init();
	s_testsound = Cvar_Get("s_testsound", "0", 0);

	Cmd_AddCommand("play", S_Play);
	Cmd_AddCommand("stopsound", S_StopAllSounds);
	Cmd_AddCommand("soundlist", S_SoundList);
	Cmd_AddCommand("soundinfo", S_SoundInfo_f);

	if (Backend_Snd_Init())
	{
		sound_started = SS_OK;

		/* Legacy software-mixer output buffer (s_rawsamples) is unused on
		 * both backends: ALL backends stream raw samples directly (AICA/
		 * kos_stream on DC, OpenAL on PC). Do not reserve the 64 KiB
		 * "audio_mix" StaticPool buffer; on the 32-bit 512 KiB tier it
		 * left model_registry without room on PC32. */
		if (!known_sfx_buf) {
			known_sfx_buf = Mem_BufferCreate(globals_island,
				"sfx_registry", MAX_SFX * sizeof(sfx_t), TAG_SOUND);
			known_sfx = Mem_BufferData(known_sfx_buf);
			Mem_Zero(known_sfx, MAX_SFX * sizeof(sfx_t));
		}
	}
	else
	{
		sound_started = SS_NOT;
		return;
	}

	num_sfx = 0;
	paintedtime = 0;
	sound_max = 0;
	s_active = true;
	s_persistent_player_registered = false;
	s_persistent_player_model[0] = 0;

	Music_Init();

	Com_Printf("Sound sampling rate: %i\n", sound.speed);
	S_StopAllSounds();
	S_LoadPersistentFixedSounds();

	Com_Printf("------------------------------------\n\n");
}

/*
 * Frees all sound resources.
 * Called between maps via CL_ClearState().
 */
void
S_FreeAllSounds(void)
{
	int i;
	sfx_t *sfx;

	for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++)
	{
		if (!sfx->name[0])
			continue;

		if (sfx->persistent)
			continue;

#if USE_OPENAL
		if (sound.hardware_managed)
		{
			AL_DeleteSfx(sfx);
		}
#endif

		if (sfx->cache)
		{
			Z_Free(sfx->cache);
			sfx->cache = NULL;
		}
		if (sfx->truename)
		{
			Z_Free(sfx->truename);
			sfx->truename = NULL;
		}
		sfx->load_failed = false;
		sfx->name[0] = 0;
	}
	while (num_sfx > 0 && !known_sfx[num_sfx - 1].name[0])
	{
		num_sfx--;
	}

#ifdef PLATFORM_DC
	/* Map change: the Hunk wipe reclaims the stream arena; drop voices
	 * and slot bookkeeping (handles stay allocated for the session). */
	SFXStream_Reset();
#endif
}

/*
 * Shutdown the sound system
 * and it's backend
 */
void
S_Shutdown(void)
{
	int i;
	sfx_t *sfx;

	if (sound_started == SS_NOT)
	{
		return;
	}

	S_StopAllSounds();
	Music_Shutdown();

	/* free all sounds */
	for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++)
	{
		if (!sfx->name[0])
		{
			continue;
		}

#if USE_OPENAL
		if (sound.hardware_managed)
		{
			AL_DeleteSfx(sfx);
		}
#endif

		if (sfx->cache)
		{
			Z_Free(sfx->cache);
		}

		if (sfx->truename)
		{
			Z_Free(sfx->truename);
		}
	}

	Mem_Zero(known_sfx, MAX_SFX * sizeof(sfx_t));
	num_sfx = 0;
	s_persistent_player_registered = false;
	s_persistent_player_model[0] = 0;

	Backend_Snd_Shutdown();

	sound_started = SS_NOT;
	s_numchannels = 0;

#ifdef DEBUG_BUILD
	Mem_DebugCheck();
	Mem_DebugCanaryReport();
	Cmd_CheckIntegrity();
#endif

	Cmd_RemoveCommand("soundlist");
	Cmd_RemoveCommand("soundinfo");
	Cmd_RemoveCommand("play");
	Cmd_RemoveCommand("stopsound");
}

/*
 * Called to get the sound spatialization origin
 */

/* BSP model entities (doors, elevators...)
	use origin as an offset added to mins/maxs
*/
qboolean
GetBSPEntitySoundOrigin(int ent, const vec3_t listener_org, vec3_t org)
{
	static const cvar_t	*soundpos = NULL;
	centity_t *old;
	cmodel_t *cm;
	vec3_t amin, amax;
	int mi;

	if ((ent < 0) || (ent >= cl_numentities))
	{
		return false;
	}

	old = &cl_entities[ent];

	mi = old->current.modelindex;
	cm = (mi > 0 && mi < MAX_MODELS) ? cl.model_clip[mi] : NULL;

	if (!cm)
	{
		return false;
	}

	if (!soundpos)
	{
		soundpos = Cvar_Get("s_bsp_soundpos", "1", CVAR_ARCHIVE);

		if (!soundpos)
		{
			return false;
		}
	}

	if (!soundpos->value)
	{
		return false;
	}

	if (!listener_org || soundpos->value < 2.0f)
	{
		VectorAdd(cm->mins, cm->maxs, org);
		VectorScale(org, 0.5f, org);
		VectorAdd(org, old->lerp_origin, org);
	}
	else
	{
		VectorCopy(cm->mins, amin);
		VectorAdd(amin, old->lerp_origin, amin);

		VectorCopy(cm->maxs, amax);
		VectorAdd(amax, old->lerp_origin, amax);

		ClosestPointOnBounds(listener_org, amin, amax, org);
	}

	return true;
}

void
GetEntitySoundOrigin(int ent, const vec3_t listener_org, vec3_t org)
{
	vec_t *lerp_origin;

	if (!GetBSPEntitySoundOrigin(ent, listener_org, org))
	{
		lerp_origin = ((ent >= 0) && (ent < cl_numentities)) ?
			cl_entities[ent].lerp_origin : vec3_origin;

		VectorCopy(lerp_origin, org);
	}
}


size_t S_GetSoundRamStats(void)
{
	size_t total = 0;
	for (int i = 0; i < num_sfx; i++)
	{
		sfxcache_t *sc = known_sfx[i].cache;
		if (sc)
			total += sc->size;
	}
	return total;
}

/* SDL Backend Stubs (Removed) */
qboolean SDL_BackendInit(void) { return false; }
void SDL_BackendShutdown(void) { }
void SDL_Update(void) { }
void SDL_Spatialize(channel_t *ch) { (void)ch; }
void SDL_ClearBuffer(void) { }
void SDL_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume) { (void)samples; (void)rate; (void)width; (void)channels; (void)data; (void)volume; }
void SDL_SoundInfo(void) { }
int  SDL_DriftBeginofs(float f) { (void)f; return 0; }
qboolean SDL_Cache(sfx_t *sfx, wavinfo_t *info, byte *data, short volume, int begin_length, int end_length, int attack_length, int fade_length) { (void)sfx; (void)info; (void)data; (void)volume; (void)begin_length; (void)end_length; (void)attack_length; (void)fade_length; return false; }
