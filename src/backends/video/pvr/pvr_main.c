/*
 * Makroncast - pvr_main.c
 *
 * Entry point of the native PVR renderer. Implements the R_* interface from
 * ref.h (direct function declarations, no vtable -- only this renderer links).
 *
 * F0 (POC): world brush only. Registration/model loading goes through the
 * shared modules (r_model.c / r_image.c / the gl_* loaders); frame rendering
 * draws the world via pvr_surf.c. 2D drawing (HUD/menu/console) is a set of
 * non-crash stubs until the pvr_draw module lands in F2.
 */

#include "pvr_local.h"
#include "../display/header/hal_gfx.h"
#include "../../../common/header/shared.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

/*--------------------------------------------------------------------------
 * Renderer globals (defined in gl_main.c on the GL build; this is the only
 * definition in the PVR build).
 *------------------------------------------------------------------------*/
int r_framecount;                    /* used for dlight push checking */
int r_visframecount;                 /* bumped when going to a new PVS */
int r_viewcluster, r_viewcluster2, r_oldviewcluster, r_oldviewcluster2;
vec3_t vup, vpn, vright, r_origin;
cplane_t frustum[4];

static qboolean pvr_inited;

extern cvar_t *gl_stereo;   /* client/header/client.h (not included here) */

static void R_SetupFrame_PVR(void)
{
	mleaf_t *leaf;

	r_framecount++;

	VectorCopy(r_newrefdef.vieworg, r_origin);

	AngleVectors(r_newrefdef.viewangles, vpn, vright, vup);

	/* current viewcluster */
	if (!(r_newrefdef.rdflags & RDF_NOWORLDMODEL) && r_worldmodel) {
		r_oldviewcluster = r_viewcluster;
		r_oldviewcluster2 = r_viewcluster2;
		leaf = Mod_PointInLeaf(r_origin, r_worldmodel->nodes);
		r_viewcluster = r_viewcluster2 = leaf->cluster;
	} else {
		r_viewcluster = r_viewcluster2 = -1;
	}

	/* build the cull frustum from the same data as the GL path */
	R_SetFrustum(vup, vpn, vright, r_origin,
		     r_newrefdef.fov_x, r_newrefdef.fov_y, frustum);
}

/*--------------------------------------------------------------------------
 * Lifecycle
 *------------------------------------------------------------------------*/
qboolean R_Init(void)
{
	int j;

	if (pvr_inited)
		return true;

	Com_Printf("Refresh: " REF_VERSION "\n");
	Com_Printf("Makroncast native PVR renderer\n\n");

	r_framecount = 0;
	r_visframecount = 0;
	/* -1 so the first R_MarkLeaves_PVR never short-circuits (0==0). */
	r_viewcluster = r_viewcluster2 = r_oldviewcluster = r_oldviewcluster2 = -1;

	/* shared turb sine table (water warp), same scale as the GL build */
	R_InitWarpTables();
	for (j = 0; j < WARP_CYCLE; j++)
		r_turbsin[j] *= PVR_WARP_AMPLITUDE;

	R_RegisterPVR();              /* shared (r_cvar.c) + PVR-specific cvars */

	/* Stereo is GL-only here: SCR calls R_BeginFrame twice with
	 * gl_stereo on, and a second pvr_scene_begin() without finishing
	 * the first appends to the same unterminated TA stream. Force
	 * mono on this renderer (an archived gl_stereo 1 must not wedge). */
	if (gl_stereo && gl_stereo->value)
	{
		Com_Printf("PVR: gl_stereo unsupported, forcing mono\n");
		Cvar_Set("gl_stereo", "0");
	}

	Palette_Init();
	/* A vid_restart re-runs R_Init: Palette_Init() above resets the
	 * tables to gamma 1.0, which would silently drop a live gamma or
	 * intensity (their ->modified flags were consumed pre-restart while
	 * the cvar values persist). Re-apply the archived values so every
	 * path -- live tables and baked re-uploads -- honors them from the
	 * first frame. R_Build* no-op without their cvars. */
	if (vid_gamma)
	{
		Palette_UpdateGamma(vid_gamma->value, 1.0f);
	}
	R_BuildIntensityTable();
	R_BuildMinlightTable();
	PVR_Backend_Init();           /* VRAM/TexAlloc listo ANTES de cargar texturas */
	(void)PVR_AliasScratch();     /* eager: lazy-first-draw alloc OOMs in the
	                               * post-precache fragmented heap and silently
	                               * skips every alias model on the first map */
	/* Palette RAM died with pvr_shutdown on a vid_restart; the banks are
	 * reprogrammed from the surviving pal_current_rgba (R_SetPalette runs
	 * again on re-prep, but paletted skins must work even before that). */
	PVR_PaletteSetBank(PVR_PAL_BANK_STD, pal_current_rgba);
	R_InitImages();
	Mod_Init();
	Draw_InitLocal();             /* conchars necesita el allocator VRAM */

	PVR_InitRendererImages();

	/* viewport: fixed native 640x480 (vid_init set the display) */
	viddef.width = PVR_NATIVE_W;
	viddef.height = PVR_NATIVE_H;

	pvr_inited = true;
	return true;
}

