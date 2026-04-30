#include "../header/client.h"
#include "header/local.h"
#include "../../common/header/zone.h"

#define MINIAUDIO_IMPLEMENTATION
#include "../../../deps/miniaudio/miniaudio.h"

static qboolean miniaudio_initialized = false;
static ma_engine engine;

typedef struct {
	qboolean active;
	ma_audio_buffer buffer;
	ma_sound sound;
} channel_state_t;

static channel_state_t ch_state[MAX_CHANNELS];

qboolean Backend_Init(void)
{
	if (miniaudio_initialized) return true;

	Com_Printf("Initializing Miniaudio Backend...\n");

	ma_result result = ma_engine_init(NULL, &engine);
	if (result != MA_SUCCESS) {
		Com_Printf("Miniaudio Error: ma_engine_init failed with error code %d\n", result);
		return false;
	}

	// Verify device
	ma_device* pDevice = ma_engine_get_device(&engine);
	if (pDevice) {
		Com_Printf("Miniaudio: Using device '%s' (%d Hz, %d channels)\n", 
			pDevice->playback.name, pDevice->sampleRate, pDevice->playback.channels);
	} else {
		Com_Printf("Miniaudio Warning: No physical device associated with engine!\n");
	}

	// Tell the engine what we're using
	sound.speed = 44100;
	sound.channels = 2;
	sound.samplebits = 16;

	memset(ch_state, 0, sizeof(ch_state));
	miniaudio_initialized = true;
	sound_started = SS_KOS; // IMPORTANT: Tell the engine sound is now active
	return true;
}

void Backend_Shutdown(void)
{
	Com_Printf("Shutting down Miniaudio Backend...\n");
	if (miniaudio_initialized) {
		Backend_StopAllSounds();
		ma_engine_uninit(&engine);
		miniaudio_initialized = false;
	}
}

void Backend_ClearAudioMemory(void)
{
	// Handled directly by freeing sfxcache_t buffers
}

sfxcache_t *Backend_LoadSound(sfx_t *s, wavinfo_t *info, byte *data, int len)
{
	// Allocate sfxcache_t + raw PCM data
	sfxcache_t *sc = malloc(sizeof(sfxcache_t) + len);
	if (!sc) return NULL;
	
	sc->length = info->samples; 
	sc->speed = info->rate;
	sc->width = info->width;
	sc->stereo = (info->channels == 2) ? 1 : 0;
	
	// Copy the raw PCM data into our cache buffer
	memcpy(sc->data, data, len);
	
	return sc;
}

void Backend_FreeSound(sfx_t *s)
{
	if (!s || !s->cache) return;
	
	Z_Free(s->cache);
	s->cache = NULL;
}

void Backend_PlaySound(channel_t *ch)
{
	if (!ch) return;
	Com_Printf("MA: Backend_PlaySound entered for %s\n", ch->sfx ? ch->sfx->name : "NULL");

	if (!ch->sfx || !ch->sfx->cache || !miniaudio_initialized) {
		Com_Printf("MA Warning: Missing requirements for %s (cache: %p, init: %d)\n", 
			ch->sfx ? ch->sfx->name : "NULL", ch->sfx ? ch->sfx->cache : NULL, miniaudio_initialized);
		return;
	}
	
	int i = ch - channels;
	if (i < 0 || i >= MAX_CHANNELS) return;

	Backend_StopSound(ch); // Ensure any previous sound on this channel is freed
	
	sfxcache_t *sc = ch->sfx->cache;
	
	ma_format format = (sc->width == 2) ? ma_format_s16 : ma_format_u8;
	int num_channels = sc->stereo ? 2 : 1;
	
	// Miniaudio expects frame count (samples per channel)
	ma_uint64 frameCount = sc->length / num_channels;

	// Initialize a lightweight audio buffer referencing the raw PCM
	ma_audio_buffer_config buf_config = ma_audio_buffer_config_init(format, num_channels, frameCount, sc->data, NULL);
	buf_config.sampleRate = sc->speed;
	if (ma_audio_buffer_init(&buf_config, &ch_state[i].buffer) != MA_SUCCESS) {
		Com_Printf("MA Error: Failed to init buffer for %s\n", ch->sfx->name);
		return;
	}
	
	// Initialize the actual sound object
	if (ma_sound_init_from_data_source(&engine, &ch_state[i].buffer, 0, NULL, &ch_state[i].sound) != MA_SUCCESS) {
		Com_Printf("MA Error: Failed to init sound for %s\n", ch->sfx->name);
		ma_audio_buffer_uninit(&ch_state[i].buffer);
		return;
	}
	
	// Set 3D roll-off to be more permissive for Quake 2 units
	ma_sound_set_min_distance(&ch_state[i].sound, 1.0f);
	ma_sound_set_max_distance(&ch_state[i].sound, 10000.0f);

	// Apply 3D spatialization if this is an entity sound
	if (ch->entnum != 0) {
		ma_sound_set_position(&ch_state[i].sound, ch->origin[0], ch->origin[1], ch->origin[2]);
		ma_sound_set_spatialization_enabled(&ch_state[i].sound, MA_TRUE);
	} else {
		ma_sound_set_spatialization_enabled(&ch_state[i].sound, MA_FALSE);
	}
	
	// Set Quake 2 parameters
	ma_sound_set_volume(&ch_state[i].sound, (ch->master_vol / 255.0f) * s_volume->value);
	ma_sound_set_looping(&ch_state[i].sound, ch->looping != -1 ? MA_TRUE : MA_FALSE);
	
	ma_sound_start(&ch_state[i].sound);
	ch_state[i].active = true;

	// Always print this for now to debug
	Com_Printf("MA: Dispatching '%s' (vol %d/255) on channel %d\n", 
		ch->sfx->name, ch->master_vol, i);
}

