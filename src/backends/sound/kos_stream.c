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
 *   - SRC_ADPCM / SRC_ADPCM_HW: music. SRC_ADPCM decodes to interleaved
 *     16-bit PCM on the SH-4 (ADPCM_Music_Read) and streams PCM16;
 *     SRC_ADPCM_HW hands the raw planar 4-bit data to the two AICA channels
 *     (snd_stream direct callback) so the AICA hardware decodes it. The
 *     latter is the default (s_music_hwadpcm) and saves the SH-4 decode,
 *     75% of the SPU-ring traffic and lets the ring shrink 4x.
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

/* Hardware-ADPCM music ring: KB per channel (s_music_buffersize, default
 * 16). 8KB = 0.37s (max SPU saving), 16KB = 0.74s (default), 32KB = 1.49s
 * (max underrun margin). 4-bit halves the bytes vs PCM16 for the same time,
 * so 8KB/ch is the same 0.37s the old 32KB/ch PCM16 ring gave. */
#define KOS_STREAM_ADPCM_BUFSIZE (16 * 1024)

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
	SRC_ADPCM_HW,
	SRC_RAW
};

static snd_stream_hnd_t stream_hnd = SND_STREAM_INVALID;
static volatile enum stream_src src_mode = SRC_NONE;
static volatile qboolean  active    = false;
static volatile qboolean  paused    = false;
static volatile int       stream_vol = 255;
static volatile qboolean  vol_dirty = false;
static int               cur_ring_size = 0;

/* Music loop / end-of-track state. The callbacks run on the music I/O
 * thread when s_music_iothread=1, so the flags shared with the main thread
 * are volatile. stream_seq pairs stream_ended with the active play
 * generation (stream_gen) so a stale callback from the previous track cannot
 * end the new one while the I/O thread is still processing the play request. */
static volatile qboolean stream_loop = true;
static volatile qboolean stream_eof = false;
static volatile qboolean stream_ended = false;
static volatile int      stream_drain_remaining = 0;
static volatile int      stream_prefill_filled = 0;
static volatile unsigned int stream_gen = 0;
static volatile unsigned int stream_seq = 0;
static volatile unsigned int stream_ended_seq = 0;
static volatile qboolean stream_starting = false;
static volatile qboolean stream_track_switched = false;

/* Prepared next track for gapless shuffle transitions: opened and its
 * initial fill chunk (half the SPU ring per channel) is pre-read in small
 * pieces spread over polls, so reaching EOF in adpcm_hw_cb can feed the
 * next track directly without stopping the AICA or blocking the frame on
 * a synchronous prefill. */
#define HW_PREFETCH_CAP (32 * 1024) /* max ring/ch 32KB => 16KB/ch * 2ch */
#define HW_PREFETCH_STEP (512)      /* bytes per channel per poll */
enum hw_next_state {
	HW_NEXT_NONE = 0,
	HW_NEXT_OPEN,
	HW_NEXT_READING,
	HW_NEXT_READY,
	HW_NEXT_FAILED
};

static void stream_mark_eof(int distance_per_ch, int got_per_ch)
{
	stream_eof = true;
	if (stream_starting)
		stream_drain_remaining = stream_prefill_filled + got_per_ch;
	else
		stream_drain_remaining = distance_per_ch + got_per_ch;
}

static void stream_note_eof_silence(int per_ch)
{
	if (stream_starting)
	{
		stream_prefill_filled += per_ch;
		return;
	}
	stream_drain_remaining -= per_ch;
	if (stream_drain_remaining <= 0)
	{
		stream_ended_seq = stream_seq;
		stream_ended = true;
	}
}

/* Music I/O thread (hardware-ADPCM path only). SD SPI is slow and
 * CPU-driven; doing music file reads inside S_Update blocked the frame
 * and starved the SPU ring whenever the main thread hit a lazy load.
 * The thread owns the HW music stream lifecycle (start/prefill/poll/stop/
 * pause) and the volume update; the main thread only posts requests via
 * a small mailbox and never blocks on stream_lock or the SD. stream_lock
 * is recursive so main-thread control entries can call the helpers.
 *
 * The stack lives in StaticPool (TAG_GLOBALS) when it fits: it lives for
 * the session and the managed heap is the scarce island under map-load
 * pressure. Mem_AllocTagged falls back to the managed heap if needed;
 * release only frees managed blocks (island pointers are no-ops). */
#define MUSIC_THREAD_STACK    (16 * 1024)
#define MUSIC_THREAD_SLEEP_MS 8
static mutex_t   stream_lock;
static qboolean  stream_lock_inited = false;
static kthread_t *music_thread = NULL;
static void     *music_thread_stack = NULL;
static volatile qboolean music_thread_stop = false;

static void
music_thread_stack_free(void)
{
	if (!music_thread_stack)
		return;
	if (!Mem_IsIslandPtr(music_thread_stack))
		Mem_Free(music_thread_stack);
	music_thread_stack = NULL;
}

/* Request mailbox (main -> music thread): protected by its own mutex so
 * posting a request never waits for the thread's SD I/O. The thread copies
 * the latest request, releases req_lock, then does the work under
 * stream_lock. */
static mutex_t   req_lock = MUTEX_INITIALIZER;
static qboolean  req_play = false;
static qboolean  req_loop = false;
static unsigned int req_seq = 0;
static qboolean  req_stop = false;
static qboolean  req_pause_valid = false;
static qboolean  req_pause = false;
static qboolean  req_prepare_valid = false;
static qboolean  req_prepare_loop = false;
static char      req_prepare_name[MAX_OSPATH];
static char      req_name[MAX_OSPATH];
static volatile unsigned int music_epoch = 0;

