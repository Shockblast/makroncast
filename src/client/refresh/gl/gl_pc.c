#include "header/local.h"
#include "raylib.h"

qboolean frame_active = false;

extern void GLimp_EndFrame(void);

void RI_PlatformBeginFrame(void)
{
	if (!frame_active) {
		BeginDrawing();
		frame_active = true;
	}
}

/*
 * Swaps the buffers and shows the next frame.
 */
void RI_EndFrame(void)
{
	EndDrawing();
	GLimp_EndFrame();
	frame_active = false;
}

/*
 * Returns the address of a GL function.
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
	return true;
}

/*
 * Prepares the video mode.
 */
int RI_PrepareForWindow(void)
{
	return 1; 
}

/*
 * Enables or disables the vsync.
 */
void RI_SetVsync(void)
{
}

/*
 * Initializes the OpenGL context.
 */
int RI_InitContext(void* win)
{
	Com_Printf("PC Native OpenGL context initialized via Raylib window\n");
	
	gl_config.major_version = 1;
	gl_config.minor_version = 2;
	
	return true;
}

/*
 * Fills the actual size of the drawable into width and height.
 */
void RI_GetDrawableSize(int* width, int* height)
{
	extern viddef_t vid;
	*width = vid.width;
	*height = vid.height;
}

/*
 * Texture management for PC (Native GL)
 */
static GLuint tex_map[MAX_GLTEXTURES];
static int tex_map_count = 0;

GLuint qGL_TextureID(int q2id)
{
	if (q2id >= 0 && q2id < MAX_GLTEXTURES)
	{
		if (tex_map[q2id] == 0)
		{
			glGenTextures(1, &tex_map[q2id]);
			tex_map_count++;
		}
		return tex_map[q2id];
	}
	return 0;
}

void qGL_DeleteTextures(GLsizei n, const GLuint *q2_ids)
{
	for (int i = 0; i < (int)n; i++)
	{
		int q2id = (int)q2_ids[i];
		if (q2id >= 0 && q2id < MAX_GLTEXTURES)
		{
			if (tex_map[q2id] != 0)
			{
				glDeleteTextures(1, &tex_map[q2id]);
				tex_map[q2id] = 0;
				tex_map_count--;
			}
		}
	}
}

void RI_ShutdownContext(void)
{
	Com_Printf("RI_ShutdownContext: Cleaning up %d textures\n", tex_map_count);
	for (int i = 0; i < MAX_GLTEXTURES; i++)
	{
		if (tex_map[i] != 0)
		{
			glDeleteTextures(1, &tex_map[i]);
			tex_map[i] = 0;
		}
	}
	tex_map_count = 0;
}

int RI_GetFrameworkVersion(void)
{
	return 1;
}
