/*
 * Makroncast - fs_vmu.c
 *
 * VMU save storage and LCD screen icons: VMS package build/parse, CRC,
 * slot naming and transport. Saves only; independent from the diagnostic
 * subsystem.
 *
 * PC: one raw MKQ2U sidecar per slot under <gamedir>/save/<slot>/.
 * DC: VMS package through vmufs; the VMS CRC is computed with
 *     mkvl_crc16 (same algorithm as vmu_pkg_build/parse).
 *
 * The API is declared in filesystem.h (no separate fs_vmu.h header).
 * No Com_Printf inside this module: results/status are returned to
 * the caller (sv_savevmu.c), which prints the user-facing messages.
 */

#include "../../common/header/common.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FS_VMU_UNIT_FILE "MKQ2U"

#define FS_VMU_WRITE_QUEUE 4
#define FS_VMU_DONE_QUEUE 8

const char *
FS_VMU_StatusName(int status)
{
	switch (status)
	{
		case FS_VMU_OK:
			return "OK";
		case FS_VMU_ERR_NO_CARD:
			return "no memory card";
		case FS_VMU_ERR_NO_SPACE:
			return "not enough free space";
		case FS_VMU_ERR_WRITE:
			return "write failed";
		case FS_VMU_ERR_READ:
			return "read failed";
		case FS_VMU_ERR_BAD_SAVE:
			return "bad save";
		case FS_VMU_ERR_OPEN:
			return "open failed";
		case FS_VMU_ERR_NO_MEM:
			return "out of memory";
		case FS_VMU_ERR_BAD_SLOT:
			return "bad slot";
		case FS_VMU_ERR_RESERVED:
			return "reserved slot";
		case FS_VMU_ERR_LIST:
			return "list failed";
		case FS_VMU_ERR_INVALID:
			return "invalid argument";
		case FS_VMU_ERR_NOT_FOUND:
			return "not found";
		default:
			return "unknown error";
	}
}

int
FS_VMU_SlotSafe(const char *slot)
{
	size_t i, n;

	if (!slot || !slot[0])
	{
		return 0;
	}

	n = strlen(slot);
	if ((n == 0) || (n > FS_VMU_NAME_MAX))
	{
		return 0;
	}

	for (i = 0; i < n; i++)
	{
		char c = slot[i];
		int ok = (c >= 'A' && c <= 'Z') ||
			(c >= 'a' && c <= 'z') ||
			(c >= '0' && c <= '9') || (c == '_');

		if (!ok)
		{
			return 0;
		}
	}

	if (strstr(slot, ".."))
	{
		return 0;
	}

	return 1;
}

/* Reserved VMU file names (compared case-insensitively: the DC side
   uppercases every slot, so "auto"/"sys" collide with AUTO/SYS even
   though FS_VMU_SlotSafe allows lowercase). Manual saves may never
   take these: AUTO is the rolling checkpoint, SYS/MKQ2_SYS the
   finished flag. */
int
FS_VMU_SlotReserved(const char *slot)
{
	if (!slot || !slot[0])
	{
		return 1;
	}

	if (!Q_stricmp(slot, FS_VMU_AUTO_SLOT) ||
		!Q_stricmp(slot, "SYS") ||
		!Q_stricmp(slot, FS_VMU_SYS_FILE))
	{
		return 1;
	}

	return 0;
}

/* Only menu-relevant files enter the compact scan snapshot (latest Q2_
   names plus legacy names; other card files are ignored). */
static qboolean
FS_VMU_ScanKeep(const char *name)
{
	size_t n;

	if (!name || !name[0])
	{
		return false;
	}
	if (!Q_strncasecmp(name, "Q2_", 3))
	{
		return true;
	}
	if (!Q_strcasecmp(name, "AUTO") || !Q_strcasecmp(name, "MKQ2_AUTO"))
	{
		return true;
	}
	n = strlen(name);
	if ((n == 5) && !Q_strncasecmp(name, "SLOT", 4))
	{
		return true;
	}
	return false;
}

static void
FS_VMU_ScanEntry(void *user, const fs_vmu_entry_t *e)
{
	fs_vmu_scan_result_t *scan = (fs_vmu_scan_result_t *)user;
	fs_vmu_scan_entry_t *ent;
	mkvl_unit_t u;

	if (!scan || !e)
	{
		return;
	}
	if (!FS_VMU_ScanKeep(e->name))
	{
		return;
	}
	if (scan->count >= FS_VMU_SCAN_MAX)
	{
		scan->truncated = 1;
		return;
	}

	ent = &scan->entries[scan->count++];
	memset(ent, 0, sizeof(*ent));
	Q_strlcpy(ent->name, e->name ? e->name : "", sizeof(ent->name));
	ent->status = e->status;
	ent->blocks = e->blocks;
	ent->year = e->year;
	ent->month = e->month;
	ent->day = e->day;
	ent->hour = e->hour;
	ent->min = e->min;
	ent->map_id = -1;

	if ((e->status != FS_VMU_OK) || !e->data || (e->len == 0))
	{
		return;
	}
	if ((e->len == 9) && !memcmp(e->data, "MKQ2_SYS", 8))
	{
		return;
	}

	Mem_Zero(&u, sizeof(u));
	if ((mkvl_unit_parse(e->data, e->len, &u) != 0) ||
		(u.nmaps == 0) || (u.curmap >= u.nmaps))
	{
		return;
	}
	if (u.map_ids[u.curmap] >= (uint8_t)mkvl_map_count)
	{
		return;
	}
	ent->map_id = u.map_ids[u.curmap];
	ent->skill = u.skill;
	ent->nmaps = u.nmaps;
}

#ifdef PLATFORM_DC

#include <kos.h>
#include <dc/maple.h>
#include <dc/maple/vmu.h>
#include <dc/vmufs.h>

#define FS_VMU_ICON_COUNT 3
#define FS_VMU_ICON_PALETTE_BYTES 32
#define FS_VMU_ICON_BITMAP_BYTES 512
#define FS_VMU_ICON_FILE_BYTES (FS_VMU_ICON_PALETTE_BYTES + FS_VMU_ICON_BITMAP_BYTES)

/* Animated VMS icon frames baked by cook (raw palette+bitmap .vmi files).
   Loaded from the disc at save time; never embedded in the executable. */
static const char *const fs_vmu_icon_paths[FS_VMU_ICON_COUNT] = {
	"pics/vmu_save_icon0.vmi",
	"pics/vmu_save_icon1.vmi",
	"pics/vmu_save_icon2.vmi"
};

#define FS_VMU_DC_PREFIX "Q2_"
#define FS_VMU_DC_AUTO "Q2_AUTO"
#define FS_VMU_DC_SYS "Q2_SYS"
#define FS_VMU_DC_LEGACY_AUTO "AUTO"
#define FS_VMU_DC_LEGACY_SYS "MKQ2_SYS"

static int
FS_VMU_GetPortUnit(int *port, int *unit)
{
	cvar_t *cv;
	int p, u;

	cv = Cvar_Get("vmu_port", "a1", CVAR_ARCHIVE);
	if (!cv || strlen(cv->string) < 2)
	{
		return 0;
	}
	p = (cv->string[0] | 32) - 'a';
	u = cv->string[1] - '0';
	if ((p < 0) || (p > 3) || (u < 0) || (u > 5))
	{
		return 0;
	}
	if (port)
	{
		*port = p;
	}
	if (unit)
	{
		*unit = u;
	}
	return 1;
}

static maple_device_t *
FS_VMU_DeviceByPort(int port, int unit)
{
	if ((port < 0) || (port > 3) || (unit < 0) || (unit > 5))
	{
		return NULL;
	}
	return maple_enum_dev(port, unit);
}

static maple_device_t *
FS_VMU_Device(void)
{
	int p, u;

	if (!FS_VMU_GetPortUnit(&p, &u))
	{
		return NULL;
	}
	return FS_VMU_DeviceByPort(p, u);
}

