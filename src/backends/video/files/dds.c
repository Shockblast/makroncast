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

	GLenum glfmt;
	switch (hdr->ddpf.dwFourCC) {
	case FOURCC_DXT1:
		/* Use RGBA variant so DXT1's 1-bit alpha (transparent code
		   when color0 <= color1) is respected, matching Quake 2's
		   PCX palette-index transparency. */
		glfmt = GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
		break;
	case FOURCC_DXT3:
		glfmt = GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
		break;
	case FOURCC_DXT5:
		glfmt = GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
		break;
	default:
		goto fail;
	}

	byte *dxt_data = (byte*)(hdr + 1);
	int remaining = raw_size - (int)sizeof(dds_header_t);
	int mip_count = (hdr->dwFlags & DDSD_MIPMAPCOUNT) ? hdr->dwMipMapCount : 1;

	if (mip_count < 1)
		mip_count = 1;

	/* Upload DXT texture with all mip levels */
	GLuint texnum;
	glGenTextures(1, &texnum);
	glBindTexture(GL_TEXTURE_2D, texnum);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

	if (mip_count > 1)
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	else
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);

	int mw = w, mh = h;
	byte *ptr = dxt_data;
	int level;
	for (level = 0; level < mip_count; level++)
	{
		int bw = (mw + 3) / 4;
		int bh = (mh + 3) / 4;
		int level_size;
		switch (hdr->ddpf.dwFourCC) {
		case FOURCC_DXT1: level_size = bw * bh * 8;  break;
		case FOURCC_DXT3: level_size = bw * bh * 16; break;
		case FOURCC_DXT5: level_size = bw * bh * 16; break;
		default: goto fail;
		}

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
	image->transparent = 1;
	image->registration_sequence = registration_sequence;

	ri.FS_FreeFile(raw);
	return image;

fail:
	ri.FS_FreeFile(raw);
	return NULL;
}

#endif /* PLATFORM_PC */
