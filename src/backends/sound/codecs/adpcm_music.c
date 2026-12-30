/*
 * Makroncast - adpcm_music.c
 *
 * ADPCM streaming decoder for music files.
 * Decodes 4-bit Yamaha/AICA ADPCM to 16-bit PCM for OpenAL streaming.
 * Supports both mono and stereo interleaved formats.
 *
 * Stereo interleaving matches ffmpeg adpcm_yamaha output / KOS format 0x20:
 *   Byte 0: L1 (high), R1 (low)
 *   Byte 1: L2 (high), R2 (low)
 * Each byte = 2 nibbles; 2 bytes = 4 ADPCM samples (2 per channel).
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "../../../client/header/client.h"
#include "../../hal_fs.h"
#include "adpcm_music.h"

#define CLAMP(x, low, high) (((x) > (high)) ? (high) : (((x) < (low)) ? (low) : (x)))

static const int16_t ymz_step_table[8] = {
	230, 230, 230, 230, 307, 409, 512, 614
};

static inline int16_t ymz_decode_step(uint8_t step, int16_t *history, int16_t *step_size)
{
	int sign  = step & 8;
	int delta = step & 7;
	int diff, newval, nstep;

	diff = ((1 + (delta << 1)) * *step_size) >> 3;
	diff = CLAMP(diff, 0, 32767);

	newval = *history;
	if (sign) newval -= diff;
	else      newval += diff;
	newval = CLAMP(newval, -32768, 32767);

	nstep = (ymz_step_table[delta] * *step_size) >> 8;
	*step_size = CLAMP(nstep, 127, 24576);
	*history = (int16_t)newval;

	return (int16_t)newval;
}

static inline void decode_byte(uint8_t byte, int16_t *out, int16_t *history, int16_t *step_size)
{
	int8_t nib0 = (int8_t)(byte << 4) >> 4;
	int8_t nib1 = (int8_t)byte >> 4;

	/* NOTE: no history*254/256 "high pass" here. The reference KOS/superctr
	 * decoder applies one, but the wav2adpcm encoder that produced every
	 * shipped .adpcm does NOT model it, so encoder and decoder stop being
	 * inverses: the leak shows up as accumulated error (~13 dB SNR loss on
	 * a 1 kHz tone, 7-20 dB in the audible band). We decode to PCM in
	 * software (AICA gets PCM), so there is no hardware behaviour to match;
	 * omitting the leak keeps decode == encode and restores the bass.
	 * See adpcm_sfx.c for the same change in the SFX decoders. */
	out[0] = ymz_decode_step((uint8_t)nib0, history, step_size);
	out[1] = ymz_decode_step((uint8_t)nib1, history, step_size);
}

int ADPCM_Music_Init(adpcm_stream_t *s, const char *filename, int channels, int rate)
{
	if (!s || !filename)
		return 0;

	Mem_Zero(s, sizeof(*s));
	s->channels = channels;
	s->rate = rate;
	s->history[0] = 0;
	s->history[1] = 0;
	s->step_size[0] = 127;
	s->step_size[1] = 127;

	s->file = IO_FOpen(filename, "rb");
	if (!s->file)
		return 0;

	IO_FSeek(s->file, 0, SEEK_END);
	s->file_size = IO_FTell(s->file);
	s->half = (channels == 2) ? (int)(s->file_size / 2) : (int)s->file_size;
	IO_FSeek(s->file, 0, SEEK_SET);

	return 1;
}

adpcm_stream_t *ADPCM_Music_Open(const char *filename, int channels, int rate)
{
	adpcm_stream_t *s = (adpcm_stream_t *)Z_TagMalloc(sizeof(*s), TAG_SOUND);
	if (!s) return NULL;

	if (!ADPCM_Music_Init(s, filename, channels, rate)) {
		Z_Free(s);
		return NULL;
	}

	return s;
}

