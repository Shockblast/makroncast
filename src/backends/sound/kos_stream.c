/*
 * Makroncast - kos_stream.c
 *
 * Dreamcast streaming audio via KallistiOS snd_stream (circular SPU loop,
 * gapless playback). ALdc plays each queued buffer as a discrete one-shot
 * AICA channel with time-based switching, leaving a silence gap between
 * buffers that shows up as micro-cuts in music and cinematics. snd_stream
 * keeps a channel looping over a circular SPU buffer and refills it in
 * place, so playback is continuous.
 *
 * Two sources share the single stream:
 *   - SRC_ADPCM: music decoded to interleaved 16-bit PCM (ADPCM_Music_Read).
 *   - SRC_RAW:   cinematic raw samples pushed with SND_RawSamples, drained
 *                from a byte ring buffer by the stream callback.
 */

#include <kos.h>
#include <string.h>

#include "../../common/header/common.h"
#include "../../client/sound/header/local.h"
#include "codecs/adpcm_music.h"
#include "kos_stream.h"

/* Stream buffer size in bytes per channel. Fixed at 32KB: that gives a
 * 0.74s @22050 / 0.37s @44100 ring per channel (plenty of headroom) and
 * keeps the max fill request (buffer/2 x 2 ch) within the scratch buffers. */
#define KOS_STREAM_BUFSIZE (32 * 1024)

/* Pending raw samples (cinema): byte ring buffer in main RAM. Large enough
 * to absorb the bursty ROQ audio delivery and short decode stalls without
 * dropping chunks or starving the stream. */
#define RAW_RING_BYTES (256 * 1024)

/* Start the raw stream once the ring holds a small cushion of real audio.
 * The snd_stream start pre-fills its whole SPU buffer from the callback,
 * so starting with an empty ring would pad most of it with silence (an
 * audible gap at the start of the cinematic). 16KB ~= 0.18s @22050
 * stereo-16: enough to cover the pre-fill without parking ~0.7s of audio
 * ahead of the video (which the player would then show as a constant A/V
 * offset for the whole movie). */
#define RAW_START_THRESHOLD (16 * 1024)

/* Cinema-sized stream buffer: 8KB ~= 93ms @22050 stereo-16. Together
 * with the 16KB start threshold the constant A/V offset stays ~= 0.27s
 * instead of ~= 0.6s. Stays a multiple of STREAM_ALIGN_BYTES (2048) so the
 * half-buffer fill requests keep the g2 DMA aligned. */
#define KOS_STREAM_CINEMA_BUFSIZE (8 * 1024)

/* Callback scratch buffers (hold the largest fill request: bufsize/2 bytes). */
#define STREAM_SCRATCH_SHORTS (16 * 1024)

/*
 * snd_stream tracks its write position in per-channel samples and issues a
 * g2 DMA whose destination must stay 32-byte aligned. The poller aligns its
 * request to 2048-byte units, so a callback returning a non-multiple of 2048
 * bytes would desync the write position and produce "g2_dma: Unaligned g2bus
 * DMA" floods. Always hand back a multiple of 2048 bytes.
 */
#define STREAM_ALIGN_BYTES 2048

enum stream_src {
	SRC_NONE = 0,
	SRC_ADPCM,
	SRC_RAW
};

static snd_stream_hnd_t stream_hnd = SND_STREAM_INVALID;
static enum stream_src   src_mode  = SRC_NONE;
static qboolean          active    = false;
static int               stream_vol = 255;

/* ADPCM music source */
static adpcm_stream_t *adpcm_stream = NULL;

/* Pending raw samples (cinema): byte ring buffer. Sourced from the hunk
 * island when it has room (see KOS_Stream_BeginCinema): the hunk is ~11 MB
 * and nearly empty during cinematic servers, while the 2.5 MB managed heap
 * holds the ~705 KB cinematic server (full edict pool + server clients) on
 * top of the boot baseline - a heap ring + decode frames no longer fit a
 * second movie. Falls back to TAG_CINEMATIC heap when the hunk is tight
 * (previous big map still resident). Hunk memory is reclaimed at the next
 * map load / shutdown; heap memory is freed in EndCinema. */
