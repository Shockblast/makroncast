/*
 * Copyright (C) 1997-2005 Id Software, Inc.
 *           (C) 2010 skuller.net
 *           (C) 2005 Stuart Dalton (badcdev@gmail.com)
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
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * This is the OpenAL backend for the Quake II Soundsystem. Most of these
 * functions were optained from the Q2Pro project, and some are from zeq2.
 * We adapted them to work with Yamagi Quake II. The OpenAL backend is
 * split into two layers. This is the upper layer, doing the actual work.
 * The lower layer implements the interface between Q2 and the OpenAL
 * implementation. This backend is overmuch complicated due to the
 * restrictions of the frontend.
 *
 * =======================================================================
 */

/*
 * Makroncast - aica_dc.c
 *
 * [Native Makroncast Module]
 *
 * Sega Dreamcast sound driver on KOS snd_sfx_* (no ALDC, no libAL).
 * Drop-in replacement for AL/al_dc.c + AL/al_shared.c selected at link
 * time with SND_BACKEND=aica (see objs_dreamcast.mk):
 *
 *   - Short SFX upload/playback through KOS snd_sfx_load_raw_buf /
 *     snd_sfx_play_ex (static AICA buffers, formats identical to the
 *     ALDC path: mono Yamaha ADPCM 4-bit, mono/stereo PCM8/16).
 *   - Music, cinematics and long ADPCM (>65534 samples) keep using the
 *     proven KOS snd_stream pool (kos_stream.c + sfx_stream.c), shared
 *     verbatim with the ALDC build.
 *
 * The engine (client/sound/sound.c, local.h) keeps talking to the same
 * AL_* API under USE_OPENAL, so no frontend changes are needed. The
 * per-frame attenuation that OpenAL did in hardware is done here in
 * software (vol/pan recomputed per frame, pushed with AICA_CH_CMD_UPDATE
 * only when changed, mirroring the SFXStream voice logic).
 */

#include <kos.h>
#include <dc/sound/sound.h>
#include <dc/sound/sfxmgr.h>
/* NOTE: <dc/sound/aica_comm.h> is deliberately NOT included: it typedefs
 * uint8 as unsigned long, conflicting with the engine's shared.h. The
 * UPDATE packet below replicates its layout (verified against KOS). */

#include "../../../client/header/client.h"
#include "../../../client/sound/header/local.h"
#include "../../hal_sound.h"
#include "../../hal_ram.h"
#include "../kos_stream.h"

extern void Music_Stream(void);

/* Shared OpenAL-compat state (declared in local.h / al_common.h). */
int active_buffers;
int al_music_queued = 0;

/* Newborn-voice reap grace (ms). snd_sfx_play_ex on AICA is async: right
 * after the call the channel may still read idle until the hardware
 * start takes effect. The per-frame update runs right after issue at
 * high framerates, so reaping on the first idle read murders sounds
 * milliseconds after they start (rapid-fire stutter). Kept identical
 * to the ALDC grace in AL/al_dc.c. */
#define AICA_REAP_GRACE_MS 100

/* Buffer tracker: static SPU bytes per uploaded sfx (for soundinfo /
 * metrics, same role as al_buftrack in AL/al_shared.c). */
#define AICA_MAX_BUFTRACK 512
static struct { unsigned int hnd; size_t size; sfx_t *sfx; } aica_buftrack[AICA_MAX_BUFTRACK];
static int aica_buftrack_count;

static int aica_initialized = false;
static int s_framecount;

/* Engine channel -> AICA channel map (-1 when idle). ch->srcnum mirrors
 * the left AICA channel for debugging, like the ALDC build.
 *
 * Static voices own pinned AICA channels reserved once with
 * snd_sfx_chn_alloc() in SND_Init (1:1 like the ALDC sources), so engine
 * channels can never steal each other's voice mid-play and stream
 * channels (music/longs, same reservation API) are never collided with.
 * Stereo statics are the exception: KOS needs an adjacent pair, so they
 * use auto-allocate like the KOS examples (practically no stereo SFX in
 * the game data; the ADPCM path is mono-only). */
static int aica_fixed[MAX_CHANNELS];
static int aica_voice_chn[MAX_CHANNELS];
static uint8_t aica_voice_stereo[MAX_CHANNELS];
static int aica_last_vol[MAX_CHANNELS];
static int aica_last_pan[MAX_CHANNELS];

/* ----------------------------------------------------------------- */
/* Buffer tracking                                                     */
/* ----------------------------------------------------------------- */

