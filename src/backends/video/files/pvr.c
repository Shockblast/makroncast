/*
 * Makroncast - pvr.c
 * 
 * [Tier 4 Override: Full Module Replacement]
 * 
 * PVR texture loader for Dreamcast. Parses PVRT header and loads
 * VQ-compressed textures directly into PVR VRAM via
 * glCompressedTexImage2DARB(), bypassing the standard glTexImage2D
 * path since VQ data is not raw pixel data.
 */

#include "r_shared.h"

#ifdef PLATFORM_DC

#include "GL/gl.h"
#include "GL/glext.h"
#include "GL/glkos.h"

/*
 * PVR file header (after optional GBIX chunk).
 * pvrtex does NOT write GBIX, but commercial .PVR files may have it.
 */
typedef struct {
	char	fourcc[4];
	uint32_t len;
	uint32_t type;
	uint16_t w;
	uint16_t h;
} __attribute__((packed)) pvr_header_t;

typedef struct {
	char	fourcc[4];
	uint32_t len;
	uint32_t gbix;
	uint32_t pad;
} __attribute__((packed)) pvr_gbix_t;

/* Type codes from pvrtex (upper byte of type field) */
enum {
	TEXPVR_VQ_TWID	   = 3,
	TEXPVR_VQ_TWID_MIP = 4,
	TEXPVR_SMALL_VQ_TWID   = 16,
	TEXPVR_SMALL_VQ_TWID_MIP = 17,
};

enum {
	TEXDT_RAW    = 0,
	TEXDT_VQ     = 0xFF,
};

#define PVR_CB_ENTRY_SIZE 8	/* 4 texels x 16-bit per codebook entry */

static GLenum
PvrTypeToGL(int code, int fmt)
{
	switch (code) {
	case TEXPVR_VQ_TWID:
		switch (fmt) {
		case 0: return GL_COMPRESSED_ARGB_1555_VQ_TWID_KOS;
		case 1: return GL_COMPRESSED_RGB_565_VQ_TWID_KOS;
		case 2: return GL_COMPRESSED_ARGB_4444_VQ_TWID_KOS;
		}
		break;
	case TEXPVR_VQ_TWID_MIP:
		switch (fmt) {
		case 0: return GL_COMPRESSED_ARGB_1555_VQ_MIPMAP_TWID_KOS;
		case 1: return GL_COMPRESSED_RGB_565_VQ_MIPMAP_TWID_KOS;
		case 2: return GL_COMPRESSED_ARGB_4444_VQ_MIPMAP_TWID_KOS;
		}
		break;
	case TEXPVR_SMALL_VQ_TWID:
		switch (fmt) {
		case 0: return GL_COMPRESSED_ARGB_1555_VQ_TWID_KOS;
		case 1: return GL_COMPRESSED_RGB_565_VQ_TWID_KOS;
		case 2: return GL_COMPRESSED_ARGB_4444_VQ_TWID_KOS;
		}
		break;
	case TEXPVR_SMALL_VQ_TWID_MIP:
		switch (fmt) {
		case 0: return GL_COMPRESSED_ARGB_1555_VQ_MIPMAP_TWID_KOS;
		case 1: return GL_COMPRESSED_RGB_565_VQ_MIPMAP_TWID_KOS;
		case 2: return GL_COMPRESSED_ARGB_4444_VQ_MIPMAP_TWID_KOS;
		}
		break;
	}
	return 0;
}

static int
SmallVQCodebookSize(int size_pixels, int mip)
{
	if (size_pixels <= 16) return 16;
	if (size_pixels <= 32) return mip ? 64 : 32;
	if (size_pixels <= 64) return mip ? 256 : 128;
	return 256;
}

/*
 * LoadPVR
 *
 * Reads a .pvr file, parses the PVRT header, uploads the VQ-compressed
 * data directly to PVR VRAM via glCompressedTexImage2DARB, and returns
 * a fully initialized image_t.
 *
 * Call this from R_LoadImage when trying alternative textures
 * (r_retexturing 1) on Dreamcast.
 */