static byte *cin_ring = NULL;
static qboolean cin_ring_on_hunk = false;
/* Keep 1 MB of hunk air when sourcing movie buffers: a real map load fills
 * ~10.6 MB of the ~10.9 MB hunk, so a tight hunk means a big map is still
 * resident and the heap fallback (today's behavior: silent skip on OOM)
 * applies instead of a fatal Hunk_Alloc. */
#define CIN_HUNK_MARGIN (MEM_MB(1))
static int  raw_head = 0;   /* write index */
static int  raw_tail = 0;   /* read index  */
static int  raw_count = 0;  /* bytes pending */
static int  raw_rate = 0;
static int  raw_width = 2;
static int  raw_channels = 2;

/* Shared fill scratch: music (ADPCM) and cinema (raw) never stream at the
 * same time, so both callbacks use one 32KB buffer through typed views. */
static union {
	short adpcm[STREAM_SCRATCH_SHORTS];
	byte raw[STREAM_SCRATCH_SHORTS * 2];
} stream_scratch MEM_ALIGNAS_SIZE(32);

static int stream_bufsize(void)
{
	(void)s_music_buffersize;
	return KOS_STREAM_BUFSIZE;
}

/* ------------------------------------------------------------------ */
/* Callbacks                                                            */
/* ------------------------------------------------------------------ */

static void *adpcm_cb(snd_stream_hnd_t hnd, int smp_req, int *smp_recv)
{
	int max_samples = smp_req / 2; /* bytes -> 16-bit samples (all channels) */
	int n;

	(void)hnd;

	if (max_samples > STREAM_SCRATCH_SHORTS)
		max_samples = STREAM_SCRATCH_SHORTS;

	n = ADPCM_Music_Read(adpcm_stream, stream_scratch.adpcm, max_samples);
	if (n <= 0 && max_samples >= (STREAM_ALIGN_BYTES / 2)) {
		/* End of track: loop from the start. Gated to full-quantum
		 * requests: the wrap remainder near the ring end is smaller
		 * than one DMA quantum and must not rewind the file (that
		 * replays the track start into the ring and freezes
		 * last_write_pos: same tiny request forever, poll -3). */
		ADPCM_Music_SeekStart(adpcm_stream);
		n = ADPCM_Music_Read(adpcm_stream, stream_scratch.adpcm, max_samples);
		if (n <= 0) {
			*smp_recv = 0;
			return NULL;
		}
	}

	/* snd_stream advances its DMA write position by the returned byte count;
	 * a count that is not a multiple of STREAM_ALIGN_BYTES would desync the
	 * write position and flood "g2_dma: Unaligned g2bus DMA". Round down to
	 * the aligned boundary (drops only the sub-1024-sample tail at the loop
	 * point, which is inaudible). */
	n &= ~(STREAM_ALIGN_BYTES / 2 - 1);
	if (n <= 0) {
		/* Sub-quantum wrap remainder (or tail smaller than one DMA
		 * quantum): answering zero freezes last_write_pos, so KOS
		 * repeats the same tiny request forever (poll -3) while the
		 * SPU ring keeps looping the prefill. Decode one full quantum
		 * instead, from the intact position (no rewind here):
		 * snd_stream_fill clamps the excess to the requested size.
		 * Relies on exact fills (see ADPCM_Music_Read): with the old
		 * systematic shortfall this quantum would align down to zero
		 * as well. Only if the quantum itself is empty is it a true
		 * EOF (or a persistent read error): then loop from the start. */
		n = ADPCM_Music_Read(adpcm_stream, stream_scratch.adpcm,
			STREAM_ALIGN_BYTES / 2);
		if (n <= 0) {
			ADPCM_Music_SeekStart(adpcm_stream);
			n = ADPCM_Music_Read(adpcm_stream, stream_scratch.adpcm, max_samples);
		}
		if (n > 0)
			n &= ~(STREAM_ALIGN_BYTES / 2 - 1);
		if (n <= 0) {
			*smp_recv = 0;
			return NULL;
		}
	}

	*smp_recv = n * 2;
	return stream_scratch.adpcm;
}

