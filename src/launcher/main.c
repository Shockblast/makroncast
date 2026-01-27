/*
   Makroncast Loader
   Simple Boot Menu to select between Software and OpenGL renderers.
*/

#include <kos.h>
#include <stdlib.h>

extern uint8 romdisk[];
KOS_INIT_FLAGS(INIT_DEFAULT | INIT_MALLOCSTATS);

// Paths to game binaries on the CD
#define BINARY_SOFT "/cd/makroncast_soft.bin"
#define BINARY_GL   "/cd/makroncast_gl.bin"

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

	ptr = malloc(size);
	if(!ptr) {
		printf("Error: Could not allocate memory for binary\n");
		fs_close(f);
		return;
	}

	if(fs_read(f, ptr, size) != size) {
		printf("Error: Read failed\n");
		free(ptr);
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

    int y = 40;
    bfont_draw_str_vram_fmt(20, y+=20, 1, "Makroncast Quake II Loader");
    bfont_draw_str_vram_fmt(20, y+=20, 1, "==========================");
    
    y += 40;
    
    // Option 0: Software
    if(selected == 0) 
        bfont_draw_str_vram_fmt(20, y, 1, "-> Software Renderer (Stable)      ");
    else              
        bfont_draw_str_vram_fmt(20, y, 1, "   Software Renderer (Stable)      ");
    
    y += 20;

    // Option 1: OpenGL
    if(selected == 1) 
        bfont_draw_str_vram_fmt(20, y, 1, "-> OpenGL Renderer   (Experimental)");
    else              
        bfont_draw_str_vram_fmt(20, y, 1, "   OpenGL Renderer   (Experimental)");

    y += 20;

    // Option 2: Exit
    if(selected == 2) 
        bfont_draw_str_vram_fmt(20, y, 1, "-> Exit to System    (BIOS)        ");
    else              
        bfont_draw_str_vram_fmt(20, y, 1, "   Exit to System    (BIOS)        ");
    
    bfont_draw_str_vram_fmt(20, 400, 1, "D-Pad: Select | A/Start: Launch");
}

int main(int argc, char **argv) {
    // Initialize Video
    vid_set_mode(DM_640x480, PM_RGB565);
    
    int selected = 0;
    int num_options = 3;
    int prev_buttons = 0;
    
    // Initial Draw
    draw_menu(selected);
    
    while(1) {
        MAPLE_FOREACH_BEGIN(MAPLE_FUNC_CONTROLLER, cont_state_t, st)
            int buttons = st->buttons;
            int pressed = buttons & ~prev_buttons; // Edge detection
            prev_buttons = buttons;

            // Navigation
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
            
            // Launch
            if(pressed & (CONT_A | CONT_START)) {
                if(selected == 0) launch_game(BINARY_SOFT);
                if(selected == 1) launch_game(BINARY_GL);
                if(selected == 2) arch_menu(); // Return to DC BIOS/Menu
            }
            
            // Legacy Shortcuts (Optional, kept for convenience)
            if(pressed & CONT_X) launch_game(BINARY_SOFT); // X for Soft
            if(pressed & CONT_Y) launch_game(BINARY_GL);   // Y for GL
            if(pressed & CONT_B) arch_menu();              // B for Exit
            
        MAPLE_FOREACH_END()
        
        vid_waitvbl();
    }
    
    return 0;
}