/* ADPCM music source */
static adpcm_stream_t hw_stream_obj;
static adpcm_stream_t hw_next_obj;
static byte *hw_prefetch_buf = NULL;
static int hw_prefetch_cap = 0;
static int hw_prefetch_len = 0;
static int hw_prefetch_target = 0;
static qboolean hw_next_open = false;
static qboolean hw_next_loop = false;
static enum hw_next_state hw_next_state = HW_NEXT_NONE;
static char hw_next_name[MAX_OSPATH];
static adpcm_stream_t *adpcm_stream = NULL;

/* Pending raw samples (cinema): byte ring buffer. Sourced from the hunk
 * island when it has room (see KOS_Stream_BeginCinema), falling back to
 * TAG_CINEMATIC heap when the hunk is tight. Hunk memory is reclaimed at
 * the next map load / shutdown; heap memory is freed in EndCinema. */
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

static int music_bufsize(void)
{
	if (s_music_hwadpcm && s_music_hwadpcm->value) {
		/* HW ADPCM ring, KB per channel (s_music_buffersize was ignored on
		 * DC before). Default 16 KB = 0.74 s, double the old 8 KB half-ring
		 * margin: a menu hitch that delays KOS_Stream_Poll lets the AICA
		 * re-read the ring, which with ADPCM can pop loudly (PCM16 only
		 * repeated). 8 = 0.37 s (max SPU saving), 32 = 1.49 s (max margin). */
		int kb = (s_music_buffersize && s_music_buffersize->value > 0)
			? (int)s_music_buffersize->value
			: (KOS_STREAM_ADPCM_BUFSIZE / 1024);
		if (kb < 8)
			kb = 8;
		if (kb > 32)
			kb = 32;
		return kb * 1024;
	}
	return KOS_STREAM_BUFSIZE;
}

static qboolean stream_realloc(int bufsize);

/* ------------------------------------------------------------------ */
/* Prepared next track (HW-ADPCM shuffle gapless transition)           */
/* ------------------------------------------------------------------ */

/* Caller holds stream_lock. Closes/cancels any prepared next track. */
static void hw_next_reset_locked(void)
{
	if (hw_next_open)
	{
		ADPCM_Music_CloseFile(&hw_next_obj);
		hw_next_open = false;
	}
	hw_next_state = HW_NEXT_NONE;
	hw_next_loop = false;
	hw_prefetch_len = 0;
	hw_prefetch_target = 0;
	hw_next_name[0] = '\0';
}

/* Caller holds stream_lock. Arms the next-track prefetch (no SD I/O yet;
 * the open and small reads are spread over subsequent polls). */
static void hw_next_begin_locked(const char *filename, qboolean loop)
{
	hw_next_reset_locked();

	if (!filename || !filename[0])
	{
		return;
	}

	if ((src_mode != SRC_ADPCM_HW) || !active ||
		!hw_prefetch_buf || (hw_prefetch_cap <= 0))
	{
		return;
	}

	Q_strlcpy(hw_next_name, filename, sizeof(hw_next_name));
	hw_next_loop = loop;
	hw_next_state = HW_NEXT_OPEN;
}

/* Caller holds stream_lock. Advances the next-track prefetch by at most
 * one small SD read (or the initial open) per poll. */
static void hw_next_prefetch_locked(void)
{
	byte *left, *right;
	int step, want, got, target;

	if ((hw_next_state != HW_NEXT_OPEN) &&
	    (hw_next_state != HW_NEXT_READING))
	{
		return;
	}

	if ((src_mode != SRC_ADPCM_HW) || !active || !adpcm_stream)
	{
		return;
	}

	if (!hw_prefetch_buf || (hw_prefetch_cap < 2 * 64))
	{
		hw_next_reset_locked();
		hw_next_state = HW_NEXT_FAILED;
		return;
	}

	left = hw_prefetch_buf;
	right = left + (hw_prefetch_cap / 2);

	if (hw_next_state == HW_NEXT_OPEN)
	{
		target = cur_ring_size / 2;

		if (target > (hw_prefetch_cap / 2))
		{
			target = hw_prefetch_cap / 2;
		}

		if (target <= 0)
		{
			hw_next_reset_locked();
			hw_next_state = HW_NEXT_FAILED;
			return;
		}

		if (!ADPCM_Music_Init(&hw_next_obj, hw_next_name, 2, 44100))
		{
			hw_next_reset_locked();
			hw_next_state = HW_NEXT_FAILED;
			return;
		}

		hw_next_open = true;
		hw_prefetch_len = 0;
		hw_prefetch_target = target;
		hw_next_state = HW_NEXT_READING;
		return; /* one small step per poll: open now, read next */
	}

	want = hw_prefetch_target - hw_prefetch_len;
	if (want <= 0)
	{
		hw_next_state = HW_NEXT_READY;
		return;
	}

	step = HW_PREFETCH_STEP;
	if (step > want)
	{
		step = want;
	}

	got = ADPCM_Music_ReadPlanarRaw(&hw_next_obj,
		left + hw_prefetch_len, right + hw_prefetch_len, step, 0);
	if (got <= 0)
	{
		if (hw_prefetch_len > 0)
		{
			/* File shorter than the prefetch target: everything it has
			 * is already buffered, switch still works (its EOF follows). */
			hw_next_state = HW_NEXT_READY;
		}
		else
		{
			hw_next_reset_locked();
			hw_next_state = HW_NEXT_FAILED;
		}
		return;
	}

	hw_prefetch_len += got;
	if ((hw_prefetch_len >= hw_prefetch_target) || (got < step))
	{
		hw_next_state = HW_NEXT_READY;
	}
}

