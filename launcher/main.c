/*
   Makroncast Loader
   Simple Boot Menu to select between Software and OpenGL renderers.
*/

#include <kos.h>
#include <stdlib.h>

extern uint8 romdisk[];
KOS_INIT_FLAGS(INIT_DEFAULT | INIT_MALLOCSTATS);

// Paths to game binaries on the CD
#define BINARY_SOFT "/cd/makroncast_dc_soft.bin"
#define BINARY_GL   "/cd/makroncast_dc_gl.bin"

// Helper to load and execute a binary
void launch_game(const char *path) {
	file_t f;
	void *ptr;
	ssize_t size;

	printf("Loading %s...\n", path);
	f = fs_open(path, O_RDONLY);
	if(f == FILEHND_INVALID) {
		printf("Error: Could not open %s\n", path);
		return;
	}

	size = fs_total(f);
	printf("Binary size: %d bytes\n", (int)size);

	ptr = (malloc)(size);
	if(!ptr) {
		printf("Error: Could not allocate memory for binary\n");
		fs_close(f);
		return;
	}

	if(fs_read(f, ptr, size) != size) {
		printf("Error: Read failed\n");
		(free)(ptr);
		fs_close(f);
		return;
	}

	fs_close(f);
	
	// Shutdown video to release PVR resources before the game starts
	vid_shutdown();

	printf("Executing binary at %p...\n", ptr);
	arch_exec(ptr, size);
}

void draw_menu(int selected) {
	// Clear background (Dark Blue) to erase old cursor
	vid_clear(30, 30, 60);

	int y = 50;
	bfont_draw_str_vram_fmt(20, y, 1, "Makroncast Quake II Loader");
	bfont_draw_str_vram_fmt(20, y+=20, 1, "==========================");
	
	y += 40;

	// Option 0: OpenGL (Hardware)
	if(selected == 0)
		bfont_draw_str_vram_fmt(20, y, 1, "-> OpenGL Renderer   (Hardware)    ");
	else
		bfont_draw_str_vram_fmt(20, y, 1, "   OpenGL Renderer   (Hardware)    ");

	y += 30;

	// Option 1: Software
	if(selected == 1)
		bfont_draw_str_vram_fmt(20, y, 1, "-> Software Renderer (Fallback)    ");
	else
		bfont_draw_str_vram_fmt(20, y, 1, "   Software Renderer (Fallback)    ");

	y += 20;


	bfont_draw_str_vram_fmt(20, 400, 1, "D-Pad: Select | A/Start: Launch");
}

int main(int argc, char **argv) {
	// Initialize Video
	vid_set_mode(DM_640x480, PM_RGB565);
	bfont_set_encoding(BFONT_CODE_ISO8859_1);

	int selected = 0;
	int num_options = 2;
	uint32_t prev_buttons = 0;

	// Draw initial frame
	draw_menu(selected);

	while(1) {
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
				}

				if(pressed & CONT_DPAD_DOWN) {
					selected++;
					if (selected >= num_options) selected = 0;
					draw_menu(selected);
				}

				if(pressed & (CONT_A | CONT_START)) {
					if(selected == 0) {
						printf("Launching OpenGL...\n");
						launch_game("/cd/makroncast_dc_gl.bin");
					}
					if(selected == 1) {
						printf("Launching Software...\n");
						launch_game("/cd/makroncast_dc_soft.bin");
					}
				}
			}
		}
		
		thd_pass();
	}

	return 0;
}
