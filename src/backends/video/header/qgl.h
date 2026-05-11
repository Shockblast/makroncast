#ifndef GFX_GL_LOCAL_H
#define GFX_GL_LOCAL_H

/*
 * GFX Bridge - OpenGL Dispatcher and Stubs
 * This file centralizes OpenGL header inclusion and provides stubs for
 * missing functions across different platforms (PC vs Dreamcast).
 */

#ifdef DC_GLDC
	// --- DREAMCAST (GLdc) ---
	#include <GL/gl.h>
	#include <GL/glext.h>
	#include <GL/glkos.h>

	// Missing constants for GLdc that Quake II expects
	#ifndef GL_COMBINE
	#define GL_COMBINE                        0x8570
	#endif
	#ifndef GL_RGB_SCALE
	#define GL_RGB_SCALE                      0x8573
	#endif
	#ifndef GL_POINT_SMOOTH
	#define GL_POINT_SMOOTH                   0x0B10
	#endif
	#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
	#define GL_TEXTURE_MAX_ANISOTROPY_EXT     0x84FE
	#endif
	#ifndef GL_GENERATE_MIPMAP
	#define GL_GENERATE_MIPMAP                0x8191
	#endif

	// Stubs for functions not present in GLdc but called by the engine
	#define glPolygonMode(f,m)                ((void)0)
	#define glAlphaFunc(f,r)                  ((void)0)
	#define glPixelStorei(p,v)                ((void)0)
	#define glPointSize(s)                    ((void)0)
	#define glHint(t,m)                       ((void)0)
	#define glPointParameterf(p,v)            ((void)0)
	#define glPointParameterfv(p,v)           ((void)0)
	#define glClearStencil(v)                 ((void)0)
	#define glStencilMask(m)                  ((void)0)

#else
	// --- PC (Linux/Standard GL) ---
	#define GL_GLEXT_PROTOTYPES
	#include <GL/gl.h>
	#include <GL/glext.h>

	// PC Stubs for common missing extensions or paletted texture functions
	#ifndef GL_SHARED_TEXTURE_PALETTE_EXT
	#define GL_SHARED_TEXTURE_PALETTE_EXT     0x8033
	#endif
	
	// Only stub if not provided by a modern GL loader
	#ifndef glColorTableEXT
	#define glColorTableEXT(...)              ((void)0)
	#endif
#endif

#endif // GFX_GL_LOCAL_H
