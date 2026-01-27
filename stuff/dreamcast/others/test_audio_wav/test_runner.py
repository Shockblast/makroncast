
import os
import subprocess
import wave
import struct

import os
import subprocess
import wave
import struct

# Robust Path Handling: Base everything on the script's actual location
SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
SOUNDS_DIR = os.path.join(SCRIPT_DIR, "sound") 
OUTPUT_DIR = os.path.join(SCRIPT_DIR, "output")
FAILED_DIR = os.path.join(SCRIPT_DIR, "failed_info")

os.makedirs(OUTPUT_DIR, exist_ok=True)
os.makedirs(FAILED_DIR, exist_ok=True)

def inspect_header(filepath):
    try:
        with wave.open(filepath, 'rb') as wav_file:
            params = wav_file.getparams()
            return {
                "channels": params.nchannels,
                "width": params.sampwidth,
                "rate": params.framerate,
                "frames": params.nframes,
                "comptype": params.comptype
            }
    except wave.Error as e:
        return {"error": str(e)}
    except EOFError:
        return {"error": "EOF Error / Truncated"}

print(f"Scanning {SOUNDS_DIR}...")
files = []
for root, _, filenames in os.walk(SOUNDS_DIR):
    for filename in filenames:
        if filename.lower().endswith('.wav'):
            files.append(os.path.join(root, filename))

print(f"Found {len(files)} WAV files.")

passed = 0
failed = 0
skipped = 0

for filepath in files:
    rel_path = os.path.relpath(filepath, SOUNDS_DIR)
    out_path = os.path.join(OUTPUT_DIR, rel_path)
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    
    # Run C Tester
    tester_bin = os.path.join(SCRIPT_DIR, "adpcm_tester")
    result = subprocess.run(
        [tester_bin, filepath, out_path],
        capture_output=True, text=True
    )
    
    if result.returncode == 0:
        passed += 1
        # Optional: Delete output to save space if verified? 
        # For now keep it so user can listen.
    elif result.returncode == 200:
        skipped += 1
        print(f"[SKIP] {rel_path} (Not 16-bit Mono)")
    else:
        failed += 1
        print(f"[FAIL] {rel_path} (Code {result.returncode})")
        print(f"       Header: {inspect_header(filepath)}")
        print(f"       Output: {result.stdout}")

print("-" * 40)
print(f"Total: {len(files)}")
print(f"Passed: {passed}")
print(f"Skipped: {skipped} (Stereo/8-bit)")
print(f"Failed: {failed}")
print("-" * 40)
print(f"Check {OUTPUT_DIR} to listen to 'Passed' files (Decompressed result).")
