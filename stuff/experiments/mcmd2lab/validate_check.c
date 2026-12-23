/*
 * validate_check - bench for engine model_validate.c (MD2/MCMD2 load
 * validation). Compiles the real engine file with no engine dependencies
 * (same pattern as fanstrip_verify.c).
 *
 * Usage:
 *   ./validate_check --self          # synthetic valid + corrupt cases
 *   ./validate_check <models...>     # every file must be accepted
 */

#include "backends/video/models/model_validate.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void
wr32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xffu);
	p[1] = (uint8_t)((v >> 8) & 0xffu);
	p[2] = (uint8_t)((v >> 16) & 0xffu);
	p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void
wr32s(uint8_t *p, int32_t v)
{
	wr32(p, (uint32_t)v);
}

static uint32_t
rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
		((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void
expect(const char *name, int got, int want)
{
	if (!!got != !!want)
	{
		printf("FAIL %-40s got=%d want=%d\n", name, !!got, !!want);
		failures++;
	}
}

static int
build_md2(uint8_t *buf, int cap, const int32_t *gl, int ngl,
	int num_xyz, int *out_len)
{
	int framesize = 40 + num_xyz * 4;
	int ofs_st = 68;
	int ofs_tris = ofs_st + 4;
	int ofs_frames = ofs_tris + 12;
	int ofs_gl = ofs_frames + framesize;
	int end = ofs_gl + ngl * 4;
	int i;

	if (end > cap)
		return 0;
	memset(buf, 0, (size_t)end);
	wr32s(buf + 0, IDALIASHEADER);
	wr32s(buf + 4, ALIAS_VERSION);
	wr32s(buf + 8, 64);
	wr32s(buf + 12, 64);
	wr32s(buf + 16, framesize);
	wr32s(buf + 20, 0);          /* skins */
	wr32s(buf + 24, num_xyz);
	wr32s(buf + 28, 1);          /* num_st */
	wr32s(buf + 32, 1);          /* num_tris */
	wr32s(buf + 36, ngl);
	wr32s(buf + 40, 1);          /* num_frames */
	wr32s(buf + 44, ofs_st);     /* ofs_skins */
	wr32s(buf + 48, ofs_st);
	wr32s(buf + 52, ofs_tris);
	wr32s(buf + 56, ofs_frames);
	wr32s(buf + 60, ofs_gl);
	wr32s(buf + 64, end);
	for (i = 0; i < ngl; i++)
		wr32s(buf + ofs_gl + 4 * i, gl[i]);
	/* Frame vertices: lightnormalindex in range. */
	for (i = 0; i < num_xyz; i++)
		buf[ofs_frames + 40 + i * 4 + 3] = (uint8_t)i;
	*out_len = end;
	return 1;
}

static int
build_mcmd(uint8_t *buf, int cap, int version, const int32_t *gl, int ngl,
	int *out_len)
{
	int grpsz = (version == MCMD_VERSION_2) ? 48 : 24;
	int basehdr = (version == MCMD_VERSION_2) ? 1 : 25;
	int recsz = basehdr + 3 * 4;
	int ofs_skins = 68;
	int ofs_groups = ofs_skins;
	int ofs_framedir = ofs_groups + grpsz;
	int ofs_st = ofs_framedir + 4;
	int ofs_tris = ofs_st + 4;
	int ofs_gl = ofs_tris + 12;
	int rec = ofs_gl + ngl * 4;
	int end = rec + recsz;
	int i;

	if (end > cap)
		return 0;
	memset(buf, 0, (size_t)end);
	wr32(buf + 0, MCMD_MAGIC);
	wr32(buf + 4, (uint32_t)version);
	wr32(buf + 8, 3);            /* num_xyz */
	wr32(buf + 12, 1);           /* num_st */
	wr32(buf + 16, 1);           /* num_tris */
	wr32(buf + 20, (uint32_t)ngl);
	wr32(buf + 24, 1);           /* num_frames */
	wr32(buf + 28, 1);           /* num_groups */
	wr32(buf + 32, 0);           /* num_skins */
	wr32(buf + 36, 64);
	wr32(buf + 40, 64);
	wr32(buf + 44, (uint32_t)ofs_skins);
	wr32(buf + 48, (uint32_t)ofs_groups);
	wr32(buf + 52, (uint32_t)ofs_framedir);
	wr32(buf + 56, (uint32_t)ofs_st);
	wr32(buf + 60, (uint32_t)ofs_tris);
	wr32(buf + 64, (uint32_t)ofs_gl);
	wr32(buf + ofs_groups + 16, 0);   /* first */
	wr32(buf + ofs_groups + 20, 1);   /* count */
	wr32(buf + ofs_framedir, (uint32_t)rec);
	for (i = 0; i < ngl; i++)
		wr32s(buf + ofs_gl + 4 * i, gl[i]);
	buf[rec] = 0;                /* kind 0 (ABS) */
	*out_len = end;
	return 1;
}

static void
run_self(void)
{
	uint8_t b[1024], c[1024];
	int len;
	int32_t strip[] = { 3, 0, 0, 0, 0, 0, 1, 0, 0, 2, 0 };
	int32_t fan[] = { -3, 0, 0, 0, 0, 0, 1, 0, 0, 2, 0 };
	int32_t noterm[] = { 3, 0, 0, 0, 0, 0, 1, 0, 0, 2 };
	int32_t overrun[] = { 3, 0, 0, 0, 0 };
	int32_t badidx[] = { 3, 0, 0, 0, 0, 0, 1, 0, 0, 3, 0 };
	int32_t badcount[] = { -4097, 0 };
	int ofs_rec;

	/* --- MD2 --- */
	if (!build_md2(b, sizeof(b), strip, 11, 3, &len))
	{
		printf("FAIL build_md2\n");
		failures++;
		return;
	}
	expect("md2 valid strip", Alias_MD2ValidateFile(b, len), 1);
	expect("md2 valid fan", (build_md2(c, sizeof(c), fan, 11, 3, &len)
		&& Alias_MD2ValidateFile(c, len)), 1);

	expect("md2 short", Alias_MD2ValidateFile(b, 67), 0);
	memcpy(c, b, (size_t)len); c[0] = 'X';
	expect("md2 bad ident", Alias_MD2ValidateFile(c, len), 0);
	memcpy(c, b, (size_t)len); wr32s(c + 4, 7);
	expect("md2 bad version", Alias_MD2ValidateFile(c, len), 0);
	memcpy(c, b, (size_t)len); wr32s(c + 64, len + 1);
	expect("md2 ofs_end out", Alias_MD2ValidateFile(c, len), 0);
	memcpy(c, b, (size_t)len); wr32s(c + 48, len);
	expect("md2 section out", Alias_MD2ValidateFile(c, len), 0);
	memcpy(c, b, (size_t)len); wr32s(c + 16, 44);
	expect("md2 framesize small", Alias_MD2ValidateFile(c, len), 0);
	memcpy(c, b, (size_t)len); wr32s(c + 40, 0);
	expect("md2 zero frames", Alias_MD2ValidateFile(c, len), 0);
	memcpy(c, b, (size_t)len); wr32s(c + 36, 0);
	expect("md2 zero glcmds", Alias_MD2ValidateFile(c, len), 0);
	if (build_md2(c, sizeof(c), noterm, 10, 3, &len))
		expect("md2 no terminator", Alias_MD2ValidateFile(c, len), 0);
	if (build_md2(c, sizeof(c), overrun, 5, 3, &len))
		expect("md2 glcmd overrun", Alias_MD2ValidateFile(c, len), 0);
	if (build_md2(c, sizeof(c), badidx, 11, 3, &len))
		expect("md2 bad index", Alias_MD2ValidateFile(c, len), 0);
	if (build_md2(c, sizeof(c), badcount, 2, 3, &len))
		expect("md2 bad count", Alias_MD2ValidateFile(c, len), 0);

	/* --- MCMD2 v1 --- */
	if (!build_mcmd(b, sizeof(b), 1, strip, 11, &len))
	{
		printf("FAIL build_mcmd v1\n");
		failures++;
		return;
	}
	expect("mcmd v1 valid", Alias_MCMDContainerValid(b, len), 1);
	if (build_mcmd(c, sizeof(c), 2, strip, 11, &len))
		expect("mcmd v2 valid", Alias_MCMDContainerValid(c, len), 1);
	else
	{
		printf("FAIL build_mcmd v2\n");
		failures++;
	}

	/* rebuild v1 for mutations */
	build_mcmd(b, sizeof(b), 1, strip, 11, &len);
	{
		int ofd = (int)rd32(b + 52);
		ofs_rec = (int)rd32(b + ofd);
	}

	expect("mcmd short", Alias_MCMDContainerValid(b, 67), 0);
	memcpy(c, b, (size_t)len); c[0] = 'X';
	expect("mcmd bad magic", Alias_MCMDContainerValid(c, len), 0);
	memcpy(c, b, (size_t)len); wr32(c + 4, 3);
	expect("mcmd bad version", Alias_MCMDContainerValid(c, len), 0);
	memcpy(c, b, (size_t)len); wr32(c + 48, (uint32_t)len);
	expect("mcmd groups out", Alias_MCMDContainerValid(c, len), 0);
	memcpy(c, b, (size_t)len); wr32(c + 28, 0);
	expect("mcmd zero groups", Alias_MCMDContainerValid(c, len), 0);
	memcpy(c, b, (size_t)len); wr32(c + (int)rd32(b + 48) + 20, 0);
	expect("mcmd group count 0", Alias_MCMDContainerValid(c, len), 0);
	memcpy(c, b, (size_t)len); wr32(c + (int)rd32(b + 48) + 16, 1);
	expect("mcmd group range", Alias_MCMDContainerValid(c, len), 0);
	memcpy(c, b, (size_t)len); wr32(c + 52, (uint32_t)len);
	expect("mcmd framedir out", Alias_MCMDContainerValid(c, len), 0);
	memcpy(c, b, (size_t)len); c[ofs_rec] = 2;
	expect("mcmd bad kind", Alias_MCMDContainerValid(c, len), 0);
	memcpy(c, b, (size_t)len); c[ofs_rec] = 1; wr32(c + ofs_rec + 25, 100000);
	expect("mcmd kind1 nbits", Alias_MCMDContainerValid(c, len), 0);
	expect("mcmd truncated record", Alias_MCMDContainerValid(b, len - 1), 0);
	build_mcmd(b, sizeof(b), 1, badidx, 11, &len);
	expect("mcmd bad glcmd index", Alias_MCMDContainerValid(b, len), 0);
	build_mcmd(b, sizeof(b), 1, noterm, 10, &len);
	expect("mcmd no glcmd terminator", Alias_MCMDContainerValid(b, len), 0);
}

static uint8_t *
read_file(const char *path, long *out_len)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf;
	long len;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len < 0)
	{
		fclose(f);
		return NULL;
	}
	buf = malloc((size_t)(len ? len : 1));
	if (!buf)
	{
		fclose(f);
		return NULL;
	}
	if (fread(buf, 1, (size_t)len, f) != (size_t)len)
	{
		free(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	*out_len = len;
	return buf;
}

int
main(int argc, char **argv)
{
	int i;

	if (argc >= 2 && strcmp(argv[1], "--self") == 0)
	{
		run_self();
		printf("validate self-tests: %s (%d failure(s))\n",
			failures ? "FAIL" : "OK", failures);
		return failures ? 1 : 0;
	}

	if (argc < 2)
	{
		printf("usage: %s --self | <models...>\n", argv[0]);
		return 2;
	}

	for (i = 1; i < argc; i++)
	{
		long len;
		uint8_t *buf = read_file(argv[i], &len);
		int ok;

		if (!buf)
		{
			printf("%s: READ ERROR\n", argv[i]);
			failures++;
			continue;
		}
		if (len >= 4 && memcmp(buf, "IDP2", 4) == 0)
			ok = Alias_MD2ValidateFile(buf, (int)len);
		else if (len >= 4 && memcmp(buf, "MCMD", 4) == 0)
			ok = Alias_MCMDContainerValid(buf, len);
		else
		{
			printf("%s: UNKNOWN FORMAT\n", argv[i]);
			failures++;
			free(buf);
			continue;
		}
		if (ok)
			printf("%s: OK\n", argv[i]);
		else
		{
			printf("%s: REJECTED\n", argv[i]);
			failures++;
		}
		free(buf);
	}
	printf("validate check: %d failure(s)\n", failures);
	return failures ? 1 : 0;
}
