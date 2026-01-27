/*
 * adpcm_tester.c
 * Exact copy of Quake 2 Dreamcast ADPCM algorithm for verification on Host PC.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

// --- ADPCM Logic from sound.c ---

static const int adpcm_step_table[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34,
	37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
	157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494,
	544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552,
	1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
	4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
	12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086,
	29794, 32767
};

static const int adpcm_index_table[16] = {
	-1, -1, -1, -1, 2, 4, 6, 8,
	-1, -1, -1, -1, 2, 4, 6, 8
};

static int encode_adpcm_sample(short sample, int *signal, int *step_index) {
	int diff, step, nibble;

	step = adpcm_step_table[*step_index];
	diff = sample - *signal;
	nibble = 0;

	if (diff < 0) {
		nibble = 8;
		diff = -diff;
	}

	if (diff >= step) {
		nibble |= 4;
		diff -= step;
	}
	step >>= 1;
	if (diff >= step) {
		nibble |= 2;
		diff -= step;
	}
	step >>= 1;
	if (diff >= step) {
		nibble |= 1;
		diff -= step;
	}

	/* Predictor update matches AICA hardware implementation */
	diff = 0;
	step = adpcm_step_table[*step_index];
	if (nibble & 4) diff += step;
	if (nibble & 2) diff += step >> 1;
	if (nibble & 1) diff += step >> 2;
	diff += step >> 3;

	if (nibble & 8) *signal -= diff;
	else *signal += diff;

	if (*signal > 32767) *signal = 32767;
	else if (*signal < -32768) *signal = -32768;

	*step_index += adpcm_index_table[nibble];
	if (*step_index < 0) *step_index = 0;
	if (*step_index > 88) *step_index = 88;

	return nibble & 0x0F;
}

// Decode logic (Inverse of encode)
static short decode_adpcm_sample(int nibble, int *signal, int *step_index) {
    int diff, step;
    
    step = adpcm_step_table[*step_index];
    diff = 0;
    
    if (nibble & 4) diff += step;
    if (nibble & 2) diff += step >> 1;
    if (nibble & 1) diff += step >> 2;
    diff += step >> 3;

    if (nibble & 8) *signal -= diff;
    else *signal += diff;

    if (*signal > 32767) *signal = 32767;
    else if (*signal < -32768) *signal = -32768;

    *step_index += adpcm_index_table[nibble];
    if (*step_index < 0) *step_index = 0;
    if (*step_index > 88) *step_index = 88;

    return (short)*signal;
}

// --- Harness ---

typedef struct {
    char chunkId[4];
    uint32_t chunkSize;
    char format[4];
    char subchunk1Id[4];
    uint32_t subchunk1Size;
    uint16_t audioFormat;
    uint16_t numChannels;
    uint32_t sampleRate;
    uint32_t byteRate;
    uint16_t blockAlign;
    uint16_t bitsPerSample;
} wav_header_t;

