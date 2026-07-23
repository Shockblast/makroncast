/*
 * Makroncast - cin.c
 * 
 * [Tier 4 Override: Full Module Replacement]
 * 
 * Cinematic playback (.cin) and static image loading (.pcx, .tga).
 * 
 * Optimizations for Dreamcast:
 * - SH-4 Store Queues (SQ) for Huffman decompression.
 * - Software LUT for fast Huffman decoding.
 * - SH-4 Prefetching for Look-Up Tables.
 * - Triple buffering for smooth frame delivery.
 * - Unified I/O (Video+Audio read) to minimize SD/GD-ROM latency.
 * - Huffman tables in Zone Island.
 */

#ifdef PLATFORM_DC
#include <kos.h>
#endif
#include "client.h"
#include "../../../client/input/header/input.h"
#include "metrics.h"
#include "ref.h"

// SCR_PlayRoq is now implemented in cl_roq.c

extern cvar_t *vid_renderer;
#ifdef PLATFORM_PC
extern qboolean DDS_LoadRGBA(const char *name, byte **out_data, int *out_width, int *out_height);
#endif

cvar_t *cin_force43;
int abort_cinematic;

typedef struct
{
	byte *data;
	int count;
} cblock_t;

typedef struct
{
	qboolean restart_sound;
	int s_rate;
	int s_width;
	int s_channels;

	int width;
	int height;
	int color_bits;
	byte *pic;
	byte *pic_pending;
	byte *pic_pending2;

	/* order 1 huffman stuff */
	short *hnodes1;
	unsigned short *huff_lut1;

	/* [256][256][2]; */
	int numhnodes1[256];

	int h_used[512];
	int h_count[512];

	byte *buffers[3];
	byte *buffers_raw[3];  /* original (unaligned) pointers for Z_Free — Item 4 */
	byte *compressed_buffer;
	byte *samples_buffer;
} cinematics_t;

cinematics_t cin;

/*
=====================================================================

CINEMATIC MANAGEMENT

=====================================================================
*/

void
SCR_StopCinematic(void)
{
	// Sys_DebugPrintf("SCR_StopCinematic: Cleaning up (File: %p, Pic: %p)\n", cl.cinematic_file, cin.pic);

	cl.cinematictime = 0; /* done */

	/* buffers are cleared later */
	cin.pic = NULL;
	cin.pic_pending = NULL;
	cin.pic_pending2 = NULL;

	if (cl.cinematicpalette_active)
	{
		R_SetPalette(NULL);
		cl.cinematicpalette_active = false;
	}

	if (cl.cinematic_file)
	{
		FS_FCloseFile(cl.cinematic_file);
		cl.cinematic_file = 0;
	}

	/* Huffman tables allocated from managed heap — free immediately */
	if (cin.hnodes1)
	{
		Z_Free(cin.hnodes1);
		cin.hnodes1 = NULL;
	}
	if (cin.huff_lut1)
	{
		Z_Free(cin.huff_lut1);
		cin.huff_lut1 = NULL;
	}

	if (cin.buffers_raw[0])
	{
		Z_Free(cin.buffers_raw[0]);
		cin.buffers_raw[0] = NULL;
		cin.buffers[0] = NULL;
	}
	if (cin.buffers_raw[1])
	{
		Z_Free(cin.buffers_raw[1]);
		cin.buffers_raw[1] = NULL;
		cin.buffers[1] = NULL;
	}
	if (cin.buffers_raw[2])
	{
		Z_Free(cin.buffers_raw[2]);
		cin.buffers_raw[2] = NULL;
		cin.buffers[2] = NULL;
	}
	if (cin.compressed_buffer)
	{
		Z_Free(cin.compressed_buffer);
		cin.compressed_buffer = NULL;
	}
	if (cin.samples_buffer)
	{
		Z_Free(cin.samples_buffer);
		cin.samples_buffer = NULL;
	}

	/* Special case: static images are allocated in cin.pic but not in buffers[] */
	/* If we have a cinematic file open, cin.pic points to buffers[]. */
	/* If NOT, it might be a static image that needs freeing. */
	if (!cl.cinematic_file && cin.pic)
	{
		Z_Free(cin.pic);
	}
	cin.pic = NULL;
	cin.pic_pending = NULL;
	cin.pic_pending2 = NULL;

	/* Free the GL renderer's cinematic upload buffer (leaked otherwise) */
	RDraw_FreeCinematicBuffer();

	/* switch back down to 11 khz sound if necessary */
	if (cin.restart_sound)
	{
		cin.restart_sound = false;
		CL_Snd_Restart_f();
	}
}

