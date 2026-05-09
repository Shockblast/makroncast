#include "../header/local.h"
#include <SDL2/SDL.h>

qboolean frame_active = false;

extern void GLimp_EndFrame(void);

void RI_PlatformBeginFrame(void)
{
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	frame_active = true;
}

void RI_EndRegistration(void)
{
}

/*
 * Swaps the buffers and shows the next frame.
 */
void RI_EndFrame(void)
{
	extern void R_SetGL2D(void);
	extern void RI_GetDrawableSize(int *width, int *height);
	int win_w, win_h;

	// DEBUG: Verify if this specific function is called!
	Com_DPrintf("MAKRONCAST: Executing PC gl1_backend RI_EndFrame!\n");

	R_SetGL2D();       // Reset to 2D ortho mode with correct viddef dimensions
	R_ApplyGLBuffer(); // Ensure all 2D/UI elements are drawn before swapping

	// ==========================================
	// MAKRONCAST RETRO UPSCALING (PC ONLY)
	// ==========================================
	// The game has rendered 3D and UI to the bottom-left corner at viddef.width/height.
	// We capture it and stretch it to the physical window (Letterboxed/Pillarboxed).
	
	extern SDL_Window* window;
	if (window)
		SDL_GL_GetDrawableSize(window, &win_w, &win_h);
	else {
		win_w = viddef.width;
		win_h = viddef.height;
	}

	// We use a massive hardcoded ID so we never collide with Q2's loaded textures
	// even if the engine purges and reloads textures during map changes.
	extern qboolean retro_tex_init;
	
	extern void glActiveTexture(GLenum texture);
	extern void glClientActiveTexture(GLenum texture);
	glActiveTexture(GL_TEXTURE0);
	glClientActiveTexture(GL_TEXTURE0);

	R_Bind(999999);

	if (!retro_tex_init) {
		// 1024x1024 is plenty for retro resolutions and saves VRAM
		// Initialize with black to avoid white flash on first frame
		byte *black = (byte *)Z_TagMalloc(1024 * 1024 * 3, TAG_RENDERER);
		if (black) {
			memset(black, 0, 1024 * 1024 * 3);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1024, 1024, 0, GL_RGB, GL_UNSIGNED_BYTE, black);
			Z_Free(black);
		} else {
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1024, 1024, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
		}
		
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		retro_tex_init = true;
	}

	glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, viddef.width, viddef.height);

	// Setup full window viewport and clear it
	glViewport(0, 0, win_w, win_h);
	
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); // FORCE COLOR WRITES!
	glDisable(GL_SCISSOR_TEST); // DISABLE SCISSOR BEFORE CLEARING!

	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	glOrtho(-1, 1, -1, 1, -1, 1);
	glMatrixMode(GL_MODELVIEW);
	glLoadIdentity();

	glEnable(GL_TEXTURE_2D);
	
	float target_aspect = (float)viddef.width / (float)viddef.height;
	float win_aspect = (float)win_w / (float)win_h;
	float scale_x = 1.0f, scale_y = 1.0f;
	
	if (win_aspect > target_aspect) {
		scale_x = target_aspect / win_aspect; // Pillarbox
	} else {
		scale_y = win_aspect / target_aspect; // Letterbox
	}

	float su = (float)viddef.width / 1024.0f;
	float tv = (float)viddef.height / 1024.0f;

	glBegin(GL_QUADS);
	glTexCoord2f(0,  0);  glVertex2f(-scale_x, -scale_y);
	glTexCoord2f(su, 0);  glVertex2f( scale_x, -scale_y);
	glTexCoord2f(su, tv); glVertex2f( scale_x,  scale_y);
	glTexCoord2f(0,  tv); glVertex2f(-scale_x,  scale_y);
	glEnd();
	// ==========================================

	GLimp_EndFrame();
	frame_active = false;
}

/*
 * Returns the address of a GL function.
 */
void *RI_GetProcAddress(const char* proc)
{
	return SDL_GL_GetProcAddress(proc); 
}

/*
 * Returns whether the vsync is enabled.
 */
qboolean RI_IsVSyncActive(void)
{
	return true;
}

/*
 * Prepares the video mode.
 */
int RI_PrepareForWindow(void)
{
	return SDL_WINDOW_OPENGL; 
}

/*
 * Enables or disables the vsync.
 */