static void
FS_VMU_DCLegacyName(char *out, size_t outlen, const char *slot)
{
	size_t i;

	/* Pre-Q2_ directory names, still read for card compatibility. */
	if (!strcmp(slot, FS_VMU_AUTO_SLOT))
	{
		Q_strlcpy(out, FS_VMU_DC_LEGACY_AUTO, outlen);
	}
	else if (!strcmp(slot, "SYS"))
	{
		Q_strlcpy(out, FS_VMU_DC_LEGACY_SYS, outlen);
	}
	else
	{
		Q_strlcpy(out, slot, outlen);
	}

	for (i = 0; out[i]; i++)
	{
		if ((out[i] >= 'a') && (out[i] <= 'z'))
		{
			out[i] -= 32;
		}
	}
}

static void
FS_VMU_DCName(char *out, size_t outlen, const char *slot)
{
	size_t i;

	/* Q2_-prefixed card filenames avoid colliding with other games'
	   generic names (SLOT0/AUTO) in the BIOS file manager. */
	if (!strcmp(slot, FS_VMU_AUTO_SLOT))
	{
		Q_strlcpy(out, FS_VMU_DC_AUTO, outlen);
	}
	else if (!strcmp(slot, "SYS"))
	{
		Q_strlcpy(out, FS_VMU_DC_SYS, outlen);
	}
	else if ((strlen(slot) + strlen(FS_VMU_DC_PREFIX)) <=
		VMU_FILENAME_SIZE)
	{
		Q_strlcpy(out, FS_VMU_DC_PREFIX, outlen);
		Q_strlcat(out, slot, outlen);
	}
	else
	{
		Q_strlcpy(out, slot, outlen);
	}

	for (i = 0; out[i]; i++)
	{
		if ((out[i] >= 'a') && (out[i] <= 'z'))
		{
			out[i] -= 32;
		}
	}
}

/* One directory pass for both pieces of metadata a write needs: the blocks
   already held by this file (overwriting reuses them, so the free-space
   check must count them) and whether the legacy filename still exists
   (skip the extra vmufs_delete setup/write when there is nothing to remove). */
static void
FS_VMU_CardScan(maple_device_t *dev, const char *name, const char *legacy,
	int *existing_blocks, qboolean *legacy_found)
{
	vmu_dir_t *dirs = NULL;
	int ndirs = 0;
	int i;
	int blocks = 0;
	qboolean found_legacy = false;
	qboolean check_legacy;
	char fn[VMU_FILENAME_SIZE + 1];

	if (existing_blocks)
		*existing_blocks = 0;
	if (legacy_found)
		*legacy_found = false;
	if (!dev || !name)
		return;

	check_legacy = (legacy && strcmp(legacy, name) != 0);

	if (vmufs_readdir(dev, &dirs, &ndirs) < 0)
	{
		return;
	}

	for (i = 0; i < ndirs; i++)
	{
		if (dirs[i].filetype == 0x00)
		{
			continue;
		}

		memcpy(fn, dirs[i].filename, VMU_FILENAME_SIZE);
		fn[VMU_FILENAME_SIZE] = '\0';

		if (blocks == 0 && strcmp(fn, name) == 0)
		{
			blocks = (int)dirs[i].filesize;
		}
		if (check_legacy && strcmp(fn, legacy) == 0)
		{
			found_legacy = true;
		}
	}

	free(dirs);
	if (existing_blocks)
		*existing_blocks = blocks;
	if (legacy_found)
		*legacy_found = found_legacy;
}

/* BCD byte -> decimal (0..99), -1 when not valid BCD. */
static int
FS_VMU_Bcd(uint8_t v)
{
	int hi = (v >> 4) & 0x0F;
	int lo = v & 0x0F;

	if ((hi > 9) || (lo > 9))
	{
		return -1;
	}
	return hi * 10 + lo;
}

/* Validates a raw VMS file (128 B header + icons + payload, CRC with the
   field zeroed) and slides the payload to the base. Shared by the
   single-slot read and the directory listing. */
static int
FS_VMU_StripVMS(uint8_t *file, int fsize, size_t *paylen)
{
	uint16_t want, save, got;
	uint32_t dlen;
	size_t hdr, total;
	uint32_t icons;

	if (!file || (fsize < 128))
	{
		return -1;
	}

	icons = (uint32_t)file[64] | ((uint32_t)file[65] << 8);
	if (icons > 4)
	{
		return -1;
	}

	hdr = 128 + (size_t)icons * 512;

	dlen = (uint32_t)file[72] | ((uint32_t)file[73] << 8) |
		((uint32_t)file[74] << 16) | ((uint32_t)file[75] << 24);

	if ((file[68] != 0) || (file[69] != 0) ||
		(hdr > (size_t)fsize) ||
		(dlen > (uint32_t)((size_t)fsize - hdr)))
	{
		return -1;
	}
	total = hdr + (size_t)dlen;

	want = (uint16_t)file[70] | ((uint16_t)file[71] << 8);
	save = want;
	file[70] = 0;
	file[71] = 0;
	got = mkvl_crc16(file, total);
	file[70] = (uint8_t)(save & 0xFF);
	file[71] = (uint8_t)((save >> 8) & 0xFF);

	if (got != want)
	{
		return -1;
	}

	if (hdr != 0)
	{
		memmove(file, file + hdr, (size_t)dlen);
	}

	*paylen = (size_t)dlen;
	return 0;
}

/* VMU LCD screen: cooked .lcd bitmaps (8-byte "VLCD" header + u16 LE width
   and height, then 1bpp rows MSB-left top-left). vmu_draw_lcd_rotated()
   needs 4-byte aligned input, so compose into a stack buffer. */
#define FS_VMU_LCD_HEADER_BYTES 8
#define FS_VMU_LCD_DEFAULT_MS 100
#define FS_VMU_LCD_GAMEPLAY_MS 100
#define FS_VMU_LCD_KIND_NONE 0
#define FS_VMU_LCD_KIND_DEFAULT 1
#define FS_VMU_LCD_KIND_GAMEPLAY 2

static void
FS_VMU_LCDDrawAll(const uint32_t *bitmap)
{
	int i = 0;
	maple_device_t *dev;
	int tries;
	int rc;

	while ((dev = maple_enum_type(i++, MAPLE_FUNC_LCD)) != NULL)
	{
		tries = 0;
		rc = MAPLE_EAGAIN;
		while ((rc == MAPLE_EAGAIN) && (tries++ < 16))
		{
			rc = vmu_draw_lcd_rotated(dev, bitmap);
			if (rc == MAPLE_EAGAIN)
			{
				thd_pass();
			}
		}
	}
}

static int
FS_VMU_LCDParse(const uint8_t *buf, int len, int *w, int *h, int *stride)
{
	int iw, ih, is;

	if (!buf || (len < FS_VMU_LCD_HEADER_BYTES) ||
		(memcmp(buf, "VLCD", 4) != 0))
	{
		return -1;
	}
	iw = (int)buf[4] | ((int)buf[5] << 8);
	ih = (int)buf[6] | ((int)buf[7] << 8);
	if ((iw <= 0) || (ih <= 0) || (iw > 4096) || (ih > FS_VMU_LCD_H))
	{
		return -1;
	}
	is = (iw + 7) >> 3;
	if (len != FS_VMU_LCD_HEADER_BYTES + is * ih)
	{
		return -1;
	}
	*w = iw;
	*h = ih;
	*stride = is;
	return 0;
}

static void
FS_VMU_LCDComposeStatic(const uint8_t *bits, int w, int h, int stride,
	uint8_t *out)
{
	int x, y, tx, ty;
	int ox = (FS_VMU_LCD_W - w) / 2;
	int oy = (FS_VMU_LCD_H - h) / 2;

	memset(out, 0, FS_VMU_LCD_BYTES);
	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			tx = ox + x;
			ty = oy + y;

			if ((bits[y * stride + (x >> 3)] & (0x80 >> (x & 7))) &&
				(tx >= 0) && (tx < FS_VMU_LCD_W) &&
				(ty >= 0) && (ty < FS_VMU_LCD_H))
			{
				out[ty * (FS_VMU_LCD_W / 8) + (tx >> 3)] |=
					0x80 >> (tx & 7);
			}
		}
	}
}

