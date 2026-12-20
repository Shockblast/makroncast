/*
 * pvrlab - standalone KOS/PVR lab main.
 *
 * 4 states, independent configs:
 *   CAMERA, METRICS_MODELS, METRICS_DECODE, METRICS_GLOW
 * All assets are embedded (lab_assets.S / lab_manifest.c).
 */
#include "lab.h"
#include "lab_pvr.h"

#include <kos.h>
#include <kos/thread.h>
#include <kos/timer.h>
#include <dc/pvr.h>
#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <dc/sd.h>
#include <dc/sci.h>
#include <dc/wdt.h>
#include <fat/fs_fat.h>

#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>

/* KOS init: IRQ + maple/controller only (no CD/FS/network needed). */
KOS_INIT_FLAGS(INIT_IRQ | INIT_MAPLE_ALL | INIT_CONTROLLER);

uint64_t
lab_now_us(void)
{
	return (uint64_t)timer_us_gettime64();
}

enum {
	ST_CAMERA = 0,
	ST_MODELS,
	ST_DECODE,
	ST_GLOW,
	ST_COUNT
};

enum {
	IT_MODEL = 0,
	IT_SKIN,
	IT_GROUP,
	IT_SOURCE,
	IT_METHOD,
	IT_ROWS,
	IT_COLS,
	IT_MIX,
	IT_PHASE,
	IT_DECMODE,
	IT_CACHE,
	IT_HUDMODE,
	IT_LIGHT,
	IT_F_BASE,
	IT_F_TEX,
	IT_F_LIGHT,
	IT_F_GLOW,
	IT_F_MASK,
	IT_F_ANIM,
	IT_F_SUBMIT,
	IT_F_DMA,
	IT_COUNT
};

typedef struct {
	int model;
	int skin;
	int group;
	int source;
	int method;
	int rows;
	int cols;
	int mix;
	int phase;
	int decmode;
	int cache_slots;
	int hud_mode;
	int flags;
	int light_step;		/* 0..10 -> light = step/10 */
	float yaw, pitch, zoom;
	float anim;
} lab_cfg_t;

typedef struct {
	uint32_t frames;
	uint64_t sum_frame, min_frame, max_frame;
	uint64_t sum_render, min_render, max_render;
	uint64_t sum_decode, min_decode, max_decode;
	uint64_t sum_reg, min_reg, max_reg;
	uint64_t sum_rnd, min_rnd, max_rnd;
	uint64_t sum_buf, min_buf, max_buf;
	uint64_t sum_vtx, min_vtx, max_vtx;
	uint64_t sum_opb, min_opb, max_opb;
	uint64_t calls, records, steps, hits, misses, evicts, cold;
	int dma_overflow;
} lab_capture_t;

#define CAP_WARMUP 30
#define CAP_FRAMES 180

static lab_cfg_t g_cfg[ST_COUNT];
static int g_sel_item[ST_COUNT];
static lab_capture_t g_cap[ST_COUNT];
static int g_cap_active[ST_COUNT];
static int g_cap_warmup[ST_COUNT];
static lab_cfg_t g_cap_cfg[ST_COUNT];

static float g_center[LAB_MAX_MODELS][3];
static float g_fit_scale[LAB_MAX_MODELS];

static float g_inst_verts[LAB_SUBMIT_MAX_INST][LAB_MAX_VERTS * 3];
static uint8_t g_tmp_a[LAB_MAX_VERTS * 4];
static uint8_t g_tmp_b[LAB_MAX_VERTS * 4];

static uint32_t g_last_frame_us;
static uint32_t g_last_render_us;
static uint32_t g_last_decode_us;
static lab_decode_stats_t g_last_dstats;
static pvr_stats_t g_last_pvr;
static int g_last_pvr_ok;
static int g_exit_requested;
static char g_report_msg[LAB_HUD_COLS + 1];
static int g_sd_state;
static kos_blockdev_t g_sd_bd;

static const int items_models[] = {
	IT_MODEL, IT_SKIN, IT_GROUP, IT_SOURCE, IT_METHOD,
	IT_ROWS, IT_COLS, IT_MIX, IT_PHASE, IT_DECMODE, IT_HUDMODE,
	IT_LIGHT, IT_F_BASE, IT_F_TEX, IT_F_LIGHT, IT_F_GLOW, IT_F_MASK,
	IT_F_ANIM, IT_F_SUBMIT, IT_F_DMA
};
static const int items_decode[] = {
	IT_MODEL, IT_GROUP, IT_SOURCE, IT_DECMODE, IT_CACHE, IT_HUDMODE,
	IT_ROWS, IT_COLS, IT_MIX, IT_PHASE, IT_LIGHT,
	IT_F_ANIM, IT_F_SUBMIT, IT_F_GLOW, IT_F_TEX, IT_F_DMA
};
static const int items_glow[] = {
	IT_MODEL, IT_SKIN, IT_GROUP, IT_SOURCE, IT_METHOD, IT_DECMODE,
	IT_HUDMODE, IT_LIGHT, IT_F_BASE, IT_F_TEX, IT_F_LIGHT, IT_F_GLOW,
	IT_F_MASK, IT_F_ANIM, IT_F_SUBMIT, IT_F_DMA
};

static const char *state_name(int st)
{
	static const char *n[] = { "CAMERA", "METRICS_MODELS",
		"METRICS_DECODE", "METRICS_GLOW" };
	return n[st % ST_COUNT];
}

static const char *method_name(int m)
{
	static const char *n[] = { "SEP_MASK", "SEP_FULL",
		"COMB_MASK", "VERTEX" };
	return n[m % LAB_GLOW_METHOD_COUNT];
}

static const char *source_name(int s)
{
	return s == LAB_SRC_MD2 ? "MD2" : "MCMD2";
}

static const char *decmode_name(int d)
{
	if (d == LAB_DEC_FULL)
		return "FULL";
	if (d == LAB_DEC_OFF)
		return "OFF";
	return "RESUME";
}

static const char *phase_name(int p)
{
	static const char *n[] = { "SAME", "SPREAD", "SHUFFLED" };
	return n[p % 3];
}

static const char *hud_mode_name(int m)
{
	static const char *n[] = { "TRIS6", "STRIP4", "SPRITE" };
	if (m < 0 || m >= LAB_HUD_MODE_COUNT)
		m = 0;
	return n[m];
}

static int
model_nskins(int mi)
{
	if (mi < 0 || mi >= lab_num_models)
		return 1;
	return lab_models[mi].nskins;
}

static int
model_ngroups(int mi, int src)
{
	if (mi < 0 || mi >= lab_num_models)
		return 1;
	return lab_model_groups(&lab_model_state[mi],
		src == LAB_SRC_MD2 ? LAB_SRC_MD2 : LAB_SRC_MCMD2);
}

