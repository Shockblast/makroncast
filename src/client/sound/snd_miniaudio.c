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

// Raw streaming for cinematics
static qboolean raw_active = false;
static ma_audio_buffer raw_buffer;
static ma_sound raw_sound;
static int raw_rate = 22050;

qboolean Backend_Init(void)
{
	if (miniaudio_initialized) return true;

	Com_Printf("Initializing Miniaudio Backend...\n");

	ma_engine_config config = ma_engine_config_init();
	config.pResourceManager = NULL; // Use default
	config.noAutoStart = MA_FALSE;

	ma_result result = ma_engine_init(&config, &engine);
	if (result != MA_SUCCESS) {
		Com_Printf("MA Error: Failed to initialize audio engine (Result: %d)\n", result);
		return false;
	}

	// Force start just in case autoStart didn't work
	ma_engine_start(&engine);

	ma_device* pDevice = ma_engine_get_device(&engine);
	if (pDevice) {
		Com_Printf("Miniaudio: Engine initialized. Device: %s, Rate: %dHz, Channels: %d\n", 
				pDevice->playback.name, pDevice->sampleRate, pDevice->playback.channels);
	} else {
		Com_Printf("Miniaudio: Engine initialized (No device info available)\n");
	}

	// Tell the engine what we're using based on configured cvars
	sound.speed = s_khz->value * 1000;
	sound.channels = 2;
	sound.samplebits = s_loadas8bit->value ? 8 : 16;

	memset(ch_state, 0, sizeof(ch_state));
	miniaudio_initialized = true;
	// In Makroncast, SS_KOS is used as the generic "sound started" flag
	sound_started = SS_KOS; 
	
	Com_Printf("Miniaudio: Backend initialized using device: %s (%dHz, %d channels)\n", 
			pDevice->playback.name, pDevice->sampleRate, pDevice->playback.channels);
	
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
	// Makroncast: Use the unified memory manager with TAG_SOUND
	sfxcache_t *sc = Z_TagMalloc(sizeof(sfxcache_t) + len, TAG_SOUND);
	
	if (!sc) {
		Com_Printf("Backend_LoadSound: Failed to allocate %d bytes for %s\n", len, s->name);
		return NULL;
	}

	sc->length = info->samples; 
	sc->loopstart = info->loopstart;
	sc->speed = info->rate;
	sc->width = info->width;
	sc->stereo = info->channels - 1;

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

	if (!ch->sfx || !ch->sfx->cache || !miniaudio_initialized) {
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
	
	// Apply 3D spatialization if this is an entity sound (not -1 and not 0)
	if (ch->entnum == -1 || ch->dist_mult <= 0) {
		ma_sound_set_spatialization_enabled(&ch_state[i].sound, MA_FALSE);
	} else {
		ma_sound_set_spatialization_enabled(&ch_state[i].sound, MA_TRUE);
		ma_sound_set_attenuation_model(&ch_state[i].sound, ma_attenuation_model_linear);
		
		// Quake uses Z-up, Miniaudio default is Y-up.
		// We map them to ensure spatialization is intuitive.
		float sx = ch->origin[0], sy = ch->origin[1], sz = ch->origin[2];
		if (sx != sx || sy != sy || sz != sz) { sx = sy = sz = 0.0f; } // NaN safety
		ma_sound_set_position(&ch_state[i].sound, sx, sz, -sy); 

		// In Quake 2, dist_mult is attenuation / 1000.0 or 2000.0
		ma_sound_set_min_distance(&ch_state[i].sound, 128.0f);
		ma_sound_set_max_distance(&ch_state[i].sound, 8192.0f);
		ma_sound_set_rolloff(&ch_state[i].sound, 1.0f); 
	}
	
	// Miniaudio applies engine volume * sound volume.
	float vol = (ch->master_vol / 255.0f);
	if (ch->entnum == -1) vol *= 0.8f; 
	
	ma_sound_set_volume(&ch_state[i].sound, vol);
	ma_sound_set_looping(&ch_state[i].sound, ch->looping != -1 ? MA_TRUE : MA_FALSE);
	
	if (s_show->value) {
		Com_Printf("Backend_PlaySound: %s (ch=%d, vol=%.2f, dist_mult=%.4f, frames=%d)\n", 
				ch->sfx->name, i, vol, ch->dist_mult, (int)frameCount);
	}

	ma_sound_start(&ch_state[i].sound);
	ch_state[i].active = true;
}

static ma_pcm_rb raw_rb;

static ma_result raw_ds_read(ma_data_source* pDataSource, void* pFramesOut, ma_uint64 frameCount, ma_uint64* pFramesRead)
{
	ma_uint32 framesToRead = (ma_uint32)frameCount;
	void* pReadBuffer;
	if (ma_pcm_rb_acquire_read(&raw_rb, &framesToRead, &pReadBuffer) == MA_SUCCESS) {
		memcpy(pFramesOut, pReadBuffer, framesToRead * ma_get_bytes_per_frame(ma_format_s16, 2));
		ma_pcm_rb_commit_read(&raw_rb, framesToRead);
		*pFramesRead = framesToRead;
		return MA_SUCCESS;
	}
	*pFramesRead = 0;
	return MA_SUCCESS; // Just return success with 0 frames to avoid stopping
}

static ma_result raw_ds_get_format(ma_data_source* pDataSource, ma_format* pFormat, ma_uint32* pChannels, ma_uint32* pSampleRate, ma_channel* pChannelMap, size_t channelMapCap)
{
	*pFormat = ma_format_s16;
	*pChannels = 2;
	*pSampleRate = raw_rate;
	return MA_SUCCESS;
}

static ma_data_source_vtable raw_ds_vtable = {
	raw_ds_read,
	NULL,
	raw_ds_get_format,
	NULL,
	NULL,
	NULL
};

static ma_data_source_base raw_ds;

void Backend_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume)
{
	if (!miniaudio_initialized) return;

	if (!raw_active) {
		raw_rate = rate;
		// Initialize ring buffer for 8 seconds to be very safe
		if (ma_pcm_rb_init(ma_format_s16, 2, rate * 8, NULL, NULL, &raw_rb) == MA_SUCCESS) {
			ma_data_source_config ds_config = ma_data_source_config_init();
			ds_config.vtable = &raw_ds_vtable;
			if (ma_data_source_init(&ds_config, &raw_ds) == MA_SUCCESS) {
				if (ma_sound_init_from_data_source(&engine, &raw_ds, MA_SOUND_FLAG_NO_SPATIALIZATION, NULL, &raw_sound) == MA_SUCCESS) {
					ma_sound_start(&raw_sound);
					raw_active = true;
				}
			}
		}
	}

	if (raw_active) {
		// If the sound finished (due to buffer underrun), restart it
		if (ma_sound_at_end(&raw_sound)) {
			ma_sound_seek_to_pcm_frame(&raw_sound, 0);
			ma_sound_start(&raw_sound);
		}

		ma_uint32 framesToWrite = samples;
		const byte* pSrc = data;
		
		while (framesToWrite > 0) {
			ma_uint32 framesAcquired = framesToWrite;
			void* pWriteBuffer;
			if (ma_pcm_rb_acquire_write(&raw_rb, &framesAcquired, &pWriteBuffer) == MA_SUCCESS) {
				if (framesAcquired > 0) {
					if (width == 1) {
						// Convert 8-bit unsigned to 16-bit signed
						short* pOut = (short*)pWriteBuffer;
						for (ma_uint32 i = 0; i < framesAcquired * channels; i++) {
							pOut[i] = (short)((pSrc[i] - 128) << 8);
						}
					} else {
						// Direct copy for 16-bit
						memcpy(pWriteBuffer, pSrc, framesAcquired * width * channels);
					}
					
					ma_pcm_rb_commit_write(&raw_rb, framesAcquired);
					pSrc += framesAcquired * width * channels;
					framesToWrite -= framesAcquired;
				} else {
					break; 
				}
			} else {
				break;
			}
		}
		ma_sound_set_volume(&raw_sound, volume * s_volume->value);
	}
}

