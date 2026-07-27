#include "../../../common/header/common.h"
#include "../../../client/header/client.h"
#include "../../../client/sound/header/sound.h"
#include "../ref.h"
#include "cin_decoder.h"

#define DEFAULT_CIN_WIDTH  512
#define DEFAULT_CIN_HEIGHT 512

#define ROQ_QUAD_INFO   0x1001
#define ROQ_CODEBOOK    0x1002
#define ROQ_QUAD_VQ     0x1011
#define ROQ_QUAD_JPEG   0x1012
#define ROQ_QUAD_HANG   0x1013
#define ROQ_PACKET      0x1030
#define ZA_SOUND_MONO   0x1020
#define ZA_SOUND_STEREO 0x1021

typedef enum { FMV_IDLE, FMV_PLAY, FMV_EOF, FMV_LOOPED } e_status;

typedef struct {
	byte linbuf[DEFAULT_CIN_WIDTH*DEFAULT_CIN_HEIGHT*4*2];
	byte file[65536];
	short sqrTable[256];
	int mcomp[16*16];
	byte *qStatus[2][32768];
	long oldXOff, oldYOff, oldysize, oldxsize;
} cinematics_t;

typedef struct {
	char fileName[MAX_OSPATH];
	int CIN_WIDTH, CIN_HEIGHT;
	qboolean silent;
	fileHandle_t iFile;
	e_status status;
	long RoQPlayed, ROQSize;
	unsigned int RoQFrameSize;
	long numQuads, samplesPerLine;
	unsigned int roq_id;
	long screenDelta;
	int samplesPerPixel;
	int xsize, ysize;
	qboolean inMemory;
	long normalBuffer0;
	long roqF0, roqF1;
	long t[2];
	byte *buf;
	unsigned short roq_flags;
	int roqFPS;
} cin_cache;

static long ROQ_YY_tab[256], ROQ_UB_tab[256], ROQ_UG_tab[256], ROQ_VG_tab[256], ROQ_VR_tab[256];
static unsigned short vq2[256*16*4];
static unsigned short vq4[256*64*4];
static unsigned short vq8[256*256*4];
static cinematics_t cin;
static cin_cache cinTable[1];
static int currentHandle = -1;

static void RllSetupTable(void) {
	for (int z = 0; z < 128; z++) cin.sqrTable[z] = z*z;
	for (int z = 128; z < 256; z++) cin.sqrTable[z] = -(z-128)*(z-128);
}

static long RllDecodeMonoToStereo(byte *from, short *to, unsigned int size, unsigned short flag) {
	long prev = flag;
	for (unsigned int z = 0; z < size; z++) {
		prev += cin.sqrTable[from[z]];
		to[z*2+0] = to[z*2+1] = (short)prev;
	}
	return size;
}

static long RllDecodeStereoToStereo(byte *from, short *to, unsigned int size, unsigned short flag) {
	long prevL = (flag & 0xff00);
	long prevR = (flag & 0x00ff) << 8;
	for (unsigned int z = 0; z < size; z += 2) {
		prevL += cin.sqrTable[from[z]];
		prevR += cin.sqrTable[from[z+1]];
		to[z+0] = (short)prevL;
		to[z+1] = (short)prevR;
	}
	return size;
}

static void move8_32(byte *src, byte *dst, int spl) {
	for (int i = 0; i < 8; i++) {
		Mem_Copy(dst, src, 32);
		dst += spl; src += spl;
	}
}

static void blit8_32(byte *src, byte *dst, int spl) {
	for (int i = 0; i < 8; i++) {
		Mem_Copy(dst, src, 32);
		dst += spl; src += 32;
	}
}

static void blit2_32(byte *src, byte *dst, int spl) {
	Mem_Copy(dst, src, 8);
	Mem_Copy(dst+spl, src+8, 8);
}

