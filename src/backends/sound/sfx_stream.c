/*
 * Makroncast - sfx_stream.c
 *
 * Long-SFX streaming pool for Dreamcast.
 *
 * The AICA plays at most 65534 samples per static buffer, so ADPCM sounds
 * longer than ~5.9s @11025Hz mono cannot be uploaded with alBufferData
 * ("Too many samples in buffer"). Instead of dropping them, they are kept
 * resident in 4-bit form in per-slot Hunk blocks (allocated on demand and
 * reclaimed whole on map change) and played through a small pool of KOS
 * snd_stream voices.
 * Each voice streams the raw 4-bit data straight to the AICA via the
 * snd_stream direct callback + snd_stream_start_adpcm(), so the hardware
 * ADPCM decoder plays it (same path as HW music; no SH-4 decode, 4x less
 * SPU ring traffic than PCM16).
 *
 * Design notes:
 * - On-demand per map: S_EndRegistration only registers this map's sounds,
 *   so the arena holds a handful of longs (typically 100-300KB), not all 18
 *   over-limit sounds in the game (0.80MB total).
 * - Lazy eviction: slots are first-fit with coalescing; when full, the LRU
 *   non-playing one-shot is evicted (its cache cleared, reloads on demand).
 *   Active loop voices are never evicted.
 * - Pool size 3: SND_STREAM_MAX is 4 and music owns one handle. If more longs
 *   overlap, the oldest non-loop voice is stolen; loops never steal from
 *   loops (extra loops stay silent until a voice frees — stealing loops
 *   ping-pongs every frame), one-shots may force-steal a loop last.
 * - Volume/distance attenuation is applied per frame in software; pan is
 *   centered (mono). Pitch is fixed at 1.0.
 */

#include "../../client/header/client.h"
#include "../../client/sound/header/local.h"

#ifdef PLATFORM_DC
#include <kos.h>
#include <dc/sound/stream.h>
#include "../../common/header/memory.h"
#include "../hal_ram.h"

/* Divert threshold: AICA per-buffer sample limit (see ALdc buffer.c). */
#define SFXSTREAM_MAX_SAMPLES 65534

/* Per-map resident slots for long ADPCM data (4-bit, 11025Hz mono).
 * Each slot owns its own hunk block sized to the actual ADPCM payload,
 * allocated only when that long sound is registered (instead of a fixed
 * 256KB arena on every map with any stream). Worst mapbudget stream set
 * is 229KB / 4 slots; 12 slot descriptors keep the old eviction policy. */
#define SFXSTREAM_ARENA_SLOTS 12
#define SFXSTREAM_HUNK_MARGIN (32 * 1024)

/* Stream voices (music owns the 4th KOS stream handle). */
#define SFXSTREAM_VOICES 3

/* Per-voice SPU ring: 8KB of 4-bit ADPCM mono ~= 1.49s @11025Hz.
 * Max refill request is half the ring (4KB), which sizes the copy scratch. */
#define SFXSTREAM_BUF_BYTES (8 * 1024)
#define SFXSTREAM_SCRATCH_BYTES (SFXSTREAM_BUF_BYTES / 2)

typedef struct {
	byte *data;		/* hunk block backing this slot, NULL if none */
	int cap;		/* allocated capacity (32-byte aligned) */
	int size;		/* ADPCM bytes of the current sound */
	sfx_t *sfx;		/* owner, NULL when free */
	unsigned int touched;	/* LRU clock */
	qboolean used;
} sfxslot_t;

typedef struct {
	qboolean active;
	sfx_t *sfx;
	int ch_idx;		/* channels[] index, -1 when unassigned */
	const byte *data;	/* resident ADPCM inside the arena */
	int total_bytes;	/* resident ADPCM bytes (2 samples per byte) */
	int pos;		/* ADPCM bytes consumed */
	qboolean loop;
	unsigned char priority;	/* channel tier: protects voice/FX one-shots */
	float vol;		/* base 0..1 (oal_vol at play time) */
	int last_vol;
	int last_pan;
	unsigned int start_ms;
	unsigned int end_ms;
	snd_stream_hnd_t hnd;
	byte scratch[SFXSTREAM_SCRATCH_BYTES] MEM_ALIGNAS_SIZE(32);
} sfxvoice_t;