static void
FS_VMU_LCDComposeScroll(const uint8_t *bits, int w, int h, int stride,
	int scroll, uint8_t *out)
{
	int cols[FS_VMU_LCD_W];
	const uint8_t *row;
	int x, y, sx;

	memset(out, 0, FS_VMU_LCD_BYTES);

	/* Map screen x -> wrapped source column once (no per-pixel modulo:
	 * SH-4 has no hardware divide). Increasing scroll moves the image
	 * to the right on the VMU LCD. */
	sx = scroll;
	if ((sx < 0) || (sx >= w))
	{
		sx = 0;
	}
	for (x = 0; x < FS_VMU_LCD_W; x++)
	{
		cols[x] = sx;
		sx++;
		if (sx >= w)
		{
			sx = 0;
		}
	}

	for (y = 0; y < h; y++)
	{
		row = bits + y * stride;

		for (x = 0; x < FS_VMU_LCD_W; x++)
		{
			sx = cols[x];
			if (row[sx >> 3] & (0x80 >> (sx & 7)))
			{
				out[y * (FS_VMU_LCD_W / 8) + (x >> 3)] |=
					0x80 >> (x & 7);
			}
		}
	}
}

/* Default idle animation: q2logo scrolling strip (loaded lazily once and
   kept; shown whenever no gameplay/demo or static icon is active). */
static uint8_t *fs_vmu_lcd_default_bits = NULL;
static int fs_vmu_lcd_default_w = 0;
static int fs_vmu_lcd_default_h = 0;
static int fs_vmu_lcd_default_stride = 0;
static int fs_vmu_lcd_default_offset = 0;
static int fs_vmu_lcd_default_next_ms = 0;
static qboolean fs_vmu_lcd_default_tried = false;

/* Gameplay/demo animation: m_cursor atlas, loaded with the active session
   and freed when the session ends or a cinematic takes over. */
static uint8_t *fs_vmu_lcd_gameplay_bits = NULL;
static int fs_vmu_lcd_gameplay_h = 0;
static int fs_vmu_lcd_gameplay_stride = 0;
static int fs_vmu_lcd_gameplay_frames = 0;
static int fs_vmu_lcd_gameplay_frame = -1;
static int fs_vmu_lcd_gameplay_next_ms = 0;
static qboolean fs_vmu_lcd_gameplay_tried = false;

/* What is physically on the VMU LCD right now (so we know when it must be
   redrawn after switching between default/gameplay/static/blank). */
static int fs_vmu_lcd_shown_kind = FS_VMU_LCD_KIND_NONE;

int
FS_VMU_LCDShowFile(const char *path)
{
	void *ibuf = NULL;
	int ilen;
	int w, h, stride;
	uint32_t bmp[FS_VMU_LCD_BYTES / sizeof(uint32_t)];
	uint8_t *out = (uint8_t *)bmp;

	if (!path || !path[0])
	{
		return -1;
	}
	ilen = FS_LoadFile(path, &ibuf);
	if ((ilen <= 0) || !ibuf)
	{
		if (ibuf)
		{
			FS_FreeFile(ibuf);
		}
		return -1;
	}
	if ((FS_VMU_LCDParse((const uint8_t *)ibuf, ilen, &w, &h, &stride) != 0) ||
		(w > FS_VMU_LCD_W) || (h > FS_VMU_LCD_H))
	{
		FS_FreeFile(ibuf);
		return -1;
	}
	FS_VMU_LCDComposeStatic(
		(const uint8_t *)ibuf + FS_VMU_LCD_HEADER_BYTES, w, h, stride, out);
	FS_FreeFile(ibuf);
	FS_VMU_LCDDrawAll(bmp);
	fs_vmu_lcd_shown_kind = FS_VMU_LCD_KIND_NONE;
	return 0;
}

void
FS_VMU_LCDClear(void)
{
	uint32_t bmp[FS_VMU_LCD_BYTES / sizeof(uint32_t)];

	memset(bmp, 0, sizeof(bmp));
	FS_VMU_LCDDrawAll(bmp);
	fs_vmu_lcd_shown_kind = FS_VMU_LCD_KIND_NONE;
}

void
FS_VMU_LCDGameplayStop(void)
{
	if (fs_vmu_lcd_gameplay_bits)
	{
		Z_Free(fs_vmu_lcd_gameplay_bits);
	}
	fs_vmu_lcd_gameplay_bits = NULL;
	fs_vmu_lcd_gameplay_h = 0;
	fs_vmu_lcd_gameplay_stride = 0;
	fs_vmu_lcd_gameplay_frames = 0;
	fs_vmu_lcd_gameplay_frame = -1;
	fs_vmu_lcd_gameplay_next_ms = 0;
	fs_vmu_lcd_gameplay_tried = false;
}

static int
FS_VMU_LCDDefaultLoad(void)
{
	void *ibuf = NULL;
	int ilen;
	int w, h, stride;
	uint8_t *copy;

	ilen = FS_LoadFile("pics/vmu_q2logo.lcd", &ibuf);
	if ((ilen <= 0) || !ibuf)
	{
		if (ibuf)
		{
			FS_FreeFile(ibuf);
		}
		return -1;
	}
	if (FS_VMU_LCDParse((const uint8_t *)ibuf, ilen, &w, &h, &stride) != 0)
	{
		FS_FreeFile(ibuf);
		return -1;
	}
	copy = Z_TagMalloc((size_t)stride * (size_t)h, TAG_UI);
	if (!copy)
	{
		FS_FreeFile(ibuf);
		return -1;
	}
	memcpy(copy, (const uint8_t *)ibuf + FS_VMU_LCD_HEADER_BYTES,
		(size_t)stride * (size_t)h);
	FS_FreeFile(ibuf);
	fs_vmu_lcd_default_bits = copy;
	fs_vmu_lcd_default_w = w;
	fs_vmu_lcd_default_h = h;
	fs_vmu_lcd_default_stride = stride;
	fs_vmu_lcd_default_offset = 0;
	fs_vmu_lcd_default_next_ms = 0;
	return 0;
}

static int
FS_VMU_LCDGameplayLoad(void)
{
	void *ibuf = NULL;
	int ilen;
	int w, h, stride;
	int frames;
	uint8_t *copy;

	ilen = FS_LoadFile("pics/vmu_cursor.lcd", &ibuf);
	if ((ilen <= 0) || !ibuf)
	{
		if (ibuf)
		{
			FS_FreeFile(ibuf);
		}
		return -1;
	}
	if ((FS_VMU_LCDParse((const uint8_t *)ibuf, ilen, &w, &h, &stride) != 0) ||
		((w % FS_VMU_LCD_W) != 0))
	{
		FS_FreeFile(ibuf);
		return -1;
	}
	frames = w / FS_VMU_LCD_W;
	if ((frames <= 0) || (frames > 256))
	{
		FS_FreeFile(ibuf);
		return -1;
	}
	copy = Z_TagMalloc((size_t)stride * (size_t)h, TAG_UI);
	if (!copy)
	{
		FS_FreeFile(ibuf);
		return -1;
	}
	memcpy(copy, (const uint8_t *)ibuf + FS_VMU_LCD_HEADER_BYTES,
		(size_t)stride * (size_t)h);
	FS_FreeFile(ibuf);
	fs_vmu_lcd_gameplay_bits = copy;
	fs_vmu_lcd_gameplay_h = h;
	fs_vmu_lcd_gameplay_stride = stride;
	fs_vmu_lcd_gameplay_frames = frames;
	fs_vmu_lcd_gameplay_frame = -1;
	fs_vmu_lcd_gameplay_next_ms = 0;
	return 0;
}

static void
FS_VMU_LCDComposeGameplay(int frame, uint8_t *out)
{
	uint8_t *dst;
	const uint8_t *src;
	int y;
	int frame_bytes = FS_VMU_LCD_W / 8;

	memset(out, 0, FS_VMU_LCD_BYTES);
	if (!fs_vmu_lcd_gameplay_bits || (frame < 0) ||
		(frame >= fs_vmu_lcd_gameplay_frames))
	{
		return;
	}
	for (y = 0; y < fs_vmu_lcd_gameplay_h; y++)
	{
		dst = out + (size_t)y * frame_bytes;
		src = fs_vmu_lcd_gameplay_bits +
			(size_t)y * fs_vmu_lcd_gameplay_stride +
			(size_t)frame * frame_bytes;
		memcpy(dst, src, frame_bytes);
	}
}

