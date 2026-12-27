#include <stdint.h>
#include <stddef.h>
#include "mcmd2.h"
#ifndef OPT_VARIANT
#define OPT_VARIANT 0
#endif
#if OPT_VARIANT == 1 || OPT_VARIANT == 2 || OPT_VARIANT == 3
extern void mcmd_vlc_init(void);
#endif

#ifndef BENCH_ITERS
#define BENCH_ITERS 100
#endif

/* ---- minimal runtime / syscalls for qemu-sh4 Linux ---- */
static long sys_write(long fd, const void *buf, long n)
{
	register long r3 asm("r3") = 4;
	register long r4 asm("r4") = fd;
	register long r5 asm("r5") = (long)buf;
	register long r6 asm("r6") = n;
	register long ret asm("r0");
	asm volatile("trapa #0x10" : "=r"(ret) : "r"(r3), "r"(r4), "r"(r5), "r"(r6) : "memory", "t");
	return ret;
}
static void sys_exit(long code)
{
	register long r3 asm("r3") = 1;
	register long r4 asm("r4") = code;
	asm volatile("trapa #0x10" : : "r"(r3), "r"(r4) : "memory", "t");
	for (;;) {}
}
void *memcpy(void *d, const void *s, size_t n)
{
	unsigned char *dd = d; const unsigned char *ss = s;
	while (n--) *dd++ = *ss++;
	return d;
}
void *memset(void *d, int c, size_t n)
{
	unsigned char *dd = d;
	while (n--) *dd++ = (unsigned char)c;
	return d;
}
void *malloc(size_t n) { (void)n; return 0; }
void free(void *p) { (void)p; }
void MCMD_Close(mcmd_t *m);

/* Hunk_Alloc stub: decoding only needs tables from OpenBuffer */
static unsigned char hunk_arena[65536];
static unsigned int hunk_used;
void *Hunk_Alloc_f(size_t size)
{
	unsigned int a = (hunk_used + 15u) & ~15u;
	void *p = hunk_arena + a;
	hunk_used = a + (unsigned int)size;
	return p;
}

/* embedded model from objcopy */
extern const unsigned char binary_soldier_mcmd2_start[];
extern const unsigned char binary_soldier_mcmd2_end[];

static unsigned char scratch[2048*4];
static unsigned char out0[2048*4], out1[2048*4];

static void putnum(long v)
{
	char buf[24]; int i = 0;
	if (v == 0) { sys_write(1, "0", 1); return; }
	if (v < 0) { sys_write(1, "-", 1); v = -v; }
	while (v > 0) { buf[i++] = '0' + (v % 10); v /= 10; }
	while (i--) sys_write(1, &buf[i], 1);
}

int main(void)
{
	mcmd_t m;
	const unsigned char *buf = binary_soldier_mcmd2_start;
	long size = (long)(binary_soldier_mcmd2_end - binary_soldier_mcmd2_start);
	float sc[3], tr[3];
	int i, n, iters, target, prev;
	unsigned char *src, *dst;
	unsigned int checksum = 0;
	long N;

	#if OPT_VARIANT == 1 || OPT_VARIANT == 2 || OPT_VARIANT == 3
	mcmd_vlc_init();
	#endif
	if (MCMD_OpenBuffer(&m, buf, size) != 0)
	{
		sys_write(1, "openfail\n", 9);
		return 1;
	}
	m.scratch = scratch;

	/* mode 0: decode a whole run repeatedly from head (MCMD_Decode). */
	/* use largest group; find it in m.groups */
	iters = BENCH_ITERS;
	N = 0;
	for (n = 0; n < iters; n++)
	{
		uint32_t glen = 0, gfirst = 0;
		for (i = 0; i < (int)m.num_groups; i++)
		{
			if (m.groups[i].count > glen)
			{
				glen = m.groups[i].count;
				gfirst = m.groups[i].first;
			}
		}
		/* decode every frame sequentially using cached start (like EnsureFrames) */
		prev = (int)gfirst;
		MCMD_Decode(&m, prev, sc, tr, out0);
		N++;
		src = out0; dst = out1;
		for (target = prev + 1; target < (int)(gfirst + glen); target++)
		{
			if (MCMD_DecodeFrom(&m, target, prev, src, sc, tr, dst) != 0)
			{
				sys_write(1, "decodefail\n", 11);
				return 2;
			}
			prev = target;
			{ unsigned char *t = src; src = dst; dst = t; }
			N++;
		}
		checksum += src[0] + src[(int)m.num_xyz * 4 - 1];
	}
	sys_write(1, "ok ", 3);
	putnum(N);
	sys_write(1, " checksum ", 10);
	putnum((long)(checksum & 0xffff));
	sys_write(1, "\n", 1);
	return (int)(checksum & 0x7f);
}

/* entry for bare-metal ELF */
void _start(void)
{
	int r = main();
	sys_exit(r);
}