static sfxslot_t sfx_slots[SFXSTREAM_ARENA_SLOTS];
static unsigned int sfx_clock = 0;
static sfxvoice_t sfx_voices[SFXSTREAM_VOICES];
static qboolean sfx_stream_ready = false;

static unsigned int sfx_now(void)
{
	return (unsigned int)cls.realtime;
}

/* ------------------------------------------------------------------ */
/* Arena                                                                */
/* ------------------------------------------------------------------ */

static void arena_invalidate(void)
{
	int i;

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		if (sfx_voices[i].active)
		{
			snd_stream_stop(sfx_voices[i].hnd);
			snd_stream_set_userdata(sfx_voices[i].hnd, NULL);
			sfx_voices[i].active = false;
			sfx_voices[i].sfx = NULL;
			sfx_voices[i].ch_idx = -1;
		}
	}

	for (i = 0; i < SFXSTREAM_ARENA_SLOTS; i++)
	{
		sfx_slots[i].data = NULL;
		sfx_slots[i].cap = 0;
		sfx_slots[i].size = 0;
		sfx_slots[i].used = false;
		sfx_slots[i].sfx = NULL;
		sfx_slots[i].touched = 0;
	}

	sfx_clock = 0;
}

static sfxslot_t *arena_find(const sfx_t *s)
{
	int i;

	if (!s)
		return NULL;

	for (i = 0; i < SFXSTREAM_ARENA_SLOTS; i++)
	{
		if (sfx_slots[i].used && sfx_slots[i].sfx == s)
			return &sfx_slots[i];
	}

	return NULL;
}

static qboolean voice_uses_sfx(const sfx_t *s)
{
	int i;

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		if (sfx_voices[i].active && sfx_voices[i].sfx == s)
			return true;
	}

	return false;
}

/* Reuse the hunk block of a free slot when it is large enough. */
static sfxslot_t *arena_fit(int bytes)
{
	int i;

	for (i = 0; i < SFXSTREAM_ARENA_SLOTS; i++)
	{
		sfxslot_t *sl = &sfx_slots[i];

		if (!sl->used && sl->data && (sl->cap >= bytes))
			return sl;
	}

	return NULL;
}

/* Allocate a fresh hunk block for a free slot. Hunk_Alloc is fatal on
 * failure, so check the island free space first (the stream pool is
 * optional and may fall back to silence). */
static sfxslot_t *arena_new_block(int bytes)
{
	sfxslot_t *sl = NULL;
	size_t used, cap;
	int i;

	if (!hunk_island)
		return NULL;

	for (i = 0; i < SFXSTREAM_ARENA_SLOTS; i++)
	{
		if (!sfx_slots[i].used && !sfx_slots[i].data)
		{
			sl = &sfx_slots[i];
			break;
		}
	}

	if (!sl)
		return NULL;

	used = MEM_GetIslandUsed(TAG_MAP);
	cap = MEM_GetIslandCapacity(TAG_MAP);

	if ((cap < used) ||
		((cap - used) < (size_t)bytes + SFXSTREAM_HUNK_MARGIN))
	{
		Com_DPrintf("SFXStream: no Hunk room for %dKB stream (free %dKB)\n",
			bytes / 1024, (int)((cap > used) ? (cap - used) / 1024 : 0));
		return NULL;
	}

	sl->data = (byte *)Hunk_Alloc((size_t)bytes);
	if (!sl->data)
		return NULL;

	sl->cap = bytes;
	return sl;
}