void
FS_VMU_LCDUpdate(qboolean gameplay_session, qboolean gameplay_show,
	int now_ms)
{
	uint32_t bmp[FS_VMU_LCD_BYTES / sizeof(uint32_t)];
	uint8_t *out = (uint8_t *)bmp;
	int frame;

	/* Keep/free the gameplay/demo animation atlas with the active session. */
	if (!gameplay_session)
	{
		if (fs_vmu_lcd_gameplay_bits || fs_vmu_lcd_gameplay_tried)
		{
			FS_VMU_LCDGameplayStop();
		}
	}
	else if (!fs_vmu_lcd_gameplay_tried)
	{
		fs_vmu_lcd_gameplay_tried = true;
		FS_VMU_LCDGameplayLoad();
	}

	if (gameplay_session && gameplay_show && fs_vmu_lcd_gameplay_bits)
	{
		/* Gameplay/demos: animated m_cursor frames. Only divide/modulo
		 * when a frame boundary is actually reached (SH-4 has no
		 * hardware divide; this runs every frame). */
		if ((fs_vmu_lcd_shown_kind != FS_VMU_LCD_KIND_GAMEPLAY) ||
			((now_ms - fs_vmu_lcd_gameplay_next_ms) >= 0))
		{
			frame = (now_ms / FS_VMU_LCD_GAMEPLAY_MS) %
				fs_vmu_lcd_gameplay_frames;
			if (frame < 0)
			{
				frame += fs_vmu_lcd_gameplay_frames;
			}
			if ((fs_vmu_lcd_shown_kind != FS_VMU_LCD_KIND_GAMEPLAY) ||
				(frame != fs_vmu_lcd_gameplay_frame))
			{
				FS_VMU_LCDComposeGameplay(frame, out);
				FS_VMU_LCDDrawAll(bmp);
				fs_vmu_lcd_gameplay_frame = frame;
				fs_vmu_lcd_shown_kind = FS_VMU_LCD_KIND_GAMEPLAY;
			}
			fs_vmu_lcd_gameplay_next_ms = now_ms + FS_VMU_LCD_GAMEPLAY_MS;
		}
		return;
	}

	/* Default idle animation: scrolling Quake II wordmark (loaded lazily
	 * once; the strip is tiny). */
	if (!fs_vmu_lcd_default_tried)
	{
		fs_vmu_lcd_default_tried = true;
		FS_VMU_LCDDefaultLoad();
	}
	if (!fs_vmu_lcd_default_bits)
	{
		if (fs_vmu_lcd_shown_kind != FS_VMU_LCD_KIND_NONE)
		{
			FS_VMU_LCDClear();
		}
		return;
	}
	if (fs_vmu_lcd_shown_kind != FS_VMU_LCD_KIND_DEFAULT)
	{
		FS_VMU_LCDComposeScroll(fs_vmu_lcd_default_bits,
			fs_vmu_lcd_default_w, fs_vmu_lcd_default_h,
			fs_vmu_lcd_default_stride, fs_vmu_lcd_default_offset, out);
		FS_VMU_LCDDrawAll(bmp);
		fs_vmu_lcd_shown_kind = FS_VMU_LCD_KIND_DEFAULT;
		fs_vmu_lcd_default_next_ms = now_ms + FS_VMU_LCD_DEFAULT_MS;
		return;
	}
	if ((now_ms - fs_vmu_lcd_default_next_ms) >= 0)
	{
		fs_vmu_lcd_default_offset++;
		if (fs_vmu_lcd_default_offset >= fs_vmu_lcd_default_w)
		{
			fs_vmu_lcd_default_offset = 0;
		}
		FS_VMU_LCDComposeScroll(fs_vmu_lcd_default_bits,
			fs_vmu_lcd_default_w, fs_vmu_lcd_default_h,
			fs_vmu_lcd_default_stride, fs_vmu_lcd_default_offset, out);
		FS_VMU_LCDDrawAll(bmp);
		fs_vmu_lcd_default_next_ms = now_ms + FS_VMU_LCD_DEFAULT_MS;
	}
}

/* Cached cooked .vmi icon frames: loaded once from the disc on the main
   thread (FS_LoadFile) and reused for every save package build. */
static qboolean fs_vmu_icons_loaded = false;
static int fs_vmu_icon_count = 0;
static uint8_t fs_vmu_icon_pal[FS_VMU_ICON_PALETTE_BYTES];
static uint8_t fs_vmu_icon_bmp[FS_VMU_ICON_COUNT * FS_VMU_ICON_BITMAP_BYTES];

static void
FS_VMU_LoadIcons(void)
{
	int i;
	void *ibuf;
	int ilen;

	if (fs_vmu_icons_loaded)
	{
		return;
	}
	fs_vmu_icons_loaded = true;
	fs_vmu_icon_count = 0;

	for (i = 0; i < FS_VMU_ICON_COUNT; i++)
	{
		ibuf = NULL;
		ilen = FS_LoadFile(fs_vmu_icon_paths[i], &ibuf);
		if ((ilen == FS_VMU_ICON_FILE_BYTES) && ibuf)
		{
			if (fs_vmu_icon_count == 0)
			{
				memcpy(fs_vmu_icon_pal, ibuf,
					FS_VMU_ICON_PALETTE_BYTES);
			}
			memcpy(fs_vmu_icon_bmp +
				(size_t)fs_vmu_icon_count * FS_VMU_ICON_BITMAP_BYTES,
				(const uint8_t *)ibuf + FS_VMU_ICON_PALETTE_BYTES,
				FS_VMU_ICON_BITMAP_BYTES);
			fs_vmu_icon_count++;
		}
		if (ibuf)
		{
			FS_FreeFile(ibuf);
		}
	}
}

/* Builds the complete VMS package (header + icons + payload) in main-thread
   memory. Card I/O is done later (sync here or on the worker thread). */
static int
FS_VMU_BuildVMS(const char *slot, const char *label,
	const uint8_t *data, size_t len,
	char *name, size_t name_len, char *legacy, size_t legacy_len,
	uint8_t **packed_out, size_t *need_out, size_t *padded_out,
	fs_vmu_result_t *res)
{
	char dlong[32];
	char tmp[64];
	uint8_t *packed;
	size_t need, maxneed, hdr, sn;
	uint16_t crc;

	if (res)
	{
		memset(res, 0, sizeof(*res));
		res->status = FS_VMU_ERR_INVALID;
	}
	if (!slot || !slot[0] || !data || !FS_VMU_SlotSafe(slot))
	{
		return FS_VMU_ERR_BAD_SLOT;
	}

	FS_VMU_DCName(name, name_len, slot);
	FS_VMU_DCLegacyName(legacy, legacy_len, slot);
	if (res)
	{
		Q_strlcpy(res->path, name, sizeof(res->path));
	}

	maxneed = 128 + (size_t)FS_VMU_ICON_COUNT * FS_VMU_ICON_BITMAP_BYTES + len;
	packed = Z_TagMalloc(maxneed, TAG_SAVEGAME);
	if (!packed)
	{
		if (res)
		{
			res->status = FS_VMU_ERR_NO_MEM;
		}
		return FS_VMU_ERR_NO_MEM;
	}

	Mem_Zero(packed, maxneed);
	memset(packed, ' ', 16);
	memcpy(packed, "Q2_", 3);
	sn = strlen(slot);
	if (sn > 12)
	{
		sn = 12;
	}
	memcpy(packed + 3, slot, sn);

	memset(dlong, ' ', sizeof(dlong));
	Q_strlcpy(tmp, "Quake2 ", sizeof(tmp));
	Q_strlcat(tmp, slot, sizeof(tmp));
	Q_strlcat(tmp, " ", sizeof(tmp));
	if (label)
	{
		Q_strlcat(tmp, label, sizeof(tmp));
	}
	sn = strlen(tmp);
	if (sn > sizeof(dlong))
	{
		sn = sizeof(dlong);
	}
	memcpy(dlong, tmp, sn);
	memcpy(packed + 16, dlong, 32);
	memset(packed + 48, 0, 16);
	memcpy(packed + 48, "MAKRONCAST_Q2", 13);
	packed[67] = 0;
	packed[68] = 0;	/* eyecatch_type: none */
	packed[69] = 0;
	packed[72] = (uint8_t)(len & 0xFF);
	packed[73] = (uint8_t)((len >> 8) & 0xFF);
	packed[74] = (uint8_t)((len >> 16) & 0xFF);
	packed[75] = (uint8_t)((len >> 24) & 0xFF);

	FS_VMU_LoadIcons();
	if (fs_vmu_icon_count > 0)
	{
		memcpy(packed + 96, fs_vmu_icon_pal,
			FS_VMU_ICON_PALETTE_BYTES);
		memcpy(packed + 128, fs_vmu_icon_bmp,
			(size_t)fs_vmu_icon_count * FS_VMU_ICON_BITMAP_BYTES);
	}
	packed[64] = (uint8_t)(fs_vmu_icon_count & 0xFF);
	packed[65] = 0;
	packed[66] = 8;	/* icon_anim_speed (8/30 s per frame) */

	hdr = 128 + (size_t)fs_vmu_icon_count * FS_VMU_ICON_BITMAP_BYTES;
	need = hdr + len;
	memcpy(packed + hdr, data, len);

	crc = mkvl_crc16(packed, need);
	packed[70] = (uint8_t)(crc & 0xFF);
	packed[71] = (uint8_t)((crc >> 8) & 0xFF);

	if (res)
	{
		res->blocks = (need + 511) / 512;
	}
	if (packed_out)
	{
		*packed_out = packed;
	}
	if (need_out)
	{
		*need_out = need;
	}
	if (padded_out)
	{
		*padded_out = (need + 511) / 512;
	}
	return FS_VMU_OK;
}