void
SCR_FinishCinematic(void)
{
	const char *s;

	/* Dreamcast: Actually execute the nextserver command instead of just printing the cvar name.
	   This is necessary for the cinematic loop to work. */
	s = Cvar_VariableString("nextserver");
	if (s && s[0])
	{
		Cbuf_AddText(s);
		Cbuf_AddText("\n");
		Cvar_Set("nextserver", "");
	}
}

/*
=====================================================================

HUFFMAN DECOMPRESSION (Dreamcast Optimized)

=====================================================================
*/

/*
 * Min-heap based node selection for Order-1 Huffman.
 * The original O(n) linear SmallestNode1 is replaced by O(log n) heap
 * operations. Total init cost drops from ~33M comparisons to ~1.2M.
 *
 * Tie-breaking: when two nodes have equal weight, the one with the
 * lower index wins — this matches the original linear scan's behavior,
 * ensuring the identical tree topology as the reference encoder.
 *
 * Unlike counting sort, the heap handles arbitrary weight values
 * (internal nodes can have weights up to ~65280, far exceeding the
 * 0..255 range of leaf weights).
 */
static int  h_heap[512];
static int  h_heap_size;

static inline int
heap_less(int a, int b)
{
	if (cin.h_count[a] != cin.h_count[b])
		return cin.h_count[a] < cin.h_count[b];
	return a < b;
}

static void
heap_sift_up(int i)
{
	while (i > 0)
	{
		int parent = (i - 1) / 2;
		if (heap_less(h_heap[i], h_heap[parent]))
		{
			int tmp = h_heap[i];
			h_heap[i] = h_heap[parent];
			h_heap[parent] = tmp;
			i = parent;
		}
		else
		{
			break;
		}
	}
}

static void
heap_sift_down(int i)
{
	for (;;)
	{
		int left  = 2 * i + 1;
		int right = 2 * i + 2;
		int smallest = i;

		if (left < h_heap_size && heap_less(h_heap[left], h_heap[smallest]))
			smallest = left;
		if (right < h_heap_size && heap_less(h_heap[right], h_heap[smallest]))
			smallest = right;

		if (smallest == i)
			break;

		int tmp = h_heap[i];
		h_heap[i] = h_heap[smallest];
		h_heap[smallest] = tmp;
		i = smallest;
	}
}

static inline void
heap_push(int node)
{
	h_heap[h_heap_size++] = node;
	heap_sift_up(h_heap_size - 1);
}

static inline int
heap_pop(void)
{
	if (h_heap_size == 0)
		return -1;

	int result = h_heap[0];
	h_heap[0] = h_heap[--h_heap_size];
	if (h_heap_size > 0)
		heap_sift_down(0);
	return result;
}