static void blitVQQuad32fs(byte **status, byte *data) {
	int spl = cinTable[currentHandle].samplesPerLine;
	int qIndex = 0;

	do {
		if (qIndex >= 32767) break;
		unsigned short code = (data[0] << 8) | data[1];
		unsigned short celdata = code;
		data += 2;

		for (int i = 0; i < 7; i++) {
			if (status[qIndex] == NULL) break;
			byte *tmp = status[qIndex];
			unsigned short c = (celdata & 0xC000) >> 14;
			celdata <<= 2;

			switch (c) {
			case 0: qIndex++; break;
			case 1: {
				int offset = (data[0] << 8) | data[1];
				move8_32(status[qIndex] + cin.mcomp[offset], tmp, spl);
				qIndex++; data += 2;
				break;
			}
			case 2: {
				unsigned short *tv = &vq8[(*data)*128];
				blit8_32((byte*)tv, tmp, spl);
				qIndex++; data++;
				break;
			}
			case 3:
				for (int j = 0; j < 4; j++) {
					unsigned short code2 = (data[0] << 8) | data[1];
					unsigned short celdata2 = code2;
					data += 2;
					for (int k = 0; k < 4; k++) {
						if (status[qIndex] == NULL) break;
						byte *tmp2 = status[qIndex];
						unsigned short c2 = (celdata2 & 0xC000) >> 14;
						celdata2 <<= 2;
						switch (c2) {
						case 0: qIndex++; break;
						case 1: {
							int off = (data[0]<<8)|data[1];
							move8_32(status[qIndex]+cin.mcomp[off], tmp2, spl);
							qIndex++; data+=2;
							break;
						}
						case 2: {
							unsigned short *tv2 = &vq8[(*data)*128];
							blit8_32((byte*)tv2, tmp2, spl);
							qIndex++; data++;
							break;
						}
						case 3:
							for (int l = 0; l < 4; l++) {
								if (status[qIndex] == NULL) break;
								unsigned short c3 = (celdata2 & 0xC000) >> 14;
								celdata2 <<= 2;
								switch (c3) {
								case 0: qIndex++; break;
								case 1: {
									int o = (data[0]<<8)|data[1];
									move8_32(status[qIndex]+cin.mcomp[o], status[qIndex], spl);
									qIndex++; data+=2;
									break;
								}
								case 2: {
									unsigned short *tv3 = &vq8[(*data)*128];
									blit8_32((byte*)tv3, status[qIndex], spl);
									qIndex++; data++;
									break;
								}
								case 3:
									blit2_32((byte*)&vq2[(*data)*4], status[qIndex], spl);
									qIndex++; data++;
									break;
								}
							}
							break;
						}
					}
				}
			}
		}
	} while (status[qIndex] != NULL);
}

static void ROQ_GenYUVTables(void) {
	for (int i = 0; i < 256; i++) {
		ROQ_YY_tab[i] = (long)((i-128)*(i-128));
		ROQ_UB_tab[i] = (long)((i-128)*(i-128));
		ROQ_UG_tab[i] = (long)((i-128)*(i-128));
		ROQ_VG_tab[i] = (long)((i-128)*(i-128));
		ROQ_VR_tab[i] = (long)((i-128)*(i-128));
	}
}

static unsigned int yuv_to_rgb24(long y, long u, long v) {
	long r = (y + ROQ_VR_tab[v]) >> 8;
	long g = (y + ROQ_UG_tab[u] + ROQ_VG_tab[v]) >> 8;
	long b = (y + ROQ_UB_tab[u]) >> 8;
	if (r > 255) r = 255; if (r < 0) r = 0;
	if (g > 255) g = 255; if (g < 0) g = 0;
	if (b > 255) b = 255; if (b < 0) b = 0;
	return LittleLong((r) | (g<<8) | (b<<16) | (255UL<<24));
}

