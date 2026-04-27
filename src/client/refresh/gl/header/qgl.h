#ifndef QGL_H
#define QGL_H

/*
 * Standard OpenGL headers for Makroncast.
 * This file acts as a dispatcher to use native OpenGL on all platforms.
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
    #ifndef GL_STUBS_DEFINED
    #define glPolygonMode(f,m)                ((void)0)
    #define glAlphaFunc(f,r)                  ((void)0)
    #define glPixelStorei(p,v)                ((void)0)
    #define glPointSize(s)                    ((void)0)
    #define glHint(t,m)                       ((void)0)
    #define glPointParameterf(p,v)            ((void)0)
    #define glPointParameterfv(p,v)           ((void)0)
    #define glClearStencil(v)                 ((void)0)
    #define glStencilMask(m)                  ((void)0)
    #define glColorTableEXT(...)              ((void)0)
    #define glTexEnvi(t,p,v)                  ((void)0)
    #define GL_STUBS_DEFINED
    #endif

    // Map Engine Inits to GLdc
    #ifndef GL_INIT_STUBS
    #define GL_Init()                         glKosInit()
    #define GL_Shutdown()                     glKosShutdown()
    #define GL_INIT_STUBS
    #endif

#else
    // --- PC (Linux/Standard GL) ---
    #ifdef __APPLE__
        #include <OpenGL/gl.h>
    #else
        #include <GL/gl.h>
    #endif
    
    #include <GL/glext.h>

    // PC Stubs for common missing extensions or paletted texture functions
    #ifndef GL_STUBS_DEFINED
    #define glColorTableEXT(...)              ((void)0)
    #define glPointParameterf(p,v)            ((void)0)
    #define glPointParameterfv(p,v)           ((void)0)
    #ifndef GL_SHARED_TEXTURE_PALETTE_EXT
    #define GL_SHARED_TEXTURE_PALETTE_EXT     0x8033
    #endif
    #define GL_STUBS_DEFINED
    #endif

    #ifndef GL_INIT_STUBS
    #define GL_Init()                         ((void)0)
    #define GL_Shutdown()                     ((void)0)
    #define GL_INIT_STUBS
    #endif
#endif

// Prototypes for the hardware-specific texture bridge
unsigned int qGL_TextureID(int q2id);
void qGL_DeleteTextures(GLsizei n, const GLuint *q2_ids);

#endif // QGL_H
