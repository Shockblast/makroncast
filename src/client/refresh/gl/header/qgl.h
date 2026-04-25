#ifndef QGL_H
#define QGL_H

// Define GL types if not defined
#ifndef GLENUM_DEFINED
typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef unsigned int GLbitfield;
typedef signed char GLbyte;
typedef short GLshort;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLubyte;
typedef unsigned short GLushort;
typedef unsigned int GLuint;
typedef float GLfloat;
typedef float GLclampf;
typedef double GLdouble;
typedef double GLclampd;
typedef void GLvoid;
#define GLENUM_DEFINED
#endif

// Bridge headers
#include "raylib.h"
#include "rlgl.h"

// Constants
#define GL_FALSE                          0
#define GL_TRUE                           1

#define GL_TEXTURE_2D                     0x0DE1
#define GL_BLEND                          0x0BE2
#define GL_DEPTH_TEST                     0x0B71
#define GL_CULL_FACE                      0x0B44
#define GL_SCISSOR_TEST                   0x0C11
#define GL_STENCIL_TEST                   0x0B90
#define GL_ALPHA_TEST                     0x0BC0
#define GL_POINT_SMOOTH                   0x0B10
#define GL_MULTISAMPLE                    0x809D

#define GL_ONE                            1
#define GL_ZERO                           0
#define GL_SRC_ALPHA                      0x0302
#define GL_ONE_MINUS_SRC_ALPHA            0x0303
#define GL_SRC_COLOR                      0x0300
#define GL_ONE_MINUS_SRC_COLOR            0x0301
#define GL_DST_COLOR                      0x0306
#define GL_ONE_MINUS_DST_COLOR            0x0301
#define GL_DST_ALPHA                      0x0304
#define GL_ONE_MINUS_DST_ALPHA            0x0305

#define GL_FRONT                          0x0404
#define GL_BACK                           0x0405
#define GL_FRONT_AND_BACK                 0x0408

#define GL_NEVER                          0x0200
#define GL_LESS                           0x0201
#define GL_EQUAL                          0x0202
#define GL_LEQUAL                         0x0203
#define GL_GREATER                        0x0204
#define GL_NOTEQUAL                       0x0205
#define GL_GEQUAL                         0x0206
#define GL_ALWAYS                         0x0207

#define GL_KEEP                           0x1E00
#define GL_REPLACE                        0x1E01
#define GL_INVERT                         0x150A

#define GL_TRIANGLES                      0x0004
#define GL_TRIANGLE_STRIP                 0x0005
#define GL_TRIANGLE_FAN                   0x0006
#define GL_QUADS                          0x0007
#define GL_LINES                          0x0001
#define GL_LINE_STRIP                     0x0003
#define GL_POINTS                         0x0000

#define GL_UNSIGNED_BYTE                  0x1401
#define GL_UNSIGNED_SHORT                 0x1403
#define GL_UNSIGNED_INT                   0x1405
#define GL_FLOAT                          0x1406
#define GL_SHORT                          0x1402

#define GL_RGBA                           0x1908
#define GL_RGB                            0x1907
#define GL_LUMINANCE                      0x1909
#define GL_LUMINANCE_ALPHA                0x190A
#define GL_COLOR_INDEX                    0x1900
#define GL_COLOR_INDEX8_EXT               0x80E5
#define GL_RGBA8                          0x8058
#define GL_RGB8                           0x8051
#define GL_RGBA4                          0x8056
#define GL_RGB5_A1                        0x8057
#define GL_RGBA2                          0x8055
#define GL_RGB5                           0x8050
#define GL_RGB4                           0x804F
#define GL_R3_G3_B2                       0x2A10
#define GL_UNSIGNED_SHORT_4_4_4_4         0x8033
#define GL_UNSIGNED_SHORT_5_6_5           0x8363

#define GL_TEXTURE_MAG_FILTER             0x2800
#define GL_TEXTURE_MIN_FILTER             0x2801
#define GL_TEXTURE_WRAP_S                 0x2802
#define GL_TEXTURE_WRAP_T                 0x2803
#define GL_GENERATE_MIPMAP                0x8191
#define GL_TEXTURE_MAX_ANISOTROPY_EXT     0x84FE
#define GL_MODULATE                       0x2100
#define GL_COMBINE                        0x8570

