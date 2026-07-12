#include "al_common.h"
#include "../../backends/bridge_sound.h"
#include "../../client/sound/header/local.h"

void Bridge_Snd_Update(void)
{
	alListener3f(AL_POSITION, AL_UnpackVector(listener_origin));

	ALfloat orientation[] = {
		-listener_forward[1], listener_forward[2], -listener_forward[0],
		-listener_up[1], listener_up[2], -listener_up[0]
	};
	alListenerfv(AL_ORIENTATION, orientation);

	AL_Platform_Update();
}

void Bridge_Snd_Paint(void *buffer, int samples)
{
}

void Bridge_Snd_Submit(void)
{
}
