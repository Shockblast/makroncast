# Plan: Reestructuración del Backend de Sonido

## Objetivo

Separar responsabilidades mezcladas en el backend de sonido, organizando por dominio:
- `sfx/` — reproducción de efectos
- `mus/` — música
- `files/` — loaders de formatos
- `AL/` — OpenAL común (PC + DC)

---

## Estado Actual

| Archivo | Problema |
|---------|----------|
| `ogg.c` | Mezcla SFX (`OGG_LoadAsWav`) y OST (`OGG_InitTrackList`, `OGG_PlayTrack`) |
| `snd_openal_common.c` | Mezcla OST streaming (`Bridge_Mus_*`) y shared SFX (`Bridge_Snd_Update`) |
| `snd_openal_pc.c` | Mezcla SFX (`AL_UploadSfx`), PC init, raw samples |
| `snd_openal_dc.c` | SFX upload + DC init mezclados |
| `adpcm_pc.c`, `adpcm_ost.c` | Decode lógico suelto |
| `snd_main.c` | Dispatcher SFX (`Bridge_Snd_*`) |
| `snd_null.c` | Stub SFX |
| `snd_qal.c` | OpenAL function pointers |

---

## Estructura Propuesta

```
src/backends/sound/
├── snd_main.c          # dispatcher Bridge_Snd_*
├── snd_null.c          # stub backend
├── snd_cvar.c          # central registration for all s_* + s_mus_* cvars
├── sfx/
│   └── sfx_main.c      # AL_UploadSfx (PC + DC, #ifdef PLATFORM_PC)
├── music/
│   ├── music_main.c    # track scanning + Bridge_Mus_Play/Stop/Update
│   │                   #   (was ogg.c music parts + Bridge_Mus_*)
│   └── music_null.c    # stub (was ogg_null.c)
├── files/
│   ├── adpcm.c         # S_LoadADPCM (solo metadata)
│   ├── wav.c           # GetWavinfo
│   └── ogg.c           # OGG_LoadAsWav
├── deco/
│   ├── adpcm_sfx.c     # ADPCM_Decode (buffer-to-buffer, was adpcm_pc.c)
│   ├── adpcm_sfx.h     # public header for ADPCM_Decode
│   ├── adpcm_music.c   # ADPCM_Music_Load (file+decode, was adpcm_ost.c)
│   ├── adpcm_music.h   # public header (was adpcm_ost.h)
│   ├── stb_vorbis.c    # decoder library
│   └── vorbis.h
├── AL/
│   ├── al_main.c       # Bridge_Snd_Update (listener), init
│   │                   #   (was snd_openal_common.c listener part)
│   ├── al_pc.c         # PC platform init / AL_Platform_Update
│   ├── al_dc.c         # DC platform init / AL_Platform_Update
│   ├── al_common.h     # shared OpenAL declarations (was snd_openal_common.h)
│   ├── qal.c           # OpenAL function pointer dispatch (was snd_qal.c)
│   └── qal.h           # (was snd_qal.h)
└── header/
    ├── local.h         # shared types (sfxcache_t, externs)
    └── bridge_sound.h  # Bridge interface
```

---

## Plan de Migración (Incremental)

### Fase 1: Crear `deco/` y mover decodificadores
1. Crear `deco/adpcm_sfx.c` + `deco/adpcm_sfx.h` ← `adpcm_pc.c` (extraer su extern a header nuevo)
2. Crear `deco/adpcm_mus.c` + `deco/adpcm_mus.h` ← `adpcm_ost.c` + `header/adpcm_ost.h`
3. Mover `stb_vorbis.c` + `vorbis.h` de `files/` a `deco/`

### Fase 2: Separar música de OGG/SFX
4. Crear `mus/mus_main.c`:
   - Mover `Bridge_Mus_*` desde `snd_openal_common.c`
   - Mover track scanning + play/stop desde `ogg.c` (`OGG_InitTrackList`, `OGG_PlayTrack`, etc.)
   - Renombrar `ogg_tracks[]` → `music_tracks[]`
   - Renombrar `OGG_*` internos a `Music_*` o `MUS_*`
