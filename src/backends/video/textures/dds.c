/*
 * Makroncast - dds.c
 * 
 * 
 * DDS texture loader for PC simulation. Parses DDS header and loads
 * DXT1/DXT5 compressed textures via glCompressedTexImage2D(),
 * simulating the VRAM savings that VQ provides on Dreamcast.
 */

#include "../refresh/r_shared.h"

#ifdef PLATFORM_PC

#include <GL/gl.h>
#include <GL/glext.h>

/* Weak defaults for gl_filter_min/max — overridden by strong definitions
   in gl_image.c when linked with the GL renderer. On the soft renderer
   these fall back (LoadDDS is never called there). */
int gl_filter_min __attribute__((weak)) = GL_LINEAR_MIPMAP_NEAREST;
int gl_filter_max __attribute__((weak)) = GL_LINEAR;

/*
 * DDS header structures
 */
#define DDS_MAGIC 0x20534444 /* "DDS " */

#define DDSD_CAPS       0x00000001
#define DDSD_HEIGHT     0x00000002
#define DDSD_WIDTH      0x00000004
#define DDSD_PITCH      0x00000008
#define DDSD_PIXELFORMAT 0x00001000
#define DDSD_MIPMAPCOUNT 0x00020000
#define DDSD_LINEARSIZE 0x00080000
#define DDSD_DEPTH      0x00800000

#define DDSCAPS_TEXTURE 0x00001000
#define DDSCAPS_MIPMAP  0x00400000

#define DDPF_FOURCC     0x00000004
#define DDPF_RGB        0x00000040

#define FOURCC_DXT1 0x31545844 /* "DXT1" */

/* 8-bit palette index for transparent pixels (matches soft renderer) */
#define DDS_TRANSPARENT_INDEX 0xFF
#define FOURCC_DXT3 0x33545844 /* "DXT3" */
#define FOURCC_DXT5 0x35545844 /* "DXT5" */

typedef struct {
	uint32_t dwMagic;
	uint32_t dwSize;
	uint32_t dwFlags;
	uint32_t dwHeight;
	uint32_t dwWidth;
	uint32_t dwPitchOrLinearSize;
	uint32_t dwDepth;
	uint32_t dwMipMapCount;
	uint32_t dwReserved1[11];

	/* DDS_PIXELFORMAT */
	struct {
		uint32_t dwSize;
		uint32_t dwFlags;
		uint32_t dwFourCC;
		uint32_t dwRGBBitCount;
		uint32_t dwRBitMask;
		uint32_t dwGBitMask;
		uint32_t dwBBitMask;
		uint32_t dwABitMask;
	} ddpf;

	/* DDS_CAPS2 */
	struct {
		uint32_t dwCaps;
		uint32_t dwCaps2;
		uint32_t dwCaps3;
		uint32_t dwCaps4;
	} ddsCaps;

	uint32_t dwReserved2;
} __attribute__((packed)) dds_header_t;

static GLenum
PickFormat(uint32_t fourcc)
{
	switch (fourcc) {
	case FOURCC_DXT1:
		/* DXT1 = opaque only (1-bit alpha is driver-inconsistent).
		   Textures needing transparency use DXT5 at cook time. */
		return GL_COMPRESSED_RGB_S3TC_DXT1_EXT;
	case FOURCC_DXT3:
		return GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
	case FOURCC_DXT5:
		return GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
	default:
		return GL_NONE;
	}
}

static int
BlockSize(uint32_t fourcc)
{
	switch (fourcc) {
	case FOURCC_DXT1: return 8;
	case FOURCC_DXT3:
	case FOURCC_DXT5: return 16;
	default:          return 0;
	}
}

/*
 * DXT block decompression helpers (software path)
 */
static void
UnpackRGB565(uint16_t c, byte *r, byte *g, byte *b)
{
	*r = (c >> 11) & 0x1f; *r = (*r << 3) | (*r >> 2);
	*g = (c >> 5) & 0x3f;  *g = (*g << 2) | (*g >> 4);
	*b = c & 0x1f;         *b = (*b << 3) | (*b >> 2);
}

static void
LerpRGB(byte r0, byte g0, byte b0, byte r1, byte g1, byte b1,
	byte *r, byte *g, byte *b, int num, int den)
{
	*r = (byte)(((int)r0 * (den - num) + (int)r1 * num) / den);
	*g = (byte)(((int)g0 * (den - num) + (int)g1 * num) / den);
	*b = (byte)(((int)b0 * (den - num) + (int)b1 * num) / den);
}

