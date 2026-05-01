/*
 * Makroncast - sound.c
 * 
 * [Tier 4 Override: Full Module Replacement]
 * 
 * Optimized sound engine for Dreamcast.
 */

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

#include "../header/client.h"
#include "header/local.h"
#include "vorbis.h"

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

cvar_t *s_showchannels;
cvar_t *s_volume;
cvar_t *s_testsound;
cvar_t *s_loadas8bit;
cvar_t *s_khz;
cvar_t *s_mixahead;
cvar_t *s_show;
cvar_t *s_ambient;
cvar_t* s_underwater;
cvar_t* s_underwater_gain_hf;
cvar_t* s_doppler;
cvar_t* s_occlusion_strength;
cvar_t* s_reverb_preset;
static cvar_t* s_ps_sorting;
static cvar_t* s_feedback_kind;

channel_t channels[MAX_CHANNELS];
static int num_sfx;
static int sound_max;
int paintedtime;
int s_numchannels;
int s_rawend;
static int s_registration_sequence = 0;
portable_samplepair_t s_rawsamples[MAX_RAW_SAMPLES];
static sfx_t known_sfx[MAX_SFX];
sndstarted_t sound_started = SS_NOT;
sound_t sound;
static qboolean s_registering;
qboolean s_active;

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

	/* Treat it as silence if sample count too small. */
	if (((info->samples * 1000) / info->rate) <= S_MIN_LEN_TO_TREAT_AS_SILENCE_MS)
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
		const int sample_count = info->samples;

		for (int i = 0; i < sample_count; ++i)
		{
			if (abs((int)samples[i] - 128) > S_MIN_ABS_AMP_8_TO_TREAT_AS_SILENCE)
			{
				return false;
			}
		}
	}
	else if (info->width == 2)
	{
		/* Signed 16-bit audio data. */
		const short* samples = (const short*)raw_data;
		const int sample_count = info->samples;

		for (int i = 0; i < sample_count; ++i)
		{
			if (abs(LittleShort(samples[i])) > S_MIN_ABS_AMP_16_TO_TREAT_AS_SILENCE)
			{
				return false;
			}
		}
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

static void
S_LoadVorbis(const char *path, wavinfo_t *info, void **buffer)
{
	const char ogg_ext[] = ".ogg";
	char filename[MAX_QPATH];
	const char* ext;
	int	len;

	if (!path)
	{
		return;
	}

	ext = COM_FileExtension(path);
	if (!ext[0])
	{
		/* file has no extension */
		return;
	}

	/* Remove the extension */
	len = (ext - path) - 1;
	if ((len < 1) || (len > sizeof(filename) - 5))
	{
		Com_DPrintf("%s: Bad filename %s\n", __func__, path);
		return;
	}

	/* copy base path */
	memcpy(filename, path, len);

	/* Add the extension */
	memcpy(filename + len, ogg_ext, sizeof(ogg_ext));

	OGG_LoadAsWav(filename, info, buffer);
}

static void
S_GetVolume(const byte *data, int sound_length, int width, double *sound_volume)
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
	double sound_volume, int *begin_length, int *end_length,
	int *attack_length, int *fade_length)
{
	/* attack length */
	short sound_max = 0;
	/* calculate max value*/
	if (width == 2)
	{
		short *sound_data = (short *)data;
		short *sound_end = sound_data + sound_length;
		while (sound_data < sound_end)
		{
			short sound_sample = LittleShort(*sound_data);
			if (sound_max < abs(sound_sample))
			{
				sound_max = abs(sound_sample);
			}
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
			if (sound_max < abs(sound_sample))
			{
				sound_max = abs(sound_sample);
			}
			sound_data ++;
		}
	}

	// use something in middle
	sound_max = (sound_max + sound_volume) / 2;

	// calculate attack/fade length
	if (width == 2)
	{
		// calculate attack/fade length
		short *sound_data = (short *)data;
		short *delay_data = sound_data;
		short *fade_data = sound_data;
		short *sound_end = sound_data + sound_length;
		short sound_sample = 0;
		short sound_treshold = sound_max / 2;

		/* delay calculate */
		do
		{
			sound_sample = LittleShort(*sound_data);
			sound_data ++;
		}
		while (sound_data < sound_end && abs(sound_sample) < sound_treshold);
		/* delay_data == (short *)(data + info.dataofs) */
		*begin_length = (sound_data - delay_data) / channels;
		delay_data = sound_data;
		fade_data = sound_data;

		/* attack calculate */
		do
		{
			sound_sample = LittleShort(*sound_data);
			sound_data ++;
		}
		while (sound_data < sound_end && abs(sound_sample) < sound_max);
		/* fade_data == delay_data */
		*attack_length = (sound_data - delay_data) / channels;
		fade_data = sound_data;

		/* end calculate */
		sound_data = sound_end;
		do
		{
			sound_data --;
			sound_sample = LittleShort(*sound_data);
		}
		while (sound_data > fade_data && abs(sound_sample) < sound_treshold);
		*end_length = (sound_end -  sound_data) / channels;
		sound_end = sound_data;

		/* fade calculate */
		do
		{
			sound_data --;
			sound_sample = LittleShort(*sound_data);
		}
		while (sound_data > fade_data && abs(sound_sample) < sound_max);
		*fade_length = (sound_end - sound_data) / channels;
	}
	else if (width == 1)
	{
		// calculate attack/fade length
		byte *sound_data = (byte *)data;
		byte *delay_data = sound_data;
		byte *fade_data;
		byte *sound_end = sound_data + sound_length;
		short sound_sample = 0;
		short sound_treshold = sound_max / 2;

		/* delay calculate */
		do
		{
			// normilize to 16bit sound;
			sound_sample = *sound_data << 8;
			sound_data ++;
		}
		while (sound_data < sound_end && abs(sound_sample) < sound_treshold);
		/* delay_data == (short *)(data + info.dataofs) */
		*begin_length = (sound_data - delay_data) / channels;
		delay_data = sound_data;

		/* attack calculate */
		do
		{
			// normilize to 16bit sound;
			sound_sample = *sound_data << 8;
			sound_data ++;
		}
		while (sound_data < sound_end && abs(sound_sample) < sound_max);
		/* fade_data == delay_data */
		*attack_length = (sound_data - delay_data) / channels;
		fade_data = sound_data;

		/* end calculate */
		sound_data = sound_end;
		do
		{
			sound_data --;
			// normilize to 16bit sound;
			sound_sample = *sound_data << 8;
		}
		while (sound_data > fade_data && abs(sound_sample) < sound_treshold);
		*end_length = (sound_end -  sound_data) / channels;
		sound_end = sound_data;

		/* fade calculate */
		do
		{
			sound_data --;
			// normilize to 16bit sound;
			sound_sample = *sound_data << 8;
		}
		while (sound_data > fade_data && abs(sound_sample) < sound_max);
		*fade_length = (sound_end - sound_data) / channels;
	}
}

