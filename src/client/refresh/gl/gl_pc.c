#include "header/local.h"
#include "raylib.h"
#include "rlgl.h"

qboolean frame_active = false;

/*
 * Swaps the buffers and shows the next frame.
 */
void RI_EndFrame(void)
{
	EndDrawing();
	frame_active = false;
}

/*
 * Returns the address of a GL function.
 */
void *RI_GetProcAddress(const char* proc)
{
	return NULL; // Standard GL on Linux usually doesn't need this for core 1.x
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
	const char* glver = rlgl_GetString(GL_VERSION);
	Com_Printf("PC GL_VERSION: %s\n", glver);
	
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
 * Texture management for PC
 */
static GLuint tex_map[4096];
static int current_q2_id = -1;
static GLuint last_bound_id = 0;

// GL Pointer storage for rlgl bridge
static struct {
	const void *vptr;
	int vsize;
	const void *tptr;
	int tsize;
	const void *cptr;
	int csize;
} gl_pointers;

GLuint GL_TextureID(int q2_id)
{
	if (q2_id <= 0 || q2_id >= 4096) return 0;
	current_q2_id = q2_id;
	return tex_map[q2_id];
}

void GL_DeleteTextures(GLsizei n, const GLuint *q2_ids)
{
	for (int i = 0; i < n; i++) {
		rlUnloadTexture(q2_ids[i]);
	}
}

// Wrapper for glBindTexture
void rlglSetTexture(GLuint id)
{
	last_bound_id = id;
	rlSetTexture(id);
}

// Wrapper for glTexParameteri
void rlglTextureParameters(GLenum target, GLint param, GLint value)
{
	if (last_bound_id != 0) {
		rlTextureParameters(last_bound_id, param, value);
	}
}

// Wrapper for glTexImage2D using rlgl
void rlglTexImage2D(GLenum target, GLint level, GLint internalFormat, 
				   GLsizei width, GLsizei height, GLint border, 
				   GLenum format, GLenum type, const void *pixels)
{
	int rl_format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;

	if (level != 0) return;

	if (type == GL_UNSIGNED_SHORT_5_6_5) {
		rl_format = PIXELFORMAT_UNCOMPRESSED_R5G6B5;
	} else if (type == GL_UNSIGNED_BYTE) {
		if (format == GL_RGBA) rl_format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
		else if (format == GL_RGB) rl_format = PIXELFORMAT_UNCOMPRESSED_R8G8B8;
	}

	if (current_q2_id != -1) {
		if (tex_map[current_q2_id] != 0) {
			rlUnloadTexture(tex_map[current_q2_id]);
		}
		
		if (pixels) {
			GLuint tex_id = rlLoadTexture((void *)pixels, width, height, rl_format, 1);
			DC_Debug("rlglTexImage2D: Loaded texture ID %u for Q2 ID %d\n", tex_id, current_q2_id);
			tex_map[current_q2_id] = tex_id;
			rlglSetTexture(tex_id);
		}
	}
}

void rlglTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
					  GLsizei width, GLsizei height, GLenum format, GLenum type,
					  const void *pixels)
{
	int rl_format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;

	if (type == GL_UNSIGNED_SHORT_5_6_5) {
		rl_format = PIXELFORMAT_UNCOMPRESSED_R5G6B5;
	} else if (type == GL_UNSIGNED_BYTE) {
		if (format == GL_RGBA) rl_format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
		else if (format == GL_RGB) rl_format = PIXELFORMAT_UNCOMPRESSED_R8G8B8;
	}

	if (current_q2_id != -1 && tex_map[current_q2_id] != 0) {
		if (pixels) {
			rlUpdateTexture(tex_map[current_q2_id], xoffset, yoffset, width, height, rl_format, (void *)pixels);
		}
	}
}

// rlgl Bridge for Vertex Arrays
void rlglVertexPointer(GLint size, GLenum type, GLsizei stride, const void *pointer) {
	gl_pointers.vptr = pointer;
	gl_pointers.vsize = size;
}

void rlglTexCoordPointer(GLint size, GLenum type, GLsizei stride, const void *pointer) {
	gl_pointers.tptr = pointer;
	gl_pointers.tsize = size;
}

void rlglColorPointer(GLint size, GLenum type, GLsizei stride, const void *pointer) {
	gl_pointers.cptr = pointer;
	gl_pointers.csize = size;
}

void rlgl_Enable(GLenum cap) {
	switch (cap) {
		case GL_TEXTURE_2D: /* Handled by rlSetTexture usually */ break;
		case GL_BLEND:      rlEnableColorBlend(); break;
		case GL_DEPTH_TEST: rlEnableDepthTest(); break;
		case GL_CULL_FACE:  rlEnableBackfaceCulling(); break;
		case GL_SCISSOR_TEST: rlEnableScissorTest(); break;
	}
}