static void
cfg_defaults(int st, lab_cfg_t *c)
{
	memset(c, 0, sizeof(*c));
	c->model = 0;
	c->skin = 0;
	c->group = 0;
	c->source = LAB_SRC_MCMD2;
	c->method = LAB_GLOW_SEPARATE_MASK;
	c->rows = 1;
	c->cols = 1;
	c->mix = 0;
	c->phase = 1;
	c->decmode = LAB_DEC_RESUME;
	c->cache_slots = LAB_CACHE_SLOTS_DEF;
	c->hud_mode = LAB_HUD_TRIS6;
	c->flags = LAB_F_BASE | LAB_F_TEXTURES | LAB_F_LIGHT |
		LAB_F_GLOW | LAB_F_MASK | LAB_F_ANIM | LAB_F_SUBMIT;
	c->light_step = 6;
	c->yaw = 0.0f;
	c->pitch = 12.0f;
	c->zoom = 1.0f;
	c->anim = 0.0f;

	if (st == ST_DECODE) {
		c->rows = 4;
		c->cols = 4;
		c->phase = 1;
		c->decmode = LAB_DEC_RESUME;
		c->cache_slots = LAB_CACHE_SLOTS_DEF;
		c->flags = LAB_F_BASE | LAB_F_ANIM;
	}
	if (st == ST_GLOW) {
		c->decmode = LAB_DEC_OFF;
		c->phase = 0;
		c->flags = LAB_F_BASE | LAB_F_TEXTURES | LAB_F_LIGHT |
			LAB_F_GLOW | LAB_F_MASK | LAB_F_SUBMIT;
	}
	if (st == ST_CAMERA) {
		c->phase = 0;
	}
}

static const int *
state_items(int st, int *n)
{
	switch (st) {
	case ST_MODELS:
		*n = (int)(sizeof(items_models) / sizeof(items_models[0]));
		return items_models;
	case ST_DECODE:
		*n = (int)(sizeof(items_decode) / sizeof(items_decode[0]));
		return items_decode;
	case ST_GLOW:
		*n = (int)(sizeof(items_glow) / sizeof(items_glow[0]));
		return items_glow;
	default:
		*n = 0;
		return NULL;
	}
}

static const char *item_name(int it)
{
	switch (it) {
	case IT_MODEL: return "model";
	case IT_SKIN: return "skin";
	case IT_GROUP: return "group";
	case IT_SOURCE: return "source";
	case IT_METHOD: return "method";
	case IT_ROWS: return "rows";
	case IT_COLS: return "cols";
	case IT_MIX: return "mixed";
	case IT_PHASE: return "phase";
	case IT_DECMODE: return "decode";
	case IT_CACHE: return "cache";
	case IT_HUDMODE: return "hud";
	case IT_LIGHT: return "light";
	case IT_F_BASE: return "BASE";
	case IT_F_TEX: return "TEX";
	case IT_F_LIGHT: return "LIGHT";
	case IT_F_GLOW: return "GLOW";
	case IT_F_MASK: return "MASK";
	case IT_F_ANIM: return "ANIM";
	case IT_F_SUBMIT: return "SUBMIT";
	case IT_F_DMA: return "DMA";
	default: return "?";
	}
}

static void
item_value(const lab_cfg_t *c, int it, char *b, size_t n)
{
	int bit = 0;
	switch (it) {
	case IT_MODEL:
		snprintf(b, n, "%s", lab_models[c->model].name);
		break;
	case IT_SKIN:
		snprintf(b, n, "%d/%d", c->skin, model_nskins(c->model));
		break;
	case IT_GROUP:
		snprintf(b, n, "%d/%d", c->group,
			model_ngroups(c->model, c->source));
		break;
	case IT_SOURCE:
		snprintf(b, n, "%s", source_name(c->source));
		break;
	case IT_METHOD:
		snprintf(b, n, "%s", method_name(c->method));
		break;
	case IT_ROWS:
		snprintf(b, n, "%d", c->rows);
		break;
	case IT_COLS:
		snprintf(b, n, "%d", c->cols);
		break;
	case IT_MIX:
		snprintf(b, n, "%s", c->mix ? "on" : "off");
		break;
	case IT_PHASE:
		snprintf(b, n, "%s", phase_name(c->phase));
		break;
	case IT_DECMODE:
		snprintf(b, n, "%s", decmode_name(c->decmode));
		break;
	case IT_CACHE:
		snprintf(b, n, "%d", c->cache_slots);
		break;
	case IT_HUDMODE:
		snprintf(b, n, "%s", hud_mode_name(c->hud_mode));
		break;
	case IT_LIGHT:
		snprintf(b, n, "%d.%d", c->light_step / 10,
			c->light_step % 10);
		break;
	case IT_F_BASE: bit = LAB_F_BASE; break;
	case IT_F_TEX: bit = LAB_F_TEXTURES; break;
	case IT_F_LIGHT: bit = LAB_F_LIGHT; break;
	case IT_F_GLOW: bit = LAB_F_GLOW; break;
	case IT_F_MASK: bit = LAB_F_MASK; break;
	case IT_F_ANIM: bit = LAB_F_ANIM; break;
	case IT_F_SUBMIT: bit = LAB_F_SUBMIT; break;
	case IT_F_DMA: bit = LAB_F_DMA; break;
	default: break;
	}
	if (bit)
		snprintf(b, n, "%s", (c->flags & bit) ? "on" : "off");
}

static void
cfg_clamp(lab_cfg_t *c)
{
	if (c->model < 0 || c->model >= lab_num_models)
		c->model = 0;
	if (c->skin < 0 || c->skin >= model_nskins(c->model))
		c->skin = 0;
	{
		int ng = model_ngroups(c->model, c->source);
		if (ng < 1)
			ng = 1;
		if (c->group < 0 || c->group >= ng)
			c->group %= ng;
		if (c->group < 0)
			c->group = 0;
	}
	if (c->rows < 1) c->rows = 1;
	if (c->rows > 8) c->rows = 8;
	if (c->cols < 1) c->cols = 1;
	if (c->cols > 8) c->cols = 8;
	if (c->phase < 0) c->phase = 0;
	if (c->phase > 2) c->phase = 2;
	if (c->method < 0 || c->method >= LAB_GLOW_METHOD_COUNT)
		c->method = 0;
	if (c->decmode < 0 || c->decmode > LAB_DEC_OFF)
		c->decmode = LAB_DEC_RESUME;
	if (c->cache_slots < 2) c->cache_slots = 2;
	if (c->cache_slots > LAB_CACHE_SLOTS_MAX)
		c->cache_slots = LAB_CACHE_SLOTS_MAX;
	if (c->hud_mode < 0 || c->hud_mode >= LAB_HUD_MODE_COUNT)
		c->hud_mode = LAB_HUD_TRIS6;
	if (c->light_step < 0) c->light_step = 0;
	if (c->light_step > 10) c->light_step = 10;
	if (c->pitch < -80.0f) c->pitch = -80.0f;
	if (c->pitch > 80.0f) c->pitch = 80.0f;
	if (c->zoom < 0.35f) c->zoom = 0.35f;
	if (c->zoom > 4.0f) c->zoom = 4.0f;
}