static void arena_evict_lru(int min_cap)
{
	int i, victim = -1;
	unsigned int oldest = 0xFFFFFFFFu;

	for (i = 0; i < SFXSTREAM_ARENA_SLOTS; i++)
	{
		sfxslot_t *sl = &sfx_slots[i];

		if (!sl->used || !sl->sfx || (sl->cap < min_cap))
			continue;

		/* Never evict a sound with a voice on it. */
		if (voice_uses_sfx(sl->sfx))
			continue;

		if (sl->touched < oldest)
		{
			oldest = sl->touched;
			victim = i;
		}
	}

	if (victim < 0)
		return;

	Com_DPrintf("SFXStream: evicting %s (%d bytes) for room\n",
		sfx_slots[victim].sfx->name, sfx_slots[victim].size);

	/* Clear the cache so it reloads on demand; the hunk block stays
	 * attached to the slot and can be reused by arena_fit(). */
	if (sfx_slots[victim].sfx->cache)
	{
		Z_Free(sfx_slots[victim].sfx->cache);
		sfx_slots[victim].sfx->cache = NULL;
	}

	sfx_slots[victim].used = false;
	sfx_slots[victim].sfx = NULL;
	sfx_slots[victim].size = 0;
}

static sfxslot_t *arena_alloc(sfx_t *s, int bytes)
{
	sfxslot_t *sl;
	int aligned;

	aligned = (bytes + 31) & ~31;

	sl = arena_fit(aligned);

	if (!sl)
		sl = arena_new_block(aligned);

	if (!sl)
	{
		arena_evict_lru(aligned);
		sl = arena_fit(aligned);
	}

	if (!sl)
	{
		Com_DPrintf("SFXStream: pool full, cannot keep %s (%d bytes)\n",
			s->name, bytes);
		return NULL;
	}

	sl->used = true;
	sl->sfx = s;
	sl->size = bytes;
	sl->touched = ++sfx_clock;
	return sl;
}

/* ------------------------------------------------------------------ */
/* Voices                                                               */
/* ------------------------------------------------------------------ */

/* Raw 4-bit ADPCM direct transfer to the AICA channel (hardware decode).
 * KOS passes the P2/uncached destination and the requested byte count
 * (mono: one channel; a 32-byte multiple from the stream poller). */
static size_t sfx_hw_cb(snd_stream_hnd_t hnd, uintptr_t left,
                        uintptr_t right, size_t size_req)
{
	sfxvoice_t *v = (sfxvoice_t *)snd_stream_get_userdata(hnd);
	size_t load_len, have;
	int rem;

	(void)right;

	if (!v || !v->active || !v->data || !left)
		return 0;

	if (size_req > (size_t)sizeof(v->scratch))
		size_req = (size_t)sizeof(v->scratch);

	load_len = (size_req + 31) & ~(size_t)31;
	if (load_len > (size_t)sizeof(v->scratch))
		load_len = (size_t)sizeof(v->scratch);

	have = 0;
	while (have < size_req)
	{
		rem = v->total_bytes - v->pos;

		if (rem <= 0)
		{
			if (v->loop)
			{
				/* Wrap at the file start; the AICA hardware decoder
				 * keeps its state across the wrap (same as HW music). */
				v->pos = 0;
				rem = v->total_bytes;
			}
			else
			{
				break;
			}
		}

		if ((size_t)rem > size_req - have)
			rem = (int)(size_req - have);

		memcpy(v->scratch + have, v->data + v->pos, (size_t)rem);
		v->pos += rem;
		have += (size_t)rem;
	}

	/* Fill only the uncovered tail with ADPCM silence (0x80 = alternating
	 * 0/8 nibbles); a full refill overwrites the whole scratch anyway. */
	if (have < load_len)
		memset(v->scratch + have, 0x80, load_len - have);

	/* The callback gets P2 (0xA08xxxxx) addresses; spu_memload_sq() wants
	 * the 0x008xxxxx SPU-RAM alias. */
	spu_memload_sq(left & 0x00FFFFFF, v->scratch, (int)load_len);
	return size_req;
}