void R_Shutdown(void)
{
	if (!pvr_inited)
		return;
	/* Mirror the GL R_Shutdown contract for vid_restart: every cached
	 * binding dies with the VRAM below, and the image array goes with it.
	 * R_ShutdownImages bumps the image generation so models re-resolve
	 * their texinfo pointers on re-prep instead of sampling dead VRAM
	 * (R_FindImage would otherwise accept the dangling pvr_vram as
	 * resident and return corrupt textures). Like GL, models are kept. */
	pvr_bound_texture = NULL;
	r_notexture = NULL;
	r_particletexture = NULL;
	PVR_ResetState();
	/* Cinematic VRAM/RAM scratch: cached statics in pvr_draw.c would
	 * go stale across the backend shutdown below (pool freed). */
	R_DrawFreeCinematicBuffer();
	/* Lightmap slots first (PVR_FreeTexture needs the pool alive),
	 * then the backend (frees the pool itself). */
	PVR_LM_Shutdown();
	PVR_Backend_Shutdown();
	/* The UI atlas (r_atlas.entries[].image) points into the image array:
	 * drop it before the array goes, or 2D draws keep sampling freed
	 * slots after re-init (R_InitAtlas early-outs on initialized). The
	 * atlas VRAM died with the backend above; entries die with the array
	 * below; Draw_InitLocal rebuilds it all on R_Init. */
	Mem_Zero(&r_atlas, sizeof(r_atlas));
	R_ShutdownImages();           /* frees array, bumps generation */
	pvr_inited = false;
}

/* Renderer hook called from R_BeginRegistration (r_model.c) right after the
 * registration sequence bump, before the old world is freed and the new one
 * loads. Strict map-change ordering: release the previous map's texture VRAM
 * FIRST so peak usage is a single map instead of old+new (power2 alone fills
 * ~95% of the texture heap -- otherwise the next map OOMs mid-load while the
 * old textures are still resident). UI pics (loading plaque, console, atlas)
 * are exempt, so the plaque keeps drawing. Shared textures re-upload on first
 * touch; R_EndRegistration's purge and the OOM-retry in
 * PVR_VramAllocStalePurge stay as safety nets.
 * KOS pvr_mem coalesces on free, so this bulk free IS the defrag -- the
 * native equivalent of the GL build's glDefragmentTextureMemory_KOS at this
 * same hook (GLdc isn't linked into the PVR binary, and needs no call). */
void Mod_BeginRegistrationImplementation(const char *model)
{
	(void)model;
	/* Drop the previous bake first (owner-aware: frees + nulls), so the
	 * shared TEMP sweep in R_BeginRegistration never meets live bake
	 * pointers (sweep-then-FreeAll would double-free). */
	PVR_LM_Shutdown();
	R_RendererFreeUnusedImages();
}

int R_PrepareForWindow(void) { return -1; }
int R_InitContext(void *sdl_window) { (void)sdl_window; return true; }
void R_ShutdownContext(void) {}
qboolean R_IsVSyncActive(void) { return false; }

/*--------------------------------------------------------------------------
 * Registration (model/skin loading goes through the shared r_model/r_image;
 * the world loaders (r_bsp/r_mcbsp/r_lightmap) are linked via the shared
 * REFRESH_LOADER_OBJS_). R_BeginRegistration/R_EndRegistration live in
 * r_model.c -- do NOT re-define them here: with
 * -Wl,--allow-multiple-definition a stub would shadow the real ones by link
 * order and silently disable all per-map freeing (VRAM + model purge).
 *------------------------------------------------------------------------*/

/*--------------------------------------------------------------------------
 * Frame rendering -- world only for the POC.
 *------------------------------------------------------------------------*/
/* One world render per scene: timerefresh submits 128 R_RenderFrame
 * calls inside a single Begin/End, and reopening finished OP/TR lists
 * would splice verts into the wrong list. Re-arm in R_BeginFrame. */
static qboolean pvr_frame_rendered;