static int
FS_VMU_CardWrite(maple_device_t *dev, const char *name, const char *legacy,
	const uint8_t *packed, size_t need, size_t padded,
	fs_vmu_result_t *res)
{
	int wr;
	int free_blocks;
	int existing_blocks = 0;
	qboolean legacy_found = false;

	FS_VMU_CardScan(dev, name, legacy, &existing_blocks, &legacy_found);
	free_blocks = vmufs_free_blocks(dev);
	if (free_blocks + existing_blocks < (int)padded)
	{
		if (res)
		{
			res->status = FS_VMU_ERR_NO_SPACE;
		}
		return FS_VMU_ERR_NO_SPACE;
	}

	wr = vmufs_write(dev, name, (void *)packed, (int)need,
		VMUFS_OVERWRITE);
	if (wr == -7)
	{
		if (res)
		{
			res->status = FS_VMU_ERR_NO_SPACE;
		}
		return FS_VMU_ERR_NO_SPACE;
	}
	if (wr < 0)
	{
		if (res)
		{
			res->status = FS_VMU_ERR_WRITE;
		}
		return FS_VMU_ERR_WRITE;
	}

	if (legacy_found)
	{
		vmufs_delete(dev, legacy);
	}

	if (res)
	{
		res->status = FS_VMU_OK;
	}
	return FS_VMU_OK;
}

int
FS_VMU_WriteFile(const char *slot, const char *label,
		const uint8_t *data, size_t len, fs_vmu_result_t *res)
{
	char name[16];
	char legacy[16];
	maple_device_t *dev;
	uint8_t *packed = NULL;
	size_t need = 0, padded = 0;
	int rc;

	rc = FS_VMU_BuildVMS(slot, label, data, len, name, sizeof(name),
		legacy, sizeof(legacy), &packed, &need, &padded, res);
	if (rc != FS_VMU_OK)
	{
		return rc;
	}

	dev = FS_VMU_Device();
	if (!dev)
	{
		Z_Free(packed);
		if (res)
		{
			res->status = FS_VMU_ERR_NO_CARD;
		}
		return FS_VMU_ERR_NO_CARD;
	}

	rc = FS_VMU_CardWrite(dev, name, legacy, packed, need, padded, res);
	Z_Free(packed);
	return rc;
}

int
FS_VMU_ReadFile(const char *slot, uint8_t **out, size_t *outlen)
{
	char name[16];
	char legacy[16];
	maple_device_t *dev;
	uint8_t *file = NULL;
	int fsize = 0;
	size_t paylen = 0;
	int rc;

	if (out)
	{
		*out = NULL;
	}
	if (outlen)
	{
		*outlen = 0;
	}
	if (!slot || !slot[0] || !out || !outlen || !FS_VMU_SlotSafe(slot))
	{
		return FS_VMU_ERR_BAD_SLOT;
	}

	dev = FS_VMU_Device();
	if (!dev)
	{
		return FS_VMU_ERR_NO_CARD;
	}

	FS_VMU_DCName(name, sizeof(name), slot);
	rc = vmufs_read(dev, name, (void **)&file, &fsize);
	if (rc < 0)
	{
		FS_VMU_DCLegacyName(legacy, sizeof(legacy), slot);
		if (strcmp(legacy, name) != 0)
		{
			if (file)
			{
				free(file);
				file = NULL;
			}
			rc = vmufs_read(dev, legacy, (void **)&file, &fsize);
		}
	}
	if (rc < 0)
	{
		if (file)
		{
			free(file);
		}
		return FS_VMU_ERR_READ;
	}

	if (FS_VMU_StripVMS(file, fsize, &paylen) != 0)
	{
		free(file);
		return FS_VMU_ERR_BAD_SAVE;
	}

	*out = file;	/* payload first; caller frees with FS_VMU_Free() */
	*outlen = paylen;
	return FS_VMU_OK;
}

static int
FS_VMU_ListDev(maple_device_t *dev, fs_vmu_list_cb_t cb, void *user,
	fs_vmu_list_info_t *info)
{
	vmu_dir_t *dirs = NULL;
	int ndirs = 0;
	int i;
	char fn[VMU_FILENAME_SIZE + 1];
	int cent, year, month, day, hour, min;

	if (!info)
	{
		return FS_VMU_ERR_INVALID;
	}
	memset(info, 0, sizeof(*info));
	info->free_blocks = -1;
	info->status = FS_VMU_ERR_NO_CARD;

	if (!dev)
	{
		return FS_VMU_ERR_NO_CARD;
	}

	if (vmufs_readdir(dev, &dirs, &ndirs) < 0)
	{
		info->status = FS_VMU_ERR_LIST;
		return FS_VMU_ERR_LIST;
	}

	info->files = ndirs;
	info->free_blocks = vmufs_free_blocks(dev);
	info->status = FS_VMU_OK;

	for (i = 0; i < ndirs; i++)
	{
		fs_vmu_entry_t e;
		uint8_t *file = NULL;
		int fsize = 0;
		size_t flen = 0;
		int read_rc;

		if (dirs[i].filetype == 0x00)
		{
			continue;
		}

		memcpy(fn, dirs[i].filename, VMU_FILENAME_SIZE);
		fn[VMU_FILENAME_SIZE] = '\0';
		/* Scan callback discards foreign saves; avoid reading their full
		 * payload from the card over Maple just to throw it away. */
		if ((cb == FS_VMU_ScanEntry) && !FS_VMU_ScanKeep(fn))
		{
			continue;
		}
		memset(&e, 0, sizeof(e));
		e.name = fn;
		e.blocks = (int)dirs[i].filesize;
		cent = FS_VMU_Bcd(dirs[i].timestamp.cent);
		year = FS_VMU_Bcd(dirs[i].timestamp.year);
		month = FS_VMU_Bcd(dirs[i].timestamp.month);
		day = FS_VMU_Bcd(dirs[i].timestamp.day);
		hour = FS_VMU_Bcd(dirs[i].timestamp.hour);
		min = FS_VMU_Bcd(dirs[i].timestamp.min);

		if ((cent >= 0) && (year >= 0) &&
			(month >= 1) && (month <= 12) &&
			(day >= 1) && (day <= 31) &&
			(hour >= 0) && (hour <= 23) &&
			(min >= 0) && (min <= 59))
		{
			e.year = cent * 100 + year;
			e.month = month;
			e.day = day;
			e.hour = hour;
			e.min = min;
		}

		read_rc = vmufs_read_dirent(dev, &dirs[i], (void **)&file, &fsize);
		if (read_rc < 0)
		{
			if (file)
			{
				free(file);
			}
			e.status = FS_VMU_ERR_READ;
			if (cb)
			{
				cb(user, &e);
			}
			continue;
		}

		if (FS_VMU_StripVMS(file, fsize, &flen) != 0)
		{
			free(file);
			e.status = FS_VMU_ERR_BAD_SAVE;
			if (cb)
			{
				cb(user, &e);
			}
			continue;
		}

		e.status = FS_VMU_OK;
		e.data = file;
		e.len = flen;
		if (cb)
		{
			cb(user, &e);
		}
		free(file);
	}

	free(dirs);
	return FS_VMU_OK;
}