/* ====================================================================
 * YAMAHA ADPCM ENCODER 
 * Restored from Makroncast v3 as an optional on-the-fly encoder.
 * ==================================================================== */
static const int adpcm_step_table[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
	19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
	50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
	130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
	337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
	876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
	2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
	5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
	15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

static const int adpcm_index_table[16] = {
	-1, -1, -1, -1, 2, 4, 6, 8,
	-1, -1, -1, -1, 2, 4, 6, 8
};

static int encode_adpcm_sample(short sample, int *signal, int *step_index) {
	int diff, step, nibble;
	int new_signal;
	
	step = adpcm_step_table[*step_index];
	
	/* Calculate diff and encode nibble */
	diff = sample - *signal;
	nibble = 0;
	if (diff < 0) {
		nibble = 8;
		diff = -diff;
	}
	
	if (diff >= step) { nibble |= 4; diff -= step; }
	if (diff >= (step >> 1)) { nibble |= 2; diff -= (step >> 1); }
	if (diff >= (step >> 2)) { nibble |= 1; }
	
	/* Update step and signal for next iteration */
	step = adpcm_step_table[*step_index]; // Original step
	
	diff = step >> 3;
	if (nibble & 4) diff += step;
	if (nibble & 2) diff += step >> 1;
	if (nibble & 1) diff += step >> 2;
	
	if (nibble & 8) new_signal = *signal - diff;
	else new_signal = *signal + diff;
	
	/* Clamp the signal */
	if (new_signal > 32767) new_signal = 32767;
	else if (new_signal < -32768) new_signal = -32768;
	
	*signal = new_signal;
	
	/* Update step index */
	*step_index += adpcm_index_table[nibble];
	if (*step_index < 0) *step_index = 0;
	else if (*step_index > 88) *step_index = 88;
	
	return nibble;
}
/* ==================================================================== */

/*
 * Loads one sample into memory
 */
sfxcache_t *
S_LoadSound(sfx_t *s)
{
	char namebuffer[MAX_QPATH];
	byte *data = NULL;
	wavinfo_t info;
	sfxcache_t *sc;
	double sound_volume = 0;
	int begin_length = 0;
	int attack_length = 0;
	int fade_length = 0;
	int end_length = 0;
	char *name;

	if (s->name[0] == '*')
	{
		return NULL;
	}

	/* see if still in memory */
	sc = s->cache;

	if (sc)
	{
		return sc;
	}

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

	S_LoadVorbis(namebuffer, &info, (void **)&data);

	if (!data)
	{
		/* Native .adpcm load for pre-compressed AICA format */
		char adpcm_name[MAX_QPATH];
		COM_StripExtension(namebuffer, adpcm_name);
		Q_strlcat(adpcm_name, ".adpcm", sizeof(adpcm_name));
		S_LoadADPCM(adpcm_name, &info, (void **)&data);
	}

	/* Fallback: Standard .wav loader (PCM) */
	if (!data)
	{
		int size = FS_LoadFile(namebuffer, (void **)&data);

		if (data)
		{
			info = GetWavinfo(s->name, data, size);
		}
	}

	if (!data)
	{
		s->cache = NULL;
		Com_Printf("S_LoadSound: Couldn't load %s\n", namebuffer);
		return NULL;
	}

	/*
	Com_Printf("%s: rate:%d\n\twidth:%d\n\tchannels:%d\n\tloopstart:%d\n\tsamples:%d\n\tdataofs:%d\n",
		s->name, info.rate, info.width, info.channels, info.loopstart, info.samples, info.dataofs);
	*/

	if (info.channels < 1 || info.channels > 2)
	{
		Com_Printf("%s has an invalid number of channels\n", s->name);
		FS_FreeFile(data);
		return NULL;
	}

	if (S_IsSilencedMuzzleFlash(&info, data, namebuffer))
	{
		s->is_silenced_muzzle_flash = true;
	}

	S_GetVolume(data + info.dataofs, info.samples,
		info.width, &sound_volume);

	S_GetStatistics(data + info.dataofs, info.samples,
		info.width, info.channels, sound_volume, &begin_length, &end_length,
		&attack_length, &fade_length);

	if (sound_started != SS_NOT)
	{
		s_active = true;
		sc = Backend_LoadSound(s, &info, data + info.dataofs, info.samples * (info.width * info.channels));
		if (!sc)
		{
			Com_Printf("Backend_LoadSound failed for %s\n", s->name);
			FS_FreeFile(data);
			return NULL;
		}
	}

	FS_FreeFile(data);
	s->cache = sc; // Store in cache for future use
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
	sfx->is_silenced_muzzle_flash = false;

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
	Q_strlcpy(sfx->name, aliasname, sizeof(sfx->name));
	sfx->registration_sequence = s_registration_sequence;
	sfx->truename = Z_Malloc(strlen(truename) + 1);
	Q_strlcpy(sfx->truename, truename, strlen(truename) + 1);

	return sfx;
}

/*
 * Called before registering
 * of sound starts
 */
void
S_BeginRegistration(void)
{
	s_registration_sequence++;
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
S_RegisterSexedSound(const entity_state_t *ent, const char *base)
{
	sfx_t *sfx;
	char model[MAX_QPATH];
	char sexedFilename[MAX_QPATH];
	char *cs;
	int n = ent->number;

	if (n > 0 && n <= CL_MaxClients())
		cs = cl.configstrings[CS_PLAYERSKINS + n - 1];
	else
		cs = NULL;

	GetModelName(cs, model, sizeof(model));

	if (!model[0])
		strcpy(model, "male");

	/* check model-specific sound */
	Com_sprintf(sexedFilename, sizeof(sexedFilename), "#players/%s/%s", model, base + 1);
	sfx = S_GetSfxByName(sexedFilename);

	if (!sfx)
	{
		int len = FS_LoadFile(&sexedFilename[1], NULL);
		if (len != -1)
			sfx = S_RegisterSound(sexedFilename);
		else
		{
			/* Fallback to default male sound */
			char maleFilename[MAX_QPATH];
			Com_sprintf(maleFilename, sizeof(maleFilename), "player/male/%s", base + 1);
			sfx = S_AliasName(sexedFilename, maleFilename);
		}
	}

	return sfx;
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

	if (!S_HasFreeSpace())
	{
		/* free any sounds not from this registration sequence */
		for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++)
		{
			if (!sfx->name[0])
			{
				continue;
			}

			if (sfx->registration_sequence != s_registration_sequence)
			{
				/* it is possible to have a leftover */
				if (sfx->cache)
				{
					Z_Free(sfx->cache); /* from a server that didn't finish loading */
				}

				if (sfx->truename)
				{
					Z_Free(sfx->truename);
				}

				sfx->cache = NULL;
				sfx->name[0] = 0;
			}
		}
	}

	/* load everything in */
	for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++)
	{
		if (!sfx->name[0])
		{
			continue;
		}

		S_LoadSound(sfx);
	}

	s_registering = false;
}