/* ------------------------------------------------------------------ */
/* Callbacks                                                            */
/* ------------------------------------------------------------------ */

static void *adpcm_silence(int max_samples, int *smp_recv, qboolean just_detected)
{
	int quantum = STREAM_ALIGN_BYTES / 2; /* shorts per DMA quantum */
	int n = max_samples;

	if (n > STREAM_SCRATCH_SHORTS)
		n = STREAM_SCRATCH_SHORTS;
	if (n <= 0) {
		*smp_recv = 0;
		return NULL;
	}
	if (n < quantum) {
		memset(stream_scratch.adpcm, 0, quantum * sizeof(short));
		n = quantum;
	} else {
		n &= ~(quantum - 1);
		memset(stream_scratch.adpcm, 0, n * sizeof(short));
	}
	*smp_recv = n * 2;
	if (stream_starting)
		stream_prefill_filled += n; /* per-channel bytes == n shorts total */
	else if (!just_detected)
		stream_note_eof_silence(n);
	return stream_scratch.adpcm;
}

static void *adpcm_cb(snd_stream_hnd_t hnd, int smp_req, int *smp_recv)
{
	int max_samples = smp_req / 2; /* bytes -> 16-bit samples (all channels) */
	int n;

	(void)hnd;

	if (max_samples > STREAM_SCRATCH_SHORTS)
		max_samples = STREAM_SCRATCH_SHORTS;

	if (stream_eof)
		return adpcm_silence(max_samples, smp_recv, false);

	n = ADPCM_Music_Read(adpcm_stream, stream_scratch.adpcm, max_samples);
	if (n <= 0 && max_samples >= (STREAM_ALIGN_BYTES / 2)) {
		if (stream_loop) {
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
		} else {
			/* Shuffle mode: end of track. Fill this request with
			 * silence and report completion once the valid tail
			 * already queued in the SPU ring has been played. */
			stream_mark_eof(max_samples, 0);
			return adpcm_silence(max_samples, smp_recv, true);
		}
	}

	/* snd_stream advances its DMA write position by the returned byte count;
	 * a count that is not a multiple of STREAM_ALIGN_BYTES would desync the
	 * write position and flood "g2_dma: Unaligned g2bus DMA". Round down to
	 * the aligned boundary (drops only the sub-1024-sample tail at the loop
	 * point, which is inaudible). */
	if (n > 0 && n < (STREAM_ALIGN_BYTES / 2)) {
		memset(stream_scratch.adpcm + n, 0,
			(STREAM_ALIGN_BYTES / 2 - n) * sizeof(short));
		n = STREAM_ALIGN_BYTES / 2;
	} else {
		n &= ~(STREAM_ALIGN_BYTES / 2 - 1);
	}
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
			if (stream_loop) {
				ADPCM_Music_SeekStart(adpcm_stream);
				n = ADPCM_Music_Read(adpcm_stream, stream_scratch.adpcm, max_samples);
			} else {
				stream_mark_eof(max_samples, 0);
				return adpcm_silence(max_samples, smp_recv, true);
			}
		}
		if (n > 0 && n < (STREAM_ALIGN_BYTES / 2)) {
			memset(stream_scratch.adpcm + n, 0,
				(STREAM_ALIGN_BYTES / 2 - n) * sizeof(short));
			n = STREAM_ALIGN_BYTES / 2;
		} else if (n > 0) {
			n &= ~(STREAM_ALIGN_BYTES / 2 - 1);
		}
		if (n <= 0) {
			*smp_recv = 0;
			return NULL;
		}
	}

	if (stream_starting)
		stream_prefill_filled += n;
	*smp_recv = n * 2;
	return stream_scratch.adpcm;
}

/* Hardware-ADPCM music: copy the two planar halves straight into the AICA's
 * channel buffers. snd_stream passes the P2 (uncached) destination addresses
 * and the total byte count for both channels (size_req/2 per channel). No
 * SH-4 decode happens here; the AICA decodes the 4-bit data itself.
 *
 * NOTE: the hardware decoder state cannot be reset at a file wrap, so the
 * loop point may click once per track (the software path resets its history
 * via ADPCM_Music_SeekStart). */