int
FS_VMU_List(fs_vmu_list_cb_t cb, void *user, fs_vmu_list_info_t *info)
{
	maple_device_t *dev;

	if (!info)
	{
		return FS_VMU_ERR_INVALID;
	}
	dev = FS_VMU_Device();
	return FS_VMU_ListDev(dev, cb, user, info);
}

/* ------------------------------------------------------------------ */
/* DC async VMU I/O thread (scan + write queue)                       */
/* ------------------------------------------------------------------ */

#define FS_VMU_THREAD_STACK (16 * 1024)
#define FS_VMU_THREAD_SLEEP_MS 5

typedef struct {
	int state;	/* 0 free, 1 queued, 2 busy, 3 done */
	int op;		/* 0 = write, 1 = delete */
	int port;
	int unit;
	int tag;
	char slot[16];
	char name[16];
	char legacy[16];
	uint8_t *packed;
	size_t need;
	size_t padded;
	fs_vmu_result_t res;
} fs_vmu_write_job_t;

typedef struct {
	fs_vmu_write_done_t pub;
	uint8_t *packed;
} fs_vmu_done_internal_t;

static mutex_t fs_vmu_async_lock = MUTEX_INITIALIZER;
static kthread_t *fs_vmu_thread = NULL;
static void *fs_vmu_thread_stack = NULL;
static volatile qboolean fs_vmu_thread_stop = false;
static qboolean fs_vmu_async_inited = false;

static fs_vmu_write_job_t fs_vmu_jobs[FS_VMU_WRITE_QUEUE];
static fs_vmu_done_internal_t fs_vmu_done[FS_VMU_DONE_QUEUE];
static int fs_vmu_done_head = 0;
static int fs_vmu_done_tail = 0;
static int fs_vmu_done_count = 0;

static qboolean fs_vmu_scan_request = false;
static qboolean fs_vmu_scan_ready = false;
static unsigned fs_vmu_scan_req_gen = 0;
static int fs_vmu_scan_port = 0;
static int fs_vmu_scan_unit = 0;
static fs_vmu_scan_result_t fs_vmu_scan_buf;

static void
FS_VMU_ScanDevByPort(int port, int unit, fs_vmu_scan_result_t *out)
{
	maple_device_t *dev;
	fs_vmu_list_info_t info;
	int rc;

	memset(out, 0, sizeof(*out));
	out->free_blocks = -1;
	out->status = FS_VMU_ERR_NO_CARD;

	dev = FS_VMU_DeviceByPort(port, unit);
	if (!dev)
	{
		return;
	}

	memset(&info, 0, sizeof(info));
	rc = FS_VMU_ListDev(dev, FS_VMU_ScanEntry, out, &info);
	out->status = info.status;
	out->files = info.files;
	out->free_blocks = info.free_blocks;
	if (rc != FS_VMU_OK && out->status == FS_VMU_OK)
	{
		out->status = rc;
	}
}

void
FS_VMU_ScanSync(fs_vmu_scan_result_t *out)
{
	int p = -1, u = -1;

	if (!out)
	{
		return;
	}
	if (!FS_VMU_GetPortUnit(&p, &u))
	{
		memset(out, 0, sizeof(*out));
		out->free_blocks = -1;
		out->status = FS_VMU_ERR_NO_CARD;
		return;
	}
	FS_VMU_ScanDevByPort(p, u, out);
}

static void
FS_VMU_JobRun(fs_vmu_write_job_t *job)
{
	maple_device_t *dev;

	dev = FS_VMU_DeviceByPort(job->port, job->unit);
	if (!dev)
	{
		job->res.status = FS_VMU_ERR_NO_CARD;
		return;
	}
	if (job->op == 1)
	{
		int a = vmufs_delete(dev, job->name);
		int b = (strcmp(job->legacy, job->name) != 0) ?
			vmufs_delete(dev, job->legacy) : -1;

		if ((a >= 0) || (b >= 0))
		{
			job->res.status = FS_VMU_OK;
		}
		else if ((a == -2) || (b == -2))
		{
			job->res.status = FS_VMU_ERR_WRITE;
		}
		else
		{
			job->res.status = FS_VMU_ERR_NOT_FOUND;
		}
		return;
	}
	FS_VMU_CardWrite(dev, job->name, job->legacy, job->packed,
		job->need, job->padded, &job->res);
}

static void *
FS_VMU_IOTask(void *param)
{
	(void)param;
	CPU_SetupFPU();

	while (!fs_vmu_thread_stop)
	{
		int wi = -1;
		qboolean do_scan = false;
		int scan_port = 0;
		int scan_unit = 0;
		unsigned scan_gen = 0;
		int i;

		mutex_lock(&fs_vmu_async_lock);
		for (i = 0; i < FS_VMU_WRITE_QUEUE; i++)
		{
			if (fs_vmu_jobs[i].state == 1)
			{
				fs_vmu_jobs[i].state = 2;
				wi = i;
				break;
			}
		}
		if (wi < 0 && fs_vmu_scan_request && !fs_vmu_scan_ready)
		{
			fs_vmu_scan_request = false;
			do_scan = true;
			scan_port = fs_vmu_scan_port;
			scan_unit = fs_vmu_scan_unit;
			scan_gen = fs_vmu_scan_req_gen;
		}
		mutex_unlock(&fs_vmu_async_lock);

		if (wi >= 0)
		{
			FS_VMU_JobRun(&fs_vmu_jobs[wi]);
			mutex_lock(&fs_vmu_async_lock);
			fs_vmu_jobs[wi].state = 3;
			mutex_unlock(&fs_vmu_async_lock);
			continue;
		}

		if (do_scan)
		{
			FS_VMU_ScanDevByPort(scan_port, scan_unit, &fs_vmu_scan_buf);
			fs_vmu_scan_buf.seq = scan_gen;
			mutex_lock(&fs_vmu_async_lock);
			fs_vmu_scan_ready = true;
			mutex_unlock(&fs_vmu_async_lock);
			continue;
		}

		thd_sleep(FS_VMU_THREAD_SLEEP_MS);
	}
	return NULL;
}

static int
FS_VMU_AsyncInit(void)
{
	kthread_attr_t tattr;

	if (fs_vmu_async_inited)
	{
		return fs_vmu_thread ? 0 : -1;
	}
	fs_vmu_async_inited = true;

	fs_vmu_thread_stack = Mem_Alloc(FS_VMU_THREAD_STACK);
	if (!fs_vmu_thread_stack)
	{
		fs_vmu_async_inited = false;
		return -1;
	}

	memset(&tattr, 0, sizeof(tattr));
	tattr.create_detached = 0;
	tattr.stack_size = FS_VMU_THREAD_STACK;
	tattr.stack_ptr = fs_vmu_thread_stack;
	tattr.prio = PRIO_DEFAULT;
	tattr.label = "vmu";
	fs_vmu_thread_stop = false;
	fs_vmu_thread = thd_create_ex(&tattr, FS_VMU_IOTask, NULL);
	if (!fs_vmu_thread)
	{
		Mem_Free(fs_vmu_thread_stack);
		fs_vmu_thread_stack = NULL;
		fs_vmu_async_inited = false;
		return -1;
	}
	return 0;
}

