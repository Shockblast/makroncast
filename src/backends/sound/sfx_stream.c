/*
 * Makroncast - sfx_stream.c
 *
 * Long-SFX streaming pool for Dreamcast.
 *
 * The AICA plays at most 65534 samples per static buffer, so ADPCM sounds
 * longer than ~5.9s @11025Hz mono cannot be uploaded with alBufferData
 * ("Too many samples in buffer"). Instead of dropping them, they are kept
 * resident in 4-bit form inside a per-map Hunk arena (512KB, freed whole on
 * map change) and played through a small pool of KOS snd_stream voices.
 * Each voice decodes its resident data to PCM16 on refill - the same proven
 * path music uses - so no new AICA format is involved.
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
#include "codecs/adpcm_sfx.h"

#ifdef PLATFORM_DC
#include <kos.h>
#include <dc/sound/stream.h>
#include "../../common/header/memory.h"
#include "../hal_ram.h"

/* Divert threshold: AICA per-buffer sample limit (see ALdc buffer.c). */
#define SFXSTREAM_MAX_SAMPLES 65534

/* Per-map resident arena for long ADPCM data (4-bit, 11025Hz mono).
 * Sized by mapbudget.py over all 116 maps: worst stream set is 229KB /
 * 4 slots (mine1, entity ambients + full monster-voice roster as upper
 * bound), so 256KB leaves headroom and frees 256KB of hunk. */
#define SFXSTREAM_ARENA_SIZE (256 * 1024)
#define SFXSTREAM_ARENA_SLOTS 12

/* Stream voices (music owns the 4th KOS stream handle). */
#define SFXSTREAM_VOICES 3

/* Per-voice SPU ring: 8KB PCM16 mono ~= 0.37s. Max refill request is half
 * the ring (4KB = 2048 samples), which sizes the decode scratch. */
#define SFXSTREAM_BUF_BYTES (8 * 1024)
#define SFXSTREAM_SCRATCH_SAMPLES 2048

typedef struct {
	int off;		/* byte offset inside the arena */
	int size;		/* bytes reserved */
	sfx_t *sfx;		/* owner, NULL when free */
	unsigned int touched;	/* LRU clock */
	qboolean used;
} sfxslot_t;

typedef struct {
	qboolean active;
	sfx_t *sfx;
	int ch_idx;		/* channels[] index, -1 when unassigned */
	const byte *data;	/* resident ADPCM inside the arena */
	int total_samples;
	int pos;		/* samples consumed */
	adpcm_state_t dec;
	qboolean loop;
	float vol;		/* base 0..1 (oal_vol at play time) */
	unsigned int start_ms;
	unsigned int end_ms;
	snd_stream_hnd_t hnd;
	short scratch[SFXSTREAM_SCRATCH_SAMPLES] MEM_ALIGNAS_SIZE(32);
} sfxvoice_t;

static byte *sfx_arena = NULL;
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
		sfx_slots[i].used = false;
		sfx_slots[i].sfx = NULL;
		sfx_slots[i].off = 0;
		sfx_slots[i].size = 0;
	}

	sfx_arena = NULL;
}

static qboolean arena_reserve(void)
{
	size_t used, cap;

	if (sfx_arena)
		return true;

	if (!hunk_island)
		return false;

	/* Hunk_Alloc is fatal on failure, so never call it blindly: the
	 * arena is optional (worst map falls back to silence + log). */
	used = MEM_GetIslandUsed(TAG_MAP);
	cap = MEM_GetIslandCapacity(TAG_MAP);

	if (cap < used || cap - used < SFXSTREAM_ARENA_SIZE + 32768)
	{
		Com_DPrintf("SFXStream: no Hunk room for %dKB arena (free %dKB), longs stay silent\n",
			SFXSTREAM_ARENA_SIZE / 1024, (int)((cap - used) / 1024));
		return false;
	}

	sfx_arena = (byte *)Hunk_Alloc(SFXSTREAM_ARENA_SIZE);

	if (!sfx_arena)
		return false;

	Com_DPrintf("SFXStream: %dKB resident arena ready\n", SFXSTREAM_ARENA_SIZE / 1024);
	return true;
}