static void decodeCodeBook(byte *input, unsigned short roq_flags) {
	int two = roq_flags ? (roq_flags>>8) : 256;
	int four = roq_flags ? (roq_flags & 0xff) : 256;
	four *= 2;
	int spp = cinTable[currentHandle].samplesPerPixel;

	for (int i = 0; i < two; i++) {
		byte *y0 = input + 6*i;
		if (spp == 4) {
			((unsigned int *)vq2)[i*4+0] = yuv_to_rgb24(y0[0], y0[4], y0[5]);
			((unsigned int *)vq2)[i*4+1] = yuv_to_rgb24(y0[1], y0[4], y0[5]);
			((unsigned int *)vq2)[i*4+2] = yuv_to_rgb24(y0[2], y0[4], y0[5]);
			((unsigned int *)vq2)[i*4+3] = yuv_to_rgb24(y0[3], y0[4], y0[5]);
		}
	}

	unsigned int *vq4_32 = (unsigned int*)vq4;
	unsigned int *vq8_32 = (unsigned int*)vq8;

	for (int i = 0; i < four; i++) {
		byte *data = input + 6*two + 4*i;
		unsigned int a = ((unsigned int *)vq2)[data[0]*4];
		unsigned int b = ((unsigned int *)vq2)[data[1]*4];
		unsigned int c = ((unsigned int *)vq2)[data[2]*4];
		unsigned int d = ((unsigned int *)vq2)[data[3]*4];
		unsigned int *c4 = &vq4_32[i*4], *c8 = &vq8_32[i*16];
		c4[0]=a; c4[1]=b; c4[2]=c; c4[3]=d;
		c8[0]=a; c8[1]=b; c8[2]=a; c8[3]=b;
		c8[4]=c; c8[5]=d; c8[6]=c; c8[7]=d;
		c8[8]=a; c8[9]=b; c8[10]=a; c8[11]=b;
		c8[12]=c; c8[13]=d; c8[14]=c; c8[15]=d;
	}
}

static void recurseQuad(long startX, long startY, long quadSize, long xOff, long yOff) {
	static int onQuad = 0;
	int bigx = cinTable[currentHandle].CIN_WIDTH;
	int bigy = cinTable[currentHandle].CIN_HEIGHT;

	if (onQuad >= 32768) return;

	if (startX >= 0 && startX < bigx && startY >= 0 && startY < bigy) {
		byte *scroff = cin.linbuf + (startY + yOff) * cinTable[currentHandle].samplesPerLine
			+ (startX + xOff) * cinTable[currentHandle].samplesPerPixel;
		cin.qStatus[0][onQuad] = scroff;
		cin.qStatus[1][onQuad] = scroff + cinTable[currentHandle].screenDelta;
	}
	onQuad++;
	if (onQuad >= 32768) return;

	if (quadSize != 4) {
		quadSize >>= 1;
		recurseQuad(startX, startY, quadSize, xOff, yOff);
		recurseQuad(startX+quadSize, startY, quadSize, xOff, yOff);
		recurseQuad(startX, startY+quadSize, quadSize, xOff, yOff);
		recurseQuad(startX+quadSize, startY+quadSize, quadSize, xOff, yOff);
	}
}

static void setupQuad(long xOff, long yOff) {
	long xsize = cinTable[currentHandle].xsize;
	long ysize = cinTable[currentHandle].ysize;
	if (xOff == cin.oldXOff && yOff == cin.oldYOff && ysize == cin.oldysize && xsize == cin.oldxsize)
		return;
	cin.oldXOff = xOff; cin.oldYOff = yOff; cin.oldysize = ysize; cin.oldxsize = xsize;
	recurseQuad(0, 0, 16, xOff, yOff);
	for (int i = 0; i < 64; i++)
		cin.qStatus[0][32768-64+i] = cin.qStatus[1][32768-64+i] = NULL;
}