static void aica_track_add(unsigned int hnd, size_t size, sfx_t *sfx)
{
	if (aica_buftrack_count < AICA_MAX_BUFTRACK) {
		aica_buftrack[aica_buftrack_count].hnd = hnd;
		aica_buftrack[aica_buftrack_count].size = size;
		aica_buftrack[aica_buftrack_count].sfx = sfx;
		aica_buftrack_count++;
	}
}

static void aica_track_remove(unsigned int hnd)
{
	int i;

	for (i = 0; i < aica_buftrack_count; i++) {
		if (aica_buftrack[i].hnd == hnd) {
			aica_buftrack[i] = aica_buftrack[--aica_buftrack_count];
			return;
		}
	}
}

static size_t aica_track_total(void)
{
	size_t total = 0;
	int i;

	for (i = 0; i < aica_buftrack_count; i++)
		total += aica_buftrack[i].size;

	return total;
}

void AL_TrackBuffer(unsigned int buf, size_t size)
{
	aica_track_add(buf, size, NULL);
}

void AL_RemoveBuffer(unsigned int buf)
{
	aica_track_remove(buf);
}

size_t AL_GetTotalBytes(void)
{
	return aica_track_total();
}

/* ----------------------------------------------------------------- */
/* Upload (static AICA buffers)                                        */
/* ----------------------------------------------------------------- */

/* KOS snd_sfx_load_raw_buf takes planar data (all left, then all right)
 * while Quake SFX are interleaved. Mono passes through untouched. */
static byte *AICA_MakePlanar(const byte *data, int samples, int width)
{
	size_t total;
	byte *out;
	const short *in16;
	const byte *in8;
	short *l16;
	short *r16;
	byte *l8;
	byte *r8;
	int i;

	total = (size_t)samples * (size_t)width * 2u;
	out = (byte *)Z_TagMalloc(total, TAG_SOUND);

	if (!out)
		return NULL;

	if (width == 2) {
		in16 = (const short *)data;
		l16 = (short *)out;
		r16 = (short *)(out + (size_t)samples * 2u);
		for (i = 0; i < samples; i++) {
			l16[i] = in16[i * 2];
			r16[i] = in16[i * 2 + 1];
		}
	} else {
		in8 = data;
		l8 = out;
		r8 = out + (size_t)samples;
		for (i = 0; i < samples; i++) {
			l8[i] = in8[i * 2];
			r8[i] = in8[i * 2 + 1];
		}
	}

	return out;
}

/* Evict the oldest tracked static buffer that is not currently
 * playing, freeing its SPU RAM for a retry. Track order is load
 * order (removals swap the tail in), a serviceable LRU approximation.
 * Only on the SRAM-full path: cold one-shots give way to loops and
 * newer sounds instead of those diverting to the 3 stream voices
 * and stealing them from each other (audible stutter). */
static qboolean
AICA_EvictOldestStatic(sfx_t *except)
{
	int i, c;

	for (i = 0; i < aica_buftrack_count; i++)
	{
		sfx_t *cand = aica_buftrack[i].sfx;
		sfxcache_t *csc;

		if (!cand || cand == except)
			continue;

		if (cand->persistent)
			continue;

		csc = cand->cache;
		if (!csc || csc->is_stream)
			continue;
		if ((unsigned int)(uintptr_t)csc->bufnum != aica_buftrack[i].hnd)
			continue;

		for (c = 0; c < s_numchannels; c++)
		{
			if (channels[c].sfx == cand &&
			    (channels[c].autosound ||
			     channels[c].end > paintedtime))
				break;
		}
		if (c < s_numchannels)
			continue;   /* currently playing */

		snd_sfx_unload((sfxhnd_t)(uintptr_t)aica_buftrack[i].hnd);
		aica_track_remove(aica_buftrack[i].hnd);
		active_buffers--;
		Z_Free(csc);
		cand->cache = NULL;
		return true;
	}

	return false;
}

/* Manual static upload bypassing KOS snd_sfx_load_raw_buf: that
 * function stages through an aligned_alloc(size) RAM tmp that fails
 * whenever the zone's largest hole is below the sound size (zone is
 * near-full during gameplay), even with most of the SPU free. Here
 * we snd_mem_malloc the SPU block and spu_memload_sq straight from
 * the caller's RAM buffer -- no tmp. The effect struct layout mirrors
 * snd_sfxmgr.c's private snd_effect_t as of this KOS version
 * (locl,locr,len,rate,used,fmt,stereo,list); it is deliberately NOT
 * linked into KOS's effect list (le_prev self-sink makes the
 * LIST_REMOVE in snd_sfx_unload a no-op write into itself), and the
 * trailing free() in unload resolves to ramcast (__wrap_free, verified
 * in the final ELF), matching the Z_TagMalloc allocation. */