static sfxslot_t *arena_find(const sfx_t *s)
{
	int i;

	if (!sfx_arena || !s)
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

/* First-fit over free slots plus the bump tail, with split. */
static sfxslot_t *arena_fit(int bytes)
{
	int i, top = 0;

	if (!sfx_arena)
		return NULL;

	bytes = (bytes + 31) & ~31;

	for (i = 0; i < SFXSTREAM_ARENA_SLOTS; i++)
	{
		if (!sfx_slots[i].used)
			continue;
		if (sfx_slots[i].off + sfx_slots[i].size > top)
			top = sfx_slots[i].off + sfx_slots[i].size;
	}

	/* Free slot descriptors for the split bookkeeping. */
	for (i = 0; i < SFXSTREAM_ARENA_SLOTS; i++)
	{
		sfxslot_t *sl = &sfx_slots[i];

		if (sl->used)
			continue;

		/* Candidate extent: whole arena minus used extents is complex;
		 * instead carve from the bump tail when it fits, else reuse the
		 * largest fully-freed slot that fits. */
		if (sl->size >= bytes && sl->off + sl->size <= SFXSTREAM_ARENA_SIZE)
			return sl;
	}

	if (top + bytes <= SFXSTREAM_ARENA_SIZE)
	{
		for (i = 0; i < SFXSTREAM_ARENA_SLOTS; i++)
		{
			if (!sfx_slots[i].used && sfx_slots[i].size == 0)
			{
				sfx_slots[i].off = top;
				sfx_slots[i].size = bytes;
				return &sfx_slots[i];
			}
		}
	}

	return NULL;
}

static void arena_evict_lru(void)
{
	int i, victim = -1;
	unsigned int oldest = 0xFFFFFFFFu;

	for (i = 0; i < SFXSTREAM_ARENA_SLOTS; i++)
	{
		sfxslot_t *sl = &sfx_slots[i];

		if (!sl->used || !sl->sfx)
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

	/* Clear the cache so it reloads on demand; the arena bytes are
	 * simply marked free (no per-block Hunk free exists). */
	if (sfx_slots[victim].sfx->cache)
	{
		Z_Free(sfx_slots[victim].sfx->cache);
		sfx_slots[victim].sfx->cache = NULL;
	}

	sfx_slots[victim].used = false;
	sfx_slots[victim].sfx = NULL;
	/* Keep off/size: the extent is reusable as-is by arena_fit. */
}

static sfxslot_t *arena_alloc(sfx_t *s, int bytes)
{
	sfxslot_t *sl;

	bytes = (bytes + 31) & ~31;

	sl = arena_fit(bytes);

	if (!sl)
	{
		arena_evict_lru();
		sl = arena_fit(bytes);
	}

	if (!sl)
	{
		Com_DPrintf("SFXStream: arena full, cannot keep %s (%d bytes)\n",
			s->name, bytes);
		return NULL;
	}

	sl->used = true;
	sl->sfx = s;
	sl->touched = ++sfx_clock;
	return sl;
}

/* ------------------------------------------------------------------ */
/* Voices                                                               */
/* ------------------------------------------------------------------ */

static void *sfx_cb(snd_stream_hnd_t hnd, int smp_req, int *smp_recv)
{
	sfxvoice_t *v = (sfxvoice_t *)snd_stream_get_userdata(hnd);
	int want, have;

	if (!v || !v->active || !v->data)
	{
		*smp_recv = 0;
		return NULL;
	}

	if (smp_req > (int)sizeof(v->scratch))
		smp_req = sizeof(v->scratch);

	want = smp_req / 2;
	have = 0;

	while (have < want)
	{
		int rem = v->total_samples - v->pos;
		int n;

		if (rem <= 0)
		{
			if (v->loop)
			{
				/* Seamless wrap: keep decoding from the start with
				 * the carried predictor state (no ADPCM_StateInit).
				 * The files are encoded continuously, so restarting
				 * the decoder would replay the head with the wrong
				 * state and click every loop. */
				v->pos = 0;
				rem = v->total_samples;
			}
			else
			{
				break;
			}
		}

		n = want - have;
		if (n > rem)
			n = rem;

		ADPCM_DecodeStream(&v->dec, v->data, v->scratch + have, v->pos, n);
		v->pos += n;
		have += n;
	}

	/* Pad the tail with silence so the DMA position never desyncs;
	 * one-shots are stopped on time by end_ms in SFXStream_Update. */
	if (have < want)
		memset(v->scratch + have, 0, (want - have) * sizeof(short));

	*smp_recv = smp_req;
	return v->scratch;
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
}

static sfxvoice_t *voice_alloc(qboolean want_loop)
{
	int i, victim = -1;
	unsigned int oldest = 0xFFFFFFFFu;

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		if (!sfx_voices[i].active)
			return &sfx_voices[i];
	}

	/* Steal the oldest non-loop voice first, loops only if forced. */
	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		if (!sfx_voices[i].loop && sfx_voices[i].start_ms < oldest)
		{
			oldest = sfx_voices[i].start_ms;
			victim = i;
		}
	}

	/* Loops never steal from loops: with >= VOICES audible loops the
	   fallback below ping-pongs every frame (measured: per-frame steals
	   of world/drip_amb.wav + ~70 ms S_Loops frames in base3). A loop
	   that finds only loop voices stays silent until one frees. */
	if (victim < 0 && !want_loop)
	{
		for (i = 0; i < SFXSTREAM_VOICES; i++)
		{
			if (sfx_voices[i].start_ms < oldest)
			{
				oldest = sfx_voices[i].start_ms;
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
		vec_t len;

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

		len = VectorLength(dir);
		if (len > 0.001f)
		{
			side = DotProduct(dir, listener_right) / len;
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

	snd_stream_volume(v->hnd, (int)(vol * 255.0f));
	snd_stream_pan(v->hnd, pan, pan);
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
		sfx_voices[i].hnd = snd_stream_alloc(sfx_cb, SFXSTREAM_BUF_BYTES);

		if (sfx_voices[i].hnd != SND_STREAM_INVALID)
			ok++;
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
	sfx_arena = NULL;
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

	if (!sfx_stream_ready)
		return NULL;

	if (!arena_reserve())
		return NULL;

	sl = arena_find(s);

	if (!sl)
	{
		sl = arena_alloc(s, bytes);

		if (!sl)
			return NULL;

		memcpy(sfx_arena + sl->off, data, bytes);
	}
	else
	{
		sl->touched = ++sfx_clock;
	}

	sc = s->cache = Z_TagMalloc(sizeof(*sc), TAG_SOUND);
	if (!sc)
		return NULL;
	sc->length = ((uint64_t)info->samples * 1000) / info->rate;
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
	int ch_idx;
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

	SFXStream_ReleaseChannel(ch_idx);

	sl = arena_find(ch->sfx);

	if (!sl)
		return;

	v = voice_alloc(ch->autosound);

	if (!v)
		return;

	v->active = true;
	v->sfx = ch->sfx;
	v->ch_idx = ch_idx;
	v->data = sfx_arena + sl->off;
	v->total_samples = sl->size * 2;
	v->pos = 0;
	ADPCM_StateInit(&v->dec);
	v->loop = ch->autosound ? true : false;
	v->vol = ch->oal_vol;
	if (v->vol > 1.0f)
		v->vol = 1.0f;
	if (v->vol < 0.0f)
		v->vol = 0.0f;

	full_ms = (unsigned int)(((uint64_t)v->total_samples * 1000) / 11025);
	v->start_ms = sfx_now();
	v->end_ms = v->start_ms + full_ms;

	snd_stream_set_userdata(v->hnd, v);
	snd_stream_start(v->hnd, 11025, 0);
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
	int i;

	if (!s)
		return;

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		if (sfx_voices[i].active && sfx_voices[i].sfx == s)
			voice_release(&sfx_voices[i]);
	}

	if (sfx_arena)
	{
		sfxslot_t *sl = arena_find(s);

		if (sl)
		{
			sl->used = false;
			sl->sfx = NULL;
		}
	}
}

void SFXStream_Reset(void)
{
	/* Map change: the Hunk wipe reclaims the arena, voices go quiet.
	 * Handles stay allocated for the session. */
	arena_invalidate();
}

void SFXStream_Info(void)
{
	int i, used = 0, voices = 0;

	for (i = 0; i < SFXSTREAM_ARENA_SLOTS; i++)
	{
		if (sfx_slots[i].used)
			used += sfx_slots[i].size;
	}

	for (i = 0; i < SFXSTREAM_VOICES; i++)
	{
		if (sfx_voices[i].active)
			voices++;
	}

	if (sfx_arena || voices)
		Com_Printf("  SFX streams:       %8d bytes (%.2f MB) arena, %d voices\n",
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
