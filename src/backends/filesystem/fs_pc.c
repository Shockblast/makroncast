#include "../../common/header/common.h"
#include "../../common/header/vmu.h"
#include "../hal_fs.h"
#include <stdio.h>
#include <dirent.h>
#include <string.h>

/*
 * IO_FOpen (Standard POSIX)
 */
FILE *IO_FOpen(const char *path, const char *mode)
{
	return fopen(path, mode);
}

/*
 * IO_FRead
 */
size_t IO_FRead(void *ptr, size_t size, size_t nmemb, FILE *stream)
{
	return fread(ptr, size, nmemb, stream);
}

/*
 * IO_FSeek
 */
int IO_FSeek(FILE *stream, long offset, int whence)
{
	return fseek(stream, offset, whence);
}

/*
 * IO_FTell
 */
long IO_FTell(FILE *stream)
{
	return ftell(stream);
}

/*
 * IO_FClose
 */
int IO_FClose(FILE *stream)
{
	return fclose(stream);
}

/*
 * Q_fopen (Standard wrapper needed by engine)
 */
FILE *Q_fopen(const char *file, const char *mode)
{
	return IO_FOpen(file, mode);
}


/* slot names are short alphanumeric tags ("S0", "A05", "AUTO");
   the backend anchors them as MKQ2_<slot>. Anything else could
   escape the sim directory, so it is rejected here. */