typedef struct {
	uint32_t locl, locr, len, rate, used, fmt;
	uint16_t stereo;
	uint16_t pad;
	void *le_next;
	void **le_prev;
} aica_fake_effect_t;

static sfxcache_t *
AICA_UploadDirect(sfx_t *s, wavinfo_t *s_info, const byte *data,
	short volume, size_t spu_size,
	int begin_length, int end_length,
	int attack_length, int fade_length)
{
	aica_fake_effect_t *eff;
	sfxcache_t *sc;
	uint32_t locl;

	locl = snd_mem_malloc(spu_size);
	while (!locl && AICA_EvictOldestStatic(s))
		locl = snd_mem_malloc(spu_size);
	if (!locl)
		return NULL;

	spu_memload_sq(locl, data, spu_size);

	eff = (aica_fake_effect_t *)Z_TagMalloc(sizeof(*eff), TAG_SOUND);
	if (!eff)
	{
		snd_mem_free(locl);
		return NULL;
	}

	memset(eff, 0, sizeof(*eff));
	eff->locl = locl;
	eff->len = (uint32_t)s_info->samples;
	eff->rate = (uint32_t)s_info->rate;
	eff->fmt = 2;	/* AICA_SM_ADPCM */
	eff->stereo = 0;
	eff->le_prev = &eff->le_next;

	sc = s->cache = Z_TagMalloc(sizeof(*sc), TAG_SOUND);
	if (!sc)
	{
		snd_sfx_unload((sfxhnd_t)(uintptr_t)eff);
		return NULL;
	}

	sc->length = (int)(((uint64_t)(s_info->samples / s_info->channels) * 1000) /
		(uint64_t)s_info->rate);
	sc->loopstart = s_info->loopstart;
	sc->width = 2;
	sc->size = (int)spu_size;
	sc->format = s_info->format;
	sc->bufnum = (int)(intptr_t)eff;
	sc->stereo = 0;
	sc->is_stream = 0;
	sc->volume = volume;
	sc->begin = begin_length * 1000 / s_info->rate;
	sc->end = end_length * 1000 / s_info->rate;
	sc->fade = fade_length * 1000 / s_info->rate;
	sc->attack = attack_length * 1000 / s_info->rate;

	active_buffers++;
	aica_track_add((unsigned int)(uintptr_t)eff, spu_size, s);

	return sc;
}

