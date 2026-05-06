#!/usr/bin/env python3
import os
import sys
import shutil
import argparse
import subprocess

# Add modules to path
SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.append(os.path.abspath(os.path.join(SCRIPT_DIR, "../lib")))

# 
# Makroncast Builder Script
# Handles population of distribution mirrors (q2debug/q2release)
#

def populate_assets(manifest_path, source_dir, out_dir, alt_source_dir=None):
    """
    Copies assets from source_dir to out_dir/baseq2.
    If manifest_path is None, copies EVERYTHING.
    """
    obj_dir = os.path.join(out_dir, "baseq2")
    os.makedirs(obj_dir, exist_ok=True)
    
    if not os.path.exists(source_dir):
        print(f"===> [SKIP] Asset source {source_dir} not found. Skipping asset population.")
        return

    if not manifest_path:
        print(f"===> Cloning all assets from {source_dir}...")
        for item in os.listdir(source_dir):
            s = os.path.join(source_dir, item)
            d = os.path.join(obj_dir, item)
            if os.path.isdir(s):
                if os.path.exists(d):
                    shutil.rmtree(d)
                shutil.copytree(s, d)
            else:
                shutil.copy2(s, d)
        return

    print(f"===> Populating assets from manifest: {manifest_path}")
    
    # Selective copy via manifest
    with open(manifest_path, "r") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            
            # Directory copy (line ends with /)
            if line.endswith("/"):
                src_path = os.path.join(source_dir, line)
                dst_path = os.path.join(obj_dir, line)
                if os.path.exists(src_path):
                    print(f"  [DIR]  {line}")
                    if os.path.exists(dst_path):
                        shutil.rmtree(dst_path)
                    shutil.copytree(src_path, dst_path)
                elif alt_source_dir and os.path.exists(os.path.join(alt_source_dir, line)):
                    alt_src = os.path.join(alt_source_dir, line)
                    print(f"  [DIR]  {line} (from cooked)")
                    if os.path.exists(dst_path):
                        shutil.rmtree(dst_path)
                    shutil.copytree(alt_src, dst_path)
                else:
                    print(f"  [WARN] Directory {line} not found in {source_dir} or cooked")
            else:
                # File copy
                src_path = os.path.join(source_dir, line)
                if os.path.exists(src_path):
                    print(f"  [FILE] {line}")
                    dst_path = os.path.join(obj_dir, line)
                    os.makedirs(os.path.dirname(dst_path), exist_ok=True)
                    shutil.copy2(src_path, dst_path)
                elif alt_source_dir and os.path.exists(os.path.join(alt_source_dir, line)):
                    alt_src = os.path.join(alt_source_dir, line)
                    print(f"  [FILE] {line} (from cooked)")
                    dst_path = os.path.join(obj_dir, line)
                    os.makedirs(os.path.dirname(dst_path), exist_ok=True)
                    shutil.copy2(alt_src, dst_path)
                else:
                    print(f"  [WARN] File {line} not found in {source_dir} or cooked")

def copy_binaries(project_root, out_dir, is_debug=True):
    """
    Copies ELFs/Bins from build/release to the distribution mirror.
    Renames them to standard names for the launcher.
    """
    print("===> Copying Binaries...")
    
    mode_suffix = "_debug" if is_debug else "_release"
    
    # Mapping: Source (on host) -> Destination (on CD)
    bin_map = {
        f"makroncast_dc_soft{mode_suffix}.bin": "makroncast_dc_soft.bin",
        f"makroncast_dc_gl{mode_suffix}.bin": "makroncast_dc_gl.bin",
        "launcher.bin": "launcher.bin"
    }
    
    for src_name, dst_name in bin_map.items():
        src = os.path.join(project_root, "build", src_name)
        if os.path.exists(src):
            dst = os.path.join(out_dir, dst_name)
            shutil.copy2(src, dst)
            print(f"  [BIN]  {src_name} -> {dst_name}")
        else:
            print(f"  [ERR]  Binary {src} not found! Did you compile?")

def copy_extra_stuff(project_root, source_dir, out_dir, is_debug=True, use_baseq2=False):
    """
    Applies project-wide and mode-specific overrides.
    """
    print(f"===> Applying {'DEBUG' if is_debug else 'RELEASE'} logic files...")
    baseq2_dst = os.path.join(out_dir, "baseq2")
    os.makedirs(baseq2_dst, exist_ok=True)
    configs_src = os.path.join(project_root, "stuff", "configs")
    
    # Files to sync: (Source Name, Destination Name)
    config_files = []
    if is_debug:
        config_files = [
            ("mkdc_dev.menu", "mkdc.menu"),
            ("mkq2_dev.cfg", "mkq2.cfg")
        ]
    else:
        config_files = [
            ("mkdc.menu", "mkdc.menu"),
            ("mkq2.cfg", "mkq2.cfg")
        ]
    
    # Config Hierarchy Logic:
    # 1. If Vanilla (use_baseq2): Force sync from stuff/configs to ensure launcher setup
    # 2. If Cooked: Do nothing. populate_assets already copied them from the work area.
    if os.path.exists(configs_src):
        if use_baseq2:
            print("  [CONF] Vanilla Build: Force-syncing configs from stuff/configs...")
            for src_name, dst_name in config_files:
                src = os.path.join(configs_src, src_name)
                if os.path.exists(src):
                    shutil.copy2(src, os.path.join(baseq2_dst, dst_name))
                    print(f"  [CONF] {src_name} -> {dst_name}")
        else:
            print("  [CONF] Cooked Build: Using work area configs (tweaks preserved)")
    
    # Optional files (maps.lst)
    if use_baseq2:
        maps_lst_src = os.path.join(project_root, "stuff", "maps.lst")
        if os.path.exists(maps_lst_src):
            shutil.copy2(maps_lst_src, os.path.join(baseq2_dst, "maps.lst"))
            print("  [CONF] maps.lst added")

    # Handle default.cfg for release if not using PAKs
    if not is_debug and not use_baseq2:
        src_default = os.path.join(source_dir, "default.cfg")
        if os.path.exists(src_default):
            shutil.copy2(src_default, os.path.join(baseq2_dst, "default.cfg"))
            print("  [RELEASE] default.cfg confirmed from assets")


