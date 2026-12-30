/*
 * Copyright (C) 1997-2001 Id Software, Inc.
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
 * This file implements the .cin video codec and the corresponding .pcx
 * bitmap decoder. .cin files are just a bunch of .pcx images.
 *
 * =======================================================================
 */

/*
 * Makroncast - cin.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "../../../common/header/common.h"
#include "../../../client/header/client.h"
#include "../ref.h"
#include "header/local.h"

static void cin_close(void);

static short *hnodes1;
static unsigned short *huff_lut1;
static int numhnodes1[256];
static int h_count[512];
static byte *comp_buf;

static int heap[512], heap_sz;
static inline int h_less(int a, int b) { return h_count[a]!=h_count[b] ? h_count[a]<h_count[b] : a<b; }

static inline void heap_up(int i) {
	while (i>0) {int p=(i-1)/2;
		if (h_less(heap[i], heap[p]))
		 { 
			int t=heap[i];
			heap[i]=heap[p];
			heap[p]=t;
			i=p;
		} 
		else break;
	}
}

static inline void heap_down(int i) {
	for (;;) {
		int l=i*2+1,r=i*2+2,s=i;

		if (l<heap_sz&&h_less(heap[l],heap[s])) s=l;
		if (r<heap_sz&&h_less(heap[r],heap[s])) s=r;

		if(s==i) break;

		int t=heap[i];
		heap[i]=heap[s];
		heap[s]=t;
		i=s;
	}
}

static inline void hp(int n) {
	heap[heap_sz++] = n;
	heap_up(heap_sz-1);
}

static inline int pp(void) {
	if(!heap_sz) return -1;
	int r = heap[0];
	heap[0] = heap[--heap_sz];
	if(heap_sz>0) heap_down(0);
	return r;
}

static qboolean huff_init(void) {
	for (int p = 0; p < 256; p++) {
		byte counts[256];
		int r = FS_Read(counts, sizeof(counts), cl.cinematic_file);

		if (r < (int)sizeof(counts)) {
			return false;
		}

		Mem_Zero(h_count, sizeof(h_count));
		heap_sz = 0;

		for (int j = 0; j < 256; j++) {
			h_count[j] = counts[j];
			if (h_count[j]) hp(j);
		}

		int nn = 256; short *nb = hnodes1 + p*256*2;

		while (nn != 511) {
			short *n = nb + (nn-256)*2;
			if ((n[0]=pp())==-1 || (n[1]=pp())==-1) break;
			h_count[nn] = h_count[n[0]] + h_count[n[1]]; hp(nn); nn++;
		}

		unsigned short *lut = huff_lut1 + (p<<8);

		/* Real CIN count rows are sparse: some symbols have zero
		 * counts and many rows finish with nn==256 (no internal node).
		 * Those rows are never referenced by the bitstream (a symbol
		 * only appears if its count is nonzero), but we must not index
		 * the internal-node table with a leaf index. Fill a dummy
		 * 8-bit entry instead. */
		if (nn <= 256) {
			int leaf = 255;
			for (int j = 0; j < 256; j++) {
				if (h_count[j]) {
					leaf = j;
					break;
				}
			}
			numhnodes1[p] = leaf;
			for (int i = 0; i < 256; i++)
				lut[i] = (unsigned short)((8 << 12) | leaf);
			continue;
		}
		numhnodes1[p] = nn-1;
		short *ht = hnodes1 + (p<<9) - 512;

		for (int i = 0; i < 256; i++) {
			int node = numhnodes1[p], temp = i, bits = 0;

			while (bits < 8) {
				if (node < 256 || node >= nn)
					return false;
				node = ht[node*2+(temp&1)];
				temp>>=1;
				bits++;
				if (node < 0 || node >= nn)
					return false;
				if (node < 256) break;
			}

			lut[i] = (unsigned short)((bits<<12)|node);
		}
	}

	return true;
}

static void decompress(byte *in, int in_len, byte *out, int max_out) {
	byte *ip = in+4, *ie = in+in_len, *op = out;
	int count = in[0]|(in[1]<<8)|(in[2]<<16)|(in[3]<<24);
	if (count > max_out) count = max_out;
	short *hb = hnodes1-512;
	unsigned short *lut = huff_lut1;
	int prev = 0; uint64_t bb = 0; int bc = 0;
	while (count) {
		if (bc < 16) {
			if (ip < ie-3) { bb |= (uint64_t)*(uint32_t*)ip<<bc; ip+=4; bc+=32; }
			else if (ip < ie-1) { bb |= (uint64_t)(ip[0]|(ip[1]<<8))<<bc; ip+=2; bc+=16; }
			else if (ip < ie) { bb |= (uint64_t)(*ip++)<<bc; bc+=8; }
		}
		unsigned short e = lut[bb&0xFF];
		int bi = e>>12, nd = e&0xFFF;
		if (nd < 256) {
			*op++ = (byte)nd; bb>>=bi; bc-=bi;
			prev = nd; lut = huff_lut1+(prev<<8);
			if (!--count) break;
		} else {
			bb>>=8; bc-=8;
			short *hn = hb+(prev<<9);
			while (nd >= 256) {
				if (bc<1 && ip<ie) { bb|=(uint64_t)(*ip++)<<bc; bc+=8; }
				nd = hn[nd*2+(bb&1)]; bb>>=1; bc--;
			}
			*op++ = (byte)nd; prev = nd;
			lut = huff_lut1+(prev<<8);
			if (!--count) break;
		}
	}
}