sfxcache_t *
AL_UploadSfx(sfx_t *s, wavinfo_t *s_info, byte *data, short volume,
	     int begin_length, int end_length,
	     int attack_length, int fade_length)
{
	sfxcache_t *sc;
	sfxhnd_t hnd = SFXHND_INVALID;
	size_t spu_size = 0;
	byte *planar = NULL;
	const byte *src = data;
	int load_bits;
	int load_chans;

	if (!s || !s_info || !data)
		return NULL;

	if (s_info->samples <= 0 || s_info->samples > 65534)
		return NULL;

	if (s_info->channels < 1 || s_info->channels > 2)
		return NULL;

	if (s_info->format == ADPCM_FORMAT) {
		/* Native 4-bit Yamaha ADPCM: the AICA decodes in hardware.
		 * Mono only, like the ALDC upload path (which forced
		 * AL_FORMAT_MONO_YAMAHA_ADPCM_ALDC regardless of channels).
		 * Quarter the SPU RAM of a decoded 16-bit upload. */
		if (s_info->channels != 1)
			return NULL;

		spu_size = (size_t)s_info->samples >> 1;

		if (!spu_size)
			return NULL;

		src = data;
		load_bits = 4;
		load_chans = 1;

		/* Direct-to-SRAM first: no staging tmp, so no zone-hole
		 * dependency. KOS load below remains as fallback. */
		sc = AICA_UploadDirect(s, s_info, data, volume, spu_size,
			begin_length, end_length, attack_length, fade_length);
		if (sc)
			return sc;
	} else {
		if (s_info->width != 1 && s_info->width != 2)
			return NULL;

		spu_size = (size_t)s_info->samples * (size_t)s_info->width;

		if (!spu_size)
			return NULL;

		if (s_info->channels == 2) {
			/* s_info->samples counts interleaved values (frames*ch). */
			planar = AICA_MakePlanar(data, s_info->samples / 2,
				s_info->width);

			if (!planar)
				return NULL;

			src = planar;
		}

		load_bits = s_info->width * 8;
		load_chans = s_info->channels;
	}

	hnd = snd_sfx_load_raw_buf((char *)src, spu_size,
				   (uint32_t)s_info->rate,
				   (uint16_t)load_bits, (uint16_t)load_chans);
	if (hnd == SFXHND_INVALID)
	{
		/* Distinguish SPU-full from KOS's internal RAM tmp failing:
		 * evict only while the largest SPU hole is too small. If
		 * the hole already fits and the load still failed, the
		 * failure is the RAM staging buffer inside KOS -- evicting
		 * more buffers cannot help and just destroys the cache. */
		size_t need = spu_size / (size_t)load_chans;

		while (snd_mem_available() < need && AICA_EvictOldestStatic(s))
			;
		if (snd_mem_available() >= need)
		{
			hnd = snd_sfx_load_raw_buf((char *)src, spu_size,
						   (uint32_t)s_info->rate,
						   (uint16_t)load_bits,
						   (uint16_t)load_chans);
		}
	}

	if (planar)
		Z_Free(planar);

	if (hnd == SFXHND_INVALID)
	{
		/* KOS load failed (its RAM staging alloc is the usual
		 * suspect: zone's largest hole sits below the sound size
		 * all gameplay long). Bypass it: direct SPU upload needs
		 * no staging buffer at all. */
		if (s_info->format == ADPCM_FORMAT && s_info->channels == 1)
		{
			sc = AICA_UploadDirect(s, s_info, data, volume, spu_size,
				begin_length, end_length, attack_length,
				fade_length);
			if (sc)
				return sc;
		}

		/* Last resort: stream pool (3 voices) instead of silence. */
		if (s_info->format == ADPCM_FORMAT)
		{
			sc = SFXStream_Load(s, s_info, data, volume);
			if (sc)
				return sc;
		}
		Com_DPrintf("AL_UploadSfx: snd_sfx_load_raw_buf failed for %s (%u bytes)\n",
			s->name, (unsigned)spu_size);
		return NULL;
	}

	sc = s->cache = Z_TagMalloc(sizeof(*sc), TAG_SOUND);
	if (!sc)
	{
		snd_sfx_unload(hnd);
		return NULL;
	}
	sc->length = (int)(((uint64_t)(s_info->samples / s_info->channels) * 1000) /
		(uint64_t)s_info->rate);
	sc->loopstart = s_info->loopstart;
	sc->width = (s_info->format == ADPCM_FORMAT) ? 2 : s_info->width;
	sc->size = (int)spu_size;
	sc->format = s_info->format;
	sc->bufnum = (int)(intptr_t)hnd;
	sc->stereo = s_info->channels - 1;
	sc->is_stream = 0;
	sc->volume = volume;
	sc->begin = begin_length * 1000 / s_info->rate;
	sc->end = end_length * 1000 / s_info->rate;
	sc->fade = fade_length * 1000 / s_info->rate;
	sc->attack = attack_length * 1000 / s_info->rate;

	active_buffers++;
	aica_track_add((unsigned int)(uintptr_t)hnd, spu_size, s);

	return sc;
}

void
AL_DeleteSfx(sfx_t *s)
{
	sfxcache_t *sc;
	sfxhnd_t hnd;

	sc = s->cache;

	if (!sc)
		return;

	if (sc->is_stream) {
		/* DC long-SFX: no static buffer was ever created. Release the
		 * arena slot and stop any voice on it.
		 * The Zone cache itself is freed by the caller. */
		SFXStream_FreeSfx(s);
		return;
	}

	hnd = (sfxhnd_t)(uintptr_t)(intptr_t)sc->bufnum;
	aica_track_remove((unsigned int)(uintptr_t)hnd);
	snd_sfx_unload(hnd);
	active_buffers--;
}

/* ----------------------------------------------------------------- */
/* Spatialization (software attenuation, Quake linear model)            */
/* ----------------------------------------------------------------- */