static void
DecompressDXT1_Colors(const byte *block, byte *rgba, int stride, qboolean set_alpha)
{
	uint16_t c0 = block[0] | ((uint16_t)block[1] << 8);
	uint16_t c1 = block[2] | ((uint16_t)block[3] << 8);
	uint32_t indices = (uint32_t)block[4] | ((uint32_t)block[5] << 8)
		| ((uint32_t)block[6] << 16) | ((uint32_t)block[7] << 24);

	byte r[4], g[4], b[4];
	UnpackRGB565(c0, &r[0], &g[0], &b[0]);
	UnpackRGB565(c1, &r[1], &g[1], &b[1]);

	if (c0 > c1)
	{
		LerpRGB(r[0], g[0], b[0], r[1], g[1], b[1], &r[2], &g[2], &b[2], 1, 3);
		LerpRGB(r[0], g[0], b[0], r[1], g[1], b[1], &r[3], &g[3], &b[3], 2, 3);
	}
	else
	{
		LerpRGB(r[0], g[0], b[0], r[1], g[1], b[1], &r[2], &g[2], &b[2], 1, 2);
		r[3] = g[3] = b[3] = 0;
	}

	int yy, xx;
	for (yy = 0; yy < 4; yy++)
	{
		for (xx = 0; xx < 4; xx++)
		{
			int idx = (indices >> (2 * (yy * 4 + xx))) & 3;
			byte *pix = rgba + yy * stride + xx * 4;
			pix[0] = r[idx];
			pix[1] = g[idx];
			pix[2] = b[idx];
			if (set_alpha)
			{
				if (c0 <= c1 && idx == 3)
					pix[3] = 0;
				else
					pix[3] = 255;
			}
		}
	}
}

static void
DecompressDXT1(const byte *block, byte *rgba, int stride)
{
	DecompressDXT1_Colors(block, rgba, stride, true);
}

static void
DecompressDXT3(const byte *block, byte *rgba, int stride)
{
	int yy, xx;
	for (yy = 0; yy < 4; yy++)
	{
		for (xx = 0; xx < 4; xx++)
		{
			int a = (block[yy * 4 + xx / 2] >> (4 * (xx & 1))) & 0xf;
			byte *pix = rgba + yy * stride + xx * 4;
			pix[3] = (byte)(a | (a << 4));
		}
	}

	DecompressDXT1_Colors(block + 8, rgba, stride, false);
}

static void
DecompressDXT5(const byte *block, byte *rgba, int stride)
{
	byte a0 = block[0], a1 = block[1];
	uint64_t bits = (uint64_t)block[2] | ((uint64_t)block[3] << 8)
		| ((uint64_t)block[4] << 16) | ((uint64_t)block[5] << 24)
		| ((uint64_t)block[6] << 32) | ((uint64_t)block[7] << 40);

	byte a[8];
	a[0] = a0;
	a[1] = a1;
	if (a0 > a1)
	{
		for (int i = 2; i < 8; i++)
			a[i] = (byte)(((int)a0 * (8 - i) + (int)a1 * (i - 1)) / 7);
	}
	else
	{
		for (int i = 2; i < 6; i++)
			a[i] = (byte)(((int)a0 * (6 - i) + (int)a1 * (i - 1)) / 5);
		a[6] = 0;
		a[7] = 255;
	}

	int yy, xx;
	for (yy = 0; yy < 4; yy++)
	{
		for (xx = 0; xx < 4; xx++)
		{
			int idx = (int)((bits >> (3 * (yy * 4 + xx))) & 7);
			byte *pix = rgba + yy * stride + xx * 4;
			pix[3] = a[idx];
		}
	}

	DecompressDXT1_Colors(block + 8, rgba, stride, false);
}

/*
 * LoadDDS_Decompress
 *
 * Software DDS loader for the soft renderer. Loads a .dds file,
 * decompresses DXT to 32-bit RGBA, then calls the load_image callback
 * to convert to 8-bit paletted and create a proper image_t.
 */