void Backend_Update(void)
{
	if (!miniaudio_initialized) return;
	
	// Update listener state
	float lx = listener_origin[0], ly = listener_origin[1], lz = listener_origin[2];
	if (lx != lx || ly != ly || lz != lz) { lx = ly = lz = 0.0f; } // NaN safety
	ma_engine_listener_set_position(&engine, 0, lx, lz, -ly);
	
	float fx = listener_forward[0], fy = listener_forward[1], fz = listener_forward[2];
	if (fx != fx || fy != fy || fz != fz) { fx = 1.0f; fy = fz = 0.0f; }
	ma_engine_listener_set_direction(&engine, 0, fx, fz, -fy);
	
	float ux = listener_up[0], uy = listener_up[1], uz = listener_up[2];
	if (ux != ux || uy != uy || uz != uz) { ux = uy = 0.0f; uz = 1.0f; }
	ma_engine_listener_set_world_up(&engine, 0, ux, uz, -uy);

	// Update Master Volume from Cvar
	ma_engine_set_volume(&engine, s_volume->value);

	// Update all active channels
	for (int i = 0; i < MAX_CHANNELS; i++) {
		if (ch_state[i].active) {
			channel_t *ch = &channels[i];
			
			// Update dynamic 3D positions for moving sounds (not menu, not world)
			if (ch->entnum != -1 && ch->entnum != 0) {
				float ex = ch->origin[0], ey = ch->origin[1], ez = ch->origin[2];
				if (ex == ex && ey == ey && ez == ez) { // NaN safety
					ma_sound_set_position(&ch_state[i].sound, ex, ez, -ey);
				}
			}
			
			// Force stop if we are past the expiration time (safety for PC)
			// We rely primarily on ma_sound_at_end() for precision.
			// The paintedtime (realtime) check is removed for PC because 
			// audio thread latency can cause it to trigger before the 
			// sound actually finishes playing in the real world.
			if (ma_sound_at_end(&ch_state[i].sound)) {
				Backend_StopSound(ch);
			}
		}
	}

	static int update_count = 0;
	if (s_show->value && (++update_count % 100 == 0)) {
		int active_count = 0;
		for (int i=0; i<MAX_CHANNELS; i++) if (ch_state[i].active) active_count++;
		Com_Printf("Backend_Update: heartbeat (realtime=%d, active=%d)\n", paintedtime, active_count);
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

	if (raw_active) {
		ma_sound_stop(&raw_sound);
		ma_sound_uninit(&raw_sound);
		ma_data_source_uninit(&raw_ds);
		ma_pcm_rb_uninit(&raw_rb);
		raw_active = false;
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
