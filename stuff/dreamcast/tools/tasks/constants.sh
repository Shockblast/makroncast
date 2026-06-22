#!/bin/bash

# ==============================================================================
# MAKRONCAST CENTRAL CONSTANTS
# ==============================================================================
# This file centralizes all common paths, directories, and filenames to prevent
# magic string redundancy across the development toolchain shell scripts.

# --- Core Directories ---
DIR_BUILD="build"
DIR_RELEASE="release"
DIR_GAMEDATA="gamedata"
DIR_STUFF="stuff"

# --- Target Staging Directories ---
DIR_Q2DEBUG="$DIR_GAMEDATA/q2debug"
DIR_Q2RELEASE="$DIR_GAMEDATA/q2release"

# --- PC Binary Base ---
# 32-bit (PC_SIMULATE_DC=16 or 32) and 64-bit (default) have separate binary names
# so they can coexist in the same staging directory without overwriting.
PC32_BIN_BASE="makroncast_pc32"
PC64_BIN_BASE="makroncast_pc64"
# Default: 32-bit (matches config.mk: PC_SIMULATE_DC := no but the 32-bit build
# path sets it to 16 or 32).
PC_BIN_BASE="$PC32_BIN_BASE"

# --- Host Tools & Utilities ---
BIN_FFMPEG="$DIR_STUFF/dreamcast/bin/ffmpeg"

# --- Dreamcast Binaries & CDIs ---
# ELF target files
ELF_DC_SOFT_DEBUG="$DIR_BUILD/makroncast_dc_soft_debug.elf"
ELF_DC_GL_DEBUG="$DIR_BUILD/makroncast_dc_gl_debug.elf"

# CDI target files
CDI_DC_DEBUG="$DIR_RELEASE/makroncast_dc_debug.cdi"
CDI_DC_RELEASE="$DIR_RELEASE/makroncast_dc_release.cdi"

# --- Asset Cooking & Mirror Staging Configs ---
# Staging manifests
MANIFEST_DEV_ASSETS="$DIR_STUFF/dreamcast/dev_assets.txt"

# Game & menu configs
CFG_MKDC_DEV="$DIR_STUFF/configs/mkdc_dev.menu"
CFG_MKQ2_DEV="$DIR_STUFF/configs/mkq2_dev.cfg"
CFG_MKDC_PROD="$DIR_STUFF/configs/mkdc.menu"
CFG_MKQ2_PROD="$DIR_STUFF/configs/mkq2.cfg"
CFG_MAPS_LIST="$DIR_STUFF/maps.lst"

# Benchmark maps
DIR_BENCHMAPS="$DIR_STUFF/benchmaps/maps"