struct image_s*
LoadDDS_Decompress(const char *name, const char* namewe, imagetype_t type, loadimage_t load_image)
{
	byte *raw = NULL;
	int raw_size = FS_LoadFile(name, (void**)&raw);
	if (!raw || raw_size <= 0)
		return NULL;

	if (raw_size < (int)sizeof(dds_header_t))
		goto fail;

	dds_header_t *hdr = (dds_header_t*)raw;
	if (hdr->dwMagic != DDS_MAGIC)
		goto fail;

	int w = hdr->dwWidth;
	int h = hdr->dwHeight;

	int bsize = BlockSize(hdr->ddpf.dwFourCC);
	uint32_t fourcc = hdr->ddpf.dwFourCC;
	if (bsize == 0 || w <= 0 || h <= 0)
		goto fail;

	/* Decompress only the top mip level */
	int bw = (w + 3) / 4;
	int bh = (h + 3) / 4;
	int dxt_size = bw * bh * bsize;

	byte *dxt_data = (byte*)(hdr + 1);
	int remaining = raw_size - (int)sizeof(dds_header_t);
	if (dxt_size > remaining)
		goto fail;

	/* Allocate 8-bit paletted buffer directly (no RGBA intermediate) */
	byte *pic8 = Z_TagMalloc((size_t)w * h, TAG_TEMP);
	if (!pic8)
		goto fail;

	/* Temporary 4x4 RGBA block buffer on stack */
	byte block_rgba[64];

	void (*decompress)(const byte*, byte*, int) = NULL;
	switch (fourcc)
	{
	case FOURCC_DXT1: decompress = DecompressDXT1; break;
	case FOURCC_DXT3: decompress = DecompressDXT3; break;
	case FOURCC_DXT5: decompress = DecompressDXT5; break;
	default:
		Z_Free(pic8);
		goto fail;
	}

	int by, bx, yy, xx;
	for (by = 0; by < bh; by++)
	{
		for (bx = 0; bx < bw; bx++)
		{
			int block_idx = by * bw + bx;
			const byte *block = dxt_data + block_idx * bsize;
			decompress(block, block_rgba, 16);

			for (yy = 0; yy < 4 && (by * 4 + yy) < h; yy++)
			{
				for (xx = 0; xx < 4 && (bx * 4 + xx) < w; xx++)
				{
					int src_idx = (yy * 4 + xx) * 4;
					int dst_idx = (by * 4 + yy) * w + (bx * 4 + xx);
					byte r = block_rgba[src_idx + 0];
					byte g = block_rgba[src_idx + 1];
					byte b = block_rgba[src_idx + 2];
					byte a = block_rgba[src_idx + 3];
					if (a > 128)
						pic8[dst_idx] = (byte)Palette_FindBestMatch(r, g, b);
					else
						pic8[dst_idx] = DDS_TRANSPARENT_INDEX;
				}
			}
		}
	}

	struct image_s *image = load_image(
		name, pic8, NULL,
		w, w, h, h,
		(size_t)w * h, type, 8);

	Z_Free(pic8);
	FS_FreeFile(raw);
	return image;

fail:
	if (raw) FS_FreeFile(raw);
	return NULL;
}

/*
 * DDS_LoadRGBA
 *
 * Loads a .dds file and decompresses it to 32-bit RGBA pixels.
 * Used by the CIN system to load DDS-replaced pics without going
 * through stb_image (which lacks DDS support in this build).
 * Returns false on failure, true on success with *out_data allocated.
 * Caller must Z_Free(*out_data).
 */
qboolean
DDS_LoadRGBA(const char *name, byte **out_data, int *out_width, int *out_height)
{
	byte *raw = NULL;
	int raw_size = FS_LoadFile(name, (void**)&raw);
	if (!raw || raw_size <= 0)
		return false;

	if (raw_size < (int)sizeof(dds_header_t))
		goto fail;

	dds_header_t *hdr = (dds_header_t*)raw;
	if (hdr->dwMagic != DDS_MAGIC)
		goto fail;

	int w = hdr->dwWidth;
	int h = hdr->dwHeight;

	int bsize = BlockSize(hdr->ddpf.dwFourCC);
	uint32_t fourcc = hdr->ddpf.dwFourCC;
	if (bsize == 0 || w <= 0 || h <= 0)
		goto fail;

	int bw = (w + 3) / 4;
	int bh = (h + 3) / 4;
	int dxt_size = bw * bh * bsize;

	byte *dxt_data = (byte*)(hdr + 1);
	int remaining = raw_size - (int)sizeof(dds_header_t);
	if (dxt_size > remaining)
		goto fail;

	void (*decompress)(const byte*, byte*, int) = NULL;
	switch (fourcc)
	{
	case FOURCC_DXT1: decompress = DecompressDXT1; break;
	case FOURCC_DXT3: decompress = DecompressDXT3; break;
	case FOURCC_DXT5: decompress = DecompressDXT5; break;
	default:
		goto fail;
	}

	byte *rgba = Z_TagMalloc((size_t)w * h * 4, TAG_TEMP);
	if (!rgba)
		goto fail;

	byte block_rgba[64];
	int by, bx, yy, xx;
	for (by = 0; by < bh; by++)
	{
		for (bx = 0; bx < bw; bx++)
		{
			int block_idx = by * bw + bx;
			const byte *block = dxt_data + block_idx * bsize;
			decompress(block, block_rgba, 16);

			for (yy = 0; yy < 4 && (by * 4 + yy) < h; yy++)
			{
				for (xx = 0; xx < 4 && (bx * 4 + xx) < w; xx++)
				{
					int src_idx = (yy * 4 + xx) * 4;
					int dst_idx = ((by * 4 + yy) * w + (bx * 4 + xx)) * 4;
					CPU_Memcpy32(rgba + dst_idx, block_rgba + src_idx, 4);
				}
			}
		}
	}

	FS_FreeFile(raw);
	*out_data = rgba;
	*out_width = w;
	*out_height = h;
	return true;

fail:
	if (raw) FS_FreeFile(raw);
	return false;
}