int ADPCM_Music_Read(adpcm_stream_t *s, short *pcm, int max_samples)
{
	if (!s || !s->file) return 0;

	long pos = IO_FTell(s->file);
	if (pos >= s->half) return 0;

	int max_read = (max_samples + 1) / (2 * s->channels); /* bytes per channel */
	if (max_read > 4096) max_read = 4096;

	int to_read = max_read;
	if (pos + to_read > s->half)
		to_read = s->half - pos;
	if (to_read <= 0) return 0;

	static mem_buffer_t adpcm_buf_handle = NULL;
	static mem_buffer_t adpcm_buf_r_handle = NULL;
	static mem_buffer_t adpcm_dec_handle = NULL;
	static mem_buffer_t adpcm_dec_r_handle = NULL;

	if (!adpcm_buf_handle)
		adpcm_buf_handle = Mem_BufferCreateDynamic("adpcm_buf", 4096, 0, TAG_SOUND);
	if (!adpcm_dec_handle)
		adpcm_dec_handle = Mem_BufferCreateDynamic("adpcm_dec", 8192 * sizeof(int16_t), 0, TAG_SOUND);
	if (s->channels == 2)
	{
		if (!adpcm_buf_r_handle)
			adpcm_buf_r_handle = Mem_BufferCreateDynamic("adpcm_buf_r", 4096, 0, TAG_SOUND);
		if (!adpcm_dec_r_handle)
			adpcm_dec_r_handle = Mem_BufferCreateDynamic("adpcm_dec_r", 8192 * sizeof(int16_t), 0, TAG_SOUND);
	}

	uint8_t *buf = Mem_BufferData(adpcm_buf_handle);
	uint8_t *buf_r = (s->channels == 2) ? Mem_BufferData(adpcm_buf_r_handle) : NULL;
	if (!buf || (s->channels == 2 && !buf_r))
		return 0;

	/* Read left (or mono) channel.
	 * Small reads on purpose: a 16 KB per-half read-ahead cache
	 * concentrated I/O into periodic ~100 ms hitches on blocking
	 * storage (serial SD), worse than spread small reads. Worst-case
	 * frame time matters here, not average throughput. */
	IO_FSeek(s->file, pos, SEEK_SET);
	if ((int)IO_FRead(buf, 1, to_read, s->file) != to_read)
		return 0;

	if (s->channels == 2)
	{
		IO_FSeek(s->file, pos + s->half, SEEK_SET);
		if ((int)IO_FRead(buf_r, 1, to_read, s->file) != to_read)
			return 0;
	}

	/* Advance file position for next call */
	IO_FSeek(s->file, pos + to_read, SEEK_SET);

	/* Decode left/mono channel */
	int16_t *dec = Mem_BufferData(adpcm_dec_handle);
	if (!dec)
		return 0;
	int16_t hist = s->history[0];
	int16_t step = s->step_size[0];
	int dec_count = 0;
	for (int i = 0; i < to_read; i++)
	{
		decode_byte(buf[i], dec + dec_count, &hist, &step);
		dec_count += 2;
	}
	s->history[0] = hist;
	s->step_size[0] = step;

	if (s->channels == 2)
	{
		int16_t *dec_r = Mem_BufferData(adpcm_dec_r_handle);
		if (!dec_r)
			return 0;
		int dec_r_count = 0;
		int16_t hist = s->history[1];
		int16_t step = s->step_size[1];
		for (int i = 0; i < to_read; i++)
		{
			decode_byte(buf_r[i], dec_r + dec_r_count, &hist, &step);
			dec_r_count += 2;
		}
		s->history[1] = hist;
		s->step_size[1] = step;

		int written = 0;
		int limit = (dec_count < dec_r_count) ? dec_count : dec_r_count;
		/* Fill exactly to max_samples when data allows: KOS snd_stream
		 * advances last_write_pos by what we return, so a systematic
		 * shortfall drives the wrap branch into sub-quantum requests
		 * (see adpcm_cb). Buffers hold max_samples by contract. */
		for (int i = 0; i < limit && written + 2 <= max_samples; i++)
		{
			pcm[written++] = dec[i];
			pcm[written++] = dec_r[i];
		}
		return written;
	}
	else
	{
		int copy = (dec_count < max_samples) ? dec_count : max_samples;
		CPU_Memcpy32(pcm, dec, copy * sizeof(short));
		return copy;
	}
}

/* Read n bytes from one planar half [base, base+half), wrapping to base at
 * the end when loop != 0. The AICA's decoder state cannot be reset at the
 * wrap, but the byte stream stays contiguous (no truncation). */
static int read_half_wrap(FILE *f, long base, long pos, uint8_t *dst, int n, long half, int loop)
{
	int first = n;

	if (loop)
	{
		if (pos >= half)
			pos = 0;
		if (pos + first > half)
			first = (int)(half - pos);
	}
	else
	{
		long avail = half - pos;
		if (avail <= 0)
			return 0;
		if (first > (int)avail)
			first = (int)avail;
	}

	if (first > 0)
	{
		IO_FSeek(f, base + pos, SEEK_SET);
		if ((int)IO_FRead(dst, 1, first, f) != first)
			return 0;
	}
	if (loop && first < n)
	{
		int rest = n - first;
		IO_FSeek(f, base, SEEK_SET);
		if ((int)IO_FRead(dst + first, 1, rest, f) != rest)
			return 0;
	}
	return loop ? n : first;
}

int ADPCM_Music_ReadPlanarRaw(adpcm_stream_t *s, void *left, void *right, int bytes, int loop)
{
	long pos;
	int to_read;

	if (!s || !s->file || bytes <= 0 || s->half <= 0)
		return 0;
	if (bytes > s->half)
		bytes = s->half;

	pos = IO_FTell(s->file);
	if (pos < 0 || pos >= s->half)
	{
		if (!loop)
			return 0;
		pos = 0;
	}

	to_read = bytes;
	if (!loop)
	{
		long avail = s->half - pos;
		if (avail <= 0)
			return 0;
		if (to_read > (int)avail)
			to_read = (int)avail;
	}

	if (!read_half_wrap(s->file, 0, pos, (uint8_t *)left, to_read, s->half, loop))
		return 0;
	if (s->channels == 2 &&
	    !read_half_wrap(s->file, s->half, pos, (uint8_t *)right, to_read, s->half, loop))
		return 0;

	pos += to_read;
	if (loop && pos >= s->half)
		pos -= s->half;
	IO_FSeek(s->file, pos, SEEK_SET);

	return to_read;
}

void ADPCM_Music_SeekPos(adpcm_stream_t *s, long pos)
{
	if (!s || !s->file || pos < 0)
		return;
	if (pos > s->half)
		pos = s->half;
	IO_FSeek(s->file, pos, SEEK_SET);
}

void ADPCM_Music_SeekStart(adpcm_stream_t *s)
{
	if (!s || !s->file) return;
	ADPCM_Music_SeekPos(s, 0);
	s->history[0] = 0;
	s->history[1] = 0;
	s->step_size[0] = 127;
	s->step_size[1] = 127;
}

void ADPCM_Music_CloseFile(adpcm_stream_t *s)
{
	if (!s) return;
	if (s->file) {
		IO_FClose(s->file);
		s->file = NULL;
	}
	Mem_Zero(s, sizeof(*s));
}

void ADPCM_Music_Close(adpcm_stream_t *s)
{
	if (!s) return;
	ADPCM_Music_CloseFile(s);
	Z_Free(s);
}
