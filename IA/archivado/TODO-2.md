# Engine-Side Format Support (post-migration)

## Texture Formats

### `.dt` (stride) loader for Dreamcast
- **Location:** `src/backends/video/files/stb.c:588`
- **Status:** Stubbed (`image = NULL; /* .dt loading not yet implemented */`)
- **What:** Load NPOT textures in stride format for DC via GLdc
- **Blockers:** Tooling migration first (PNG→DT generation via `pvrtex` is already working)

### `.pvr` (VQ) loader
- **Status:** ✅ Already functional in `src/backends/video/files/pvr.c`
- **No work needed.**

### `.dds` (DXT) loader for PC
- **Status:** ✅ Already functional in `src/backends/video/files/dds.c`
- **No work needed.**

---

## Audio Formats

### ADPCM software decode for PC
- **Location:** `src/backends/sound/files/adpcm.c`
- **Status:** `S_LoadADPCM()` loads the file but does **not** decode 4-bit Yamaha ADPCM → 16-bit PCM
- **What:** Implement `ADPCM_Decode()` using `ymz_step()` from KallistiOS (`utils/wav2adpcm/wav2adpcm.c`, public domain by superctr)
- **Impact:** Without this, `.adpcm` files play as noise on PC (OpenAL receives ADPCM bitstream as PCM). On DC the AICA hardware decoder handles it natively.
- **Integration:**
  1. New file: `src/backends/sound/adpcm_decode.c` (shared, both platforms)
  2. `snd_openal_pc.c` calls `ADPCM_Decode()` before `alBufferData()`
  3. DC path unchanged (AICA hw decoder)
- **Blockers:** Tooling migration first (`.adpcm` generation via `wav2adpcm`)

---

## Notes
- The `r_retexturing` cvar chain is already functional on PC (DDS→PNG→WAL) and partial on DC (PVR→stubbed→WAL)
- `adpcm.o` is already in `objs_common.mk` — just needs the decode logic
- Reference decoder in KOS: `utils/wav2adpcm/wav2adpcm.c:65` (`ymz_step()` function)