static void
cfg_adjust(lab_cfg_t *c, int it, int dir)
{
	static const int cache_vals[] = { 2, 4, 8, 12, 16, 24, 32 };
	int i;

	if (dir == 0)
		dir = 1;
	switch (it) {
	case IT_MODEL:
		c->model = (c->model + dir + lab_num_models) % lab_num_models;
		c->skin = 0;
		c->group = 0;
		break;
	case IT_SKIN:
		c->skin = (c->skin + dir + model_nskins(c->model)) %
			model_nskins(c->model);
		break;
	case IT_GROUP: {
		int ng = model_ngroups(c->model, c->source);
		if (ng < 1) ng = 1;
		c->group = (c->group + dir + ng) % ng;
		break;
	}
	case IT_SOURCE:
		c->source = (c->source == LAB_SRC_MD2) ?
			LAB_SRC_MCMD2 : LAB_SRC_MD2;
		cfg_clamp(c);
		break;
	case IT_METHOD:
		c->method = (c->method + dir + LAB_GLOW_METHOD_COUNT) %
			LAB_GLOW_METHOD_COUNT;
		break;
	case IT_ROWS:
		c->rows += dir;
		break;
	case IT_COLS:
		c->cols += dir;
		break;
	case IT_MIX:
		c->mix = !c->mix;
		break;
	case IT_PHASE:
		c->phase = (c->phase + dir + 3) % 3;
		break;
	case IT_DECMODE:
		c->decmode = (c->decmode + dir + 3) % 3;
		break;
	case IT_CACHE:
		for (i = 0; i < (int)(sizeof(cache_vals) / sizeof(cache_vals[0])); i++) {
			if (cache_vals[i] == c->cache_slots)
				break;
		}
		if (i >= (int)(sizeof(cache_vals) / sizeof(cache_vals[0])))
			i = 3;
		i += dir;
		if (i < 0)
			i = 0;
		if (i >= (int)(sizeof(cache_vals) / sizeof(cache_vals[0])))
			i = (int)(sizeof(cache_vals) / sizeof(cache_vals[0])) - 1;
		c->cache_slots = cache_vals[i];
		lab_model_set_cache_slots(c->cache_slots);
		break;
	case IT_HUDMODE:
		c->hud_mode = (c->hud_mode + dir + LAB_HUD_MODE_COUNT) %
			LAB_HUD_MODE_COUNT;
		break;
	case IT_LIGHT:
		c->light_step += dir;
		break;
	case IT_F_BASE: c->flags ^= LAB_F_BASE; break;
	case IT_F_TEX: c->flags ^= LAB_F_TEXTURES; break;
	case IT_F_LIGHT: c->flags ^= LAB_F_LIGHT; break;
	case IT_F_GLOW: c->flags ^= LAB_F_GLOW; break;
	case IT_F_MASK: c->flags ^= LAB_F_MASK; break;
	case IT_F_ANIM: c->flags ^= LAB_F_ANIM; break;
	case IT_F_SUBMIT: c->flags ^= LAB_F_SUBMIT; break;
	case IT_F_DMA: c->flags ^= LAB_F_DMA; break;
	default: break;
	}
	cfg_clamp(c);
}

static void
hud_add(lab_hud_t *h, const char *fmt, ...)
{
	va_list ap;
	if (!h || h->n >= LAB_HUD_LINES)
		return;
	va_start(ap, fmt);
	vsnprintf(h->line[h->n], sizeof(h->line[0]), fmt, ap);
	va_end(ap);
	h->n++;
}

static void
fmt_ms_pair(char *b, size_t n, uint64_t us)
{
	unsigned long u = (unsigned long)(us / 1000);
	unsigned long f = (unsigned long)((us % 1000) / 10);
	snprintf(b, n, "%lu.%02lu", u, f);
}

/* ---- automatic capture report to SD ------------------------------------ */

static void
rep_flags_text(uint32_t flags, char *b, size_t n)
{
	static const char *names[] = {
		"BASE", "TEXTURES", "LIGHT", "GLOW", "MASK", "ANIM",
		"SUBMIT", "DMA"
	};
	static const uint32_t bits[] = {
		LAB_F_BASE, LAB_F_TEXTURES, LAB_F_LIGHT, LAB_F_GLOW,
		LAB_F_MASK, LAB_F_ANIM, LAB_F_SUBMIT, LAB_F_DMA
	};
	size_t len = 0;
	int i;

	if (!b || n < 2)
		return;
	b[0] = 0;
	for (i = 0; i < 8; i++) {
		size_t l;
		if (!(flags & bits[i]))
			continue;
		if (len && len + 1 < n) {
			b[len++] = ',';
			b[len] = 0;
		}
		l = strlen(names[i]);
		if (len + l < n) {
			memcpy(b + len, names[i], l);
			len += l;
			b[len] = 0;
		}
	}
	if (len == 0)
		snprintf(b, n, "NONE");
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

/* Bounded SCI probe: KOS's SCI SPI waits forever for RDRF on emulators
 * / missing cards; copied from the game's FS_DCSCIProbe(). */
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

/* Lazy SD mount, same probe/mount order as the game's FS_DC_MountSD. */
static int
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

/* Returns 1 saved, 0 SD unavailable, -1 no slot, -2 write failed. */
static int
lab_sd_save_report(const char *text, char *path_out, size_t path_n)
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
			char path[64];
			struct stat st;
			FILE *f;

			snprintf(path, sizeof(path), "%s/PLAB%02d.TXT",
				dirs[d], slot);
			if (stat(path, &st) == 0)
				continue;
			f = fopen(path, "wb");
			if (!f)
				break;			/* try next dir */
			if (fwrite(text, 1, len, f) != len) {
				fclose(f);
				return -2;
			}
			fclose(f);
			fs_fat_sync("/sd");
			snprintf(path_out, path_n, "%s", path);
			return 1;
		}
	}
	return -1;
}

