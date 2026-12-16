/*
 * Makroncast - pvr.c
 * 
 * 
 * PVR texture loader for Dreamcast. Parses PVRT header and loads
 * VQ-compressed textures directly into PVR VRAM via
 * glCompressedTexImage2DARB(), bypassing the standard glTexImage2D
 * path since VQ data is not raw pixel data.
 */

#include "../refresh/r_shared.h"
#include "../../../common/header/memory.h"	/* Mem_BufferCreate/globals_island for pvr_failed (both branches; PVR got it via pvr_local.h) */

#ifdef PLATFORM_DC

#ifdef RENDERER_PVR
#include "../pvr/pvr_local.h"
#else
#include "GL/gl.h"
#include "GL/glext.h"
#include "GL/glkos.h"
#endif

#ifndef RENDERER_PVR
/*
 * Texture ID registry of the GL refresh (gl_image.c). On DC every
 * glBindTexture() call in the renderer is remapped through qGL_TextureID(),
 * so a texture created here with a raw glGenTextures() id would be bound to
 * a different, empty texture when drawn (rendering white). Allocate the id
 * through the registry so R_Bind() resolves it back to this texture.
 */
extern GLuint qGL_TextureID(int q2_id);
extern int qGL_NewTextureID(void);
extern void qGL_ReleaseTextureID(int q2_id);
#endif /* !RENDERER_PVR */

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
} YQ2_PACKED pvr_header_t;

typedef struct {
	char	fourcc[4];
	uint32_t len;
	uint32_t gbix;
	uint32_t pad;
} YQ2_PACKED pvr_gbix_t;

/* Trailing orig-dims chunk (cook-written when file dims != original dims):
 * magic + len + orig_w + orig_h (u16 LE each). Lets the engine bake UVs
 * against original dims while uploading the square/POT blob. */
#define MKOO_MAGIC "MKOO"
#define MKOO_LEN 12
#define MKOO_OFF_LEN 4
#define MKOO_OFF_OW 8
#define MKOO_OFF_OH 10

/* 16bpp fmt sub-codes (low byte of PVRT type). */
#define PVRT_FMT_ARGB1555 0
#define PVRT_FMT_RGB565   1
#define PVRT_FMT_ARGB4444 2

/* DcTx fmt byte (note: order differs from PVRT). */
#define DT_FMT_RGB565   0
#define DT_FMT_ARGB1555 1
#define DT_FMT_ARGB4444 2

/* Sanity / layout. */
#define PVR_TEX_MAX_EDGE 2048
#define PVR_FOURCC_LEN 4
#define PVR_GBIX_HDR_LEN 8
#define PVR_VQ_FULL_CB 256
#define PVR_VQ_BLOCK_PX 2
#define PVR_BPP16 2
#define PVR_BYTE_MASK 0xff
#define PVR_RGBA_BPP 4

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

#ifndef RENDERER_PVR
static GLenum
PvrTypeToGL(int code, int fmt)
{
	switch (code) {
	case TEXPVR_VQ_TWID:
		switch (fmt) {
			case PVRT_FMT_ARGB1555: return GL_COMPRESSED_ARGB_1555_VQ_TWID_KOS;
			case PVRT_FMT_RGB565: return GL_COMPRESSED_RGB_565_VQ_TWID_KOS;
			case PVRT_FMT_ARGB4444: return GL_COMPRESSED_ARGB_4444_VQ_TWID_KOS;
		}
		break;
	case TEXPVR_VQ_TWID_MIP:
		/* Mipmapped VQ files store the mip levels contiguously, but the PVR
		 * samples them from fixed gapped offsets. GLdc copies the blob
		 * verbatim and forces mipmap sampling for compressed mipmapped
		 * textures, so levels > 0 read garbage (renders white at distance).
		 * Upload as level-0-only (non-mip format) so GLdc never enables
		 * mipmaps; the extra mip bytes in the blob are simply ignored. */
		switch (fmt) {
			case PVRT_FMT_ARGB1555: return GL_COMPRESSED_ARGB_1555_VQ_TWID_KOS;
			case PVRT_FMT_RGB565: return GL_COMPRESSED_RGB_565_VQ_TWID_KOS;
			case PVRT_FMT_ARGB4444: return GL_COMPRESSED_ARGB_4444_VQ_TWID_KOS;
		}
		break;
	case TEXPVR_SMALL_VQ_TWID:
		switch (fmt) {
			case PVRT_FMT_ARGB1555: return GL_COMPRESSED_ARGB_1555_VQ_TWID_KOS;
			case PVRT_FMT_RGB565: return GL_COMPRESSED_RGB_565_VQ_TWID_KOS;
			case PVRT_FMT_ARGB4444: return GL_COMPRESSED_ARGB_4444_VQ_TWID_KOS;
		}
		break;
	case TEXPVR_SMALL_VQ_TWID_MIP:
		/* See TEXPVR_VQ_TWID_MIP comment: non-mip upload to avoid broken
		 * hardware mip sampling. */
		switch (fmt) {
			case PVRT_FMT_ARGB1555: return GL_COMPRESSED_ARGB_1555_VQ_TWID_KOS;
			case PVRT_FMT_RGB565: return GL_COMPRESSED_RGB_565_VQ_TWID_KOS;
			case PVRT_FMT_ARGB4444: return GL_COMPRESSED_ARGB_4444_VQ_TWID_KOS;
		}
		break;
	}
	return 0;
}
#endif /* !RENDERER_PVR */

