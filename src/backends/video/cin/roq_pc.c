#include "../../../common/header/common.h"
#include "../../../client/header/client.h"
#include "../../../client/sound/header/sound.h"
#include "../ref.h"
#include "header/local.h"

#define MAX_BUF_SIZE 65536
#define ROQ_CODEBOOK_SIZE 256

static int roq_width, roq_height;
static int roq_stride, roq_tex_h;
static unsigned short *frame[2];
static int cur_frame;
static unsigned short cb2x2[ROQ_CODEBOOK_SIZE][4];
static unsigned short cb4x4[ROQ_CODEBOOK_SIZE][16];
static fileHandle_t fh;
static int file_size;
static short sqrTable[260];

static byte roq_chunk_data[MAX_BUF_SIZE];
static short roq_audio_buf[65536 * 2];

static int unpack_quad_codebook(byte *buf, int size, int arg) {
	int y[4], yp, u, v, r, g, b;
	int c2 = (arg >> 8) & 0xFF;
	int c4 = arg & 0xFF;
	if (!c2) c2 = ROQ_CODEBOOK_SIZE;
	if (!c4 && c2 * 6 < size) c4 = ROQ_CODEBOOK_SIZE;
	if (c2 * 6 + c4 * 4 != size) return -1;
	for (int i = 0; i < c2; i++) {
		for (int j = 0; j < 4; j++) y[j] = *buf++;
		u = *buf++; v = *buf++;
		for (int j = 0; j < 4; j++) {
			yp = (int)((y[j] - 16) * 1.164f);
			r = (yp + (int)(1.596f * (v - 128))) / 8;
			if (r < 0) r = 0;
			if (r > 31) r = 31;
			g = (yp - (int)(0.813f * (v - 128)) - (int)(0.391f * (u - 128))) / 4;
			if (g < 0) g = 0;
			if (g > 63) g = 63;
			b = (yp + (int)(2.018f * (u - 128))) / 8;
			if (b < 0) b = 0;
			if (b > 31) b = 31;
			cb2x2[i][j] = (unsigned short)((r << 11) | (g << 5) | b);
		}
	}
	for (int i = 0; i < c4; i++)
		for (int j = 0; j < 4; j++) {
			unsigned short *v2 = cb2x2[*buf++];
			unsigned short *v4 = cb4x4[i] + (j/2)*8 + (j%2)*2;
			v4[0] = v2[0]; v4[1] = v2[1]; v4[4] = v2[2]; v4[5] = v2[3];
		}
	return 0;
}

