#include "../bridge_input.h"
#include "../../client/header/client.h"
#include "../../client/input/header/input.h"

/* 
 * Common Input CVars 
 */
static cvar_t *sensitivity;
static cvar_t *windowed_mouse;
static cvar_t *in_grab;

static cvar_t *joy_sensitivity;
static cvar_t *joy_yawspeed;
static cvar_t *joy_pitchspeed;
static cvar_t *joy_left_deadzone;
static cvar_t *joy_left_expo;
static cvar_t *joy_haptic_magnitude;

cvar_t *m_yaw;
cvar_t *m_pitch;

/* Internal State */
static float mouse_dx, mouse_dy;
static int   joy_x, joy_y;

/*
 ==============================================================================
 ENGINE INTERFACE (IN_*)
 ==============================================================================
 */

void IN_Init(void)
{
	sensitivity = Cvar_Get("sensitivity", "3", CVAR_ARCHIVE);
	windowed_mouse = Cvar_Get("windowed_mouse", "1", CVAR_USERINFO | CVAR_ARCHIVE);
	in_grab = Cvar_Get("in_grab", "2", CVAR_ARCHIVE);
	m_yaw = Cvar_Get("m_yaw", "0.022", CVAR_ARCHIVE);
	m_pitch = Cvar_Get("m_pitch", "0.022", CVAR_ARCHIVE);
	joy_sensitivity = Cvar_Get("joy_sensitivity", "1.0", CVAR_ARCHIVE);
	joy_yawspeed = Cvar_Get("joy_yawspeed", "140", CVAR_ARCHIVE);
	joy_pitchspeed = Cvar_Get("joy_pitchspeed", "100", CVAR_ARCHIVE);
	joy_left_deadzone = Cvar_Get("joy_left_deadzone", "0.15", CVAR_ARCHIVE);
	joy_left_expo = Cvar_Get("joy_left_expo", "1.5", CVAR_ARCHIVE);
	joy_haptic_magnitude = Cvar_Get("joy_haptic_magnitude", "1.0", CVAR_ARCHIVE);

	if (!Bridge_In_Init()) {
		Com_Printf("Input: Bridge initialization failed.\n");
	}
}

void IN_Shutdown(void)
{
	Bridge_In_Shutdown();
}

void IN_Update(void)
{
	input_state_t state;
	cvar_t *vid_fullscreen = Cvar_Get("vid_fullscreen", "0", CVAR_ARCHIVE);
	qboolean want_grab;
	extern void GLimp_GrabInput(qboolean grab);

	if (in_grab->value == 3) {
		want_grab = windowed_mouse->value ? true : false;
	} else {
		want_grab = (vid_fullscreen->value || in_grab->value == 1 ||
			(in_grab->value == 2 && windowed_mouse->value)) ? true : false;
	}
	GLimp_GrabInput(want_grab);
	
	/* Poll bridge for raw hardware data */
	Bridge_In_Update();
	Bridge_In_Read(&state);

	/* Accumulate deltas */
	mouse_dx += state.mouse_dx;
	mouse_dy += state.mouse_dy;
	joy_x = state.joy_x;
	joy_y = state.joy_y;
}

static float IN_ApplyExpo(float value, float deadzone, float expo) {
	float abs_v = fabsf(value);
	if (abs_v < deadzone) return 0;
	float normalized = (abs_v - deadzone) / (1.0f - deadzone);
	float result = powf(normalized, expo);
	return (value > 0) ? result : -result;
}

void IN_Move(usercmd_t *cmd)
{
	float jx, jy;

	/* 1. Process Mouse Movement */
	if (mouse_dx || mouse_dy) {
		cl.viewangles[YAW] -= m_yaw->value * mouse_dx * sensitivity->value;
		cl.viewangles[PITCH] += m_pitch->value * mouse_dy * sensitivity->value;
		mouse_dx = mouse_dy = 0;
	}

	/* 2. Process Joystick Movement */
	jx = IN_ApplyExpo(joy_x / 128.0f, joy_left_deadzone->value, joy_left_expo->value);
	jy = IN_ApplyExpo(joy_y / 128.0f, joy_left_deadzone->value, joy_left_expo->value);

	if (cls.key_dest == key_game) {
		cl.viewangles[YAW] -= jx * joy_yawspeed->value * cls.rframetime;
		cl.viewangles[PITCH] += jy * joy_pitchspeed->value * cls.rframetime;
	}

	/* Clamp pitch */
	if (cl.viewangles[PITCH] > 89) cl.viewangles[PITCH] = 89;
	if (cl.viewangles[PITCH] < -89) cl.viewangles[PITCH] = -89;
}

void In_FlushQueue(void) {}
void IN_GetClipboardText(char *out, size_t n) { if (n > 0) out[0] = 0; }
int  IN_SetClipboardText(const char *s) { return 0; }

/* PC Stubs for controller feedback/rumble */
void Controller_Rumble(const char *name, vec3_t source, qboolean from_player, unsigned int duration, unsigned short int volume)
{
}

void Haptic_Feedback(const char *name, int effect_volume, int effect_duration,
				int effect_delay, int effect_attack, int effect_fade,
				int effect_x, int effect_y, int effect_z, float effect_distance)
{
}
