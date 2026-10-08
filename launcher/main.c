/*
   Makroncast Loader
   Simple Boot Menu to select between GLdc (fallback) and native PVR renderers.
*/

#include <kos.h>
#include <kos/irq.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <dirent.h>
#include <fcntl.h>

extern uint8_t romdisk[];
KOS_INIT_FLAGS(INIT_DEFAULT | INIT_MALLOCSTATS);

// Paths to game binaries on the CD
#define BINARY_GLDC "/cd/makroncast_dc_gldc_debug.bin"
#define BINARY_PVR  "/cd/makroncast_dc_pvr_debug.bin"

/* Boot-stage markers drawn straight to VRAM (bfont needs no serial and no
 * filesystem). If the screen freezes, the last visible stage tells exactly
 * how far boot got: S1 = video up, S2 = menu loop alive, S3..S6 = game load
 * progress. Anything before S1 = died in KOS/arch init or exec transfer.
 * The last stage is remembered and redrawn every frame because draw_menu()
 * clears the whole screen on selection changes. */
static char last_stage[32] = "S0 entry";

static void draw_stage(const char *msg)
{
	int i;
	for (i = 0; i < 31 && msg[i]; i++)
		last_stage[i] = msg[i];
	last_stage[i] = '\0';
	bfont_draw_str_vram_fmt(20, 360, 1, "stage: %-28s", last_stage);
}

/* Unhandled-exception trap: draw PC/event/regs on screen and halt, so a
 * crash on real HW (no serial cable) stays visible for a photo instead of
 * a black screen or a reboot that wipes the evidence. Registered first
 * thing in main(), before video init (a pre-video crash still shows
 * nothing, which itself tells the crash is in KOS/arch init). */
static void boot_exception_trap(irq_t code, irq_context_t *ctx, void *data)
{
	(void)data;

	vid_clear(60, 0, 0);
	bfont_draw_str_vram_fmt(20, 50, 1, "EXCEPTION TRAP - photo this screen");
	bfont_draw_str_vram_fmt(20, 80, 1, "EVT %04x PC %08lx",
		(unsigned)code, (unsigned long)ctx->pc);
	bfont_draw_str_vram_fmt(20, 100, 1, "PR %08lx SR %08lx",
		(unsigned long)ctx->pr, (unsigned long)ctx->sr);
	bfont_draw_str_vram_fmt(20, 120, 1, "R0 %08lx R1 %08lx",
		(unsigned long)ctx->r[0], (unsigned long)ctx->r[1]);
	bfont_draw_str_vram_fmt(20, 140, 1, "R4 %08lx SP %08lx",
		(unsigned long)ctx->r[4], (unsigned long)ctx->r[15]);
	bfont_draw_str_vram_fmt(20, 180, 1, "Halted. Reset console to retry.");

	for (;;) {
		/* spin: keep VRAM intact for inspection */
	}
}

// Helper to load and execute a binary
void launch_game(const char *path) {
	file_t f;
	void *ptr;
	ssize_t size;

	printf("Loading %s...\n", path);
	draw_stage("S3 opening binary...");
	f = fs_open(path, O_RDONLY);
	if(f == FILEHND_INVALID) {
		printf("Error: Could not open %s\n", path);
		draw_stage("S3 FAIL: open");
		return;
	}

	size = fs_total(f);
	printf("Binary size: %d bytes\n", (int)size);
	draw_stage("S4 size ok, malloc...");

	ptr = (malloc)(size);
	if(!ptr) {
		printf("Error: Could not allocate memory for binary\n");
		draw_stage("S4 FAIL: malloc");
		fs_close(f);
		return;
	}

	draw_stage("S5 malloc ok, reading...");
	if(fs_read(f, ptr, size) != size) {
		printf("Error: Read failed\n");
		draw_stage("S5 FAIL: read");
		(free)(ptr);
		fs_close(f);
		return;
	}

	fs_close(f);
	
	printf("Executing binary at %p...\n", ptr);
	draw_stage("S6 executing...");
	arch_exec(ptr, size);
}

/* Filesystem survey: shows which roots are visible from this binary and
 * whether each game binary is reachable at disc-root or quake2/ subdir.
 * Answers empirically: does /cd exist here? is /sd visible (needs driver)?
 * R = found at root, Q = found under quake2/, - = missing. Static content:
 * call once at startup and after every draw_menu() (which clears screen). */