static size_t adpcm_hw_cb(snd_stream_hnd_t hnd, uintptr_t left,
                          uintptr_t right, size_t size_req)
{
	int per_ch = (int)(size_req / 2);
	int got;
	int need, take;
	byte *l, *r;
	byte *pl, *pr;

	(void)hnd;
	need = take = 0;
	pl = pr = NULL;

	if (!adpcm_stream || per_ch <= 0)
		return 0;

	if (per_ch > (int)sizeof(stream_scratch.raw) / 2)
		per_ch = (int)sizeof(stream_scratch.raw) / 2;

	l = stream_scratch.raw;
	r = l + per_ch;

	if (stream_eof)
	{
		memset(l, 0, per_ch);
		memset(r, 0, per_ch);
		stream_note_eof_silence(per_ch);
		spu_memload_sq(left & 0x00FFFFFF, l, per_ch);
		if (right)
			spu_memload_sq(right & 0x00FFFFFF, r, per_ch);
		return (size_t)per_ch * 2;
	}

	got = ADPCM_Music_ReadPlanarRaw(adpcm_stream, l, r, per_ch,
		stream_loop ? 1 : 0);
	if (got < per_ch)
	{
		if (got < 0)
			got = 0;

		/* Shuffle mode: if the next track is prepared, use the tail of
		 * this fill request to start it immediately. The AICA stream
		 * keeps running (no stop, no silence gap, no ring re-prefill)
		 * and the prepared file is already open with its first chunk
		 * in RAM, so this does no big SD read in the frame either. */
		if (!stream_loop && !stream_starting &&
			(hw_next_state == HW_NEXT_READY) && hw_next_open &&
			(hw_prefetch_len > 0))
		{
			need = per_ch - got;
			take = need;
			if (take > hw_prefetch_len)
				take = hw_prefetch_len;

			pl = hw_prefetch_buf;
			pr = pl + (hw_prefetch_cap / 2);
			memcpy(l + got, pl, take);
			memcpy(r + got, pr, take);

			ADPCM_Music_CloseFile(&hw_stream_obj);
			hw_stream_obj = hw_next_obj;
			Mem_Zero(&hw_next_obj, sizeof(hw_next_obj));
			hw_next_open = false;
			adpcm_stream = &hw_stream_obj;
			if (take < hw_prefetch_len)
				ADPCM_Music_SeekPos(&hw_stream_obj, take);

			stream_loop = hw_next_loop;
			stream_eof = false;
			stream_ended = false;
			stream_drain_remaining = 0;
			hw_next_state = HW_NEXT_NONE;
			hw_next_loop = false;
			hw_prefetch_len = 0;
			hw_prefetch_target = 0;
			hw_next_name[0] = '\0';
			stream_track_switched = true;
			got += take;
		}

		if (got < per_ch)
		{
			/* Read error / short file: silence the uncovered tail so the
			 * AICA never loops stale scratch audio. With loop disabled
			 * this is the end of the track: mark it and wait for the
			 * queued tail to drain before the main thread switches to
			 * the next one. */
			if (!stream_loop)
				stream_mark_eof(per_ch, got);
			memset(l + got, 0, per_ch - got);
			memset(r + got, 0, per_ch - got);
		}
	}

	/* The callback gets P2 (0xA08xxxxx) addresses; spu_memload_sq() wants
	 * the 0x008xxxxx SPU-RAM alias. Buffers and lengths are 32-byte
	 * aligned/multiples, so the store-queue path is safe. */
	spu_memload_sq(left & 0x00FFFFFF, l, per_ch);
	if (right)
		spu_memload_sq(right & 0x00FFFFFF, r, per_ch);

	if (stream_starting)
		stream_prefill_filled += per_ch;

	return (size_t)per_ch * 2;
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
	{
		snd_stream_reinit(stream_hnd, raw_cb);
	}
	else if (mode == SRC_ADPCM_HW)
	{
		/* No get_data callback: the planar 4-bit data goes straight to
		 * the two AICA channels and the hardware decodes it. */
		snd_stream_reinit(stream_hnd, NULL);
		snd_stream_set_callback_direct(stream_hnd, adpcm_hw_cb);
	}
	else
	{
		snd_stream_reinit(stream_hnd, adpcm_cb);
	}

	/* snd_stream_start_* prefills the whole ring synchronously through the
	 * callbacks before playback begins, so any EOF seen during prefill is
	 * at ring offset stream_prefill_filled (not half a ring ahead). */
	stream_starting = true;
	stream_prefill_filled = 0;
	if (mode == SRC_ADPCM_HW)
		snd_stream_start_adpcm(stream_hnd, freq, (channels == 2));
	else if (width == 1)
		snd_stream_start_pcm8(stream_hnd, freq, (channels == 2));
	else
		snd_stream_start(stream_hnd, freq, (channels == 2));
	stream_starting = false;
	stream_prefill_filled = 0;

	snd_stream_volume(stream_hnd, stream_vol);
	active = true;
	paused = false;
}

static void music_requests_clear(void)
{
	if (!music_thread)
		return;
	mutex_lock(&req_lock);
	/* Bump the epoch so a request the thread already copied but has not
	 * executed yet is discarded (the main thread is taking the stream
	 * over synchronously, e.g. BeginCinema/RawSamples/software path). */
	music_epoch++;
	req_play = false;
	req_loop = false;
	req_seq = 0;
	req_stop = false;
	req_pause_valid = false;
	req_prepare_valid = false;
	req_prepare_loop = false;
	req_prepare_name[0] = '\0';
	mutex_unlock(&req_lock);
}

/* Stop/close the current music stream; caller holds stream_lock. */
static void stream_stop_locked(void)
{
	if (stream_hnd != SND_STREAM_INVALID && active)
		snd_stream_stop(stream_hnd);

	if (adpcm_stream) {
		if (adpcm_stream == &hw_stream_obj)
			ADPCM_Music_CloseFile(adpcm_stream);
		else
			ADPCM_Music_Close(adpcm_stream);
		adpcm_stream = NULL;
	}

	raw_head = raw_tail = raw_count = 0;
	src_mode = SRC_NONE;
	active = false;
	paused = false;
	stream_loop = true;
	stream_eof = false;
	stream_ended = false;
	stream_drain_remaining = 0;
	stream_prefill_filled = 0;
	stream_track_switched = false;
	hw_next_reset_locked();
}