void rlgl_Disable(GLenum cap) {
	switch (cap) {
		case GL_TEXTURE_2D: rlDisableTexture(); break;
		case GL_BLEND:      rlDisableColorBlend(); break;
		case GL_DEPTH_TEST: rlDisableDepthTest(); break;
		case GL_CULL_FACE:  rlDisableBackfaceCulling(); break;
		case GL_SCISSOR_TEST: rlDisableScissorTest(); break;
	}
}

void rlgl_DepthMask(GLboolean mask) {
	if (mask) rlEnableDepthMask();
	else rlDisableDepthMask();
}

void rlgl_BlendFunc(GLenum src, GLenum dst) {
	// 0x8006 is GL_FUNC_ADD. Raylib expects OpenGL factors here.
	rlSetBlendFactors(src, dst, 0x8006);
}

void rlgl_DepthFunc(GLenum func) {
	// Handled by rlgl_Enable/Disable for now
}

void rlglActiveTexture(GLenum texture) {
	rlActiveTextureSlot(texture - GL_TEXTURE0);
}

void rlglDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices) {
	const unsigned short *idx = (const unsigned short *)indices;
	const float *vtx = (const float *)gl_pointers.vptr;
	const float *tex = (const float *)gl_pointers.tptr;
	const unsigned char *clr = (const unsigned char *)gl_pointers.cptr;

	rlBegin(RL_TRIANGLES);
	for (int i = 0; i < count; i++) {
		int v = idx[i];
		if (clr) rlColor4ub(clr[v*4], clr[v*4+1], clr[v*4+2], clr[v*4+3]);
		if (tex) rlTexCoord2f(tex[v*2], tex[v*2+1]);
		if (vtx) rlVertex3f(vtx[v*3], vtx[v*3+1], (gl_pointers.vsize == 3) ? vtx[v*3+2] : 0.0f);
	}
	rlEnd();
}

const char *rlgl_GetString(GLenum name) {
	switch (name) {
		case GL_VENDOR: return "Makroncast Team";
		case GL_RENDERER: return "Raylib Bridge";
		case GL_VERSION: return "1.1 Raylib";
		case GL_EXTENSIONS: return "";
	}
	return "";
}

void rlglDrawArrays(GLenum mode, int first, int count) {
	if (mode != GL_TRIANGLES && mode != GL_LINES) return;
	
	rlBegin(mode == GL_TRIANGLES ? RL_TRIANGLES : RL_LINES);
	const float *vtx = (const float *)gl_pointers.vptr;
	const float *tex = (const float *)gl_pointers.tptr;
	const unsigned char *clr = (const unsigned char *)gl_pointers.cptr;

	for (int i = first; i < first + count; i++) {
		if (clr) rlColor4ub(clr[i*4], clr[i*4+1], clr[i*4+2], clr[i*4+3]);
		if (tex) rlTexCoord2f(tex[i*2], tex[i*2+1]);
		if (vtx) rlVertex3f(vtx[i*3], vtx[i*3+1], (gl_pointers.vsize == 3) ? vtx[i*3+2] : 0.0f);
	}
	rlEnd();
}

void rlgl_GetFloatv(GLenum name, float *params) {
	if (name == GL_MODELVIEW_MATRIX) {
		Matrix m = rlGetMatrixModelview();
		params[0] = m.m0;  params[1] = m.m4;  params[2] = m.m8;  params[3] = m.m12;
		params[4] = m.m1;  params[5] = m.m5;  params[6] = m.m9;  params[7] = m.m13;
		params[8] = m.m2;  params[9] = m.m6;  params[10] = m.m10; params[11] = m.m14;
		params[12] = m.m3; params[13] = m.m7; params[14] = m.m11; params[15] = m.m15;
	}
}

static GLuint next_tex_id = 100;
void rlgl_GenTextures(GLsizei n, GLuint *textures) {
	for (int i = 0; i < n; i++) {
		textures[i] = next_tex_id++;
	}
}

void rlgl_PointSize(float size) {
	// Raylib doesn't always support glPointSize directly in rlgl but we can try
}

void rlgl_GetIntegerv(GLenum name, int *params) {
	// For now, return 0 for everything on PC, especially KOS specific stats
	if (params) *params = 0;
}

void rlgl_LoadMatrixf(const float *m) {
	rlLoadIdentity();
	rlMultMatrixf(m);
}

void RI_ShutdownContext(void)
{
}

int RI_GetFrameworkVersion(void)
{
	return 1;
}