static int
capture_report(char *b, size_t n, int st)
{
	const lab_capture_t *k = &g_cap[st];
	const lab_cfg_t *c = &g_cap_cfg[st];
	char fl[96], itemv[24], selstr[64];
	int total_grid = c->rows * c->cols;
	int eff_grid = total_grid;
	int ng = model_ngroups(c->model, c->source);
	const char *gname = lab_model_group_name(&lab_model_state[c->model],
		(lab_source_t)c->source, c->group);
	int ni = 0;
	const int *items = state_items(st, &ni);
	int geo = lab_pvr_last_geo_verts();
	int hudv = lab_pvr_last_hud_verts();
	unsigned dop, dtr, dpt;

	lab_pvr_dma_buf_kb(&dop, &dtr, &dpt);
	if (total_grid < 1)
		total_grid = 1;
	if ((c->flags & LAB_F_SUBMIT) && eff_grid > LAB_SUBMIT_MAX_INST)
		eff_grid = LAB_SUBMIT_MAX_INST;
	rep_flags_text(c->flags, fl, sizeof(fl));
	snprintf(selstr, sizeof(selstr), "-");
	if (items && ni) {
		int sel = g_sel_item[st] % ni;
		item_value(c, items[sel], itemv, sizeof(itemv));
		snprintf(selstr, sizeof(selstr), "%d/%d %s=%s",
			sel + 1, ni, item_name(items[sel]), itemv);
	}
	return snprintf(b, n,
		"pvrlab capture report\n"
		"state=%d name=%s\n"
		"model=%d name=%s\n"
		"skin=%d/%d\n"
		"group=%d/%d name=%s\n"
		"source=%s\n"
		"method=%s\n"
		"grid=%dx%d mix=%s cells=%d phase=%s\n"
		"decode=%s cache=%d hud=%s\n"
		"light=%d.%d\n"
		"flags=0x%x names=%s\n"
		"selected=%s\n"
		"warmup_skipped=%d\n"
		"capture_frames=%lu\n"
		"frame_us avg=%lu min=%lu max=%lu\n"
		"render_us avg=%lu min=%lu max=%lu\n"
		"decode_us avg=%lu min=%lu max=%lu\n"
		"pvr_ok=%d pvr_reg_ns_avg=%lu pvr_rnd_ns_avg=%lu\n"
		"pvr_buf_ns avg=%lu min=%lu max=%lu\n"
		"pvr_dma_overflow=%d bufs_kb_op=%u tr=%u pt=%u\n"
		"pvr_vtx_buffer_used avg=%lu min=%lu max=%lu\n"
		"pvr_opb_overflow_used avg=%lu min=%lu max=%lu\n"
		"decoder_calls total=%lu per_frame=%lu\n"
		"decoder_records total=%lu per_frame=%lu\n"
		"decoder_steps total=%lu per_frame=%lu\n"
		"decoder_hits total=%lu per_frame=%lu\n"
		"decoder_misses total=%lu per_frame=%lu\n"
		"decoder_evicts total=%lu per_frame=%lu\n"
		"decoder_cold total=%lu per_frame=%lu\n"
		"verts_total=%d verts_capacity=%d geom=%d hud=%d drawn=%d req=%d\n"
		"texture_vram_kb used=%lu peak=%lu\n",
		st, state_name(st),
		c->model, lab_models[c->model].name,
		c->skin, model_nskins(c->model),
		c->group, ng, gname,
		source_name(c->source), method_name(c->method),
		c->rows, c->cols, c->mix ? "MIX" : "ONE", eff_grid,
		phase_name(c->phase), decmode_name(c->decmode),
		c->cache_slots, hud_mode_name(c->hud_mode),
		c->light_step / 10, c->light_step % 10,
		(unsigned)c->flags, fl, selstr, CAP_WARMUP,
		(unsigned long)k->frames,
		(unsigned long)(k->sum_frame / k->frames),
		(unsigned long)k->min_frame, (unsigned long)k->max_frame,
		(unsigned long)(k->sum_render / k->frames),
		(unsigned long)k->min_render, (unsigned long)k->max_render,
		(unsigned long)(k->sum_decode / k->frames),
		(unsigned long)k->min_decode, (unsigned long)k->max_decode,
		g_last_pvr_ok,
		(unsigned long)(k->sum_reg / k->frames),
		(unsigned long)(k->sum_rnd / k->frames),
		(unsigned long)(k->sum_buf / k->frames),
		(unsigned long)k->min_buf, (unsigned long)k->max_buf,
		k->dma_overflow, dop, dtr, dpt,
		(unsigned long)(k->sum_vtx / k->frames),
		(unsigned long)k->min_vtx, (unsigned long)k->max_vtx,
		(unsigned long)(k->sum_opb / k->frames),
		(unsigned long)k->min_opb, (unsigned long)k->max_opb,
		(unsigned long)k->calls,
		(unsigned long)(k->calls / k->frames),
		(unsigned long)k->records,
		(unsigned long)(k->records / k->frames),
		(unsigned long)k->steps,
		(unsigned long)(k->steps / k->frames),
		(unsigned long)k->hits,
		(unsigned long)(k->hits / k->frames),
		(unsigned long)k->misses,
		(unsigned long)(k->misses / k->frames),
		(unsigned long)k->evicts,
		(unsigned long)(k->evicts / k->frames),
		(unsigned long)k->cold,
		(unsigned long)(k->cold / k->frames),
		geo + hudv, lab_pvr_vbuf_verts(), geo, hudv,
		lab_pvr_last_inst_drawn(), lab_pvr_last_inst_req(),
		(unsigned long)(lab_pvr_vram_used() / 1024),
		(unsigned long)(lab_pvr_vram_peak() / 1024));
}

static void
save_capture_report(int st)
{
	static char rep[2048];
	char path[64];
	int len, rc;

	len = capture_report(rep, sizeof(rep), st);
	if (len < 0)
		len = 0;
	if (len >= (int)sizeof(rep))
		len = (int)sizeof(rep) - 1;
	g_report_msg[0] = 0;
	rc = lab_sd_save_report(rep, path, sizeof(path));
	if (rc == 1)
		snprintf(g_report_msg, sizeof(g_report_msg),
			"saved %.24s", path);
	else if (rc == -1)
		snprintf(g_report_msg, sizeof(g_report_msg),
			"SD full (PLAB00..99)");
	else if (rc == -2)
		snprintf(g_report_msg, sizeof(g_report_msg), "SD write failed");
	else
		snprintf(g_report_msg, sizeof(g_report_msg), "SD not mounted");
}

static void
set_minmax(uint64_t v, uint64_t *sum, uint64_t *mn, uint64_t *mx)
{
	*sum += v;
	if (v < *mn) *mn = v;
	if (v > *mx) *mx = v;
}

static void
cap_start(int st, const lab_cfg_t *c)
{
	lab_capture_t *k = &g_cap[st];
	memset(k, 0, sizeof(*k));
	k->min_frame = k->min_render = k->min_decode = ~(uint64_t)0;
	k->min_reg = k->min_rnd = k->min_buf = ~(uint64_t)0;
	k->min_vtx = k->min_opb = ~(uint64_t)0;
	g_cap_active[st] = 1;
	g_cap_warmup[st] = CAP_WARMUP;
	g_cap_cfg[st] = *c;
	g_report_msg[0] = 0;
}

