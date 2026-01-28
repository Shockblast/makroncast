#!/usr/bin/env python3
import os
import subprocess
import argparse
import shutil
import sys
import struct

PVR_TOOL = "pvrtex"


import multiprocessing


def check_pvr_tool(tool_path):
    if not shutil.which(tool_path):
        # Check if it's an absolute path that exists
        if os.path.exists(tool_path) and os.access(tool_path, os.X_OK):
            return True
        print(f"Error: '{tool_path}' not found or not executable.")
        return False
    return True

# ... (get_png_dimensions and is_power_of_two remain same)

def convert_single_file(file_info):
    filename, root, force_resize, remove_source, pvr_tool_path = file_info
    
    full_path = os.path.join(root, filename)
    base_name = os.path.splitext(filename)[0]
    
    # Analyze dimensions
    dims = get_png_dimensions(full_path)
    if not dims:
        return f"[SKIP] {filename} (Invalid or unreadable PNG)"
    
    w, h = dims
    is_pot_dim = is_power_of_two(w) and is_power_of_two(h)
    
    # Output changed to .dt (DMA Texture)
    cmd = [pvr_tool_path, "-i", filename, "-o", base_name + ".dt", "-f", "AUTO"]
    
    status_msg = ""
    
    if is_pot_dim:
        # Case 1: Power of Two -> Best Optimization (.DT supports small codebooks)
        # Use compression (-c) and Mipmaps (-m)
        
        # For small textures (e.g. < 64x64), use 'small' compression to save RAM
        if w < 64 and h < 64:
                cmd.extend(["-c", "small", "-m"])
                status_msg = f"POT ({w}x{h}) -> .DT (Small VQ) & Mipmapped"
        else:
                cmd.extend(["-c", "-m"])
                status_msg = f"POT ({w}x{h}) -> .DT (Standard VQ) & Mipmapped"
        
    else:
        # Case 2: Non-Power of Two (NPOT)
        if force_resize:
            # User explicitly requested resize
            cmd.extend(["-c", "-m", "-r", "NEAR"])
            status_msg = f"NPOT ({w}x{h}) -> RESIZED to POT .DT"
        else:
            # Try to use Stride format for Dreamcast
            if w % 32 == 0:
                # Use Stride (-s).
                # Note: Stride works with .DT
                cmd.append("-s")
                status_msg = f"NPOT ({w}x{h}) -> .DT Stride Format (No Compression)"
            else:
                return f"[SKIP] {filename} | Size {w}x{h} is NPOT and width not multiple of 32."

    try:
        result = subprocess.run(
            cmd, 
            cwd=root,
            stdout=subprocess.PIPE, 
            stderr=subprocess.PIPE,
            text=True
        )
        
        if result.returncode == 0:
            if remove_source:
                 try:
                     os.remove(full_path)
                 except OSError:
                     pass
            return f"[OK] {filename} | {status_msg}"
        else:
            return f"[FAILED] {filename} | {result.stderr.strip()}"
            
    except Exception as e:
        return f"[EXCEPTION] {filename} | {e}"


def convert_to_dt(start_dir, recursive=True, force_resize=False, remove_source=False, workers=None, pvr_tool="pvrtex"):
    if not check_pvr_tool(pvr_tool):
        return

    tasks = []
    
    for root, dirs, files in os.walk(start_dir):
        if not recursive and root != start_dir:
            continue
            
        for filename in files:
            if filename.lower().endswith(".png"):
                tasks.append((filename, root, force_resize, remove_source, pvr_tool))

    if not tasks:
        print(f"No .png files found in {start_dir}")
        return

    print(f"Found {len(tasks)} PNG files. Converting with {workers or 'auto'} workers using '{pvr_tool}'...")

    with multiprocessing.Pool(processes=workers) as pool:
        for val in pool.imap_unordered(convert_single_file, tasks):
            print(val)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="PNG to .DT (DMA Optimized) converter using pvrtex.")
    parser.add_argument("directory", nargs="?", default=".", help="Target directory")
    parser.add_argument("--no-recursive", action="store_true", help="Do not process subdirectories")
    parser.add_argument("--force-resize", action="store_true", help="Force resizing NPOT textures to nearest POT")
    parser.add_argument("--remove-source", action="store_true", help="Remove source PNG after conversion")
    parser.add_argument("--jobs", "-j", type=int, default=None, help="Number of parallel jobs (default: CPU count)")
    parser.add_argument("--pvrtex", default="pvrtex", help="Path to pvrtex executable")
    
    args = parser.parse_args()
    
    target_dir = os.path.abspath(args.directory)
    
    if not os.path.exists(target_dir):
        print(f"Error: Directory '{target_dir}' does not exist.")
        sys.exit(1)
        
    print(f"Starting .DT conversion in: {target_dir}")
    if args.force_resize:
        print("WARNING: --force-resize enabled.")
    
    convert_to_dt(target_dir, not args.no_recursive, args.force_resize, args.remove_source, args.jobs, args.pvrtex)
