/*
 * Makroncast - snd_kos_dc.c
 * 
 * [Native Makroncast Module]
 * 
 * Dreamcast AICA Hardware driver wrapper for KallistiOS (KOS).
 *
 * This backend securely delegates channel and sound effect management
 * to KallistiOS's built-in `snd_sfxmgr` to mitigate previous RAM corruption 
 * and channel exhaustion bugs caused by direct G2 bus writes.
 */

#include "../header/client.h"
#include "../../client/sound/header/local.h"
#include "../../common/header/zone.h"
#include <kos.h>
#include <dc/sound/sound.h>
#include <dc/sound/sfxmgr.h>

static qboolean kos_snd_initialized = false;

/*
 * Cleans AICA memory using KallistiOS driver. 
 * Warning: Will drop ALL loaded sounds gracefully.
 */
void Backend_ClearAudioMemory(void)
{
	if (!kos_snd_initialized) return;
	
	Com_Printf("Backend_ClearAudioMemory: Unloading all SPU RAM...\n");
	snd_sfx_unload_all();
	/* KOS allocates incrementally. We rely on unload_all to track things internally. 
	   If deep fragmentation occurs, a manual snd_mem_init is required. */
}

/*
 * Initializes external library and registers callback for Quake
 */
qboolean Backend_Init(void)
{
	if (kos_snd_initialized) return true;

	Com_Printf("Initializing KOS Sound Backend...\n");

	if (snd_init() < 0)
	{
		Com_Printf("KOS: snd_init failed\n");
		return false;
	}
	
	/* Assure cleanly zeroed channels */
	for (int i = 0; i < MAX_CHANNELS; i++)
	{
		channels[i].kos_chn = -1;
		channels[i].looping = -1;
		channels[i].last_vol = -1;
		channels[i].last_pan = -1;
	}

	/* Tell the engine what we're using based on configured cvars */
	sound.speed = s_khz->value * 1000;
	sound.channels = 2;
	sound.samplebits = s_loadas8bit->value ? 8 : 16;

	kos_snd_initialized = true;
	sound_started = SS_KOS;
	return true;
}

/*
 * Graceful termination
 */
void Backend_Shutdown(void)
{
	Com_Printf("Shutting down KOS Sound Backend...\n");
	if (kos_snd_initialized)
	{
		snd_sfx_stop_all();
		snd_sfx_unload_all();
		snd_shutdown();
		kos_snd_initialized = false;
	}
}

/*
 * Sound Loader 
 * Converts and uploads audio to AICA RAM directly via KOS API.
 * Uses `snd_sfx_load_raw_buf` which officially supports Yamaha ADPCM.
 */
sfxcache_t *Backend_LoadSound(sfx_t *s, wavinfo_t *info, byte *data, int len)
{
	sfxcache_t *sc;
	int width_bits;
	sfxhnd_t kos_handle;

	if (!data) return NULL;

	sc = Z_TagMalloc(sizeof(sfxcache_t), TAG_SOUND);
	if (!sc) return NULL;

	sc->length = info->samples;
	sc->loopstart = info->loopstart;
	sc->speed = info->rate;
	sc->width = info->width; // Upstream width usually 1 or 2
	sc->stereo = (info->channels == 2) ? 1 : 0;
	
	/* Width logic mapping to bitsize parameter for KOS */
	width_bits = (info->width == 1) ? 8 : 16;
	if (info->width == 0 || info->format == 20) /* Custom tag indicating ADPCM from sound.c */
	{
		width_bits = 4;
		sc->is_adpcm = true;
	}
	else
	{
		sc->is_adpcm = false;
	}

	/* Upload to Dreamcast 
	 * KOS sfxmgr will automatically assign chunk and write to AICA via DMA/SQ.
	 */
	kos_handle = snd_sfx_load_raw_buf((char*)data, len, info->rate, width_bits, info->channels);
	
	if (kos_handle == SFXHND_INVALID)
	{
		Com_Printf("Backend_LoadSound: [%s] snd_sfx_load_raw_buf FAILED (OOM?)\n", s->name);
		Z_Free(sc);
		return NULL;
	}

	sc->kos_handler = (unsigned long)kos_handle; 
	return sc;
}

/*
 * Unload single sound from SPU memory
 */
void Backend_FreeSound(sfx_t *s)
{
	if (!s || !s->cache) return;
	
	sfxhnd_t kos_handle = (sfxhnd_t)s->cache->kos_handler;
	
	if (kos_handle != SFXHND_INVALID)
	{
		snd_sfx_unload(kos_handle);
		s->cache->kos_handler = SFXHND_INVALID;
	}
	
	Z_Free(s->cache);
	s->cache = NULL;
}

/*
 * KOS uses fixed volume units [0 - 255] and panning [0 - 255].
 * Left = 0, Center = 128, Right = 255
 */