static void
cap_update(int st, uint64_t frame_us, uint64_t render_us,
	   uint64_t decode_us, const lab_decode_stats_t *ds)
{
	lab_capture_t *k;
	lab_cfg_t *c;

	if (st == ST_CAMERA || !g_cap_active[st])
		return;
	if (g_cap_warmup[st] > 0) {
		g_cap_warmup[st]--;
		return;
	}
	k = &g_cap[st];
	c = &g_cfg[st];
	(void)c;

	k->frames++;
	set_minmax(frame_us, &k->sum_frame, &k->min_frame, &k->max_frame);
	set_minmax(render_us, &k->sum_render, &k->min_render, &k->max_render);
	set_minmax(decode_us, &k->sum_decode, &k->min_decode, &k->max_decode);
	if (g_last_pvr_ok) {
		set_minmax(g_last_pvr.reg_last_time, &k->sum_reg,
			&k->min_reg, &k->max_reg);
		set_minmax(g_last_pvr.rnd_last_time, &k->sum_rnd,
			&k->min_rnd, &k->max_rnd);
		if (g_last_pvr.buf_last_time != (uint64_t)-1)
			set_minmax(g_last_pvr.buf_last_time, &k->sum_buf,
				&k->min_buf, &k->max_buf);
		set_minmax(g_last_pvr.vtx_buffer_used, &k->sum_vtx,
			&k->min_vtx, &k->max_vtx);
		set_minmax(g_last_pvr.opb_overflow_used, &k->sum_opb,
			&k->min_opb, &k->max_opb);
	}
	if (lab_pvr_dma_overflow())
		k->dma_overflow = 1;
	k->calls += ds->calls;
	k->records += ds->records;
	k->steps += ds->steps;
	k->hits += ds->hits;
	k->misses += ds->misses;
	k->evicts += ds->evictions;
	k->cold += ds->cold;

	/* Decode capture should not be cut by the vsync-paced render frame:
	 * 180 frames is plenty for both, but stop on frame count regardless. */
	if (k->frames >= CAP_FRAMES) {
		g_cap_active[st] = 0;
		save_capture_report(st);
	}
}

static void
cap_reset(int st)
{
	memset(&g_cap[st], 0, sizeof(g_cap[st]));
	g_cap_active[st] = 0;
	g_cap_warmup[st] = 0;
	memset(&g_cap_cfg[st], 0, sizeof(g_cap_cfg[st]));
	g_report_msg[0] = 0;
}

static int
cfg_same_settings(const lab_cfg_t *a, const lab_cfg_t *b)
{
	return a->model == b->model && a->skin == b->skin &&
		a->group == b->group && a->source == b->source &&
		a->method == b->method && a->rows == b->rows &&
		a->cols == b->cols && a->mix == b->mix &&
		a->phase == b->phase && a->decmode == b->decmode &&
		a->cache_slots == b->cache_slots && a->hud_mode == b->hud_mode &&
		a->flags == b->flags && a->light_step == b->light_step;
}

static void
hud_build(lab_hud_t *h, int st, const lab_cfg_t *c,
	  const lab_draw_frame_t *fr)
{
	const lab_capture_t *k = &g_cap[st];
	char m1[16], m2[16], m3[16];
	unsigned long f, r, d;
	unsigned long geo = (unsigned long)lab_pvr_last_geo_verts();
	unsigned long hv = (unsigned long)lab_pvr_last_hud_verts();
	unsigned long vcap = (unsigned long)lab_pvr_vbuf_verts();
	int req = lab_pvr_last_inst_req();
	int drawn = lab_pvr_last_inst_drawn();
	int active_cap = g_cap_active[st];
	int showing_results = (st != ST_CAMERA && !active_cap &&
		k->frames > 0);
	int total_grid = (st == ST_CAMERA) ? 1 : c->rows * c->cols;
	int eff_grid = total_grid;
	int ng = model_ngroups(c->model, c->source);
	const char *gname = lab_model_group_name(&lab_model_state[c->model],
		(lab_source_t)c->source, c->group);

	if ((c->flags & LAB_F_SUBMIT) && eff_grid > LAB_SUBMIT_MAX_INST)
		eff_grid = LAB_SUBMIT_MAX_INST;

	h->n = 0;
	hud_add(h, "[%s] %s", state_name(st), lab_models[c->model].name);
	if (st == ST_CAMERA) {
		hud_add(h, "skin %d/%d  group %d/%d %s",
			c->skin, model_nskins(c->model), c->group, ng, gname);
		hud_add(h, "source %s  method %s",
			source_name(c->source), method_name(c->method));
		hud_add(h, "glow %s  textures %s",
			(c->flags & LAB_F_GLOW) ? "ON" : "OFF",
			(c->flags & LAB_F_TEXTURES) ? "ON" : "OFF");
		hud_add(h, "STICK orbit  L/R zoom");
		hud_add(h, "DPAD LR model UD group");
		hud_add(h, "A method  B source");
		hud_add(h, "X glow  Y textures");
		hud_add(h, "START next state");
	} else {
		char itemv[24];
		int ni = 0;
		const int *items = state_items(st, &ni);
		int sel = ni ? (g_sel_item[st] % ni) : 0;

		hud_add(h, "source %s  method %s",
			source_name(c->source), method_name(c->method));
		hud_add(h, "grid %dx%d %s %d cells %s",
			c->rows, c->cols, c->mix ? "MIX" : "ONE", eff_grid,
			phase_name(c->phase));
		hud_add(h, "decode %s  cache %d",
			decmode_name(c->decmode), c->cache_slots);
		hud_add(h, "skin %d/%d  group %d/%d %s",
			c->skin, model_nskins(c->model), c->group, ng, gname);
		hud_add(h, "light %d.%d  features:",
			c->light_step / 10, c->light_step % 10);
		hud_add(h, "  %cbase %ctextures %clight",
			(c->flags & LAB_F_BASE) ? '+' : '-',
			(c->flags & LAB_F_TEXTURES) ? '+' : '-',
			(c->flags & LAB_F_LIGHT) ? '+' : '-');
		hud_add(h, "  %cglow %cmask %canim %csub %cdma",
			(c->flags & LAB_F_GLOW) ? '+' : '-',
			(c->flags & LAB_F_MASK) ? '+' : '-',
			(c->flags & LAB_F_ANIM) ? '+' : '-',
			(c->flags & LAB_F_SUBMIT) ? '+' : '-',
			(c->flags & LAB_F_DMA) ? '+' : '-');
		if (items && ni) {
			item_value(c, items[sel], itemv, sizeof(itemv));
			hud_add(h, "item %d/%d: %s=%s", sel + 1, ni,
				item_name(items[sel]), itemv);
		}
		hud_add(h, "A capture B reset X glow");
		hud_add(h, "Y method  L/R model");
		hud_add(h, "DPAD item  START next");
	}

	if (st != ST_CAMERA && showing_results) {
		uint64_t ar, ax;

		hud_add(h, "CAPTURE %lu frames (ms)", (unsigned long)k->frames);
		hud_add(h, "%-7s%7s%7s%7s", "metric", "avg", "min", "max");
		fmt_ms_pair(m1, sizeof(m1), k->sum_frame / k->frames);
		fmt_ms_pair(m2, sizeof(m2), k->min_frame);
		fmt_ms_pair(m3, sizeof(m3), k->max_frame);
		hud_add(h, "%-7s%7s%7s%7s", "frame", m1, m2, m3);
		fmt_ms_pair(m1, sizeof(m1), k->sum_render / k->frames);
		fmt_ms_pair(m2, sizeof(m2), k->min_render);
		fmt_ms_pair(m3, sizeof(m3), k->max_render);
		hud_add(h, "%-7s%7s%7s%7s", "render", m1, m2, m3);
		fmt_ms_pair(m1, sizeof(m1), k->sum_decode / k->frames);
		fmt_ms_pair(m2, sizeof(m2), k->min_decode);
		fmt_ms_pair(m3, sizeof(m3), k->max_decode);
		hud_add(h, "%-7s%7s%7s%7s", "decode", m1, m2, m3);
		hud_add(h, "dec/f: calls %lu  records %lu",
			(unsigned long)(k->calls / k->frames),
			(unsigned long)(k->records / k->frames));
		hud_add(h, "      steps %lu  hits %lu",
			(unsigned long)(k->steps / k->frames),
			(unsigned long)(k->hits / k->frames));
		hud_add(h, "     misses %lu  evicts %lu",
			(unsigned long)(k->misses / k->frames),
			(unsigned long)(k->evicts / k->frames));
		ar = k->sum_reg / k->frames;
		ax = k->sum_rnd / k->frames;
		hud_add(h, "PVR avg TA %lu.%03lu raster %lu.%03lu",
			(unsigned long)(ar / 1000000),
			(unsigned long)((ar / 1000) % 1000),
			(unsigned long)(ax / 1000000),
			(unsigned long)((ax / 1000) % 1000));
		hud_add(h, "verts %lu/%lu  drawn %d/%d",
			geo + hv, vcap, drawn, req);
		hud_add(h, "  geom %lu  hud %lu", geo, hv);
		if (g_report_msg[0])
			hud_add(h, "%s", g_report_msg);
	} else {
		f = g_last_frame_us;
		r = g_last_render_us;
		d = g_last_decode_us;
		hud_add(h, "live frame %lu.%02lu ms", f / 1000, (f % 1000) / 10);
		hud_add(h, "     render %lu.%02lu ms", r / 1000, (r % 1000) / 10);
		hud_add(h, "     decode %lu.%02lu ms", d / 1000, (d % 1000) / 10);
		if (st != ST_CAMERA) {
			if (g_last_pvr_ok) {
				hud_add(h, "PVR TA %lu.%03lu raster %lu.%03lu ms",
					(unsigned long)(g_last_pvr.reg_last_time / 1000000),
					(unsigned long)((g_last_pvr.reg_last_time / 1000) % 1000),
					(unsigned long)(g_last_pvr.rnd_last_time / 1000000),
					(unsigned long)((g_last_pvr.rnd_last_time / 1000) % 1000));
				hud_add(h, "PVR frame %lu.%03lu ms",
					(unsigned long)(g_last_pvr.frame_last_time / 1000000),
					(unsigned long)((g_last_pvr.frame_last_time / 1000) % 1000));
			}
			hud_add(h, "texture VRAM %lu/%lu KB",
				(unsigned long)(lab_pvr_vram_used() / 1024),
				(unsigned long)(lab_pvr_vram_peak() / 1024));
			hud_add(h, "decoder calls %lu  records %lu",
				(unsigned long)g_last_dstats.calls,
				(unsigned long)g_last_dstats.records);
			hud_add(h, "  steps %lu hits %lu misses %lu",
				(unsigned long)g_last_dstats.steps,
				(unsigned long)g_last_dstats.hits,
				(unsigned long)g_last_dstats.misses);
			hud_add(h, "  evicts %lu cold %lu",
				(unsigned long)g_last_dstats.evictions,
				(unsigned long)g_last_dstats.cold);
			if (active_cap) {
				if (g_cap_warmup[st] > 0)
					hud_add(h, "CAPTURING warmup %d frames",
						g_cap_warmup[st]);
				else
					hud_add(h, "CAPTURING %lu/%d frames",
						(unsigned long)k->frames,
						CAP_FRAMES);
			} else {
				hud_add(h, "capture: A = 180 frames");
			}
			hud_add(h, "verts %lu/%lu  drawn %d/%d",
				geo + hv, vcap, drawn, req);
			hud_add(h, "  geom %lu  hud %lu", geo, hv);
		}
	}
	(void)fr;
}