static int
SmallVQCodebookSize(int size_pixels, int mip)
{
	if (size_pixels <= 16) return 16;
	if (size_pixels <= 32) return mip ? 64 : 32;
	if (size_pixels <= 64) return mip ? 256 : 128;
	return 256;
}

/* Negative-cache storage, allocated on first miss (was a static array):
   the cached names live for the process by design (see LoadPVR), but
   the slots should not sit in BSS forever. Persistent placement is the
   StaticPool (globals_island) slack, not the zone: mem_peaks on power2
   put the ManagedHeap at 2543/2560 KB while Global sat at 413/512 KB.
   Zone alloc is only the fallback if the island create fails; NULL
   everywhere simply disables the cache. 1024 slots = 64 KiB: misses
   accumulate across maps in one session (~240/map), so 512 saturated
   by base3/train and the tail re-probed FS every frame. */
#define PVR_FAILED_MAX 1024
/* 32-bit FNV-1a hashes instead of 64-byte names: 4 KiB in StaticPool
   instead of 64 KiB, leaving room there for the fs load scratch. */
static uint32_t *pvr_failed;
static int pvr_failed_count;

static uint32_t
PVR_NameHash(const char *s)
{
	uint32_t h = 2166136261u;

	while (s && *s)
	{
		h ^= (uint8_t)*s++;
		h *= 16777619u;
	}
	return h;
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
	Com_DPrintf("LoadPVR: ENTER %s\n", name);

	/* Negative cache: a missing .pvr (e.g. pics/ch1.pvr) is re-requested by the
	 * loader every frame when the renderer has no .pcx fallback. Remember the
	 * failed names and bail out silently (no FS_LoadFile, no VRAM/console spam).
	 * The cache lives for the process; a cooked asset added later needs a
	 * renderer restart (acceptable -- the disc is cooked ahead of runtime).
	 * Cap 1024: one full map misses ~240 names (every texture without
	 * glow art), accumulating across maps in a session; at 512 the
	 * tail re-probed FS on every surface resolve by base3/train. */
	int fi;
	uint32_t nhash;
	mem_buffer_t failed_buf;

	if (!pvr_failed)
	{
		failed_buf = Mem_BufferCreate(globals_island, "pvr_failed",
			PVR_FAILED_MAX * sizeof(uint32_t), TAG_TEXTURE);
		if (failed_buf)
		{
			pvr_failed = (uint32_t *)Mem_BufferData(failed_buf);
			if (pvr_failed)
				Mem_Zero(pvr_failed, PVR_FAILED_MAX * sizeof(uint32_t));
		}
		if (!pvr_failed)
			pvr_failed = (uint32_t *)Z_TagMalloc(
				PVR_FAILED_MAX * sizeof(uint32_t), TAG_TEXTURE);
	}

	nhash = PVR_NameHash(name);
	for (fi = 0; pvr_failed && (fi < pvr_failed_count); fi++)
	{
		if (pvr_failed[fi] == nhash)
			return NULL;
	}

	byte *raw = NULL;
	int raw_size = FS_LoadFile(name, (void**)&raw);

	/* Dedup fallback: world textures whose canonical copy was moved to
	 * textures/common/ (the mcbsp texinfo rewrite only covers re-baked maps;
	 * bench/dev maps still reference the per-map folder). Retry the common/
	 * copy before declaring the texture missing. */
	if (!raw || raw_size <= 0)
	{
		const char *p = strstr(name, "textures/");
		if (p)
		{
			const char *slash = strrchr(name, '/');
			if (slash && slash > p)
			{
				char common_path[MAX_QPATH];
				Com_sprintf(common_path, sizeof(common_path),
					    "textures/common/%s", slash + 1);
				raw = NULL;
				raw_size = FS_LoadFile(common_path, (void**)&raw);
			}
		}
	}

	if (!raw || raw_size <= 0)
	{
		Com_LogFailure("LoadPVR: FS_LoadFile failed for %s (size=%d)\n",
			   name, raw_size);
#ifdef PLATFORM_DC
		Com_RequestLogFlush();
#endif
		if (pvr_failed && (pvr_failed_count < PVR_FAILED_MAX))
		{
			pvr_failed[pvr_failed_count++] = nhash;
		}
		return NULL;
	}

	byte *ptr = raw;
	int remaining = raw_size;

	/* Skip optional GBIX chunk */
	if (remaining >= (int)sizeof(pvr_gbix_t) &&
	    memcmp(ptr, "GBIX", PVR_FOURCC_LEN) == 0) {
		pvr_gbix_t *g = (pvr_gbix_t*)ptr;
		int chunk = g->len + PVR_GBIX_HDR_LEN;
		if (chunk <= 0 || chunk > remaining)
			goto fail;
		ptr += chunk;
		remaining -= chunk;
	}

	/* Validate PVRT header */
	if (remaining < (int)sizeof(pvr_header_t))
		goto fail;
	if (memcmp(ptr, "PVRT", PVR_FOURCC_LEN) != 0)
		goto fail;

	pvr_header_t *hdr = (pvr_header_t*)ptr;
	int code = (hdr->type >> 8) & PVR_BYTE_MASK;
	int fmt  = hdr->type & PVR_BYTE_MASK;

	/* VQ-compressed vs raw stride 16bpp. Anything VQ can't take
	 * (non-square or NPOT -- VQ needs square-POT) is cooked raw
	 * stride (pvrtex -s): same .pvr container, exact w*h*2 linear
	 * payload at exact dims, so LM/skin UV divisors stay exact. */
	qboolean is_vq = (code == TEXPVR_VQ_TWID || code == TEXPVR_VQ_TWID_MIP ||
			   code == TEXPVR_SMALL_VQ_TWID ||
			   code == TEXPVR_SMALL_VQ_TWID_MIP);

#ifdef RENDERER_PVR
	uint32_t pvr_fmt_16bpp;
	switch (fmt) {
		case PVRT_FMT_ARGB1555: pvr_fmt_16bpp = PVR_TXRFMT_ARGB1555; break;
		case PVRT_FMT_RGB565: pvr_fmt_16bpp = PVR_TXRFMT_RGB565; break;
		case PVRT_FMT_ARGB4444: pvr_fmt_16bpp = PVR_TXRFMT_ARGB4444; break;
	default:
		Com_DPrintf("LoadPVR: unsupported fmt=%d for %s\n", fmt, name);
		goto fail;
	}
#else
	GLenum glfmt = 0;
	if (is_vq)
		glfmt = PvrTypeToGL(code, fmt);
	if (is_vq && !glfmt)
	{
		Com_DPrintf("LoadPVR: unsupported code=%d fmt=%d for %s\n", code, fmt, name);
		goto fail;
	}
#endif

	int w = hdr->w;
	int h = hdr->h;

	/* Trailing MKOO chunk (cook-written when file dims != original dims):
	 * original pre-cook dims for UV math. World UVs bake against
	 * image->width/height while VRAM upload uses the (square, POT)
	 * header dims, so a stretched 64x128-in-128 maps exactly like the
	 * original. Absent in older files -> header dims (old behavior). */
	int orig_w = 0, orig_h = 0;
	if (remaining >= (int)sizeof(pvr_header_t) + MKOO_LEN) {
		byte *tail = ptr + remaining - MKOO_LEN;
		if (!memcmp(tail, MKOO_MAGIC, PVR_FOURCC_LEN)) {
			uint32_t mklen;
			uint16_t ow, oh;
			memcpy(&mklen, tail + MKOO_OFF_LEN, sizeof(mklen));
			memcpy(&ow, tail + MKOO_OFF_OW, sizeof(ow));
			memcpy(&oh, tail + MKOO_OFF_OH, sizeof(oh));
			if (mklen == MKOO_LEN && ow > 0 && oh > 0 &&
			    ow <= PVR_TEX_MAX_EDGE && oh <= PVR_TEX_MAX_EDGE) {
				orig_w = ow;
				orig_h = oh;
				remaining -= MKOO_LEN;
			}
		}
	}

	/* VQ data starts after PVRT header (12 bytes) */
	byte *vq_data = (byte*)(hdr + 1);
	int vq_size = remaining - (int)sizeof(pvr_header_t);

	/* Validate payload size */
	int cb_bytes = 0, idx_min = 0;
	if (is_vq)
	{
		int cb_entries;
		if (code == TEXPVR_SMALL_VQ_TWID || code == TEXPVR_SMALL_VQ_TWID_MIP)
			cb_entries = SmallVQCodebookSize(w,
				(code == TEXPVR_SMALL_VQ_TWID_MIP));
		else
			cb_entries = PVR_VQ_FULL_CB;

		cb_bytes = cb_entries * PVR_CB_ENTRY_SIZE;
		idx_min  = (w / PVR_VQ_BLOCK_PX) * (h / PVR_VQ_BLOCK_PX);
		if (vq_size < cb_bytes + idx_min)
		{
			Com_DPrintf("LoadPVR: vq size %d < %d for %s (%dx%d)\n",
				   vq_size, cb_bytes + idx_min, name, w, h);
			goto fail;
		}
	}
	else
	{
		/* Raw stride: exact w*h*2 linear payload, sane dims. POT is
		 * NOT required (stride textures cover NPOT; GLdc and the PVR
		 * TA both sample them, cf. roq_dc.c). The cook only emits
		 * stride files (pvrtex -s) with 8-texel-aligned widths. */
		if (w <= 0 || h <= 0 || w > PVR_TEX_MAX_EDGE || h > PVR_TEX_MAX_EDGE ||
		    vq_size != w * h * PVR_BPP16)
		{
			Com_DPrintf("LoadPVR: bad raw size %d for %s (%dx%d)\n",
				   vq_size, name, w, h);
			goto fail;
		}
	}

	#ifdef RENDERER_PVR
	/* Upload the VQ blob straight to VRAM with pvr_txr_load (the file's data
	 * section IS the VRAM layout: codebook then twiddled indices). */
	int i;
	struct image_s *image;

	/* Dedup: the loader calls this with the .pvr filename every time the base
	 * asset resolves, so reuse an already-uploaded slot (by name) instead of
	 * allocating a new VRAM block + image slot per call. */
	for (i = 0, image = r_images; i < numr_images; i++, image++) {
		if (!image->name[0])
			continue;
		if (strcmp(image->name, name))
			continue;
		if (image->pvr_vram)
		{
			FS_FreeFile(raw);
			/* Touch it: without the current sequence this slot looks
			 * stale to R_EndRegistration and its VRAM is freed while
			 * the new map still references it (use-after-free). */
			image->registration_sequence = registration_sequence;
			return image;             /* already uploaded */
		}
		break;                          /* same name, VRAM released: re-upload */
	}

	if (i == numr_images)
		image = R_FindFreeImage();
	if (!image)
		goto fail;

	Q_strlcpy(image->name, name, sizeof(image->name));
	image->type = type;
	/* Logical dims for UV math: original pre-cook dims when the MKOO
	 * chunk is present (world UVs bake against these); upload dims stay
	 * header (square/POT VRAM layout). */
	image->width = orig_w ? orig_w : w;
	image->height = orig_h ? orig_h : h;
	image->asset_width = image->width;
	image->asset_height = image->height;
	image->upload_width = w;
	image->upload_height = h;
	image->scale_u = 1.0f;
	image->scale_v = 1.0f;
	image->sl = 0.0f;
	image->tl = 0.0f;
	image->sh = 1.0f;
	image->th = 1.0f;
	image->registration_sequence = registration_sequence;

	if (is_vq)
	{
		image->fmt = FMT_VQ;
		/* El blob VQ_TWID_MIP incluye los mips contiguos, pero el renderer no usa
		 * mipmaps (poly header sin mipmap). Subir SOLO el nivel 0 (codebook +
		 * indices) ahorra VRAM (p.ej. ~22KB por skin 512x512). */
		int level0_size = cb_bytes + idx_min;
		if (level0_size > vq_size)
			level0_size = vq_size;

		PVR_UploadTextureVQ(image, vq_data, (size_t)level0_size, pvr_fmt_16bpp, w, h);
	}
	else
	{
		/* Raw stride: dims exactas, sin codebook. */
		image->fmt = FMT_RAW;
		PVR_UploadTextureRawStride(image, vq_data, (size_t)vq_size,
					   pvr_fmt_16bpp, w, h);
	}

	/* Cutout info for the sprite pass (pvr_sprite.c): an opaque entity
	 * with an alpha-carrying skin must blend (TR list, texel alpha
	 * drives) instead of going to the OP list, where the TA ignores
	 * texel alpha and the transparent texels show as a black quad. */
	image->transparent = (fmt == PVRT_FMT_ARGB1555 ||
			      fmt == PVRT_FMT_ARGB4444);

	FS_FreeFile(raw);
	return image;
#else
	/* Upload VQ texture directly to PVR VRAM.
	 * GLdc (see samples/nehe06_vq) expects a two-step upload for compressed
	 * textures: glCompressedTexImage2DARB with NULL data to allocate, then
	 * glCompressedTexSubImage2DARB to copy the blob. Uploading data directly
	 * in glCompressedTexImage2DARB renders the texture white on this GLdc. */
	int q2id = qGL_NewTextureID();
	if (q2id == 0)
	{
		Com_Printf("LoadPVR[DBG]: no free texture slot for %s\n", name);
		goto fail;
	}
	GLuint texnum = qGL_TextureID(q2id);
	glBindTexture(GL_TEXTURE_2D, texnum);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);

	/* Nolerp parity with R_LoadPic: cooked files bypass the PCX/WAL
	 * upload, which bakes NEAREST for unfiltered 2D. Without this every
	 * vid_restart re-uploads LINEAR and the effect is lost until
	 * R_TextureMode re-runs (cvar toggle). */
	if (R_UploadNolerp(name, namewe, type))
	{
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	}

	/* GLdc keeps a single error flag (glGetError pops it). A failed upload
	 * elsewhere (e.g. an unsupported lightmap format) would otherwise poison
	 * this check, making every LoadPVR fail. Drain stale errors first. */
	while (glGetError() != GL_NO_ERROR)
	{
		/* discard */
	}

	if (is_vq)
	{
		glCompressedTexImage2DARB(GL_TEXTURE_2D, 0, glfmt,
			w, h, 0, vq_size, NULL);
		glCompressedTexSubImage2DARB(GL_TEXTURE_2D, 0, 0, 0, w, h,
			glfmt, vq_size, vq_data);
	}
	else
	{
		/* Raw stride 16bpp: linear pixels, plain glTexImage2D exactly
		 * like the R_Upload32 path (GLdc handles stride uploads
		 * internally; the global twiddle state is left untouched on
		 * purpose, see local.h). */
		GLenum rawfmt, rawtype;
		switch (fmt) {
		case PVRT_FMT_ARGB1555:
			rawfmt = GL_RGBA;
			rawtype = GL_UNSIGNED_SHORT_1_5_5_5_REV;
			break;
		case PVRT_FMT_ARGB4444:
			rawfmt = GL_RGBA;
			rawtype = GL_UNSIGNED_SHORT_4_4_4_4;
			break;
		case PVRT_FMT_RGB565:
		default:
			rawfmt = GL_RGB;
			rawtype = GL_UNSIGNED_SHORT_5_6_5;
			break;
		}

		glTexImage2D(GL_TEXTURE_2D, 0, rawfmt, w, h, 0,
			     rawfmt, rawtype, vq_data);
	}

	{
		GLenum err = glGetError();
		if (err != GL_NO_ERROR) {
			Com_Printf("LoadPVR[DBG]: upload err=0x%x for %s (code=%d fmt=%d %dx%d vq=%d)\n",
				   err, name, code, fmt, w, h, vq_size);
			qGL_ReleaseTextureID(q2id);
			goto fail;
		}
	}

	/* Create image_t entry */
	struct image_s *image = R_FindFreeImage();
	if (!image) {
		qGL_ReleaseTextureID(q2id);
		goto fail;
	}

	Q_strlcpy(image->name, name, sizeof(image->name));
	image->type = type;
	/* Same MKOO rule as the PVR branch above: logical dims orig-or-header,
	 * upload dims header. */
	image->width = orig_w ? orig_w : w;
	image->height = orig_h ? orig_h : h;
	image->asset_width = image->width;
	image->asset_height = image->height;
	image->upload_width = w;
	image->upload_height = h;
	image->scale_u = 1.0f;
	image->scale_v = 1.0f;
	image->sl = 0.0f;
	image->tl = 0.0f;
	image->sh = 1.0f;
	image->th = 1.0f;
	image->texnum = q2id;
	image->fmt = is_vq ? FMT_VQ : FMT_RAW;
	image->registration_sequence = registration_sequence;

	FS_FreeFile(raw);
	return image;