static int unpack_vq(byte *buf, int size, int mx, int my) {
	int mb_w = roq_width / 16, mb_h = roq_height / 16;
	unsigned short *this_f, *last_f;
	int idx = 0, mode_set = 0, mode_count = 0;

	cur_frame = !cur_frame;
	this_f = frame[cur_frame];
	last_f = frame[!cur_frame];

	for (int mby = 0; mby < mb_h; mby++) {
		int line_off = mby * 16 * roq_stride;
		for (int mbx = 0; mbx < mb_w; mbx++) {
			int mb_off = line_off + mbx * 16;
			for (int blk = 0; blk < 4; blk++) {
				int blk_off = mb_off + (blk/2)*8*roq_stride + (blk%2)*8;
				if (mode_count == 0) {
					if (idx >= size) return -1;
					mode_set = buf[idx] | (buf[idx+1] << 8);
					idx += 2; mode_count = 16;
				}
				mode_count -= 2;
				int mode = (mode_set >> mode_count) & 3;
				switch (mode) {
				case 0: break;
				case 1: {
					if (idx >= size) return -1;
					byte db = buf[idx++];
					int mvx = 8 - (db >> 4) - mx;
					int mvy = 8 - (db & 0xF) - my;
					unsigned short *src = last_f + blk_off + mvy * roq_stride + mvx;
					unsigned short *dst = this_f + blk_off;
					for (int i = 0; i < 8; i++) {
						for (int j = 0; j < 8; j++) dst[j] = src[j];
						src += roq_stride; dst += roq_stride;
					}
					break;
				}
				case 2: {
					if (idx >= size) return -1;
					unsigned short *vec = cb4x4[buf[idx++]];
					for (int i = 0; i < 16; i++) {
						unsigned short *p = this_f + blk_off + (i/4)*2*roq_stride + (i%4)*2;
						p[0] = p[1] = p[roq_stride] = p[roq_stride+1] = vec[i];
					}
					break;
				}
				case 3:
					for (int sb = 0; sb < 4; sb++) {
						int sb_off = blk_off + (sb/2)*4*roq_stride + (sb%2)*4;
						if (mode_count == 0) {
							if (idx >= size) return -1;
							mode_set = buf[idx] | (buf[idx+1] << 8);
							idx += 2; mode_count = 16;
						}
						mode_count -= 2;
						int sm = (mode_set >> mode_count) & 3;
						switch (sm) {
						case 0: break;
						case 1: {
							if (idx >= size) return -1;
							byte db = buf[idx++];
							int mvx = 8 - (db >> 4) - mx;
							int mvy = 8 - (db & 0xF) - my;
							unsigned short *src = last_f + sb_off + mvy * roq_stride + mvx;
							unsigned short *dst = this_f + sb_off;
							for (int i = 0; i < 4; i++) {
								for (int j = 0; j < 4; j++) dst[j] = src[j];
								src += roq_stride; dst += roq_stride;
							}
							break;
						}
						case 2: {
							if (idx >= size) return -1;
							unsigned int *vec32 = (unsigned int*)cb4x4[buf[idx++]];
							unsigned int *dst32 = (unsigned int*)this_f + sb_off/2;
							int s32 = roq_stride/2;
							for (int i = 0; i < 4; i++) {
								dst32[0] = vec32[0]; dst32[1] = vec32[1];
								dst32 += s32; vec32 += 2;
							}
							break;
						}
						case 3: {
							if (idx+3 >= size) return -1;
							unsigned short *p = this_f + sb_off;
							for (int i = 0; i < 4; i++) {
								unsigned short *v = cb2x2[buf[idx++]];
								p[(i/2)*2*roq_stride + (i%2)*2 + 0] = v[0];
								p[(i/2)*2*roq_stride + (i%2)*2 + 1] = v[1];
								p[(i/2)*2*roq_stride + (i%2)*2 + roq_stride+0] = v[2];
								p[(i/2)*2*roq_stride + (i%2)*2 + roq_stride+1] = v[3];
							}
							break;
						}
						}
					}
					break;
				}
			}
		}
	}
	return 0;
}

static qboolean roq_open(const char *filename) {
	int sz = FS_FOpenFile(filename, &fh, false);
	if (sz <= 0) return false;
	file_size = sz;

	for (int i = 0; i < 128; i++) {
		sqrTable[i] = i * i;
		sqrTable[i + 128] = -(i * i);
	}

	byte hdr[8];
	if (FS_Read(hdr, 8, fh) != 8) { FS_FCloseFile(fh); return false; }
	int sig = hdr[0] | (hdr[1] << 8);
	if (sig != 0x1084) { FS_FCloseFile(fh); return false; }

	byte chunk[8];
	while (FS_Read(chunk, 8, fh) == 8) {
		int cid = chunk[0] | (chunk[1] << 8);
		int csize = chunk[2] | (chunk[3] << 8) | (chunk[4] << 16);
		if (csize > MAX_BUF_SIZE) { FS_FCloseFile(fh); return false; }

		if (FS_Read(roq_chunk_data, csize, fh) != csize) { FS_FCloseFile(fh); return false; }

		if (cid == 0x1001) {
			roq_width = roq_chunk_data[0] | (roq_chunk_data[1] << 8);
			roq_height = roq_chunk_data[2] | (roq_chunk_data[3] << 8);
			if ((roq_width & 0xF) || (roq_height & 0xF)) { FS_FCloseFile(fh); return false; }
			/* Internal decode frames use exact (non-POT-padded) dimensions: the
			   display path copies from them into the player's compact 320x240
			   buffers (roq_read_frame), so the POT padding was pure waste. For
			   a 320x240 video this shrinks the 2 frame buffers from 512 KB to
			   ~307 KB (-205 KB of the cinematic's zone footprint). */
			roq_stride = roq_width;
			roq_tex_h = roq_height;
			frame[0] = (unsigned short*)Z_TagMalloc(roq_tex_h * roq_stride * 2, TAG_CINEMATIC);
			frame[1] = (unsigned short*)Z_TagMalloc(roq_tex_h * roq_stride * 2, TAG_CINEMATIC);
			if (!frame[0] || !frame[1]) { FS_FCloseFile(fh); return false; }
			Mem_Zero(frame[0], roq_tex_h * roq_stride * 2);
			Mem_Zero(frame[1], roq_tex_h * roq_stride * 2);
			cur_frame = 0;
			cin_decoder_roq.width = roq_width;
			cin_decoder_roq.height = roq_height;
			cin_decoder_roq.fps = 25;
			cin_decoder_roq.color_bits = 16;
			return true;
		}
	}

	FS_FCloseFile(fh);
	return false;
}

