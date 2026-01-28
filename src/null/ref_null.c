#include "../client/vid/header/ref.h"

static void R_Null_BeginRegistration(const char *map) {}
static struct model_s *R_Null_RegisterModel(const char *name) { return NULL; }
static struct image_s *R_Null_RegisterSkin(const char *name) { return NULL; }
static void R_Null_SetSky(const char *name, float rotate, vec3_t axis) {}
static void R_Null_EndRegistration(void) {}
static void R_Null_RenderFrame(refdef_t *fd) {}
static struct image_s *R_Null_DrawFindPic(const char *name) { return NULL; }
static void R_Null_DrawGetPicSize(int *w, int *h, const char *name) { *w = 0; *h = 0; }
static void R_Null_DrawPicScaled(int x, int y, const char *pic, float factor) {}
static void R_Null_DrawStretchPic(int x, int y, int w, int h, const char *name) {}
static void R_Null_DrawCharScaled(int x, int y, int num, float scale) {}
static void R_Null_DrawTileClear(int x, int y, int w, int h, const char *name) {}
static void R_Null_DrawFill(int x, int y, int w, int h, int c) {}
static void R_Null_DrawFadeScreen(void) {}
static void R_Null_DrawStretchRaw(int x, int y, int w, int h, int cols, int rows, const byte *data, int bits) {}
static void R_Null_SetPalette(const unsigned char *palette) {}
static void R_Null_BeginFrame(float camera_separation) {}
static void R_Callback_EndFrame(void) {}
static qboolean R_Null_EndWorldRenderpass(void) { return true; }

static qboolean R_Null_Init(void) { return true; }
static void R_Null_Shutdown(void) {}

static int R_Null_PrepareForWindow(void) { return 0; }
static int R_Null_InitContext(void* sdl_window) { return 1; }
static void R_Null_GetDrawableSize(int* width, int* height) { *width = 640; *height = 480; }
static void R_Null_ShutdownContext(void) {}
static qboolean R_Null_IsVSyncActive(void) { return false; }

static void R_Null_CaptureBackground(void) {}
static void R_Null_DrawCapturedBackground(float level, qboolean dither) {}
static void R_Null_DrawLiveDitherOverlay(void) {}
static void R_Null_CaptureBackground_Cleanup(void) {}

refexport_t GetRefAPI(refimport_t rimp) {
	refexport_t re;

	memset(&re, 0, sizeof(re));

	re.api_version = API_VERSION;

	re.Init = R_Null_Init;
	re.Shutdown = R_Null_Shutdown;

	re.PrepareForWindow = R_Null_PrepareForWindow;
	re.InitContext = R_Null_InitContext;
	re.GetDrawableSize = R_Null_GetDrawableSize;
	re.ShutdownContext = R_Null_ShutdownContext;
	re.IsVSyncActive = R_Null_IsVSyncActive;

	re.BeginRegistration = R_Null_BeginRegistration;
	re.RegisterModel = R_Null_RegisterModel;
	re.RegisterSkin = R_Null_RegisterSkin;
	re.SetSky = R_Null_SetSky;
	re.EndRegistration = R_Null_EndRegistration;

	re.RenderFrame = R_Null_RenderFrame;

	re.DrawFindPic = R_Null_DrawFindPic;
	re.DrawGetPicSize = R_Null_DrawGetPicSize;
	re.DrawPicScaled = R_Null_DrawPicScaled;
	re.DrawStretchPic = R_Null_DrawStretchPic;
	re.DrawCharScaled = R_Null_DrawCharScaled;
	re.DrawTileClear = R_Null_DrawTileClear;
	re.DrawFill = R_Null_DrawFill;
	re.DrawFadeScreen = R_Null_DrawFadeScreen;

	re.DrawStretchRaw = R_Null_DrawStretchRaw;

	re.SetPalette = R_Null_SetPalette;
	re.BeginFrame = R_Null_BeginFrame;
	re.EndFrame = R_Callback_EndFrame;
	re.EndWorldRenderpass = R_Null_EndWorldRenderpass;

	re.CaptureBackground = R_Null_CaptureBackground;
	re.DrawCapturedBackground = R_Null_DrawCapturedBackground;
	re.DrawLiveDitherOverlay = R_Null_DrawLiveDitherOverlay;
	re.CaptureBackground_Cleanup = R_Null_CaptureBackground_Cleanup;

	return re;
}