#endif

fail:
	FS_FreeFile(raw);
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
#ifdef RENDERER_PVR
	/* .dt (DcTx, UI atlas) uses the GLdc path; not needed for the F0 world
	 * POC. The loader falls back to the WAL/PNG -> R_LoadPic (PVR) path. */
	(void)name; (void)namewe; (void)type;
	return NULL;
#else
	byte *raw = NULL;
	int raw_size = FS_LoadFile(name, (void**)&raw);
	if (!raw || raw_size <= 0)
		return NULL;

	/* Validate DcTx header (min 20 bytes: 12 hdr + 8 meta) */
	if (raw_size < 20)
		goto fail;
	if (memcmp(raw, "DcTx", PVR_FOURCC_LEN) != 0)
		goto fail;

	uint32_t typ = *(uint32_t*)(raw + 8);
	int vq_flag = (typ >> 16) & PVR_BYTE_MASK;
	int fmt_byte = typ & PVR_BYTE_MASK;
	uint16_t w = *(uint16_t*)(raw + 12);
	uint16_t h = *(uint16_t*)(raw + 14);

	/* Pixel data starts after 20-byte header */
	byte *pixel_data = raw + 20;
	int pixel_size = raw_size - 20;

	if (w <= 0 || h <= 0 || w > PVR_TEX_MAX_EDGE || h > PVR_TEX_MAX_EDGE)
		goto fail;

	int q2id = qGL_NewTextureID();
	if (q2id == 0)
		goto fail;
	GLuint texnum = qGL_TextureID(q2id);
	glBindTexture(GL_TEXTURE_2D, texnum);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);

	/* Nolerp parity with R_LoadPic: cooked files bypass the PCX/WAL
	 * upload, which bakes NEAREST for unfiltered 2D. Without this every
	 * vid_restart re-uploads LINEAR and the effect is lost until
	 * R_TextureMode re-runs (cvar toggle). */
	if (R_UploadNolerp(name, namewe, type))
	{
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	}

	/* Drain stale GL errors before uploading (see LoadPVR). */
	while (glGetError() != GL_NO_ERROR)
	{
		/* discard */
	}

	if (vq_flag == TEXDT_VQ)
	{
		/* VQ compressed */
		GLenum glfmt;
		switch (fmt_byte) {
		case DT_FMT_RGB565: glfmt = GL_COMPRESSED_RGB_565_VQ_TWID_KOS; break;
		case DT_FMT_ARGB1555: glfmt = GL_COMPRESSED_ARGB_1555_VQ_TWID_KOS; break;
		case DT_FMT_ARGB4444: glfmt = GL_COMPRESSED_ARGB_4444_VQ_TWID_KOS; break;
		default: goto fail;
		}

		glCompressedTexImage2DARB(GL_TEXTURE_2D, 0, glfmt,
			w, h, 0, pixel_size, pixel_data);
	}
	else
	{
		/* Raw RGB - use glTexImage2D */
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
		qGL_ReleaseTextureID(q2id);
		goto fail;
	}

	struct image_s *image = R_FindFreeImage();
	if (!image)
	{
		qGL_ReleaseTextureID(q2id);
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
	image->scale_u = 1.0f;
	image->scale_v = 1.0f;
	image->sl = 0.0f;
	image->tl = 0.0f;
	image->sh = 1.0f;
	image->th = 1.0f;
	image->texnum = q2id;
	image->fmt = (vq_flag == TEXDT_VQ) ? FMT_VQ : FMT_NONE;
	image->registration_sequence = registration_sequence;

	FS_FreeFile(raw);
	return image;

fail:
	FS_FreeFile(raw);
	return NULL;
#endif /* RENDERER_PVR */
}

#endif /* PLATFORM_DC */
