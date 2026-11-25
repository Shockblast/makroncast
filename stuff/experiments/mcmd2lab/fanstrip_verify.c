/* fanstrip_verify — differential bench for the engine's glcmd fan->strip
 * rewrite (src/backends/video/models/fanstrip.c, r_fanstrip).
 *
 * Builds the REAL engine file with libc stubs (no duplication) and runs
 * Mod_ConvertFanStrips over every model passed in. The engine's own
 * lockstep validator already proves triangle-identity per model (any
 * failure aborts loud and keeps the legacy stream); this bench adds TA
 * vertex accounting so the win is measurable:
 *
 *   TA cost in  = sum over prims: fan n>=3 -> 3*(n-2), strip n>=3 -> n
 *   TA cost out = sum over prims: strip n>=3 -> n   (degenerates included:
 *                 zero-area, discarded by the TA, still cost a slot)
 *
 * Usage:
 *   make fanstrip-verify
 *   ./fanstrip_verify <model.md2|model.mcmd2> [...]
 *   make fanstrip-check   # whole baseq2 corpus (md2 + mcmd2), totals
 *
 * Exit status: number of models that failed validation (0 = all green).
 * Models without fans (or without >64-vert strips) are kept as-is by the
 * engine; they count as SKIPPED, not failures.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/header/shared.h"
#include "common/header/files.h"

extern int posix_memalign(void **memptr, size_t alignment, size_t size);

/* ---- engine stubs (libc only) ---- */
static cvar_t r_fanstrip_var = {
	(char *)"r_fanstrip", (char *)"1", NULL, 0, 0, 1.0f, NULL, NULL
};
cvar_t *r_fanstrip = &r_fanstrip_var;

/* last block handed out by the Hunk stub: the converted stream lives
 * there (the header's rewritten ofs_glcmds is a 32-bit island offset,
 * meaningless across disjoint harness mallocs -- never dereference it) */
static void *last_hunk;

void *
Hunk_Alloc_f(size_t size)
{
	void *p = NULL;
	size_t n = (size + 31) & ~(size_t)31;

	if (posix_memalign(&p, 32, n ? n : 32) != 0)
		return NULL;
	memset(p, 0, n ? n : 32);
	last_hunk = p;
	return p;
}

void
Com_Printf(const char *msg, ...)
{
	va_list args;

	va_start(args, msg);
	vprintf(msg, args);
	va_end(args);
}

void
Com_DPrintf(const char *msg, ...)
{
	va_list args;

	if (!getenv("FANSTRIP_VERBOSE"))
		return;
	printf("[d] ");
	va_start(args, msg);
	vprintf(msg, args);
	va_end(args);
}

/* ---- TA-cost accounting (counts only, no conversion) ---- */
static int
TA_CostStream(const int *in, int num, int *out_tris)
{
	const int *end = in + num;
	const int *p = in;
	int verts = 0;
	int tris = 0;

	while (p < end)
	{
		int count = *p++;
		int n = count < 0 ? -count : count;

		if (count == 0)
			break;
		if (n < 1 || p + 3 * n > end)
			return -1;
		if (n >= 3)
		{
			if (count < 0)
			{
				verts += 3 * (n - 2);
				tris += n - 2;
			}
			else
			{
				verts += n;
				tris += n - 2;
			}
		}
		p += 3 * n;
	}
	if (out_tris)
		*out_tris = tris;
	return verts;
}

/* ---- driver ---- */
extern int Mod_ConvertFanStrips(dmdl_t *hdr, const byte *file_start,
	const byte *file_end, const char *mod_name);

static const char *dump_dir; /* --dump DIR: write final glcmd stream per model */

