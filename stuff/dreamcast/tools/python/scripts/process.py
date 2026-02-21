#!/usr/bin/env python3
import os
import sys
import shutil
import glob
import subprocess
import argparse
from multiprocessing import cpu_count

# Add the directory containing this script and its parents to sys.path
SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.append(SCRIPT_DIR)
sys.path.append(os.path.abspath(os.path.join(SCRIPT_DIR, "../lib")))


def run_step(description, func, *args, **kwargs):
    print(f"\n>>> {description}...")
    try:
        func(*args, **kwargs)
        print(f">>> {description} COMPLETED.")
    except Exception as e:
        print(f">>> {description} FAILED: {e}")
        sys.exit(1)

def unpack_paks(target_dir, gamedata_dir):
    import pakextract
    paks = glob.glob(os.path.join(gamedata_dir, "baseq2", "*.pak"))
    if not paks:
        print("No .pak files found to unpack.")
        return

    for pak in paks:
        print(f"Extracting {os.path.basename(pak)}...")
        pakextract.extract_pak(pak, target_dir, pakextract.PAK_MODE_Q2)

def prune_files(target_dir):
    # Required deletions
    deletions = [
        "m_main.pcx",
        "yn.pcx",
        "pics/m_main.pcx", 
        "pics/yn.pcx",     
    ]
    
    for f in deletions:
        path = os.path.join(target_dir, f)
        if os.path.exists(path):
            os.remove(path)
            print(f"Deleted {f}")
            
    # Delete env/*.pcx
    env_dir = os.path.join(target_dir, "env")
    if os.path.exists(env_dir):
        for f in glob.glob(os.path.join(env_dir, "*.pcx")):
            os.remove(f)
            print(f"Deleted {os.path.basename(f)}")
            
    # Delete players/crakhorn
    crakhorn = os.path.join(target_dir, "players", "crakhorn")
    if os.path.exists(crakhorn):
        shutil.rmtree(crakhorn)
        print("Deleted players/crakhorn")

def convert_assets(target_dir, jobs, pvrtex_path):
    import wal2png, pcx2png, tga2png, png2dt
    # 1. WAL -> PNG
    textures_dir = os.path.join(target_dir, "textures")
    palette = os.path.join(target_dir, "pics", "colormap.pcx")
    
    if os.path.exists(textures_dir) and os.path.exists(palette):
        print("Converting WAL to PNG...")
        pal_data = wal2png.load_palette_from_colormap_pcx(palette)
        wal2png.batch_convert(textures_dir, textures_dir, pal_data, workers=jobs)
        
    # 2. PCX -> PNG
    for sub in ["pics", "models", "players", "sprites"]:
        d = os.path.join(target_dir, sub)
        if os.path.exists(d):
            print(f"Converting PCX to PNG in {sub}...")
            pcx2png.batch_convert(d, d, workers=jobs)

    # 3. TGA -> PNG
    env_dir = os.path.join(target_dir, "env")
    if os.path.exists(env_dir):
        print("Converting TGA to PNG in env...")
        tga2png.batch_convert(env_dir, env_dir, workers=jobs)
        
    # 4. PNG -> DT (and remove PNG)
    print(f"Converting PNG to DT (DMA Optimized) using '{pvrtex_path}'...")
    png2dt.convert_to_dt(target_dir, recursive=True, force_resize=False, remove_source=True, workers=jobs, pvr_tool=pvrtex_path)

def convert_audio(target_dir, jobs, tool_path):
    import wav2adpcm
    sound_dir = os.path.join(target_dir, "sound")
    if os.path.exists(sound_dir):
        print(f"Converting WAV audio to ADPCM using '{tool_path}'...")
        wav2adpcm.batch_convert(sound_dir, workers=jobs, tool_path=tool_path, delete_on_fail=True)