static void
FS_VMU_DrainDone(void)
{
	int i;

	mutex_lock(&fs_vmu_async_lock);
	for (i = 0; i < FS_VMU_WRITE_QUEUE; i++)
	{
		if ((fs_vmu_jobs[i].state == 3) &&
			(fs_vmu_done_count < FS_VMU_DONE_QUEUE))
		{
			fs_vmu_done_internal_t *d = &fs_vmu_done[fs_vmu_done_tail];

			d->pub.res = fs_vmu_jobs[i].res;
			d->pub.tag = fs_vmu_jobs[i].tag;
			Q_strlcpy(d->pub.slot, fs_vmu_jobs[i].slot,
				sizeof(d->pub.slot));
			d->packed = fs_vmu_jobs[i].packed;
			fs_vmu_jobs[i].packed = NULL;
			fs_vmu_jobs[i].state = 0;
			fs_vmu_done_tail =
				(fs_vmu_done_tail + 1) % FS_VMU_DONE_QUEUE;
			fs_vmu_done_count++;
		}
	}
	mutex_unlock(&fs_vmu_async_lock);
}

int
FS_VMU_ScanAsync(void)
{
	int p = -1, u = -1;
	unsigned gen;

	if (FS_VMU_AsyncInit() != 0)
	{
		return -1;
	}
	FS_VMU_GetPortUnit(&p, &u);

	mutex_lock(&fs_vmu_async_lock);
	fs_vmu_scan_port = p;
	fs_vmu_scan_unit = u;
	fs_vmu_scan_req_gen++;
	gen = fs_vmu_scan_req_gen;
	fs_vmu_scan_request = true;
	mutex_unlock(&fs_vmu_async_lock);
	return (int)gen;
}

int
FS_VMU_ScanPoll(fs_vmu_scan_result_t *out)
{
	int got = 0;

	if (!out)
	{
		return 0;
	}
	mutex_lock(&fs_vmu_async_lock);
	if (fs_vmu_scan_ready)
	{
		memcpy(out, &fs_vmu_scan_buf, sizeof(*out));
		fs_vmu_scan_ready = false;
		got = 1;
	}
	mutex_unlock(&fs_vmu_async_lock);
	return got;
}

int
FS_VMU_WriteFileAsync(const char *slot, const char *label,
	const uint8_t *data, size_t len, int tag)
{
	char name[16];
	char legacy[16];
	uint8_t *packed = NULL;
	size_t need = 0, padded = 0;
	fs_vmu_result_t res;
	int p = -1, u = -1;
	int rc;
	int i;
	int tries = 0;

	if (FS_VMU_AsyncInit() != 0)
	{
		return FS_VMU_ERR_NO_MEM;
	}

	memset(&res, 0, sizeof(res));
	rc = FS_VMU_BuildVMS(slot, label, data, len, name, sizeof(name),
		legacy, sizeof(legacy), &packed, &need, &padded, &res);
	if (rc != FS_VMU_OK)
	{
		return rc;
	}

	FS_VMU_GetPortUnit(&p, &u);

	for (;;)
	{
		FS_VMU_DrainDone();
		mutex_lock(&fs_vmu_async_lock);
		for (i = 0; i < FS_VMU_WRITE_QUEUE; i++)
		{
			if (fs_vmu_jobs[i].state == 0)
			{
				fs_vmu_write_job_t *job = &fs_vmu_jobs[i];

				memset(job, 0, sizeof(*job));
				job->state = 1;
				job->port = p;
				job->unit = u;
				job->tag = tag;
				Q_strlcpy(job->slot, slot, sizeof(job->slot));
				Q_strlcpy(job->name, name, sizeof(job->name));
				Q_strlcpy(job->legacy, legacy, sizeof(job->legacy));
				job->packed = packed;
				job->need = need;
				job->padded = padded;
				job->res = res;
				mutex_unlock(&fs_vmu_async_lock);
				return FS_VMU_OK;
			}
		}
		mutex_unlock(&fs_vmu_async_lock);

		tries++;
		if (tries > 2000)
		{
			Z_Free(packed);
			return FS_VMU_ERR_NO_MEM;
		}
		thd_sleep(1);
	}
}

int
FS_VMU_WritePoll(fs_vmu_write_done_t *done)
{
	fs_vmu_done_internal_t d;
	int got = 0;

	if (!done)
	{
		return 0;
	}
	FS_VMU_DrainDone();

	mutex_lock(&fs_vmu_async_lock);
	if (fs_vmu_done_count > 0)
	{
		d = fs_vmu_done[fs_vmu_done_head];
		fs_vmu_done[fs_vmu_done_head].packed = NULL;
		fs_vmu_done_head =
			(fs_vmu_done_head + 1) % FS_VMU_DONE_QUEUE;
		fs_vmu_done_count--;
		got = 1;
	}
	mutex_unlock(&fs_vmu_async_lock);

	if (got)
	{
		*done = d.pub;
		if (d.packed)
		{
			Z_Free(d.packed);
		}
		return 1;
	}
	return 0;
}

int
FS_VMU_DeleteFileAsync(const char *slot, int tag)
{
	char name[16];
	char legacy[16];
	fs_vmu_result_t res;
	int p = -1, u = -1;
	int i;
	int tries = 0;

	if (!slot || !slot[0] || !FS_VMU_SlotSafe(slot))
	{
		return FS_VMU_ERR_BAD_SLOT;
	}
	if (FS_VMU_AsyncInit() != 0)
	{
		return FS_VMU_ERR_NO_MEM;
	}
	FS_VMU_DCName(name, sizeof(name), slot);
	FS_VMU_DCLegacyName(legacy, sizeof(legacy), slot);
	FS_VMU_GetPortUnit(&p, &u);

	for (;;)
	{
		FS_VMU_DrainDone();
		mutex_lock(&fs_vmu_async_lock);
		for (i = 0; i < FS_VMU_WRITE_QUEUE; i++)
		{
			if (fs_vmu_jobs[i].state == 0)
			{
				fs_vmu_write_job_t *job = &fs_vmu_jobs[i];

				memset(job, 0, sizeof(*job));
				job->state = 1;
				job->op = 1;
				job->port = p;
				job->unit = u;
				job->tag = tag;
				Q_strlcpy(job->slot, slot, sizeof(job->slot));
				Q_strlcpy(job->name, name, sizeof(job->name));
				Q_strlcpy(job->legacy, legacy, sizeof(job->legacy));
				memset(&res, 0, sizeof(res));
				Q_strlcpy(res.path, name, sizeof(res.path));
				res.status = FS_VMU_ERR_INVALID;
				job->res = res;
				mutex_unlock(&fs_vmu_async_lock);
				return FS_VMU_OK;
			}
		}
		mutex_unlock(&fs_vmu_async_lock);

		tries++;
		if (tries > 2000)
		{
			return FS_VMU_ERR_NO_MEM;
		}
		thd_sleep(1);
	}
}

void
FS_VMU_WaitWrites(void)
{
	int i;
	qboolean busy;

	if (!fs_vmu_async_inited)
	{
		return;
	}

	for (;;)
	{
		FS_VMU_DrainDone();
		busy = false;
		mutex_lock(&fs_vmu_async_lock);
		for (i = 0; i < FS_VMU_WRITE_QUEUE; i++)
		{
			int st = fs_vmu_jobs[i].state;
			if ((st == 1) || (st == 2))
			{
				busy = true;
				break;
			}
		}
		mutex_unlock(&fs_vmu_async_lock);
		if (!busy)
		{
			break;
		}
		thd_sleep(1);
	}
}


#else /* !PLATFORM_DC: PC sidecar under <gamedir>/save/<slot>/MKQ2U */

#include <dirent.h>
#include <sys/stat.h>
#include <time.h>

static void
FS_VMU_SlotPath(char *out, size_t outlen, const char *slot)
{
	Com_sprintf(out, outlen, "%s/save/%s/%s", FS_Gamedir(), slot,
		FS_VMU_UNIT_FILE);
}

int
FS_VMU_WriteFile(const char *slot, const char *label,
		const uint8_t *data, size_t len, fs_vmu_result_t *res)
{
	char path[MAX_OSPATH];
	FILE *f;

	(void)label;
	if (res)
	{
		memset(res, 0, sizeof(*res));
		res->status = FS_VMU_ERR_INVALID;
	}
	if (!slot || !slot[0] || !data || !FS_VMU_SlotSafe(slot))
	{
		return FS_VMU_ERR_BAD_SLOT;
	}

	FS_VMU_SlotPath(path, sizeof(path), slot);
	if (res)
	{
		Q_strlcpy(res->path, path, sizeof(res->path));
		res->blocks = (128 + 512 + len + 511) / 512;
	}

	FS_CreatePath(path);
	f = IO_FOpen(path, "wb");
	if (!f)
	{
		if (res)
		{
			res->status = FS_VMU_ERR_OPEN;
			res->err = errno;
		}
		return FS_VMU_ERR_OPEN;
	}

	if (IO_FWrite(data, 1, len, f) != len)
	{
		if (res)
		{
			res->status = FS_VMU_ERR_WRITE;
			res->err = errno;
		}
		IO_FClose(f);
		return FS_VMU_ERR_WRITE;
	}

	IO_FClose(f);
	if (res)
	{
		res->status = FS_VMU_OK;
	}
	return FS_VMU_OK;
}