/* Build and run one frame: decode + lerp + PVR submit + metrics. */
static void
run_frame(int st, lab_cfg_t *c, uint64_t *frame_us_out,
	  uint64_t *render_us_out, lab_decode_stats_t *ds_out)
{
	lab_draw_frame_t fr;
	lab_hud_t hud;
	uint64_t t0, t1, t2, t3;
	int i, total, eff;
	int submit = (c->flags & LAB_F_SUBMIT) ? 1 : 0;
	int need_geom;
	float base_dist;
	int rows, cols;
	static lab_cfg_t *last_slots_cfg;

	/* Captures belong to the settings they were started with: any
	 * setting change invalidates the running/finished capture so the
	 * HUD numbers always match the shown configuration. */
	if (st != ST_CAMERA &&
	    (g_cap_active[st] || g_cap[st].frames > 0) &&
	    !cfg_same_settings(c, &g_cap_cfg[st]))
		cap_reset(st);

	if (!last_slots_cfg || c->cache_slots != last_slots_cfg->cache_slots) {
		/* keep cache slots synchronized even if config was edited */
		lab_model_set_cache_slots(c->cache_slots);
		last_slots_cfg = c;
	}

	if (c->flags & LAB_F_ANIM)
		c->anim += 1.0f / 60.0f;

	memset(&fr, 0, sizeof(fr));
	memset(ds_out, 0, sizeof(*ds_out));

	rows = (st == ST_CAMERA) ? 1 : c->rows;
	cols = (st == ST_CAMERA) ? 1 : c->cols;
	total = rows * cols;
	if (total < 1)
		total = 1;
	if (submit && total > LAB_SUBMIT_MAX_INST)
		total = LAB_SUBMIT_MAX_INST;
	need_geom = submit && ((c->flags & LAB_F_BASE) ||
		((c->flags & LAB_F_GLOW) &&
		 c->method != LAB_GLOW_VERTEX_WEIGHT));

	t0 = lab_now_us();

	if (total > LAB_MAX_GRID)
		total = LAB_MAX_GRID;

	for (i = 0; i < total; i++) {
		int mi = c->mix ? (i % lab_num_models) : c->model;
		lab_model_t *m = &lab_model_state[mi];
		const lab_model_asset_t *ma = &lab_models[mi];
		int skin = (c->mix || st == ST_CAMERA) ? (c->mix ? 0 : c->skin)
			: c->skin;
		int src = c->source;
		int ng, g;
		uint32_t first, count;
		float phase = 0.0f;
		float frame_pos, frac = 0.0f;
		int fa, fb;
		float sa[3], ta[3], sb[3], tb[3];
		const uint8_t *va, *vb;
		int v;
		float cell_y, cell_z;
		int col, row;

		if (mi < 0 || mi >= lab_num_models)
			mi = 0;
		if (skin < 0 || skin >= ma->nskins)
			skin = 0;

		ng = lab_model_groups(m, src == LAB_SRC_MD2 ? LAB_SRC_MD2 :
			LAB_SRC_MCMD2);
		if (ng < 1)
			ng = 1;
		g = c->group % ng;
		lab_model_group_range(m, src == LAB_SRC_MD2 ? LAB_SRC_MD2 :
			LAB_SRC_MCMD2, g, &first, &count);
		if (count < 1)
			count = 1;

		if (c->phase == 1 && total > 1)
			phase = (float)i / (float)total;
		else if (c->phase == 2 && total > 1)
			phase = (float)(((i * 37 + 11) % 101) % total) /
				(float)total;

		frame_pos = (c->flags & LAB_F_ANIM ? c->anim * 10.0f : 0.0f) +
			phase * (float)count;
		{
			float fl = floorf(frame_pos);
			int li = (int)fl;
			frac = frame_pos - fl;
			fa = (int)first + (li % (int)count);
			fb = (int)first + ((li + 1) % (int)count);
		}

		va = lab_model_get_frame(m, (lab_source_t)src,
			(lab_decode_mode_t)c->decmode, fa, g_tmp_a,
			sa, ta, ds_out);
		if (fb == fa) {
			vb = va;
			sb[0] = sa[0]; sb[1] = sa[1]; sb[2] = sa[2];
			tb[0] = ta[0]; tb[1] = ta[1]; tb[2] = ta[2];
			frac = 0.0f;
		} else {
			vb = lab_model_get_frame(m, (lab_source_t)src,
				(lab_decode_mode_t)c->decmode, fb, g_tmp_b,
				sb, tb, ds_out);
		}

		if (!need_geom)
			continue;
		if (!va || !vb)
			continue;

		lab_model_lerp(m, va, vb, frac, ta, sa, tb, sb,
			g_inst_verts[fr.ninst]);
		for (v = 0; v < m->nxyz; v++) {
			g_inst_verts[fr.ninst][v * 3 + 0] -= g_center[mi][0];
			g_inst_verts[fr.ninst][v * 3 + 1] -= g_center[mi][1];
			g_inst_verts[fr.ninst][v * 3 + 2] -= g_center[mi][2];
		}

		col = i % cols;
		row = i / cols;
		cell_y = ((float)col - (float)(cols - 1) * 0.5f) * 110.0f;
		cell_z = ((float)(rows - 1) * 0.5f - (float)row) * 110.0f;
		fr.inst[fr.ninst].model = mi;
		fr.inst[fr.ninst].skin = skin;
		fr.inst[fr.ninst].pos[0] = 0.0f;
		fr.inst[fr.ninst].pos[1] = cell_y;
		fr.inst[fr.ninst].pos[2] = cell_z;
		fr.inst[fr.ninst].scale = g_fit_scale[mi];
		fr.inst[fr.ninst].verts = g_inst_verts[fr.ninst];
		fr.ninst++;
	}

	fr.ninst = need_geom ? fr.ninst : 0;
	fr.method = c->method;
	fr.flags = c->flags;
	fr.hud_mode = c->hud_mode;
	fr.light = (float)c->light_step / 10.0f;

	if (st == ST_CAMERA)
		base_dist = 150.0f * c->zoom;
	else {
		int span = rows > cols ? rows : cols;
		base_dist = (span <= 1) ? 150.0f : (float)span * 150.0f;
		base_dist *= c->zoom;
		if (base_dist < 90.0f)
			base_dist = 90.0f;
	}
	fr.cam_yaw = c->yaw;
	fr.cam_pitch = c->pitch;
	fr.cam_dist = base_dist;

	/* HUD uses previous frame's capture stats; build before submit */
	eff = total;
	(void)eff;
	hud_build(&hud, st, c, &fr);

	t1 = lab_now_us();
	lab_pvr_render(&fr, &hud);
	t2 = lab_now_us();

	if (pvr_get_stats(&g_last_pvr) == 0)
		g_last_pvr_ok = 1;
	else
		g_last_pvr_ok = 0;

	t3 = t2;
	*render_us_out = t2 - t1;
	*frame_us_out = t3 - t0;

	g_last_frame_us = (uint32_t)(*frame_us_out > 0xFFFFFFFFULL ?
		0xFFFFFFFFU : *frame_us_out);
	g_last_render_us = (uint32_t)(*render_us_out > 0xFFFFFFFFULL ?
		0xFFFFFFFFU : *render_us_out);
	g_last_decode_us = (uint32_t)(ds_out->decode_us > 0xFFFFFFFFULL ?
		0xFFFFFFFFU : ds_out->decode_us);
	g_last_dstats = *ds_out;

	cap_update(st, *frame_us_out, *render_us_out,
		ds_out->decode_us, ds_out);
	(void)t3;
}

