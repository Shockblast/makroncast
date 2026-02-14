#include "header/local.h"
#include <GL/glkos.h>
#include <dc/video.h>

/*
 * Swaps the buffers and shows the next frame.
 */
void RI_EndFrame(void)
{
	R_ApplyGLBuffer();  // Draw buffered 2D text
	glKosSwapBuffers();
}

/*
 * Returns the address of a GL function.
 * GLdc is static, so we don't use dynamic loading.
 */
void *RI_GetProcAddress(const char* proc)
{
	return NULL;
}

/*
 * Returns whether the vsync is enabled.
 */
qboolean RI_IsVSyncActive(void)
{
	return true; // Assume active on Dreamcast
}

/*
 * Prepares the video mode.
 */
int RI_PrepareForWindow(void)
{
	// Return a dummy value that is not SDL_WINDOW_OPENGL
	return 1; 
}

/*
 * Enables or disables the vsync.
 */
void RI_SetVsync(void)
{
	// Normally handled by pvr/vid on Dreamcast
}

/*
 * Updates the gamma ramp.
 */
void RI_UpdateGamma(void)
{
	// Implement using KOS vid_set_gamma if needed, 
	// or rely on internal lookup table.
}

/*
 * Initializes the OpenGL context.
 */
int RI_InitContext(void* win)
{
	static qboolean initialised = false;
	
	if (!initialised)
	{
		GLdcConfig config;
		glKosInitConfig(&config);
		config.internal_palette_format = GL_RGBA8;
		glKosInitEx(&config);
		initialised = true;
	}
	
	// Check if it's really working
	const char* glver = (const char *)glGetString(GL_VERSION);
	Com_Printf("GL_VERSION: %s\n", glver);
	
	// Set some defaults
	gl_config.major_version = 1;
	gl_config.minor_version = 2; // GLdc target
	
	return true;
}

/*
 * Fills the actual size of the drawable into width and height.
 */
void RI_GetDrawableSize(int* width, int* height)
{
	// Use 'vid' (renderer's copy) instead of 'viddef' (video system's copy)
	// The renderer uses 'vid' in R_SetupGL and other functions
	extern viddef_t vid;
	
	*width = vid.width > 0 ? vid.width : 640;
	*height = vid.height > 0 ? vid.height : 480;
}

/*
 * Shuts the GL context down.
 */
static GLuint tex_map[4096];
static int tex_map_count = 0; // Track how many textures we've allocated

GLuint GL_TextureID(int q2_id)
{
    if (q2_id <= 0) return 0;
    if (q2_id >= 4096) {
        Com_Printf("GL_TextureID: WARNING q2_id %d >= 4096\n", q2_id);
        return 0;
    }
    
    if (tex_map[q2_id] == 0)
    {
        (glGenTextures)(1, &tex_map[q2_id]);
        tex_map_count++;
        if (tex_map_count % 50 == 0) {
            Com_Printf("GL_TextureID: Allocated %d textures (q2_id=%d -> gl_id=%u)\n", 
                       tex_map_count, q2_id, tex_map[q2_id]);
        }
    }
    return tex_map[q2_id];
}

void GL_DeleteTextures(GLsizei n, const GLuint *q2_ids)
{
    for (int i = 0; i < n; i++)
    {
        GLuint q2_id = q2_ids[i];
        if (q2_id > 0 && q2_id < 4096 && tex_map[q2_id] != 0)
        {
            (glDeleteTextures)(1, &tex_map[q2_id]);
            tex_map[q2_id] = 0;
            tex_map_count--;
        }
    }
}
void RI_ShutdownContext(void)
{
    // Optionally delete textures in tex_map if needed, 
    // though glKosShutdown usually handles PVR reset.
    Mem_Zero(tex_map, sizeof(tex_map));
    glKosShutdown();
}

/*
 * Returns the framework version.
 */
int RI_GetFrameworkVersion(void)
{
	return 1; // Native Dreamcast
}