static void readQuadInfo(byte *qData) {
	cinTable[currentHandle].xsize = qData[0] + qData[1]*256;
	cinTable[currentHandle].ysize = qData[2] + qData[3]*256;
	cinTable[currentHandle].CIN_WIDTH = cinTable[currentHandle].xsize;
	cinTable[currentHandle].CIN_HEIGHT = cinTable[currentHandle].ysize;
	cinTable[currentHandle].samplesPerLine = cinTable[currentHandle].CIN_WIDTH * cinTable[currentHandle].samplesPerPixel;
	cinTable[currentHandle].screenDelta = cinTable[currentHandle].CIN_HEIGHT * cinTable[currentHandle].samplesPerLine;
	cinTable[currentHandle].t[0] = cinTable[currentHandle].screenDelta;
	cinTable[currentHandle].t[1] = -cinTable[currentHandle].screenDelta;
}

static void RoQPrepMcomp(long xoff, long yoff) {
	for (int y = 0; y < 16; y++) {
		long t2 = (y + yoff - 8) * cinTable[currentHandle].samplesPerLine;
		for (int x = 0; x < 16; x++)
			cin.mcomp[x*16+y] = (int)(cinTable[currentHandle].normalBuffer0
				- (t2 + (x + xoff - 8) * cinTable[currentHandle].samplesPerPixel));
	}
}

static void RoQInterrupt(void) {
	int ch = currentHandle;
	byte *framedata;

read_chunk:
	FS_Read(cin.file, cinTable[ch].RoQFrameSize + 8, cinTable[ch].iFile);

	if (cinTable[ch].RoQPlayed >= cinTable[ch].ROQSize) {
		cinTable[ch].status = FMV_EOF;
		return;
	}

	framedata = cin.file;
	switch (cinTable[ch].roq_id) {
	case ROQ_QUAD_VQ: {
		byte *lb = cin.linbuf;
		if (cinTable[ch].numQuads & 1) {
			cinTable[ch].normalBuffer0 = cinTable[ch].t[1];
			lb += cinTable[ch].screenDelta;
			blitVQQuad32fs(cin.qStatus[1], framedata);
		} else {
			cinTable[ch].normalBuffer0 = cinTable[ch].t[0];
			blitVQQuad32fs(cin.qStatus[0], framedata);
		}
		if (cinTable[ch].numQuads == 0)
			Mem_Copy(lb + cinTable[ch].screenDelta, lb, (size_t)cinTable[ch].CIN_WIDTH * cinTable[ch].CIN_HEIGHT * cinTable[ch].samplesPerPixel);
		cinTable[ch].buf = lb;
		break;
	}
	case ROQ_CODEBOOK:
		decodeCodeBook(framedata, cinTable[ch].roq_flags);
		break;
	case ZA_SOUND_MONO:
		if (!cinTable[ch].silent) {
			short sbuf[32767];
			long n = RllDecodeMonoToStereo(framedata, sbuf, cinTable[ch].RoQFrameSize, cinTable[ch].roq_flags);
			S_RawSamples(n, 22050, 2, 1, (const byte*)sbuf, 1.0f);
		}
		break;
	case ZA_SOUND_STEREO:
		if (!cinTable[ch].silent) {
			short sbuf[32767];
			long n = RllDecodeStereoToStereo(framedata, sbuf, cinTable[ch].RoQFrameSize, cinTable[ch].roq_flags);
			S_RawSamples(n, 22050, 2, 2, (const byte*)sbuf, 1.0f);
		}
		break;
	case ROQ_QUAD_INFO:
		if (cinTable[ch].numQuads == -1) {
			readQuadInfo(framedata);
			setupQuad(0, 0);
			cinTable[ch].numQuads = 0;
		}
		break;
	case ROQ_PACKET:
		cinTable[ch].inMemory = cinTable[ch].roq_flags;
		cinTable[ch].RoQFrameSize = 0;
		break;
	case ROQ_QUAD_HANG:
		cinTable[ch].RoQFrameSize = 0;
		break;
	default:
		cinTable[ch].status = FMV_EOF;
		return;
	}

	if (cinTable[ch].numQuads != -1)
		cinTable[ch].numQuads++;

	framedata += cinTable[ch].RoQFrameSize;
	cinTable[ch].roq_id = framedata[0] + framedata[1]*256;
	cinTable[ch].RoQFrameSize = framedata[2] + framedata[3]*256 + framedata[4]*65536;
	cinTable[ch].roq_flags = framedata[6] + framedata[7]*256;
	cinTable[ch].roqF0 = (signed char)framedata[7];
	cinTable[ch].roqF1 = (signed char)framedata[6];

	if (cinTable[ch].RoQFrameSize > 65536 || cinTable[ch].roq_id == 0x1084) {
		cinTable[ch].status = FMV_EOF;
		return;
	}

	cinTable[ch].RoQPlayed += (long)cinTable[ch].RoQFrameSize + 8;
}