def package_cdi(project_root, out_dir, output_name):
    """
    Calls mkdcdisc to create the CDI
    """
    print(f"===> Packaging {output_name}...")
    launcher = os.path.join(project_root, "build/launcher.elf")
    dist_dir = os.path.join(project_root, "release")
    output = os.path.join(dist_dir, output_name)
    
    # Ensure release directory exists
    os.makedirs(dist_dir, exist_ok=True)
    
    if not os.path.exists(launcher):
        print(f"Error: Launcher not found at {launcher}")
        return

    # BUGFIX: mkdcdisc segfaults with some absolute paths. 
    # Use relative paths from project root to be safe.
    rel_launcher = os.path.relpath(launcher, os.getcwd())
    rel_out_dir = os.path.relpath(out_dir, os.getcwd())
    rel_output = os.path.relpath(output, os.getcwd())

    # Check if mkdcdisc exists in PATH
    if not shutil.which("mkdcdisc"):
        print("Error: mkdcdisc utility not found in PATH.")
        print("If you are running this inside the container, make sure $PROJECT_DIR/stuff/dreamcast/bin is in your PATH.")
        return

    cmd = [
        "mkdcdisc",
        "--elf", rel_launcher,
        "--directory-contents", rel_out_dir,
        "--output", rel_output,
        "--no-padding"
    ]
    
    try:
        subprocess.run(cmd, check=True)
        print(f"Done: {output}")
    except subprocess.CalledProcessError as e:
        print(f"Error packaging CDI: {e}")
    except FileNotFoundError:
        print("Error: mkdcdisc binary not found. Please ensure it is in your PATH and is executable.")


def lowercase_tree(root):
    """
    Recursively lowercase all files and directories in the tree.
    """
    for parent, dirs, files in os.walk(root, topdown=False):
        for name in files:
            src = os.path.join(parent, name)
            dst = os.path.join(parent, name.lower())
            if src != dst:
                if os.path.exists(dst):
                    os.remove(src) # Avoid collision if both exist
                else:
                    os.rename(src, dst)
        for name in dirs:
            src = os.path.join(parent, name)
            dst = os.path.join(parent, name.lower())
            if src != dst:
                if os.path.exists(dst):
                    # If destination exists, we have a problem.
                    # Usually we can merge, but for now just rename.
                    pass
                else:
                    os.rename(src, dst)

def main():
    parser = argparse.ArgumentParser(description="Makroncast Asset & CDI Builder")
    parser.add_argument("--manifest", help="Path to asset manifest (optional, copies all if omitted)")
    parser.add_argument("--gamedata", required=True, help="Path to gamedata directory")
    parser.add_argument("--out", required=True, help="Path to distribution mirror (q2debug/q2release)")
    parser.add_argument("--cooked", nargs='?', const=True, help="Use cooked assets from work area (debug|release). Defaults to build type.")
    parser.add_argument("--release", action="store_true", help="Build release version (standard menu, etc.)")
    parser.add_argument("--no-assets", action="store_true", help="Only sync binaries and extras, skip main assets")
    parser.add_argument("--no-cdi", action="store_true", help="Skip CDI generation")
    parser.add_argument("--lowercase", action="store_true", help="Lowercase all files in the output directory")
    args = parser.parse_args()

    project_root = os.path.abspath(os.path.join(SCRIPT_DIR, "../../../../../"))
    
    # NEW LOGIC: Default to vanilla baseq2
    source_dir = os.path.join(args.gamedata, "baseq2")
    
    # ALT LOGIC: Check cooked folder if missing from baseq2
    ws_type = "release" if args.release else "debug"
    alt_source_dir = os.path.join(args.gamedata, f"assets_{ws_type}")
    
    if args.cooked:
        # Determine which cooked workspace to use
        # If --cooked is True (no value), use the build type
        # If --cooked has a value (release/debug), use that
        ws_type = args.cooked if isinstance(args.cooked, str) else ("release" if args.release else "debug")
        source_dir = os.path.join(args.gamedata, f"assets_{ws_type}")
    
    print(f"===> Building {'RELEASE' if args.release else 'DEBUG'} CDI mirror...")
    print(f"     Source: {source_dir}")
    print(f"     Output: {args.out}")

    # Ensure output directory exists regardless of flags
    os.makedirs(args.out, exist_ok=True)

    if args.manifest and not os.path.exists(args.manifest):
        print(f"Error: Manifest {args.manifest} not found.")
        sys.exit(1)

    if not args.no_assets:
        populate_assets(args.manifest, source_dir, args.out, alt_source_dir if not args.cooked else None)
    else:
        print("===> [SKIP] Asset population skipped by --no-assets")
    copy_binaries(project_root, args.out, is_debug=not args.release)
    copy_extra_stuff(project_root, source_dir, args.out, is_debug=not args.release, use_baseq2=(not args.cooked))
    
    if args.lowercase:
        print("===> [LC] Lowercasing output tree...")
        lowercase_tree(args.out)

    if not args.no_cdi:
        cdi_name = "makroncast_dc_release.cdi" if args.release else "makroncast_dc_debug.cdi"
        package_cdi(project_root, args.out, cdi_name)
    else:
        print("===> [SKIP] CDI generation skipped by --no-cdi")

if __name__ == "__main__":
    main()