static void *raw_cb(snd_stream_hnd_t hnd, int smp_req, int *smp_recv)
{
	int avail = raw_count;
	int to_copy;
	int tail;

	(void)hnd;

	if (!cin_ring) {
		/* No cinema ring (alloc failed): hold silence so the AICA
		 * never loops stale audio. */
		if (smp_req > (int)sizeof(stream_scratch.raw))
			smp_req = sizeof(stream_scratch.raw);
		memset(stream_scratch.raw, 0, smp_req);
		*smp_recv = smp_req;
		return stream_scratch.raw;
	}

	if (smp_req > (int)sizeof(stream_scratch.raw))
		smp_req = sizeof(stream_scratch.raw);

	to_copy = (avail < smp_req) ? avail : smp_req;

	/* Keep the stream DMA aligned (2048-byte multiples). */
	to_copy &= ~(STREAM_ALIGN_BYTES - 1);

	if (to_copy > 0) {
		tail = raw_tail;
		if (tail + to_copy <= RAW_RING_BYTES) {
			memcpy(stream_scratch.raw, cin_ring + tail, to_copy);
		} else {
			int first = RAW_RING_BYTES - tail;
			memcpy(stream_scratch.raw, cin_ring + tail, first);
			memcpy(stream_scratch.raw + first, cin_ring, to_copy - first);
		}

		raw_tail = (tail + to_copy) % RAW_RING_BYTES;
		raw_count -= to_copy;
	}

	/* Always hand back the full (aligned) request. Padding the tail with
	 * silence when the ring is short stops the AICA from looping stale
	 * audio (audible as a repeating echo of the last ~150ms that grows as
	 * the stream falls further behind). */
	if (to_copy < smp_req)
		memset(stream_scratch.raw + to_copy, 0, smp_req - to_copy);

	*smp_recv = smp_req;
	return stream_scratch.raw;
}

/* ------------------------------------------------------------------ */
/* Stream control                                                       */
/* ------------------------------------------------------------------ */

static void stream_start(enum stream_src mode, int freq, int width, int channels)
{
	if (stream_hnd == SND_STREAM_INVALID)
		return;

	src_mode = mode;

	if (mode == SRC_RAW)
		snd_stream_reinit(stream_hnd, raw_cb);
	else
		snd_stream_reinit(stream_hnd, adpcm_cb);

	if (width == 1)
		snd_stream_start_pcm8(stream_hnd, freq, (channels == 2));
	else
		snd_stream_start(stream_hnd, freq, (channels == 2));

	snd_stream_volume(stream_hnd, stream_vol);
	active = true;
}

int KOS_Stream_Init(void)
{
	if (stream_hnd != SND_STREAM_INVALID)
		return 0;

	/* Sized init: the sep scratch must hold the largest callback quantum
	 * (32KB: music/cinema full scratch; sfx peaks at 4KB), so cap it
	 * there instead of the 64KB default -- saves 32KB of main-RAM
	 * scratch. Channels stay at 2 (stereo music/cinema needs the pair);
	 * SPU per-stream sizes come from each snd_stream_alloc bufsize and
	 * are untouched by this call. */
	if (snd_stream_init_ex(2, 32 * 1024) != 0)
		return -1;

	stream_hnd = snd_stream_alloc(adpcm_cb, stream_bufsize());
	if (stream_hnd == SND_STREAM_INVALID)
		return -1;

	return 0;
}