5. Crear `mus/mus_null.c` ← `ogg_null.c`
6. `files/ogg.c` se reduce a solo `OGG_LoadAsWav` (SFX)

### Fase 3: Separar SFX de init
7. Crear `sfx/sfx_main.c`:
   - Mover `AL_UploadSfx`, `AL_DeleteSfx`, `AL_RawSamples` desde `snd_openal_pc.c` y `snd_openal_dc.c`
   - Usar `#ifdef PLATFORM_PC` para ADPCM decode (PC) vs raw (DC)
   - Mover `AL_Common_GetFormat` desde `snd_openal_common.c`

### Fase 4: Separar OpenAL común + platform
8. Crear `AL/al_main.c`:
   - Mover `Bridge_Snd_Update` (listener) desde `snd_openal_common.c`
9. Crear `AL/qal.c` + `AL/qal.h` ← `snd_qal.c` + `header/qal.h`
9. Crear `AL/al_common.h` ← `header/snd_openal_common.h` (renombrar y mover)
10. Crear `AL/al_pc.c`:
    - Mover init + `AL_Platform_Update` desde `snd_openal_pc.c`
11. Crear `AL/al_dc.c`:
    - Mover init + `AL_Platform_Update` desde `snd_openal_dc.c`

### Fase 5: Centralizar cvars en `snd_cvar.c`
12. Crear `snd_cvar.c` con todos los `s_*` y `s_mus_*`:
    - Mover desde `sound.c` frontend: `s_volume`, `s_khz`, `s_loadas8bit`, `s_mixahead`, `s_show`, `s_ambient`, `s_underwater`, `s_underwater_gain_hf`, `s_doppler`, `s_ps_sorting`, `s_reverb_preset`, `s_occlusion_strength`, `s_feedback_kind`, `s_bsp_soundpos`, `s_adpcm`
    - Mover desde `ogg.c` renombrando a `s_mus_*`: `ogg_enable` → `s_mus`, `ogg_shuffle` → `s_mus_shuffle`, `ogg_volume` → `s_mus_volume`, `ogg_ignoretrack0` → `s_mus_ignoretrack0`, `ogg_pausewithgame` → `s_mus_pausewithgame`
    - Externs se declaran en `header/local.h`
13. Remover registraciones huérfanas de `sound.c` y `ogg.c`

### Fase 6: Build system
13. Actualizar `objs_common.mk`, `objs_pc.mk`, `objs_dreamcast.mk`
14. Verificar build PC + DC

### Fase 7: Cleanup
15. Eliminar `snd_openal_common.c`, `snd_openal_pc.c`, `snd_openal_dc.c`
16. Eliminar `snd_qal.c`, `header/qal.h` (reemplazados por `AL/qal.c` + `AL/qal.h`)
17. Eliminar `header/snd_openal_common.h` (reemplazado por `AL/al_common.h`)
18. Eliminar `header/adpcm_ost.h` (reemplazado por `deco/adpcm_mus.h`)
19. Eliminar `ogg_null.c` (reemplazado por `mus/mus_null.c`)
20. Parchar includes relativos en todos los archivos movidos

---

## Notas

- **No modificar** `yquake2/src/` — solo se tocan archivos en `src/backends/sound/` y `src/client/sound/`
- Los includes relativos (`"../header/client.h"`, etc.) se actualizan según nueva profundidad
- `local.h` sigue siendo el header compartido de tipos (sfxcache_t, externs)
- El frontend (`src/client/sound/sound.c`) no se toca — llama a `S_LoadADPCM`, `AL_UploadSfx`, `Bridge_*`
- `snd_main.c` y `snd_null.c` quedan en la raíz de `sound/` (entry point del engine)