#define GL_NEAREST                        0x2600
#define GL_LINEAR                         0x2601
#define GL_NEAREST_MIPMAP_NEAREST         0x2700
#define GL_LINEAR_MIPMAP_NEAREST          0x2701
#define GL_NEAREST_MIPMAP_LINEAR          0x2702
#define GL_LINEAR_MIPMAP_LINEAR           0x2703

#define GL_REPEAT                         0x2901
#define GL_CLAMP                          0x2900
#define GL_CLAMP_TO_EDGE                  0x812F

#define GL_TEXTURE0                       0x84C0
#define GL_TEXTURE1                       0x84C1
#define GL_UNPACK_ALIGNMENT               0x0CF5
#define GL_UNPACK_ROW_LENGTH              0x0CF2

#define GL_VENDOR                         0x1F00
#define GL_RENDERER                       0x1F01
#define GL_VERSION                        0x1F02
#define GL_EXTENSIONS                     0x1F03

#define GL_MODELVIEW                      RL_MODELVIEW
#define GL_PROJECTION                     RL_PROJECTION
#define GL_TEXTURE                        RL_TEXTURE
#define GL_MODELVIEW_MATRIX               0x0BA6

#define GL_COLOR_BUFFER_BIT               0x00004000
#define GL_DEPTH_BUFFER_BIT               0x00000100
#define GL_STENCIL_BUFFER_BIT             0x00000400

#define GL_SHARED_TEXTURE_PALETTE_EXT     0x81FB
#define GL_POLYGON_OFFSET_FILL            0x8037

#define GL_NICEST                         0x1102
#define GL_MULTISAMPLE_FILTER_HINT_NV     0x8534
#define GL_USED_TEXTURE_MEMORY_KOS        0x9000

// Prototypes for bridge functions
void rlgl_Enable(GLenum cap);
void rlgl_Disable(GLenum cap);
void rlgl_DepthMask(GLboolean mask);
void rlgl_DepthFunc(GLenum func);
void rlgl_BlendFunc(GLenum src, GLenum dst);
void rlglActiveTexture(GLenum texture);
void rlglSetTexture(GLuint id);
void rlglTextureParameters(GLenum target, GLint param, GLint value);
void rlglTexImage2D(GLenum target, GLint level, GLint internalFormat, 
                   GLsizei width, GLsizei height, GLint border, 
                   GLenum format, GLenum type, const void *pixels);
void rlglTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                      GLsizei width, GLsizei height, GLenum format, GLenum type,
                      const void *pixels);
void rlglVertexPointer(GLint size, GLenum type, GLsizei stride, const void *pointer);
void rlglTexCoordPointer(GLint size, GLenum type, GLsizei stride, const void *pointer);
void rlglColorPointer(GLint size, GLenum type, GLsizei stride, const void *pointer);
void rlglDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices);

// Basic State
#define glBegin(m)             rlBegin(m)
#define glEnd()                rlEnd()
#define glVertex3f(x,y,z)      rlVertex3f(x,y,z)
#define glTexCoord2f(s,t)      rlTexCoord2f(s,t)
#define glColor3f(r,g,b)       rlColor3f(r,g,b)
#define glColor4f(r,g,b,a)     rlColor4ub((unsigned char)((r)*255), (unsigned char)((g)*255), (unsigned char)((b)*255), (unsigned char)((a)*255))
#define glColor4ub(r,g,b,a)    rlColor4ub(r,g,b,a)

// Transformations
#define glPushMatrix()         rlPushMatrix()
#define glPopMatrix()          rlPopMatrix()
#define glMatrixMode(m)        rlMatrixMode(m)
#define glLoadIdentity()       rlLoadIdentity()
#define glTranslatef(x,y,z)    rlTranslatef(x,y,z)
#define glRotatef(a,x,y,z)     rlRotatef(a,x,y,z)
#define glScalef(x,y,z)        rlScalef(x,y,z)
#define glMultMatrixf(m)       rlMultMatrixf(m)
#define glOrtho(l,r,b,t,n,f)   rlOrtho(l,r,b,t,n,f)
#define glFrustum(l,r,b,t,n,f) rlFrustum(l,r,b,t,n,f)

// Textures
#define glBindTexture(t, n)    rlglSetTexture(GL_TextureID(n))
#define glTexImage2D           rlglTexImage2D
#define glTexSubImage2D        rlglTexSubImage2D
#define glTexParameteri(t,p,v) rlglTextureParameters(t,p,v)
#define glTexEnvf(t,p,v)       ((void)0)
#define glTexEnvi(t,p,v)       ((void)0)
#define glEnable(c)            rlgl_Enable(c)
#define glDisable(c)           rlgl_Disable(c)

// Viewport / Scissors
#define glViewport(x,y,w,h)    rlViewport(x,y,w,h)
#define glScissor(x,y,w,h)     rlScissor(x,y,w,h)
#define glClearColor(r,g,b,a)  rlClearColor(r,g,b,a)
#define glClear(m)             rlClearScreenBuffers()

// Raylib Stubs / Specifics
#define qglPointParameterf(p, v)      ((void)0)
#define qglPointParameterfv(p, v)     ((void)0)
#define qglColorTableEXT(...)         ((void)0)
#define qglActiveTextureARB(t)        rlglActiveTexture(t)
#define qglClientActiveTextureARB(t)  ((void)0)
#define qglActiveTexture(t)           rlglActiveTexture(t)
#define qglClientActiveTexture(t)     ((void)0)
#define qglDiscardFramebufferEXT(...) ((void)0)
#define glDefragmentTextureMemory_KOS() ((void)0)
#define glAlphaFunc(...)              ((void)0)
#define glBlendFunc(s,d)              rlgl_BlendFunc(s,d)
#define glDepthFunc(f)                rlgl_DepthFunc(f)
#define glDepthMask(m)                rlgl_DepthMask(m)
#define glDepthRange(n,f)             ((void)0)
#define glFrontFace(m)                ((void)0)
#define glCullFace(m)                 ((void)0)
#define glPolygonMode(f,m)            ((void)0)
#define glPolygonOffset(...)          ((void)0)
#define glShadeModel(m)               ((void)0)
#define glReadPixels(...)             ((void)0)
#define glLoadMatrixf(m)              rlgl_LoadMatrixf(m)
#define glPixelStorei(...)            ((void)0)
#define glStencilOp(...)              ((void)0)
#define glStencilFunc(...)            ((void)0)
#define glStencilMask(...)            ((void)0)
#define glFinish()                    ((void)0)
#define glDrawBuffer(m)               ((void)0)
#define glGetString(n)                rlgl_GetString(n)
#define glGetFloatv(n, p)             rlgl_GetFloatv(n, p)
#define glGetIntegerv(n, p)           rlgl_GetIntegerv(n, p)
#define glClearStencil(v)             ((void)0)
#define glColorMask(...)              ((void)0)
#define glGenTextures(n, p)           rlgl_GenTextures(n, p)
#define glPointSize(s)                rlgl_PointSize(s)
#define glHint(t, m)                  ((void)0)

// Actual functions in qgl.c
void QGL_Init(void);
void QGL_Shutdown(void);

// Pointer states
#define glEnableClientState(c)         ((void)0)
#define glDisableClientState(c)        ((void)0)
#define glVertexPointer(s,t,st,p)      rlglVertexPointer(s,t,st,p)
#define glTexCoordPointer(s,t,st,p)    rlglTexCoordPointer(s,t,st,p)
#define glColorPointer(s,t,st,p)       rlglColorPointer(s,t,st,p)
#define glDrawElements(m,c,t,i)        rlglDrawElements(m,c,t,i)
#define glDrawArrays(m,f,c)            rlglDrawArrays(m,f,c)
#define glArrayElement(i)              ((void)0)

// Helper functions (defined in gl_main.c or similar)
unsigned int GL_TextureID(int q2id);
const char *rlgl_GetString(GLenum name);
void rlglDrawArrays(GLenum mode, int first, int count);
void rlgl_GetFloatv(GLenum name, float *params);
void rlgl_GetIntegerv(GLenum name, int *params);
void rlgl_GenTextures(GLsizei n, GLuint *textures);
void rlgl_PointSize(float size);
void rlgl_LoadMatrixf(const float *m);

#endif