void Backend_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume)
{
	if (!miniaudio_initialized) return;

	// Use a special channel (e.g., channel 31) for raw streaming
	int i = MAX_CHANNELS - 1;
	
	ma_format format = (width == 2) ? ma_format_s16 : ma_format_u8;
	ma_uint64 frameCount = samples;

	// Stop any previous raw sound
	if (ch_state[i].active) {
		ma_sound_stop(&ch_state[i].sound);
		ma_sound_uninit(&ch_state[i].sound);
		ma_audio_buffer_uninit(&ch_state[i].buffer);
		ch_state[i].active = false;
	}

	ma_audio_buffer_config buf_config = ma_audio_buffer_config_init(format, channels, frameCount, data, NULL);
	buf_config.sampleRate = rate;
	if (ma_audio_buffer_init(&buf_config, &ch_state[i].buffer) != MA_SUCCESS) return;
	
	if (ma_sound_init_from_data_source(&engine, &ch_state[i].buffer, 0, NULL, &ch_state[i].sound) != MA_SUCCESS) {
		ma_audio_buffer_uninit(&ch_state[i].buffer);
		return;
	}
	
	ma_sound_set_volume(&ch_state[i].sound, volume * s_volume->value);
	ma_sound_start(&ch_state[i].sound);
	ch_state[i].active = true;

	if (s_show->value)
		Com_Printf("MA: Raw stream %d samples, %d Hz\n", samples, rate);
}

void Backend_Update(void)
{
	if (!miniaudio_initialized) return;
	
	// Update Master Volume from Cvar
	ma_engine_set_volume(&engine, s_volume->value);

	// Update Listener 3D Position
	ma_engine_listener_set_position(&engine, 0, listener_origin[0], listener_origin[1], listener_origin[2]);
	ma_engine_listener_set_direction(&engine, 0, listener_forward[0], listener_forward[1], listener_forward[2]);
	ma_engine_listener_set_world_up(&engine, 0, listener_up[0], listener_up[1], listener_up[2]);
	
	// Update running sounds
	for (int i = 0; i < MAX_CHANNELS; i++) {
		if (ch_state[i].active) {
			channel_t *ch = &channels[i];
			
			// Update dynamic 3D positions for moving sounds
			if (ch->entnum != 0) {
				ma_sound_set_position(&ch_state[i].sound, ch->origin[0], ch->origin[1], ch->origin[2]);
			}
			
			// If sound naturally finished playing, cleanup
			if (ma_sound_at_end(&ch_state[i].sound)) {
				Backend_StopSound(ch);
			}
		}
	}
}

void Backend_StopAllSounds(void)
{
	if (!miniaudio_initialized) return;
	for (int i = 0; i < MAX_CHANNELS; i++) {
		if (ch_state[i].active) {
			Backend_StopSound(&channels[i]);
		}
	}
}

void Backend_StopSound(channel_t *ch)
{
	if (!ch || !miniaudio_initialized) return;
	
	int i = ch - channels;
	if (i < 0 || i >= MAX_CHANNELS) return;
	
	if (ch_state[i].active) {
		ma_sound_stop(&ch_state[i].sound);
		ma_sound_uninit(&ch_state[i].sound);
		ma_audio_buffer_uninit(&ch_state[i].buffer);
		ch_state[i].active = false;
	}
}

void S_LoadADPCM(char *name, wavinfo_t *info, void **data)
{
	// PC does not support Dreamcast ADPCM files
	*data = NULL;
}

int S_GetSoundRamStats(void)
{
	// Dummy RAM stats for PC overlay
	return 2097152;
}
