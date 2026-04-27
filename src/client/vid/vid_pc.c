#include "raylib.h"
#include "../../common/header/common.h"
#include "ref.h"

float glimp_refreshRate = 60.0f;

void GLimp_AppActivate(qboolean active) {}

qboolean GLimp_Init(void) {
	Com_Printf("-------- vid initialization --------\n");
	Com_Printf("PC Raylib video initialization\n");
	Com_Printf("------------------------------------\n\n");
	return true;
}

void GLimp_Shutdown(void) {
	if (IsWindowReady()) CloseWindow();
}

qboolean GLimp_InitGraphics(int fullscreen, int *pwidth, int *pheight) {
	if (!IsWindowReady()) {
		InitWindow(*pwidth, *pheight, "Makroncast PC Debug");
		SetTargetFPS(60);
	}

	if (re.PrepareForWindow() == -1) return false;

	viddef.width = *pwidth;
	viddef.height = *pheight;

	if (!re.InitContext(NULL)) return false;

	return true;
}

extern void Sys_PollInput(void);

void GLimp_EndFrame(void) {
	Sys_PollInput();

	if (WindowShouldClose()) {
		Sys_Quit();
	}
}

void GLimp_ShutdownGraphics(void) {}

float GLimp_GetRefreshRate(void) { return 60.0f; }

int GLimp_GetFrameworkVersion(void) { return 1; }

/* Input functions are now in input/raylib.c */

/* Missing Renderer Symbols */
void RI_EndRegistration(void) {}

/* Maple/DC Specific globals that shouldn't be in PC but are used in common code */
int joy_current_lbls = 0;
qboolean joy_altselector_pressed = false;