static sfxvoice_t *voice_for_channel(int ch_idx, const sfx_t *s)
{
	int i;

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		if (sfx_voices[i].active && sfx_voices[i].ch_idx == ch_idx &&
		    sfx_voices[i].sfx == s)
			return &sfx_voices[i];
	}

	return NULL;
}

static void voice_release(sfxvoice_t *v)
{
	if (!v || !v->active)
		return;

	snd_stream_stop(v->hnd);
	snd_stream_set_userdata(v->hnd, NULL);
	v->active = false;
	v->sfx = NULL;
	v->ch_idx = -1;
	v->data = NULL;
	v->last_vol = -1;
	v->last_pan = -1;
}

/* Voice channels outrank CHAN_AUTO one-shots (the server masks the wire
 * channel to 3 bits, so CHAN_RELIABLE is not visible here). target_speaker
 * reliable countdown/voice uses CHAN_VOICE, target_earthquake uses
 * CHAN_AUTO: without this a burst of overlapping quake.wav retriggers
 * (~0.5s apart, 7.7s each) quickly filled the 3-voice pool and stole the
 * 10s countdown mid-play. */
static unsigned char sfx_voice_priority(const channel_t *ch)
{
	int chan = ch->entchannel & 7;

	if (chan == CHAN_VOICE || chan == CHAN_WEAPON)
		return 2;
	if (chan == CHAN_ITEM || chan == CHAN_BODY)
		return 1;
	return 0;
}

static sfxvoice_t *voice_alloc(qboolean want_loop, unsigned char priority)
{
	int i, victim = -1;
	int best_rank = 99;
	int best_rem = 0x7fffffff;
	unsigned int oldest = 0xFFFFFFFFu;
	unsigned int now = sfx_now();

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		if (!sfx_voices[i].active)
			return &sfx_voices[i];
	}

	/* A loop never steals: it waits for a free voice (AICA_AddLoopSounds
	 * recreates its channel next frame). Allowing a loop to steal a
	 * one-shot and then the one-shot to steal a loop back caused the
	 * amb21 <-> quake ping-pong in biggun. */
	if (want_loop)
		return NULL;

	/* One-shot victim policy:
	 *  1) another one-shot of priority <= the new one (lowest channel
	 *     priority first: CHAN_AUTO 0 < body/item 1 < voice/weapon 2),
	 *     then shortest remaining wall-clock time;
	 *  2) a loop (oldest start), since loops retry/recreate cheaply;
	 *  3) never a higher-priority one-shot: dropping the incoming
	 *     low-priority sound is better than cutting a countdown/voiceover.
	 * This keeps repeated target_earthquake world/quake.wav retriggers
	 * stealing each other instead of the 10s world/10_0 countdown. */
	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		sfxvoice_t *v = &sfx_voices[i];
		int rem;

		if (v->loop || v->priority > priority)
			continue;

		rem = (int)(v->end_ms - now);
		if (rem < 0)
			rem = 0;

		if (v->priority < best_rank ||
		    (v->priority == best_rank &&
		     (rem < best_rem ||
		      (rem == best_rem && v->start_ms < oldest))))
		{
			best_rank = v->priority;
			best_rem = rem;
			oldest = v->start_ms;
			victim = i;
		}
	}

	if (victim < 0)
	{
		oldest = 0xFFFFFFFFu;
		for (i = 0; i < SFXSTREAM_VOICES; i++)
		{
			sfxvoice_t *v = &sfx_voices[i];

			if (v->loop && v->start_ms < oldest)
			{
				oldest = v->start_ms;
				victim = i;
			}
		}
	}

	if (victim < 0)
		return NULL;

	Com_DPrintf("SFXStream: stealing voice from %s\n",
		sfx_voices[victim].sfx ? sfx_voices[victim].sfx->name : "?");
	voice_release(&sfx_voices[victim]);
	return &sfx_voices[victim];
}