void R_RenderFrame(refdef_t *fd)
{
	r_newrefdef = *fd;

	if (!r_worldmodel && !(r_newrefdef.rdflags & RDF_NOWORLDMODEL))
		return;                    /* loading plaque: no world yet */

	if (pvr_frame_rendered)
		return;                    /* timerefresh repeat: lists already closed */
	pvr_frame_rendered = true;

	Metrics_Begin("R_RenderFrame");

	/* r_fulldark support (mirrors the GL build): keep the two cvars
	 * mutually exclusive, then zero every lightstyle so the world
	 * (per-vertex colors) and entity lighting render black, leaving
	 * only the additive glow overlays visible. */
	if (r_fulldark && r_fulldark->modified)
	{
		r_fulldark->modified = false;
		if (r_fulldark->value && r_fullbright)
		{
			Cvar_Set(r_fullbright->name, "0");
		}
	}

	if (r_fullbright && r_fullbright->modified)
	{
		r_fullbright->modified = false;
		if (r_fullbright->value && r_fulldark)
		{
			Cvar_Set(r_fulldark->name, "0");
		}
	}

	if (r_fulldark && r_fulldark->value && r_newrefdef.lightstyles)
	{
		/* r_fulldark: opposite of r_fullbright. Zero every lightstyle
		 * (mirrors the GL build). */
		int i;
		for (i = 0; i < MAX_LIGHTSTYLES; i++)
		{
			r_newrefdef.lightstyles[i].white = 0.0f;
			r_newrefdef.lightstyles[i].rgb[0] = 0.0f;
			r_newrefdef.lightstyles[i].rgb[1] = 0.0f;
			r_newrefdef.lightstyles[i].rgb[2] = 0.0f;
		}
	}

	R_SetupFrame_PVR();
	PVR_SetupGLMatrices(0);
	Metrics_Begin("R_FrameSetup");
	R_MarkLeaves();

	R_PushDlights(r_worldmodel);      /* mark surfaces for per-vertex dlights */
	Metrics_End();   /* R_FrameSetup */

	PVR_DrawSky();                 /* behind the world (no-op sin sky) */

	if (r_drawworld->value)
		R_DrawWorld_PVR();
	else
		PVR_WorldLightmapsBegin(); /* no world: still reset dyn alloc */

	/* OP phase: world base, viewmodel, entities. The TA renders
	 * strictly OP -> TR -> PT and drops reopened lists, so NO TR submit
	 * may happen before every OP is done. R_DrawWorld_PVR emits the OP
	 * base only (lightmaps deferred); the viewmodel + opaque entities
	 * stay in OP (alias glows are recorded, not submitted). */
	PVR_AliasGlowsReset();
	PVR_DrawViewModel();
	PVR_SetupGLMatrices(0);
	pvr_depth_bias = 0.0f;

	PVR_DrawEntitiesOnList();

	/* TR phase: everything translucent/additive, in dependency order. */
	Metrics_Begin("R_WorldLightmap");
	PVR_DrawWorldLightmaps();      /* deferred static/dynamic multiply */
	Metrics_End();   /* R_WorldLightmap */

	Metrics_Begin("R_EntLightmap");
	PVR_DrawEntityLightmaps();   /* deferred entity multiply (TR) */
	Metrics_End();   /* R_EntLightmap */

	Metrics_Begin("R_Dlights");
	PVR_DrawDlightsQ3();           /* Q3 projected blob (r_dynamic 2, TR) */
	Metrics_End();   /* R_Dlights */

	Metrics_Begin("R_WorldGlow");
	PVR_DrawWorldGlow();           /* additive *_glow overlays (TR) */
	Metrics_End();   /* R_WorldGlow */

	Metrics_Begin("R_GlowEmit");
	PVR_DrawAliasGlows();          /* deferred entity glow overlays (TR) */
	Metrics_End();   /* R_GlowEmit */

	Metrics_Begin("R_Flash");
	PVR_RenderDlights();           /* flashblend discs (additive, TR) */
	Metrics_End();   /* R_Flash */

	Metrics_Begin("R_Shadows");
	R_DrawBlobShadows(PVR_DrawBlobShadowQuad);
	Metrics_End();   /* R_Shadows */

	/* Translucent world (water/windows). The TR list never writes depth
	 * and the hardware autosorts, so a single particle pass after the
	 * water is enough: drawing the full list twice (pre + post water,
	 * like the GL double-pass) doubles TA vertices for nothing -- with
	 * MAX_PARTICLES that alone is ~786 KB against a 640 KB vertex
	 * buffer, starving the later flare/lens submissions. */
	Metrics_Begin("R_AlphaSurf");
	PVR_DrawAlphaSurfaces();
	Metrics_End();   /* R_AlphaSurf */

	/* Particles (depth-tested against the water). */
	PVR_DrawParticles();

	Metrics_Begin("R_Flares");
	PVR_RenderFlares();           /* additive glow billboards (TR, no depth test) */

	PVR_RenderLensFlares();       /* lens ghosts over the gun (TR, no depth test) */
	Metrics_End();   /* R_Flares */

	/* Fullscreen blend last in the 3D view (GL runs R_Flash after the
	 * lens pass): damage flash, underwater, quad/suit tints. The PT HUD
	 * drawn later covers it back. */
	Metrics_Begin("R_PolyBlend");
	PVR_PolyBlend();
	Metrics_End();   /* R_PolyBlend */

	Metrics_End();
}

