/*
 * Makroncast - dds.c
 * 
 * [Tier 4 Override: Full Module Replacement]
 * 
 * DDS texture loader for PC simulation. Parses DDS header and loads
 * DXT1/DXT5 compressed textures via glCompressedTexImage2D(),
 * simulating the VRAM savings that VQ provides on Dreamcast.
 */

#include "r_shared.h"

#ifdef PLATFORM_PC

#include <GL/gl.h>
#include <GL/glext.h>

/* Weak defaults for gl_filter_min/max — overridden by strong definitions
   in gl1_image.c when linked with the GL renderer. On the soft renderer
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
	int raw_size = ri.FS_LoadFile(name, (void**)&raw);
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

	ri.FS_FreeFile(raw);
	return image;

fail:
	ri.FS_FreeFile(raw);
	return NULL;
}

#endif /* PLATFORM_PC */