static void
Huff1TableInit(void)
{
	int prev;
	int j;
	short *nodebase;
	byte *tbl;
	int numhnodes;

	Metrics_Begin("Huff1TableInit");

	/* Allocate from managed heap (freed explicitly in SCR_StopCinematic). 384KB total. */
	cin.hnodes1 = Z_TagMalloc(256 * 256 * 2 * sizeof(short), TAG_CINEMATIC);
	cin.huff_lut1 = Z_TagMalloc(256 * 256 * sizeof(unsigned short), TAG_CINEMATIC);

	if (!cin.hnodes1 || !cin.huff_lut1)
	{
		Com_Printf("CRITICAL ERROR: Huffman table allocation from Hunk failed!\n");
		Metrics_End();
		return;
	}

	/* Zero them out every time to be safe */
	Mem_Set(cin.hnodes1, 0, 256 * 256 * 2 * sizeof(short));
	Mem_Set(cin.huff_lut1, 0, 256 * 256 * sizeof(unsigned short));

	/* Read the entire 64k table at once to heap to avoid stack issues */
	tbl = Z_TagMalloc(65536, TAG_CINEMATIC);
	if (!tbl) { Metrics_End(); return; }
	
	int r = FS_Read(tbl, 65536, cl.cinematic_file);
	if (r < 65536)
	{
		Com_Printf("Huff1TableInit: Error reading Huffman table (read %d/65536)\n", r);
		Z_Free(tbl);
		Metrics_End();
		return;
	}

	for (prev = 0; prev < 256; prev++)
	{
		Mem_Set(cin.h_count, 0, sizeof(cin.h_count));

		/* Build a min-heap of leaves with non-zero weight. */
		h_heap_size = 0;
		for (j = 0; j < 256; j++)
		{
			cin.h_count[j] = tbl[prev * 256 + j];
			if (cin.h_count[j] != 0)
			{
				heap_push(j);
			}
		}

		/* build the nodes — nodebase is just a pointer into the pre-allocated hnodes1 */
		numhnodes = 256;
		nodebase = cin.hnodes1 + prev * 256 * 2;

		while (numhnodes != 511)
		{
			short *node = nodebase + (numhnodes - 256) * 2;

			/* pick two lowest counts */
			node[0] = heap_pop();

			if (node[0] == -1)
			{
				break;  /* no more counts */
			}

			node[1] = heap_pop();

			if (node[1] == -1)
			{
				break;
			}

			cin.h_count[numhnodes] = cin.h_count[node[0]] +
									 cin.h_count[node[1]];

			/* New internal node is itself available for future combinations. */
			heap_push(numhnodes);
			numhnodes++;
		}

		cin.numhnodes1[prev] = numhnodes - 1;

		/* Accelerate this tree with a LUT */
		unsigned short *lut = cin.huff_lut1 + (prev << 8);
		short *h_tree = cin.hnodes1 + (prev << 9) - 512;
		for (int i = 0; i < 256; i++) {
			int node = cin.numhnodes1[prev];
			int temp = i;
			int bits = 0;
			while (bits < 8) {
				node = h_tree[node * 2 + (temp & 1)];
				temp >>= 1;
				bits++;
				if (node < 256) break;
			}
			lut[i] = (bits << 12) | node;
		}
	}

	Z_Free(tbl);
	Metrics_End();
}

