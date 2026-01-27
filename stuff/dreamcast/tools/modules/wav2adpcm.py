import os
import shutil
import subprocess
import concurrent.futures

def convert_one(file_path, tool_path):
    """
    Converts a single WAV file to ADPCM format in-place.
    Usage: wav2adpcm -t <infile.wav> <outfile.wav>
    """
    temp_path = file_path + ".tmp.wav"
    norm_path = file_path + ".norm.wav"
    
    # Check for tools
    has_ffmpeg = shutil.which("ffmpeg") is not None
    has_sox = shutil.which("sox") is not None
    
    try:
        # 1. Normalize with ffmpeg if available
        input_file = file_path
        if has_ffmpeg:
            # -y: overwrite
            # -vn: no video
            # -acodec pcm_s16le: force 16-bit PCM
            # -ac 1: force mono
            # Removed -ar 11025 to preserve quality (AICA can handle arbitrary rates)
            norm_cmd = ["ffmpeg", "-y", "-i", file_path, "-vn", "-acodec", "pcm_s16le", "-ac", "1", norm_path]
            # Capture output for debugging
            subprocess.run(norm_cmd, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            input_file = norm_path
            
            
        # 2. Run conversion (KOS wav2adpcm)
        # Using the compiled tool which handles AICA swizzling correctly
        print(f" Converting {os.path.basename(input_file)} with {tool_path}...")
        cmd = [tool_path, "-t", input_file, temp_path]
        subprocess.run(cmd, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        
        # If successful, replace original with new file
        if os.path.exists(temp_path):
            os.replace(temp_path, file_path)
            # Cleanup intermediate normalized file
            if has_ffmpeg and os.path.exists(norm_path):
                os.remove(norm_path)
            return True, file_path
        else:
            return False, f"Output file not found: {temp_path}"
            
    except subprocess.CalledProcessError as e:
        # FFMPEG failed or wav2adpcm failed.
        # If it was ffmpeg failure (or header issue causing wav2adpcm failure), try SOX as fallback if available
        # But first, cleanup any partials
        if os.path.exists(temp_path): os.remove(temp_path)
        if os.path.exists(norm_path): os.remove(norm_path)
        
        err_msg = e.stderr if e.stderr else str(e)
        
        # Try fallback with SOX if configured
        if has_sox:
             try:
                # sox infile -t wav -b 16 -c 1 outfile
                sox_cmd = ["sox", file_path, "-t", "wav", "-b", "16", "-c", "1", norm_path]
                subprocess.run(sox_cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                
                # Try wav2adpcm again on the sox-normalized file
                cmd = [tool_path, "-t", norm_path, temp_path]
                subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

                if os.path.exists(temp_path):
                    os.replace(temp_path, file_path)
                    if os.path.exists(norm_path): os.remove(norm_path)
                    return True, file_path
             except Exception as ex:
                # If standard SOX failed, try adding padding (maybe file is too short for ADPCM block?)
                try:
                    # sox infile ... pad 0 0.1
                    sox_cmd_pad = ["sox", file_path, "-t", "wav", "-b", "16", "-c", "1", norm_path, "pad", "0", "0.1"]
                    subprocess.run(sox_cmd_pad, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                    
                    cmd = [tool_path, "-t", norm_path, temp_path]
                    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                    
                    if os.path.exists(temp_path):
                        os.replace(temp_path, file_path)
                        if os.path.exists(norm_path): os.remove(norm_path)
                        return True, file_path
                except Exception as ex2:
                     return False, f"Failed with ffmpeg, sox, AND sox+pad: {ex} / {ex2}"
        
        return False, f"Error converting {file_path}: {err_msg}"
            
    except subprocess.CalledProcessError as e:
        if os.path.exists(temp_path):
            os.remove(temp_path)
        return False, f"Error converting {file_path}: {e}"
    except Exception as e:
        if os.path.exists(temp_path):
            os.remove(temp_path)
        return False, f"Unexpected error: {e}"

def batch_convert(directory, workers=1, tool_path="wav2adpcm", delete_on_fail=False):
    """
    Recursively finds all .wav files in directory and converts them.
    """
    wav_files = []
    for root, dirs, files in os.walk(directory):
        for f in files:
            if f.lower().endswith(".wav"):
                wav_files.append(os.path.join(root, f))
    
    if not wav_files:
        print("No WAV files found using extension .wav")
        return

    print(f"Found {len(wav_files)} WAV files. Converting to ADPCM with {workers} workers...")
    
    success_count = 0
    fail_count = 0
    failed_files_list = []
    
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as executor:
        futures = {executor.submit(convert_one, f, tool_path): f for f in wav_files}
        
        for future in concurrent.futures.as_completed(futures):
            success, msg = future.result()
            if success:
                success_count += 1
            else:
                fail_count += 1
                # The message contains "Error converting {file_path}: ..."
                # We need the original file path from the future dict
                failed_file = futures[future]
                failed_files_list.append(failed_file)
                print(f"[FAIL] {msg}")
                if delete_on_fail:
                    if os.path.exists(failed_file):
                        try:
                            os.remove(failed_file)
                            print(f"       Deleted failed file: {failed_file}")
                        except OSError as e:
                            print(f"       Could not delete file: {e}")

    print(f"Done. Converted: {success_count}, Failed: {fail_count}")
    
    if failed_files_list:
        print("\n" + "="*40)
        print("FAILED FILES SUMMARY:")
        print("="*40)
        for f in failed_files_list:
            print(f"- {f}")
        print("="*40 + "\n")
