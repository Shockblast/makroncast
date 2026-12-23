/*
 * bsplab - SD mounting, external .pak bundle reader and report writer.
 * Follows the SD mount/report pattern used by pvrlab.
 */
#include "lab_bundle.h"
#include "bsplab.h"

#include <kos.h>
#include <dc/sd.h>
#include <dc/sci.h>
#include <dc/wdt.h>
#include <fat/fs_fat.h>

#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define PAK_HDR_SIZE 16
#define PAK_ENT_SIZE 72
#define PAK_MAX_ENT 2048

static int g_sd_state;
static kos_blockdev_t g_sd_bd;
static char g_override_path[128];

void
lab_bundle_set_override_path(const char *path)
{
	if (!path || !path[0]) {
		g_override_path[0] = '\0';
		return;
	}
	strncpy(g_override_path, path, sizeof(g_override_path) - 1);
	g_override_path[sizeof(g_override_path) - 1] = '\0';
}

static void
lab_wdt_timeout(void *data)
{
	*(volatile int *)data = 1;
}

static int
lab_sd_is_emulator(void)
{
	static int cached = -1;
	volatile int fired;
	int emu;

	if (cached >= 0)
		return cached;
	fired = 0;
	wdt_enable_timer(0, 1000, 15, lab_wdt_timeout, (void *)&fired);
	thd_sleep(2);
	wdt_disable();
	emu = (fired == 0) ? 1 : 0;
	cached = emu;
	return emu;
}

/* Bounded SCI probe (same as pvrlab / engine FS_DCSCIProbe). */
static int
lab_sci_probe(void)
{
	volatile uint8_t *scscr1 = (volatile uint8_t *)0xFFE00008;
	volatile uint8_t *sctdr1 = (volatile uint8_t *)0xFFE0000C;
	volatile uint8_t *scssr1 = (volatile uint8_t *)0xFFE00010;
	volatile uint8_t *scrdr1 = (volatile uint8_t *)0xFFE00014;
	uint32_t timeout;
	uint8_t status;

	if (sci_init(SCI_SPI_BAUD_INIT, SCI_MODE_SPI, SCI_CLK_INT, 0) != SCI_OK)
		return 0;
	*scscr1 = (uint8_t)(*scscr1 | 0x30);
	timeout = 0;
	while (!(*scssr1 & 0x80)) {
		if (++timeout > 100000) {
			sci_shutdown();
			return 0;
		}
	}
	*sctdr1 = 0xFF;
	*scssr1 &= (uint8_t)~0x80;
	timeout = 0;
	for (;;) {
		status = *scssr1;
		if (status & 0x20) {
			*scssr1 &= (uint8_t)~0x20;
			sci_shutdown();
			return 0;
		}
		if (status & 0x40) {
			(void)*scrdr1;
			*scssr1 &= (uint8_t)~0x40;
			break;
		}
		if (++timeout > 100000) {
			sci_shutdown();
			return 0;
		}
	}
	sci_shutdown();
	return 1;
}

int
lab_sd_ensure(void)
{
	static const sd_init_params_t sd_params[2] = {
		{ SD_IF_SCI, true },
		{ SD_IF_SCIF, true }
	};
	struct stat st;
	uint8_t ptype;
	int attempt;

	if (g_sd_state > 0)
		return 1;
	if (g_sd_state < 0)
		return 0;
	if (stat("/sd", &st) == 0 && S_ISDIR(st.st_mode)) {
		g_sd_state = 1;
		return 1;
	}
	if (lab_sd_is_emulator()) {
		g_sd_state = -1;
		return 0;
	}
	for (attempt = 0; attempt < 2; attempt++) {
		if (sd_params[attempt].interface == SD_IF_SCI &&
		    !lab_sci_probe())
			continue;
		if (sd_init_ex(&sd_params[attempt]) != 0)
			continue;
		if (sd_blockdev_for_partition(0, &g_sd_bd, &ptype) != 0 &&
		    sd_blockdev_for_device(&g_sd_bd) != 0)
			continue;
		if (fs_fat_init() == 0 &&
		    fs_fat_mount("/sd", &g_sd_bd,
				 FS_FAT_MOUNT_READWRITE) == 0) {
			g_sd_state = 1;
			return 1;
		}
	}
	g_sd_state = -1;
	return 0;
}

const char *
lab_bundle_find_path(void)
{
	static char found[128];
	static const char *dirs[] = {
		"/sd/quake2/",
		"/sd/",
		"/pc/",
		"/cd/",
	};
	FILE *f;
	int i;

	if (g_override_path[0]) {
		f = fopen(g_override_path, "rb");
		if (f) {
			fclose(f);
			return g_override_path;
		}
		return NULL;
	}
	lab_sd_ensure();
	for (i = 0; i < (int)(sizeof(dirs) / sizeof(dirs[0])); i++) {
		snprintf(found, sizeof(found), "%s%s", dirs[i], BS_PAK_NAME);
		f = fopen(found, "rb");
		if (f) {
			fclose(f);
			return found;
		}
	}
	return NULL;
}