static void AICA_ComputeVolPan(channel_t *ch, float base, int *vol_out, int *pan_out)
{
	float volf = base;
	vec3_t origin;
	vec3_t dir;
	vec_t dist;
	vec_t atten;
	vec_t side;
	int pan = 128;

	if ((ch->entnum == -1) || (ch->entnum == cl.playernum + 1) || !ch->dist_mult) {
		if (volf > 1.0f)
			volf = 1.0f;
		if (volf < 0.0f)
			volf = 0.0f;
		*vol_out = (int)(volf * 255.0f);
		*pan_out = 128;
		return;
	}

	if (ch->fixed_origin)
		VectorCopy(ch->origin, origin);
	else
		GetEntitySoundOrigin(ch->entnum, listener_origin, origin);

	VectorSubtract(origin, listener_origin, dir);
	dist = VectorLength(dir);

	if (dist <= 1.0f || !ch->dist_mult)
		atten = 1.0f;
	else {
		atten = 1.0f - (dist - 1.0f) * ch->dist_mult;
		if (atten < 0.0f)
			atten = 0.0f;
		if (atten > 1.0f)
			atten = 1.0f;
	}

	volf *= atten;

	if (volf > 1.0f)
		volf = 1.0f;
	if (volf < 0.0f)
		volf = 0.0f;

	if (dist > 0.001f) {
		side = DotProduct(dir, listener_right) / dist;
		if (side > 1.0f)
			side = 1.0f;
		if (side < -1.0f)
			side = -1.0f;
		pan = (int)(128.0f + side * 127.0f);
		if (pan < 0)
			pan = 0;
		if (pan > 255)
			pan = 255;
	}

	*vol_out = (int)(volf * 255.0f);
	*pan_out = pan;
}

/* Push vol/pan to a live AICA voice (UPDATE command, handled by the ARM
 * driver; same mechanism snd_stream_volume/pan use). Stereo voices drive
 * the channel pair, wrapped in stop/start like snd_stream_pan.
 *
 * Packet layout replicates KOS aica_cmd_t (size, cmd, timestamp, cmd_id,
 * misc[4]) + aica_channel_t (16 dwords) = 24 dwords total. */
#define AICA_PKT_CMD_CHAN 2
#define AICA_PKT_CH_UPDATE 0x00000003
#define AICA_PKT_UPDATE_VOL 0x00002000
#define AICA_PKT_UPDATE_PAN 0x00004000
#define AICA_PKT_DWORDS 24

typedef struct {
	uint32_t size;
	uint32_t cmd;
	uint32_t timestamp;
	uint32_t cmd_id;
	uint32_t misc[4];
	uint32_t ch_cmd;
	uint32_t ch_base;
	uint32_t ch_type;
	uint32_t ch_length;
	uint32_t ch_loop;
	uint32_t ch_loopstart;
	uint32_t ch_loopend;
	uint32_t ch_freq;
	uint32_t ch_vol;
	uint32_t ch_pan;
	uint32_t ch_pos;
	uint32_t ch_pad[5];
} aica_update_pkt_t;

typedef char aica_pkt_check[(sizeof(aica_update_pkt_t) == AICA_PKT_DWORDS * 4) ? 1 : -1];

static void AICA_SendUpdate(int achn, int stereo, int vol, int pan)
{
	aica_update_pkt_t pkt;

	Mem_Zero(&pkt, sizeof(pkt));

	if (stereo)
		snd_sh4_to_aica_stop();

	pkt.size = AICA_PKT_DWORDS;
	pkt.cmd = AICA_PKT_CMD_CHAN;
	pkt.timestamp = 0;
	pkt.cmd_id = (uint32_t)achn;
	pkt.ch_cmd = AICA_PKT_CH_UPDATE | AICA_PKT_UPDATE_VOL | AICA_PKT_UPDATE_PAN;
	pkt.ch_vol = (uint32_t)vol;
	pkt.ch_pan = (uint32_t)pan;
	snd_sh4_to_aica(&pkt, pkt.size);

	if (stereo) {
		pkt.cmd_id = (uint32_t)(achn + 1);
		snd_sh4_to_aica(&pkt, pkt.size);
		snd_sh4_to_aica_start();
	}
}

static void AICA_RefreshVoice(int ch_idx, channel_t *ch)
{
	float vol = ch->oal_vol;
	int vol255;
	int pan;
	int achn;

	if (vol > 1.0f)
		vol = 1.0f;

	if (ch_idx < 0 || ch_idx >= MAX_CHANNELS)
		return;

	achn = aica_voice_chn[ch_idx];

	if (achn < 0)
		return;

	AICA_ComputeVolPan(ch, vol, &vol255, &pan);

	if (vol255 == aica_last_vol[ch_idx] && pan == aica_last_pan[ch_idx])
		return;

	AICA_SendUpdate(achn, (ch->sfx && ch->sfx->cache) ? ch->sfx->cache->stereo : 0,
			vol255, pan);
	aica_last_vol[ch_idx] = vol255;
	aica_last_pan[ch_idx] = pan;
}

/* ----------------------------------------------------------------- */
/* SFX playback (native AICA)                                          */
/* ----------------------------------------------------------------- */