static qboolean cin_open(const char *name) {
	int w, h;
	cl.cinematic_file = 0;
	FS_FOpenFile(name, &cl.cinematic_file, false);
	if (!cl.cinematic_file) return false;
	if (FS_Read(&w,4,cl.cinematic_file) != 4 ||
		FS_Read(&h,4,cl.cinematic_file) != 4 ||
		FS_Read(&cin_decoder_cin.s_rate,4,cl.cinematic_file) != 4 ||
		FS_Read(&cin_decoder_cin.s_width,4,cl.cinematic_file) != 4 ||
		FS_Read(&cin_decoder_cin.s_channels,4,cl.cinematic_file) != 4)
	{
		cin_close();
		return false;
	}
	cin_decoder_cin.width = LittleLong(w);
	cin_decoder_cin.height = LittleLong(h);
	cin_decoder_cin.s_rate = LittleLong(cin_decoder_cin.s_rate);
	cin_decoder_cin.s_width = LittleLong(cin_decoder_cin.s_width);
	cin_decoder_cin.s_channels = LittleLong(cin_decoder_cin.s_channels);
	if (cin_decoder_cin.width <= 0 || cin_decoder_cin.width > 2048 ||
		cin_decoder_cin.height <= 0 || cin_decoder_cin.height > 2048 ||
		cin_decoder_cin.s_rate <= 0 || cin_decoder_cin.s_rate > 48000 ||
		(cin_decoder_cin.s_width != 1 && cin_decoder_cin.s_width != 2) ||
		(cin_decoder_cin.s_channels != 1 && cin_decoder_cin.s_channels != 2))
	{
		cin_close();
		return false;
	}
	hnodes1 = Z_TagMalloc(256*256*2*sizeof(short), TAG_CINEMATIC);
	huff_lut1 = Z_TagMalloc(256*256*sizeof(unsigned short), TAG_CINEMATIC);
	comp_buf = Z_TagMalloc(128*1024, TAG_CINEMATIC);
	if (!hnodes1||!huff_lut1||!comp_buf) { cin_close(); return false; }
	if (!huff_init()) { cin_close(); return false; }
	return true;
}

static void cin_close(void) {
	if (hnodes1) { Z_Free(hnodes1); hnodes1=NULL; }
	if (huff_lut1) { Z_Free(huff_lut1); huff_lut1=NULL; }
	if (comp_buf) { Z_Free(comp_buf); comp_buf=NULL; }
	if (cl.cinematic_file) { FS_FCloseFile(cl.cinematic_file); cl.cinematic_file=0; }
}

static byte *cin_read_frame(byte *target) {
	int hdr[2], r=FS_Read(hdr,8,cl.cinematic_file);
	if (r<4) return NULL;
	int cmd = LittleLong(hdr[0]);
	if (cmd==2) return NULL;
	int sz;
	if (cmd==1) {
		if (r>=8) Mem_Copy(cl.cinematicpalette, &hdr[1], 4);
		FS_Read(cl.cinematicpalette+((r>=8)?4:0), 768-((r>=8)?4:0), cl.cinematic_file);
		cl.cinematicpalette_active=0;
		FS_Read(&sz,4,cl.cinematic_file); sz=LittleLong(sz);
	} else {
		sz = (r<8) ? ({FS_Read(&sz,4,cl.cinematic_file);LittleLong(sz);}) : LittleLong(hdr[1]);
	}
	int st = cl.cinematicframe*cin_decoder_cin.s_rate/14;
	int en = (cl.cinematicframe+1)*cin_decoder_cin.s_rate/14;
	int cnt = en-st;
	int64_t ss64 = (int64_t)cnt * cin_decoder_cin.s_width * cin_decoder_cin.s_channels;
	if (cnt <= 0 || sz < 4 || ss64 < 0 || ss64 > 128 * 1024 ||
		(size_t)sz > 128 * 1024 - (size_t)ss64)
		return NULL;
	int ss = (int)ss64;
	if (FS_Read(comp_buf, sz + ss, cl.cinematic_file) != sz + ss)
		return NULL;
	/* Both supported platforms are little-endian and both backends copy the
	 * samples synchronously inside S_RawSamples, so the audio slice can be
	 * fed straight from comp_buf without a second audio buffer or copy. */
	S_RawSamples(cnt, cin_decoder_cin.s_rate, cin_decoder_cin.s_width,
		cin_decoder_cin.s_channels, comp_buf+sz, Cvar_VariableValue("s_volume"));
	decompress(comp_buf, sz, target, cin_decoder_cin.width*cin_decoder_cin.height);
	return target;
}

static qboolean cin_has_audio(void) { return true; }
static int cin_read_audio(short *buf, int max) { return 0; }

cin_decoder_t cin_decoder_cin = {
	"cin", "Quake 2 CIN",
	cin_open, cin_close,
	cin_read_frame, cin_has_audio, cin_read_audio,
	0,0,8, 22050,2,2, 14, 0
};