/* Distance attenuation + center pan, mirroring AL_Spatialize's cases. */
static void voice_spatial(sfxvoice_t *v, channel_t *ch)
{
	float vol;
	int pan = 128;
	int vol255;

	if (!v || !ch)
		return;

	vol = v->vol;

	if ((ch->entnum == -1) || (ch->entnum == cl.playernum + 1) || !ch->dist_mult)
	{
		pan = 128;
	}
	else
	{
		vec3_t origin, dir;
		vec_t dist, atten, side;

		if (ch->fixed_origin)
		{
			VectorCopy(ch->origin, origin);
		}
		else
		{
			GetEntitySoundOrigin(ch->entnum, listener_origin, origin);
		}

		VectorSubtract(origin, listener_origin, dir);
		dist = VectorLength(dir);

		if (dist <= 1.0f || !ch->dist_mult)
		{
			atten = 1.0f;
		}
		else
		{
			atten = 1.0f - (dist - 1.0f) * ch->dist_mult;
			if (atten < 0.0f)
				atten = 0.0f;
			if (atten > 1.0f)
				atten = 1.0f;
		}

		vol *= atten;

		if (dist > 0.001f)
		{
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
	}

	if (vol < 0.0f)
		vol = 0.0f;
	if (vol > 1.0f)
		vol = 1.0f;

	vol255 = (int)(vol * 255.0f);
	if (vol255 != v->last_vol) {
		snd_stream_volume(v->hnd, vol255);
		v->last_vol = vol255;
	}
	if (pan != v->last_pan) {
		snd_stream_pan(v->hnd, pan, pan);
		v->last_pan = pan;
	}
}

/* ------------------------------------------------------------------ */
/* Public API                                                           */
/* ------------------------------------------------------------------ */

qboolean SFXStream_Init(void)
{
	int i, ok = 0;

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		sfx_voices[i].active = false;
		sfx_voices[i].sfx = NULL;
		sfx_voices[i].ch_idx = -1;
		sfx_voices[i].last_vol = -1;
		sfx_voices[i].last_pan = -1;
		sfx_voices[i].hnd = snd_stream_alloc(NULL, SFXSTREAM_BUF_BYTES);

		if (sfx_voices[i].hnd != SND_STREAM_INVALID)
		{
			snd_stream_set_callback_direct(sfx_voices[i].hnd, sfx_hw_cb);
			ok++;
		}
	}

	sfx_stream_ready = (ok > 0);

	if (!sfx_stream_ready)
	{
		Com_Printf("SFXStream: no KOS stream voices available\n");
		return false;
	}

	Com_Printf("SFXStream: %d/%d long-SFX voices ready\n", ok, SFXSTREAM_VOICES);
	return true;
}

void SFXStream_Shutdown(void)
{
	int i;

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		if (sfx_voices[i].active)
		{
			snd_stream_stop(sfx_voices[i].hnd);
			sfx_voices[i].active = false;
		}

		if (sfx_voices[i].hnd != SND_STREAM_INVALID)
		{
			snd_stream_destroy(sfx_voices[i].hnd);
			sfx_voices[i].hnd = SND_STREAM_INVALID;
		}

		sfx_voices[i].sfx = NULL;
		sfx_voices[i].ch_idx = -1;
	}

	sfx_stream_ready = false;
	Mem_Zero(sfx_slots, sizeof(sfx_slots));
}

