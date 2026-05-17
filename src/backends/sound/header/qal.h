/*
 * Copyright (C) 2012 Yamagi Burmeister
 * Copyright (C) 2010 skuller.net
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307,
 * USA.
 *
 * =======================================================================
 *
 * Header file to the low level "qal" API implementation. This source file
 * was taken from Q2Pro and modified by the YQ2 authors.
 *
 * =======================================================================
 */

#ifdef USE_OPENAL

#ifndef _QAL_API_H_
 #define _QAL_API_H_

 #include <AL/al.h>
 #include <AL/alc.h>
#if !defined(__dreamcast__) && !defined(__sh__) && !defined(NO_ALEXT)
 #include <AL/alext.h>
 #include <AL/efx.h>
 #include "AL/efx-presets.h"
 #define USE_QAL_EFX
#endif


#ifndef LPALGENSOURCES
typedef void (AL_APIENTRY *LPALENABLE)(ALenum capability);
typedef void (AL_APIENTRY *LPALDISABLE)(ALenum capability);
typedef ALboolean (AL_APIENTRY *LPALISENABLED)(ALenum capability);
typedef const ALchar* (AL_APIENTRY *LPALGETSTRING)(ALenum param);
typedef void (AL_APIENTRY *LPALGETBOOLEANV)(ALenum param, ALboolean* data);
typedef void (AL_APIENTRY *LPALGETINTEGERV)(ALenum param, ALint* data);
typedef void (AL_APIENTRY *LPALGETFLOATV)(ALenum param, ALfloat* data);
typedef void (AL_APIENTRY *LPALGETDOUBLEV)(ALenum param, ALdouble* data);
typedef ALboolean (AL_APIENTRY *LPALGETBOOLEAN)(ALenum param);
typedef ALint (AL_APIENTRY *LPALGETINTEGER)(ALenum param);
typedef ALfloat (AL_APIENTRY *LPALGETFLOAT)(ALenum param);
typedef ALdouble (AL_APIENTRY *LPALGETDOUBLE)(ALenum param);
typedef ALenum (AL_APIENTRY *LPALGETERROR)(void);
typedef ALboolean (AL_APIENTRY *LPALISEXTENSIONPRESENT)(const ALchar* extname);
typedef void* (AL_APIENTRY *LPALGETPROCADDRESS)(const ALchar* fname);
typedef ALenum (AL_APIENTRY *LPALGETENUMVALUE)(const ALchar* ename);
typedef void (AL_APIENTRY *LPALLISTENERF)(ALenum param, ALfloat value);
typedef void (AL_APIENTRY *LPALLISTENER3F)(ALenum param, ALfloat v1, ALfloat v2, ALfloat v3);
typedef void (AL_APIENTRY *LPALLISTENERFV)(ALenum param, const ALfloat* values);
typedef void (AL_APIENTRY *LPALLISTENERI)(ALenum param, ALint value);
typedef void (AL_APIENTRY *LPALLISTENER3I)(ALenum param, ALint v1, ALint v2, ALint v3);
typedef void (AL_APIENTRY *LPALLISTENERIV)(ALenum param, const ALint* values);
typedef void (AL_APIENTRY *LPALGETLISTENERF)(ALenum param, ALfloat* value);
typedef void (AL_APIENTRY *LPALGETLISTENER3F)(ALenum param, ALfloat* v1, ALfloat* v2, ALfloat* v3);
typedef void (AL_APIENTRY *LPALGETLISTENERFV)(ALenum param, ALfloat* values);
typedef void (AL_APIENTRY *LPALGETLISTENERI)(ALenum param, ALint* value);
typedef void (AL_APIENTRY *LPALGETLISTENER3I)(ALenum param, ALint* v1, ALint* v2, ALint* v3);
typedef void (AL_APIENTRY *LPALGETLISTENERIV)(ALenum param, ALint* values);
typedef void (AL_APIENTRY *LPALGENSOURCES)(ALsizei n, ALuint* sources);
typedef void (AL_APIENTRY *LPALDELETESOURCES)(ALsizei n, const ALuint* sources);
typedef ALboolean (AL_APIENTRY *LPALISSOURCE)(ALuint sid);
typedef void (AL_APIENTRY *LPALSOURCEF)(ALuint sid, ALenum param, ALfloat value);
typedef void (AL_APIENTRY *LPALSOURCE3F)(ALuint sid, ALenum param, ALfloat v1, ALfloat v2, ALfloat v3);
typedef void (AL_APIENTRY *LPALSOURCEFV)(ALuint sid, ALenum param, const ALfloat* values);
typedef void (AL_APIENTRY *LPALSOURCEI)(ALuint sid, ALenum param, ALint value);
typedef void (AL_APIENTRY *LPALSOURCE3I)(ALuint sid, ALenum param, ALint v1, ALint v2, ALint v3);
typedef void (AL_APIENTRY *LPALSOURCEIV)(ALuint sid, ALenum param, const ALint* values);
typedef void (AL_APIENTRY *LPALGETSOURCEF)(ALuint sid, ALenum param, ALfloat* value);
typedef void (AL_APIENTRY *LPALGETSOURCE3F)(ALuint sid, ALenum param, ALfloat* v1, ALfloat* v2, ALfloat* v3);
typedef void (AL_APIENTRY *LPALGETSOURCEFV)(ALuint sid, ALenum param, ALfloat* values);
typedef void (AL_APIENTRY *LPALGETSOURCEI)(ALuint sid, ALenum param, ALint* value);
typedef void (AL_APIENTRY *LPALGETSOURCE3I)(ALuint sid, ALenum param, ALint* v1, ALint* v2, ALint* v3);
typedef void (AL_APIENTRY *LPALGETSOURCEIV)(ALuint sid, ALenum param, ALint* values);
typedef void (AL_APIENTRY *LPALSOURCEPLAYV)(ALsizei n, const ALuint* sids);
typedef void (AL_APIENTRY *LPALSOURCESTOPV)(ALsizei n, const ALuint* sids);
typedef void (AL_APIENTRY *LPALSOURCEREWINDV)(ALsizei n, const ALuint* sids);
typedef void (AL_APIENTRY *LPALSOURCEPAUSEV)(ALsizei n, const ALuint* sids);
typedef void (AL_APIENTRY *LPALSOURCEPLAY)(ALuint sid);
typedef void (AL_APIENTRY *LPALSOURCESTOP)(ALuint sid);
typedef void (AL_APIENTRY *LPALSOURCEREWIND)(ALuint sid);
typedef void (AL_APIENTRY *LPALSOURCEPAUSE)(ALuint sid);
typedef void (AL_APIENTRY *LPALSOURCEQUEUEBUFFERS)(ALuint sid, ALsizei n, const ALuint* bids);
typedef void (AL_APIENTRY *LPALSOURCEUNQUEUEBUFFERS)(ALuint sid, ALsizei n, ALuint* bids);
typedef void (AL_APIENTRY *LPALGENBUFFERS)(ALsizei n, ALuint* buffers);
typedef void (AL_APIENTRY *LPALDELETEBUFFERS)(ALsizei n, const ALuint* buffers);
typedef ALboolean (AL_APIENTRY *LPALISBUFFER)(ALuint bid);
typedef void (AL_APIENTRY *LPALBUFFERDATA)(ALuint bid, ALenum format, const ALvoid* data, ALsizei size, ALsizei freq);
typedef void (AL_APIENTRY *LPALBUFFERF)(ALuint bid, ALenum param, ALfloat value);
typedef void (AL_APIENTRY *LPALBUFFER3F)(ALuint bid, ALenum param, ALfloat v1, ALfloat v2, ALfloat v3);
typedef void (AL_APIENTRY *LPALBUFFERFV)(ALuint bid, ALenum param, const ALfloat* values);
typedef void (AL_APIENTRY *LPALBUFFERI)(ALuint bid, ALenum param, ALint value);
typedef void (AL_APIENTRY *LPALBUFFER3I)(ALuint bid, ALenum param, ALint v1, ALint v2, ALint v3);
typedef void (AL_APIENTRY *LPALBUFFERIV)(ALuint bid, ALenum param, const ALint* values);
typedef void (AL_APIENTRY *LPALGETBUFFERF)(ALuint bid, ALenum param, ALfloat* value);
typedef void (AL_APIENTRY *LPALGETBUFFER3F)(ALuint bid, ALenum param, ALfloat* v1, ALfloat* v2, ALfloat* v3);
typedef void (AL_APIENTRY *LPALGETBUFFERFV)(ALuint bid, ALenum param, ALfloat* values);
typedef void (AL_APIENTRY *LPALGETBUFFERI)(ALuint bid, ALenum param, ALint* value);
typedef void (AL_APIENTRY *LPALGETBUFFER3I)(ALuint bid, ALenum param, ALint* v1, ALint* v2, ALint* v3);
typedef void (AL_APIENTRY *LPALGETBUFFERIV)(ALuint bid, ALenum param, ALint* values);
typedef void (AL_APIENTRY *LPALDOPPLERFACTOR)(ALfloat value);
typedef void (AL_APIENTRY *LPALDOPPLERVELOCITY)(ALfloat value);
typedef void (AL_APIENTRY *LPALSPEEDOFSOUND)(ALfloat value);
typedef void (AL_APIENTRY *LPALDISTANCEMODEL)(ALenum distanceModel);
#endif