/* Start a HW-ADPCM track (open + stream_realloc + prefill); caller holds
 * stream_lock. Runs in the music thread for the normal HW path so the SD
 * open/prefill no longer blocks the game frame. Uses the static
 * hw_stream_obj (ADPCM_Music_Init): no ramcast allocation from the thread. */
static qboolean stream_start_hw_locked(const char *name, qboolean loop, unsigned int seq)
{
	stream_stop_locked();

	if (!stream_realloc(music_bufsize()))
		return false;

	if (!ADPCM_Music_Init(&hw_stream_obj, name, 2, 44100))
		return false;

	adpcm_stream = &hw_stream_obj;
	stream_loop = loop;
	stream_eof = false;
	stream_ended = false;
	stream_drain_remaining = 0;
	stream_seq = seq;
	stream_start(SRC_ADPCM_HW, 44100, 2, 2);
	return true;
}

static void music_thread_process_requests(void)
{
	qboolean do_play = false;
	qboolean do_loop = false;
	qboolean do_stop = false;
	qboolean do_pause = false;
	qboolean pause_val = false;
	qboolean do_prepare = false;
	qboolean prepare_loop = false;
	unsigned int epoch;
	unsigned int seq;
	char name[MAX_OSPATH];
	char prepare_name[MAX_OSPATH];

	name[0] = '\0';
	prepare_name[0] = '\0';

	mutex_lock(&req_lock);
	epoch = music_epoch;
	seq = req_seq;
	if (req_play) {
		Q_strlcpy(name, req_name, sizeof(name));
		do_loop = req_loop;
		do_play = true;
	}
	do_stop = req_stop;
	if (req_pause_valid) {
		do_pause = true;
		pause_val = req_pause;
	}
	if (req_prepare_valid) {
		Q_strlcpy(prepare_name, req_prepare_name,
			sizeof(prepare_name));
		prepare_loop = req_prepare_loop;
		do_prepare = true;
	}
	req_play = false;
	req_loop = false;
	req_seq = 0;
	req_stop = false;
	req_pause_valid = false;
	req_prepare_valid = false;
	req_prepare_loop = false;
	req_prepare_name[0] = '\0';
	mutex_unlock(&req_lock);

	if (do_play) {
		mutex_lock(&stream_lock);
		if (epoch == music_epoch)
			stream_start_hw_locked(name, do_loop, seq);
		mutex_unlock(&stream_lock);
	} else if (do_stop) {
		mutex_lock(&stream_lock);
		if (epoch == music_epoch && src_mode == SRC_ADPCM_HW)
			stream_stop_locked();
		mutex_unlock(&stream_lock);
	}

	if (do_pause) {
		mutex_lock(&stream_lock);
		if (epoch == music_epoch && src_mode == SRC_ADPCM_HW) {
			if (pause_val) {
				if (active) {
					snd_stream_stop(stream_hnd);
					active = false;
				}
				paused = true;
			} else if (!active) {
				snd_stream_start_adpcm(stream_hnd, 44100, 1);
				snd_stream_volume(stream_hnd, stream_vol);
				active = true;
				paused = false;
			} else {
				paused = false;
			}
		}
		mutex_unlock(&stream_lock);
	}

	if (do_prepare) {
		mutex_lock(&stream_lock);
		if (epoch == music_epoch)
			hw_next_begin_locked(prepare_name, prepare_loop);
		mutex_unlock(&stream_lock);
	}
}

/* Music I/O thread: only the AICA hardware-ADPCM path (SRC_ADPCM_HW) is
 * owned by this thread. The software decoder path stays on the main thread
 * (it allocates its decode buffers via ramcast, which is not meant to be
 * used from another thread); RAW/cinema stays main-thread too. */
static void *music_io_thread(void *param)
{
	(void)param;
	CPU_SetupFPU();

	while (!music_thread_stop)
	{
		music_thread_process_requests();

		mutex_lock(&stream_lock);
		if (stream_hnd != SND_STREAM_INVALID && active &&
		    src_mode == SRC_ADPCM_HW)
		{
			if (vol_dirty) {
				int vol = stream_vol;
				snd_stream_volume(stream_hnd, vol);
				if (stream_vol == vol)
					vol_dirty = false;
			}
			snd_stream_poll(stream_hnd);
			hw_next_prefetch_locked();
		}
		mutex_unlock(&stream_lock);
		thd_sleep(MUSIC_THREAD_SLEEP_MS);
	}
	return NULL;
}