static cblock_t
Huff1Decompress(cblock_t in, byte *out_buffer, int max_out)
{
	byte *input, *in_end;
	byte *out_p;
	int nodenum;
	int count;
	cblock_t out;
	uint64_t bitbuf = 0;
	int bitcount = 0;
	short *hnodesbase;
	unsigned short *lut;
	int prev_sym = 0;

	/*
	 * SH-4 Store Queue staging buffer.
	 * Bridge_RAM_CopySQ writes 32 bytes at a time via the SQ,
	 * parallelizing the SDRAM write with the next iteration's
	 * bit-stream work. Must be 32-byte aligned for the SQ
	 * requirements check in Mem_CopySQ (ramcast/src/core.c).
	 */
	uint8_t YQ2_ALIGNAS_SIZE(32) sq_buf[32];
	int sq_idx = 0;

	Metrics_Begin("Huff1Decompress");

	/* get decompressed count */
	count = in.data[0] + (in.data[1] << 8) + (in.data[2] << 16) + (in.data[3] << 24);
	
	/* Safety check: Clamp excessively large frames */
	if (count > max_out) {
		count = max_out;
	}

	input = in.data + 4;
	in_end = in.data + in.count;
	out_p = out.data = out_buffer;

	hnodesbase = cin.hnodes1 - 512;
	lut = cin.huff_lut1; /* Start with tree 0 */

	while (count)
	{
		/*
		 * Bitbuffer refill. We use 64-bit bitbuf so we can hold up
		 * to 32 (refill) + 16 (residual) = 48 bits without overflow.
		 *
		 * compressed_buffer is 8-byte aligned by ramcast, so input
		 * (which starts at +4) is 4-byte aligned — safe for 32-bit
		 * reads on SH-4. Bridge_RAM_CopySQ's underlying ramcast
		 * uses QACR-based SQ writes, but the bitstream is a regular
		 * cached read here.
		 */
		if (bitcount < 16) {
			if (MEM_LIKELY(input < in_end - 3)) {
				bitbuf |= (uint64_t)*(uint32_t *)input << bitcount;
				input += 4;
				bitcount += 32;
			} else if (MEM_LIKELY(input < in_end - 1)) {
				bitbuf |= (uint64_t)(input[0] | (input[1] << 8)) << bitcount;
				input += 2;
				bitcount += 16;
			} else if (input < in_end) {
				bitbuf |= (uint64_t)(*input++) << bitcount;
				bitcount += 8;
			}
		}

		unsigned short entry = lut[bitbuf & 0xFF];
		int bits = entry >> 12;
		nodenum = entry & 0xFFF;

		if (MEM_LIKELY(nodenum < 256)) {
			/* Switch to next tree and prefetch its LUT as early as possible to hide memory latency */
			unsigned short *next_lut = cin.huff_lut1 + (nodenum << 8);
			Bridge_CPU_Prefetch(next_lut);

			/* Fast path: symbol decoded in <= 8 bits. Stage into sq_buf and SQ-flush on full. */
			sq_buf[sq_idx++] = (uint8_t)nodenum;
			if (MEM_UNLIKELY(sq_idx == 32)) {
				Bridge_RAM_CopySQ(out_p, sq_buf, 32);
				out_p += 32;
				sq_idx = 0;
			}
			bitbuf >>= bits;
			bitcount -= bits;
			
			lut = next_lut;
			prev_sym = nodenum;

			if (MEM_UNLIKELY(!--count)) break;
		} else {
			/* Slow path for rare branches > 8 bits */
			bitbuf >>= 8;
			bitcount -= 8;
			
			short *hnodes = hnodesbase + (prev_sym << 9);

			while (nodenum >= 256) {
				if (MEM_UNLIKELY(bitcount < 1)) {
					if (input < in_end) {
						bitbuf |= (uint64_t)(*input++) << bitcount;
						bitcount += 8;
					}
				}
				nodenum = hnodes[nodenum * 2 + (bitbuf & 1)];
				bitbuf >>= 1;
				bitcount--;
			}

			sq_buf[sq_idx++] = (uint8_t)nodenum;
			if (MEM_UNLIKELY(sq_idx == 32)) {
				Bridge_RAM_CopySQ(out_p, sq_buf, 32);
				out_p += 32;
				sq_idx = 0;
			}

			if (MEM_UNLIKELY(!--count)) break;

			prev_sym = nodenum;
			lut = cin.huff_lut1 + (prev_sym << 8);
			Bridge_CPU_Prefetch(lut);
		}
	}

	/* Flush the tail (≤ 31 bytes) with regular byte copy. */
	if (sq_idx > 0) {
		for (int i = 0; i < sq_idx; i++) {
			out_p[i] = sq_buf[i];
		}
		out_p += sq_idx;
	}

	out.count = out_p - out.data;
	Metrics_End();
	return out;
}

/*
=====================================================================

FRAME READING AND AUDIO MIXING

=====================================================================
*/