def convert_videos(target_dir, ffmpeg_path):
    video_dir = os.path.join(target_dir, "video")
    if not os.path.exists(video_dir):
        return

    cins = glob.glob(os.path.join(video_dir, "*.cin"))
    if not cins:
        return

    print(f"Converting CIN videos to RoQ using '{ffmpeg_path}'...")
    for cin in cins:
        roq = cin.replace(".cin", ".roq")
        print(f"  [ROQ] {os.path.basename(cin)} -> {os.path.basename(roq)}")
        
        cmd = [
            ffmpeg_path, "-i", cin,
            "-vf", "eq=brightness=0.06:contrast=1.3",
            "-r", "14",
            "-ar", "22050",
            "-y", roq
        ]
        
        try:
            subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
            # Optional: remove .cin to save space on CD
            # os.remove(cin)
        except subprocess.CalledProcessError as e:
            print(f"  [ERROR] Failed to convert {cin}: {e.stderr.decode()}")

def cleanup_intermediate(target_dir):
    print("Cleaning up source assets (WAL, PCX, TGA)...")
    for root, dirs, files in os.walk(target_dir):
        for f in files:
            ext = f.lower().split('.')[-1]
            if ext in ['wal', 'pcx', 'tga']:
                if f.lower() == "colormap.pcx":
                    continue
                os.remove(os.path.join(root, f))

def copy_stuff(project_root, target_dir):
    print("Copying additional stuff...")
    
    # stuff/mapfix -> baseq2/maps
    mapfix_src = os.path.join(project_root, "stuff/mapfix")
    maps_dst = os.path.join(target_dir, "maps")
    
    if os.path.exists(mapfix_src):
        os.makedirs(maps_dst, exist_ok=True)
        for f in os.listdir(mapfix_src):
            s = os.path.join(mapfix_src, f)
            d = os.path.join(maps_dst, f)
            if os.path.isfile(s):
                shutil.copy2(s, d)
                print(f"Copied mapfix: {f}")

def main():
    parser = argparse.ArgumentParser(description="Makroncast Asset Processor (Master)")
    parser.add_argument("--gamedata", required=True, help="Path to gamedata directory")
    parser.add_argument("--target", help="Target subdirectory in gamedata to process (default: assets)")
    parser.add_argument("--jobs", "-j", type=int, default=cpu_count(), help="Number of parallel jobs")
    parser.add_argument("--pvrtex", default="pvrtex", help="Path to pvrtex executable")
    parser.add_argument("--wav2adpcm", default="wav2adpcm", help="Path to wav2adpcm executable")
    parser.add_argument("--ffmpeg", default="ffmpeg", help="Path to ffmpeg executable")
    parser.add_argument("--steps", help="Steps: unpack,prune,textures,audio,video,cleanup,overrides. Default: textures,audio,video,cleanup,overrides")
    args = parser.parse_args()

    project_root = os.path.abspath(os.path.join(SCRIPT_DIR, "../../.."))
    target_subdir = args.target if args.target else "assets"
    target_path = os.path.join(args.gamedata, target_subdir)
    
    if not os.path.exists(target_path) and "unpack" not in (args.steps or ""):
        print(f"Error: {target_path} does not exist. Run with 'unpack' step first or use ./dc2 prepare.")
        sys.exit(1)

    # Determine steps to run
    if args.steps:
        selected_steps = [s.strip().lower() for s in args.steps.split(",")]
    else:
        selected_steps = ["textures", "audio", "video", "cleanup", "overrides"]

    print(f"Processing assets in: {target_path}")

    if "unpack" in selected_steps:
        run_step("Unpacking PAKs", unpack_paks, target_path, args.gamedata)
    
    if "prune" in selected_steps:
        run_step("Pruning files", prune_files, target_path)
    
    if "textures" in selected_steps:
        run_step("Converting assets", convert_assets, target_path, args.jobs, args.pvrtex)
    
    if "audio" in selected_steps:
        run_step("Converting audio", convert_audio, target_path, args.jobs, args.wav2adpcm)
        
    if "video" in selected_steps:
        run_step("Converting videos", convert_videos, target_path, args.ffmpeg)
        
    if "cleanup" in selected_steps:
        run_step("Cleaning up intermediate files", cleanup_intermediate, target_path)
    
    if "overrides" in selected_steps:
        run_step("Copying stuff overrides", copy_stuff, project_root, target_path)
    
    print("\nAll done! Assets in assets/ are ready for Dreamcast.")

if __name__ == "__main__":
    main()
