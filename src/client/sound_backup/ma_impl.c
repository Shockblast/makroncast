/*
 * Makroncast - ma_impl.c
 * 
 * Central Miniaudio Implementation for all platforms.
 */

#include "../header/client.h"

// Optimization flags for Dreamcast (decoding only)
#ifndef PLATFORM_PC
	#define MA_NO_DEVICE_IO
	#define MA_NO_THREADING
	#define MA_NO_RESOURCE_MANAGER
	#define MA_NO_NODE_GRAPH
	#define MA_NO_ENGINE
	#define MA_NO_GENERATION
	#define MA_NO_ENCODING
	
	#define MA_NO_RUNTIME_LINKING
	
	// We only need OGG for now
	#define MA_NO_WAV
	#define MA_NO_FLAC
	#define MA_NO_MP3
#endif

// 1. Miniaudio Implementation
#define MINIAUDIO_IMPLEMENTATION
#include "../../../deps/miniaudio/miniaudio.h"
