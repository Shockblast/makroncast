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

# Navigate to project root so relative paths in config.sh work correctly
cd "$PROJECT_ROOT"

# Override CDI if requested by orchestrator
[ ! -z "$MKDC_RUN_CDI" ] && CDI_FILE="$MKDC_RUN_CDI"

echo "==> [Host] Closing existing Flycast instances..."
# Kill any process with 'flycast' in the name (case-insensitive)
pkill -9 -fi flycast || true

# If using a specific compiled binary, kill it by its absolute path to be sure
if [[ -f "$FLYCAST_BIN" ]]; then
    ABS_FLYCAST=$(readlink -f "$FLYCAST_BIN")
    pkill -9 -f "$ABS_FLYCAST" || true
fi
sleep 1

echo "==> [Host] Launching Flycast..."
    
# Priority 1: Custom Binary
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