static int
VMU_SlotOk(const char *slot)
{
	size_t i, n;

	if (!slot)
	{
		return 0;
	}

	n = strlen(slot);

	if ((n < 2) || (n > 4))
	{
		return 0;
	}

	for (i = 0; i < n; i++)
	{
		char c = slot[i];

		if (!((c >= '0' && c <= '9') ||
			(c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')))
		{
			return 0;
		}
	}

	return 1;
}

/*
 * VMU slots (PC simulation: plain payload files under <gamedir>/vmu_sim).

 * port/unit select nothing here; they exist so the engine can use one
 * call path on every platform.
 */
int
IO_VMURead(int port, int unit, const char *gamedir, const char *slot,
	unsigned char *buf, unsigned cap, unsigned *outlen,
	char *err, size_t errlen)
{
	char path[MAX_OSPATH];
	FILE *f;
	long size;

	(void)port;
	(void)unit;

	if (!gamedir || !VMU_SlotOk(slot))
	{
		Com_sprintf(err, errlen, "bad VMU slot");
		return -1;
	}

	Com_sprintf(path, sizeof(path), "%s/vmu_sim/MKQ2_%s",
		gamedir, slot);
	f = IO_FOpen(path, "rb");

	if (!f)
	{
		Com_sprintf(err, errlen, "can't open %s", path);
		return -1;
	}

	if (IO_FSeek(f, 0, SEEK_END) != 0)
	{
		Com_sprintf(err, errlen, "can't seek %s", path);
		IO_FClose(f);
		return -1;
	}

	size = IO_FTell(f);

	if ((size < 0) || ((unsigned)size > cap))
	{
		Com_sprintf(err, errlen, "bad size %ld", size);
		IO_FClose(f);
		return -1;
	}

	IO_FSeek(f, 0, SEEK_SET);

	if (IO_FRead(buf, 1, (size_t)size, f) != (size_t)size)
	{
		Com_sprintf(err, errlen, "can't read %s", path);
		IO_FClose(f);
		return -1;
	}

	IO_FClose(f);
	*outlen = (unsigned)size;
	return 0;
}

int
IO_VMUWrite(int port, int unit, const char *gamedir, const char *slot,
	const unsigned char *buf, unsigned len, int *blocks,
	char *err, size_t errlen)
{
	char path[MAX_OSPATH];
	char dir[MAX_OSPATH];
	FILE *f;

	(void)port;
	(void)unit;

	if (!gamedir || !VMU_SlotOk(slot))
	{
		Com_sprintf(err, errlen, "bad VMU slot");
		return -1;
	}

	if (len == 0)
	{
		Com_sprintf(err, errlen, "nothing to write");
		return -1;
	}

	Com_sprintf(dir, sizeof(dir), "%s/vmu_sim", gamedir);
	Sys_Mkdir(dir);
	Com_sprintf(path, sizeof(path), "%s/MKQ2_%s", dir, slot);
	f = IO_FOpen(path, "wb");

	if (!f)
	{
		Com_sprintf(err, errlen, "couldn't write %s", path);
		return -1;
	}

	if (fwrite(buf, 1, len, f) != len)
	{
		Com_sprintf(err, errlen, "write failed (%s)", path);
		fclose(f);
		return -1;
	}

	fclose(f);

	if (blocks)
	{
		*blocks = (int)((len + 511) / 512);
	}

	return 0;
}

int
IO_VMUCardStatus(int port, int unit, int *freeblocks)
{
	(void)port;
	(void)unit;
	(void)freeblocks;
	return IO_VMU_NODEV;
}

/* Delete one slot file. Quiet when missing (returns 0): listing
   decides what exists, deletion never probes. */
int
IO_VMUDelete(int port, int unit, const char *gamedir, const char *slot,
	char *err, size_t errlen)
{
	char path[MAX_OSPATH];

	(void)port;
	(void)unit;
	(void)err;
	(void)errlen;

	if (!gamedir || !VMU_SlotOk(slot))
	{
		Com_sprintf(err, errlen, "bad VMU slot");
		return -1;
	}

	Com_sprintf(path, sizeof(path), "%s/vmu_sim/MKQ2_%s",
		gamedir, slot);

	/* missing file is not an error: the menu lists first */
	if (remove(path) != 0)
	{
		return 0;
	}

	return 0;
}

/* Drop the whole per-map trail (new campaign). Lists the sim
   dir once and deletes only what is there: no spam. */
int
IO_VMUWipeAutos(int port, int unit, const char *gamedir, char *err,
	size_t errlen)
{
	char path[MAX_OSPATH];
	DIR *dp;

	(void)port;
	(void)unit;
	(void)err;
	(void)errlen;

	if (!gamedir)
	{
		return -1;
	}

	Com_sprintf(path, sizeof(path), "%s/vmu_sim", gamedir);
	dp = opendir(path);

	if (!dp)
	{
		return 0;
	}

	for (;;)
	{
		struct dirent *de = readdir(dp);

		if (!de)
		{
			break;
		}

		if (strncmp(de->d_name, "MKQ2_A", 6) != 0)
		{
			continue;
		}

		Com_sprintf(path, sizeof(path), "%s/vmu_sim/%s",
			gamedir, de->d_name);
		remove(path);
	}

	closedir(dp);
	return 0;
}

/* List MKQ2_* slot files (names only, single directory read). */
int
IO_VMUList(int port, int unit, const char *gamedir, char names[][16],
	int cap)
{
	char path[MAX_OSPATH];
	DIR *dp;
	int n = 0;

	(void)port;
	(void)unit;

	if (!gamedir || !names || (cap <= 0))
	{
		return -1;
	}

	Com_sprintf(path, sizeof(path), "%s/vmu_sim", gamedir);
	dp = opendir(path);

	if (!dp)
	{
		return 0;
	}

	for (;;)
	{
		struct dirent *de = readdir(dp);

		if (!de)
		{
			break;
		}

		if (strncmp(de->d_name, "MKQ2_", 5) != 0)
		{
			continue;
		}

		if (n >= cap)
		{
			break;
		}

		Q_strlcpy(names[n], de->d_name, 16);
		n++;
	}

	closedir(dp);
	return n;
}

/* PC sim: no hotplug (files appear/disappear via the OS directly). */
int
IO_VMUTopologyChanged(void)
{
	return 0;
}