static qboolean roq_open(const char *filename) {
	fileHandle_t fh;
	int sz = FS_FOpenFile(filename, &fh, false);
	if (sz <= 0) return false;

	memset(cinTable, 0, sizeof(cinTable));
	currentHandle = 0;
	Q_strlcpy(cinTable[0].fileName, filename, sizeof(cinTable[0].fileName));
	cinTable[0].iFile = fh;
	cinTable[0].ROQSize = sz;
	cinTable[0].samplesPerPixel = 4;
	cinTable[0].silent = false;

	ROQ_GenYUVTables();
	RllSetupTable();

	FS_Read(cin.file, 16, fh);
	cinTable[0].RoQPlayed = 24;
	int fps = cin.file[6] + cin.file[7]*256;
	cinTable[0].roqFPS = fps ? fps : 30;
	cinTable[0].roq_id = cin.file[8] + cin.file[9]*256;
	cinTable[0].RoQFrameSize = cin.file[10] + cin.file[11]*256 + cin.file[12]*65536;
	cinTable[0].roq_flags = cin.file[14] + cin.file[15]*256;

	if (!cinTable[0].RoQFrameSize || cinTable[0].RoQFrameSize > 65536) {
		FS_FCloseFile(fh);
		currentHandle = -1;
		return false;
	}

	cinTable[0].status = FMV_PLAY;
	cinTable[0].numQuads = -1;
	cinTable[0].CIN_WIDTH = DEFAULT_CIN_WIDTH;
	cinTable[0].CIN_HEIGHT = DEFAULT_CIN_HEIGHT;

	cin_decoder_roq.width = DEFAULT_CIN_WIDTH;
	cin_decoder_roq.height = DEFAULT_CIN_HEIGHT;
	cin_decoder_roq.fps = cinTable[0].roqFPS;
	cin_decoder_roq.color_bits = 32;
	return true;
}

static void roq_close(void) {
	if (cinTable[0].iFile) FS_FCloseFile(cinTable[0].iFile);
	cinTable[0].fileName[0] = 0;
	currentHandle = -1;
}

static byte *roq_read_frame(byte *target) {
	if (currentHandle < 0) return NULL;
	if (cinTable[0].status == FMV_EOF) return NULL;

	int targetFrames = cinTable[0].numQuads + 1;
	while (cinTable[0].numQuads < targetFrames && cinTable[0].status == FMV_PLAY)
		RoQInterrupt();

	if (cinTable[0].status == FMV_EOF && cinTable[0].numQuads < targetFrames)
		return NULL;

	if (cinTable[0].buf) {
		int frameSize = cinTable[0].CIN_WIDTH * cinTable[0].CIN_HEIGHT * cinTable[0].samplesPerPixel;
		Mem_Copy(target, cinTable[0].buf, frameSize);
		return target;
	}
	return NULL;
}

cin_decoder_t cin_decoder_roq = {
	"roq", "Quake 3 RoQ",
	roq_open, roq_close,
	roq_read_frame, NULL, NULL,
	DEFAULT_CIN_WIDTH, DEFAULT_CIN_HEIGHT, 32,
	22050, 2, 2,
	30, 0
};
