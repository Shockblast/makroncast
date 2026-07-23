#!/bin/bash

# Get the directory where this script is located
SCRIPT_DIR="$( cd "$( dirname "${BASH_SOURCE[0]}" )" &> /dev/null && pwd )"
# Project root is 3 levels up from stuff/dreamcast/dev/
PROJECT_ROOT="$( cd "$SCRIPT_DIR/../../.." &> /dev/null && pwd )"

# Load configuration
# Determine project root and source config
PROJECT_ROOT="$( cd "$SCRIPT_DIR/../../.." &> /dev/null && pwd )"
if [ -f "$PROJECT_ROOT/config.sh" ]; then
    source "$PROJECT_ROOT/config.sh"
else
    echo "Error: config.sh not found in $PROJECT_ROOT"
    exit 1
fi

# Load Shared Constants
if [ -f "$PROJECT_ROOT/stuff/dreamcast/tools/tasks/constants.sh" ]; then
    source "$PROJECT_ROOT/stuff/dreamcast/tools/tasks/constants.sh"
fi

# Navigate to project root so relative paths work correctly
cd "$PROJECT_ROOT"

# Determine CDI file to run (defaults to debug if not explicitly specified by orchestrator)
CDI_FILE="${MKDC_RUN_CDI:-$CDI_DC_DEBUG}"

echo "==> [Host] Closing existing Emulator instances..."
# Kill any process with 'flycast' or 'nitrocast' in the name (case-insensitive)
pkill -9 -fi flycast || true
pkill -9 -fi nitrocast || true

# If using a specific compiled binary, kill it by its absolute path to be sure
if [[ -f "$NITROCAST_BIN" ]]; then
    ABS_NITRO=$(readlink -f "$NITROCAST_BIN")
    pkill -9 -f "$ABS_NITRO" || true
fi
if [[ -f "$FLYCAST_BIN" ]]; then
    ABS_FLYCAST=$(readlink -f "$FLYCAST_BIN")
    pkill -9 -f "$ABS_FLYCAST" || true
fi
sleep 1

# Ensure GDB port is free before launching emulator (handles stale ports after crashes)
if command -v fuser &> /dev/null; then
    fuser -k -n tcp "$GDB_PORT" 2>/dev/null || true
elif command -v lsof &> /dev/null; then
    lsof -ti :"$GDB_PORT" | xargs -r kill -9 2>/dev/null || true
fi
# Wait up to 10s for the port to be released (handles TIME_WAIT state after SIGKILL)
if command -v ss &> /dev/null; then
    for i in $(seq 1 20); do
        ss -Htan "sport = :$GDB_PORT" 2>/dev/null | grep -q . || break
        sleep 0.5
    done
fi

echo "==> [Host] Launching Emulator..."

# Priority 0: --no-gdb flag disables GDB server (for boot testing without GDB)
NOGDB_PARAM=""
if [ "$NOGDB" == "1" ]; then
    echo "  --no-gdb flag set, disabling GDB server (CDI boot only, no dcload)."
    NOGDB_PARAM="-p"  # start immediately, no GDB wait
fi

# Priority 0: --flycast flag skips Nitrocast and goes directly to Flycast
if [ "$FLYCAST" == "1" ]; then
    echo "  --flycast flag set, skipping Nitrocast."
fi
    
# Priority 1: Custom Nitrocast (skipped if --flycast is set)
if [ "$FLYCAST" != "1" ] && [ -f "$NITROCAST_BIN" ] && [ -x "$NITROCAST_BIN" ]; then
    if [ -z "$NOGDB" ] && [ ! -z "$MKDC_RUN_REND" ]; then
        ELF_FILE="$DIR_BUILD/makroncast_dc_${MKDC_RUN_REND}_${MKDC_RUN_TYPE}.elf"
        if [ -f "$ELF_FILE" ]; then
            # Resolve the absolute path of the PC assets staging directory dynamically
            PC_ASSETS_DIR="$(pwd)/$DIR_GAMEDATA/q2${MKDC_RUN_TYPE}"
            
            echo "Using custom nitrocast executing ELF directly: $ELF_FILE"
            echo "Mounting PC host assets from: $PC_ASSETS_DIR"
            
            # Execute with dcload system calls enabled (-u) and chroot mapped to our assets directory (-C)
            "$NITROCAST_BIN" $NITROCAST_PARAM -u -C "$PC_ASSETS_DIR" -e "$ELF_FILE"
            exit 0
        else
            echo "Warning: ELF $ELF_FILE not found, falling back to standard CDI boot."
        fi
    fi
    echo "Using custom nitrocast: $NITROCAST_BIN"
    if [ "$NOGDB" == "1" ]; then
        "$NITROCAST_BIN" -n --ram-size=32 "$CDI_FILE"
    else
        "$NITROCAST_BIN" $NITROCAST_PARAM "$CDI_FILE"
    fi
    exit 0
fi

# Priority 2: Custom Flycast
if [ -f "$FLYCAST_BIN" ] && [ -x "$FLYCAST_BIN" ]; then
    echo "Using custom flycast: $FLYCAST_BIN"
    "$FLYCAST_BIN" "$CDI_FILE"
    exit 0
fi

# Priority 2: System PATH
if command -v flycast &> /dev/null; then
    flycast "$CDI_FILE"
    exit 0
fi

# Priority 3: Flatpak
if command -v flatpak &> /dev/null; then
    echo "Flycast binary not found locally or in PATH, trying flatpak..."
    flatpak run org.flycast.Flycast "$CDI_FILE"
    exit 0
fi

echo "Error: Flycast binary not found."
echo "Please ensure Flycast is installed or set FLYCAST_BIN in 'config.sh'."
echo "Common locations: /usr/bin/flycast, flatpak, or project-relative bin folder."
exit 1