void KOS_Stream_Shutdown(void)
{
	if (stream_hnd != SND_STREAM_INVALID) {
		snd_stream_destroy(stream_hnd);
		stream_hnd = SND_STREAM_INVALID;
	}

	snd_stream_shutdown();
	src_mode = SRC_NONE;
	active = false;
	adpcm_stream = NULL;

	if (cin_ring) {
		Z_Free(cin_ring);
		cin_ring = NULL;
	}
}

qboolean KOS_Stream_PlayAdpcm(const char *filename, qboolean loop)
{
	if (stream_hnd == SND_STREAM_INVALID)
		return false;

	KOS_Stream_Stop();

	adpcm_stream = ADPCM_Music_Open(filename, 2, 44100);
	if (!adpcm_stream) {
		Com_Printf("KOS_Stream: Failed to open ADPCM music %s\n", filename);
		return false;
	}

	stream_start(SRC_ADPCM, 44100, 2, 2);
	return true;
}

void KOS_Stream_Stop(void)
{
	if (stream_hnd != SND_STREAM_INVALID && active)
		snd_stream_stop(stream_hnd);

	if (adpcm_stream) {
		ADPCM_Music_Close(adpcm_stream);
		adpcm_stream = NULL;
	}

	raw_head = raw_tail = raw_count = 0;
	src_mode = SRC_NONE;
	active = false;
}

void KOS_Stream_Pause(qboolean pause)
{
	if (stream_hnd == SND_STREAM_INVALID || !active)
		return;

	if (pause) {
		snd_stream_stop(stream_hnd);
		active = false;
		return;
	}

	if (src_mode == SRC_ADPCM) {
		snd_stream_start(stream_hnd, 44100, 1);
	} else if (src_mode == SRC_RAW) {
		if (raw_width == 1)
			snd_stream_start_pcm8(stream_hnd, raw_rate, (raw_channels == 2));
		else
			snd_stream_start(stream_hnd, raw_rate, (raw_channels == 2));
	}

	snd_stream_volume(stream_hnd, stream_vol);
	active = true;
}

void KOS_Stream_SetVolume(float volume)
{
	if (volume > 1.0f) volume = 1.0f;
	if (volume < 0.0f) volume = 0.0f;

	stream_vol = (int)(255.0f * volume);

	if (stream_hnd != SND_STREAM_INVALID && active)
		snd_stream_volume(stream_hnd, stream_vol);
}

void KOS_Stream_Poll(void)
{
	if (stream_hnd != SND_STREAM_INVALID && active)
		snd_stream_poll(stream_hnd);
}

qboolean KOS_Stream_IsActive(void)
{
	return (stream_hnd != SND_STREAM_INVALID && active);
}

int KOS_Stream_RawLevel(void)
{
	return raw_count;
}

static qboolean stream_realloc(int bufsize)
{
	if (stream_hnd != SND_STREAM_INVALID) {
		if (active)
			snd_stream_stop(stream_hnd);
		snd_stream_destroy(stream_hnd);
		stream_hnd = SND_STREAM_INVALID;
	}

	stream_hnd = snd_stream_alloc(adpcm_cb, bufsize);
	return (stream_hnd != SND_STREAM_INVALID);
}

qboolean KOS_Stream_BeginCinema(void)
{
	/* SCR_PlayCinematic entry ran Music_Stop, so the stream should be
	 * idle; stop defensively anyway. Destroying a live handle in
	 * stream_realloc below would orphan SPU state. */
	KOS_Stream_Stop();

	/* Cinema audio ring: hunk when roomy (nearly free during cinematic
	 * servers), TAG_CINEMATIC heap otherwise. Freed (heap) or abandoned
	 * for the next hunk clear (hunk) in EndCinema. Silent movie if both
	 * fail. */
	if (cin_ring && !cin_ring_on_hunk)
		Z_Free(cin_ring);
	cin_ring = NULL;
	cin_ring_on_hunk = false;
	if (hunk_island && MEM_GetIslandFree(TAG_MAP) >= RAW_RING_BYTES + CIN_HUNK_MARGIN) {
		cin_ring = (byte *)Hunk_Alloc(RAW_RING_BYTES);
		if (cin_ring)
			cin_ring_on_hunk = true;
	}
	if (!cin_ring) {
		cin_ring = (byte *)Z_TagMalloc(RAW_RING_BYTES, TAG_CINEMATIC);
		if (!cin_ring)
			Com_Printf("KOS_Stream: no memory for cinema ring, movie will be silent.\n");
	}

	if (!stream_realloc(KOS_STREAM_CINEMA_BUFSIZE)) {
		/* Best effort: restore the default buffer so audio keeps working. */
		stream_realloc(KOS_STREAM_BUFSIZE);
		return false;
	}

	return true;
}