int
lab_pak_open(lab_pak_t *p, const char *path)
{
	uint8_t hdr[PAK_HDR_SIZE];
	uint8_t *raw = NULL;
	uint32_t i;

	if (!p)
		return -1;
	memset(p, 0, sizeof(*p));
	p->f = fopen(path, "rb");
	if (!p->f)
		return -1;
	if (fread(hdr, 1, sizeof(hdr), p->f) != sizeof(hdr) ||
	    memcmp(hdr, BS_PAK_MAGIC, 4) != 0)
		goto fail;
	if (hdr[4] != 1)		/* version = 1 */
		goto fail;
	p->n = (uint32_t)hdr[8] | ((uint32_t)hdr[9] << 8) |
	       ((uint32_t)hdr[10] << 16) | ((uint32_t)hdr[11] << 24);
	if (p->n == 0 || p->n > PAK_MAX_ENT)
		goto fail;
	raw = (uint8_t *)malloc((size_t)p->n * PAK_ENT_SIZE);
	p->ents = (lab_pak_ent_t *)calloc(p->n, sizeof(lab_pak_ent_t));
	if (!raw || !p->ents)
		goto fail;
	if (fread(raw, 1, (size_t)p->n * PAK_ENT_SIZE, p->f) !=
	    (size_t)p->n * PAK_ENT_SIZE)
		goto fail;
	for (i = 0; i < p->n; i++) {
		const uint8_t *e = raw + (size_t)i * PAK_ENT_SIZE;
		memcpy(p->ents[i].name, e, 64);
		p->ents[i].name[63] = '\0';
		p->ents[i].ofs = (uint32_t)e[64] | ((uint32_t)e[65] << 8) |
			((uint32_t)e[66] << 16) | ((uint32_t)e[67] << 24);
		p->ents[i].size = (uint32_t)e[68] | ((uint32_t)e[69] << 8) |
			((uint32_t)e[70] << 16) | ((uint32_t)e[71] << 24);
	}
	free(raw);
	strncpy(p->path, path, sizeof(p->path) - 1);
	return 0;

fail:
	free(raw);
	if (p->ents)
		free(p->ents);
	p->ents = NULL;
	if (p->f)
		fclose(p->f);
	p->f = NULL;
	return -1;
}

void
lab_pak_close(lab_pak_t *p)
{
	if (!p)
		return;
	if (p->f)
		fclose(p->f);
	if (p->ents)
		free(p->ents);
	memset(p, 0, sizeof(*p));
}

int
lab_pak_find(const lab_pak_t *p, const char *name)
{
	uint32_t i;

	if (!p || !p->ents || !name)
		return -1;
	for (i = 0; i < p->n; i++) {
		if (strcmp(p->ents[i].name, name) == 0)
			return (int)i;
	}
	return -1;
}

uint8_t *
lab_pak_load(lab_pak_t *p, const char *name, uint32_t *size_out)
{
	int idx = lab_pak_find(p, name);
	uint8_t *buf;

	if (idx < 0)
		return NULL;
	buf = (uint8_t *)malloc(p->ents[idx].size + 1);
	if (!buf)
		return NULL;
	if (fseek(p->f, (long)p->ents[idx].ofs, SEEK_SET) != 0 ||
	    fread(buf, 1, p->ents[idx].size, p->f) != p->ents[idx].size) {
		free(buf);
		return NULL;
	}
	buf[p->ents[idx].size] = 0;
	if (size_out)
		*size_out = p->ents[idx].size;
	return buf;
}

char *
lab_pak_load_text(lab_pak_t *p, const char *name)
{
	uint32_t sz = 0;
	char *buf = (char *)lab_pak_load(p, name, &sz);
	if (!buf)
		return NULL;
	buf[sz] = '\0';
	return buf;
}

int
lab_sd_save_report(const char *prefix, const char *text,
		   char *path_out, size_t path_n)
{
	static const char *dirs[2] = { "/sd/quake2", "/sd" };
	size_t len = strlen(text);
	int d, slot;

	if (!lab_sd_ensure())
		return 0;
	for (d = 0; d < 2; d++) {
		if (d == 0 &&
		    mkdir("/sd/quake2", 0777) != 0 && errno != EEXIST)
			continue;
		for (slot = 0; slot < 100; slot++) {
			struct stat st;
			char path[80];
			FILE *f;

			snprintf(path, sizeof(path), "%s/%s%02d.TXT",
				dirs[d], prefix, slot);
			if (stat(path, &st) == 0)
				continue;
			f = fopen(path, "wb");
			if (!f)
				break;
			if (fwrite(text, 1, len, f) != len) {
				fclose(f);
				return -2;
			}
			fclose(f);
			fs_fat_sync("/sd");
			if (path_out && path_n) {
				strncpy(path_out, path, path_n - 1);
				path_out[path_n - 1] = '\0';
			}
			return 1;
		}
	}
	return -1;
}

int
lab_bundle_save_report(const char *prefix, const char *text,
		       char *path_out, size_t path_n)
{
	return lab_sd_save_report(prefix, text, path_out, path_n);
}