static void draw_survey(void)
{
	static const char *roots[] = { "/cd", "/sd", "/pc", "/rd" };
	static const char *bins[] = {
		"makroncast_dc_gldc_debug.bin",
		"makroncast_dc_pvr_debug.bin"
	};
	int y = 200, ri;
	char line[64];

	bfont_draw_str_vram_fmt(20, y, 1, "-- fs survey --");
	y += 20;

	for (ri = 0; ri < 4; ri++) {
		DIR *d = opendir(roots[ri]);
		int n = 0;
		char tag_g = '-', tag_p = '-';
		file_t f;
		char p[80], q[80];

		if (!d) {
			bfont_draw_str_vram_fmt(20, y, 1, "%-4s: none", roots[ri]);
			y += 20;
			continue;
		}
		while (readdir(d) && n < 200)
			n++;
		closedir(d);

		/* probe both candidate layouts: root and quake2/ subdir */
		snprintf(p, sizeof(p), "%s/%s", roots[ri], bins[0]);
		snprintf(q, sizeof(q), "%s/quake2/%s", roots[ri], bins[0]);
		f = fs_open(p, O_RDONLY);
		if (f != FILEHND_INVALID) {
			tag_g = 'R';
			fs_close(f);
		} else {
			f = fs_open(q, O_RDONLY);
			if (f != FILEHND_INVALID) {
				tag_g = 'Q';
				fs_close(f);
			}
		}
		snprintf(p, sizeof(p), "%s/%s", roots[ri], bins[1]);
		snprintf(q, sizeof(q), "%s/quake2/%s", roots[ri], bins[1]);
		f = fs_open(p, O_RDONLY);
		if (f != FILEHND_INVALID) {
			tag_p = 'R';
			fs_close(f);
		} else {
			f = fs_open(q, O_RDONLY);
			if (f != FILEHND_INVALID) {
				tag_p = 'Q';
				fs_close(f);
			}
		}
		snprintf(line, sizeof(line), " g:%c p:%c", tag_g, tag_p);
		bfont_draw_str_vram_fmt(20, y, 1, "%-4s: %d files%s",
			roots[ri], n, line);
		y += 20;
	}
}

void draw_menu(int selected) {
	// Clear background (Dark Blue) to erase old cursor
	vid_clear(30, 30, 60);

	int y = 50;
	bfont_draw_str_vram_fmt(20, y, 1, "Makroncast Quake II Loader");
	bfont_draw_str_vram_fmt(20, y+=20, 1, "==========================");
	
	y += 40;

	// Option 0: Native PVR
	if(selected == 0)
		bfont_draw_str_vram_fmt(20, y, 1, "-> PVR Renderer     (Native)      ");
	else
		bfont_draw_str_vram_fmt(20, y, 1, "   PVR Renderer     (Native)      ");

	y += 30;

	// Option 1: GLdc (Fallback)
	if(selected == 1)
		bfont_draw_str_vram_fmt(20, y, 1, "-> GLdc Renderer    (Fallback)    ");
	else
		bfont_draw_str_vram_fmt(20, y, 1, "   GLdc Renderer    (Fallback)    ");

	y += 20;


	bfont_draw_str_vram_fmt(20, 400, 1, "D-Pad: Select | A/Start: Launch");
}

int main(int argc, char **argv) {
	/* Install crash trap FIRST so any later failure (video, maple,
	 * fs, malloc, exec handoff) freezes with diagnostics on screen
	 * instead of a black screen. No-ops until video is up. */
	irq_set_handler(EXC_UNHANDLED_EXC, boot_exception_trap, NULL);

	// Initialize Video
	vid_set_mode(DM_640x480, PM_RGB565);
	bfont_set_encoding(BFONT_CODE_ISO8859_1);
	draw_stage("S1 video ok");

	int selected = 0;
	int num_options = 2;
	uint32_t prev_buttons = 0;
	unsigned long tick = 0;

	// Draw initial frame (+ fs survey: which roots/bins are visible)
	draw_menu(selected);
	draw_survey();

	while(1) {
		/* Liveness tick: if this counter freezes, the main loop is
		 * hung (not just input-dead). If it runs but input never
		 * responds, maple polling is the suspect. The stage line is
		 * redrawn too because draw_menu() clears the screen. */
		bfont_draw_str_vram_fmt(20, 360, 1, "stage: %-28s", last_stage);
		bfont_draw_str_vram_fmt(20, 380, 1, "tick %lu", tick++);

		maple_device_t *cont = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);

		if(cont) {
			cont_state_t *st = (cont_state_t *)maple_dev_status(cont);
			if(st) {
				uint32_t buttons = st->buttons;
				uint32_t pressed = buttons & ~prev_buttons;
				prev_buttons = buttons;

				if(pressed & CONT_DPAD_UP) {
					selected--;
					if (selected < 0) selected = num_options - 1;
					draw_menu(selected);
					draw_survey();
				}

				if(pressed & CONT_DPAD_DOWN) {
					selected++;
					if (selected >= num_options) selected = 0;
					draw_menu(selected);
					draw_survey();
				}

				if(pressed & (CONT_A | CONT_START)) {
					if(selected == 0) {
						printf("Launching PVR...\n");
						launch_game("/cd/makroncast_dc_pvr_debug.bin");
					}
					if(selected == 1) {
						printf("Launching GLdc...\n");
						launch_game("/cd/makroncast_dc_gldc_debug.bin");
					}
				}
			}
		}
		
		thd_pass();
	}

	return 0;
}
