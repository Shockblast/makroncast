#define QGL_NO_STUBS
#include <kos.h>
#include "../../common/header/common.h"

#include "header/local.h"
#include <GL/gl.h>
#include <GL/glkos.h>
#include <dc/video.h>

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
	for (int i = 0; i < n; i++)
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

int RI_PrepareForWindow(void)
{
	return 0; // Success
}

int RI_InitContext(void* win)
{
	GLdcConfig config;
	glKosInitConfig(&config);

	config.texture_twiddle = GL_FALSE;           // Disabled to fix UV scrambling
	config.internal_palette_format = GL_RGBA8;  // Match engine data for consistency
	config.autosort_enabled = GL_FALSE; // We use standard GL depth sorting

	glKosInitEx(&config);

	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	return 1; // Success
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
	glKosShutdown();
}

#include <SDL2/SDL.h>
extern SDL_Window* window;

void RI_GetDrawableSize(int* width, int* height)
{
	if (window)
	{
		SDL_GL_GetDrawableSize(window, width, height);
	}
	else
	{
		*width = viddef.width;
		*height = viddef.height;
	}
}

void RI_SetVsync(void)
{
}

qboolean RI_IsVSyncActive(void)
{
	return true;
}

void RI_EndFrame(void)
{
	R_ApplyGLBuffer(); // Ensure all 2D/UI elements are drawn before swapping
	glKosSwapBuffers();
}

void RI_EndRegistration(void)
{
}

void RI_PlatformBeginFrame(void)
{
}

void *RI_GetProcAddress (const char* proc)
{
	return NULL;
}

int RI_GetFrameworkVersion()
{
	return 1;
}