int KOS_Stream_Init(void)
{
	if (!stream_lock_inited)
	{
		mutex_init(&stream_lock, MUTEX_TYPE_RECURSIVE);
		stream_lock_inited = true;
	}

	mutex_lock(&stream_lock);
	if (stream_hnd != SND_STREAM_INVALID)
	{
		mutex_unlock(&stream_lock);
		return 0;
	}

	/* Sized init: the sep scratch must hold the largest callback quantum
	 * (32KB: music/cinema full scratch; sfx peaks at 4KB), so cap it
	 * there instead of the 64KB default -- saves 32KB of main-RAM
	 * scratch. Channels stay at 2 (stereo music/cinema needs the pair);
	 * SPU per-stream sizes come from each snd_stream_alloc bufsize and
	 * are untouched by this call. */
	if (snd_stream_init_ex(2, 32 * 1024) != 0)
	{
		mutex_unlock(&stream_lock);
		return -1;
	}

	if (!stream_realloc(music_bufsize()))
	{
		mutex_unlock(&stream_lock);
		return -1;
	}

	if (!hw_prefetch_buf)
	{
		hw_prefetch_buf = (byte *)Mem_AllocTagged(HW_PREFETCH_CAP,
			TAG_GLOBALS);
		if (hw_prefetch_buf)
			hw_prefetch_cap = HW_PREFETCH_CAP;
	}
	hw_next_reset_locked();

	mutex_lock(&req_lock);
	req_play = false;
	req_loop = false;
	req_stop = false;
	req_pause_valid = false;
	req_prepare_valid = false;
	req_prepare_loop = false;
	req_prepare_name[0] = '\0';
	req_name[0] = '\0';
	mutex_unlock(&req_lock);
	vol_dirty = false;

	/* s_music_iothread: 0 (default on DC) keeps all SD music I/O on the
	 * game thread; a separate thread can be preempted mid-SCIF-SPI block
	 * transfer by the game thread and wedge the SD. 1 restores the
	 * dedicated I/O thread when the driver/environment allows it. */
	if (!music_thread && s_music_iothread && s_music_iothread->value)
	{
		music_thread_stack = Mem_AllocTagged(MUSIC_THREAD_STACK, TAG_GLOBALS);
		if (music_thread_stack)
		{
			kthread_attr_t tattr;
			memset(&tattr, 0, sizeof(tattr));
			tattr.create_detached = 0;
			tattr.stack_size = MUSIC_THREAD_STACK;
			tattr.stack_ptr  = music_thread_stack;
			tattr.prio       = PRIO_DEFAULT;
			tattr.label      = "music";
			music_thread_stop = false;
			music_thread = thd_create_ex(&tattr, music_io_thread, NULL);
			if (!music_thread)
				music_thread_stack_free();
		}
		if (!music_thread)
			Com_Printf("KOS_Stream: music I/O thread unavailable (main-thread refill)\n");
	}

	mutex_unlock(&stream_lock);
	return 0;
}

void KOS_Stream_Shutdown(void)
{
	void *rv = NULL;

	if (!stream_lock_inited)
		return;

	/* Stop/join the music thread BEFORE destroying the stream it polls.
	 * Do not hold stream_lock while joining: the thread may be waiting
	 * for it inside its poll loop. */
	if (music_thread)
	{
		music_thread_stop = true;
		thd_join(music_thread, &rv);
		music_thread = NULL;
		music_thread_stack_free();
	}

	mutex_lock(&stream_lock);
	stream_stop_locked();
	if (stream_hnd != SND_STREAM_INVALID) {
		snd_stream_destroy(stream_hnd);
		stream_hnd = SND_STREAM_INVALID;
	}
	cur_ring_size = 0;

	mutex_lock(&req_lock);
	req_play = false;
	req_loop = false;
	req_stop = false;
	req_pause_valid = false;
	req_prepare_valid = false;
	req_prepare_loop = false;
	req_prepare_name[0] = '\0';
	mutex_unlock(&req_lock);

	snd_stream_shutdown();
	src_mode = SRC_NONE;
	active = false;
	adpcm_stream = NULL;

	if (cin_ring) {
		if (!cin_ring_on_hunk)
			Z_Free(cin_ring);
		cin_ring = NULL;
		cin_ring_on_hunk = false;
	}

	if (hw_prefetch_buf && !MEM_IsIslandPtr(hw_prefetch_buf))
	{
		Mem_Free(hw_prefetch_buf);
		hw_prefetch_buf = NULL;
		hw_prefetch_cap = 0;
	}
	mutex_unlock(&stream_lock);
}

/* Called from Mem_InvalidateHunkBuffers() before the hunk island is
 * cleared: a cinema ring living in the hunk becomes stale (the next
 * RawSamples would write into reclaimed map memory). */
void KOS_Stream_InvalidateHunkRing(void)
{
	if (!stream_lock_inited)
		return;
	mutex_lock(&stream_lock);
	if (cin_ring_on_hunk) {
		cin_ring = NULL;
		cin_ring_on_hunk = false;
		raw_head = raw_tail = raw_count = 0;
	}
	mutex_unlock(&stream_lock);
}