void RI_SetVsync(void)
{
	SDL_GL_SetSwapInterval(1);
}

/*
 * Initializes the OpenGL context.
 */
static SDL_GLContext gl_ctx = NULL;

int RI_InitContext(void* win)
{
	if (!win) return false;

	if (gl_ctx) {
		SDL_GL_DeleteContext(gl_ctx);
		gl_ctx = NULL;
	}

	gl_ctx = SDL_GL_CreateContext((SDL_Window*)win);

	if (!gl_ctx) {
		Com_Printf("RI_InitContext: SDL_GL_CreateContext failed: %s\n", SDL_GetError());
		return false;
	}

	SDL_GL_MakeCurrent((SDL_Window*)win, gl_ctx);

	Com_Printf("PC Native OpenGL context initialized via SDL2 window\n");
	
	gl_config.major_version = 1;
	gl_config.minor_version = 2;
	
	return true;
}

/*
 * Fills the actual size of the drawable into width and height.
 */
void RI_GetDrawableSize(int* width, int* height)
{
	extern int target_w, target_h;
	extern SDL_Window* window;
	
	int win_w = 640, win_h = 480;
	if (window) {
		SDL_GL_GetDrawableSize(window, &win_w, &win_h);
	}

	// MAKRONCAST: Dynamically calculate widescreen retro resolution!
	// If the user resizes the window, the engine asks for the size here.
	// We calculate the physical aspect ratio and adjust target_w to match it.
	if (target_h > 0 && win_h > 0) {
		float aspect = (float)win_w / (float)win_h;
		target_w = (int)(target_h * aspect); // Update global for RI_EndFrame
		
		*width = target_w;
		*height = target_h;
	} else {
		*width = 640;
		*height = 480;
	}
}

/*
 * Texture management for PC (Native GL)
 */


qboolean retro_tex_init = false;

void RI_ShutdownContext(void)
{
	retro_tex_init = false; // MAKRONCAST: Force recreation of retro scaling texture on restart
	qGL_ClearTextureMap();

	if (gl_ctx) {
		SDL_GL_DeleteContext(gl_ctx);
		gl_ctx = NULL;
	}
}

int RI_GetFrameworkVersion(void)
{
	return 2; // SDL2
}

/*
 * Checks if a specific OpenGL extension is supported.
 */
static qboolean GL_CheckExtension(const char *ext)
{
	if (!gl_config.extensions_string || !ext)
		return false;

	return (strstr(gl_config.extensions_string, ext) != NULL);
}

void Arch_InitConfig(void)
{
	Com_Printf("\n\nConfiguring for PC (Native OpenGL):\n");

	/* Point parameters */
	gl_config.pointparameters = GL_CheckExtension("GL_ARB_point_parameters");
	Com_Printf(" - Point parameters: %s\n", gl_config.pointparameters ? "Enabled" : "Disabled");

	/* Paletted texture - Usually disabled on modern PC */
	gl_config.palettedtexture = GL_CheckExtension("GL_EXT_paletted_texture") || GL_CheckExtension("GL_EXT_shared_texture_palette");
	Com_Printf(" - Paletted texture: %s\n", gl_config.palettedtexture ? "Enabled" : "Disabled");

	/* Anisotropic */
	gl_config.anisotropic = GL_CheckExtension("GL_EXT_texture_filter_anisotropic");
	if (gl_config.anisotropic)
	{
		glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &gl_config.max_anisotropy);
	}

	Com_Printf(" - Anisotropic: %s\n", gl_config.anisotropic ? "Enabled" : "Disabled");

	/* Non power of two textures */
	gl_config.npottextures = GL_CheckExtension("GL_ARB_texture_non_power_of_two");
	Com_Printf(" - Non power of two textures: %s\n", gl_config.npottextures ? "Okay" : "Fallback");

	/* Multitexturing - Standard in OpenGL 1.3+ */
	gl_config.multitexture = gl1_multitexture->value ? true : false;
	Com_Printf(" - Multitexturing: %s\n", gl_config.multitexture ? "Okay" : "Disabled");

	/* Lightmap copies - Not needed on PC but kept for engine state parity */
	gl_config.lightmapcopies = (gl_config.multitexture && gl1_lightmapcopies->value) ? true : false;
	
	/* Discard framebuffer - Only for tile-based mobile/embedded GPUs */
	Com_Printf(" - Discard framebuffer: Disabled\n");
}