sfxcache_t *SFXStream_Load(sfx_t *s, wavinfo_t *info, byte *data, short volume)
{
	sfxcache_t *sc;
	sfxslot_t *sl;
	int bytes;

	if (!s || !info || !data)
		return NULL;

	/* Fixed voice format: 11025Hz mono Yamaha ADPCM. Anything else
	 * stays on the static path (and fails there if over the limit). */
	if (info->format != ADPCM_FORMAT || info->channels != 1 ||
	    info->rate != 11025)
		return NULL;

	/* No minimum-length gate here: the long-sound caller already
	 * filters by length, and AL_UploadSfx diverts SHORT sounds whose
	 * static upload failed on SRAM-full through this same path. */

	bytes = info->samples >> 1;

	if (bytes <= 0)
		return NULL;

	if (!sfx_stream_ready || !hunk_island)
		return NULL;

	sl = arena_find(s);

	if (!sl)
	{
		sl = arena_alloc(s, bytes);

		if (!sl)
			return NULL;

		memcpy(sl->data, data, bytes);
	}
	else
	{
		sl->touched = ++sfx_clock;
	}

	sc = s->cache = Z_TagMalloc(sizeof(*sc), TAG_SOUND);
	if (!sc)
		return NULL;
	sc->length = ((uint64_t)(info->samples / info->channels) * 1000) / info->rate;
	sc->loopstart = info->loopstart;
	sc->width = 1;
	sc->size = bytes;
	sc->format = info->format;
	sc->is_stream = 1;
	sc->bufnum = 0;
	sc->stereo = 0;
	sc->volume = volume;
	sc->begin = 0;
	sc->end = 0;
	sc->fade = 0;
	sc->attack = 0;

	Com_DPrintf("SFXStream: resident %s (%d bytes)\n", s->name, bytes);
	return sc;
}

void SFXStream_Play(channel_t *ch)
{
	sfxcache_t *sc;
	sfxslot_t *sl;
	sfxvoice_t *v;
	int ch_idx, i;
	unsigned char prio;
	unsigned int full_ms;

	if (!sfx_stream_ready || !ch || !ch->sfx)
		return;

	sc = ch->sfx->cache;

	if (!sc || !sc->is_stream)
		return;

	ch_idx = (int)(ch - channels);

	if (ch_idx < 0 || ch_idx >= MAX_CHANNELS)
		return;

	/* Looping autosounds re-issue every frame: refresh spatialization
	 * instead of restarting the stream. One-shots always restart. */
	if (ch->autosound)
	{
		v = voice_for_channel(ch_idx, ch->sfx);

		if (v)
		{
			v->vol = ch->oal_vol;
			if (v->vol > 1.0f)
				v->vol = 1.0f;
			if (v->vol < 0.0f)
				v->vol = 0.0f;
			voice_spatial(v, ch);
			return;
		}
	}

	/* One long one-shot per sfx at a time: target_earthquake retriggers
	 * world/quake.wav every 0.5s while the file is 7.7s, so the old
	 * layering churned 3 stream voices stealing each other for the whole
	 * quake. One continuous track gives the same rumble, frees the other
	 * voices for countdown/loops and avoids repeated stop/start DMA. */
	if (!ch->autosound)
	{
		for (i = 0; i < SFXSTREAM_VOICES; i++)
		{
			if (sfx_voices[i].active && !sfx_voices[i].loop &&
			    sfx_voices[i].sfx == ch->sfx)
			{
				Com_DPrintf("SFXStream: %s already active, retrigger ignored\n",
					ch->sfx->name);
				return;
			}
		}
	}

	SFXStream_ReleaseChannel(ch_idx);

	sl = arena_find(ch->sfx);

	if (!sl)
		return;

	prio = ch->autosound ? 0 : sfx_voice_priority(ch);
	v = voice_alloc(ch->autosound, prio);

	if (!v)
		return;

	v->active = true;
	v->sfx = ch->sfx;
	v->ch_idx = ch_idx;
	v->data = sl->data;
	v->total_bytes = sc->size;
	v->pos = 0;
	v->loop = ch->autosound ? true : false;
	v->priority = prio;
	v->vol = ch->oal_vol;
	if (v->vol > 1.0f)
		v->vol = 1.0f;
	if (v->vol < 0.0f)
		v->vol = 0.0f;

	full_ms = (unsigned int)(((uint64_t)v->total_bytes * 2 * 1000) / 11025);
	v->start_ms = sfx_now();
	v->end_ms = v->start_ms + full_ms;

	snd_stream_set_userdata(v->hnd, v);
	snd_stream_reinit(v->hnd, NULL);
	snd_stream_set_callback_direct(v->hnd, sfx_hw_cb);
	snd_stream_start_adpcm(v->hnd, 11025, 0);
	v->last_vol = -1;
	v->last_pan = -1;
	voice_spatial(v, ch);

	sl->touched = ++sfx_clock;
}