byte *
SCR_ReadNextFrame(byte *target_buffer)
{
	int r;
	int command;
	int size;
	byte *pic;
	cblock_t in, huf1;
	int start, end, count;
	byte *samples;
	byte *compressed = cin.compressed_buffer;

	// Assign audio buffer based on target_buffer index
	int buf_idx = 0;
	if (target_buffer == cin.buffers[1]) buf_idx = 1;
	else if (target_buffer == cin.buffers[2]) buf_idx = 2;
	
	// Buffers reserved for CIN audio (16KB per buffer is enough for 1 frame)
	samples = cin.samples_buffer + (buf_idx * 16384); 

	Metrics_Begin("SCR_ReadNextFrame");

	/* read the next frame header (command + size/palette_start) in one go */
	int header[2];
	r = FS_Read(header, 8, cl.cinematic_file);
	if (r < 4)
	{
		Metrics_End();
		return NULL;
	}

	command = LittleLong(header[0]);

	if (command == 2)
	{
		Metrics_End();
		return NULL;  /* last frame marker */
	}

	if (command == 1)
	{
		/* read palette: we already read 4 bytes of it in header[1] if r >= 8 */
		int palette_read = (r >= 8) ? 4 : 0;
		if (palette_read)
		{
			Mem_Copy(cl.cinematicpalette, &header[1], 4);
		}
		
		FS_Read(cl.cinematicpalette + palette_read, 768 - palette_read, cl.cinematic_file);
		cl.cinematicpalette_active = 0;

		/* read the next frame size */
		FS_Read(&size, 4, cl.cinematic_file);
		size = LittleLong(size);
	}
	else
	{
		/* command 0: standard frame, size is already in header[1] */
		if (r < 8)
		{
			FS_Read(&size, 4, cl.cinematic_file);
		}
		else
		{
			size = header[1];
		}
		size = LittleLong(size);
	}

	/* read sound count to prepare big read */
	start = cl.cinematicframe * cin.s_rate / 14;
	end = (cl.cinematicframe + 1) * cin.s_rate / 14;
	count = end - start;
	int sound_size = count * cin.s_width * cin.s_channels;

	/* decompress the next frame */
	if (((size_t)size > 128 * 1024 - (size_t)sound_size) || (size < 1))
	{
		Com_Error(ERR_DROP, "Bad compressed .cin frame size: %i (max 128KB)", size);
	}

	/* Read compressed data and sound samples in one go to reduce seeks */
	Metrics_Begin("SCR_CIN_IO");
	FS_Read(compressed, size + sound_size, cl.cinematic_file);
	Metrics_End();
	Mem_Copy(samples, compressed + size, sound_size);

	Metrics_Begin("SCR_CIN_AudioProcess");
	if (cin.s_width == 2)
	{
		for (r = 0; r < count * cin.s_channels; r++)
		{
			((short *)samples)[r] = LittleShort(((short *)samples)[r]);
		}
	}

	S_RawSamples(count, cin.s_rate, cin.s_width, cin.s_channels,
			samples, Cvar_VariableValue("s_volume"));
	Metrics_End();

	in.data = compressed;
	in.count = size;

	Metrics_Begin("SCR_CIN_HuffDecomp");
	huf1 = Huff1Decompress(in, target_buffer, cin.width * cin.height);
	Metrics_End();

	pic = huf1.data;
	cl.cinematicframe++;

	Metrics_End();
	return pic;
}