void AL_StopChannel(channel_t *ch)
{
	int ch_idx = (int)(ch - channels);
	int achn;

	if (ch_idx < 0 || ch_idx >= MAX_CHANNELS) {
		Mem_Zero(ch, sizeof(*ch));
		return;
	}

	if (ch->sfx && ch->sfx->cache && ch->sfx->cache->is_stream) {
		SFXStream_ReleaseChannel(ch_idx);
		Mem_Zero(ch, sizeof(*ch));
		aica_voice_chn[ch_idx] = -1;
		aica_last_vol[ch_idx] = -1;
		aica_last_pan[ch_idx] = -1;
		return;
	}

	achn = aica_voice_chn[ch_idx];

	if (achn >= 0) {
		snd_sfx_stop(achn);
		if (ch->sfx && ch->sfx->cache && ch->sfx->cache->stereo)
			snd_sfx_stop(achn + 1);
	}

	aica_voice_chn[ch_idx] = -1;
	aica_voice_stereo[ch_idx] = 0;
	aica_last_vol[ch_idx] = -1;
	aica_last_pan[ch_idx] = -1;
	Mem_Zero(ch, sizeof(*ch));
}

void AL_PlayChannel(channel_t *ch)
{
	sfxcache_t *sc;
	sfxhnd_t hnd;
	float vol;
	int vol255;
	int pan;
	int ch_idx;
	int aica_chn;
	sfx_play_data_t pd;

	if (s_show->value > 1)
		Com_Printf("%s: %s\n", __func__, ch->sfx->name);

	vol = ch->oal_vol;

	if (vol > 1.0f)
		vol = 1.0f;

	sc = ch->sfx->cache;

	if (!sc)
		return;

	/* Long ADPCM plays through the KOS stream pool, not a static voice. */
	if (sc->is_stream) {
		SFXStream_Play(ch);
		return;
	}

	if (!sc->bufnum)
		return;

	ch_idx = (int)(ch - channels);

	if (ch_idx < 0 || ch_idx >= MAX_CHANNELS)
		return;

	AICA_ComputeVolPan(ch, vol, &vol255, &pan);
	hnd = (sfxhnd_t)(uintptr_t)(intptr_t)sc->bufnum;

	Mem_Zero(&pd, sizeof(pd));
	/* Pinned voice (mono): deterministic 1:1, never steals or collides.
	 * Stereo needs an adjacent pair: fall back to KOS auto-allocate. */
	if (sc->stereo) {
		pd.chn = -1;
	} else {
		if (aica_fixed[ch_idx] < 0) {
			AL_StopChannel(ch);
			return;
		}
		pd.chn = aica_fixed[ch_idx];
	}
	pd.idx = hnd;
	pd.vol = vol255;
	pd.pan = pan;
	pd.loop = ch->autosound ? 1 : 0;
	pd.freq = 0; /* sample rate, pitch fixed at 1.0 */
	pd.loopstart = 0;
	pd.loopend = 0;

	aica_chn = snd_sfx_play_ex(&pd);

	if (aica_chn < 0) {
		AL_StopChannel(ch);
		return;
	}

	ch->srcnum = aica_chn;
	aica_voice_chn[ch_idx] = aica_chn;
	aica_voice_stereo[ch_idx] = sc->stereo ? 1 : 0;
	aica_last_vol[ch_idx] = vol255;
	aica_last_pan[ch_idx] = pan;
}

static channel_t *
AICA_FindLoopingSound(int entnum, sfx_t *sfx)
{
	int i;
	channel_t *ch;

	ch = channels;

	for (i = 0; i < s_numchannels; i++, ch++) {
		if (!ch->sfx)
			continue;

		if (!ch->autosound)
			continue;

		if (ch->entnum != entnum)
			continue;

		if (ch->sfx != sfx)
			continue;

		return ch;
	}

	return NULL;
}

static void
AICA_AddLoopSounds(void)
{
	int i;
	int sounds[MAX_EDICTS];
	int num;
	entity_state_t *ent;
	channel_t *ch;
	sfx_t *sfx;
	sfxcache_t *sc;

	if ((cls.state != ca_active) || (cl_paused->value && cl_audiopaused->value) || !s_ambient->value)
		return;

	Mem_Zero(&sounds, sizeof(int) * MAX_EDICTS);
	S_BuildSoundList(sounds);

	for (i = 0; i < cl.frame.num_entities && i < MAX_EDICTS; i++) {
		if (!sounds[i])
			continue;

		sfx = cl.sound_precache[sounds[i]];

		if (!sfx)
			continue;

		sc = sfx->cache;

		if (!sc)
		{
			/* Lazy load: registration no longer preloads into SPU
			 * RAM (2 MB fills before the ambient set is reached);
			 * upload on the first frame the loop is audible. */
			sc = S_LoadSound(sfx);
			if (!sc)
				continue;
		}

		num = (cl.frame.parse_entities + i) & (MAX_PARSE_ENTITIES - 1);
		ent = &cl_parse_entities[num];

		ch = AICA_FindLoopingSound(ent->number, sfx);

		if (ch) {
			ch->autoframe = s_framecount;
			ch->end = paintedtime + sc->length;
			continue;
		}

		ch = S_PickChannel(0, 0);

		if (!ch)
			continue;

		ch->autosound = true;
		ch->autoframe = s_framecount;
		ch->sfx = sfx;
		ch->entnum = ent->number;
		ch->master_vol = 1;
		ch->dist_mult = SOUND_LOOPATTENUATE;
		ch->end = paintedtime + sc->length;
		ch->oal_vol = s_volume->value;

		AL_PlayChannel(ch);
	}
}