#ifndef LPALGENFILTERS
typedef void (AL_APIENTRY *LPALGENFILTERS)(ALsizei n, ALuint* filters);
typedef void (AL_APIENTRY *LPALDELETEFILTERS)(ALsizei n, const ALuint* filters);
typedef ALboolean (AL_APIENTRY *LPALISFILTER)(ALuint fid);
typedef void (AL_APIENTRY *LPALFILTERI)(ALuint fid, ALenum param, ALint value);
typedef void (AL_APIENTRY *LPALFILTERIV)(ALuint fid, ALenum param, const ALint* values);
typedef void (AL_APIENTRY *LPALFILTERF)(ALuint fid, ALenum param, ALfloat value);
typedef void (AL_APIENTRY *LPALFILTERFV)(ALuint fid, ALenum param, const ALfloat* values);
typedef void (AL_APIENTRY *LPALGETFILTERI)(ALuint fid, ALenum param, ALint* value);
typedef void (AL_APIENTRY *LPALGETFILTERIV)(ALuint fid, ALenum param, ALint* values);
typedef void (AL_APIENTRY *LPALGETFILTERF)(ALuint fid, ALenum param, ALfloat* value);
typedef void (AL_APIENTRY *LPALGETFILTERFV)(ALuint fid, ALenum param, ALfloat* values);
typedef void (AL_APIENTRY *LPALGENEFFECTS)(ALsizei n, ALuint* effects);
typedef void (AL_APIENTRY *LPALDELETEEFFECTS)(ALsizei n, const ALuint* effects);
typedef ALboolean (AL_APIENTRY *LPALISEFFECT)(ALuint eid);
typedef void (AL_APIENTRY *LPALEFFECTI)(ALuint eid, ALenum param, ALint value);
typedef void (AL_APIENTRY *LPALEFFECTIV)(ALuint eid, ALenum param, const ALint* values);
typedef void (AL_APIENTRY *LPALEFFECTF)(ALuint eid, ALenum param, ALfloat value);
typedef void (AL_APIENTRY *LPALEFFECTFV)(ALuint eid, ALenum param, const ALfloat* values);
typedef void (AL_APIENTRY *LPALGETEFFECTI)(ALuint eid, ALenum param, ALint* value);
typedef void (AL_APIENTRY *LPALGETEFFECTIV)(ALuint eid, ALenum param, ALint* values);
typedef void (AL_APIENTRY *LPALGETEFFECTF)(ALuint eid, ALenum param, ALfloat* value);
typedef void (AL_APIENTRY *LPALGETEFFECTFV)(ALuint eid, ALenum param, ALfloat* values);
typedef void (AL_APIENTRY *LPALGENAUXILIARYEFFECTSLOTS)(ALsizei n, ALuint* aslots);
typedef void (AL_APIENTRY *LPALDELETEAUXILIARYEFFECTSLOTS)(ALsizei n, const ALuint* aslots);
typedef ALboolean (AL_APIENTRY *LPALISAUXILIARYEFFECTSLOT)(ALuint aslot);
typedef void (AL_APIENTRY *LPALAUXILIARYEFFECTSLOTI)(ALuint aslot, ALenum param, ALint value);
typedef void (AL_APIENTRY *LPALAUXILIARYEFFECTSLOTIV)(ALuint aslot, ALenum param, const ALint* values);
typedef void (AL_APIENTRY *LPALAUXILIARYEFFECTSLOTF)(ALuint aslot, ALenum param, ALfloat value);
typedef void (AL_APIENTRY *LPALAUXILIARYEFFECTSLOTFV)(ALuint aslot, ALenum param, const ALfloat* values);
typedef void (AL_APIENTRY *LPALGETAUXILIARYEFFECTSLOTI)(ALuint aslot, ALenum param, ALint* value);
typedef void (AL_APIENTRY *LPALGETAUXILIARYEFFECTSLOTIV)(ALuint aslot, ALenum param, ALint* values);
typedef void (AL_APIENTRY *LPALGETAUXILIARYEFFECTSLOTF)(ALuint aslot, ALenum param, ALfloat* value);
typedef void (AL_APIENTRY *LPALGETAUXILIARYEFFECTSLOTFV)(ALuint aslot, ALenum param, ALfloat* values);
#endif