void
SCR_RunCinematic(void)
{
	int frame;

	if (cl.cinematictime <= 0)
	{
		return;
	}

	if (cl.cinematicframe == -1)
	{
		return; /* static image */
	}

	if (cls.key_dest != key_game)
	{
		/* pause if menu or console is up */
		cl.cinematictime = cls.realtime - cl.cinematicframe * 1000 / 14;
		return;
	}

	frame = (cls.realtime - cl.cinematictime) * 14.0 / 1000;

	if (frame <= cl.cinematicframe)
	{
		return;
	}

	if (frame > cl.cinematicframe + 1)
	{
		cl.cinematictime = cls.realtime - cl.cinematicframe * 1000 / 14;
	}

	cin.pic = NULL;

	if (cin.pic_pending)
	{
		cin.pic = cin.pic_pending;
		cin.pic_pending = cin.pic_pending2;
		cin.pic_pending2 = NULL;
	}
	
	// Determine which buffer is free for the next pre-fetch
	byte *free_buffer = NULL;
	for (int i = 0; i < 3; i++)
	{
		if (cin.buffers[i] != cin.pic && cin.buffers[i] != cin.pic_pending)
		{
			free_buffer = cin.buffers[i];
			break;
		}
	}

	cin.pic_pending2 = SCR_ReadNextFrame(free_buffer);

	if (!cin.pic && !cin.pic_pending) 
	{
		/* 
		 * Dreamcast: Do NOT call SCR_StopCinematic here. 
		 * We want to keep the current state until SCR_BeginLoadingPlaque 
		 * finishes its work or a new cinematic takes over.
		 */
		SCR_FinishCinematic();
		cl.cinematictime = -1; /* Special flag for 'ending' state */
		SCR_BeginLoadingPlaque();
		
		/* If cl.cinematictime is still -1, no new cinematic started during plaque */
		if (cl.cinematictime == -1)
		{
			SCR_StopCinematic(); // This sets cl.cinematictime = 0 and cleans up
		}
		return;
	}
}

static int
SCR_MinimalColor(void)
{
	int i, min_color, min_index;

	min_color = 255 * 3;
	min_index = 0;

	for(i=0; i<255; i++)
	{
		int current_color = (
			cl.cinematicpalette[i*3+0] +
			cl.cinematicpalette[i*3+1] +
			cl.cinematicpalette[i*3+2]
		);

		if (min_color > current_color)
		{
			min_color = current_color;
			min_index = i;
		}
	}

	return min_index;
}

qboolean
SCR_DrawCinematic(void)
{
	Metrics_Begin("SCR_DrawCinematic");
	int x, y, w, h, color;

	if (cl.cinematictime <= 0)
	{
		Sys_DebugPrintf("SCR_DrawCinematic: time <= 0\n");
		Metrics_End();
		return false;
	}
	/* blank screen and pause if menu is up */
	if (cls.key_dest == key_menu)
	{
		R_SetPalette(NULL);
		cl.cinematicpalette_active = false;
		Metrics_End();
		return true;
	}

	if (!cl.cinematicpalette_active)
	{
		R_SetPalette(cl.cinematicpalette);
		cl.cinematicpalette_active = true;
	}

	if (!cin.pic)
	{
		Metrics_End();
		return true;
	}

	if (cin_force43->value && cin.height && cin.width)
	{
		/* Try to left original aspect ratio */
		w = viddef.height * cin.width / cin.height;
		if (w > viddef.width)
		{
			w = viddef.width;
		}
		w &= ~3;
		h = w * cin.height / cin.width;
		x = (viddef.width - w) / 2;
		y = (viddef.height - h) / 2;
	}
	else
	{
		x = y = 0;
		w = viddef.width;
		h = viddef.height;
	}

	if (!vid_renderer)
	{
		vid_renderer = Cvar_Get("vid_renderer", "gl1", CVAR_ARCHIVE);
	}

	if (vid_renderer && Q_stricmp(vid_renderer->string, "soft") == 0)
	{
		color = SCR_MinimalColor();

		/* Soft render requires to reset palette before show RGBA image */
		if (cin.color_bits == 32)
		{
			R_SetPalette(NULL);
		}
	}
	else
	{
		color = 0;
	}

	if (x > 0)
	{
		Draw_Fill(0, 0, x, viddef.height, color);
	}
	if (x + w < viddef.width)
	{
		Draw_Fill(x + w, 0, viddef.width - (x + w), viddef.height, color);
	}
	if (y > 0)
	{
		Draw_Fill(x, 0, w, y, color);
	}
	if (y + h < viddef.height)
	{
		Draw_Fill(x, y + h, w, viddef.height - (y + h), color);
	}

	// Sys_DebugPrintf("SCR_DrawCinematic: Calling Draw_StretchRaw(x=%d, y=%d, w=%d, h=%d, cols=%d, rows=%d, bits=%d)\n", x, y, w, h, cin.width, cin.height, cin.color_bits);
	Draw_StretchRaw(x, y, w, h, cin.width, cin.height, cin.pic, cin.color_bits);

	Metrics_End();
	return true;
}