void R_BeginFrame(float camera_separation)
{
	int obb_val;
	static int lm_obb_built = -1;

	(void)camera_separation;

	pvr_frame_rendered = false;

	/* Live brightness (GL parity, gl_main.c R_BeginFrame): rebuild the
	 * shared tables when their cvars change. Indexed textures follow via
	 * palette RAM (Palette_UpdateGamma -> GFX_SetPalette reprograms bank
	 * 0) and vertex-lit geometry reads the tables per frame at no extra
	 * cost; baked uploads (VQ, RGB565, lightmap atlases) still need a
	 * vid_restart, same as the GL build. */
	if (vid_gamma && vid_gamma->modified)
	{
		vid_gamma->modified = false;
		Palette_UpdateGamma(vid_gamma->value, 1.0f);
	}

	/* r_intensity is ignored on PVR except the live vertex-light boost
	 * (PVR_LightVertex reads ->value directly): consume the flag so it
	 * never stays dirty, but don't rebuild any table or atlas. */
	if (r_intensity && r_intensity->modified)
		r_intensity->modified = false;

	if (r_minlight && r_minlight->modified)
	{
		r_minlight->modified = false;
		R_BuildMinlightTable();
	}

	/* Clamp overbrightbits (allowed values: 0,1,2,4). Baked lightmap
	 * scaling is handled below (atlas re-bake on change); entity and
	 * vertex paths scale live. */
	if (r_overbrightbits && r_overbrightbits->modified)
	{
		obb_val = (int)r_overbrightbits->value;
		obb_val = Q_clamp(obb_val, 0, 4);
		if (obb_val == 3)
		{
			obb_val = 2;
		}
		Cvar_SetValue("r_overbrightbits", obb_val);
		r_overbrightbits->modified = false;
	}

	/* Static lightmap atlases bake their texels (no RGB_SCALE stage on
	 * the PVR), so an overbright change needs a re-bake. Reuse the
	 * restart machinery: drop VRAM state, rebuild from hunk data.
	 * Change-detected (not flag-detected) so the clamp's write-back
	 * can't retrigger it. One hitch per change; OOM falls back to
	 * vertex mode, which the vertex scaling already covers. */
	if (r_overbrightbits)
	{
		int obb_new = (int)r_overbrightbits->value;
		if (lm_obb_built < 0)
		{
			lm_obb_built = obb_new;
		}
		else if (obb_new != lm_obb_built &&
			 PVR_LightmapsResident())
		{
			Com_Printf("bake scale changed (overbright %d): rebuilding lightmaps...\n",
				obb_new);
			PVR_LM_Shutdown();
			R_RebuildWorldLightmaps(r_worldmodel);
			lm_obb_built = obb_new;
		}
	}

	GFX_BeginFrame();

	/* Shared texture mode (GL interprets the full string in R_TextureMode;
	 * here only the magnification part matters: GL_NEAREST* selects
	 * point sampling, anything else keeps bilinear. MUST run after
	 * GFX_BeginFrame: PVR_ResetState resets st_filter to BILINEAR, so
	 * applying before the scene begin is wiped the same frame. And it
	 * must run EVERY frame, not just on modified: the per-frame reset
	 * would otherwise revert a one-shot apply after a single frame.
	 * The set is a no-op while unchanged. */
	PVR_ApplyTextureMode();
	if (r_texturemode)
		r_texturemode->modified = false;
}

qboolean R_EndWorldRenderpass(void)
{
	return true;
}

void R_EndFrame(void)
{
	GFX_EndFrame();
}

void R_GetDrawableSize(int *width, int *height)
{
	*width = viddef.width;
	*height = viddef.height;
}

/*--------------------------------------------------------------------------
 * Palette
 *------------------------------------------------------------------------*/
void R_SetPalette(const unsigned char *palette)
{
	int step = (palette && palette[3] == 255 && palette[7] == 255 && palette[11] == 255)
		   ? 4 : 3;
	Palette_SetCurrent(palette, step);
	PVR_PaletteSetBank(PVR_PAL_BANK_STD, pal_current_rgba);
}

/*--------------------------------------------------------------------------
 * 2D drawing -- implemented in pvr_draw.c (R_DrawFindPic, StretchPic, etc.).
 *------------------------------------------------------------------------*/

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */