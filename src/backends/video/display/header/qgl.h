/*
 * Copyright (C) 2013 Alejandro Ricoveri
 * Copyright (C) 1999-2005 Id Software, Inc.
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * Quake GL prototypes based on ioquake3 source code
 *
 * =======================================================================
 */

/*
 * Makroncast - qgl.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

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
	
	#ifndef glColorTableEXT
	#define glColorTableEXT(...)              ((void)0)
	#endif
#endif

void GL_Init(void);
void GL_Shutdown(void);

#endif // GFX_GL_LOCAL_H