void Backend_PlaySound(channel_t *ch)
{
	int vol, pan;
	
	if (!ch || !ch->sfx || !ch->sfx->cache) return;
	
	sfxhnd_t kos_handle = (sfxhnd_t)ch->sfx->cache->kos_handler;
	if (kos_handle == SFXHND_INVALID) return;

	/* Force stop if this specific Quake virtual channel was used recently */
	Backend_StopSound(ch);
	
	float vol_f = s_volume->value * 255.0f;
	
	/* Determine if this should be 3D or 2D */
	qboolean is_3d = (ch->entnum != -1 && ch->dist_mult > 0);
	
	/* Local player sounds should be 2D but follow volume */
	if (ch->entnum == cl.playernum + 1) is_3d = false;

	if (is_3d)
	{
		vec3_t vec;
		VectorSubtract(ch->origin, listener_origin, vec);
		float dist_sq = DotProduct(vec, vec);
		
		if (dist_sq > 0)
		{
			float dist = sqrt(dist_sq);
			// map dist_mult to a max_dist. Quake 2: 1.0 attenuation -> 1000 units.
			float max_dist = 1.0f / (ch->dist_mult + 0.0001f); 
			
			if (dist < max_dist) vol_f *= (1.0f - (dist / max_dist));
			else vol_f = 0;

			/* Simple panning based on look vector */
			float dot = DotProduct(vec, listener_right);
			float pan_norm = dot / (dist + 0.0001f);
			pan = 128 + (int)(pan_norm * 127);
		}
		else
		{
			pan = 128;
		}
	}
	else
	{
		pan = 128;
		if (ch->entnum == -1) vol_f *= 0.5f; // Reduce menu volume
	}
	
	if (vol_f < 0) vol_f = 0;
	if (vol_f > 255) vol_f = 255;
	vol = (int)vol_f;

	// Clamp pan
	if (pan < 0) pan = 0;
	if (pan > 255) pan = 255;

	/* Do not play completely muted sounds */
	if (vol > 0)
	{
		/* 
		 * Let snd_sfx_play manage hardware channel claiming automatically. 
		 * It returns the hardware channel index [0..63] it assigned to.
		 */
		int hw_chan = snd_sfx_play(kos_handle, vol, pan);

		if (hw_chan != -1)
		{
			ch->kos_chn = hw_chan;
			ch->is_stereo = (ch->sfx->cache->stereo != 0);
			ch->last_vol = vol;
			ch->last_pan = pan;
			
			if (s_showchannels->value > 1) {
				Com_Printf("KOS: Playing '%s' on HW_CHAN %i (VOL %i PAN %i)\n", ch->sfx->name, ch->kos_chn, vol, pan);
			}
		}
	}
}

void Backend_StopAllSounds(void)
{
	if (kos_snd_initialized) {
		snd_sfx_stop_all();
	}
	
	for (int i = 0; i < MAX_CHANNELS; i++)
	{
		channels[i].kos_chn = -1;
	}
}

void Backend_StopSound(channel_t *ch)
{
	if (ch && ch->kos_chn != -1)
	{
		snd_sfx_stop(ch->kos_chn);
		
		/* If it was stereo, sfxmgr usually uses chn and chn+1 */
		if (ch->is_stereo)
		{
			snd_sfx_stop(ch->kos_chn + 1);
		}

		ch->kos_chn = -1;
		ch->last_vol = -1;
		ch->last_pan = -1;
	}
}

void Backend_Update(void)
{
	if (sound_started != SS_KOS || !kos_snd_initialized) return;

	/* Walk active virtual channels and update active HW channels if 3D moved */
	for (int i = 0; i < MAX_CHANNELS; i++)
	{
		channel_t *ch = &channels[i];
		if (!ch->sfx || ch->kos_chn == -1) continue;

		/* Only 3D sounds really need continuous volume/panning updates */
		if (!ch->fixed_origin) continue;

		float vol_f = s_volume->value * 255.0f;
		int pan = 128;

		vec3_t vec;
		VectorSubtract(ch->origin, listener_origin, vec);
		float dist_sq = DotProduct(vec, vec);
		
		if (dist_sq > 0)
		{
			float dist = sqrt(dist_sq);
			float max_dist = 1000.0f;
			if (dist < max_dist) vol_f *= (1.0f - (dist / max_dist));
			else vol_f = 0;

			float dot = DotProduct(vec, listener_right);
			float pan_norm = dot / dist;
			pan = 128 + (int)(pan_norm * 127);
		}

		if (vol_f < 0) vol_f = 0;
		if (vol_f > 255) vol_f = 255;
		int vol = (int)vol_f;

		if (pan < 0) pan = 0;
		if (pan > 255) pan = 255;

		/* Determine if the change warrants an AICA update call */
		if (abs(ch->last_vol - vol) > 2 || abs(ch->last_pan - pan) > 2)
		{
			ch->last_vol = vol;
			ch->last_pan = pan;
			
			/* There is no snd_sfx_update in public KOS headers... 
			 * Updating volume/pan requires manual low-level AICA updates 
			 * or re-triggering. Since we want stability and don't want to 
			 * block the G2 bus, we will skip continuous smooth 3D updates 
			 * for now unless we patch KOS or inject safe AICA commands.
			 */
		}
	}
}

void Backend_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume)
{
	/* 
	 * TODO: Implement KOS streaming for cinematics. 
	 * Requires snd_stream_init and snd_stream_write.
	 */
}

size_t S_GetSoundRamStats(void)
{
	/* TODO: Return actual AICA RAM usage */
	return 0;
}