static byte *
SCR_LoadHiColor(const char* namewe, const char *ext, int *width, int *height,
	byte **palette, int *bitsPerPixel)
{
	byte *pic, *data = NULL, *palette_in = NULL;
	char filename[256];

	Q_strlcpy(filename, namewe, sizeof(filename));
	Q_strlcat(filename, ".", sizeof(filename));
	Q_strlcat(filename, ext, sizeof(filename));

	SCR_LoadImageWithPalette(filename, &data, &palette_in,
		width, height, bitsPerPixel);
	if (data == NULL)
	{
		return NULL;
	}

	if (palette_in)
	{
		/* pcx file could have palette */
		*palette = Z_Malloc(768);
		Z_Free(palette_in);
	}

	pic = Mem_Alloc(cin.height * cin.width * (*bitsPerPixel) / 8);
	Mem_Copy(pic, data, cin.height * cin.width * (*bitsPerPixel) / 8);
	Z_Free(data);

	return pic;
}

void
SCR_PlayCinematic(char *arg)
{
	int width, height;
	byte *palette = NULL;
	char name[MAX_OSPATH], *dot;

	In_FlushQueue();
	abort_cinematic = INT_MAX;

	SCR_StopCinematic();

	/* make sure background music is not playing */
	OGG_Stop();

	cl.cinematicframe = 0;
	dot = strstr(arg, ".");

	/* static pcx image */
	if (dot && (!strcmp(dot, ".pcx") ||
				!strcmp(dot, ".tga") ||
				!strcmp(dot, ".jpg") ||
				!strcmp(dot, ".png")))
	{
		cvar_t	*r_retexturing;
		char namewe[256];

		Com_sprintf(name, sizeof(name), "pics/%s", arg);
		r_retexturing = Cvar_Get("r_retexturing", "1", CVAR_ARCHIVE);

		/* Remove the extension */
		Mem_Set(namewe, 0, 256);
		Mem_Copy(namewe, name, strlen(name) - strlen(dot));

		if (r_retexturing->value)
		{
			cin.color_bits = 32;

			cin.pic = SCR_LoadHiColor(namewe, "tga", &cin.width, &cin.height,
				&palette, &cin.color_bits);

			if (!cin.pic)
			{
				cin.pic = SCR_LoadHiColor(namewe, "jpg", &cin.width, &cin.height,
					&palette, &cin.color_bits);
			}

			if (!cin.pic)
			{
				cin.pic = SCR_LoadHiColor(namewe, "png", &cin.width, &cin.height,
					&palette, &cin.color_bits);
			}

			#ifdef PLATFORM_PC
			if (!cin.pic)
			{
				byte *dds_data = NULL;
				int dds_w = 0, dds_h = 0;
				char dds_name[256];
				Q_strlcpy(dds_name, namewe, sizeof(dds_name));
				Q_strlcat(dds_name, ".dds", sizeof(dds_name));
				if (DDS_LoadRGBA(dds_name, &dds_data, &dds_w, &dds_h))
				{
					cin.width = dds_w;
					cin.height = dds_h;
					cin.color_bits = 32;
					cin.pic = Mem_Alloc((size_t)dds_w * dds_h * 4);
					if (cin.pic)
						Mem_Copy(cin.pic, dds_data, (size_t)dds_w * dds_h * 4);
					Z_Free(dds_data);
				}
			}
			#endif
		}

		if (!cin.pic)
		{
			cin.pic = SCR_LoadHiColor(namewe, dot + 1, &cin.width, &cin.height,
				&palette, &cin.color_bits);
		}
	
		re.SetPalette(palette);

		cl.cinematicframe = -1;
		cl.cinematictime = Sys_Milliseconds();
		SCR_EndLoadingPlaque();

		cls.state = ca_active;

		if (!cin.pic)
		{
			Com_Printf("%s not found.\n", name);
			cl.cinematictime = 0;
		}
		else 
		{
			cls.key_dest = key_game;
			if (palette)
			{
				Mem_Copy(cl.cinematicpalette, palette, sizeof(cl.cinematicpalette));
				Z_Free(palette);
			}
		}

		return;
	}

	/* Redirect to dedicated RoQ module if needed */
	if (SCR_PlayRoq(arg, dot))
		return;

	Com_sprintf(name, sizeof(name), "video/%s", arg);
	FS_FOpenFile(name, &cl.cinematic_file, false);
	// Sys_DebugPrintf("SCR_PlayCinematic: Opening %s -> Handle: %p (State: %d)\n", name, cl.cinematic_file, cls.state);

	if (!cl.cinematic_file)
	{
		// Sys_DebugPrintf("SCR_PlayCinematic: Failed to open %s\n", name);
		SCR_FinishCinematic();
		cl.cinematictime = 0; /* done */
		return;
	}

	SCR_EndLoadingPlaque();

	cin.color_bits = 8;
	cls.state = ca_active;

	FS_Read(&width, 4, cl.cinematic_file);
	FS_Read(&height, 4, cl.cinematic_file);
	cin.width = LittleLong(width);
	cin.height = LittleLong(height);

	FS_Read(&cin.s_rate, 4, cl.cinematic_file);
	cin.s_rate = LittleLong(cin.s_rate);
	FS_Read(&cin.s_width, 4, cl.cinematic_file);
	cin.s_width = LittleLong(cin.s_width);
	FS_Read(&cin.s_channels, 4, cl.cinematic_file);
	cin.s_channels = LittleLong(cin.s_channels);

	/*
	 * Use Hunk for CIN buffers. Optimized for 320x240 @ 8-bit.
	 * Total allocation reduction: ~1 MB saved by removing RoQ buffers from here.
	 *
	 * Item 4: Buffers must be 32-byte aligned so that Bridge_RAM_CopySQ
	 * (Store Queue write) can use them as a destination. ramcast only
	 * guarantees 8-byte alignment, so we over-allocate by 32 bytes and
	 * bump the returned pointer up to the next 32-byte boundary. The
	 * original pointer is kept in buffers_raw[] for Z_Free.
	 */
	{
		int i;
		const size_t frame_bytes = (size_t)cin.width * cin.height;
		for (i = 0; i < 3; i++) {
			cin.buffers_raw[i] = Z_TagMalloc(frame_bytes + 32, TAG_CINEMATIC);
			if (!cin.buffers_raw[i]) {
				cin.buffers[i] = NULL;
				break;
			}
			cin.buffers[i] = (byte *)(((uintptr_t)cin.buffers_raw[i] + 31) & ~(uintptr_t)31);
		}
	}

	/* Buffers sized for standard .cin frames */
	cin.compressed_buffer = Z_TagMalloc(128 * 1024, TAG_CINEMATIC);
	cin.samples_buffer = Z_TagMalloc(48 * 1024, TAG_SOUND); // 3 * 16KB

	if (!cin.buffers[0] || !cin.buffers[1] || !cin.buffers[2] ||
		!cin.compressed_buffer || !cin.samples_buffer)
	{
		SCR_StopCinematic();
		SCR_FinishCinematic();
		return;
	}

	Huff1TableInit();

	if (!cin.hnodes1 || !cin.huff_lut1)
	{
		SCR_StopCinematic();
		SCR_FinishCinematic();
		return;
	}

	cl.cinematicframe = 0;
	cin.pic = SCR_ReadNextFrame(cin.buffers[0]);
	cin.pic_pending = SCR_ReadNextFrame(cin.buffers[1]);
	cin.pic_pending2 = SCR_ReadNextFrame(cin.buffers[2]);
	
	if (!cin.pic)
	{
		SCR_StopCinematic();
		SCR_FinishCinematic();
		return;
	}

	cl.cinematictime = Sys_Milliseconds(); // Permitir salto inmediato
	cls.key_dest = key_game;
}