static void
AICA_IssuePlaysounds(void)
{
	playsound_t *ps;

	while (1) {
		ps = s_pendingplays.next;

		if (ps == &s_pendingplays)
			break;

		if (ps->begin > paintedtime)
			break;

		S_IssuePlaysound(ps);
	}
}

static void
AICA_PrintChannel(const channel_t *ch)
{
	const char *name = ch->sfx->name;
	char adpcm[128];

	/* The resident data usually comes from the pre-cooked .adpcm
	 * twin, while the channel keeps the requested .wav name. */
	if (ch->sfx->cache && ch->sfx->cache->format == ADPCM_FORMAT) {
		COM_StripExtension(ch->sfx->name, adpcm);
		Q_strlcat(adpcm, ".adpcm", sizeof(adpcm));
		name = adpcm;
	}

	Com_Printf("%3i %s\n", ch->master_vol, name);
}

void AL_Platform_Update(void)
{
	int i;
	channel_t *ch;
	int achn;
	qboolean playing;

	if (!aica_initialized)
		return;

	paintedtime = cls.realtime;

	/* update spatialization for dynamic sounds */
	Metrics_Begin("S_Voices");
	ch = channels;

	for (i = 0; i < s_numchannels; i++, ch++) {
		if (!ch->sfx)
			continue;

		if (s_show->value)
			AICA_PrintChannel(ch);

		if (ch->sfx->cache && ch->sfx->cache->is_stream) {
			/* Stream voices age out on their own clock and carry
			 * their own spatialization; no static voice was started. */
			if (ch->autosound && ch->autoframe != s_framecount) {
				AL_StopChannel(ch);
				continue;
			}

			if (SFXStream_ChannelDone(i)) {
				AL_StopChannel(ch);
				continue;
			}

			continue;
		} else if (ch->autosound) {
			/* autosounds are regenerated fresh each frame */
			if (ch->autoframe != s_framecount) {
				AL_StopChannel(ch);
				continue;
			}
		} else {
			achn = (i < MAX_CHANNELS) ? aica_voice_chn[i] : -1;
			playing = (achn >= 0 && snd_is_playing((unsigned int)achn)) ? true : false;

			if (!playing) {
				/* Never reap a newborn voice: right after play the
				 * channel may still read idle until the hardware
				 * start takes effect. A persistently dead voice
				 * stays idle and is reaped once the grace expires.
				 * An idle read while end is still in the future
				 * means the driver lost a live voice: leave it
				 * alone, the channel is reused once end passes. */
				if (paintedtime - ch->start_time > AICA_REAP_GRACE_MS &&
				    paintedtime >= ch->end) {
					AL_StopChannel(ch);
					continue;
				}
			}
		}

		AICA_RefreshVoice(i, ch);
	}
	Metrics_End();   /* S_Voices */

	s_framecount++;

	/* add loopsounds */
	Metrics_Begin("S_Loops");
	AICA_AddLoopSounds();
	Metrics_End();   /* S_Loops */

	/* add music */
	Metrics_Begin("S_Music");
	Music_Stream();

	/* refill the KOS streaming buffer (music / cinematics) */
	KOS_Stream_Poll();
	Metrics_End();   /* S_Music */

	/* refill long-SFX stream voices, age out finished one-shots */
	Metrics_Begin("S_SfxStream");
	SFXStream_Update();
	Metrics_End();   /* S_SfxStream */

	/* start any pending playsounds */
	Metrics_Begin("S_Issue");
	AICA_IssuePlaysounds();
	Metrics_End();   /* S_Issue */
}

void AL_Underwater(void)
{
}

void AL_Overwater(void)
{
}

void AL_UnqueueRawSamples(void)
{
	/* raw samples are drained by the KOS stream callback */
}