int
FS_VMU_ReadFile(const char *slot, uint8_t **out, size_t *outlen)
{
	char path[MAX_OSPATH];
	FILE *f;
	long len;
	uint8_t *buf;

	if (out)
	{
		*out = NULL;
	}
	if (outlen)
	{
		*outlen = 0;
	}
	if (!slot || !slot[0] || !out || !outlen || !FS_VMU_SlotSafe(slot))
	{
		return FS_VMU_ERR_BAD_SLOT;
	}

	FS_VMU_SlotPath(path, sizeof(path), slot);
	f = IO_FOpen(path, "rb");
	if (!f)
	{
		return FS_VMU_ERR_READ;
	}

	IO_FSeek(f, 0, SEEK_END);
	len = IO_FTell(f);
	IO_FSeek(f, 0, SEEK_SET);

	if ((len <= 0) || (len > 65536))
	{
		IO_FClose(f);
		return FS_VMU_ERR_BAD_SAVE;
	}

	buf = Z_TagMalloc(len, TAG_SAVEGAME);
	if (!buf)
	{
		IO_FClose(f);
		return FS_VMU_ERR_NO_MEM;
	}

	if (IO_FRead(buf, 1, len, f) != (size_t)len)
	{
		Z_Free(buf);
		IO_FClose(f);
		return FS_VMU_ERR_READ;
	}

	IO_FClose(f);
	*out = buf;
	*outlen = (size_t)len;
	return FS_VMU_OK;
}

int
FS_VMU_List(fs_vmu_list_cb_t cb, void *user, fs_vmu_list_info_t *info)
{
	char dirpath[MAX_OSPATH];
	char path[MAX_OSPATH];
	struct stat st;
	struct tm *tm;
	DIR *d;
	struct dirent *e;

	if (!info)
	{
		return FS_VMU_ERR_INVALID;
	}
	memset(info, 0, sizeof(*info));
	info->free_blocks = -1;
	info->status = FS_VMU_ERR_LIST;

	Com_sprintf(dirpath, sizeof(dirpath), "%s/save", FS_Gamedir());
	d = opendir(dirpath);
	if (!d)
	{
		return FS_VMU_ERR_LIST;
	}

	info->status = FS_VMU_OK;
	while ((e = readdir(d)) != NULL)
	{
		fs_vmu_entry_t ent;
		uint8_t *file = NULL;
		size_t flen = 0;
		int rc;

		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
		{
			continue;
		}

		rc = FS_VMU_ReadFile(e->d_name, &file, &flen);
		if (rc != FS_VMU_OK)
		{
			continue;
		}

		memset(&ent, 0, sizeof(ent));
		ent.status = FS_VMU_OK;
		ent.name = e->d_name;
		ent.data = file;
		ent.len = flen;
		ent.blocks = (int)((128 + 512 + flen + 511) / 512);
		FS_VMU_SlotPath(path, sizeof(path), e->d_name);
		if (stat(path, &st) == 0)
		{
			tm = localtime(&st.st_mtime);
			if (tm)
			{
				ent.year = tm->tm_year + 1900;
				ent.month = tm->tm_mon + 1;
				ent.day = tm->tm_mday;
				ent.hour = tm->tm_hour;
				ent.min = tm->tm_min;
			}
		}
		info->files++;
		if (cb)
		{
			cb(user, &ent);
		}
		FS_VMU_Free(file);
	}

	closedir(d);
	return FS_VMU_OK;
}

/* PC async APIs: local sidecar reads/writes are fast and synchronous. */
static fs_vmu_write_done_t fs_vmu_pc_done[FS_VMU_DONE_QUEUE];
static int fs_vmu_pc_done_head = 0;
static int fs_vmu_pc_done_tail = 0;
static int fs_vmu_pc_done_count = 0;

void
FS_VMU_ScanSync(fs_vmu_scan_result_t *out)
{
	fs_vmu_list_info_t info;

	if (!out)
	{
		return;
	}
	memset(out, 0, sizeof(*out));
	out->free_blocks = -1;
	out->status = FS_VMU_ERR_LIST;
	memset(&info, 0, sizeof(info));
	info.free_blocks = -1;
	FS_VMU_List(FS_VMU_ScanEntry, out, &info);
	out->status = info.status;
	out->files = info.files;
	out->free_blocks = info.free_blocks;
}

int
FS_VMU_ScanAsync(void)
{
	return -1;
}

int
FS_VMU_ScanPoll(fs_vmu_scan_result_t *out)
{
	(void)out;
	return 0;
}

int
FS_VMU_WriteFileAsync(const char *slot, const char *label,
	const uint8_t *data, size_t len, int tag)
{
	fs_vmu_result_t res;
	fs_vmu_write_done_t *d;
	int rc;

	if (fs_vmu_pc_done_count >= FS_VMU_DONE_QUEUE)
	{
		return FS_VMU_ERR_NO_MEM;
	}
	rc = FS_VMU_WriteFile(slot, label, data, len, &res);
	if (rc != FS_VMU_OK)
	{
		return rc;
	}
	d = &fs_vmu_pc_done[fs_vmu_pc_done_tail];
	memset(d, 0, sizeof(*d));
	d->res = res;
	d->tag = tag;
	Q_strlcpy(d->slot, slot ? slot : "", sizeof(d->slot));
	fs_vmu_pc_done_tail =
		(fs_vmu_pc_done_tail + 1) % FS_VMU_DONE_QUEUE;
	fs_vmu_pc_done_count++;
	return FS_VMU_OK;
}

int
FS_VMU_WritePoll(fs_vmu_write_done_t *done)
{
	if (!done || (fs_vmu_pc_done_count <= 0))
	{
		return 0;
	}
	*done = fs_vmu_pc_done[fs_vmu_pc_done_head];
	fs_vmu_pc_done_head =
		(fs_vmu_pc_done_head + 1) % FS_VMU_DONE_QUEUE;
	fs_vmu_pc_done_count--;
	return 1;
}

int
FS_VMU_DeleteFileAsync(const char *slot, int tag)
{
	char path[MAX_OSPATH];
	fs_vmu_write_done_t *d;
	fs_vmu_result_t res;
	int rc;

	if (!slot || !slot[0] || !FS_VMU_SlotSafe(slot))
	{
		return FS_VMU_ERR_BAD_SLOT;
	}
	if (fs_vmu_pc_done_count >= FS_VMU_DONE_QUEUE)
	{
		return FS_VMU_ERR_NO_MEM;
	}
	FS_VMU_SlotPath(path, sizeof(path), slot);
	memset(&res, 0, sizeof(res));
	Q_strlcpy(res.path, path, sizeof(res.path));
	if (remove(path) == 0)
	{
		res.status = FS_VMU_OK;
		rc = FS_VMU_OK;
	}
	else
	{
		return FS_VMU_ERR_NOT_FOUND;
	}
	d = &fs_vmu_pc_done[fs_vmu_pc_done_tail];
	memset(d, 0, sizeof(*d));
	d->res = res;
	d->tag = tag;
	Q_strlcpy(d->slot, slot, sizeof(d->slot));
	fs_vmu_pc_done_tail =
		(fs_vmu_pc_done_tail + 1) % FS_VMU_DONE_QUEUE;
	fs_vmu_pc_done_count++;
	return rc;
}


void
FS_VMU_WaitWrites(void)
{
}


#endif /* PLATFORM_DC */

void
FS_VMU_Free(void *data)
{
	if (!data)
	{
		return;
	}
#ifdef PLATFORM_DC
	free(data);
#else
	Z_Free(data);
#endif
}