void KOS_Stream_EndCinema(void)
{
	if (adpcm_stream) {
		ADPCM_Music_Close(adpcm_stream);
		adpcm_stream = NULL;
	}

	/* Stop the SPU stream BEFORE stream_realloc destroys its handle
	 * below (a live destroy orphans SPU state and leaks the slot;
	 * repeated movies would wedge the pool). */
	KOS_Stream_Stop();

	if (cin_ring) {
		if (!cin_ring_on_hunk)
			Z_Free(cin_ring);
		cin_ring = NULL;
		cin_ring_on_hunk = false;
	}

	raw_head = raw_tail = raw_count = 0;
	src_mode = SRC_NONE;
	active = false;
	stream_realloc(KOS_STREAM_BUFSIZE);
}

void KOS_Stream_RawSamples(int samples, int rate, int width, int channels,
                           const byte *data, float volume)
{
	int bytes;
	int head;

	if (stream_hnd == SND_STREAM_INVALID || samples <= 0)
		return;

	/* Decoder paths that bypass BeginCinema (software CIN) allocate the
	 * ring lazily here; hunk when roomy, heap otherwise (mirrors
	 * BeginCinema). Released by EndCinema/Shutdown. Silent movie if
	 * both fail. */
	if (!cin_ring) {
		if (hunk_island && MEM_GetIslandFree(TAG_MAP) >= RAW_RING_BYTES + CIN_HUNK_MARGIN) {
			cin_ring = (byte *)Hunk_Alloc(RAW_RING_BYTES);
			if (cin_ring)
				cin_ring_on_hunk = true;
		}
		if (!cin_ring) {
			cin_ring = (byte *)Z_TagMalloc(RAW_RING_BYTES, TAG_CINEMATIC);
			if (!cin_ring)
				return;
		}
		raw_head = raw_tail = raw_count = 0;
	}

	/* Switch source (or format) if the first raw chunk just arrived. */
	if (src_mode != SRC_RAW ||
	    raw_width != width || raw_channels != channels || raw_rate != rate) {
		if (active)
			snd_stream_stop(stream_hnd);

		raw_rate = rate;
		raw_width = width;
		raw_channels = channels;
		raw_head = raw_tail = raw_count = 0;
		src_mode = SRC_RAW;
		active = false;
	}

	bytes = samples * width * channels;
	if (bytes <= 0 || bytes > RAW_RING_BYTES)
		return;

	/* Drop the chunk if the ring is full (severe stall); never backlog. */
	if (raw_count + bytes > RAW_RING_BYTES)
		return;

	head = raw_head;
	if (head + bytes <= RAW_RING_BYTES) {
		memcpy(cin_ring + head, data, bytes);
	} else {
		int first = RAW_RING_BYTES - head;
		memcpy(cin_ring + head, data, first);
		memcpy(cin_ring, data + first, bytes - first);
	}

	raw_head = (head + bytes) % RAW_RING_BYTES;
	raw_count += bytes;

	/* Start only after the ring holds a full buffer of real audio, so the
	 * stream pre-fill picks up audio instead of silence and the stream has
	 * a cushion against short decode stalls. */
	if (!active && raw_count >= RAW_START_THRESHOLD)
		stream_start(SRC_RAW, rate, width, channels);
}