void SFXStream_Update(void)
{
	int i;
	unsigned int now;

	if (!sfx_stream_ready)
		return;

	now = sfx_now();

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		sfxvoice_t *v = &sfx_voices[i];
		channel_t *ch;

		if (!v->active)
			continue;

		snd_stream_poll(v->hnd);

		if (v->ch_idx < 0 || v->ch_idx >= MAX_CHANNELS)
		{
			voice_release(v);
			continue;
		}

		ch = &channels[v->ch_idx];

		if (!ch->sfx || ch->sfx != v->sfx)
		{
			/* Channel reused or cleared: loops keep a voice only
			 * while their channel points at them. */
			voice_release(v);
			continue;
		}

		voice_spatial(v, ch);

		/* One-shots release when their wall-clock duration passes.
		 * Loops are owned by the stream callback, which wraps them
		 * sample-accurately with carried decoder state: resetting
		 * pos/dec here would race that wrap and replay or skip audio
		 * (a tick every loop). */
		if (!v->loop && now >= v->end_ms)
		{
			voice_release(v);
		}
	}
}

qboolean SFXStream_ChannelDone(int ch_idx)
{
	int i;

	if (!sfx_stream_ready)
		return true;

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		if (sfx_voices[i].active && sfx_voices[i].ch_idx == ch_idx)
			return false;
	}

	return true;
}

void SFXStream_ReleaseChannel(int ch_idx)
{
	int i;

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		if (sfx_voices[i].active && sfx_voices[i].ch_idx == ch_idx)
			voice_release(&sfx_voices[i]);
	}
}

void SFXStream_FreeSfx(sfx_t *s)
{
	sfxslot_t *sl;
	int i;

	if (!s)
		return;

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		if (sfx_voices[i].active && sfx_voices[i].sfx == s)
			voice_release(&sfx_voices[i]);
	}

	sl = arena_find(s);
	if (sl)
	{
		sl->used = false;
		sl->sfx = NULL;
		sl->size = 0;
	}
}

void SFXStream_Reset(void)
{
	/* Map change: the Hunk wipe reclaims the per-slot blocks, voices
	 * go quiet. Handles stay allocated for the session. */
	arena_invalidate();
}

void SFXStream_Info(void)
{
	int i, used = 0, voices = 0;
	qboolean any_blocks = false;

	for (i = 0; i < SFXSTREAM_ARENA_SLOTS; i++)
	{
		if (sfx_slots[i].data)
			any_blocks = true;
		if (sfx_slots[i].used)
			used += sfx_slots[i].size;
	}

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		if (sfx_voices[i].active)
			voices++;
	}

	if (any_blocks || voices)
		Com_Printf("  SFX streams:       %8d bytes (%.2f MB) resident, %d voices\n",
			used, (float)used / 1024 / 1024, voices);
}

#else /* PLATFORM_DC: stub build for PC (no KOS, no such limit) */

#include "../../client/header/client.h"
#include "../../client/sound/header/local.h"

qboolean SFXStream_Init(void) { return false; }
void SFXStream_Shutdown(void) {}
sfxcache_t *SFXStream_Load(sfx_t *s, wavinfo_t *info, byte *data, short volume)
{
	(void)s; (void)info; (void)data; (void)volume;
	return NULL;
}
void SFXStream_Play(channel_t *ch) { (void)ch; }
void SFXStream_Update(void) {}
qboolean SFXStream_ChannelDone(int ch_idx) { (void)ch_idx; return true; }
void SFXStream_ReleaseChannel(int ch_idx) { (void)ch_idx; }
void SFXStream_FreeSfx(sfx_t *s) { (void)s; }
void SFXStream_Reset(void) {}
void SFXStream_Info(void) {}

#endif /* PLATFORM_DC */