static uint32_t
rd32le(const uint8_t *b)
{
	return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
		((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

/* True when the stream holds anything worth converting (a fan with >=3
 * verts, or a strip longer than the TA chunk cap). */
static int
HasConvertible(const int *glcmds, int num)
{
	const int *p = glcmds;
	const int *end = glcmds + num;

	while (p < end)
	{
		int count = *p++;
		int n = count < 0 ? -count : count;

		if (count == 0)
			return 0;
		if (n < 1 || p + 3 * n > end)
			return 0;
		if ((count < 0 && n >= 3) || n > 64)
			return 1;
		p += 3 * n;
	}
	return 0;
}

static void
dump_stream(const char *path, const int *glcmds, int num)
{
	FILE *f;
	char outpath[4096];
	size_t i, k;

	if (!dump_dir)
		return;
	k = strlen(dump_dir);
	if (k + 2 >= sizeof(outpath))
		return;
	memcpy(outpath, dump_dir, k);
	outpath[k++] = '/';
	for (i = 0; path[i] && k + 8 < sizeof(outpath); i++)
		outpath[k++] = (path[i] == '/') ? '_' : path[i];
	memcpy(outpath + k, ".glcmds", 8);
	f = fopen(outpath, "wb");
	if (!f)
		return;
	fwrite(glcmds, sizeof(int), (size_t)num, f);
	fclose(f);
}

static int
test_file(const char *path, long *ta_in, long *ta_out, int *converted)
{
	FILE *f;
	long len;
	uint8_t *buf;
	uint8_t *fbuf;
	size_t n;
	int *glcmds;
	int num;
	dmdl_t *hdr = NULL;
	dmdl_t *fake = NULL;
	int rc;
	int tin, tout;
	int want;
	int *ng;

	f = fopen(path, "rb");
	if (!f)
	{
		printf("%-60s CANNOT OPEN\n", path);
		return 0;
	}
	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc(len ? len : 1);
	n = fread(buf, 1, len, f);
	fclose(f);
	if ((long)n != len)
	{
		printf("%-60s SHORT READ\n", path);
		free(buf);
		return 0;
	}

	if (len > 12 && memcmp(buf, "IDP2", 4) == 0)
	{
		hdr = (dmdl_t *)buf;
		fbuf = buf;
		glcmds = (int *)(buf + hdr->ofs_glcmds);
		num = hdr->num_glcmds;
	}
	else if (len > 68 && memcmp(buf, "MCMD", 4) == 0)
	{
		uint8_t *blk;
		uint32_t ng = rd32le(buf + 20);
		uint32_t og = rd32le(buf + 64);

		/* fake header immediately before a copy of the file, like the
		 * hunk-resident scaffold in the engine: ofs_glcmds stays a
		 * small positive int (a heap-scattered fake can be >4 GB away
		 * from the file, truncating the offset) */
		blk = malloc(sizeof(dmdl_t) + (len ? len : 1));
		fake = (dmdl_t *)blk;
		memset(fake, 0, sizeof(*fake));
		memcpy(blk + sizeof(dmdl_t), buf, len);
		fbuf = blk + sizeof(dmdl_t);
		fake->ofs_glcmds = (int)sizeof(dmdl_t) + (int)og;
		fake->num_glcmds = (int)ng;
		hdr = fake;
		glcmds = (int *)(fbuf + og);
		num = (int)ng;
	}
	else
	{
		printf("%-60s UNKNOWN MAGIC\n", path);
		free(buf);
		return 0;
	}

	tin = TA_CostStream(glcmds, num, NULL);
	if (tin < 0)
	{
		/* overrun/malformed counts: not even walkable (the legacy
		 * renderer would walk OOB here too). Nothing to dump safely;
		 * the differ agrees via its own bounds-checked parse. */
		printf("%-60s MALFORMED INPUT\n", path);
		free(buf);
		free(fake);
		return 0;
	}
	want = HasConvertible(glcmds, num);
	*ta_in += tin;
	rc = Mod_ConvertFanStrips(hdr, fbuf, fbuf + len, path);
	if (rc > 0)
	{
		/* converted stream is the last hunk block (see above) */
		ng = (int *)last_hunk;
		tout = TA_CostStream(ng, hdr->num_glcmds, NULL);
		if (tout < 0)
		{
			printf("%-60s MALFORMED OUTPUT\n", path);
			free(ng);
			free(buf);
			free(fake);
			return 1;
		}
		*ta_out += tout;
		(*converted)++;
		printf("%-60s ok %d -> %d ints, ta %d -> %d\n", path,
			num, hdr->num_glcmds, tin, tout);
		dump_stream(path, ng, hdr->num_glcmds);
		free(ng);
	}
	else if (want)
	{
		/* had convertible prims but kept legacy: the input walk or
		 * the lockstep proof rejected it. The differ has the final
		 * say (byte agreement); this line marks files worth a look. */
		*ta_out += tin;
		printf("%-60s kept-legacy DESPITE FANS\n", path);
		dump_stream(path, glcmds, num);
	}
	else
	{
		*ta_out += tin;
		printf("%-60s kept-legacy (no fans)\n", path);
		dump_stream(path, glcmds, num);
	}

	free(buf);
	free(fake);
	return 0;
}

int
main(int argc, char **argv)
{
	int i, fails, files;
	long ta_in, ta_out;
	int converted;

	if (argc < 2)
	{
		printf("usage: %s [--dump DIR] <model.md2|model.mcmd2> [...]\n", argv[0]);
		return 2;
	}
	fails = 0;
	files = 0;
	ta_in = 0;
	ta_out = 0;
	converted = 0;
	for (i = 1; i < argc; i++)
	{
		if (!strcmp(argv[i], "--dump") && i + 1 < argc)
		{
			dump_dir = argv[++i];
			continue;
		}
		files++;
		fails += test_file(argv[i], &ta_in, &ta_out, &converted);
	}
	printf("models=%d converted=%d ta_verts: %ld -> %ld (-%.1f%%)\n",
		files, converted, ta_in, ta_out,
		ta_in ? (100.0 * (ta_in - ta_out) / (double)ta_in) : 0.0);
	return fails != 0;
}