static int
edge(uint32_t cur, uint32_t *prev, uint32_t bit)
{
	int e = (cur & bit) && !(*prev & bit);
	if (e)
		*prev |= bit;
	else if (!(cur & bit))
		*prev &= ~bit;
	return e;
}

static void
lab_loop(void)
{
	cont_state_t *pad = NULL;
	maple_device_t *dev;
	uint32_t prev_buttons = 0;
	int prev_ltrig = 0, prev_rtrig = 0;
	int prev_dpad_dir = 0;
	uint64_t prev_time, now;
	uint64_t dpad_next = 0;
	int st = ST_CAMERA;
	int i;

	lab_model_init_all();
	if (lab_pvr_init() < 0)
		return;

	for (i = 0; i < lab_num_models; i++) {
		const lab_model_asset_t *a = &lab_models[i];
		float ex, ey, ez, m;
		g_center[i][0] = (a->bbox_min[0] + a->bbox_max[0]) * 0.5f;
		g_center[i][1] = (a->bbox_min[1] + a->bbox_max[1]) * 0.5f;
		g_center[i][2] = (a->bbox_min[2] + a->bbox_max[2]) * 0.5f;
		ex = a->bbox_max[0] - a->bbox_min[0];
		ey = a->bbox_max[1] - a->bbox_min[1];
		ez = a->bbox_max[2] - a->bbox_min[2];
		m = ex > ey ? ex : ey;
		if (ez > m) m = ez;
		if (m < 1.0f) m = 1.0f;
		g_fit_scale[i] = 80.0f / m;
	}

	for (i = 0; i < ST_COUNT; i++) {
		cfg_defaults(i, &g_cfg[i]);
		cfg_clamp(&g_cfg[i]);
		g_sel_item[i] = 0;
		memset(&g_cap[i], 0, sizeof(g_cap[i]));
		g_cap_active[i] = 0;
		g_cap_warmup[i] = 0;
		memset(&g_cap_cfg[i], 0, sizeof(g_cap_cfg[i]));
	}
	lab_model_set_cache_slots(g_cfg[ST_MODELS].cache_slots);

	dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
	prev_time = timer_us_gettime64();

	while (!g_exit_requested) {
		lab_cfg_t *c = &g_cfg[st];
		uint32_t buttons = 0;
		int ltrig = 0, rtrig = 0;
		int16_t joyx = 0, joyy = 0;
		uint64_t frame_us = 0, render_us = 0;
		lab_decode_stats_t ds;
		float dt;

		now = timer_us_gettime64();
		dt = (float)(now - prev_time) / 1000000.0f;
		if (dt > 0.1f)
			dt = 0.1f;
		prev_time = now;

		if (!dev)
			dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
		if (dev) {
			pad = (cont_state_t *)maple_dev_status(dev);
			if (pad) {
				buttons = pad->buttons;
				ltrig = pad->ltrig;
				rtrig = pad->rtrig;
				joyx = (int16_t)pad->joyx;
				joyy = (int16_t)pad->joyy;
			}
		}
		(void)joyx; (void)joyy;

		if (!pad) {
			buttons = 0;
			ltrig = rtrig = 0;
			joyx = joyy = 0;
		}

		/* global exit combo: both triggers + Start */
		if ((buttons & CONT_START) && ltrig > 180 && rtrig > 180) {
			g_exit_requested = 1;
			break;
		}
		if (edge(buttons, &prev_buttons, CONT_START)) {
			st = (st + 1) % ST_COUNT;
			c = &g_cfg[st];
			prev_buttons = buttons;
			prev_ltrig = ltrig;
			prev_rtrig = rtrig;
			continue;
		}

		/* edge helper above consumes prev_buttons only for queried bit;
		 * for other buttons we update prev_buttons at the end to keep
		 * edges clean, so query them manually. */
		if (st == ST_CAMERA) {
			if (joyx > 20 || joyx < -20)
				c->yaw += (float)joyx / 128.0f * 120.0f * dt;
			if (joyy > 20 || joyy < -20)
				c->pitch -= (float)joyy / 128.0f * 70.0f * dt;
			if (ltrig > 32 && rtrig <= 32)
				c->zoom += (float)(ltrig - 32) / 223.0f * 1.5f * dt;
			if (rtrig > 32 && ltrig <= 32)
				c->zoom -= (float)(rtrig - 32) / 223.0f * 1.5f * dt;
			if (edge(buttons, &prev_buttons, CONT_DPAD_LEFT))
				cfg_adjust(c, IT_MODEL, -1);
			if (edge(buttons, &prev_buttons, CONT_DPAD_RIGHT))
				cfg_adjust(c, IT_MODEL, 1);
			if (edge(buttons, &prev_buttons, CONT_DPAD_UP))
				cfg_adjust(c, IT_GROUP, -1);
			if (edge(buttons, &prev_buttons, CONT_DPAD_DOWN))
				cfg_adjust(c, IT_GROUP, 1);
			if (edge(buttons, &prev_buttons, CONT_A))
				cfg_adjust(c, IT_METHOD, 1);
			if (edge(buttons, &prev_buttons, CONT_B))
				cfg_adjust(c, IT_SOURCE, 1);
			if (edge(buttons, &prev_buttons, CONT_X))
				c->flags ^= LAB_F_GLOW;
			if (edge(buttons, &prev_buttons, CONT_Y))
				c->flags ^= LAB_F_TEXTURES;
		} else {
			int ni = 0;
			const int *items = state_items(st, &ni);
			int dir = 0;
			uint32_t dp = buttons & (CONT_DPAD_UP | CONT_DPAD_DOWN |
				CONT_DPAD_LEFT | CONT_DPAD_RIGHT);
			int ndir = 0;

			if (dp & CONT_DPAD_UP) ndir = 1;
			else if (dp & CONT_DPAD_DOWN) ndir = 2;
			else if (dp & CONT_DPAD_LEFT) ndir = 3;
			else if (dp & CONT_DPAD_RIGHT) ndir = 4;

			if (ndir != prev_dpad_dir) {
				prev_dpad_dir = ndir;
				if (ndir)
					dpad_next = now + 300000;
				if (ndir == 1 || ndir == 2) {
					if (ni) {
						g_sel_item[st] += (ndir == 2) ? 1 : -1;
						g_sel_item[st] =
							(g_sel_item[st] + ni) % ni;
					}
				} else if (ndir == 3) {
					dir = -1;
				} else if (ndir == 4) {
					dir = 1;
				}
			} else if (ndir && now >= dpad_next) {
				dpad_next = now + 110000;
				if (ndir == 3)
					dir = -1;
				else if (ndir == 4)
					dir = 1;
				/* vertical hold does not auto-repeat selection:
				 * slower is friendlier on DC pad */
			}
			if (dir && items && ni)
				cfg_adjust(c, items[g_sel_item[st] % ni], dir);

			if (edge(buttons, &prev_buttons, CONT_A)) {
				if (g_cap_active[st])
					g_cap_active[st] = 0;
				else
					cap_start(st, c);
			}
			if (edge(buttons, &prev_buttons, CONT_B))
				cap_reset(st);
			if (edge(buttons, &prev_buttons, CONT_X))
				c->flags ^= LAB_F_GLOW;
			if (edge(buttons, &prev_buttons, CONT_Y))
				cfg_adjust(c, IT_METHOD, 1);
			/* triggers as prev/next model on edges */
			{
				int le = ltrig > 128 && prev_ltrig <= 128;
				int re = rtrig > 128 && prev_rtrig <= 128;
				if (le)
					cfg_adjust(c, IT_MODEL, -1);
				if (re)
					cfg_adjust(c, IT_MODEL, 1);
			}
		}
		prev_ltrig = ltrig;
		prev_rtrig = rtrig;
		prev_buttons = buttons; /* all edges consumed for this frame */

		cfg_clamp(c);
		run_frame(st, c, &frame_us, &render_us, &ds);
	}
	lab_pvr_shutdown();
}

static unsigned char g_render_stack[64 * 1024] __attribute__((aligned(32)));

static void
lab_setup_fpu(void)
{
	unsigned int fpscr = __builtin_sh_get_fpscr();
	fpscr |= (1U << 18);	/* DN: flush denormals */
	fpscr &= ~(1U << 19);	/* PR=0 single precision (FTRV requirement) */
	fpscr &= ~(1U << 20);	/* SZ=0 */
	fpscr &= ~0x0001FC7CU;
	__builtin_sh_set_fpscr(fpscr);
}

static void *
lab_thread_main(void *arg)
{
	(void)arg;
	lab_setup_fpu();
	lab_loop();
	return NULL;
}

int
main(int argc, char **argv)
{
	kthread_attr_t attr;
	kthread_t *th;

	(void)argc;
	(void)argv;
	memset(&attr, 0, sizeof(attr));
	attr.create_detached = 0;
	attr.stack_size = sizeof(g_render_stack);
	attr.stack_ptr = g_render_stack;
	attr.prio = PRIO_DEFAULT;
	attr.label = "pvrlab";
	th = thd_create_ex(&attr, lab_thread_main, NULL);
	if (!th)
		return -1;
	thd_join(th, NULL);
	return 0;
}