static void roq_close(void) {
	if (frame[0]) { Z_Free(frame[0]); frame[0] = NULL; }
	if (frame[1]) { Z_Free(frame[1]); frame[1] = NULL; }
	if (fh) { FS_FCloseFile(fh); fh = 0; }
}

static byte *roq_read_frame(byte *target) {
	if (!fh) return NULL;

	byte chunk[8];
	while (FS_Read(chunk, 8, fh) == 8) {
		int cid = chunk[0] | (chunk[1] << 8);
		int csize = chunk[2] | (chunk[3] << 8) | (chunk[4] << 16);
		int carg = chunk[6] | (chunk[7] << 8);
		if (csize > MAX_BUF_SIZE) return NULL;

		if (FS_Read(roq_chunk_data, csize, fh) != csize) return NULL;

		switch (cid) {
		case 0x1002:
			if (unpack_quad_codebook(roq_chunk_data, csize, carg)) return NULL;
			break;
		case 0x1011:
			if (unpack_vq(roq_chunk_data, csize, (carg>>8)&0xFF, carg&0xFF)) return NULL;
			{
				unsigned short *src = frame[cur_frame];
				unsigned short *dst = (unsigned short*)target;
				for (int y = 0; y < roq_height; y++)
					Mem_Copy(dst + y * roq_width, src + y * roq_stride, roq_width * 2);
			}
			return target;
		case 0x1020: {
			long prev = (carg & 0xFF);
			for (int i = 0; i < csize; i++) {
				prev += sqrTable[roq_chunk_data[i]];
				roq_audio_buf[i*2] = roq_audio_buf[i*2+1] = (short)prev;
			}
			S_RawSamples(csize, 22050, 2, 2, (const byte*)roq_audio_buf, Cvar_VariableValue("s_volume"));
			break;
		}
		case 0x1021: {
			long prevL = (carg & 0xFF00);
			long prevR = (carg & 0x00FF) << 8;
			for (int i = 0; i < csize; i += 2) {
				prevL += sqrTable[roq_chunk_data[i]];
				prevR += sqrTable[roq_chunk_data[i+1]];
				roq_audio_buf[i] = (short)prevL;
				roq_audio_buf[i+1] = (short)prevR;
			}
			S_RawSamples(csize/2, 22050, 2, 2, (const byte*)roq_audio_buf, Cvar_VariableValue("s_volume"));
			break;
		}
		default:
			break;
		}
	}
	return NULL;
}

qboolean SCR_PlayRoq(const char *arg, const char *dot) { return false; }
qboolean SCR_RoqPlaying(void) { return false; }

cin_decoder_t cin_decoder_roq = {
	"roq", "libdreamroq",
	roq_open, roq_close,
	roq_read_frame, NULL, NULL,
	0, 0, 16,
	22050, 2, 2,
	25, 0
};