/* Function pointers used to tie
*  the qal API to the OpenAL API */
extern LPALENABLE qalEnable;
extern LPALDISABLE qalDisable;
extern LPALISENABLED qalIsEnabled;
extern LPALGETSTRING qalGetString;
extern LPALGETBOOLEANV qalGetBooleanv;
extern LPALGETINTEGERV qalGetIntegerv;
extern LPALGETFLOATV qalGetFloatv;
extern LPALGETDOUBLEV qalGetDoublev;
extern LPALGETBOOLEAN qalGetBoolean;
extern LPALGETINTEGER qalGetInteger;
extern LPALGETFLOAT qalGetFloat;
extern LPALGETDOUBLE qalGetDouble;
extern LPALGETERROR qalGetError;
extern LPALISEXTENSIONPRESENT qalIsExtensionPresent;
extern LPALGETPROCADDRESS qalGetProcAddress;
extern LPALGETENUMVALUE qalGetEnumValue;
extern LPALLISTENERF qalListenerf;
extern LPALLISTENER3F qalListener3f;
extern LPALLISTENERFV qalListenerfv;
extern LPALLISTENERI qalListeneri;
extern LPALLISTENER3I qalListener3i;
extern LPALLISTENERIV qalListeneriv;
extern LPALGETLISTENERF qalGetListenerf;
extern LPALGETLISTENER3F qalGetListener3f;
extern LPALGETLISTENERFV qalGetListenerfv;
extern LPALGETLISTENERI qalGetListeneri;
extern LPALGETLISTENER3I qalGetListener3i;
extern LPALGETLISTENERIV qalGetListeneriv;
extern LPALGENSOURCES qalGenSources;
extern LPALDELETESOURCES qalDeleteSources;
extern LPALISSOURCE qalIsSource;
extern LPALSOURCEF qalSourcef;
extern LPALSOURCE3F qalSource3f;
extern LPALSOURCEFV qalSourcefv;
extern LPALSOURCEI qalSourcei;
extern LPALSOURCE3I qalSource3i;
extern LPALSOURCEIV qalSourceiv;
extern LPALGETSOURCEF qalGetSourcef;
extern LPALGETSOURCE3F qalGetSource3f;
extern LPALGETSOURCEFV qalGetSourcefv;
extern LPALGETSOURCEI qalGetSourcei;
extern LPALGETSOURCE3I qalGetSource3i;
extern LPALGETSOURCEIV qalGetSourceiv;
extern LPALSOURCEPLAYV qalSourcePlayv;
extern LPALSOURCESTOPV qalSourceStopv;
extern LPALSOURCEREWINDV qalSourceRewindv;
extern LPALSOURCEPAUSEV qalSourcePausev;
extern LPALSOURCEPLAY qalSourcePlay;
extern LPALSOURCESTOP qalSourceStop;
extern LPALSOURCEREWIND qalSourceRewind;
extern LPALSOURCEPAUSE qalSourcePause;
extern LPALSOURCEQUEUEBUFFERS qalSourceQueueBuffers;
extern LPALSOURCEUNQUEUEBUFFERS qalSourceUnqueueBuffers;
extern LPALGENBUFFERS qalGenBuffers;
extern LPALDELETEBUFFERS qalDeleteBuffers;
extern LPALISBUFFER qalIsBuffer;
extern LPALBUFFERDATA qalBufferData;
extern LPALBUFFERF qalBufferf;
extern LPALBUFFER3F qalBuffer3f;
extern LPALBUFFERFV qalBufferfv;
extern LPALBUFFERI qalBufferi;
extern LPALBUFFER3I qalBuffer3i;
extern LPALBUFFERIV qalBufferiv;
extern LPALGETBUFFERF qalGetBufferf;
extern LPALGETBUFFER3F qalGetBuffer3f;
extern LPALGETBUFFERFV qalGetBufferfv;
extern LPALGETBUFFERI qalGetBufferi;
extern LPALGETBUFFER3I qalGetBuffer3i;
extern LPALGETBUFFERIV qalGetBufferiv;
extern LPALDOPPLERFACTOR qalDopplerFactor;
extern LPALDOPPLERVELOCITY qalDopplerVelocity;
extern LPALSPEEDOFSOUND qalSpeedOfSound;
extern LPALDISTANCEMODEL qalDistanceModel;
extern LPALGENFILTERS qalGenFilters;
extern LPALFILTERI qalFilteri;
extern LPALFILTERF qalFilterf;
extern LPALDELETEFILTERS qalDeleteFilters;
extern LPALGENEFFECTS qalGenEffects;
extern LPALEFFECTF qalEffectf;
extern LPALEFFECTI qalEffecti;
extern LPALEFFECTFV qalEffectfv;
extern LPALAUXILIARYEFFECTSLOTI qalAuxiliaryEffectSloti;
extern LPALGENAUXILIARYEFFECTSLOTS qalGenAuxiliaryEffectSlots;
extern LPALDELETEAUXILIARYEFFECTSLOTS qalDeleteAuxiliaryEffectSlots;
extern LPALDELETEEFFECTS qalDeleteEffects;

/*
 * Gives information over the OpenAL
 * implementation and it's state
 */
void AL_SoundInfo(void);

/*
 * Checks if the output device is still connected. Returns true
 * if it is, false otherwise. Should be called every frame, if
 * disconnected a 'snd_restart' is injected after waiting for 50
 * frame.
 *
 * This is mostly a work around for broken Sound driver. For
 * example the _good_ Intel display driver for Windows 10
 * destroys the DisplayPort sound device when the display
 * resolution changes and recreates it after an unspecified
 * amount of time...
 */
qboolean AL_RecoverLostDevice();

/*
 * Loads the OpenAL shared lib, creates
 * a context and device handle.
 */
qboolean AL_Lib_Init(void);

/*
 * Shuts OpenAL down, frees all context and
 * device handles and unloads the shared lib.
 */
void AL_Lib_Shutdown(void);

#endif /* _QAL_API_H_ */
#endif /* USE_OPENAL */