void AL_StopAllChannels(void)
{
	int i;

	if (!aica_initialized)
		return;

	for (i = 0; i < MAX_CHANNELS; i++) {
		if (aica_voice_chn[i] >= 0) {
			snd_sfx_stop(aica_voice_chn[i]);
			if (aica_voice_stereo[i])
				snd_sfx_stop(aica_voice_chn[i] + 1);
			aica_voice_chn[i] = -1;
			aica_voice_stereo[i] = 0;
			aica_last_vol[i] = -1;
			aica_last_pan[i] = -1;
		}
	}

	for (i = 0; i < MAX_CHANNELS; i++)
		SFXStream_ReleaseChannel(i);
}

void AL_SoundInfo(void)
{
	Com_Printf("Native AICA driver (KOS snd_sfx, no ALDC)\n");
	Com_Printf("Initialized: %s\n", aica_initialized ? "yes" : "no");
	Com_Printf("SPU largest free block: %u bytes\n",
		   (unsigned int)snd_mem_available());
}

/* ----------------------------------------------------------------- */
/* Bridge (SND_*)                                                      */
/* ----------------------------------------------------------------- */

qboolean SND_Init(snd_info_t *info)
{
	int i;
	int fixed = 0;

	if (aica_initialized)
		return true;

	Com_Printf("Snd_AICA_DC: Initializing native AICA...\n");

	snd_init();

	/* Music and cinematic audio stream through KOS snd_stream (gapless),
	 * same as the ALDC build: no static voices are used for them. */
	if (KOS_Stream_Init() != 0)
		Com_Printf("Snd_AICA_DC: Failed to init KOS streaming.\n");

	/* Long-SFX voices share the KOS stream pool (music owns one of the
	 * SND_STREAM_MAX handles); failure only means longs stay silent. */
	SFXStream_Init();

	for (i = 0; i < MAX_CHANNELS; i++) {
		aica_fixed[i] = -1;
		aica_voice_chn[i] = -1;
		aica_voice_stereo[i] = 0;
		aica_last_vol[i] = -1;
		aica_last_pan[i] = -1;
	}

	/* Pin one AICA channel per engine channel through the shared
	 * reservation API, so static voices and stream channels can never
	 * overlap. Mirrors the ALDC alGenSources loop (fewer engine channels
	 * if the AICA is out of voices). */
	for (i = 0; i < MAX_CHANNELS; i++) {
		aica_fixed[i] = snd_sfx_chn_alloc();

		if (aica_fixed[i] < 0) {
			/* Expected: the KOS stream pool (music + longs) holds
			 * the rest of the AICA channels, so pinning stops here. */
			Com_Printf("Snd_AICA_DC: static pool filled at %d voices (%d AICA channels held by streams).\n",
				   i, MAX_CHANNELS - i);
			break;
		}

		fixed++;
	}

	if (fixed == 0) {
		Com_Printf("Snd_AICA_DC: Could not allocate any static voice.\n");
		SFXStream_Shutdown();
		KOS_Stream_Shutdown();
		return false;
	}

	s_numchannels = fixed;

	info->speed = s_khz->value * 1000;
	info->channels = 2;
	info->samples = 1024;
	info->submission_chunk = 512;
	info->hardware_managed = true;

	aica_initialized = true;
	Com_Printf("Snd_AICA_DC: %d/%d static voices ready.\n", fixed, MAX_CHANNELS);
	return true;
}

void SND_Shutdown(void)
{
	int i;

	if (!aica_initialized)
		return;

	for (i = 0; i < MAX_CHANNELS; i++) {
		if (aica_voice_chn[i] >= 0) {
			snd_sfx_stop(aica_voice_chn[i]);
			if (aica_voice_stereo[i])
				snd_sfx_stop(aica_voice_chn[i] + 1);
			aica_voice_chn[i] = -1;
			aica_voice_stereo[i] = 0;
		}
	}

	for (i = 0; i < MAX_CHANNELS; i++)
		SFXStream_ReleaseChannel(i);

	for (i = 0; i < MAX_CHANNELS; i++) {
		if (aica_fixed[i] >= 0) {
			snd_sfx_chn_free(aica_fixed[i]);
			aica_fixed[i] = -1;
		}
	}

	SFXStream_Shutdown();
	KOS_Stream_Shutdown();

	aica_initialized = false;
}

int SND_GetSamples(void)
{
	return 0;
}

void SND_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume)
{
	KOS_Stream_RawSamples(samples, rate, width, channels, data, volume);
}

void SND_Update(void)
{
	AL_Platform_Update();
}

void SND_Paint(void *buffer, int samples)
{
	(void)buffer;
	(void)samples;
}

void SND_Submit(void)
{
}