/* ----------------------------------------------------------------- */

/*
 * Picks a free channel
 */
channel_t *
S_PickChannel(int entnum, int entchannel)
{
	int i;

	if (entchannel < 0)
		Com_Error(ERR_DROP, "%s: entchannel<0", __func__);

	channel_t *ch;

	// 1. Check if the same entity/channel is already playing, if so, override it
	if (entchannel != 0) {
		for (i = 0; i < s_numchannels; i++) {
			if (channels[i].entnum == entnum && channels[i].entchannel == entchannel) {
				ch = &channels[i];
				goto got_channel;
			}
		}
	}

	// 2. Find a free channel (one that has finished playing)
	for (i = 0; i < s_numchannels; i++) {
		if (channels[i].end <= paintedtime) {
			ch = &channels[i];
			goto got_channel;
		}
	}

	// 3. No free channels, kick based on priority
	// Tiers: 
	// 0: CHAN_WEAPON, CHAN_VOICE (Highest)
	// 1: CHAN_ITEM, CHAN_BODY
	// 2: CHAN_AUTO, CHAN_STATIC (Lowest)
	
	int best_tier = -1;
	int first_to_die = -1;

	for (i = 0; i < s_numchannels; i++) {
		int tier;
		// Determine tier of currently playing sound
		if (channels[i].entchannel == 1 || channels[i].entchannel == 3) tier = 0; // Weapon/Voice
		else if (channels[i].entchannel == 2 || channels[i].entchannel == 4) tier = 1; // Item/Body
		else tier = 2; // Auto/Static

		// We want to steal from the HIGHEST tier index (lowest priority)
		if (tier > best_tier)
		{
			best_tier = tier;
			first_to_die = i;
		}
		else if (tier == best_tier)
		{
			// Within the same tier, pick the one that ends soonest
			if (channels[i].end < channels[first_to_die].end)
			{
				first_to_die = i;
			}
		}
	}
	
	// Protection: If we are stealing from a high priority tier (0 or 1),
	// ensure it has played for at least 200ms.
	if (best_tier < 2 && (paintedtime - channels[first_to_die].start_time < 200))
	{
		// Emergency: Find ANY channel that has played for > 200ms, regardless of tier
		for (i = 0; i < s_numchannels; i++) {
			if (paintedtime - channels[i].start_time >= 200) {
				first_to_die = i;
				break;
			}
		}
	}

	if (first_to_die == -1) first_to_die = 0;
	ch = &channels[first_to_die];

got_channel:
	ch->sfx = NULL;
	ch->entnum = entnum;
	ch->entchannel = entchannel;
	ch->looping = -1;
	ch->pos = 0;
	ch->end = 0x7FFFFFFF; // Mark as busy until S_IssuePlaysound sets real end
	ch->start_time = paintedtime; 
	ch->autosound = false;
	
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

	Com_DPrintf("S_IssuePlaysound: %s (time %d)\n", ps->sfx->name, ps->begin);

	if (s_show->value)
	{
		Com_Printf("Issue %i (state %d)\n", ps->begin, sound_started);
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
		ch->end = 0; // Release the channel!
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

	if (sound_started != SS_NOT)
	{
		ch->master_vol = (int)ps->volume;
		int duration = (sc->length * 1000) / sc->speed;
		
		// Force loop to -1 for now to prevent accidental "zombie" sounds from WAV headers
		// Quake 2 ambient loops should be handled by a different mechanism.
		ch->looping = -1; 
		if (ch->looping != -1)
			ch->end = 0x7FFFFFFF;
		ch->sfx = ps->sfx;
		ch->start_time = paintedtime;
		ch->end = paintedtime + duration + 200;
		ch->looping = -1;
		ch->pos = 0;

		if (s_show->value)
			Com_Printf("S_IssuePlaysound: %s (len %d ms, end %d, loop %d)\n", ch->sfx->name, duration, ch->end, ch->looping);

		Backend_PlaySound(ch);
	}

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

	if (!sfx)
	{
		return;
	}

	if (s_show->value)
		Com_Printf("S_StartSound: %s (vol %.2f, attn %.2f)\n", sfx->name, fvol, attenuation);

	if (!sfx)
	{
		return;
	}

	/* A hack to prevent temporary entities generating sounds when the sound
	   backend is not active and the game is not paused */
	/* Stop the stream logic removed as it causes premature cutouts on PC */
	/* -1 means localized (menu sounds, etc.) */
	if (entnum != -1)
	{
		if ((entnum < 0) || (entnum >= cl_numentities))
		{
			return;
		}

		if (sfx->name[0] == '*')
		{
			sfx = S_RegisterSexedSound(&cl_entities[entnum - 1].current, sfx->name);

			if (!sfx)
			{
				return;
			}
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

			effect_volume = sfx->cache->volume;
		}

		Controller_Rumble(sfx->name, direction, !ps->fixed_origin,
			effect_duration, effect_volume);
	}

	ps->entnum = entnum;
	ps->entchannel = entchannel;
	ps->attenuation = attenuation;
	ps->sfx = sfx;

	ps->begin = paintedtime + timeofs * 1000;
	ps->volume = fvol * 255;

	cvar_t *game = Cvar_Get("game",  "", CVAR_LATCH | CVAR_SERVERINFO);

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

void
S_StartLocalSound(const char *s)
{
	sfx_t *sfx;

	if (sound_started == SS_NOT)
	{
		return;
	}

	if (s_show->value)
		Com_Printf("S_StartLocalSound: %s\n", s);

	sfx = S_RegisterSound(s);
	if (sfx)
	{
		S_StartSound(NULL, -1, 0, sfx, 1.0f, 1.0f, 0.0f);
	}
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
	memset(s_playsounds, 0, sizeof(s_playsounds));
	s_freeplays.next = s_freeplays.prev = &s_freeplays;
	s_pendingplays.next = s_pendingplays.prev = &s_pendingplays;

	for (i = 0; i < MAX_PLAYSOUNDS; i++)
	{
		s_playsounds[i].prev = &s_freeplays;
		s_playsounds[i].next = s_freeplays.next;
		s_playsounds[i].prev->next = &s_playsounds[i];
		s_playsounds[i].next->prev = &s_playsounds[i];
	}

	if (sound_started != SS_NOT)
	{
		Backend_StopAllSounds();
	}

	/* clear all the channels */
	memset(channels, 0, sizeof(channels));
}

/*
 * Builds a list of all sounds
 */
void
S_BuildSoundList(int *sounds)
{
	int i;

	for (i = 0; i < cl.frame.num_entities && i <= MAX_CL_ENTNUM; i++)
	{
		int num;
		entity_state_t *ent;

		num = (cl.frame.parse_entities + i) & (MAX_PARSE_ENTITIES - 1);
		ent = &cl_parse_entities[num];

		if ((s_ambient->value == 2) && !ent->modelindex)
		{
			sounds[i] = 0;
		}
		else if ((s_ambient->value == 3) && (ent->number != cl.playernum + 1))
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

	if (sound_started != SS_NOT)
	{
		Backend_RawSamples(samples, rate, width, channels, data, volume);
	}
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

	VectorCopy(origin, listener_origin);
	VectorCopy(forward, listener_forward);
	VectorCopy(right, listener_right);
	VectorCopy(up, listener_up);

	if (sound_started != SS_NOT)
	{
		playsound_t *ps;

		OGG_Stream();

		/* Fake paintedtime, it's used by some client components */
		paintedtime = cls.realtime;

		/* start any playsounds */
		while (1)
		{
			ps = s_pendingplays.next;

			if (ps == &s_pendingplays)
			{
				break; /* no more pending sounds */
			}


			if (ps->begin > paintedtime && ps->entnum != -1)
			{
				break;
			}

			S_IssuePlaysound(ps);
		}

		/* update entity origins */
		for (int i = 0; i < s_numchannels; i++)
		{
			channel_t *ch = &channels[i];
			// Don't steal channels that just started playing (within last 200ms)
			// This prevents rapid firing sounds from being omitted.
			if (ch->end <= paintedtime)
				continue;
			if (ch->fixed_origin)
				continue;
			GetEntitySoundOrigin(ch->entnum, listener_origin, ch->origin);
		}

		Backend_Update();
	}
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
		S_StartSound(NULL, cl.playernum + 1, 0, sfx, 1.0, 1.0, 0);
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
	qboolean freeup;

	total = 0;
	used = 0;
	numsounds = 0;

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
			size = sc->length * sc->width * (sc->stereo + 1);
			total += size;
			Com_Printf("%s(%2db) %8i(%d ch) %s %2.1f dB %.1fs:%.1f..%.1f..%.1f..%.1f\n",
					sc->loopstart != -1 ? "L" : " ",
					sc->width * 8, size,
					(sc->stereo + 1), sfx->name,
					10 * log10((float)sc->volume / (2 << 15)),
					(float)sc->length / 1000 / (sc->stereo + 1),
					(float)sc->begin / 1000,
					(float)sc->attack / 1000,
					(float)sc->fade / 1000,
					(float)sc->end / 1000);
		}
		else
		{
			if (sfx->name[0] == '*')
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

	Com_Printf("Total resident: %i bytes (%.2f MB) in %d sounds\n", total,
			(float)total / 1024 / 1024, numsounds);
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

	if (sound_started != SS_NOT)
	{
		Com_Printf("Sound System: KOS Hardare (Yamaha AICA)\n");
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
		
		/* Proxy Fix: Yamagi's OGG_SaveState() unconditionally dereferences
		   ogg_enabled during a snd_restart. If sound was completely disabled
		   at startup, OGG_Init() is never called, leaving ogg_enabled as NULL,
		   resulting in a crash. By initializing it here, we prevent the crash. */
		OGG_Init();
		
		return;
	}

	s_volume = Cvar_Get("s_volume", "0.7", CVAR_ARCHIVE);
	s_showchannels = Cvar_Get("s_showchannels", "0", 0);
	s_khz = Cvar_Get("s_khz", "44", CVAR_ARCHIVE);
	s_loadas8bit = Cvar_Get("s_loadas8bit", "0", CVAR_ARCHIVE);
	s_mixahead = Cvar_Get("s_mixahead", "0.14", CVAR_ARCHIVE);
	s_show = Cvar_Get("s_show", "0", 0);
	s_testsound = Cvar_Get("s_testsound", "0", 0);
	s_ambient = Cvar_Get("s_ambient", "1", 0);
	s_underwater = Cvar_Get("s_underwater", "1", CVAR_ARCHIVE);
	s_underwater_gain_hf = Cvar_Get("s_underwater_gain_hf", "0.25", CVAR_ARCHIVE);
	s_doppler = Cvar_Get("s_doppler", "0", CVAR_ARCHIVE);
	s_ps_sorting = Cvar_Get("s_ps_sorting", "1", CVAR_ARCHIVE);
	/* Reverb and occlusion is fully disabled by default */
	s_reverb_preset = Cvar_Get("s_reverb_preset", "-1", CVAR_ARCHIVE);
	s_occlusion_strength = Cvar_Get("s_occlusion_strength", "0", CVAR_ARCHIVE);
	/* Feedback kind: 0 - rumble, 1 - haptic */
	s_feedback_kind = Cvar_Get("s_feedback_kind", "0", CVAR_ARCHIVE);

	Cmd_AddCommand("play", S_Play);
	Cmd_AddCommand("stopsound", S_StopAllSounds);
	Cmd_AddCommand("soundlist", S_SoundList);
	Cmd_AddCommand("soundinfo", S_SoundInfo_f);

	if (Backend_Init())
	{
		memset(channels, 0, sizeof(channels));
		sound_started = SS_KOS;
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

	OGG_Init();

	Com_Printf("Sound sampling rate: %i\n", sound.speed);
	S_StopAllSounds();

	Com_Printf("------------------------------------\n\n");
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
	OGG_Shutdown();

	/* free all sounds */
	for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++)
	{
		if (!sfx->name[0])
		{
			continue;
		}

		if (sound_started != SS_NOT)
		{
			Backend_FreeSound(sfx);
		}

		if (sfx->cache && sound_started != SS_KOS)
		{
			Z_Free(sfx->cache);
		}

		if (sfx->truename)
		{
			Z_Free(sfx->truename);
		}
	}

	memset(known_sfx, 0, sizeof(known_sfx));
	num_sfx = 0;

	if (sound_started != SS_NOT)
	{
		Backend_Shutdown();
	}

	sound_started = SS_NOT;
	s_numchannels = 0;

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

	if ((ent <= 0) || (ent > cl_numentities))
	{
		return false;
	}

	old = &cl_entities[ent - 1];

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

	/* Special case for the player: use the predicted/view origin */
	if (ent == cl.playernum + 1)
	{
		VectorCopy(cl.refdef.vieworg, org);
		return;
	}

	if (!GetBSPEntitySoundOrigin(ent, listener_org, org))
	{
		lerp_origin = ((ent > 0) && (ent <= cl_numentities)) ?
			cl_entities[ent - 1].lerp_origin : vec3_origin;

		VectorCopy(lerp_origin, org);
	}
}