struct image_s*
LoadPVR(const char *name, const char* namewe, imagetype_t type)
{
	byte *raw = NULL;
	int raw_size = ri.FS_LoadFile(name, (void**)&raw);
	if (!raw || raw_size <= 0)
		return NULL;

	byte *ptr = raw;
	int remaining = raw_size;

	/* Skip optional GBIX chunk */
	if (remaining >= (int)sizeof(pvr_gbix_t) &&
	    memcmp(ptr, "GBIX", 4) == 0) {
		pvr_gbix_t *g = (pvr_gbix_t*)ptr;
		int chunk = g->len + 8;
		if (chunk <= 0 || chunk > remaining)
			goto fail;
		ptr += chunk;
		remaining -= chunk;
	}

	/* Validate PVRT header */
	if (remaining < (int)sizeof(pvr_header_t))
		goto fail;
	if (memcmp(ptr, "PVRT", 4) != 0)
		goto fail;

	pvr_header_t *hdr = (pvr_header_t*)ptr;
	int code = (hdr->type >> 8) & 0xff;
	int fmt  = hdr->type & 0xff;

	GLenum glfmt = PvrTypeToGL(code, fmt);
	if (!glfmt)
		goto fail;

	int w = hdr->w;
	int h = hdr->h;

	/* VQ data starts after PVRT header (12 bytes) */
	byte *vq_data = (byte*)(hdr + 1);
	int vq_size = remaining - (int)sizeof(pvr_header_t);

	/* Validate VQ data size */
	int cb_entries;
	if (code == TEXPVR_SMALL_VQ_TWID || code == TEXPVR_SMALL_VQ_TWID_MIP)
		cb_entries = SmallVQCodebookSize(w,
			(code == TEXPVR_SMALL_VQ_TWID_MIP));
	else
		cb_entries = 256;

	int cb_bytes = cb_entries * PVR_CB_ENTRY_SIZE;
	int idx_min  = (w / 2) * (h / 2);
	if (vq_size < cb_bytes + idx_min)
		goto fail;

	/* Upload VQ texture directly to PVR VRAM */
	GLuint texnum;
	glGenTextures(1, &texnum);
	glBindTexture(GL_TEXTURE_2D, texnum);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);

	glCompressedTexImage2DARB(GL_TEXTURE_2D, 0, glfmt,
		w, h, 0, vq_size, vq_data);

	if (glGetError() != GL_NO_ERROR) {
		glDeleteTextures(1, &texnum);
		goto fail;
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
	image->fmt = FMT_VQ;
	image->registration_sequence = registration_sequence;

	ri.FS_FreeFile(raw);
	return image;

fail:
	ri.FS_FreeFile(raw);
	return NULL;
}

/*
 * LoadDT
 *
 * Reads a .dt file (DcTx format). Structure:
 *   bytes  0-3:  "DcTx" fourcc
 *   bytes  4-7:  total file size (uint32)
 *   bytes  8-11: type (byte0=fmt, byte2=VQ flag)
 *   bytes 12-13: width (uint16)
 *   bytes 14-15: height (uint16)
 *   bytes 16-19: flags
 *   bytes 20+:  pixel / VQ data
 *
 * Supports both VQ compressed and raw RGB stride textures (NPOT).
 */
struct image_s*
LoadDT(const char *name, const char* namewe, imagetype_t type)
{
	byte *raw = NULL;
	int raw_size = ri.FS_LoadFile(name, (void**)&raw);
	if (!raw || raw_size <= 0)
		return NULL;

	/* Validate DcTx header (min 20 bytes: 12 hdr + 8 meta) */
	if (raw_size < 20)
		goto fail;
	if (memcmp(raw, "DcTx", 4) != 0)
		goto fail;

	uint32_t typ = *(uint32_t*)(raw + 8);
	int vq_flag = (typ >> 16) & 0xff;
	int fmt_byte = typ & 0xff;
	uint16_t w = *(uint16_t*)(raw + 12);
	uint16_t h = *(uint16_t*)(raw + 14);

	/* Pixel data starts after 20-byte header */
	byte *pixel_data = raw + 20;
	int pixel_size = raw_size - 20;

	if (w <= 0 || h <= 0 || w > 2048 || h > 2048)
		goto fail;

	GLuint texnum;
	glGenTextures(1, &texnum);
	glBindTexture(GL_TEXTURE_2D, texnum);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);

	if (vq_flag == TEXDT_VQ)
	{
		/* VQ compressed */
		GLenum glfmt;
		switch (fmt_byte) {
		case 0: glfmt = GL_COMPRESSED_RGB_565_VQ_TWID_KOS; break;
		case 1: glfmt = GL_COMPRESSED_ARGB_1555_VQ_TWID_KOS; break;
		case 2: glfmt = GL_COMPRESSED_ARGB_4444_VQ_TWID_KOS; break;
		default: goto fail;
		}

		glCompressedTexImage2DARB(GL_TEXTURE_2D, 0, glfmt,
			w, h, 0, pixel_size, pixel_data);
	}
	else
	{
		/* Raw RGB — use glTexImage2D */
		GLenum glfmt, gltype;
		switch (fmt_byte) {
		case 0:
			glfmt = GL_RGB;
			gltype = GL_UNSIGNED_SHORT_5_6_5;
			break;
		case 1:
			glfmt = GL_RGBA;
			gltype = GL_UNSIGNED_SHORT_1_5_5_5_REV;
			break;
		case 2:
			glfmt = GL_RGBA;
			gltype = GL_UNSIGNED_SHORT_4_4_4_4;
			break;
		default:
			goto fail;
		}

		/* Disable twiddle for NPOT (stride) textures */
		glEnable(GL_TEXTURE_TWIDDLE_KOS);
		if ((w & (w - 1)) != 0 || (h & (h - 1)) != 0)
			glDisable(GL_TEXTURE_TWIDDLE_KOS);

		glTexImage2D(GL_TEXTURE_2D, 0, glfmt, w, h, 0, glfmt, gltype, pixel_data);
	}

	if (glGetError() != GL_NO_ERROR)
	{
		glDeleteTextures(1, &texnum);
		goto fail;
	}

	struct image_s *image = R_FindFreeImage();
	if (!image)
	{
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
	image->fmt = (vq_flag == TEXDT_VQ) ? FMT_VQ : FMT_NONE;
	image->registration_sequence = registration_sequence;

	ri.FS_FreeFile(raw);
	return image;

fail:
	ri.FS_FreeFile(raw);
	return NULL;
}

#endif /* PLATFORM_DC */