int main(int argc, char **argv) {
    if (argc < 3) {
        printf("Usage: %s <input.wav> <output.wav>\n", argv[0]);
        return 1;
    }

    FILE *in = fopen(argv[1], "rb");
    if (!in) { printf("Error opening input %s\n", argv[1]); return 1; }

    // Read Header
    wav_header_t header;
    fread(&header, sizeof(wav_header_t), 1, in);

    // Basic Validation
    if (memcmp(header.chunkId, "RIFF", 4) != 0 || memcmp(header.format, "WAVE", 4) != 0) {
        printf("Invalid WAV Header: Not RIFF/WAVE\n");
        fclose(in); return 255;
    }

    // Find Data Chunk (Skip chunks until 'data')
    char chunkTag[4];
    uint32_t chunkSize;
    
    // We already read fmt chunk (implied in struct, but safe iteration is better)
    // Let's iterate chunks properly.
    fseek(in, 12, SEEK_SET); // Skip RIFF header
    
    int data_offset = 0;
    int data_size = 0;
    
    while (fread(chunkTag, 1, 4, in) == 4) {
        fread(&chunkSize, 4, 1, in);
        if (memcmp(chunkTag, "data", 4) == 0) {
            data_offset = ftell(in);
            data_size = chunkSize;
            break;
        }
        fseek(in, chunkSize, SEEK_CUR);
    }

    if (data_size == 0) {
        printf("Error: No data chunk found\n");
        fclose(in); return 1;
    }

    // Read PCM Data
    // Assuming 16-bit Mono for simplicity of test (Quake 2 sounds mostly this)
    if (header.bitsPerSample != 16 || header.numChannels != 1) {
        printf("Skipping %s: Not 16-bit Mono (Got %d-bit %d-ch)\n", argv[1], header.bitsPerSample, header.numChannels);
        fclose(in); return 200; // Special code for skip
    }

    int samples = data_size / 2;
    short *pcm_buf = malloc(data_size);
    fseek(in, data_offset, SEEK_SET);
    fread(pcm_buf, 1, data_size, in);
    fclose(in);

    // Compress
    int adpcm_len = samples / 2; // 4 bits per sample = 0.5 bytes
    uint8_t *adpcm_buf = malloc(adpcm_len + 16);
    
    int signal = 0;
    int step_index = 0;
    
    for (int i = 0; i < samples; i += 2) {
        int s1 = pcm_buf[i];
        int s2 = (i+1 < samples) ? pcm_buf[i+1] : 0;
        
        int nib1 = encode_adpcm_sample(s1, &signal, &step_index);
        int nib2 = encode_adpcm_sample(s2, &signal, &step_index);
        
        // High Nibble = S1, Low Nibble = S2 (Standard AICA/Yamaha)
        // Wait, my code in sound.c:
        // *packed_data++ = (nib1 << 4) | (nib2 & 0x0F); 
        // Yes, High=First.
        
        adpcm_buf[i/2] = (nib1 << 4) | (nib2 & 0x0F);
    }

    // Decompress (Verify)
    short *out_pcm = malloc(data_size);
    signal = 0;
    step_index = 0;
    
    for (int i = 0; i < samples; i += 2) {
        uint8_t byte = adpcm_buf[i/2];
        int nib1 = (byte >> 4) & 0x0F;
        int nib2 = byte & 0x0F;
        
        out_pcm[i] = decode_adpcm_sample(nib1, &signal, &step_index);
        if (i+1 < samples)
            out_pcm[i+1] = decode_adpcm_sample(nib2, &signal, &step_index);
    }

    // Write Output WAV
    FILE *out = fopen(argv[2], "wb");
    fwrite(&header, sizeof(wav_header_t), 1, out); // Copy header (lazy)
    
    // Fix chunks if we iterated?
    // We just write a standard header
    fseek(out, 0, SEEK_SET);
    struct {
        char riff[4]; uint32_t size; char wave[4];
        char fmt[4]; uint32_t fsize; uint16_t tag; uint16_t ch; uint32_t rate; uint32_t brat; uint16_t ba; uint16_t bits;
        char data[4]; uint32_t dsize;
    } out_hdr;
    
    memcpy(out_hdr.riff, "RIFF", 4);
    out_hdr.size = 36 + data_size;
    memcpy(out_hdr.wave, "WAVE", 4);
    memcpy(out_hdr.fmt, "fmt ", 4);
    out_hdr.fsize = 16;
    out_hdr.tag = 1;
    out_hdr.ch = 1;
    out_hdr.rate = header.sampleRate;
    out_hdr.brat = header.sampleRate * 2;
    out_hdr.ba = 2;
    out_hdr.bits = 16;
    memcpy(out_hdr.data, "data", 4);
    out_hdr.dsize = data_size;
    
    fwrite(&out_hdr, sizeof(out_hdr), 1, out);
    fwrite(out_pcm, 1, data_size, out);
    fclose(out);

    free(pcm_buf);
    free(adpcm_buf);
    free(out_pcm);

    printf("Processed %s -> %s (Rate: %d)\n", argv[1], argv[2], header.sampleRate);
    return 0;
}