qboolean KOS_Stream_PlayAdpcm(const char *filename, qboolean loop)
{
	qboolean hw;

	if (!stream_lock_inited || !filename)
		return false;

	hw = (s_music_hwadpcm && s_music_hwadpcm->value) ? true : false;

	/* Normal HW path: the music thread opens/prefills/starts the track
	 * (no SD open or prefill in the game frame). Only the mailbox is
	 * touched; stream_lock is never taken here. */
	if (music_thread && hw)
	{
		mutex_lock(&req_lock);
		Q_strlcpy(req_name, filename, sizeof(req_name));
		/* Bump the epoch: discard any request the thread already copied
		 * but has not started yet (latest play wins, no A/B blip). */
		music_epoch++;
		req_seq = ++stream_gen;
		req_play = true;
		req_loop = loop;
		req_stop = false;
		req_pause_valid = false;
		req_prepare_valid = true;
		req_prepare_loop = false;
		req_prepare_name[0] = '\0';
		mutex_unlock(&req_lock);
		return true;
	}

	/* Main-thread path: software fallback, or HW fallback when the I/O
	 * thread could not be created. */
	music_requests_clear();

	mutex_lock(&stream_lock);
	if (stream_hnd == SND_STREAM_INVALID)
	{
		mutex_unlock(&stream_lock);
		return false;
	}

	stream_stop_locked();

	/* 32KB PCM16 ring for the software path; s_music_buffersize KB/channel
	 * for the AICA hardware decoder (default 16 = 0.74s). */
	if (!stream_realloc(music_bufsize()))
	{
		mutex_unlock(&stream_lock);
		return false;
	}

	if (hw)
	{
		if (!ADPCM_Music_Init(&hw_stream_obj, filename, 2, 44100))
		{
			Com_Printf("KOS_Stream: Failed to open ADPCM music %s\n",
				filename);
			mutex_unlock(&stream_lock);
			return false;
		}
		adpcm_stream = &hw_stream_obj;
	}
	else
	{
		adpcm_stream = ADPCM_Music_Open(filename, 2, 44100);
		if (!adpcm_stream)
		{
			Com_Printf("KOS_Stream: Failed to open ADPCM music %s\n",
				filename);
			mutex_unlock(&stream_lock);
			return false;
		}
	}

	stream_loop = loop;
	stream_eof = false;
	stream_ended = false;
	stream_drain_remaining = 0;
	stream_seq = ++stream_gen;
	stream_start(hw ? SRC_ADPCM_HW : SRC_ADPCM, 44100, 2, 2);
	mutex_unlock(&stream_lock);
	return true;
}

qboolean KOS_Stream_TrackEnded(void)
{
	return (stream_ended && stream_ended_seq == stream_gen);
}

qboolean KOS_Stream_TrackSwitched(void)
{
	if (!stream_track_switched)
		return false;
	stream_track_switched = false;
	return true;
}

void KOS_Stream_PrepareNext(const char *filename, qboolean loop)
{
	if (!stream_lock_inited)
		return;

	if (music_thread)
	{
		mutex_lock(&req_lock);
		if (filename && filename[0])
		{
			Q_strlcpy(req_prepare_name, filename,
				sizeof(req_prepare_name));
			req_prepare_loop = loop;
		}
		else
		{
			req_prepare_name[0] = '\0';
			req_prepare_loop = false;
		}
		req_prepare_valid = true;
		mutex_unlock(&req_lock);
		return;
	}

	mutex_lock(&stream_lock);
	hw_next_begin_locked(filename, loop);
	mutex_unlock(&stream_lock);
}

void KOS_Stream_Stop(void)
{
	if (!stream_lock_inited)
		return;

	if (music_thread &&
	    (src_mode == SRC_ADPCM_HW || src_mode == SRC_NONE))
	{
		/* HW music is owned by the music thread: post the stop instead
		 * of blocking the frame behind its SD read. Bump the epoch so a
		 * play request already copied by the thread is discarded (no
		 * brief start-then-stop blip). */
		mutex_lock(&req_lock);
		music_epoch++;
		stream_gen++;
		req_play = false;
		req_stop = true;
		req_pause_valid = false;
		req_prepare_valid = true;
		req_prepare_loop = false;
		req_prepare_name[0] = '\0';
		mutex_unlock(&req_lock);
		return;
	}

	music_requests_clear();

	mutex_lock(&stream_lock);
	stream_gen++;
	stream_stop_locked();
	mutex_unlock(&stream_lock);
}

void KOS_Stream_Pause(qboolean pause)
{
	if (!stream_lock_inited)
		return;

	if (music_thread &&
	    (src_mode == SRC_ADPCM_HW || src_mode == SRC_NONE))
	{
		/* Resume must not prefill the ring in the game frame either:
		 * let the music thread do the stop/start. */
		mutex_lock(&req_lock);
		req_pause_valid = true;
		req_pause = pause;
		mutex_unlock(&req_lock);
		return;
	}

	music_requests_clear();

	mutex_lock(&stream_lock);
	if (stream_hnd == SND_STREAM_INVALID || src_mode == SRC_NONE)
	{
		mutex_unlock(&stream_lock);
		return;
	}

	if (pause) {
		if (active) {
			snd_stream_stop(stream_hnd);
			active = false;
		}
		paused = true;
		mutex_unlock(&stream_lock);
		return;
	}

	/* Resume: without the paused gate a repeat resume would restart an
	 * active stream (rewinding the ring and advancing the music file). The
	 * old !active early-return also dropped every resume after a pause. */
	if (!paused)
	{
		mutex_unlock(&stream_lock);
		return;
	}
	paused = false;

	if (!active)
	{
		if (src_mode == SRC_ADPCM_HW) {
			snd_stream_start_adpcm(stream_hnd, 44100, 1);
		} else if (src_mode == SRC_ADPCM) {
			snd_stream_start(stream_hnd, 44100, 1);
		} else if (src_mode == SRC_RAW) {
			if (raw_width == 1)
				snd_stream_start_pcm8(stream_hnd, raw_rate, (raw_channels == 2));
			else
				snd_stream_start(stream_hnd, raw_rate, (raw_channels == 2));
		}
		active = true;
	}

	snd_stream_volume(stream_hnd, stream_vol);
	mutex_unlock(&stream_lock);
}