/*
 * LoadDDS
 *
 * Reads a .dds file, parses the header, uploads the DXT compressed
 * data via glCompressedTexImage2D, and returns a fully initialized
 * image_t.
 */
struct image_s*
LoadDDS(const char *name, const char* namewe, imagetype_t type)
{
	byte *raw = NULL;
	int raw_size = FS_LoadFile(name, (void**)&raw);
	if (!raw || raw_size <= 0)
		return NULL;

	if (raw_size < (int)sizeof(dds_header_t))
		goto fail;

	dds_header_t *hdr = (dds_header_t*)raw;
	if (hdr->dwMagic != DDS_MAGIC)
		goto fail;

	int w = hdr->dwWidth;
	int h = hdr->dwHeight;

	GLenum glfmt = PickFormat(hdr->ddpf.dwFourCC);
	int bsize = BlockSize(hdr->ddpf.dwFourCC);
	if (glfmt == GL_NONE || bsize == 0)
		goto fail;

	byte *dxt_data = (byte*)(hdr + 1);
	int remaining = raw_size - (int)sizeof(dds_header_t);
	int mip_count = (hdr->dwFlags & DDSD_MIPMAPCOUNT) ? hdr->dwMipMapCount : 1;
	if (mip_count < 1)
		mip_count = 1;

	GLuint texnum;
	glGenTextures(1, &texnum);
	glBindTexture(GL_TEXTURE_2D, texnum);
	if (mip_count > 1)
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_min);
	else
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_max);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter_max);

	/* Apply anisotropic filtering at upload time, mirroring the regular
	   R_Upload8/32 path. The driver's max anisotropy is queried directly
	   so this also works when the extension string is not advertised. */
	if (mip_count > 1)
	{
		GLfloat max_aniso = 0.0f;
		glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &max_aniso);
		if (max_aniso > 1.0f)
		{
			float aniso = Cvar_VariableValue("r_anisotropic");
			if (aniso > 0.0f)
			{
				if (aniso > max_aniso)
					aniso = max_aniso;
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT,
						(GLint)aniso);
			}
		}
	}

	int mw = w, mh = h;
	byte *ptr = dxt_data;
	int level;
	for (level = 0; level < mip_count; level++)
	{
		int bw = (mw + 3) / 4;
		int bh = (mh + 3) / 4;
		int level_size = bw * bh * bsize;

		if (level_size > remaining)
			break;

		glCompressedTexImage2D(GL_TEXTURE_2D, level, glfmt,
			mw, mh, 0, level_size, ptr);

		GLenum err = glGetError();
		if (err != GL_NO_ERROR) {
			glDeleteTextures(1, &texnum);
			goto fail;
		}

		ptr += level_size;
		remaining -= level_size;
		if (mw > 1) mw >>= 1;
		if (mh > 1) mh >>= 1;
	}

	/* Safety check: if the mip chain is incomplete (truncated file or
	   broken encoder), fall back to non-mipmapped filtering to avoid
	   the "white texture" caused by an incomplete GL mip pyramid. */
	if (level < mip_count)
	{
		mip_count = level;
		if (mip_count <= 1)
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_max);
	}

	/* Create image_t entry */
	struct image_s *image = R_FindFreeImage();
	if (!image) {
		glDeleteTextures(1, &texnum);
		goto fail;
	}

	Q_strlcpy(image->name, name, sizeof(image->name));
	image->type = type;
	image->width = w;
	image->height = h;
	image->asset_width = w;
	image->asset_height = h;
	image->upload_width = w;
	image->upload_height = h;
	image->texnum = texnum;
	image->fmt = FMT_DDS;
	image->sl = 0;
	image->sh = 1.0f;
	image->tl = 0;
	image->th = 1.0f;
	image->scale_u = 1.0f;
	image->scale_v = 1.0f;
	image->mip_levels = mip_count;
	image->transparent = (hdr->ddpf.dwFourCC != FOURCC_DXT1) ? 1 : 0;
	image->registration_sequence = registration_sequence;

	FS_FreeFile(raw);
	return image;

fail:
	FS_FreeFile(raw);
	return NULL;
}

#endif /* PLATFORM_PC */