void KOS_Stream_SetVolume(float volume)
{
	int vol;

	if (volume > 1.0f) volume = 1.0f;
	if (volume < 0.0f) volume = 0.0f;
	vol = (int)(255.0f * volume);

	if (!stream_lock_inited)
	{
		stream_vol = vol;
		return;
	}

	if (music_thread)
	{
		/* Never block the frame behind the music thread's SD read: for
		 * HW music store the target and let the thread apply it on its
		 * next poll/start. Main-owned software/RAW streams apply now. */
		if (src_mode == SRC_ADPCM_HW || src_mode == SRC_NONE)
		{
			stream_vol = vol;
			vol_dirty = true;
			return;
		}
		mutex_lock(&stream_lock);
		stream_vol = vol;
		if (stream_hnd != SND_STREAM_INVALID && active)
			snd_stream_volume(stream_hnd, stream_vol);
		vol_dirty = false;
		mutex_unlock(&stream_lock);
		return;
	}

	mutex_lock(&stream_lock);
	stream_vol = vol;
	if (stream_hnd != SND_STREAM_INVALID && active)
		snd_stream_volume(stream_hnd, stream_vol);
	mutex_unlock(&stream_lock);
}

void KOS_Stream_Poll(void)
{
	if (!stream_lock_inited)
		return;

	/* The music I/O thread owns the hardware-ADPCM poll. Main thread
	 * only polls RAW (cinema), the software ADPCM fallback, or
	 * everything when the thread could not be created. Read src_mode
	 * without the lock on purpose: S_Update must never wait behind the
	 * thread's slow SD read. */
	if (music_thread &&
	    (src_mode == SRC_ADPCM_HW || src_mode == SRC_NONE))
		return;

	mutex_lock(&stream_lock);
	if (stream_hnd != SND_STREAM_INVALID && active)
	{
		snd_stream_poll(stream_hnd);
		if (src_mode == SRC_ADPCM_HW)
			hw_next_prefetch_locked();
	}
	mutex_unlock(&stream_lock);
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
		if (cur_ring_size == bufsize) {
			if (active)
				snd_stream_stop(stream_hnd);
			return true;
		}
		if (active)
			snd_stream_stop(stream_hnd);
		snd_stream_destroy(stream_hnd);
		stream_hnd = SND_STREAM_INVALID;
		cur_ring_size = 0;
	}

	stream_hnd = snd_stream_alloc(adpcm_cb, bufsize);
	if (stream_hnd == SND_STREAM_INVALID)
		return false;
	cur_ring_size = bufsize;
	return true;
}

qboolean KOS_Stream_BeginCinema(void)
{
	if (!stream_lock_inited)
		return false;

	music_requests_clear();
	mutex_lock(&stream_lock);

	/* SCR_PlayCinematic entry ran Music_Stop, so the stream should be
	 * idle; stop defensively anyway. Destroying a live handle in
	 * stream_realloc below would orphan SPU state. */
	stream_gen++;
	stream_stop_locked();

	/* Cinema audio ring: hunk when roomy (nearly free during cinematic
	 * servers), TAG_CINEMATIC heap otherwise. Freed (heap) or abandoned
	 * for the next hunk clear (hunk) in EndCinema. Silent movie if both
	 * fail. */
	if (cin_ring && !cin_ring_on_hunk) {
		Z_Free(cin_ring);
		cin_ring = NULL;
	}
	/* A hunk-backed ring is kept across movies until the next hunk clear
	 * (KOS_Stream_InvalidateHunkRing) so repeated cinematics don't leak
	 * 256 KB each. */
	if (!cin_ring) {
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
	}

	if (!stream_realloc(KOS_STREAM_CINEMA_BUFSIZE)) {
		/* Best effort: restore the default buffer so audio keeps working. */
		stream_realloc(music_bufsize());
		mutex_unlock(&stream_lock);
		return false;
	}

	mutex_unlock(&stream_lock);
	return true;
}

void KOS_Stream_EndCinema(void)
{
	if (!stream_lock_inited)
		return;

	music_requests_clear();
	mutex_lock(&stream_lock);

	/* Stop the SPU stream BEFORE stream_realloc destroys its handle
	 * below (a live destroy orphans SPU state and leaks the slot;
	 * repeated movies would wedge the pool). */
	stream_gen++;
	stream_stop_locked();

	if (cin_ring && !cin_ring_on_hunk) {
		Z_Free(cin_ring);
		cin_ring = NULL;
	}
	/* Hunk-backed ring stays cached for reuse until the next map clear. */

	stream_realloc(music_bufsize());
	mutex_unlock(&stream_lock);
}

void KOS_Stream_RawSamples(int samples, int rate, int width, int channels,
                           const byte *data, float volume)
{
	int bytes;
	int head;
	(void)volume;

	if (!stream_lock_inited)
		return;

	music_requests_clear();
	mutex_lock(&stream_lock);

	if (stream_hnd == SND_STREAM_INVALID || samples <= 0)
	{
		mutex_unlock(&stream_lock);
		return;
	}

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
			{
				mutex_unlock(&stream_lock);
				return;
			}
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
		paused = false;
	}

	bytes = samples * width * channels;
	if (bytes <= 0 || bytes > RAW_RING_BYTES)
	{
		mutex_unlock(&stream_lock);
		return;
	}

	/* Drop the chunk if the ring is full (severe stall); never backlog. */
	if (raw_count + bytes > RAW_RING_BYTES)
	{
		mutex_unlock(&stream_lock);
		return;
	}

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
	if (!active && !paused && raw_count >= RAW_START_THRESHOLD)
		stream_start(SRC_RAW, rate, width, channels);
	mutex_unlock(&stream_lock);
}